/**
 * @file envelope.hpp
 * @brief adb 中层 envelope 协议：CRC32C、帧编码器、流式帧解码器（实现细节）
 * @details 线格式与 comm::adb::envelope_view.hpp 的字段表逐项一致：
 *          [version:u8][seq:u32][timestamp_us:u64][length:u32][payload:length][crc32c:u32]
 *          全部字段小端；CRC32C = Castagnoli，覆盖「17 字节头 + payload」。
 *
 * 设计要点：
 * - 编码器只做组装，不做流控；seq 由编码器内部单调递增（u32 回绕），
 *   timestamp 由调用方提供（u64 微秒），保证重启后仍可单调；
 * - 解码器按流式任意切块喂入，内部保留半帧字节；遇到损坏/空洞时逐字节
 *   重同步（扫描低 4 位 == 版本号 且 length 合法 且 CRC 通过），统计
 *   resyncs / dropped_bytes；当头部声明的 length 尚未凑齐时，会在
 *   max_payload 允许的范围内前视后续「完整且 CRC 通过」的帧，避免一个被损坏
 *   的 length 把整条流卡死；对已知上一帧时统计 seq 跳号与 timestamp 回退，
 *   重启帧（restart 位）不参与连续性判定；任何异常只计数，不抛异常、不崩溃；
 * - 流重启/重连（新进程、seq 与 timestamp 重新起步）时调用 reset() 清掉
 *   残留半帧，否则旧数据会作为「待凑齐的半帧」吞掉新流的开头；
 * - 本头属于 detail 层：符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *   不 include process_pipe/thread_pool，
 *   也不使用 comm::shell；日志由实现按「状态/错误」维度打点（MES::_log/_war），
 *   热路径不逐帧打印。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "../adb_error.hpp"
#include "../envelope_view.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace comm::adb::detail {

// ============================================================================
// CRC32C（Castagnoli，反射多项式 0x82F63B78）
// ============================================================================

/// CRC32C 初始状态（尚未取反）
inline constexpr std::uint32_t crc32c_initial_state = 0xFFFFFFFFu;

/**
 * @brief 以既有状态继续累计 CRC32C
 * @param state 上一段的内部状态（由 crc32c_initial_state 起）
 * @param data 追加数据
 * @return 新的内部状态（未取反）
 * @details 反射多项式 0x82F63B78 的查表实现，结果与平台/字节序无关。
 */
DSWY_API std::uint32_t crc32c_update(std::uint32_t state, std::string_view data) noexcept;

/// 内部状态取反得到最终校验值
inline constexpr std::uint32_t crc32c_finish(std::uint32_t state) noexcept {
    return ~state;
}

/// 一次性计算 CRC32C
inline std::uint32_t crc32c(std::string_view data) noexcept {
    return crc32c_finish(crc32c_update(crc32c_initial_state, data));
}

/**
 * @brief 在已算出的校验值基础上追加数据（分段计算）
 * @param previous 已完成的校验值（crc32c/crc32c_extend 的返回值）
 * @param data 追加数据
 * @return 合并后的校验值
 */
inline std::uint32_t crc32c_extend(std::uint32_t previous, std::string_view data) noexcept {
    return crc32c_finish(crc32c_update(~previous, data));
}

// ============================================================================
// 编码器
// ============================================================================

/**
 * @brief 帧编码器
 * @details 每调用一次 encode() 消耗一个 seq（从 0 开始），返回完整线格式字节串。
 *          非线程安全：一个流一个实例。
 */
class DSWY_API frame_encoder {
public:
    /**
     * @brief 构造编码器
     * @param max_payload payload 上限（字节），默认 8 MiB；超限 encode 返回错误
     */
    explicit frame_encoder(std::size_t max_payload = envelope_max_payload_default);

    /**
     * @brief 编码一帧
     * @param c 编码格式
     * @param restart 是否重启后首帧（置 flags bit6）
     * @param keyframe 是否关键帧（置 flags bit7）
     * @param payload 原始码流字节（可为空；≤ max_payload）
     * @param timestamp_us 采集时间戳（u64 微秒）
     * @return 完整帧字节串；payload 超限返回 output_limit_exceeded，
     *         codec 非法（构造自越界转换）返回 invalid_argument
     *
     * 说明：失败时不消耗 seq（调用方可重试同一帧）。
     */
    adb_result<std::string> encode(codec c, bool restart, bool keyframe,
                                   std::string_view payload, std::uint64_t timestamp_us);

    /// 下一帧将使用的 seq（未消耗）
    std::uint32_t next_seq() const noexcept { return seq_; }

    /// 重置 seq（流重启/单测构造场景）
    void reset_seq(std::uint32_t seq = 0) noexcept { seq_ = seq; }

    /// payload 上限
    std::size_t max_payload() const noexcept { return max_payload_; }

private:
    std::size_t max_payload_;
    std::uint32_t seq_ = 0;
};

// ============================================================================
// 解码器
// ============================================================================

/**
 * @brief 解码器统计
 * @details resyncs 表示「连续丢弃段」的次数：一次损坏/空洞若导致连续丢弃字节，
 *          整段只记 1 次；恢复出有效帧后重新计数（下一次丢弃算新的 1 次）。
 *          dropped_bytes 为累计丢弃字节数；两者只会增长，不会回退。
 */
struct decoder_stats {
    std::uint64_t frames = 0;                ///< 成功解码的帧数
    std::uint64_t payload_bytes = 0;         ///< 成功解码的 payload 总字节数
    std::uint64_t resyncs = 0;               ///< 连续丢弃段次数（每段只算 1 次）
    std::uint64_t dropped_bytes = 0;         ///< 累计丢弃字节数
    std::uint64_t crc_failures = 0;          ///< 候选帧 CRC 校验失败次数
    std::uint64_t length_rejects = 0;        ///< 候选帧 length 超限/非法次数
    std::uint64_t seq_gaps = 0;              ///< seq 不连续次数（restart 帧除外）
    std::uint64_t timestamp_regressions = 0; ///< timestamp 回退次数（restart 帧除外）
    std::uint64_t restart_frames = 0;        ///< 带 restart 标志的帧数
};

/**
 * @brief 解码出的完整帧
 * @details payload 为独立副本（不引用解码器内部缓冲），可长期持有/搬运；
 *          envelope.payload 默认为空视图，需要视图时调用 view()。
 *          这样即使 decoded_frame 被 move/拷贝，也不会出现悬垂 string_view。
 */
struct decoded_frame {
    frame_envelope envelope{}; ///< 帧头字段（payload 视图为空）
    std::string payload;       ///< 帧载荷副本

    /// 返回带有效 payload 视图的 envelope（与 payload 字段指向同一副本）
    frame_envelope view() const noexcept {
        frame_envelope copy = envelope;
        copy.payload = std::string_view(payload);
        return copy;
    }
};

/**
 * @brief 流式帧解码器
 * @details 用法：
 * @code
 *   detail::frame_decoder decoder;
 *   while (read(chunk)) {
 *       for (const auto& frame : decoder.feed(chunk)) { ... }
 *   }
 * @endcode
 * 内部半帧缓冲 + 逐字节重同步；对损坏/空洞容错但只统计不抛异常。
 *
 * 性能模型（分块喂入不退化）：
 * - 重同步扫描带游标，每个字节位置只检查一次，不随 feed 次数重扫；
 * - 同一候选位置的整帧 CRC 只做一次（完整候选当场验、未凑齐候选挂起成
 *   「探针」，等数据到齐后验一次，失败即淘汰）；
 * - 前视 CRC 预算按输入字节累积（每次 feed 至少 64 KiB，上限 max_payload+21），
 *   因此总前视开销 ≤ 输入字节数 + 上限，与输入线性相关：1–8 MiB 大帧按 64 KiB
 *   分块喂入也不会出现「每次 feed 重算整段候选 CRC」的 O(n²) 退化。
 *
 * 非线程安全：一个流一个实例。
 */
class DSWY_API frame_decoder {
public:
    /// 帧回调：返回 false 表示调用方不再需要后续帧（feed_into 提前返回）
    using frame_sink = std::function<bool(const frame_envelope&)>;

    /**
     * @brief 构造解码器
     * @param max_payload 允许的最大 payload 长度（默认 8 MiB）；声明长度超限的
     *                    候选帧会被立即拒绝，不会等待其数据
     */
    explicit frame_decoder(std::size_t max_payload = envelope_max_payload_default);

    /**
     * @brief 喂入任意切块的字节并取回本次解出的完整帧
     * @param chunk 输入字节（可为空；内部会拷贝到半帧缓冲）
     * @return 本次解出的帧（payload 为独立副本）；无完整帧时返回空 vector
     */
    std::vector<decoded_frame> feed(std::string_view chunk);

    /**
     * @brief 零拷贝喂入：帧以视图形式回调给 sink
     * @param chunk 输入字节
     * @param sink 回调；payload 视图仅在回调期间有效
     * @details 异常（含调用方抛出的异常）不被吞掉，直接从本函数传播。
     */
    void feed_into(std::string_view chunk, const frame_sink& sink);

    /// 清空半帧缓冲与上一帧状态（统计不清零）
    void reset() noexcept;

    /// 当前统计（只读）
    const decoder_stats& stats() const noexcept { return stats_; }

    /// 尚未成帧的待解析字节数
    std::size_t pending_bytes() const noexcept { return buffer_.size() - head_; }

    /// payload 上限
    std::size_t max_payload() const noexcept { return max_payload_; }

    /// 调整 payload 上限（仅在缓冲为空时调用才有确定语义）
    /// @details 同步夹紧 stall 预算，保证安全阀永远不会小于「一帧完整候选」的字节数，
    ///          避免配置调小 max_payload 后安全阀意外可达、把已部分缓冲的真实帧整段丢弃。
    void set_max_payload(std::size_t max_payload) noexcept {
        max_payload_ = max_payload;
        stall_budget_ = clamp_stall_budget(max_payload, stall_budget_);
    }

    /// pending 预算（字节）：超过该值且前视无果时整段丢弃（安全阀，默认 2×(max_payload+21)）
    std::size_t stall_budget() const noexcept { return stall_budget_; }

    /// 调整 pending 预算（安全阀；正常流不会触发）
    /// @details 夹紧到 max(stall_budget, max_payload + 21)，小于一帧完整候选的预算无效。
    void set_stall_budget(std::size_t bytes) noexcept {
        stall_budget_ = clamp_stall_budget(max_payload_, bytes);
    }

private:
    /// 安全阀下限：一帧完整候选（17 字节头 + payload + 4 字节校验和）
    static constexpr std::size_t clamp_stall_budget(std::size_t max_payload,
                                                    std::size_t budget) noexcept {
        const std::size_t minimum = max_payload + envelope_overhead_size;
        return budget < minimum ? minimum : budget;
    }

    /// 挂起的候选帧：起点已确认像帧头，但数据还没凑齐，等数据到齐后做一次 CRC
    struct probe_candidate {
        std::size_t pos = 0;      ///< 候选帧起点（buffer_ 绝对下标）
        std::size_t required = 0; ///< 凑齐该候选所需的缓冲字节数（pos + 21 + length）
        bool dead = false;        ///< 已排除（CRC 失败或已被 head_ 越过）
    };

    /// 头部字段是否像候选帧（低 4 位为协议版本）
    static bool looks_like_candidate(unsigned char byte) noexcept;
    /// 从 buffer_[from_) 起找下一个候选起点（低 4 位 == 版本号），找不到返回 buffer_.size()
    std::size_t next_candidate(std::size_t from) const noexcept;
    /// 丢弃 [head_, to) 字节并记账（连续丢弃只记 1 次 resync）
    void discard_until(std::size_t to) noexcept;
    /// 前视：先验已凑齐的探针，再从游标增量扫描新候选；返回 true 表示已重同步到有效帧
    bool lookahead();
    /// 对已凑齐的候选位置做一次 CRC；通过返回 true（不改变 head_）
    bool verify_candidate(std::size_t pos);
    /// 登记一个等待数据凑齐的候选（按 required 升序，超上限淘汰最晚凑齐的）
    void add_probe(std::size_t pos, std::size_t required);
    /// 记录一帧的 seq/timestamp 连续性结论（不抛异常）
    void note_continuity(const frame_envelope& frame) noexcept;
    /// 处理半帧缓冲里的所有可解帧
    void process(const frame_sink& sink);
    /// 压缩已消费前缀（避免缓冲无限增长），同步调整前视游标与探针下标
    void compact();

    std::size_t max_payload_;
    std::size_t stall_budget_;
    std::string buffer_;     ///< 半帧缓冲
    std::size_t head_ = 0;   ///< 已消费前缀长度

    std::vector<probe_candidate> probes_; ///< 挂起候选（按 required 升序）
    std::size_t probe_pos_ = 0;           ///< 前视扫描游标（单调前进，不回头）
    std::size_t probe_crc_left_ = 0;      ///< 本次 feed 剩余的前视 CRC 字节预算

    bool in_discard_run_ = false;      ///< 是否处于连续丢弃段（resyncs 每段只记 1 次）
    bool has_previous_ = false;        ///< 是否已有上一帧（用于连续性判定）
    std::uint32_t previous_seq_ = 0;   ///< 上一有效帧 seq
    std::uint64_t previous_timestamp_us_ = 0; ///< 上一有效帧 timestamp

    bool logged_first_resync_ = false; ///< 重同步状态日志是否已打过（避免热路径刷屏）
    bool logged_stall_ = false;        ///< pending 超预算的告警是否已打过
    decoder_stats stats_;
};

} // namespace comm::adb::detail

namespace comm::adb {

/// 使 codec 可直接用于日志与测试断言（由 detail 层提供，公共视图头保持纯数据）
inline std::ostream& operator<<(std::ostream& os, codec c) {
    os << codec_name(c);
    return os;
}

} // namespace comm::adb

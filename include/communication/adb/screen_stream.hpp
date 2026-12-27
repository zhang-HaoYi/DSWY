/**
 * @file screen_stream.hpp
 * @brief adb 屏幕流（screenrecord）后端公共接口
 * @details 屏幕采集三层回退（H.265 → H.264 → PNG 兜底），常驻推流 + 时间上限处理：
 *          - 能力探测：解析 screenrecord --help 判定版本/--size/--time-limit 0
 *            支持，再按偏好顺序「试跑 + 首字节校验」确认真实可用编码；
 *          - 时限策略：help 明示「Set to 0 to remove the time limit」时用 --time-limit 0
 *            无限长 + 看门狗；否则默认 170s（180s 上限减 restart_margin_sec）主动重启；
 *          - 重启：时间到/看门狗（长时间无数据）/EOF/缓冲溢出均触发；重启采用「先停旧进程、
 *            再起新进程（argv 在 spawn 时构建）」的串行策略（实测双录制虽可并存，但串行更稳，
 *            避免设备端编码器冲突）；seq 与 timestamp 继续单调、重启后首帧置 RESTART
 *            标志、参数集随新流正常发出；设备侧实测重启断流约 1.4–4.2s（随设备编码器回收波动）；
 *          - 帧交付：set_frame_sink 回调（payload 视图仅在回调期间有效）或
 *            next_frame(timeout) 有界队列（帧副本，可长期持有）。
 *
 * 线程与并发（C9）：
 * - 一个专用泵线程做阻塞读（read_output(50)），字节进入有界环形缓冲后在同线程内
 *   切 NAL → 封装 envelope；阻塞 IO 不进入 runtime 线程池；
 * - 设置了帧回调时，回调分发优先投递到已初始化的 runtime 线程池，未初始化时
 *   退回专用分发线程（不抛异常），池在关闭窗口内投递失败同样退回专用线程；
 * - stop() 返回后不再有回调；state()/stats()/capability() 可在任意线程调用。
 *
 * 调用约束：start()/stop() 不能在帧回调线程内调用（回调由本类持有并 join 的线程
 * 执行，重入会自我等待）；也不要在线程池 shut_down 之后继续长跑回调分发
 * （池已关闭时投递可能被丢弃，停止流可恢复）。
 *
 * 公共头约束（C2）：本头不包含进程管道/线程池/内存令牌等实现细节头，
 * 实现细节全部收在 detail/ 与 .cpp 中。
 */

#pragma once
// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================


#include "adb_error.hpp"
#include "adb_types.hpp"
#include "envelope_view.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace comm::adb {

/**
 * @brief 屏幕流状态
 * @details 状态转移表见 detail/stream_state.hpp；degraded 表示仍在出帧的降级路径
 *          （PNG 兜底），failed 表示已不可用（需重新 start）。
 */
enum class stream_state : std::uint8_t {
    idle = 0,   ///< 未启动
    starting,   ///< 能力探测/首进程启动中
    streaming,  ///< H.26x 常驻推流中
    restarting, ///< 旧进程已停、新进程启动/切换中（串行重启）
    degraded,   ///< 降级采集（PNG 兜底）中，仍在出帧
    stopping,   ///< stop() 收尾中
    stopped,    ///< 已停止（可再次 start）
    failed      ///< 不可恢复失败（可再次 start 重试）
};

/// stream_state 的短名称（日志/断言用）
inline constexpr const char* stream_state_name(stream_state state) noexcept {
    switch (state) {
        case stream_state::idle: return "idle";
        case stream_state::starting: return "starting";
        case stream_state::streaming: return "streaming";
        case stream_state::restarting: return "restarting";
        case stream_state::degraded: return "degraded";
        case stream_state::stopping: return "stopping";
        case stream_state::stopped: return "stopped";
        case stream_state::failed: return "failed";
        default: return "unknown";
    }
}

/**
 * @brief 屏幕流配置
 * @details 与设备无关的纯参数；adb 路径/序列号由构造 screen_stream 的 adb_config 提供。
 */
struct stream_config {
    /// 编码偏好顺序（默认 H.265 优先 → H.264 → PNG）；探测按该顺序短路，首个可用即止
    std::vector<codec> codec_preference{codec::h265, codec::h264, codec::png};
    int width = 720;                  ///< 采集宽度（默认 720）
    int height = 1280;                ///< 采集高度（默认 1280）
    int bit_rate = 8'000'000;         ///< 目标码率（bit/s，默认 8 Mbps）
    int time_limit_sec = 0;           ///< screenrecord 时限；0 = 自动策略（见 restart_margin_sec）
    int restart_margin_sec = 10;      ///< 自动策略下的提前量：180s 上限 - 该值 = 170s 主动重启
    int watchdog_timeout_ms = 5000;   ///< 看门狗：超过该时长无数据即重启（毫秒）
    int png_interval_ms = 200;        ///< PNG 兜底路径每帧间隔（毫秒）
    std::size_t max_queue_bytes = 16u * 1024u * 1024u; ///< 有界字节缓冲/帧队列上界（默认 16 MiB）
    int max_restarts = 5;             ///< 会话内允许的自动重启次数上限（超过即 failed）
    /// 复用「按 serial + adb_path + size」的能力缓存（默认 true）；关闭后每次 start 重新探测
    bool use_capability_cache = true;
    /// 单帧 payload 上限（默认 8 MiB）；4K PNG 单帧可达 8–12 MiB，需显式调大，
    /// 超限时流会进入 failed 并给出明确 last_error（不会无限丢帧续流）
    std::size_t max_payload_bytes = envelope_max_payload_default;

    /// screenrecord 的 --size 参数值（WIDTHxHEIGHT）
    std::string size_arg() const {
        return std::to_string(width) + "x" + std::to_string(height);
    }
};

/**
 * @brief 设备屏幕采集能力（探测结果，可按 serial 缓存）
 * @details 每个编码都是「未探测 / 已确认支持 / 已确认不支持」三态，用
 *          probed_*（是否已试跑）× supports_*（是否确认可用）表示：
 *          - probed_* = false：未探测，绝不当作「不支持」；
 *          - probed_* = true, supports_* = false：已确认不支持；
 *          - probed_* = true, supports_* = true：已确认支持。
 *          探测按 stream_config::codec_preference 顺序进行：仅为「未探测」的编码补试跑，
 *          首个确认可用即短路（更低位编码保持未探测）。
 */
struct stream_capability {
    std::string screenrecord_version; ///< 解析到的 screenrecord 版本（如 "1.4"；未知为空）
    bool supports_h265 = false;       ///< H.265 已确认支持（首字节为合法 Annex-B 且 NAL 类型合理）
    bool supports_h264 = false;       ///< H.264 已确认支持
    bool supports_png = false;        ///< screencap -p 已确认输出 PNG（签名校验通过）
    bool probed_h265 = false;         ///< 是否已对 H.265 做试跑（false = 未探测，不代表不支持）
    bool probed_h264 = false;         ///< 是否已对 H.264 做试跑
    bool probed_png = false;          ///< 是否已对 PNG 兜底做试跑
    bool help_parsed = false;         ///< 是否已成功解析 --help（版本/时限/尺寸能力有效）
    bool supports_time_limit_zero = false; ///< help 明示 --time-limit 0 可去限时
    bool size_supported = false;      ///< help 列出 --size
    std::string probe_error;          ///< 探测过程中的失败描述（成功时为空或仅含前序失败摘要）

    /// 是否至少有一种「已确认可用」的采集路径
    bool any_supported() const noexcept { return supports_h265 || supports_h264 || supports_png; }

    /// 该编码是否已确认支持
    constexpr bool supported(codec c) const noexcept {
        switch (c) {
            case codec::h265: return supports_h265;
            case codec::h264: return supports_h264;
            case codec::png: return supports_png;
            default: return false;
        }
    }

    /// 该编码是否已试跑过（true 时 supported() 的结论才可信）
    constexpr bool probed(codec c) const noexcept {
        switch (c) {
            case codec::h265: return probed_h265;
            case codec::h264: return probed_h264;
            case codec::png: return probed_png;
            default: return false;
        }
    }

    /// 记录一次试跑结论（probed_* = true，supports_* = 结论）
    void set_probe_result(codec c, bool supported_now) noexcept {
        switch (c) {
            case codec::h265:
                probed_h265 = true;
                supports_h265 = supported_now;
                break;
            case codec::h264:
                probed_h264 = true;
                supports_h264 = supported_now;
                break;
            case codec::png:
                probed_png = true;
                supports_png = supported_now;
                break;
            default:
                break;
        }
    }
};

/**
 * @brief 清除能力缓存
 * @param serial 设备序列号（清除该 serial 名下的缓存）；空串 = 清空全部
 * @details 缓存键为 serial + adb 路径 + 采集尺寸；清除后下次 start 会重新探测。
 */
DSWY_API void clear_capability_cache(const std::string& serial = "");

/**
 * @brief 屏幕流统计快照（只读副本）
 * @details 计数含义：
 *          - frames/bytes/seq_last：成功交付的帧数、payload 字节数、最后一帧 seq；
 *          - restarts：自动重启尝试次数（真正进入重启并启动新进程的次数；因达
 *            max_restarts 上限被拒的那次不计入，last_error 会记录超限原因）；
 *          - drops：显式丢弃计数（帧队列溢出逐帧计 1；字节队列溢出按事件计 1）；
 *          - resyncs：解析层重同步次数（NAL 脏字节/半帧丢弃）；
 *          - current_codec/state/last_error：当前编码、状态与最近一次错误描述。
 */
struct stream_stats {
    std::uint64_t frames = 0;         ///< 已交付帧数
    std::uint64_t bytes = 0;          ///< 已交付 payload 字节数
    std::uint32_t seq_last = 0;       ///< 最后一帧 seq
    std::uint64_t restarts = 0;       ///< 自动重启尝试次数（被上限拒绝的那次不计入）
    std::uint64_t drops = 0;          ///< 显式丢弃计数
    std::uint64_t resyncs = 0;        ///< 解析层重同步次数
    codec current_codec = codec::h264;///< 当前编码格式
    stream_state state = stream_state::idle; ///< 当前状态
    std::string last_error;           ///< 最近一次错误/重启原因（诊断用）
};

/**
 * @brief 单帧副本（next_frame 返回）
 * @details payload 为编码后的码流字节（H.26x 为单个 NAL，含起始码；PNG 为完整 PNG），
 *          envelope.payload 视图指向 payload 字段，可长期持有。
 */
struct frame_data {
    frame_envelope envelope{}; ///< 帧头字段（payload 视图指向本结构 payload）
    std::string payload;       ///< 载荷副本

    /// 带有效 payload 视图的 envelope（与 payload 字段指向同一副本）
    frame_envelope view() const noexcept {
        frame_envelope copy = envelope;
        copy.payload = std::string_view(payload);
        return copy;
    }
};

/**
 * @brief 帧回调
 * @details 回调在分发线程执行（线程池或专用分发线程，见类注释）；
 *          envelope.payload 视图仅在回调期间有效，需要长期持有请拷贝 payload。
 */
using frame_sink = std::function<void(const frame_envelope&)>;

/**
 * @brief adb 屏幕流（PIMPL）
 * @details 典型用法：
 * @code
 *   comm::adb::screen_stream stream(adb_config{});
 *   stream.set_frame_sink([](const comm::adb::frame_envelope& frame) {
 *       // frame.payload 仅在本回调内有效
 *   });
 *   stream.start(stream_config{});
 *   ...
 *   stream.stop();
 * @endcode
 */
class DSWY_API screen_stream {
public:
    /// 未绑定 adb 配置（start 时按 显式 > DSWY_ADB_PATH > PATH 解析 adb，serial 为空）
    screen_stream();

    /**
     * @brief 绑定 adb 配置
     * @param config adb 路径（空 = 按环境变量/PATH 解析）与设备序列号
     */
    explicit screen_stream(adb_config config);

    ~screen_stream();

    screen_stream(screen_stream&&) noexcept;
    screen_stream& operator=(screen_stream&&) noexcept;
    screen_stream(const screen_stream&) = delete;
    screen_stream& operator=(const screen_stream&) = delete;

    /**
     * @brief 启动屏幕流
     * @param config 流配置
     * @return 成功表示泵线程已启动（能力探测与首进程启动在泵线程内同步完成，
     *         探测/首进程失败会进入 failed 并由 stats().last_error 给出原因）；
     *         失败返回 adb 路径/序列号配置错误
     *
     * 注意：重复 start 在 stopped/failed/idle 状态下允许；正在运行或收尾中调用返回
     * adb_error::invalid_state。
     */
    adb_result<void> start(const stream_config& config = stream_config{});

    /**
     * @brief 停止屏幕流（幂等）
     * @details 请求停止并等待泵线程/分发线程退出；返回后不再有帧回调。
     */
    void stop();

    /// 当前状态
    stream_state state() const;

    /// 能力探测结果（start 之前的探测在首次 start 后可用）
    stream_capability capability() const;

    /// 统计快照
    stream_stats stats() const;

    /**
     * @brief 设置帧回调（可在 start 前后调用）
     * @details 设回调时帧由分发线程消费，next_frame() 将不再拿到帧（返回超时）；
     *          未设回调时帧进入有界队列供 next_frame() 取出，队列溢出按「丢最旧帧」
     *          策略丢弃并计入 stats().drops。
     */
    void set_frame_sink(frame_sink sink);

    /**
     * @brief 取出下一帧（有界队列，仅在未设置回调时可用）
     * @param timeout_ms 等待毫秒数；<= 0 表示不等待
     * @return 帧副本；队列空/超时返回 adb_error::timeout
     */
    adb_result<frame_data> next_frame(int timeout_ms = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comm::adb

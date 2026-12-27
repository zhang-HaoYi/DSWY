/**
 * @file screenrecord_backend.hpp
 * @brief screenrecord 屏幕流后端（能力探测、命令构造、可注入进程/时钟、泵与编码管线）
 * @details 本头是 T3 的内部实现面，仅 comm::adb 内部与 tests 使用：
 *
 * - 进程抽象用 std::function 组成的 stream_process_handle（不新增虚基类，C1）；
 *   默认真实实现包 comm::ProcessPipe，测试注入假进程即可离线覆盖全部路径；
 * - 能力探测：screenrecord --help 文本解析 + 按偏好顺序试跑首字节校验
 *   （h265 → h264 → PNG 兜底），结果可按 serial 缓存；
 * - 命令构造：adb 全局参数 + exec-out + screenrecord 参数（size/bit-rate/time-limit/-）
 *   与 PNG 兜底的 exec-out screencap -p；
 * - stream_engine：专用泵线程读字节 → 有界字节环形缓冲 → NAL 切分 → envelope →
 *   有界帧队列 / 回调分发（优先 runtime::thread_pool，未初始化退回专用分发线程）；
 *   时间到/看门狗/EOF/缓冲溢出触发重启，seq 与 timestamp 继续单调、重启首帧置
 *   RESTART 标志；PNG 模式每轮一个进程、每帧一个 envelope（codec=png、keyframe=1）。
 *
 * 约束：
 * - 本头（detail 层）符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *   不 include process_pipe/thread_pool/memory_token，这些实现细节只在 .cpp 中出现；
 * - 一个 stream_engine 实例一个设备一条流；非线程安全的配置只允许在 start 前改。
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


#include "../adb_config.hpp"
#include "../adb_error.hpp"
#include "../adb_types.hpp"
#include "../envelope_view.hpp"
#include "../screen_stream.hpp"
#include "envelope.hpp"
#include "nal.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace comm::adb::detail {

/// 流式读取的单次阻塞时长（毫秒）：泵线程用 read_output(50) 及时 drain，避免
/// ProcessPipe 内部输出缓冲累积到 10MiB 被静默清空。
inline constexpr int k_stream_read_timeout_ms = 50;

/// 读块大小（固定块，BufferPool 用）
inline constexpr std::size_t k_stream_block_size = 64u * 1024u;

/**
 * @brief 流式子进程句柄（函数式抽象）
 * @details 所有成员均为可调用对象；无效句柄的 valid() 为 false。
 *          read_output 语义与 comm::ProcessPipe 一致：阻塞至多 timeout_ms 返回
 *          已到达的字节（可能为空）；is_running 为 false 表示进程已结束。
 */
struct stream_process_handle {
    std::function<std::string(int)> read_output; ///< 读取 stdout（阻塞至多 timeout_ms）
    std::function<std::string(int)> read_error;  ///< 读取 stderr（非阻塞语义，timeout 0）
    std::function<bool()> is_running;            ///< 进程是否仍在运行
    std::function<void()> stop;                  ///< 终止并清理进程（幂等）
    std::function<unsigned long()> exit_code;    ///< 退出码（进程结束后有效）

    /// 句柄是否可用（至少能读与判活）
    bool valid() const noexcept {
        return static_cast<bool>(read_output) && static_cast<bool>(is_running);
    }

    /// 读 stdout（无效句柄返回空串）
    std::string read(int timeout_ms) const {
        return read_output ? read_output(timeout_ms) : std::string();
    }

    /// 读 stderr（无效句柄返回空串）
    std::string read_err(int timeout_ms = 0) const {
        return read_error ? read_error(timeout_ms) : std::string();
    }

    /// 是否仍在运行（无效句柄返回 false）
    bool running() const { return is_running ? is_running() : false; }

    /// 终止并清理（幂等）
    void close() const {
        if (stop) {
            stop();
        }
    }
};

/**
 * @brief 可注入时钟
 * @details now_us 为单调微秒；sleep_ms 用于看门狗/重启退避。默认实现
 *          （stream_clock::steady()）用 std::chrono::steady_clock + std::this_thread::sleep_for。
 */
struct DSWY_API stream_clock {
    std::function<std::uint64_t()> now_us; ///< 单调微秒时钟
    std::function<void(int)> sleep_ms;     ///< 睡眠（毫秒；<=0 立即返回）

    /// 真实时钟实现
    static stream_clock steady();
};

/**
 * @brief 流式进程工厂（可注入）
 * @param executable 可执行文件（真实实现为 adb 路径）
 * @param argv 完整参数（已含 -s serial / exec-out / 设备侧参数）
 * @param read_timeout_hint_ms 单次读取建议阻塞时长（真实实现只用于内部缓冲上限估算）
 */
using stream_process_factory =
    std::function<adb_result<stream_process_handle>(const std::string& executable,
                                                    const std::vector<std::string>& argv,
                                                    int read_timeout_hint_ms)>;

/**
 * @brief 默认进程工厂（真实 comm::ProcessPipe）
 * @details 每次调用创建一个 adb 子进程；读取只经 read_output/read_error，
 *          不使用 ProcessPipe 的 output callback（历史 P2：callback 在锁内执行）。
 */
DSWY_API stream_process_factory make_real_process_factory();

/**
 * @brief 能力探测入口（可注入；引擎在 start 内同步调用一次）
 * @param adb adb 路径与 serial
 * @param config 流配置（只用 size/bit_rate/codec_preference）
 * @param known 已知能力（通常来自缓存，含三态 probed 与 supports 两组标志）；只为
 *             「未探测」的编码补试跑，绝不把未探测当不支持
 * @param clock 时钟（探测超时判定）
 * @param factory 进程工厂
 */
using capability_probe_fn =
    std::function<stream_capability(const adb_config& adb, const stream_config& config,
                                    const stream_capability& known, const stream_clock& clock,
                                    const stream_process_factory& factory)>;

/// 默认能力探测实现：help（合 stdout+stderr）解析 + 按偏好顺序对未探测编码试跑
/// （首个确认可用即短路；已确认不支持的编码不重复试跑）
DSWY_API stream_capability probe_capability(const adb_config& adb, const stream_config& config,
                                            const stream_capability& known,
                                            const stream_clock& clock,
                                            const stream_process_factory& factory);

/**
 * @brief 解析 screenrecord --help 文本，填充版本/--size/--time-limit 0 能力
 * @details 对换行与大小写不敏感（help 文本里 "Set to 0" 与
 *          "to remove the time limit." 被折行，必须先归一化空白）。
 */
DSWY_API void parse_screenrecord_help(const std::string& help_text, stream_capability& capability);

/// 首字节是否为合法 Annex-B（含起始码且紧随的 NAL 类型对该编码合理）
DSWY_API bool looks_like_annex_b(std::string_view head, codec c);

/// 首字节是否为 PNG 签名（89 50 4E 47 0D 0A 1A 0A）
DSWY_API bool looks_like_png(std::string_view head);

/// 构造 adb 全局参数（当前只有 -s <serial>）
DSWY_API std::vector<std::string> adb_global_args(const adb_config& adb);

/**
 * @brief 构造 screenrecord 命令 argv（exec-out，最后一个参数为 '-'）
 * @param time_limit_sec 传给 --time-limit 的秒数（0 = 去限时，仅设备支持时使用）
 */
DSWY_API std::vector<std::string> build_screenrecord_argv(const adb_config& adb,
                                                          const stream_config& config, codec c,
                                                          int time_limit_sec);

/// 构造 PNG 兜底命令 argv（exec-out screencap -p）
DSWY_API std::vector<std::string> build_screencap_argv(const adb_config& adb);

/**
 * @brief 自动时限策略
 * @details time_limit_policy.command_time_limit_sec 是传给 --time-limit 的值；
 *          proactive_restart_sec 是主动重启秒数（0 = 不主动重启，靠看门狗/EOF）。
 */
struct time_limit_policy {
    int command_time_limit_sec = 0; ///< --time-limit 值（0 = 去限时）
    int proactive_restart_sec = 0;  ///< 主动重启秒数（0 = 不主动重启）
};

/**
 * @brief 计算时长策略
 * @details 规则（C6）：
 *          - time_limit_sec > 0：命令用该值，提前 restart_margin_sec 主动重启；
 *          - time_limit_sec == 0 且 help 明示支持 0：命令用 0（去限时），不主动重启；
 *          - 其它：命令用 180 - restart_margin_sec（默认 170），到点主动重启。
 */
DSWY_API time_limit_policy resolve_time_limit(const stream_config& config,
                                              const stream_capability& capability);

/// 能力缓存键：serial + adb 路径 + 采集尺寸（空串表示不缓存）
DSWY_API std::string capability_cache_key(const adb_config& adb, const stream_config& config);

/// 能力缓存（三态：probed_*/supports_* 原样保存；空 key 视为不缓存）
DSWY_API void cache_capability(const std::string& key, const stream_capability& capability);

/// 读取缓存；命中返回 true 并写入 out（可能是部分探测结果，调用方继续补探测）
DSWY_API bool cached_capability(const std::string& key, stream_capability& out);

/// 清空全部能力缓存（单测/设备切换用）
DSWY_API void clear_capability_cache();

/// 按 serial 前缀清除能力缓存（空串 = 清空全部；对应公共 API clear_capability_cache(serial)）
DSWY_API void clear_capability_cache_for_serial(const std::string& serial);

/**
 * @brief 屏幕流引擎（T3 主体）
 * @details 生命周期：start() 同步做能力探测与首进程启动（失败直接返回错误），
 *          随后启动泵线程持续出帧；stop() 停止泵线程/分发并等待退出。
 *
 * 线程模型：
 * - 泵线程：阻塞读取（50ms）→ 有界字节环形缓冲 → 解析（同一线程）→ 帧队列；
 * - 分发：设置回调后，优先把 drain 任务投递到已初始化的 runtime::thread_pool
 *   （单任务互斥，保证帧序），池未初始化或投递抛异常时退回专用分发线程；
 * - 回调在锁外执行；stop() 返回后不再有回调。
 *
 * 丢弃策略：字节缓冲（含解析器滞留）超过 max_queue_bytes 视为队列溢出，显式重启并
 * 计入 drops；帧队列超过 max_queue_bytes 时丢最旧帧并逐帧计入 drops。
 */
class DSWY_API stream_engine {
public:
    /// 启动参数
    struct options {
        adb_config adb;                    ///< adb 路径（已解析）与 serial
        stream_config stream;              ///< 流配置（含 use_capability_cache / max_payload_bytes）
        stream_clock clock;                ///< 时钟（默认 steady）
        stream_process_factory factory;    ///< 进程工厂（默认真实 ProcessPipe）
        capability_probe_fn probe;         ///< 能力探测（默认 probe_capability）
    };

    stream_engine();
    ~stream_engine();

    stream_engine(stream_engine&&) noexcept;
    stream_engine& operator=(stream_engine&&) noexcept;
    stream_engine(const stream_engine&) = delete;
    stream_engine& operator=(const stream_engine&) = delete;

    /// 启动（非法状态/参数返回错误；能力不可用返回 capability_unsupported）
    adb_result<void> start(options opts);

    /// 停止并等待线程退出（幂等）
    void stop();

    /// 泵线程是否在运行
    bool running() const;

    /// 当前状态
    stream_state state() const;

    /// 能力探测结果
    stream_capability capability() const;

    /// 统计快照
    stream_stats stats() const;

    /// 设置帧回调（见类注释）
    void set_frame_sink(frame_sink sink);

    /// 取下一帧（仅在未设置回调时可用）；超时返回 adb_error::timeout
    adb_result<frame_data> next_frame(int timeout_ms);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace comm::adb::detail

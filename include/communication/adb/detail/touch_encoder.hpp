/**
 * @file touch_encoder.hpp
 * @brief 触控事件编码、MOVE 合并分批、探针判定与可靠发送（实现细节）
 * @details 本头是 T4 的协议/可靠性层，仅 comm::adb 内部与 tests 使用：
 *
 * - sendevent 编码：DOWN/MOVE/UP 的 sendevent 命令行（事件码见下方常量）；一个手势
 *   按「DOWN 批 → 若干 MOVE 批 → UP 批」组织，每批由 pack_sendevent_batch 折成一条
 *   sh -c 命令行（这样每批只等一次持久 shell 的 ack，而不是每个 sendevent 一次）；
 * - MOVE 合并：move_merge_window_ms 窗口内的点只保留最后一点（时间戳来自 touch_point）；
 * - input 兜底：tap/swipe/motionevent 的命令构造（每次调用一个 Java 进程，开销记入延迟）；
 * - 探针：sendevent 存在 + shell 在 input 组 + 节点可写 + 试注入 + 实测 ack 成功率，
 *   全部通过才启用 sendevent；结果可按 serial 缓存（probe_result_cache_*）；
 * - touch_sender：批级 ack 可靠性（重发 max_retries 次；手势中途失败强制抬起）、
 *   延迟采样（submit→ack 的 steady 采样，有界 vector）与计数。
 *
 * 约束：detail 符号跨 TU（含单测）使用，以 DSWY_API 导出（非对外承诺 API）；
 *       不 include process_pipe/thread_pool/memory_token；
 *       真实 shell 只在 .cpp 里注入（touch_sender 用函数式 batch_runner，不新增虚基类）。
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
#include "../touch_input.hpp"
#include "touch_device.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace comm::adb::detail {

// ============================================================================
// Linux input 事件常量（linux/input-event-codes.h）
// ============================================================================

inline constexpr int k_ev_syn = 0x00;                  ///< EV_SYN
inline constexpr int k_ev_key = 0x01;                  ///< EV_KEY
inline constexpr int k_ev_abs = 0x03;                  ///< EV_ABS
inline constexpr int k_syn_report = 0x00;              ///< SYN_REPORT
inline constexpr int k_btn_touch = 0x14a;              ///< BTN_TOUCH (330)
inline constexpr int k_abs_mt_slot = 0x2f;             ///< ABS_MT_SLOT (47)
inline constexpr int k_abs_mt_tracking_id = 0x39;      ///< ABS_MT_TRACKING_ID (57)
inline constexpr int k_abs_mt_position_x = 0x35;       ///< ABS_MT_POSITION_X (53)
inline constexpr int k_abs_mt_position_y = 0x36;       ///< ABS_MT_POSITION_Y (54)
inline constexpr int k_abs_mt_pressure = 0x3a;         ///< ABS_MT_PRESSURE (58)，未使用（保留）
inline constexpr int k_max_tracking_id = 60000;        ///< tracking id 循环上限（设备上限 65535）

/// sendevent 设备几何（节点 + 事件码；默认标准 Android 触摸屏事件码）
struct sendevent_geometry {
    std::string node;                        ///< /dev/input/eventN
    int abs_mt_slot = k_abs_mt_slot;         ///< ABS_MT_SLOT 事件码
    int abs_mt_tracking_id = k_abs_mt_tracking_id; ///< ABS_MT_TRACKING_ID 事件码
    int abs_mt_position_x = k_abs_mt_position_x;   ///< ABS_MT_POSITION_X 事件码
    int abs_mt_position_y = k_abs_mt_position_y;   ///< ABS_MT_POSITION_Y 事件码
    int btn_touch = k_btn_touch;             ///< BTN_TOUCH 事件码

    bool valid() const noexcept { return !node.empty(); }
};

/// 单条设备命令（argv）
using touch_command = std::vector<std::string>;

/// 一批命令（一次 ack）
struct gesture_batch {
    std::vector<touch_command> commands; ///< 该批的 sendevent 命令行（按执行顺序）
    std::size_t point_count = 0;         ///< 该批包含的接触点数（DOWN/MOVE/UP 各计 1）
    bool contains_down = false;          ///< 是否包含按下
    bool contains_up = false;            ///< 是否包含抬起
};

/// 一个手势的完整批次序列
struct encoded_gesture {
    std::vector<gesture_batch> batches; ///< 按顺序下发的批次
    std::size_t move_points = 0;        ///< 合并后的 MOVE 点数
    std::size_t dropped_moves = 0;      ///< 合并窗口丢弃的 MOVE 点数

    /// 全部批次的接触点总数
    std::size_t points() const noexcept {
        std::size_t total = 0;
        for (const auto& batch : batches) {
            total += batch.point_count;
        }
        return total;
    }
};

/// 逻辑坐标 → raw 坐标映射函数（实现见 touch_device.hpp 的 make_point_mapper）
using point_mapper = std::function<void(double logical_x, double logical_y, int& raw_x, int& raw_y)>;

// ============================================================================
// sendevent 编码
// ============================================================================

/// 生成 sendevent <node> <type> <code> <value> 命令
DSWY_API touch_command make_sendevent(const sendevent_geometry& geometry, int type, int code,
                                      int value);

/// DOWN 批次：SLOT=0、TRACKING_ID、POSITION_X、POSITION_Y、BTN_TOUCH=1、SYN_REPORT
DSWY_API std::vector<touch_command> encode_down(const sendevent_geometry& geometry, int slot,
                                                int tracking_id, int raw_x, int raw_y);

/// MOVE 批次：POSITION_X、POSITION_Y、SYN_REPORT
DSWY_API std::vector<touch_command> encode_move(const sendevent_geometry& geometry, int raw_x,
                                                int raw_y);

/// UP 批次：BTN_TOUCH=0、TRACKING_ID=-1、SYN_REPORT（强制抬起复用同一序列）
DSWY_API std::vector<touch_command> encode_up(const sendevent_geometry& geometry);

/// 仅一条 SYN_REPORT（探针/无副作用写）
DSWY_API std::vector<touch_command> encode_syn(const sendevent_geometry& geometry);

/**
 * @brief MOVE 点合并
 * @param moves 原始移动点（按时间顺序）
 * @param window_ms 合并窗口（毫秒；<=0 表示不合并）
 * @param dropped 输出被丢弃的点数（可为 nullptr）
 * @return 合并后的点（固定窗口起点：窗口内保留最后一点）
 * @details 时间戳语义（与 touch_point 注释一致）：任一点 ts_us == 0 表示时间戳未提供，
 *          此时不合并、原样返回全部点（避免把整段轨迹压成一点）。
 *          fill_missing_timestamps() 会把缺省时间戳补齐成单调序列，因此走公共 API
 *          （tap/swipe/perform）时总能得到可用的合并判定。
 */
DSWY_API std::vector<touch_point> merge_move_points(const std::vector<touch_point>& moves,
                                                    int window_ms, std::size_t* dropped = nullptr);

/**
 * @brief 补齐手势缺省时间戳（down / moves / up_ts_us）
 * @param gesture 手势（原地修改）
 * @param origin_us 缺省起点（通常为 steady 时钟当前微秒）
 * @param merge_window_ms 当前合并窗口：缺省 MOVE 间隔取 合并窗口 + 1ms，
 *        保证不因缺省时间戳把轨迹点静默合并掉（窗口 <= 0 时用 1ms）
 * @details 只补齐 0 值；已有时间戳保持不变。
 */
DSWY_API void fill_missing_timestamps(touch_input::gesture& gesture, std::uint64_t origin_us,
                                      int merge_window_ms);

/**
 * @brief 规划一个 sendevent 手势的批次序列
 * @param geometry sendevent 设备几何
 * @param config 触控配置（合并窗口 / 批上限）
 * @param tracking_id 本手势的 ABS_MT_TRACKING_ID
 * @param gesture 手势（逻辑坐标；ts_us 为 0 的点不参与合并判定，视为沿用上一点时间）
 * @param mapper 逻辑→raw 映射（nullptr = 直接取整，供纯编码单测）
 * @return 批次序列（DOWN 批 + MOVE 批（≤ batch_max_points 点）+ UP 批）
 */
DSWY_API encoded_gesture plan_sendevent_gesture(const sendevent_geometry& geometry,
                                                const touch_config& config, int tracking_id,
                                                const touch_input::gesture& gesture,
                                                const point_mapper& mapper);

/**
 * @brief 把一批 sendevent 命令行折成一条 shell 命令（sh -c "<cmd1>; <cmd2>; ..."）
 * @details 设备侧仍是逐个 sendevent 进程，但只有一次 shell ack；命令行只由常量与整数
 *          组成（节点路径由 parse 得到并做白名单校验），不含调用方输入。
 */
DSWY_API touch_command pack_sendevent_batch(const gesture_batch& batch);

// ============================================================================
// input 兜底编码（每次调用一个 Java 进程）
// ============================================================================

/// input tap x y（逻辑坐标）
DSWY_API touch_command make_input_tap(int x, int y);

/// input swipe x1 y1 x2 y2 duration_ms（逻辑坐标）
DSWY_API touch_command make_input_swipe(int x1, int y1, int x2, int y2, int duration_ms);

/// input motionevent <DOWN|MOVE|UP> x y（逻辑坐标）
DSWY_API touch_command make_input_motionevent(const std::string& action, int x, int y);

/// input 兜底的 tap 计划：一条 input tap（= 1 个 Java 进程）
DSWY_API encoded_gesture plan_input_tap(int x, int y);

/// input 兜底的 swipe 计划：一条 input swipe（= 1 个 Java 进程）
DSWY_API encoded_gesture plan_input_swipe(int x1, int y1, int x2, int y2, int duration_ms);

/**
 * @brief 规划一个 input 兜底自由手势（每批一条 input motionevent = 一次进程调用）
 * @details 仅用于 perform() 的自由轨迹（tap/swipe 各有单进程专线，见 plan_input_tap/swipe）；
 *          MOVE 点同样按合并窗口合并，减少 Java 进程启动次数；每批 point_count = 1。
 */
DSWY_API encoded_gesture plan_input_gesture(const touch_config& config,
                                            const touch_input::gesture& gesture);

// ============================================================================
// 探针与模式判定
// ============================================================================

/// 探针事实（可注入，便于离线单测）
struct probe_facts {
    bool sendevent_exists = false;    ///< /system/bin/sendevent 存在
    bool shell_in_input_group = false;///< shell 在 input 组（gid 1004）
    bool node_writable = false;       ///< 节点可写（试写 SYN 成功）
    bool injection_ok = false;        ///< 试注入成功（点注入或 SYN 写）
    int samples = 0;                  ///< 实测样本数
    int successes = 0;                ///< 实测成功数
    std::uint64_t per_event_us = 0;   ///< 实测单个 input 事件开销（微秒；成功样本中位数）
};

/// 探针结果
struct probe_result {
    touch_mode mode = touch_mode::input_events; ///< 判定模式
    probe_facts facts;                          ///< 探针事实
    double ack_success_ratio = 0.0;             ///< ack 成功率（samples=0 时为 0）
    std::string reason;                         ///< 降级原因（启用 sendevent 时为空）
};

/**
 * @brief 自适应批参数（按探针实测的每事件开销推导）
 */
struct adaptive_limits {
    std::size_t batch_points = 8;   ///< 实际生效的单批点数上限
    int ack_timeout_ms = 1500;      ///< 实际生效的批 ack 超时
    int force_release_timeout_ms = 2000; ///< 强制抬起用的更宽裕超时
};

/**
 * @brief 计算自适应批参数
 * @param config 触控配置（batch_max_points / ack_timeout_ms / adaptive_batching）
 * @param per_event_us 实测每事件开销（0 = 未测到，严格使用配置值）
 * @return 生效参数：批大小使「批耗时 ≈ 0.6 × 超时」留 40% 余量；超时保证 ≥ 2 × 批耗时 + 200ms；
 *         强制抬起超时始终 ≥ 2000ms（安全动作不能因为激进超时而失败）。
 */
DSWY_API adaptive_limits compute_adaptive_limits(const touch_config& config,
                                                 std::uint64_t per_event_us);

/**
 * @brief 根据探针事实判定模式
 * @param config 触控配置（阈值/样本数）
 * @param reason 输出降级原因（可为 nullptr）
 * @return 达标的全部条件是 sendevent，否则 input_events
 */
DSWY_API touch_mode decide_touch_mode(const probe_facts& facts, const touch_config& config,
                                      std::string* reason);

/// 探针依赖（全部可注入，离线单测无需设备）
struct probe_deps {
    touch_exec exec;                            ///< 一次性命令执行（ls/id/试写）
    std::function<adb_result<std::string>(const std::vector<touch_command>&, int)> write_batch;
                                                ///< 持久 shell 批执行（实测 ack）
    sendevent_geometry geometry;                ///< sendevent 设备几何
    bool injection_point_available = false;     ///< 是否有可用的试注入位置（已映射的 raw）
    int probe_raw_x = 0;                        ///< 试注入 raw X
    int probe_raw_y = 0;                        ///< 试注入 raw Y
};

/**
 * @brief 执行探针（顺序：sendevent 存在 → shell 在 input 组 → 节点可写 →
 *        试注入（allow_probe_injection 时点按注入，否则只写 SYN）→ probe_samples 次批 ack 实测）
 * @param deps 可注入依赖
 * @param config 触控配置
 * @return 探针结果（mode = 判定结果）
 */
DSWY_API probe_result run_probe(const probe_deps& deps, const touch_config& config);

/// 查询缓存的探针结果（按 serial；未缓存返回 false）
DSWY_API bool lookup_probe_cache(const std::string& serial, probe_result& out);

/// 写入探针缓存（按 serial；serial 为空时不缓存）
DSWY_API void store_probe_cache(const std::string& serial, const probe_result& result);

/// 清空探针缓存（serial 为空 = 全部）
DSWY_API void clear_probe_cache(const std::string& serial = "");

// ============================================================================
// 统计与可靠发送
// ============================================================================

/**
 * @brief 触控统计累加器（线程安全；延迟样本有界）
 * @details 延迟在「批 submit → ack 完成」处采样（steady_clock，微秒），只保留最近
 *          k_max_latency_samples 个样本；snapshot() 排序副本算 P50/P95/max。
 *          连续失败计数（成功一批即清零）用于运行时自动降级判据。
 */
struct DSWY_API touch_metrics {
    static constexpr std::size_t k_max_latency_samples = 4096; ///< 延迟样本上限

    mutable std::mutex mutex;              ///< 保护全部字段
    touch_stats counters;                  ///< 计数与最近错误
    std::vector<std::uint32_t> latency_us; ///< 延迟样本（微秒，环形覆盖）

    void record_batch(std::uint32_t latency_us);///< 一批已 ack（batches+1、采样、连续失败清零）
    void record_points(std::size_t points);     ///< 接触点数
    void record_retry();                        ///< 批级重发
    void record_forced_release();               ///< 强制抬起
    void record_failure();                      ///< 失败手势（consecutive_failures+1）
    void record_gesture();                      ///< 成功手势
    void record_tap();                          ///< 成功 tap
    void record_swipe();                        ///< 成功 swipe
    void set_mode(touch_mode mode);             ///< 生效模式
    void set_last_error(std::string error);     ///< 最近错误/降级原因

    /// 连续失败批次数（自动降级判据）
    std::uint64_t consecutive_failures() const;

    /// 统计快照（含 P50/P95/max 与 consecutive_failures）
    touch_stats snapshot() const;
};

/// 批执行器（可注入；真实实现包 shell_session::run_batch，每批一次 ack）
using batch_runner = std::function<adb_result<std::string>(const std::vector<touch_command>& commands,
                                                          int timeout_ms)>;

/**
 * @brief 触控后端（一次性命令 + 持久 shell 批执行）
 * @details 把「真实 adb」与「测试注入」统一成一个函数式句柄：touch_input 只依赖本结构，
 *          因此连接/探针/手势/降级等逻辑可以完全离线单测（注入 fake exec/batch）。
 */
struct touch_backend {
    touch_exec exec;                  ///< 一次性命令（ls/id/试写/发现/dumpsys）
    batch_runner batch;               ///< 持久 shell 批执行（每批一次 ack）
    std::function<void()> close;      ///< 释放底层进程/会话（幂等）
    std::function<std::uint64_t()> last_write_us; ///< 最近一次命令写入 stdin 的耗时（诊断，可空）
    bool shell_ready = false;         ///< 持久 shell 是否就绪（sendevent 路径必需）

    bool valid() const noexcept {
        return static_cast<bool>(exec) && static_cast<bool>(batch);
    }
};

/// 后端工厂（可注入；用于离线单测）
using touch_backend_factory = std::function<adb_result<touch_backend>(const adb_config& adb)>;

/// 真实后端（adb_transport + 持久 shell；shell 退出时自动重开一次）
DSWY_API adb_result<touch_backend> make_real_touch_backend(const adb_config& adb);

/// 设置测试用后端工厂（空 = 恢复真实实现；仅测试使用）
DSWY_API void set_touch_backend_factory_for_testing(touch_backend_factory factory);

/// 当前是否安装了测试后端工厂
DSWY_API bool has_touch_backend_factory();

/// 取出当前测试后端工厂（未安装时返回空 function）
DSWY_API touch_backend_factory get_touch_backend_factory();

/**
 * @brief 可靠发送器：按批下发 + ack 重试 + 手势中途失败强制抬起 + 延迟采样
 * @details 语义：
 *          - 每批调用一次 batch_runner（= 一次 shell ack），超时/失败按 max_retries 重发；
 *          - 只要已经尝试过按下（含超时未确认），任何后续失败都会先发「强制抬起」批次
 *            （BTN_TOUCH 0 + tracking -1 + SYN），避免设备侧指针卡住，然后返回错误；
 *          - 强制抬起使用独立的宽裕超时（force_release_timeout_ms）：若它仍未确认，
 *            错误信息写成「强制抬起未确认（可能已生效，请查 TouchStates）」，因为事件
 *            往往已经写入内核，只是 ack 没回来；
 *          - 成功批次的 submit→ack 时间写入 metrics（失败批不采样，避免把超时算进分布）。
 */
class DSWY_API touch_sender {
public:
    struct options {
        touch_config config;                        ///< 触控配置（max_retries/ack_timeout_ms）
        batch_runner shell;                         ///< 批执行器（必填）
        /// 批次 → shell 命令（空 = sendevent 打包成 sh -c；input 模式传恒等打包）
        std::function<std::vector<touch_command>(const gesture_batch&)> pack;
        std::function<gesture_batch()> forced_release; ///< 强制抬起批次工厂（可为空）
        std::function<std::uint64_t()> now_us;      ///< 单调微秒时钟（空 = steady_clock）
        touch_metrics* metrics = nullptr;           ///< 统计累加器（可为空）
        /// 强制抬起专用超时（0 = max(config.ack_timeout_ms, 2000)）：
        /// 安全动作不能用激进超时，否则设备侧指针可能真卡住
        int force_release_timeout_ms = 0;
    };

    explicit touch_sender(options options);

    /// 发送一个手势（失败时先强制抬起再返回错误）
    adb_result<void> send(const encoded_gesture& plan);

    /// 主动强制抬起（供上层在异常路径补救；失败也返回错误但不重试）
    adb_result<void> force_release();

    /// 已发送的批次数量（诊断/测试）
    std::size_t sent_batches() const { return sent_batches_; }

private:
    adb_result<std::string> run_with_retry(const gesture_batch& batch, int timeout_ms);
    int effective_force_release_timeout_ms() const;
    std::uint64_t now_us() const;

    options options_;
    std::size_t sent_batches_ = 0;
};

} // namespace comm::adb::detail

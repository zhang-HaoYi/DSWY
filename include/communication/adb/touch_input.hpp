/**
 * @file touch_input.hpp
 * @brief adb 单指触控推流公共接口（sendevent 优先、input 兜底、ack 可靠）
 * @details 触控推流分两条路径（探针自动选择，input 兜底永不移除）：
 *
 * - sendevent 路径：直接向 /dev/input/eventN 写 Linux input 事件
 *   （DOWN = SLOT(47)/TRACKING_ID(57)/POSITION_X(53)/POSITION_Y(54)/BTN_TOUCH(330)/SYN_REPORT，
 *   MOVE = 53/54/SYN，UP = BTN_TOUCH 0 + TRACKING_ID -1 + SYN）。
 *   逻辑坐标先按「面板尺寸 + rotation」换算到 raw，再按设备 ABS_MT 范围映射；
 *   MOVE 点按 move_merge_window_ms 合并（窗口内保留最后一点），按 batch_max_points 分批，
 *   每批只等一次持久 shell 的 ack（设备侧仍是逐个 sendevent 进程）；
 *   超时/失败按 max_retries 重发；手势中途失败会强制抬起
 *   （BTN_TOUCH 0 + tracking -1 + SYN，使用独立且更宽裕的超时），避免设备侧指针卡住。
 * - input 兜底路径：tap → input tap x y、swipe → input swipe x1 y1 x2 y2 duration
 *   （各一个 Java 进程）；自由手势 perform() → input motionevent DOWN/MOVE/UP（每点一个进程）。
 *   每次进程调用的开销都计入延迟样本；该路径不需要坐标映射（input 用逻辑坐标）。
 *
 * 探针（仅 touch_mode::auto_detect）：sendevent 存在 + shell 在 input 组 + 节点可写 +
 * 试注入成功，再实测 probe_samples 次批 ack，成功率 ≥ probe_success_ratio 才启用
 * sendevent；否则降级 input_events 并把原因写进 touch_stats::last_error 与
 * touch_probe_report::reason。探针同时实测「单个 input 事件开销」，用于
 * adaptive_batching 自动收紧批大小/超时；探针只缓存成功（sendevent 可用）的结果，
 * 失败/降级结果不缓存，避免一次瞬时失败长期生效（clear_touch_probe_cache 可清除）。
 *
 * 默认值与参考设备（127.0.0.1:16480 MuMu 模拟器）实测：
 * - 默认 batch_max_points = 8、ack_timeout_ms = 1500 即开箱可用，无需特殊参数；
 * - 该模拟器单个 sendevent 进程约 27–36ms（进程启动约 13ms + 设备侧同步写 10–23ms），
 *   8 点 MOVE 批 = 24 个事件 ≈ 650ms < 1500ms；adaptive_batching 会按探针实测的
 *   每事件开销继续收紧（见 touch_probe_report::effective_batch_points）；
 * - 因此端到端延迟受设备侧 sendevent 进程开销支配：库侧把一批命令写入 shell stdin
 *   只需数微秒（shell_session::last_write_us），剩余时间几乎全部花在设备执行事件上。
 *   方案目标 P50≤5ms / P95≤15ms 针对 USB/真机；模拟器上 P50 实测在数百毫秒量级，
 *   属设备特性，不通过改库架构去追。
 * - 连续批 ack 失败达到 degrade_after_failures 次会自动降级到 input_events 并写 last_error，
 *   运行时不会一直失败。
 *
 * 日志（C13）：热路径不逐点打日志；只在连接/模式判定/降级/强制抬起/失败时打点，同类限流。
 *
 * 公共头约束（C2）：本头不包含进程管道/线程池/内存令牌等实现细节头，实现细节全部收在
 * detail/ 与 .cpp 中；坐标映射与设备发现也只在 detail 中（不暴露 raw 细节给调用方）。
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

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace comm::adb {

/**
 * @brief 接触点（逻辑坐标：左上原点，单位 px，取当前屏幕朝向下的显示坐标）
 * @details 字段语义：
 *          - ts_us：单调微秒时间戳（steady 时钟），只用于 MOVE 合并窗口判定。
 *            0 表示「未提供时间戳」：此时 perform() 会按「合并窗口 + 1ms」合成单调
 *            时间戳以保证轨迹点不被静默丢弃；直接调用 detail 的规划函数时，
 *            任一点 ts_us == 0 会关闭 MOVE 合并（保留全部点）。
 *          - pointer_id：单指恒为 0；为二期多指预留（当前实现只使用 0 号指针）。
 */
struct touch_point {
    double x = 0.0;           ///< 逻辑 X（px）
    double y = 0.0;           ///< 逻辑 Y（px）
    std::uint64_t ts_us = 0;  ///< 事件时间戳（微秒，单调；0 = 未提供）
    std::uint8_t pointer_id = 0; ///< 指针 id（单指恒 0，二期多指预留）
};

/**
 * @brief 触控注入模式
 * @details auto_detect = 探针决定；sendevent = 强制 sendevent（探针失败则 connect 报错）；
 *          input_events = 强制 input 兜底（不做设备发现）。
 */
enum class touch_mode : std::uint8_t {
    auto_detect = 0, ///< 探针自动选择（默认）
    sendevent = 1,   ///< 强制 sendevent
    input_events = 2 ///< 强制 input 兜底
};

/// touch_mode 的短名称（日志/断言用）
inline constexpr const char* touch_mode_name(touch_mode mode) noexcept {
    switch (mode) {
        case touch_mode::auto_detect: return "auto_detect";
        case touch_mode::sendevent: return "sendevent";
        case touch_mode::input_events: return "input_events";
        default: return "unknown";
    }
}

/**
 * @brief 触控推流配置
 * @details 默认值按参考模拟器（127.0.0.1:16480，单事件约 27–36ms）标定：开箱即可跑 swipe，
 *          不需要把 ack_timeout_ms 调大或把 batch_max_points 调小。
 */
struct touch_config {
    std::string serial;                     ///< 绑定设备序列号（空 = 不追加 -s）
    /// adb 可执行文件绑定（空 = 按「显式 > DSWY_ADB_PATH > PATH」解析）。
    /// 经 adb_session::touch() 创建时自动继承会话已解析的路径（C8：显式路径优先，
    /// 避免 PATH 中另一个 adb 被静默使用）；显式填了但无效时 connect 直接报错，不回退。
    std::string adb_path;
    touch_mode mode = touch_mode::auto_detect; ///< 注入模式
    int move_merge_window_ms = 8;           ///< MOVE 合并窗口（毫秒；<=0 关闭合并）
    int batch_max_points = 8;               ///< 单个 sendevent 批最多接触点数（参考模拟器 8 点 ≈ 650ms）
    int ack_timeout_ms = 1500;              ///< 单批等待 shell ack 的超时（毫秒）
    int probe_samples = 20;                 ///< 探针实测批 ack 的样本数
    double probe_success_ratio = 1.0;       ///< 探针启用 sendevent 的最低 ack 成功率
    bool allow_probe_injection = true;      ///< 探针是否允许真实试注入（false = 只写无副作用 SYN）
    int max_retries = 1;                    ///< 单批 ack 失败后的重发次数
    /// rotation 覆盖：-1 = 自动探测；0/90/180/270 = 强制（探测失败或结果可疑时使用）
    int rotation_override = -1;
    bool use_probe_cache = true;            ///< 是否复用按 serial 缓存的「成功」探针结果
    /// 按探针实测的每事件开销自动收紧批大小/超时（默认开；关闭后严格使用上面两个值）
    bool adaptive_batching = true;
    /// 连续批 ack 失败达到该次数即自动降级 input_events（0 = 不自动降级）
    int degrade_after_failures = 3;
};

/**
 * @brief 触控统计快照（只读副本）
 * @details 计数含义：
 *          - gestures：成功完成的手势数（perform/tap/swipe 成功返回计数）；
 *          - taps/swipes：成功的 tap/swipe 调用数；
 *          - points：已下发的接触点数（DOWN/MOVE/UP 各计 1，MOVE 为合并后的点数）；
 *          - batches：已 ack 的批次（sendevent 一批一次；input 模式每次进程调用算 1 批）；
 *          - retries：批级重发次数；
 *          - forced_releases：强制抬起次数（手势中途失败后的抢救抬起，含未确认的尝试）；
 *          - failures：失败的手势数（返回错误）；
 *          - consecutive_failures：当前连续失败批次数（成功一批即清零；自动降级判据）；
 *          - p50_us/p95_us/max_us：每批 submit→ack 延迟（微秒；最近若干批的样本）；
 *          - active_mode/last_error：当前生效模式与最近一次错误/降级原因。
 */
struct touch_stats {
    std::uint64_t gestures = 0;       ///< 成功手势数
    std::uint64_t taps = 0;           ///< 成功 tap 数
    std::uint64_t swipes = 0;         ///< 成功 swipe 数
    std::uint64_t points = 0;         ///< 已下发接触点数
    std::uint64_t batches = 0;        ///< 已 ack 批次数
    std::uint64_t retries = 0;        ///< 批级重发次数
    std::uint64_t forced_releases = 0;///< 强制抬起次数（含未确认尝试）
    std::uint64_t failures = 0;       ///< 失败手势数
    std::uint64_t consecutive_failures = 0; ///< 连续失败批次数
    double p50_us = 0.0;              ///< 延迟 P50（微秒）
    double p95_us = 0.0;              ///< 延迟 P95（微秒）
    double max_us = 0.0;              ///< 最大延迟（微秒）
    touch_mode active_mode = touch_mode::auto_detect; ///< 当前生效模式
    std::string last_error;           ///< 最近一次错误/降级原因（诊断用）
};

/**
 * @brief 探针报告（设备发现 + 模式判定结果，诊断用）
 * @details 由 connect() 填充；reason 说明为何降级（启用 sendevent 时为空）。
 *          per_event_us / effective_* 是自适应批处理的实际生效值，便于现场核对。
 */
struct touch_probe_report {
    touch_mode mode = touch_mode::input_events; ///< 判定出的模式
    bool sendevent_exists = false;              ///< /system/bin/sendevent 存在
    bool shell_in_input_group = false;          ///< shell 在 input 组（gid 1004）
    bool node_writable = false;                 ///< 触摸节点可写（试写 SYN 成功）
    bool injection_ok = false;                  ///< 试注入成功
    double ack_success_ratio = 0.0;             ///< 探针批 ack 成功率
    int samples = 0;                            ///< 探针样本数
    int successes = 0;                          ///< 探针成功样本数
    std::uint64_t per_event_us = 0;             ///< 实测单个 input 事件开销（微秒；中位数）
    int effective_batch_points = 0;             ///< 自适应后实际生效的批点数上限
    int effective_ack_timeout_ms = 0;           ///< 自适应后实际生效的批 ack 超时
    std::string device_node;                    ///< /dev/input/eventN
    std::string device_name;                    ///< 设备名（getevent -pl 里的 name）
    int raw_min_x = 0;                          ///< ABS_MT_POSITION_X 最小值
    int raw_max_x = 0;                          ///< ABS_MT_POSITION_X 最大值
    int raw_min_y = 0;                          ///< ABS_MT_POSITION_Y 最小值
    int raw_max_y = 0;                          ///< ABS_MT_POSITION_Y 最大值
    int panel_width = 0;                        ///< 面板（自然朝向）宽度
    int panel_height = 0;                       ///< 面板（自然朝向）高度
    int logical_width = 0;                      ///< 当前逻辑显示宽度
    int logical_height = 0;                     ///< 当前逻辑显示高度
    int rotation = 0;                           ///< 0/90/180/270
    std::string rotation_source;                ///< rotation 来源（dumpsys input / window displays / override）
    std::string reason;                         ///< 降级/失败原因（启用 sendevent 时为空）
};

/**
 * @brief 单指触控推流（PIMPL）
 * @details 典型用法（全部使用默认值，参考模拟器上可直接跑通）：
 * @code
 *   comm::adb::touch_config config;
 *   config.serial = "127.0.0.1:16480";
 *   config.adb_path = "E:/cmd/ADB/adb.exe";   // 可选；空 = 显式 > DSWY_ADB_PATH > PATH
 *   comm::adb::touch_input input(config);
 *   if (!input.connect().ok()) { ... }
 *   input.tap(540, 960);
 *   input.swipe(400, 800, 800, 800, 300);
 *   const comm::adb::touch_stats stats = input.stats();   // p50_us/p95_us/batches
 *   input.stop();
 * @endcode
 *
 * 线程与并发：所有公开接口内部串行化（同一实例可被多线程调用但不会并发下发），
 * stats()/active_mode()/probe() 只读快照。connect() 幂等；stop() 幂等。
 */
class DSWY_API touch_input {
public:
    /**
     * @brief 单指手势（down + moves + up）
     * @details down 为按下点；moves 为移动点序列（ts_us 用于合并窗口，缺省时由实现补齐）；
     *          up_ts_us 为抬起时间戳（微秒，0 = 由实现补齐）——只作为手势时间轴记录与
     *          统计口径，当前实现不按它 sleep（避免人为拉长延迟）。
     */
    struct gesture {
        touch_point down;                 ///< 按下点
        std::vector<touch_point> moves;   ///< 移动点（按时间顺序）
        std::uint64_t up_ts_us = 0;       ///< 抬起时间戳（微秒）
    };

    /// 默认配置（serial 空、auto_detect）
    touch_input();

    /**
     * @brief 绑定触控配置
     * @param config 模式/合并窗口/批上限/探针参数等（默认值见 touch_config）
     */
    explicit touch_input(touch_config config);

    ~touch_input();

    touch_input(touch_input&&) noexcept;
    touch_input& operator=(touch_input&&) noexcept;
    touch_input(const touch_input&) = delete;
    touch_input& operator=(const touch_input&) = delete;

    /**
     * @brief 连接设备：解析 adb 路径、启动持久 shell、发现触摸设备与屏幕几何、跑探针
     * @return 成功表示可以开始下发手势；显式 sendevent 模式在探针/发现失败时返回错误
     *         （auto_detect 会降级到 input_events 并在 probe().reason 说明原因）
     *
     * adb 路径解析顺序：touch_config::adb_path（显式）> DSWY_ADB_PATH > PATH；
     * 显式路径无效时直接返回错误（不回退）。adb_session::touch() 会把会话已解析的
     * 路径填入 adb_path，因此触控与同一会话的命令/文件操作始终使用同一个 adb。
     *
     * 注意：显式 input_events 模式跳过设备发现（不需要 raw 映射）。
     */
    adb_result<void> connect();

    /**
     * @brief 单点点按（逻辑坐标）
     * @param x 逻辑 X（px，左上原点，当前屏幕朝向）
     * @param y 逻辑 Y（px）
     * @details sendevent 模式 = DOWN 批 + UP 批；input 兜底 = 一条 input tap（1 个进程）。
     */
    adb_result<void> tap(double x, double y);

    /**
     * @brief 直线滑动（逻辑坐标）
     * @param x1,y1 起点；x2,y2 终点；duration_ms 滑动时长（毫秒，内部按约 10ms 采样）
     * @details sendevent 模式 = DOWN + 若干 MOVE 批 + UP；input 兜底 = 一条 input swipe（1 个进程）。
     */
    adb_result<void> swipe(double x1, double y1, double x2, double y2, int duration_ms);

    /**
     * @brief 下发自由手势（down + moves + up）
     * @param gesture 手势内容（逻辑坐标 + 时间戳）
     * @details sendevent 模式 = DOWN + MOVE 批 + UP；input 兜底 = input motionevent
     *          序列（每个点一个进程，仅自由轨迹使用）。
     */
    adb_result<void> perform(const gesture& gesture);

    /// 统计快照
    touch_stats stats() const;

    /// 当前生效模式（connect 之前为配置值/auto_detect；自动降级后会变为 input_events）
    touch_mode active_mode() const;

    /// 是否已连接
    bool connected() const;

    /// 探针报告（connect 之后有效）
    touch_probe_report probe() const;

    /// 断开连接并清理底层会话（幂等；可再次 connect）
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/**
 * @brief 清除触控探针缓存
 * @param serial 设备序列号（清除该 serial 名下缓存）；空串 = 清空全部
 * @details 只缓存「探针成功 → sendevent 可用」的正结果，失败/降级结果不入缓存；
 *          设备权限或 SELinux 变化后可用本函数强制重新探测。
 */
DSWY_API void clear_touch_probe_cache(const std::string& serial = "");

} // namespace comm::adb

/**
 * @file touch_input.cpp
 * @brief adb 单指触控推流公共接口实现（PIMPL 转发到 detail 编码/发送层）
 * @details 本文件包含：
 *          - detail::make_real_touch_backend：真实 adb 后端（adb_transport + 持久 shell，
 *            shell 退出时自动重开一次）；
 *          - touch_input::Impl：连接/发现/探针/自适应批参数/模式选择/自动降级/手势下发。
 *          测试可通过 detail::set_touch_backend_factory_for_testing 注入假后端，
 *          从而在无设备环境下覆盖公共 API 的全部路径。
 */

#include "communication/adb/touch_input.hpp"

#include "communication/adb/adb_config.hpp"
#include "communication/adb/detail/touch_device.hpp"
#include "communication/adb/detail/touch_encoder.hpp"
#include "communication/adb/detail/transport.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace comm::adb {
namespace {

using steady_clock = std::chrono::steady_clock;

/// 当前单调微秒
std::uint64_t now_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(steady_clock::now().time_since_epoch())
            .count());
}

/// 同类日志限流（C13：热路径/重试循环不得逐次刷屏）
bool should_log(const char* key, int window_ms) {
    static std::mutex mutex;
    static std::map<std::string, steady_clock::time_point> last_logged;
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = steady_clock::now();
    const auto window = std::chrono::milliseconds(window_ms > 0 ? window_ms : 1000);
    auto it = last_logged.find(key);
    if (it != last_logged.end() && now - it->second < window) {
        return false;
    }
    last_logged[key] = now;
    return true;
}

/// 取整逻辑坐标并钳到 >= 0（input 兜底路径用；input 用逻辑坐标，不做 raw 映射）
int logical_to_input(double value) {
    const double rounded = std::round(value);
    if (rounded <= 0.0) {
        return 0;
    }
    return static_cast<int>(rounded);
}

/// 生成 tap 手势
touch_input::gesture make_tap_gesture(double x, double y, std::uint64_t origin_us) {
    touch_input::gesture gesture;
    gesture.down = touch_point{x, y, origin_us};
    gesture.up_ts_us = origin_us + 10000;
    return gesture;
}

/// 生成直线 swipe 手势（约 10ms 采样一步）
touch_input::gesture make_swipe_gesture(double x1, double y1, double x2, double y2, int duration_ms,
                                        std::uint64_t origin_us) {
    touch_input::gesture gesture;
    int duration = duration_ms;
    if (duration < 1) {
        duration = 1;
    }
    if (duration > 10000) {
        duration = 10000;
    }
    const int steps = std::max(2, std::min(120, duration / 10));
    gesture.down = touch_point{x1, y1, origin_us};
    for (int index = 1; index <= steps; ++index) {
        const double t = static_cast<double>(index) / static_cast<double>(steps);
        touch_point point;
        point.x = x1 + (x2 - x1) * t;
        point.y = y1 + (y2 - y1) * t;
        point.ts_us = origin_us + static_cast<std::uint64_t>(t * duration * 1000.0);
        gesture.moves.push_back(point);
    }
    gesture.up_ts_us = origin_us + static_cast<std::uint64_t>(duration) * 1000ull;
    return gesture;
}

/// input 兜底批执行器：每条命令一次 adb 进程（= 一次 Java 启动，开销计入延迟样本）
detail::batch_runner make_input_batch_runner(const detail::touch_backend* backend) {
    return [backend](const std::vector<detail::touch_command>& commands,
                     int) -> adb_result<std::string> {
        if (backend == nullptr || !backend->exec) {
            return adb_result<std::string>::failure(adb_error::adb_path_invalid,
                                                    "触控后端未就绪");
        }
        std::string collected;
        for (const auto& command : commands) {
            auto result = backend->exec(command);
            if (!result.ok()) {
                return adb_result<std::string>::failure(result.error(), result.message());
            }
            collected += result.value().out;
        }
        return adb_result<std::string>::success(std::move(collected));
    };
}

/// input 模式的批次包装（每条命令已经是完整的 input 调用，无需再打包）
std::vector<detail::touch_command> identity_pack(const detail::gesture_batch& batch) {
    return batch.commands;
}

} // namespace

// ============================================================================
// detail::make_real_touch_backend（真实 adb 后端）
// ============================================================================

namespace detail {
namespace {

/// 真实后端持有者：transport + 持久 shell（backend 的函数对象共享它）
struct real_backend_holder {
    std::shared_ptr<adb_transport> transport;
    std::shared_ptr<shell_session> shell;
};

} // namespace

adb_result<touch_backend> make_real_touch_backend(const adb_config& adb) {
    auto created = adb_transport::create(adb);
    if (!created.ok()) {
        return adb_result<touch_backend>::failure(created.error(), created.message());
    }
    auto holder = std::make_shared<real_backend_holder>();
    holder->transport = std::make_shared<adb_transport>(std::move(created.value()));
    holder->shell = std::make_shared<shell_session>();

    touch_backend backend;
    backend.exec = [holder](const std::vector<std::string>& argv)
        -> adb_result<touch_exec_result> {
        auto result = holder->transport->exec(argv);
        if (!result.ok()) {
            return adb_result<touch_exec_result>::failure(result.error(), result.message());
        }
        touch_exec_result value;
        value.exit_code = static_cast<long>(result.value().exit_code);
        value.out = result.value().out;
        value.err = result.value().err;
        return adb_result<touch_exec_result>::success(std::move(value));
    };
    backend.batch = [holder](const std::vector<touch_command>& commands,
                             int timeout_ms) -> adb_result<std::string> {
        // shell 已退出（ack 超时耗尽/设备侧被杀）时重开一次再重发：
        // 否则后续批（尤其是手势中途失败后的强制抬起）会全部落在 dead session 上。
        if (!holder->shell->running()) {
            auto restarted = holder->shell->start(*holder->transport);
            if (!restarted.ok()) {
                return adb_result<std::string>::failure(adb_error::shell_not_running,
                                                        "持久 shell 未运行且重开失败: " +
                                                            restarted.message());
            }
        }
        auto result = holder->shell->run_batch(commands, timeout_ms);
        if (result.ok() || result.error() != adb_error::shell_not_running) {
            return result;
        }
        auto restarted = holder->shell->start(*holder->transport);
        if (!restarted.ok()) {
            return result;
        }
        if (should_log("touch_shell_reopen", 1000)) {
            print(MES::_war, "<adb> 触控：持久 shell 已退出，重开会话后重发当前批");
        }
        return holder->shell->run_batch(commands, timeout_ms);
    };
    backend.close = [holder]() {
        if (holder->shell) {
            holder->shell->close();
        }
    };
    backend.last_write_us = [holder]() { return holder->shell->last_write_us(); };

    auto started = holder->shell->start(*holder->transport);
    backend.shell_ready = started.ok();
    if (!backend.shell_ready) {
        if (should_log("touch_shell_fail", 1000)) {
            print(MES::_war, "<adb> 触控：持久 shell 启动失败，sendevent 路径不可用: " +
                                 started.message());
        }
    }
    return adb_result<touch_backend>::success(std::move(backend));
}

} // namespace detail

// ============================================================================
// touch_input::Impl
// ============================================================================

struct touch_input::Impl {
    touch_config config;
    touch_config effective;      ///< 自适应后的实际生效参数
    touch_mode mode = touch_mode::auto_detect;
    bool connected = false;
    mutable std::mutex mutex;

    detail::touch_backend backend;
    detail::touch_metrics metrics;
    detail::touch_geometry geometry;
    touch_probe_report report;
    std::unique_ptr<detail::touch_sender> sender;

    int force_release_timeout_ms = 2000;
    int tracking_id_counter = 0;
    int last_logical_x = 0;
    int last_logical_y = 0;

    Impl() {
        effective = config;
        report.effective_batch_points = config.batch_max_points;
        report.effective_ack_timeout_ms = config.ack_timeout_ms;
    }

    /// 下一个 ABS_MT_TRACKING_ID（1..k_max_tracking_id 循环）
    int next_tracking_id() {
        tracking_id_counter = (tracking_id_counter % detail::k_max_tracking_id) + 1;
        return tracking_id_counter;
    }

    /// 应用自适应批参数（per_event_us = 0 时退回配置值）
    void apply_adaptive_limits(std::uint64_t per_event_us) {
        const detail::adaptive_limits limits =
            detail::compute_adaptive_limits(config, per_event_us);
        effective = config;
        effective.batch_max_points = static_cast<int>(limits.batch_points);
        effective.ack_timeout_ms = limits.ack_timeout_ms;
        force_release_timeout_ms = limits.force_release_timeout_ms;
        report.per_event_us = per_event_us;
        report.effective_batch_points = effective.batch_max_points;
        report.effective_ack_timeout_ms = effective.ack_timeout_ms;
    }

    /// 装配发送器（按当前模式）
    void build_sender() {
        detail::touch_sender::options options;
        options.config = effective;
        options.metrics = &metrics;
        options.force_release_timeout_ms = force_release_timeout_ms;
        if (mode == touch_mode::sendevent) {
            detail::sendevent_geometry sendevent;
            sendevent.node = geometry.device.node;
            options.shell = backend.batch;
            options.forced_release = [sendevent]() {
                detail::gesture_batch batch;
                batch.commands = detail::encode_up(sendevent);
                batch.point_count = 1;
                batch.contains_up = true;
                return batch;
            };
        } else {
            options.shell = make_input_batch_runner(&backend);
            options.pack = identity_pack;
            Impl* self = this;
            options.forced_release = [self]() {
                detail::gesture_batch batch;
                batch.commands.push_back(
                    detail::make_input_motionevent("UP", self->last_logical_x, self->last_logical_y));
                batch.point_count = 1;
                batch.contains_up = true;
                return batch;
            };
        }
        sender = std::make_unique<detail::touch_sender>(std::move(options));
    }

    /// 记录一次手势内的最后逻辑点（input 模式强制抬起用）
    void remember_last_point(const gesture& touch_gesture) {
        const touch_point& last =
            touch_gesture.moves.empty() ? touch_gesture.down : touch_gesture.moves.back();
        last_logical_x = logical_to_input(last.x);
        last_logical_y = logical_to_input(last.y);
    }

    /// 关闭底层后端（幂等）
    void release_backend() {
        if (sender) {
            sender.reset();
        }
        if (backend.close) {
            backend.close();
        }
        backend = detail::touch_backend{};
        connected = false;
    }

    /// 运行时自动降级：连续批 ack 失败达到阈值后切到 input_events（并记录原因）
    void maybe_degrade_after_failure() {
        if (mode != touch_mode::sendevent || config.degrade_after_failures <= 0) {
            return;
        }
        const std::uint64_t failures = metrics.consecutive_failures();
        if (failures < static_cast<std::uint64_t>(config.degrade_after_failures)) {
            return;
        }
        const std::string reason = "连续 " + std::to_string(failures) +
                                   " 次批 ack 失败，已自动降级 input_events（原 sendevent）";
        mode = touch_mode::input_events;
        report.mode = mode;
        report.reason = reason;
        metrics.set_mode(mode);
        metrics.set_last_error(reason);
        if (sender) {
            sender.reset();
        }
        build_sender();
        if (should_log("touch_auto_degrade", 1000)) {
            print(MES::_war, "<adb> 触控" + reason);
        }
    }

    adb_result<void> degrade_to_input(const std::string& reason) {
        mode = touch_mode::input_events;
        report.mode = mode;
        report.reason = reason;
        metrics.set_mode(mode);
        metrics.set_last_error(reason);
        if (sender) {
            sender.reset();
        }
        build_sender();
        connected = true;
        if (should_log("touch_degrade", 1000)) {
            print(MES::_war, "<adb> 触控降级 input_events: " + reason);
        }
        return adb_result<void>::success();
    }

    adb_result<void> connect_locked();
    adb_result<void> tap_locked(double x, double y);
    adb_result<void> swipe_locked(double x1, double y1, double x2, double y2, int duration_ms);
    adb_result<void> perform_locked(const gesture& touch_gesture);
    adb_result<void> dispatch_plan(const detail::encoded_gesture& plan, const char* what);
};

adb_result<void> touch_input::Impl::connect_locked() {
    if (connected) {
        return adb_result<void>::success();
    }
    effective = config;
    if (!config.serial.empty()) {
        auto serial_checked = validate_serial(config.serial);
        if (!serial_checked.ok()) {
            return serial_checked;
        }
    }

    // 1) 获得后端：测试注入优先，否则走真实 adb（显式 > MYLIB_ADB_PATH > PATH）
    adb_config adb;
    adb.serial = config.serial;
    adb.adb_path = config.adb_path; // C8：显式绑定路径必须传入后端（含测试注入，便于守门）
    if (detail::has_touch_backend_factory()) {
        // 注入模式：不解析 adb 路径（离线用例）；adb_path 仍原样传递给工厂供断言/透传
        detail::touch_backend_factory factory = detail::get_touch_backend_factory();
        auto created = factory(adb);
        if (!created.ok()) {
            return adb_result<void>::failure(created.error(), created.message());
        }
        backend = std::move(created.value());
        if (!backend.valid()) {
            return adb_result<void>::failure(adb_error::internal_error,
                                             "注入的触控后端无效（缺少 exec/batch）");
        }
    } else {
        // 显式路径优先；显式无效时不回退到 env/PATH（C8），避免静默用错 adb
        auto resolved = resolve_adb_path(config.adb_path);
        if (!resolved.ok()) {
            return adb_result<void>::failure(resolved.error(), resolved.message());
        }
        adb.adb_path = resolved.value();
        auto created = detail::make_real_touch_backend(adb);
        if (!created.ok()) {
            return adb_result<void>::failure(created.error(), created.message());
        }
        backend = std::move(created.value());
    }

    const detail::touch_exec text_exec = backend.exec;

    // 2) 强制 input 兜底：跳过设备发现（不需要 raw 映射），也不需要持久 shell
    if (config.mode == touch_mode::input_events) {
        mode = touch_mode::input_events;
        report.mode = mode;
        report.reason.clear();
        report.effective_batch_points = config.batch_max_points;
        report.effective_ack_timeout_ms = config.ack_timeout_ms;
        metrics.set_mode(mode);
        build_sender();
        connected = true;
        return adb_result<void>::success();
    }

    // 3) sendevent 路径必须有持久 shell
    if (!backend.shell_ready) {
        if (config.mode == touch_mode::sendevent) {
            return adb_result<void>::failure(adb_error::shell_not_running,
                                             "强制 sendevent 模式需要持久 shell");
        }
        return degrade_to_input("持久 shell 启动失败，sendevent 路径不可用");
    }

    // 4) 设备发现 + 屏幕几何
    auto device = detail::discover_touch_device(text_exec);
    if (!device.ok()) {
        if (config.mode == touch_mode::sendevent) {
            return adb_result<void>::failure(device.error(), device.message());
        }
        return degrade_to_input(device.message());
    }
    geometry.device = device.value();

    auto screen = detail::discover_screen_geometry(text_exec, config.rotation_override);
    if (!screen.ok()) {
        if (config.mode == touch_mode::sendevent) {
            return adb_result<void>::failure(screen.error(), screen.message());
        }
        return degrade_to_input(screen.message());
    }
    geometry.screen = screen.value();

    report.device_node = geometry.device.node;
    report.device_name = geometry.device.name;
    report.raw_min_x = geometry.device.x.min;
    report.raw_max_x = geometry.device.x.max;
    report.raw_min_y = geometry.device.y.min;
    report.raw_max_y = geometry.device.y.max;
    report.panel_width = geometry.screen.panel_width;
    report.panel_height = geometry.screen.panel_height;
    report.logical_width = geometry.screen.logical_width;
    report.logical_height = geometry.screen.logical_height;
    report.rotation = geometry.screen.rotation;
    report.rotation_source = geometry.screen.rotation_source;

    // 5) 探针（auto_detect 决定模式；显式 sendevent 只当可用性门禁）。
    //    缓存只保存「成功 → sendevent 可用」的正结果（见 detail::store_probe_cache）。
    detail::probe_result probe;
    bool cached = false;
    if (config.use_probe_cache && !config.serial.empty()) {
        cached = detail::lookup_probe_cache(config.serial, probe);
    }
    if (!cached) {
        detail::probe_deps deps;
        deps.exec = text_exec;
        deps.write_batch = backend.batch;
        deps.geometry.node = geometry.device.node;
        const detail::point_mapper mapper = detail::make_point_mapper(geometry);
        int raw_x = 0;
        int raw_y = 0;
        mapper(geometry.screen.logical_width / 2.0, geometry.screen.logical_height / 2.0, raw_x,
               raw_y);
        deps.injection_point_available = true;
        deps.probe_raw_x = raw_x;
        deps.probe_raw_y = raw_y;
        probe = detail::run_probe(deps, config);
        if (config.use_probe_cache) {
            detail::store_probe_cache(config.serial, probe);
        }
    }

    report.sendevent_exists = probe.facts.sendevent_exists;
    report.shell_in_input_group = probe.facts.shell_in_input_group;
    report.node_writable = probe.facts.node_writable;
    report.injection_ok = probe.facts.injection_ok;
    report.ack_success_ratio = probe.ack_success_ratio;
    report.samples = probe.facts.samples;
    report.successes = probe.facts.successes;

    if (config.mode == touch_mode::sendevent && probe.mode != touch_mode::sendevent) {
        report.reason = probe.reason.empty() ? "sendevent 不可用" : probe.reason;
        report.mode = touch_mode::sendevent;
        return adb_result<void>::failure(adb_error::capability_unsupported,
                                         "强制 sendevent 模式不可用: " + report.reason);
    }

    // 6) 自适应批参数（按探针实测每事件开销收紧批大小/超时）
    apply_adaptive_limits(probe.facts.per_event_us);

    if (config.mode == touch_mode::sendevent) {
        mode = touch_mode::sendevent;
        report.reason.clear();
    } else {
        mode = probe.mode;
        report.reason = probe.reason;
    }
    report.mode = mode;
    metrics.set_mode(mode);
    if (mode == touch_mode::input_events && !report.reason.empty()) {
        metrics.set_last_error(report.reason);
    }
    build_sender();
    connected = true;

    if (should_log("touch_ready", 1000)) {
        print(MES::_log,
              std::string("<adb> 触控就绪: mode=") + touch_mode_name(mode) + " node=" +
                  geometry.device.node + " rotation=" + std::to_string(geometry.screen.rotation) +
                  "(" + geometry.screen.rotation_source + ") panel=" +
                  std::to_string(geometry.screen.panel_width) + "x" +
                  std::to_string(geometry.screen.panel_height) + " raw_x=[" +
                  std::to_string(geometry.device.x.min) + "," +
                  std::to_string(geometry.device.x.max) + "] raw_y=[" +
                  std::to_string(geometry.device.y.min) + "," +
                  std::to_string(geometry.device.y.max) + "] ack=" +
                  std::to_string(report.ack_success_ratio) + " per_event_us=" +
                  std::to_string(report.per_event_us) + " batch_points=" +
                  std::to_string(report.effective_batch_points) + " ack_timeout_ms=" +
                  std::to_string(report.effective_ack_timeout_ms));
    }
    if (mode == touch_mode::input_events && should_log("touch_degrade_probe", 1000)) {
        print(MES::_war, "<adb> 触控降级 input_events: " + report.reason);
    }
    return adb_result<void>::success();
}

adb_result<void> touch_input::Impl::dispatch_plan(const detail::encoded_gesture& plan,
                                                  const char* what) {
    if (plan.batches.empty()) {
        return adb_result<void>::failure(adb_error::internal_error,
                                         std::string(what) + " 手势计划为空");
    }
    auto result = sender ? sender->send(plan)
                         : adb_result<void>::failure(adb_error::invalid_state, "发送器未就绪");
    if (!result.ok()) {
        maybe_degrade_after_failure();
    }
    return result;
}

adb_result<void> touch_input::Impl::tap_locked(double x, double y) {
    if (!connected || !sender) {
        return adb_result<void>::failure(adb_error::invalid_state, "触控未连接（先 connect）");
    }
    gesture prepared = make_tap_gesture(x, y, now_us());
    detail::fill_missing_timestamps(prepared, now_us(), effective.move_merge_window_ms);
    remember_last_point(prepared);

    if (mode == touch_mode::sendevent) {
        if (!geometry.valid()) {
            return adb_result<void>::failure(adb_error::invalid_state,
                                             "触摸设备/屏幕几何无效，无法做坐标映射");
        }
        const detail::point_mapper mapper = detail::make_point_mapper(geometry);
        const detail::encoded_gesture plan = detail::plan_sendevent_gesture(
            detail::sendevent_geometry{geometry.device.node}, effective, next_tracking_id(),
            prepared, mapper);
        return dispatch_plan(plan, "sendevent");
    }
    // input 兜底：一条 `input tap`（1 个 Java 进程）
    return dispatch_plan(
        detail::plan_input_tap(logical_to_input(prepared.down.x), logical_to_input(prepared.down.y)),
        "input tap");
}

adb_result<void> touch_input::Impl::swipe_locked(double x1, double y1, double x2, double y2,
                                                 int duration_ms) {
    if (!connected || !sender) {
        return adb_result<void>::failure(adb_error::invalid_state, "触控未连接（先 connect）");
    }
    gesture prepared = make_swipe_gesture(x1, y1, x2, y2, duration_ms, now_us());
    detail::fill_missing_timestamps(prepared, now_us(), effective.move_merge_window_ms);
    remember_last_point(prepared);

    if (mode == touch_mode::sendevent) {
        if (!geometry.valid()) {
            return adb_result<void>::failure(adb_error::invalid_state,
                                             "触摸设备/屏幕几何无效，无法做坐标映射");
        }
        const detail::point_mapper mapper = detail::make_point_mapper(geometry);
        const detail::encoded_gesture plan = detail::plan_sendevent_gesture(
            detail::sendevent_geometry{geometry.device.node}, effective, next_tracking_id(),
            prepared, mapper);
        return dispatch_plan(plan, "sendevent");
    }
    // input 兜底：一条 `input swipe ...`（1 个 Java 进程）
    int duration = duration_ms;
    if (duration < 1) {
        duration = 1;
    }
    return dispatch_plan(detail::plan_input_swipe(logical_to_input(x1), logical_to_input(y1),
                                                  logical_to_input(x2), logical_to_input(y2),
                                                  duration),
                         "input swipe");
}

adb_result<void> touch_input::Impl::perform_locked(const gesture& input_gesture) {
    if (!connected || !sender) {
        return adb_result<void>::failure(adb_error::invalid_state, "触控未连接（先 connect）");
    }
    gesture prepared = input_gesture;
    detail::fill_missing_timestamps(prepared, now_us(), effective.move_merge_window_ms);
    remember_last_point(prepared);

    if (mode == touch_mode::sendevent) {
        if (!geometry.valid()) {
            return adb_result<void>::failure(adb_error::invalid_state,
                                             "触摸设备/屏幕几何无效，无法做坐标映射");
        }
        const detail::point_mapper mapper = detail::make_point_mapper(geometry);
        const detail::encoded_gesture plan = detail::plan_sendevent_gesture(
            detail::sendevent_geometry{geometry.device.node}, effective, next_tracking_id(),
            prepared, mapper);
        return dispatch_plan(plan, "sendevent");
    }
    // input 兜底自由轨迹：`input motionevent` 序列（每点一个进程）
    return dispatch_plan(detail::plan_input_gesture(effective, prepared), "input motionevent");
}

// ============================================================================
// touch_input 公共接口
// ============================================================================

touch_input::touch_input() : impl_(std::make_unique<Impl>()) {}

touch_input::touch_input(touch_config config) : impl_(std::make_unique<Impl>()) {
    impl_->config = std::move(config);
    impl_->effective = impl_->config;
    impl_->mode = impl_->config.mode;
    impl_->report.mode = impl_->mode;
    impl_->report.effective_batch_points = impl_->config.batch_max_points;
    impl_->report.effective_ack_timeout_ms = impl_->config.ack_timeout_ms;
    impl_->metrics.set_mode(impl_->mode);
}

touch_input::~touch_input() {
    if (impl_) {
        stop();
    }
}

touch_input::touch_input(touch_input&&) noexcept = default;

touch_input& touch_input::operator=(touch_input&&) noexcept = default;

adb_result<void> touch_input::connect() {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "触控实例未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->connect_locked();
}

adb_result<void> touch_input::tap(double x, double y) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "触控实例未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto result = impl_->tap_locked(x, y);
    if (result.ok()) {
        impl_->metrics.record_tap();
        impl_->metrics.record_gesture();
    }
    return result;
}

adb_result<void> touch_input::swipe(double x1, double y1, double x2, double y2, int duration_ms) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "触控实例未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto result = impl_->swipe_locked(x1, y1, x2, y2, duration_ms);
    if (result.ok()) {
        impl_->metrics.record_swipe();
        impl_->metrics.record_gesture();
    }
    return result;
}

adb_result<void> touch_input::perform(const gesture& gesture) {
    if (!impl_) {
        return adb_result<void>::failure(adb_error::internal_error, "触控实例未初始化");
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto result = impl_->perform_locked(gesture);
    if (result.ok()) {
        impl_->metrics.record_gesture();
    }
    return result;
}

touch_stats touch_input::stats() const {
    if (!impl_) {
        return touch_stats{};
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->metrics.snapshot();
}

touch_mode touch_input::active_mode() const {
    if (!impl_) {
        return touch_mode::auto_detect;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->mode;
}

bool touch_input::connected() const {
    if (!impl_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->connected;
}

touch_probe_report touch_input::probe() const {
    if (!impl_) {
        return touch_probe_report{};
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->report;
}

void touch_input::stop() {
    if (!impl_) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->release_backend();
}

void clear_touch_probe_cache(const std::string& serial) {
    detail::clear_probe_cache(serial);
}

} // namespace comm::adb

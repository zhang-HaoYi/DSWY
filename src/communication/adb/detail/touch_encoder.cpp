/**
 * @file touch_encoder.cpp
 * @brief 触控事件编码、MOVE 合并分批、探针判定、统计与可靠发送实现
 */

#include "communication/adb/detail/touch_encoder.hpp"

#include "communication/adb/detail/escape.hpp"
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

namespace comm::adb::detail {
namespace {

using steady_clock = std::chrono::steady_clock;

/// 去掉首尾空白（含 \r）
std::string trim(const std::string& text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    auto is_space = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    };
    while (begin < end && is_space(text[begin])) {
        ++begin;
    }
    while (end > begin && is_space(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

/// 是否可直接放进 `sh -c` 脚本（安全字符集，免引号）
bool is_safe_script_token(const std::string& token) {
    if (token.empty()) {
        return false;
    }
    for (char c : token) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '.' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

/// 单条命令拼成脚本片段（安全 token 原样，其余走 POSIX 单引号转义）
std::string script_of_command(const touch_command& command) {
    std::string script;
    for (const auto& token : command) {
        if (!script.empty()) {
            script.push_back(' ');
        }
        script += is_safe_script_token(token) ? token : shell_quote(token);
    }
    return script;
}

/// 把点坐标取整（无 mapper 时的纯编码路径）
int round_coordinate(double value) {
    return static_cast<int>(std::llround(value));
}

/// 定点 3 位小数的比值文本（不用 printf 家族，C13 静态检查保持 0 命中）
std::string format_ratio(double value) {
    if (value < 0.0) {
        value = 0.0;
    }
    const int scaled = static_cast<int>(value * 1000.0 + 0.5);
    const int integer_part = scaled / 1000;
    const int fraction = scaled % 1000;
    std::string text = std::to_string(integer_part);
    text += '.';
    text += static_cast<char>('0' + (fraction / 100) % 10);
    text += static_cast<char>('0' + (fraction / 10) % 10);
    text += static_cast<char>('0' + fraction % 10);
    return text;
}

/// 探针缓存（按 serial）
std::mutex& probe_cache_mutex() {
    static std::mutex mutex;
    return mutex;
}

std::map<std::string, probe_result>& probe_cache_map() {
    static std::map<std::string, probe_result> cache;
    return cache;
}

/// 百分比索引（nearest-rank）
std::uint32_t percentile(const std::vector<std::uint32_t>& sorted, int percent) {
    if (sorted.empty()) {
        return 0;
    }
    const std::size_t index =
        std::min(sorted.size() - 1, sorted.size() * static_cast<std::size_t>(percent) / 100);
    return sorted[index];
}

} // namespace

// ============================================================================
// sendevent 编码
// ============================================================================

touch_command make_sendevent(const sendevent_geometry& geometry, int type, int code, int value) {
    return {"sendevent", geometry.node, std::to_string(type), std::to_string(code),
            std::to_string(value)};
}

std::vector<touch_command> encode_down(const sendevent_geometry& geometry, int slot,
                                       int tracking_id, int raw_x, int raw_y) {
    return {
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_slot, slot),
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_tracking_id, tracking_id),
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_position_x, raw_x),
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_position_y, raw_y),
        make_sendevent(geometry, k_ev_key, geometry.btn_touch, 1),
        make_sendevent(geometry, k_ev_syn, k_syn_report, 0),
    };
}

std::vector<touch_command> encode_move(const sendevent_geometry& geometry, int raw_x, int raw_y) {
    return {
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_position_x, raw_x),
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_position_y, raw_y),
        make_sendevent(geometry, k_ev_syn, k_syn_report, 0),
    };
}

std::vector<touch_command> encode_up(const sendevent_geometry& geometry) {
    return {
        make_sendevent(geometry, k_ev_key, geometry.btn_touch, 0),
        make_sendevent(geometry, k_ev_abs, geometry.abs_mt_tracking_id, -1),
        make_sendevent(geometry, k_ev_syn, k_syn_report, 0),
    };
}

std::vector<touch_command> encode_syn(const sendevent_geometry& geometry) {
    return {make_sendevent(geometry, k_ev_syn, k_syn_report, 0)};
}

// ============================================================================
// MOVE 合并与手势规划
// ============================================================================

std::vector<touch_point> merge_move_points(const std::vector<touch_point>& moves, int window_ms,
                                           std::size_t* dropped) {
    std::vector<touch_point> merged;
    std::size_t dropped_count = 0;
    const std::uint64_t window_us =
        window_ms > 0 ? static_cast<std::uint64_t>(window_ms) * 1000ull : 0ull;

    // 时间戳语义：任一点 ts_us == 0 表示未提供 → 关闭合并（保留全部点）。
    // 与 touch_input.hpp 的 touch_point 注释、merge_move_points 的注释保持一致。
    if (window_us == 0) {
        if (dropped != nullptr) {
            *dropped = 0;
        }
        return moves;
    }
    for (const auto& move : moves) {
        if (move.ts_us == 0) {
            if (dropped != nullptr) {
                *dropped = 0;
            }
            return moves;
        }
    }

    std::uint64_t anchor_us = 0;  // 当前窗口起点（最近一个已保留点的时间戳）
    for (const auto& point : moves) {
        if (merged.empty()) {
            merged.push_back(point);
            anchor_us = point.ts_us;
            continue;
        }
        if (point.ts_us >= anchor_us && point.ts_us - anchor_us < window_us) {
            // 窗口内：只保留最后一点（窗口起点不变，避免连续替换吞掉整段轨迹）
            merged.back() = point;
            ++dropped_count;
            continue;
        }
        merged.push_back(point);
        anchor_us = point.ts_us;
    }
    if (dropped != nullptr) {
        *dropped = dropped_count;
    }
    return merged;
}

void fill_missing_timestamps(touch_input::gesture& gesture, std::uint64_t origin_us,
                             int merge_window_ms) {
    if (gesture.down.ts_us == 0) {
        gesture.down.ts_us = origin_us;
    }
    // 缺省 MOVE 间隔取「合并窗口 + 1ms」：既保持单调，又不会因为缺省时间戳把轨迹点
    // 静默合并掉（历史缺陷：固定 +4ms 在 8ms 窗口下会把点减半）。
    const std::uint64_t step_us =
        static_cast<std::uint64_t>(merge_window_ms > 0 ? merge_window_ms : 1) * 1000ull + 1000ull;
    std::uint64_t cursor = gesture.down.ts_us;
    for (auto& move : gesture.moves) {
        if (move.ts_us == 0) {
            cursor += step_us;
            move.ts_us = cursor;
        } else {
            cursor = move.ts_us;
        }
    }
    if (gesture.up_ts_us == 0) {
        gesture.up_ts_us = cursor + step_us;
    }
}

encoded_gesture plan_sendevent_gesture(const sendevent_geometry& geometry, const touch_config& config,
                                       int tracking_id, const touch_input::gesture& gesture,
                                       const point_mapper& mapper) {
    encoded_gesture plan;
    if (!geometry.valid()) {
        return plan;
    }
    const std::size_t batch_max =
        config.batch_max_points > 0 ? static_cast<std::size_t>(config.batch_max_points) : 1u;

    // MOVE 合并：ts_us == 0 的语义统一由 merge_move_points 负责（任一点缺时间戳即不合并）
    const std::vector<touch_point> merged =
        merge_move_points(gesture.moves, config.move_merge_window_ms, &plan.dropped_moves);
    plan.move_points = merged.size();

    auto map_point = [&mapper](double x, double y, int& raw_x, int& raw_y) {
        if (mapper) {
            mapper(x, y, raw_x, raw_y);
        } else {
            raw_x = round_coordinate(x);
            raw_y = round_coordinate(y);
        }
    };

    // DOWN 批
    {
        int raw_x = 0;
        int raw_y = 0;
        map_point(gesture.down.x, gesture.down.y, raw_x, raw_y);
        gesture_batch down;
        down.commands = encode_down(geometry, 0, tracking_id, raw_x, raw_y);
        down.point_count = 1;
        down.contains_down = true;
        plan.batches.push_back(std::move(down));
    }

    // MOVE 批（每批不超过 batch_max_points 个点，每个点 3 条 sendevent）
    for (std::size_t index = 0; index < merged.size(); ++index) {
        if (index % batch_max == 0) {
            plan.batches.emplace_back();
        }
        gesture_batch& batch = plan.batches.back();
        int raw_x = 0;
        int raw_y = 0;
        map_point(merged[index].x, merged[index].y, raw_x, raw_y);
        std::vector<touch_command> commands = encode_move(geometry, raw_x, raw_y);
        batch.commands.insert(batch.commands.end(), commands.begin(), commands.end());
        batch.point_count += 1;
    }

    // UP 批
    {
        gesture_batch up;
        up.commands = encode_up(geometry);
        up.point_count = 1;
        up.contains_up = true;
        plan.batches.push_back(std::move(up));
    }
    return plan;
}

touch_command pack_sendevent_batch(const gesture_batch& batch) {
    std::string script;
    for (const auto& command : batch.commands) {
        if (!script.empty()) {
            script += "; ";
        }
        script += script_of_command(command);
    }
    return {"sh", "-c", script};
}

// ============================================================================
// input 兜底编码
// ============================================================================

touch_command make_input_tap(int x, int y) {
    return {"input", "tap", std::to_string(x), std::to_string(y)};
}

touch_command make_input_swipe(int x1, int y1, int x2, int y2, int duration_ms) {
    return {"input", "swipe", std::to_string(x1), std::to_string(y1), std::to_string(x2),
            std::to_string(y2), std::to_string(duration_ms)};
}

touch_command make_input_motionevent(const std::string& action, int x, int y) {
    return {"input", "motionevent", action, std::to_string(x), std::to_string(y)};
}

encoded_gesture plan_input_tap(int x, int y) {
    encoded_gesture plan;
    gesture_batch batch;
    batch.commands.push_back(make_input_tap(x, y));
    batch.point_count = 2;  // DOWN + UP 合成一个进程
    batch.contains_down = true;
    batch.contains_up = true;
    plan.batches.push_back(std::move(batch));
    return plan;
}

encoded_gesture plan_input_swipe(int x1, int y1, int x2, int y2, int duration_ms) {
    encoded_gesture plan;
    gesture_batch batch;
    batch.commands.push_back(make_input_swipe(x1, y1, x2, y2, duration_ms));
    // input swipe 内部完成 DOWN → MOVE… → UP，按 2 个端点计入接触点数
    batch.point_count = 2;
    batch.contains_down = true;
    batch.contains_up = true;
    plan.batches.push_back(std::move(batch));
    return plan;
}

encoded_gesture plan_input_gesture(const touch_config& config, const touch_input::gesture& gesture) {
    encoded_gesture plan;

    // ts_us == 0 语义由 merge_move_points 统一负责（任一点缺时间戳即不合并）
    const std::vector<touch_point> merged =
        merge_move_points(gesture.moves, config.move_merge_window_ms, &plan.dropped_moves);
    plan.move_points = merged.size();

    touch_point last = gesture.down;
    gesture_batch down;
    down.commands.push_back(make_input_motionevent("DOWN", round_coordinate(gesture.down.x),
                                                  round_coordinate(gesture.down.y)));
    down.point_count = 1;
    down.contains_down = true;
    plan.batches.push_back(std::move(down));

    for (const auto& move : merged) {
        gesture_batch batch;
        batch.commands.push_back(make_input_motionevent("MOVE", round_coordinate(move.x),
                                                        round_coordinate(move.y)));
        batch.point_count = 1;
        plan.batches.push_back(std::move(batch));
        last = move;
    }

    gesture_batch up;
    up.commands.push_back(
        make_input_motionevent("UP", round_coordinate(last.x), round_coordinate(last.y)));
    up.point_count = 1;
    up.contains_up = true;
    plan.batches.push_back(std::move(up));
    return plan;
}

// ============================================================================
// 探针与模式判定
// ============================================================================

touch_mode decide_touch_mode(const probe_facts& facts, const touch_config& config,
                             std::string* reason) {
    auto degrade = [reason](std::string text) {
        if (reason != nullptr) {
            *reason = std::move(text);
        }
        return touch_mode::input_events;
    };

    if (!facts.sendevent_exists) {
        return degrade("sendevent 不存在（/system/bin/sendevent 未找到）");
    }
    if (!facts.shell_in_input_group) {
        return degrade("shell 不在 input 组（gid 1004），无法写 /dev/input");
    }
    if (!facts.node_writable) {
        return degrade("触摸节点不可写（sendevent 试写 SYN 失败）");
    }
    if (!facts.injection_ok) {
        return degrade("试注入失败（sendevent 未生效）");
    }
    if (facts.samples <= 0) {
        return degrade("探针无有效 ack 样本");
    }
    const double ratio = static_cast<double>(facts.successes) / static_cast<double>(facts.samples);
    if (ratio + 1e-9 < config.probe_success_ratio) {
        return degrade("ack 成功率 " + format_ratio(ratio) + " < " +
                       format_ratio(config.probe_success_ratio) + "（" +
                       std::to_string(facts.successes) + "/" + std::to_string(facts.samples) + "）");
    }
    if (reason != nullptr) {
        reason->clear();
    }
    return touch_mode::sendevent;
}

adaptive_limits compute_adaptive_limits(const touch_config& config, std::uint64_t per_event_us) {
    adaptive_limits limits;
    limits.batch_points =
        config.batch_max_points > 0 ? static_cast<std::size_t>(config.batch_max_points) : 1u;
    limits.ack_timeout_ms = config.ack_timeout_ms > 0 ? config.ack_timeout_ms : 1500;
    const int base_timeout_ms = limits.ack_timeout_ms;

    if (config.adaptive_batching && per_event_us > 0) {
        const double point_cost_us = 3.0 * static_cast<double>(per_event_us);
        const double down_cost_us = 6.0 * static_cast<double>(per_event_us);
        const double base_timeout_us = static_cast<double>(base_timeout_ms) * 1000.0;

        // 批大小：让批耗时约占超时的 60%（其余 40% 留给 shell/设备抖动）
        const double fit_points = 0.6 * base_timeout_us / point_cost_us;
        std::size_t fitted = fit_points >= 1.0 ? static_cast<std::size_t>(fit_points) : 1u;
        if (fitted < 1u) {
            fitted = 1u;
        }
        if (fitted > limits.batch_points) {
            fitted = limits.batch_points;
        }
        limits.batch_points = fitted;

        // 超时：保证 ≥ 2 × 最大批耗时 + 200ms，且不低于配置值
        const double batch_cost_us = static_cast<double>(limits.batch_points) * point_cost_us;
        const double worst_cost_us = batch_cost_us > down_cost_us ? batch_cost_us : down_cost_us;
        const int needed_ms = static_cast<int>((2.0 * worst_cost_us + 200000.0) / 1000.0);
        if (needed_ms > limits.ack_timeout_ms) {
            limits.ack_timeout_ms = needed_ms;
        }
    }

    // 强制抬起是安全动作：至少给 2s，避免指针真卡住
    limits.force_release_timeout_ms =
        limits.ack_timeout_ms > 2000 ? limits.ack_timeout_ms : 2000;
    return limits;
}

probe_result run_probe(const probe_deps& deps, const touch_config& config) {
    probe_result result;
    probe_facts& facts = result.facts;
    const int timeout_ms = config.ack_timeout_ms > 0 ? config.ack_timeout_ms : 300;

    // 1) sendevent 是否存在
    if (deps.exec) {
        auto exists = deps.exec({"ls", "/system/bin/sendevent"});
        facts.sendevent_exists = exists.ok() && exists.value().exit_code == 0 &&
                                 !trim(exists.value().out).empty();
    }
    if (!facts.sendevent_exists) {
        result.mode = decide_touch_mode(facts, config, &result.reason);
        return result;
    }

    // 2) shell 是否在 input 组
    if (deps.exec) {
        auto identity = deps.exec({"id"});
        if (identity.ok()) {
            const std::string& out = identity.value().out;
            facts.shell_in_input_group =
                out.find("1004(input)") != std::string::npos || out.find("(input)") != std::string::npos;
        }
    }
    if (!facts.shell_in_input_group) {
        result.mode = decide_touch_mode(facts, config, &result.reason);
        return result;
    }

    // 3) 节点可写（无副作用 SYN 试写，一次性 exec 能拿到真实退出码）
    if (deps.exec && deps.geometry.valid()) {
        auto wrote = deps.exec({"sendevent", deps.geometry.node, "0", "0", "0"});
        facts.node_writable = wrote.ok() && wrote.value().exit_code == 0;
    }
    if (!facts.node_writable) {
        result.mode = decide_touch_mode(facts, config, &result.reason);
        return result;
    }

    // 4) 试注入：允许时做一次完整点按（屏幕中心，由上层映射好 raw），否则 SYN 写已证明通道可用
    if (config.allow_probe_injection && deps.injection_point_available && deps.write_batch) {
        gesture_batch down;
        down.commands = encode_down(deps.geometry, 0, 1, deps.probe_raw_x, deps.probe_raw_y);
        down.point_count = 1;
        down.contains_down = true;
        gesture_batch up;
        up.commands = encode_up(deps.geometry);
        up.point_count = 1;
        up.contains_up = true;
        auto down_ok = deps.write_batch({pack_sendevent_batch(down)}, timeout_ms);
        auto up_ok = deps.write_batch({pack_sendevent_batch(up)}, timeout_ms);
        facts.injection_ok = down_ok.ok() && up_ok.ok();
    } else {
        facts.injection_ok = facts.node_writable;
    }
    if (!facts.injection_ok) {
        result.mode = decide_touch_mode(facts, config, &result.reason);
        return result;
    }

    // 5) 实测 probe_samples 次批 ack 的成功率，并顺带测出「单个 input 事件开销」
    if (!deps.write_batch) {
        result.mode = decide_touch_mode(facts, config, &result.reason);
        return result;
    }
    gesture_batch syn;
    syn.commands = encode_syn(deps.geometry);
    const touch_command packed = pack_sendevent_batch(syn);
    const int samples = config.probe_samples > 0 ? config.probe_samples : 1;
    int successes = 0;
    std::vector<std::uint64_t> sample_us;
    for (int index = 0; index < samples; ++index) {
        const auto started = std::chrono::steady_clock::now();
        auto written = deps.write_batch({packed}, timeout_ms);
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                                 std::chrono::steady_clock::now() - started)
                                 .count();
        if (written.ok()) {
            ++successes;
            // 单个 SYN 事件 = 1 个 sendevent 进程；把 ack 往返也算进去（保守估计）
            sample_us.push_back(static_cast<std::uint64_t>(elapsed > 0 ? elapsed : 1));
        }
    }
    facts.samples = samples;
    facts.successes = successes;
    if (!sample_us.empty()) {
        std::sort(sample_us.begin(), sample_us.end());
        facts.per_event_us = sample_us[sample_us.size() / 2];  // 中位数：抗抖动
    }
    result.ack_success_ratio = static_cast<double>(successes) / static_cast<double>(samples);
    result.mode = decide_touch_mode(facts, config, &result.reason);
    return result;
}

bool lookup_probe_cache(const std::string& serial, probe_result& out) {
    if (serial.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(probe_cache_mutex());
    auto it = probe_cache_map().find(serial);
    if (it == probe_cache_map().end()) {
        return false;
    }
    out = it->second;
    return true;
}

void store_probe_cache(const std::string& serial, const probe_result& result) {
    if (serial.empty()) {
        return;  // 无 serial 时不做跨设备串味缓存
    }
    if (result.mode != touch_mode::sendevent) {
        // 只缓存正结果：一次瞬时失败（设备忙/SELinux 抖动/adb 抖动）不应长期钉死降级；
        // 同时也不覆盖此前已有的正结果（否则每次失败都会把它擦掉，等于反复重探）。
        return;
    }
    std::lock_guard<std::mutex> lock(probe_cache_mutex());
    probe_cache_map()[serial] = result;
}

void clear_probe_cache(const std::string& serial) {
    std::lock_guard<std::mutex> lock(probe_cache_mutex());
    if (serial.empty()) {
        probe_cache_map().clear();
    } else {
        probe_cache_map().erase(serial);
    }
}

// ============================================================================
// 统计
// ============================================================================

void touch_metrics::record_batch(std::uint32_t latency_us_value) {
    std::lock_guard<std::mutex> lock(mutex);
    counters.batches += 1;
    counters.consecutive_failures = 0;  // 成功一批即清零连续失败
    latency_us.push_back(latency_us_value);
    if (latency_us.size() > k_max_latency_samples) {
        latency_us.erase(latency_us.begin());
    }
}

void touch_metrics::record_points(std::size_t points) {
    std::lock_guard<std::mutex> lock(mutex);
    counters.points += static_cast<std::uint64_t>(points);
}

void touch_metrics::record_retry() {
    std::lock_guard<std::mutex> lock(mutex);
    counters.retries += 1;
}

void touch_metrics::record_forced_release() {
    std::lock_guard<std::mutex> lock(mutex);
    counters.forced_releases += 1;
}

void touch_metrics::record_failure() {
    std::lock_guard<std::mutex> lock(mutex);
    counters.failures += 1;
    counters.consecutive_failures += 1;
}

void touch_metrics::record_gesture() {
    std::lock_guard<std::mutex> lock(mutex);
    counters.gestures += 1;
}

void touch_metrics::record_tap() {
    std::lock_guard<std::mutex> lock(mutex);
    counters.taps += 1;
}

void touch_metrics::record_swipe() {
    std::lock_guard<std::mutex> lock(mutex);
    counters.swipes += 1;
}

void touch_metrics::set_mode(touch_mode mode) {
    std::lock_guard<std::mutex> lock(mutex);
    counters.active_mode = mode;
}

void touch_metrics::set_last_error(std::string error) {
    std::lock_guard<std::mutex> lock(mutex);
    counters.last_error = std::move(error);
}

std::uint64_t touch_metrics::consecutive_failures() const {
    std::lock_guard<std::mutex> lock(mutex);
    return counters.consecutive_failures;
}

touch_stats touch_metrics::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    touch_stats out = counters;
    if (!latency_us.empty()) {
        std::vector<std::uint32_t> sorted = latency_us;
        std::sort(sorted.begin(), sorted.end());
        out.p50_us = static_cast<double>(percentile(sorted, 50));
        out.p95_us = static_cast<double>(percentile(sorted, 95));
        out.max_us = static_cast<double>(sorted.back());
    }
    return out;
}

// ============================================================================
// 可靠发送
// ============================================================================

touch_sender::touch_sender(options options) : options_(std::move(options)) {}

std::uint64_t touch_sender::now_us() const {
    if (options_.now_us) {
        return options_.now_us();
    }
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(steady_clock::now().time_since_epoch())
            .count());
}

adb_result<std::string> touch_sender::run_with_retry(const gesture_batch& batch, int timeout_ms) {
    if (!options_.shell) {
        return adb_result<std::string>::failure(adb_error::invalid_argument, "缺少批执行器");
    }
    const std::vector<touch_command> commands =
        options_.pack ? options_.pack(batch) : std::vector<touch_command>{pack_sendevent_batch(batch)};
    if (commands.empty()) {
        return adb_result<std::string>::failure(adb_error::invalid_argument, "批次命令为空");
    }
    const int effective_timeout = timeout_ms > 0 ? timeout_ms : 1500;
    const int max_retries = options_.config.max_retries > 0 ? options_.config.max_retries : 0;

    adb_result<std::string> result =
        adb_result<std::string>::failure(adb_error::internal_error, "未执行");
    for (int attempt = 0; attempt <= max_retries; ++attempt) {
        if (attempt > 0) {
            if (options_.metrics != nullptr) {
                options_.metrics->record_retry();
            }
        }
        result = options_.shell(commands, effective_timeout);
        if (result.ok()) {
            return result;
        }
    }
    return result;
}

int touch_sender::effective_force_release_timeout_ms() const {
    if (options_.force_release_timeout_ms > 0) {
        return options_.force_release_timeout_ms;
    }
    const int base = options_.config.ack_timeout_ms > 0 ? options_.config.ack_timeout_ms : 1500;
    return base > 2000 ? base : 2000;  // 安全动作至少 2s
}

adb_result<void> touch_sender::send(const encoded_gesture& plan) {
    if (!options_.shell) {
        return adb_result<void>::failure(adb_error::invalid_argument, "缺少批执行器");
    }
    if (plan.batches.empty()) {
        return adb_result<void>::failure(adb_error::invalid_argument, "手势计划为空");
    }
    const int batch_timeout_ms =
        options_.config.ack_timeout_ms > 0 ? options_.config.ack_timeout_ms : 1500;

    bool down_attempted = false;
    for (const auto& batch : plan.batches) {
        if (batch.commands.empty()) {
            continue;
        }
        if (batch.contains_down) {
            down_attempted = true;
        }
        const std::uint64_t started_us = now_us();
        auto sent = run_with_retry(batch, batch_timeout_ms);
        if (!sent.ok()) {
            if (options_.metrics != nullptr) {
                options_.metrics->record_failure();
                options_.metrics->set_last_error(sent.error_string() +
                                                 "（连续失败可用于自动降级判断）");
            }
            std::string message = sent.message();
            if (down_attempted) {
                // 手势中途失败：必须先强制抬起，避免设备侧指针卡住
                auto released = force_release();
                if (!released.ok()) {
                    // 事件往往已经写入内核，只是 ack 没回来：措辞不能直接断言「卡住」
                    message += "（强制抬起未确认（可能已生效，请查 TouchStates）: " +
                               released.message() + "）";
                }
            }
            return adb_result<void>::failure(sent.error(), message);
        }
        const std::uint64_t elapsed_us = now_us() - started_us;
        ++sent_batches_;
        if (options_.metrics != nullptr) {
            const std::uint64_t capped =
                std::min<std::uint64_t>(elapsed_us, 0xFFFFFFFFull);
            options_.metrics->record_batch(static_cast<std::uint32_t>(capped));
            options_.metrics->record_points(batch.point_count);
        }
    }
    return adb_result<void>::success();
}

adb_result<void> touch_sender::force_release() {
    if (!options_.forced_release) {
        if (options_.metrics != nullptr) {
            options_.metrics->set_last_error("缺少强制抬起通道");
        }
        return adb_result<void>::failure(adb_error::invalid_argument, "缺少强制抬起通道");
    }
    const gesture_batch batch = options_.forced_release();
    if (batch.commands.empty()) {
        return adb_result<void>::failure(adb_error::invalid_argument, "强制抬起命令为空");
    }
    if (options_.metrics != nullptr) {
        options_.metrics->record_forced_release();
    }
    // 强制抬起用独立的宽裕超时（安全动作），仍走 max_retries
    auto released = run_with_retry(batch, effective_force_release_timeout_ms());
    if (!released.ok()) {
        if (options_.metrics != nullptr) {
            options_.metrics->set_last_error("强制抬起未确认（可能已生效，请查 TouchStates）: " +
                                             released.message());
        }
        return adb_result<void>::failure(released.error(), released.message());
    }
    return adb_result<void>::success();
}

// ============================================================================
// 测试用后端工厂（默认走真实 adb 实现，见 touch_input.cpp）
// ============================================================================

namespace {

std::mutex& backend_factory_mutex() {
    static std::mutex mutex;
    return mutex;
}

std::shared_ptr<touch_backend_factory>& backend_factory_slot() {
    static std::shared_ptr<touch_backend_factory> factory;
    return factory;
}

} // namespace

void set_touch_backend_factory_for_testing(touch_backend_factory factory) {
    std::lock_guard<std::mutex> lock(backend_factory_mutex());
    if (factory) {
        backend_factory_slot() = std::make_shared<touch_backend_factory>(std::move(factory));
    } else {
        backend_factory_slot().reset();
    }
}

bool has_touch_backend_factory() {
    std::lock_guard<std::mutex> lock(backend_factory_mutex());
    return static_cast<bool>(backend_factory_slot());
}

touch_backend_factory get_touch_backend_factory() {
    std::lock_guard<std::mutex> lock(backend_factory_mutex());
    if (!backend_factory_slot()) {
        return touch_backend_factory{};
    }
    return *backend_factory_slot();
}

} // namespace comm::adb::detail

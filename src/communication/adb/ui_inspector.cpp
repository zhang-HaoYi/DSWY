/**
 * @file ui_inspector.cpp
 * @brief adb UI 布局树查询实现（T5）
 * @details 本文件包含：
 *          - detail::make_real_ui_device：真实设备执行面（adb_transport 的 shell/exec-out）；
 *          - ui_inspector::Impl：采集 → 解析 → rotation 归一 → 缓存/统计；
 *          - find_by_text/resource_id/class（对最近一次成功 dump 的缓存做先序查找）；
 *          - parse/parse_dump 纯函数（离线解析，不碰设备）。
 *
 * 日志（C13）：只在执行面就绪、重试、dump 命令异常但 XML 可用、清理失败、rotation 不一致、
 * 采集/解析失败时打点；成功 dump 本身不逐次打点（仅第一次成功记一条就绪日志）。
 */

#include "communication/adb/ui_inspector.hpp"

#include "communication/adb/adb_config.hpp"
#include "communication/adb/detail/transport.hpp"
#include "communication/adb/detail/ui_xml.hpp"
#include "message/print.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace comm::adb {
namespace {

using steady_clock = std::chrono::steady_clock;

std::uint64_t now_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(steady_clock::now().time_since_epoch())
            .count());
}

/// 同类日志限流（C13：重试/失败循环里不得逐次刷屏）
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

const std::string& node_attr(const ui_node& node, const char* name) {
    static const std::string empty;
    const auto it = node.attrs.find(name);
    return it == node.attrs.end() ? empty : it->second;
}

/// 文本匹配候选：text 非空取 text，否则取 content-desc（图标按钮的文本常在这里）
bool text_candidate(const ui_node& node, std::string_view& out) {
    if (!node.text.empty()) {
        out = node.text;
        return true;
    }
    const std::string& description = node_attr(node, "content-desc");
    if (!description.empty()) {
        out = description;
        return true;
    }
    return false;
}

} // namespace

// ============================================================================
// 真实设备执行面
// ============================================================================

namespace detail {

adb_result<ui_device_io> make_real_ui_device(const adb_config& adb) {
    auto created = adb_transport::create(adb);
    if (!created.ok()) {
        return adb_result<ui_device_io>::failure(created.error(), created.message());
    }
    auto holder = std::make_shared<adb_transport>(std::move(created.value()));

    ui_device_io io;
    io.shell = [holder](const std::vector<std::string>& argv,
                        int timeout_ms) -> adb_result<ui_shell_output> {
        exec_options options;
        if (timeout_ms > 0) {
            options.timeout_ms = timeout_ms;
        }
        auto result = holder->exec(argv, options);
        if (!result.ok()) {
            return adb_result<ui_shell_output>::failure(result.error(), result.message());
        }
        ui_shell_output output;
        output.exit_code = static_cast<long>(result.value().exit_code);
        output.out = std::move(result.value().out);
        output.err = std::move(result.value().err);
        return adb_result<ui_shell_output>::success(std::move(output));
    };
    io.exec_out = [holder](const std::vector<std::string>& argv,
                           int timeout_ms) -> adb_result<std::string> {
        exec_options options;
        if (timeout_ms > 0) {
            options.timeout_ms = timeout_ms;
        }
        return holder->exec_out(argv, options);
    };
    io.close = [holder]() { (void)holder; };
    return adb_result<ui_device_io>::success(std::move(io));
}

} // namespace detail

// ============================================================================
// ui_inspector
// ============================================================================

struct ui_inspector::Impl {
    adb_config adb;                    ///< adb 配置（serial 在此）
    ui_options options;                ///< 采集/解析选项
    mutable std::mutex mutex;          ///< 串行化公开接口

    detail::ui_device_io io;           ///< 设备执行面（首次 dump 时创建）
    bool io_ready = false;             ///< 执行面是否就绪
    bool logged_ready = false;         ///< 就绪日志是否已打（只打一次）
    bool warned_dump_exit = false;     ///< 是否已提示「dump 命令异常但文件可用」（只提示一次）

    std::shared_ptr<ui_dump> cache;    ///< 最近一次成功 dump（find_by_* 用）
    ui_stats stats;                    ///< 统计
    std::string last_error;            ///< 最近一次失败原因（成功不清空）

    int cached_rotation = -1;          ///< 缓存的设备 rotation（cache_rotation 开启时有效）
    std::string cached_rotation_source;///< 缓存 rotation 的来源
    bool has_cached_rotation = false;  ///< 是否有 rotation 缓存
};

ui_inspector::ui_inspector() : impl_(std::make_unique<Impl>()) {}

ui_inspector::ui_inspector(adb_config config) : impl_(std::make_unique<Impl>()) {
    impl_->adb = std::move(config);
}

ui_inspector::ui_inspector(adb_config config, ui_options options)
    : impl_(std::make_unique<Impl>()) {
    impl_->adb = std::move(config);
    impl_->options = std::move(options);
}

ui_inspector::~ui_inspector() {
    if (impl_ && impl_->io.close) {
        impl_->io.close();
    }
}

ui_inspector::ui_inspector(ui_inspector&&) noexcept = default;
ui_inspector& ui_inspector::operator=(ui_inspector&&) noexcept = default;

adb_result<ui_dump> ui_inspector::dump(int timeout_ms) {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);

    const int budget = timeout_ms > 0 ? timeout_ms : impl.options.default_timeout_ms;

    // 执行面：首次使用时创建（测试注入的工厂优先）
    if (!impl.io.valid()) {
        auto factory = detail::get_ui_device_factory();
        auto created = factory ? factory(impl.adb) : detail::make_real_ui_device(impl.adb);
        if (!created.ok()) {
            ++impl.stats.failures;
            impl.last_error = "UI 采集设备执行面创建失败: " + created.error_string();
            if (should_log("ui_io_fail", impl.options.log_throttle_ms)) {
                print(MES::_err, "<adb> " + impl.last_error);
            }
            return adb_result<ui_dump>::failure(created.error(), impl.last_error);
        }
        impl.io = std::move(created.value());
        impl.io_ready = true;
        impl.last_error.clear();
        if (!impl.logged_ready) {
            impl.logged_ready = true;
            print(MES::_log, "<adb> UI 采集就绪: serial=" +
                                 (impl.adb.serial.empty() ? std::string("<未绑定>")
                                                          : impl.adb.serial) +
                                 " tmp=" + impl.options.device_tmp_path);
        }
    }

    detail::ui_capture_options capture;
    capture.device_tmp_path = impl.options.device_tmp_path;
    capture.timeout_ms = budget;
    capture.retries = impl.options.retries;
    capture.retry_delay_ms = impl.options.retry_delay_ms;
    capture.parse_limits.max_nodes =
        impl.options.max_nodes > 0 ? static_cast<std::size_t>(impl.options.max_nodes) : 100000u;
    capture.parse_limits.max_depth = impl.options.max_depth > 0 ? impl.options.max_depth : 200;
    Impl* impl_ptr = &impl;
    capture.on_retry = [impl_ptr](int attempt, const std::string& reason) {
        ++impl_ptr->stats.retries;
        if (should_log("ui_dump_retry", impl_ptr->options.log_throttle_ms)) {
            print(MES::_war, "<adb> UI 采集重试 #" + std::to_string(attempt) + ": " + reason);
        }
    };

    const std::uint64_t started = now_us();
    detail::ui_capture_report report;
    auto captured = detail::capture_ui_xml(impl.io, capture, report);

    if (report.dump_command_failed && !impl.warned_dump_exit) {
        impl.warned_dump_exit = true;
        print(MES::_war, "<adb> UI 采集: uiautomator dump 退出异常（" + report.dump_command_error +
                             "），但设备 XML 已落盘，继续使用");
    }
    if (!report.cleanup_ok && should_log("ui_cleanup_fail", impl.options.log_throttle_ms)) {
        print(MES::_war, "<adb> UI 采集: 设备临时文件清理失败（" + report.cleanup_error +
                             "），可能在设备留下 " + impl.options.device_tmp_path);
    }

    if (!captured.ok()) {
        ++impl.stats.failures;
        impl.last_error = captured.error_string();
        if (should_log("ui_dump_fail", impl.options.log_throttle_ms)) {
            print(MES::_err, "<adb> " + impl.last_error);
        }
        return adb_result<ui_dump>::failure(captured.error(), impl.last_error);
    }

    // 解析：先校验已做过一次（采集层），这里建真正的公共节点树
    detail::xml_element root;
    detail::xml_parse_error parse_error;
    detail::xml_parse_options limits;
    limits.max_nodes = capture.parse_limits.max_nodes;
    limits.max_depth = capture.parse_limits.max_depth;
    if (!detail::parse_xml(captured.value(), limits, root, parse_error)) {
        ++impl.stats.failures;
        impl.last_error = "UI XML 解析失败: " + parse_error.to_string();
        if (should_log("ui_parse_fail", impl.options.log_throttle_ms)) {
            print(MES::_err, "<adb> " + impl.last_error);
        }
        return adb_result<ui_dump>::failure(adb_error::parse_error, impl.last_error);
    }

    detail::ui_tree_stat tree_stat;
    auto built = detail::build_ui_tree(root, tree_stat);
    if (!built.ok()) {
        ++impl.stats.failures;
        impl.last_error = built.error_string();
        if (should_log("ui_tree_fail", impl.options.log_throttle_ms)) {
            print(MES::_err, "<adb> " + impl.last_error);
        }
        return adb_result<ui_dump>::failure(built.error(), impl.last_error);
    }

    ui_dump dump_value;
    dump_value.root = std::move(built.value());
    dump_value.raw_xml = std::move(captured.value());
    dump_value.node_count = tree_stat.nodes;
    dump_value.max_depth = tree_stat.max_depth;
    dump_value.captured_at_us = now_us();

    // rotation：设备探测优先（与 T4 同口径），其次 hierarchy 属性，最后 0 并注明 default
    const int hierarchy_rotation = detail::rotation_from_hierarchy(root);
    int device_rotation = -1;
    std::string rotation_source;
    if (impl.options.probe_rotation) {
        if (impl.options.cache_rotation && impl.has_cached_rotation) {
            device_rotation = impl.cached_rotation;
            rotation_source = impl.cached_rotation_source;
        } else {
            device_rotation = detail::probe_device_rotation(impl.io, budget, rotation_source);
            if (impl.options.cache_rotation && device_rotation >= 0) {
                impl.cached_rotation = device_rotation;
                impl.cached_rotation_source = rotation_source;
                impl.has_cached_rotation = true;
            }
        }
    }
    if (device_rotation >= 0) {
        dump_value.rotation = device_rotation;
        dump_value.rotation_source = rotation_source.empty() ? "dumpsys" : rotation_source;
    } else if (hierarchy_rotation >= 0) {
        dump_value.rotation = hierarchy_rotation;
        dump_value.rotation_source = "hierarchy";
    } else {
        dump_value.rotation = 0;
        dump_value.rotation_source = "default";  // 取不到 rotation：dump 里注明
    }
    if (device_rotation >= 0 && hierarchy_rotation >= 0 && device_rotation != hierarchy_rotation) {
        dump_value.rotation_source += "（hierarchy=" + std::to_string(hierarchy_rotation) + "）";
        if (should_log("ui_rotation_mismatch", impl.options.log_throttle_ms)) {
            print(MES::_war, "<adb> UI 采集: rotation 不一致（dumpsys=" +
                                 std::to_string(device_rotation) + "°, hierarchy=" +
                                 std::to_string(hierarchy_rotation) + "°），采用 dumpsys");
        }
    }

    impl.stats.dumps += 1;
    impl.stats.node_count = dump_value.node_count;
    impl.stats.rotation = dump_value.rotation;
    impl.stats.last_duration_us = now_us() - started;
    impl.cache = std::make_shared<ui_dump>(dump_value);
    return adb_result<ui_dump>::success(std::move(dump_value));
}

adb_result<ui_node> ui_inspector::find_by_text(std::string_view needle, bool exact) {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);

    const std::string_view query = needle;
    if (query.empty()) {
        return adb_result<ui_node>::failure(adb_error::invalid_argument, "查询文本为空");
    }
    if (!impl.cache) {
        return adb_result<ui_node>::failure(adb_error::invalid_state, "尚未成功 dump（请先调用 dump()）");
    }
    const ui_node* hit = impl.cache->root.find_first([query, exact](const ui_node& node) {
        std::string_view candidate;
        if (!text_candidate(node, candidate)) {
            return false;
        }
        return exact ? candidate == query : candidate.find(query) != std::string_view::npos;
    });
    if (hit == nullptr) {
        return adb_result<ui_node>::failure(adb_error::node_not_found,
                                            "未找到文本" + std::string(exact ? "等于" : "包含") +
                                                " \"" + std::string(query) + "\" 的节点（已 dump " +
                                                std::to_string(impl.stats.node_count) + " 个节点）");
    }
    return adb_result<ui_node>::success(*hit);
}

adb_result<ui_node> ui_inspector::find_by_resource_id(std::string_view resource_id) {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);

    const std::string_view query = resource_id;
    if (query.empty()) {
        return adb_result<ui_node>::failure(adb_error::invalid_argument, "查询的 resource-id 为空");
    }
    if (!impl.cache) {
        return adb_result<ui_node>::failure(adb_error::invalid_state, "尚未成功 dump（请先调用 dump()）");
    }
    const ui_node* hit = impl.cache->root.find_first(
        [query](const ui_node& node) { return node.resource_id == query; });
    if (hit == nullptr) {
        return adb_result<ui_node>::failure(adb_error::node_not_found,
                                            "未找到 resource-id=\"" + std::string(query) +
                                                "\" 的节点（已 dump " +
                                                std::to_string(impl.stats.node_count) + " 个节点）");
    }
    return adb_result<ui_node>::success(*hit);
}

adb_result<ui_node> ui_inspector::find_by_class(std::string_view class_name) {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);

    const std::string_view query = class_name;
    if (query.empty()) {
        return adb_result<ui_node>::failure(adb_error::invalid_argument, "查询的 class 为空");
    }
    if (!impl.cache) {
        return adb_result<ui_node>::failure(adb_error::invalid_state, "尚未成功 dump（请先调用 dump()）");
    }
    const ui_node* hit = impl.cache->root.find_first(
        [query](const ui_node& node) { return node.class_name == query; });
    if (hit == nullptr) {
        return adb_result<ui_node>::failure(adb_error::node_not_found,
                                            "未找到 class=\"" + std::string(query) + "\" 的节点（已 dump " +
                                                std::to_string(impl.stats.node_count) + " 个节点）");
    }
    return adb_result<ui_node>::success(*hit);
}

adb_result<ui_node> ui_inspector::parse(std::string_view xml, std::string* error) {
    detail::xml_element root;
    detail::xml_parse_error parse_error;
    const detail::xml_parse_options limits;
    if (!detail::parse_xml(xml, limits, root, parse_error)) {
        const std::string message = "UI XML 解析失败: " + parse_error.to_string();
        if (error != nullptr) {
            *error = message;
        }
        return adb_result<ui_node>::failure(adb_error::parse_error, message);
    }
    detail::ui_tree_stat stat;
    auto built = detail::build_ui_tree(root, stat);
    if (!built.ok()) {
        if (error != nullptr) {
            *error = built.error_string();
        }
        return adb_result<ui_node>::failure(built.error(), built.message());
    }
    if (error != nullptr) {
        error->clear();
    }
    return adb_result<ui_node>::success(std::move(built.value()));
}

adb_result<ui_dump> ui_inspector::parse_dump(std::string_view xml, std::string* error) {
    detail::xml_element root;
    detail::xml_parse_error parse_error;
    const detail::xml_parse_options limits;
    if (!detail::parse_xml(xml, limits, root, parse_error)) {
        const std::string message = "UI XML 解析失败: " + parse_error.to_string();
        if (error != nullptr) {
            *error = message;
        }
        return adb_result<ui_dump>::failure(adb_error::parse_error, message);
    }
    detail::ui_tree_stat stat;
    auto built = detail::build_ui_tree(root, stat);
    if (!built.ok()) {
        if (error != nullptr) {
            *error = built.error_string();
        }
        return adb_result<ui_dump>::failure(built.error(), built.message());
    }
    ui_dump dump_value;
    dump_value.root = std::move(built.value());
    dump_value.raw_xml = std::string(xml);
    dump_value.node_count = stat.nodes;
    dump_value.max_depth = stat.max_depth;
    dump_value.captured_at_us = now_us();
    const int hierarchy_rotation = detail::rotation_from_hierarchy(root);
    if (hierarchy_rotation >= 0) {
        dump_value.rotation = hierarchy_rotation;
        dump_value.rotation_source = "hierarchy";
    } else {
        dump_value.rotation = 0;
        dump_value.rotation_source = "default";
    }
    if (error != nullptr) {
        error->clear();
    }
    return adb_result<ui_dump>::success(std::move(dump_value));
}

ui_stats ui_inspector::stats() const {
    const Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);
    return impl.stats;
}

std::string ui_inspector::last_error() const {
    const Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);
    return impl.last_error;
}

void ui_inspector::clear_cache() {
    Impl& impl = *impl_;
    std::lock_guard<std::mutex> lock(impl.mutex);
    impl.cache.reset();
    impl.cached_rotation = -1;
    impl.cached_rotation_source.clear();
    impl.has_cached_rotation = false;
}

} // namespace comm::adb

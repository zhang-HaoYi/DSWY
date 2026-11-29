/**
 * @file touch_device.cpp
 * @brief 触摸设备发现、屏幕几何解析与坐标映射实现
 */

#include "communication/adb/detail/touch_device.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

namespace comm::adb::detail {
namespace {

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

/// 从 pos 起解析一个整数（跳过空白与 '+'，允许负号）；返回是否成功
bool parse_int_at(const std::string& text, std::size_t pos, int& value, std::size_t* next = nullptr) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) {
        ++pos;
    }
    std::size_t begin = pos;
    if (pos < text.size() && (text[pos] == '-' || text[pos] == '+')) {
        ++pos;
    }
    const std::size_t digits_begin = pos;
    while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
        ++pos;
    }
    if (pos == digits_begin) {
        return false;
    }
    value = std::atoi(text.substr(begin, pos - begin).c_str());
    if (next != nullptr) {
        *next = pos;
    }
    return true;
}

/// 解析 "... min 0, max 1080, ..."；缺 min 时按 0 处理
bool parse_min_max(const std::string& line, int& min_value, int& max_value) {
    bool has_min = false;
    bool has_max = false;
    const std::size_t min_pos = line.find("min ");
    if (min_pos != std::string::npos) {
        int value = 0;
        if (parse_int_at(line, min_pos + 4, value)) {
            min_value = value;
            has_min = true;
        }
    }
    const std::size_t max_pos = line.find("max ");
    if (max_pos != std::string::npos) {
        int value = 0;
        if (parse_int_at(line, max_pos + 4, value)) {
            max_value = value;
            has_max = true;
        }
    }
    if (!has_min) {
        min_value = 0;
    }
    return has_max;
}

/// 触摸节点白名单：/dev/input/event<digits>（进 `sh -c` 命令行前的硬校验）
bool is_valid_input_node(const std::string& node) {
    static const std::string prefix = "/dev/input/event";
    if (node.size() <= prefix.size() || node.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    for (std::size_t index = prefix.size(); index < node.size(); ++index) {
        if (node[index] < '0' || node[index] > '9') {
            return false;
        }
    }
    return true;
}

/// 按行切分（兼容 \r\n 与孤立 \r）
std::vector<std::string> split_lines(const std::string& text) {
    std::vector<std::string> lines;
    std::string current;
    for (char c : text) {
        if (c == '\n') {
            lines.push_back(current);
            current.clear();
        } else if (c == '\r') {
            if (!current.empty() && current.back() == '\n') {
                continue;
            }
            lines.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        lines.push_back(current);
    }
    return lines;
}

/// 去掉 name 值的引号
std::string unquote(const std::string& text) {
    std::string value = trim(text);
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
    }
    return value;
}

} // namespace

// ============================================================================
// 解析
// ============================================================================

bool parse_getevent_devices(const std::string& text, std::vector<touch_device_info>& out) {
    bool any = false;
    touch_device_info current;
    bool has_x = false;
    bool has_y = false;

    auto flush = [&]() {
        if (!current.node.empty()) {
            current.has_mt = has_x && has_y;
            out.push_back(current);
            any = true;
        }
        current = touch_device_info{};
        has_x = false;
        has_y = false;
    };

    for (const std::string& raw_line : split_lines(text)) {
        const std::string line = trim(raw_line);
        if (line.empty()) {
            continue;
        }
        if (line.rfind("add device", 0) == 0) {
            flush();
            const std::size_t colon = line.find(':');
            if (colon != std::string::npos) {
                current.node = trim(line.substr(colon + 1));
            }
            continue;
        }
        if (current.node.empty()) {
            continue;
        }
        if (line.rfind("name:", 0) == 0) {
            current.name = unquote(line.substr(5));
            continue;
        }
        if (line.find("ABS_MT_POSITION_X") != std::string::npos) {
            if (parse_min_max(line, current.x.min, current.x.max)) {
                has_x = true;
            }
            continue;
        }
        if (line.find("ABS_MT_POSITION_Y") != std::string::npos) {
            if (parse_min_max(line, current.y.min, current.y.max)) {
                has_y = true;
            }
            continue;
        }
        if (line.find("ABS_MT_SLOT") != std::string::npos) {
            int min_slot = 0;
            int max_slot = 0;
            if (parse_min_max(line, min_slot, max_slot)) {
                current.max_slot = max_slot;
            }
            continue;
        }
        if (line.find("INPUT_PROP_DIRECT") != std::string::npos) {
            current.direct_prop = true;
            continue;
        }
    }
    flush();
    return any;
}

adb_result<touch_device_info> select_touch_device(const std::vector<touch_device_info>& devices) {
    const touch_device_info* best = nullptr;
    std::string seen;  // 诊断用：列出所有候选设备名
    for (const auto& device : devices) {
        if (!seen.empty()) {
            seen += ", ";
        }
        seen += (device.node.empty() ? std::string("<无节点>") : device.node) + "(" +
                (device.name.empty() ? std::string("?") : device.name) + ")";
        if (!device.has_mt || !is_valid_input_node(device.node)) {
            continue;
        }
        if (!device.valid()) {
            continue;
        }
        // 优先 INPUT_PROP_DIRECT 的触摸屏
        if (best == nullptr || (device.direct_prop && !best->direct_prop)) {
            best = &device;
        }
    }
    if (best == nullptr) {
        return adb_result<touch_device_info>::failure(
            adb_error::device_not_found,
            "未找到触摸设备（getevent -pl 中无含 ABS_MT_POSITION_X/Y 的 /dev/input/eventN 节点）；"
            "候选: " +
                (seen.empty() ? std::string("<空>") : seen));
    }
    return adb_result<touch_device_info>::success(*best);
}

bool parse_wm_size(const std::string& text, int& width, int& height) {
    auto parse_after = [&text](const char* marker, int& out_width, int& out_height) {
        const std::size_t pos = text.find(marker);
        if (pos == std::string::npos) {
            return false;
        }
        std::size_t cursor = pos + std::char_traits<char>::length(marker);
        int parsed_width = 0;
        int parsed_height = 0;
        std::size_t next = 0;
        if (!parse_int_at(text, cursor, parsed_width, &next)) {
            return false;
        }
        // 期望紧跟 'x'
        while (next < text.size() && (text[next] == ' ' || text[next] == '\t')) {
            ++next;
        }
        if (next >= text.size() || (text[next] != 'x' && text[next] != 'X')) {
            return false;
        }
        if (!parse_int_at(text, next + 1, parsed_height)) {
            return false;
        }
        if (parsed_width <= 0 || parsed_height <= 0) {
            return false;
        }
        out_width = parsed_width;
        out_height = parsed_height;
        return true;
    };

    // Override size 优先（调用方显式覆盖的显示尺寸）
    if (parse_after("Override size:", width, height)) {
        return true;
    }
    return parse_after("Physical size:", width, height);
}

bool parse_wm_density(const std::string& text, int& density) {
    const std::size_t pos = text.find("density:");
    if (pos == std::string::npos) {
        return false;
    }
    int value = 0;
    if (!parse_int_at(text, pos + 8, value) || value <= 0) {
        return false;
    }
    density = value;
    return true;
}

int parse_surface_orientation(const std::string& text) {
    const std::size_t pos = text.find("SurfaceOrientation:");
    if (pos == std::string::npos) {
        return -1;
    }
    int value = -1;
    if (!parse_int_at(text, pos + 19, value)) {
        return -1;
    }
    if (value < 0 || value > 3) {
        return -1;
    }
    return value;
}

int rotation_from_display_cur(const std::string& text, int panel_width, int panel_height) {
    const std::size_t pos = text.find("cur=");
    if (pos == std::string::npos) {
        return -1;
    }
    int width = 0;
    int height = 0;
    std::size_t cursor = pos + 4;
    std::size_t next = 0;
    if (!parse_int_at(text, cursor, width, &next)) {
        return -1;
    }
    if (next >= text.size() || (text[next] != 'x' && text[next] != 'X')) {
        return -1;
    }
    if (!parse_int_at(text, next + 1, height)) {
        return -1;
    }
    if (width == panel_width && height == panel_height) {
        return 0;
    }
    if (width == panel_height && height == panel_width) {
        // 无法从尺寸区分 90 与 270，按 90 处理（调用方可用 rotation_override 纠正）
        return 90;
    }
    return -1;
}

void compute_logical_size(touch_screen_info& screen) {
    if (screen.rotation == 90 || screen.rotation == 270) {
        screen.logical_width = screen.panel_height;
        screen.logical_height = screen.panel_width;
    } else {
        screen.logical_width = screen.panel_width;
        screen.logical_height = screen.panel_height;
    }
}

// ============================================================================
// 发现
// ============================================================================

adb_result<touch_device_info> discover_touch_device(const touch_exec& exec) {
    if (!exec) {
        return adb_result<touch_device_info>::failure(adb_error::invalid_argument,
                                                     "触摸设备发现缺少命令执行器");
    }
    auto listing = exec({"getevent", "-pl"});
    if (!listing.ok()) {
        return adb_result<touch_device_info>::failure(
            listing.error(), "getevent -pl 执行失败: " + listing.error_string());
    }
    // getevent -pl 可能因个别节点 ioctl 失败返回非 0 但 stdout 完整，故非 0 时仍尝试解析
    if (listing.value().out.empty()) {
        return adb_result<touch_device_info>::failure(
            adb_error::device_not_found,
            "getevent -pl 无输出（退出码 " + std::to_string(listing.value().exit_code) +
                (listing.value().err.empty() ? std::string() : "; stderr: " + listing.value().err) +
                "）");
    }
    std::vector<touch_device_info> devices;
    if (!parse_getevent_devices(listing.value().out, devices)) {
        return adb_result<touch_device_info>::failure(adb_error::device_not_found,
                                                     "getevent -pl 输出无法解析出任何设备");
    }
    return select_touch_device(devices);
}

adb_result<touch_screen_info> discover_screen_geometry(const touch_exec& exec, int rotation_override) {
    if (!exec) {
        return adb_result<touch_screen_info>::failure(adb_error::invalid_argument,
                                                     "屏幕几何发现缺少命令执行器");
    }
    auto size_result = exec({"wm", "size"});
    if (!size_result.ok()) {
        return adb_result<touch_screen_info>::failure(
            size_result.error(), "wm size 执行失败: " + size_result.error_string());
    }
    touch_screen_info screen;
    if (!parse_wm_size(size_result.value().out, screen.panel_width, screen.panel_height)) {
        return adb_result<touch_screen_info>::failure(
            adb_error::internal_error,
            "wm size 输出无法解析: " + trim(size_result.value().out));
    }

    auto density_result = exec({"wm", "density"});
    if (density_result.ok()) {
        (void)parse_wm_density(density_result.value().out, screen.density);
    }

    if (rotation_override == 0 || rotation_override == 90 || rotation_override == 180 ||
        rotation_override == 270) {
        screen.rotation = rotation_override;
        screen.rotation_source = "override";
    } else {
        int rotation = -1;
        auto input_dump = exec({"dumpsys", "input"});
        if (input_dump.ok()) {
            const int orientation = parse_surface_orientation(input_dump.value().out);
            if (orientation >= 0) {
                rotation = orientation * 90;
                screen.rotation_source = "dumpsys input";
            }
        }
        if (rotation < 0) {
            auto window_dump = exec({"dumpsys", "window", "displays"});
            if (window_dump.ok()) {
                const int inferred = rotation_from_display_cur(window_dump.value().out,
                                                              screen.panel_width,
                                                              screen.panel_height);
                if (inferred >= 0) {
                    rotation = inferred;
                    screen.rotation_source = "dumpsys window displays";
                }
            }
        }
        if (rotation < 0) {
            rotation = 0;
            screen.rotation_source = "default";
        }
        screen.rotation = rotation;
    }

    compute_logical_size(screen);
    if (!screen.valid()) {
        return adb_result<touch_screen_info>::failure(
            adb_error::internal_error,
            "屏幕几何无效: panel=" + std::to_string(screen.panel_width) + "x" +
                std::to_string(screen.panel_height) + " rotation=" +
                std::to_string(screen.rotation));
    }
    return adb_result<touch_screen_info>::success(screen);
}

// ============================================================================
// 坐标映射
// ============================================================================

int map_panel_to_raw(double panel_value, int panel_span, const touch_raw_range& range) {
    if (range.max <= range.min || panel_span <= 0) {
        return range.min;
    }
    const double span = static_cast<double>(range.max - range.min + 1);
    long long raw = static_cast<long long>(range.min) +
                    static_cast<long long>(std::llround(panel_value * span / panel_span));
    if (raw < range.min) {
        raw = range.min;
    }
    if (raw > range.max) {
        raw = range.max;
    }
    return static_cast<int>(raw);
}

void map_logical_to_raw(const touch_geometry& geo, double x, double y, int& raw_x, int& raw_y) {
    const touch_device_info& device = geo.device;
    const touch_screen_info& screen = geo.screen;
    if (!device.valid() || !screen.valid()) {
        raw_x = device.x.min;
        raw_y = device.y.min;
        return;
    }

    // 逻辑坐标先钳制到 [0, logical]，再换到面板（自然朝向）坐标
    double lx = x;
    double ly = y;
    if (lx < 0.0) {
        lx = 0.0;
    }
    if (ly < 0.0) {
        ly = 0.0;
    }
    if (lx > static_cast<double>(screen.logical_width)) {
        lx = static_cast<double>(screen.logical_width);
    }
    if (ly > static_cast<double>(screen.logical_height)) {
        ly = static_cast<double>(screen.logical_height);
    }

    double panel_x = lx;
    double panel_y = ly;
    switch (screen.rotation) {
        case 90:
            panel_x = static_cast<double>(screen.panel_width) - ly;
            panel_y = lx;
            break;
        case 180:
            panel_x = static_cast<double>(screen.panel_width) - lx;
            panel_y = static_cast<double>(screen.panel_height) - ly;
            break;
        case 270:
            panel_x = ly;
            panel_y = static_cast<double>(screen.panel_height) - lx;
            break;
        default:
            break;
    }

    raw_x = map_panel_to_raw(panel_x, screen.panel_width, device.x);
    raw_y = map_panel_to_raw(panel_y, screen.panel_height, device.y);
}

std::function<void(double, double, int&, int&)> make_point_mapper(const touch_geometry& geo) {
    return [geo](double x, double y, int& raw_x, int& raw_y) {
        map_logical_to_raw(geo, x, y, raw_x, raw_y);
    };
}

} // namespace comm::adb::detail

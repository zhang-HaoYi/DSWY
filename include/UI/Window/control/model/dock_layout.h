#pragma once

// dock_layout — 布局持久化系统
// 使用 JSON 格式存储布局配置
// 支持自动保存（可配置间隔）、手动保存/加载
// 保存内容：面板位置、大小、停靠区域、浮动状态、展开/折叠状态
// 多布局方案支持

#include "dock_system.h"
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <chrono>
#include <memory>

namespace ui {
namespace control {

// ===== 面板布局数据 =====
struct dock_panel_layout_data {
    std::string id;                 // 面板 ID
    std::string title;              // 标题
    dock_region region = dock_region::left;  // 停靠区域
    rect panel_rect;                // 位置和尺寸（浮动时使用）
    bool visible = true;            // 是否可见
    bool floating = false;          // 是否浮动
    bool collapsed = false;         // 是否折叠
    int order = 0;                  // 在区域中的排序

    std::string to_json() const {
        std::ostringstream oss;
        oss << "{"
            << "\"id\":\"" << escape_json(id) << "\","
            << "\"title\":\"" << escape_json(title) << "\","
            << "\"region\":" << static_cast<int>(region) << ","
            << "\"x\":" << panel_rect.x << ","
            << "\"y\":" << panel_rect.y << ","
            << "\"w\":" << panel_rect.width << ","
            << "\"h\":" << panel_rect.height << ","
            << "\"visible\":" << (visible ? "true" : "false") << ","
            << "\"floating\":" << (floating ? "true" : "false") << ","
            << "\"collapsed\":" << (collapsed ? "true" : "false") << ","
            << "\"order\":" << order
            << "}";
        return oss.str();
    }

    static dock_panel_layout_data from_json(const std::string& json) {
        dock_panel_layout_data data;
        data.id = extract_json_string(json, "id");
        data.title = extract_json_string(json, "title");
        data.region = static_cast<dock_region>(extract_json_int(json, "region"));
        data.panel_rect.x = extract_json_int(json, "x");
        data.panel_rect.y = extract_json_int(json, "y");
        data.panel_rect.width = extract_json_int(json, "w");
        data.panel_rect.height = extract_json_int(json, "h");
        data.visible = extract_json_bool(json, "visible");
        data.floating = extract_json_bool(json, "floating");
        data.collapsed = extract_json_bool(json, "collapsed");
        data.order = extract_json_int(json, "order");
        return data;
    }

    // 以下工具方法设为公有，供 dock_region_layout_data 和 dock_layout_scheme 使用
    static std::string escape_json(const std::string& s) {
        std::string result;
        result.reserve(s.size());
        for (char c : s) {
            switch (c) {
                case '"': result += "\\\""; break;
                case '\\': result += "\\\\"; break;
                case '\n': result += "\\n"; break;
                case '\r': result += "\\r"; break;
                case '\t': result += "\\t"; break;
                default: result += c;
            }
        }
        return result;
    }

    static std::string extract_json_string(const std::string& json, const std::string& key) {
        std::string search = "\"" + key + "\":\"";
        auto pos = json.find(search);
        if (pos == std::string::npos) return {};
        pos += search.size();
        std::string result;
        while (pos < json.size()) {
            if (json[pos] == '\\' && pos + 1 < json.size()) {
                char next = json[pos + 1];
                if (next == '"') result += '"';
                else if (next == '\\') result += '\\';
                else if (next == 'n') result += '\n';
                else if (next == 'r') result += '\r';
                else if (next == 't') result += '\t';
                else result += next;
                pos += 2;
            } else if (json[pos] == '"') {
                break;
            } else {
                result += json[pos];
                pos++;
            }
        }
        return result;
    }

    static int extract_json_int(const std::string& json, const std::string& key) {
        std::string search = "\"" + key + "\":";
        auto pos = json.find(search);
        if (pos == std::string::npos) return 0;
        pos += search.size();
        // 跳过空白
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
        // 解析数字
        bool negative = false;
        if (pos < json.size() && json[pos] == '-') { negative = true; pos++; }
        int val = 0;
        while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
            val = val * 10 + (json[pos] - '0');
            pos++;
        }
        return negative ? -val : val;
    }

    static bool extract_json_bool(const std::string& json, const std::string& key) {
        std::string search = "\"" + key + "\":";
        auto pos = json.find(search);
        if (pos == std::string::npos) return false;
        pos += search.size();
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) pos++;
        if (json.substr(pos, 4) == "true") return true;
        if (json.substr(pos, 5) == "false") return false;
        return false;
    }
};

// ===== 区域布局数据 =====
struct dock_region_layout_data {
    dock_region region = dock_region::left;
    int size = 260;                     // 区域尺寸
    bool visible = true;                // 区域可见性
    std::vector<dock_panel_layout_data> panels;  // 区域中的面板

    std::string to_json() const {
        std::ostringstream oss;
        oss << "{"
            << "\"region\":" << static_cast<int>(region) << ","
            << "\"size\":" << size << ","
            << "\"visible\":" << (visible ? "true" : "false") << ","
            << "\"panels\":[";
        for (size_t i = 0; i < panels.size(); ++i) {
            if (i > 0) oss << ",";
            oss << panels[i].to_json();
        }
        oss << "]}";
        return oss.str();
    }

    static dock_region_layout_data from_json(const std::string& json) {
        dock_region_layout_data data;
        data.region = static_cast<dock_region>(dock_panel_layout_data::extract_json_int(json, "region"));
        data.size = dock_panel_layout_data::extract_json_int(json, "size");
        data.visible = dock_panel_layout_data::extract_json_bool(json, "visible");
        // 解析面板数组
        data.panels = parse_panels_array(json);
        return data;
    }

private:
    static std::vector<dock_panel_layout_data> parse_panels_array(const std::string& json) {
        std::vector<dock_panel_layout_data> panels;
        auto pos = json.find("\"panels\":[");
        if (pos == std::string::npos) return panels;
        pos += 10; // skip "panels":[

        int brace_depth = 0;
        std::string current;
        bool in_string = false;
        for (; pos < json.size(); ++pos) {
            char c = json[pos];
            if (in_string) {
                current += c;
                if (c == '\\' && pos + 1 < json.size()) {
                    current += json[++pos];
                } else if (c == '"') {
                    in_string = false;
                }
            } else {
                if (c == '"') {
                    in_string = true;
                    current += c;
                } else if (c == '{') {
                    if (brace_depth > 0) current += c;
                    brace_depth++;
                } else if (c == '}') {
                    brace_depth--;
                    if (brace_depth > 0) current += c;
                    else if (brace_depth == 0 && !current.empty()) {
                        panels.push_back(dock_panel_layout_data::from_json("{" + current + "}"));
                        current.clear();
                    }
                } else if (c == ',' && brace_depth == 1) {
                    // 跳过
                } else if (brace_depth > 0) {
                    current += c;
                } else if (c == ']') {
                    break;
                }
            }
        }
        return panels;
    }
};

// ===== 完整布局方案 =====
struct dock_layout_scheme {
    std::string name;                   // 方案名称
    std::string description;            // 方案描述
    std::vector<dock_region_layout_data> regions;  // 各区域布局
    std::vector<dock_panel_layout_data> floating_panels;  // 浮动面板
    int splitter_width = 4;             // 分隔条宽度
    int active_panel_count = 0;         // 活跃面板数

    std::string to_json() const {
        std::ostringstream oss;
        oss << "{"
            << "\"name\":\"" << escape_json(name) << "\","
            << "\"description\":\"" << escape_json(description) << "\","
            << "\"splitter_width\":" << splitter_width << ","
            << "\"regions\":[";
        for (size_t i = 0; i < regions.size(); ++i) {
            if (i > 0) oss << ",";
            oss << regions[i].to_json();
        }
        oss << "],\"floating_panels\":[";
        for (size_t i = 0; i < floating_panels.size(); ++i) {
            if (i > 0) oss << ",";
            oss << floating_panels[i].to_json();
        }
        oss << "]}";
        return oss.str();
    }

    static dock_layout_scheme from_json(const std::string& json) {
        dock_layout_scheme scheme;
        scheme.name = dock_panel_layout_data::extract_json_string(json, "name");
        scheme.description = dock_panel_layout_data::extract_json_string(json, "description");
        scheme.splitter_width = dock_panel_layout_data::extract_json_int(json, "splitter_width");
        // 解析区域数组
        scheme.regions = parse_regions_array(json);
        // 解析浮动面板数组
        scheme.floating_panels = parse_panels_array(json, "floating_panels");
        return scheme;
    }

    std::string format_json_pretty(int indent = 2) const {
        // 格式化输出 JSON（用于保存到文件）
        return to_json(); // 简洁实现，实际可美化
    }

private:
    static std::string escape_json(const std::string& s) {
        return dock_panel_layout_data::escape_json(s);
    }

    static std::vector<dock_region_layout_data> parse_regions_array(const std::string& json) {
        std::vector<dock_region_layout_data> regions;
        auto pos = json.find("\"regions\":[");
        if (pos == std::string::npos) return regions;
        pos += 11; // skip "regions":[

        int brace_depth = 0;
        std::string current;
        bool in_string = false;
        for (; pos < json.size(); ++pos) {
            char c = json[pos];
            if (in_string) {
                current += c;
                if (c == '\\' && pos + 1 < json.size()) {
                    current += json[++pos];
                } else if (c == '"') {
                    in_string = false;
                }
            } else {
                if (c == '"') {
                    in_string = true;
                    current += c;
                } else if (c == '{') {
                    if (brace_depth > 0) current += c;
                    brace_depth++;
                } else if (c == '}') {
                    brace_depth--;
                    if (brace_depth > 0) current += c;
                    else if (brace_depth == 0 && !current.empty()) {
                        regions.push_back(dock_region_layout_data::from_json("{" + current + "}"));
                        current.clear();
                    }
                } else if (brace_depth > 0) {
                    current += c;
                } else if (c == ']') {
                    break;
                }
            }
        }
        return regions;
    }

    static std::vector<dock_panel_layout_data> parse_panels_array(const std::string& json, const std::string& key) {
        std::vector<dock_panel_layout_data> panels;
        std::string search = "\"" + key + "\":[";
        auto pos = json.find(search);
        if (pos == std::string::npos) return panels;
        pos += search.size();

        int brace_depth = 0;
        std::string current;
        bool in_string = false;
        for (; pos < json.size(); ++pos) {
            char c = json[pos];
            if (in_string) {
                current += c;
                if (c == '\\' && pos + 1 < json.size()) {
                    current += json[++pos];
                } else if (c == '"') {
                    in_string = false;
                }
            } else {
                if (c == '"') {
                    in_string = true;
                    current += c;
                } else if (c == '{') {
                    if (brace_depth > 0) current += c;
                    brace_depth++;
                } else if (c == '}') {
                    brace_depth--;
                    if (brace_depth > 0) current += c;
                    else if (brace_depth == 0 && !current.empty()) {
                        panels.push_back(dock_panel_layout_data::from_json("{" + current + "}"));
                        current.clear();
                    }
                } else if (brace_depth > 0) {
                    current += c;
                } else if (c == ']') {
                    break;
                }
            }
        }
        return panels;
    }
};

// ===== 布局管理器 =====
// 管理布局方案的保存、加载、自动保存
class dock_layout_manager {
public:
    dock_layout_manager() = default;
    ~dock_layout_manager() {
        stop_auto_save();
    }

    // ===== 方案管理 =====
    void add_scheme(const dock_layout_scheme& scheme) {
        // 替换同名方案
        for (auto& s : schemes_) {
            if (s.name == scheme.name) {
                s = scheme;
                return;
            }
        }
        schemes_.push_back(scheme);
    }

    bool remove_scheme(const std::string& name) {
        auto it = std::remove_if(schemes_.begin(), schemes_.end(),
            [&name](const dock_layout_scheme& s) { return s.name == name; });
        if (it != schemes_.end()) {
            schemes_.erase(it, schemes_.end());
            return true;
        }
        return false;
    }

    dock_layout_scheme* find_scheme(const std::string& name) {
        for (auto& s : schemes_) {
            if (s.name == name) return &s;
        }
        return nullptr;
    }

    const dock_layout_scheme* find_scheme(const std::string& name) const {
        for (auto& s : schemes_) {
            if (s.name == name) return &s;
        }
        return nullptr;
    }

    const std::vector<dock_layout_scheme>& get_schemes() const { return schemes_; }
    size_t get_scheme_count() const { return schemes_.size(); }

    void clear_schemes() { schemes_.clear(); }

    // ===== 从 DockSystem 捕获布局 =====
    dock_layout_scheme capture_layout(dock_system* system, const std::string& name,
                                      const std::string& description = "") {
        dock_layout_scheme scheme;
        scheme.name = name;
        scheme.description = description;
        scheme.splitter_width = system->get_splitter_width();

        // 捕获各区域
        auto capture_region = [&](dock_region region) {
            dock_region_layout_data region_data;
            region_data.region = region;
            region_data.size = system->get_region_size(region);
            region_data.visible = system->is_region_visible(region);

            const auto& panels = system->get_region_panels(region);
            for (size_t i = 0; i < panels.size(); ++i) {
                auto* panel = panels[i];
                if (!panel) continue;

                dock_panel_layout_data panel_data;
                const auto& info = panel->get_panel_info();
                panel_data.id = info.id;
                panel_data.title = info.title;
                panel_data.region = region;
                panel_data.panel_rect = panel->get_bounds();
                panel_data.visible = panel->is_visible();
                panel_data.floating = panel->is_floating();
                panel_data.collapsed = panel->is_collapsed();
                panel_data.order = static_cast<int>(i);
                region_data.panels.push_back(panel_data);
            }
            scheme.regions.push_back(region_data);
        };

        capture_region(dock_region::left);
        capture_region(dock_region::right);
        capture_region(dock_region::top);
        capture_region(dock_region::bottom);

        // 捕获浮动面板
        const auto& floating_windows = system->get_floating_windows();
        for (const auto& fw : floating_windows) {
            auto* panel = system->find_panel(fw.panel_id);
            if (!panel) continue;

            dock_panel_layout_data panel_data;
            const auto& info = panel->get_panel_info();
            panel_data.id = info.id;
            panel_data.title = info.title;
            panel_data.region = dock_region::floating;
            panel_data.panel_rect = fw.window_rect;
            panel_data.visible = panel->is_visible();
            panel_data.floating = true;
            panel_data.collapsed = panel->is_collapsed();
            panel_data.order = static_cast<int>(scheme.floating_panels.size());
            scheme.floating_panels.push_back(panel_data);
        }

        scheme.active_panel_count = static_cast<int>(scheme.regions.size()) +
                                    static_cast<int>(scheme.floating_panels.size());

        // 保存到方案列表
        add_scheme(scheme);
        return scheme;
    }

    // ===== 应用布局到 DockSystem =====
    void apply_layout(dock_system* system, const dock_layout_scheme& scheme) {
        if (!system) return;

        system->set_splitter_width(scheme.splitter_width);

        // 应用区域布局
        for (const auto& region_data : scheme.regions) {
            system->set_region_size(region_data.region, region_data.size);
            system->set_region_visible(region_data.region, region_data.visible);
        }

        // 显示各区域中的面板
        for (const auto& region_data : scheme.regions) {
            for (const auto& panel_data : region_data.panels) {
                system->show_panel(panel_data.id);
                auto* panel = system->find_panel(panel_data.id);
                if (panel) {
                    panel->set_visible(panel_data.visible);
                    panel->set_floating(panel_data.floating);
                    panel->set_collapsed(panel_data.collapsed);
                }
            }
        }

        // 处理浮动面板
        for (const auto& panel_data : scheme.floating_panels) {
            system->show_panel(panel_data.id);
            auto* panel = system->find_panel(panel_data.id);
            if (panel) {
                panel->set_floating(true);
                panel->set_bounds(panel_data.panel_rect);
                panel->set_collapsed(panel_data.collapsed);
            }
        }

        system->recalc_layout();
        if (on_layout_applied_) on_layout_applied_(scheme.name);
    }

    // ===== 文件保存/加载 =====
    bool save_to_file(const std::string& filepath, const std::string& scheme_name) {
        auto* scheme = find_scheme(scheme_name);
        if (!scheme) return false;

        std::ofstream file(filepath);
        if (!file.is_open()) return false;

        file << scheme->format_json_pretty();
        return file.good();
    }

    bool load_from_file(const std::string& filepath) {
        std::ifstream file(filepath);
        if (!file.is_open()) return false;

        std::stringstream buffer;
        buffer << file.rdbuf();
        if (buffer.str().empty()) return false;

        auto scheme = dock_layout_scheme::from_json(buffer.str());
        if (scheme.name.empty()) return false;

        add_scheme(scheme);
        return true;
    }

    // ===== 自动保存 =====
    void start_auto_save(dock_system* system, const std::string& scheme_name,
                         int interval_ms = 30000) {
        auto_save_system_ = system;
        auto_save_scheme_name_ = scheme_name;
        auto_save_interval_ms_ = std::max(1000, interval_ms);
        auto_save_enabled_ = true;
        last_auto_save_time_ = std::chrono::steady_clock::now();
    }

    void stop_auto_save() {
        auto_save_enabled_ = false;
        auto_save_system_ = nullptr;
    }

    bool is_auto_save_enabled() const { return auto_save_enabled_; }

    void update_auto_save() {
        if (!auto_save_enabled_ || !auto_save_system_) return;

        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - last_auto_save_time_).count();

        if (elapsed >= auto_save_interval_ms_) {
            capture_layout(auto_save_system_, auto_save_scheme_name_,
                           "自动保存 - " + auto_save_scheme_name_);
            last_auto_save_time_ = now;
            if (on_auto_save_) on_auto_save_(auto_save_scheme_name_);
        }
    }

    void set_auto_save_interval(int interval_ms) {
        auto_save_interval_ms_ = std::max(1000, interval_ms);
    }

    int get_auto_save_interval() const { return auto_save_interval_ms_; }

    // ===== 手动保存/加载快捷方式 =====
    bool manual_save(dock_system* system, const std::string& name) {
        if (!system) return false;
        capture_layout(system, name, "手动保存 - " + name);
        if (on_layout_saved_) on_layout_saved_(name);
        return true;
    }

    bool manual_load(dock_system* system, const std::string& name) {
        auto* scheme = find_scheme(name);
        if (!scheme || !system) return false;
        apply_layout(system, *scheme);
        if (on_layout_loaded_) on_layout_loaded_(name);
        return true;
    }

    // ===== 回调 =====
    void set_on_layout_saved(std::function<void(const std::string&)> cb) {
        on_layout_saved_ = std::move(cb);
    }
    void set_on_layout_loaded(std::function<void(const std::string&)> cb) {
        on_layout_loaded_ = std::move(cb);
    }
    void set_on_layout_applied(std::function<void(const std::string&)> cb) {
        on_layout_applied_ = std::move(cb);
    }
    void set_on_auto_save(std::function<void(const std::string&)> cb) {
        on_auto_save_ = std::move(cb);
    }

private:
    std::vector<dock_layout_scheme> schemes_;       // 布局方案列表

    // 自动保存
    dock_system* auto_save_system_ = nullptr;
    std::string auto_save_scheme_name_;
    int auto_save_interval_ms_ = 30000;
    bool auto_save_enabled_ = false;
    std::chrono::steady_clock::time_point last_auto_save_time_;

    // 回调
    std::function<void(const std::string&)> on_layout_saved_;
    std::function<void(const std::string&)> on_layout_loaded_;
    std::function<void(const std::string&)> on_layout_applied_;
    std::function<void(const std::string&)> on_auto_save_;
};

} // namespace control
} // namespace ui
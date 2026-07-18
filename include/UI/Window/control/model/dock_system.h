#pragma once

// dock_system — 可拖拽停靠面板系统
// 支持左/右/上/下/中心五个停靠区域，浮动窗口模式
// 面板标题栏、拖拽拆分/合并、拖拽预览、分隔条调整大小
// 类似 VS Code / JetBrains 风格

#include "../base.h"
#include "../../core/ui_renderer.h"
#include "../../core/ui_event.h"
#include "../../core/font_manager.h"
#include "../../theme.h"
#include "panel.h"       // 包含 split_panel
#include <string>
#include <vector>
#include <functional>
#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <ostream>

namespace ui {
namespace control {

// ===== 停靠区域枚举 =====
enum class dock_region {
    left,
    right,
    top,
    bottom,
    center,
    floating
};

// operator<< 重载，供测试框架 debug_test_to_string 使用（ADL 查找）
inline std::ostream& operator<<(std::ostream& os, dock_region region) {
    switch (region) {
        case dock_region::left:    os << "left"; break;
        case dock_region::right:   os << "right"; break;
        case dock_region::top:     os << "top"; break;
        case dock_region::bottom:  os << "bottom"; break;
        case dock_region::center:  os << "center"; break;
        case dock_region::floating: os << "floating"; break;
        default: os << "unknown(" << static_cast<int>(region) << ")"; break;
    }
    return os;
}

// ===== 面板信息（用于注册可停靠面板） =====
struct dock_panel_info {
    std::string id;                 // 唯一标识
    std::string title;              // 显示标题
    std::string tooltip;            // 工具提示
    bool closable = true;           // 是否可关闭
    bool floatable = true;          // 是否可浮动
    int min_width = 100;            // 最小宽度
    int min_height = 60;            // 最小高度
    int default_width = 260;        // 默认宽度
    int default_height = 200;       // 默认高度
    dock_region default_region = dock_region::left;  // 默认停靠区域
    std::function<control_base*()> factory;  // 面板内容工厂（返回控件指针）
};

// ===== 浮动窗口数据 =====
struct floating_window {
    std::string panel_id;           // 关联面板 ID
    rect window_rect;               // 浮动窗口位置和尺寸
    bool is_active = false;         // 是否激活（聚焦）
};

// ===== 拖拽预览状态 =====
struct drag_preview_state {
    bool active = false;            // 是否正在拖拽
    dock_region target_region = dock_region::center;  // 目标区域
    rect preview_rect;              // 预览虚线框位置
    std::string source_panel_id;    // 源面板 ID
    bool show_indicator = true;     // 是否显示区域指示器
};

// ===== 停靠面板控件 =====
// 带标题栏、关闭按钮、浮动/停靠切换按钮的面板容器
class dock_panel : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::panel;
    }

    static control_base* create() { return new dock_panel(); }

    dock_panel() {
        bounds_ = rect(0, 0, 260, 200);
    }

    control_type get_type() const override {
        return control_type::panel;
    }

    // ===== 面板信息 =====
    void set_panel_info(const dock_panel_info& info) {
        info_ = info;
        set_text(info.title);
    }

    const dock_panel_info& get_panel_info() const { return info_; }
    const std::string& get_panel_id() const { return info_.id; }

    // ===== 内容控件管理 =====
    void set_content(control_base* content) {
        content_ = content;
    }

    control_base* get_content() const { return content_; }

    // ===== 标题栏按钮状态 =====
    bool is_close_button_hovered() const { return close_btn_hovered_; }
    bool is_float_button_hovered() const { return float_btn_hovered_; }
    bool is_title_bar_hovered() const { return title_bar_hovered_; }

    // ===== 标题栏操作回调 =====
    void set_on_close(std::function<void()> cb) { on_close_ = std::move(cb); }
    void set_on_toggle_float(std::function<void()> cb) { on_toggle_float_ = std::move(cb); }
    void set_on_drag_start(std::function<void()> cb) { on_drag_start_ = std::move(cb); }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();
        auto& metrics = theme_manager::get().metrics();

        int title_h = title_bar_height_;

        // 绘制面板背景
        renderer->draw_rounded_rect(bounds_, metrics.border_radius_sm,
            pal.surface, pal.outline_variant, 1);

        // 绘制标题栏
        rect title_rect(bounds_.x, bounds_.y, bounds_.width, title_h);
        color title_bg = is_active_ ? pal.primary_container : pal.surface_variant;
        renderer->draw_rounded_rect(title_rect, metrics.border_radius_sm,
            title_bg, color::transparent(), 0);

        // 标题文字
        auto* font = font_manager::instance().get_default_font();
        if (font && !info_.title.empty()) {
            renderer->draw_text(info_.title,
                point(bounds_.x + 8, bounds_.y + (title_h - 14) / 2),
                font, is_active_ ? pal.on_primary_container : pal.on_surface);
        }

        // 关闭按钮（右上角）
        int btn_size = 20;
        int btn_x = bounds_.x + bounds_.width - btn_size - 4;
        int btn_y = bounds_.y + (title_h - btn_size) / 2;
        close_btn_rect_ = rect(btn_x, btn_y, btn_size, btn_size);

        if (info_.closable) {
            color btn_color = close_btn_hovered_ ? pal.error : pal.on_surface_variant;
            renderer->draw_text("X",
                point(btn_x + 4, btn_y + (btn_size - 12) / 2),
                font, btn_color);
        }

        // 浮动/停靠切换按钮
        if (info_.floatable) {
            int float_btn_x = btn_x - btn_size - 2;
            float_btn_rect_ = rect(float_btn_x, btn_y, btn_size, btn_size);
            color fbtn_color = float_btn_hovered_ ? pal.primary : pal.on_surface_variant;
            std::string float_icon = is_floating_ ? "\u23F6" : "\u25A2"; // ⏶ / ▢
            renderer->draw_text(float_icon,
                point(float_btn_x + 4, btn_y + (btn_size - 12) / 2),
                font, fbtn_color);
        }

        // 绘制内容区域
        if (content_ && !is_collapsed_) {
            rect content_rect = get_content_rect();
            renderer->push_scissor(content_rect);
            content_->set_bounds(content_rect);
            content_->render(renderer);
            renderer->pop_scissor();
        }
    }

    // ===== 事件处理 =====
    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (!m) return false;

        if (e.type == ui_event_type::mouse_button_down) {
            if (title_bar_rect().contains(m->x, m->y)) {
                // 检查关闭按钮
                if (info_.closable && close_btn_rect_.contains(m->x, m->y)) {
                    if (on_close_) on_close_();
                    return true;
                }
                // 检查浮动按钮
                if (info_.floatable && float_btn_rect_.contains(m->x, m->y)) {
                    if (on_toggle_float_) on_toggle_float_();
                    return true;
                }
                // 标题栏拖拽开始
                is_dragging_title_ = true;
                drag_start_mouse_ = point(m->x, m->y);
                drag_start_bounds_ = bounds_;
                if (on_drag_start_) on_drag_start_();
                return true;
            }
        }

        if (e.type == ui_event_type::mouse_button_up) {
            is_dragging_title_ = false;
            return false;
        }

        if (e.type == ui_event_type::mouse_motion) {
            // 更新悬停状态
            close_btn_hovered_ = info_.closable && close_btn_rect_.contains(m->x, m->y);
            float_btn_hovered_ = info_.floatable && float_btn_rect_.contains(m->x, m->y);
            title_bar_hovered_ = title_bar_rect().contains(m->x, m->y) && !close_btn_hovered_ && !float_btn_hovered_;

            // 拖拽标题栏移动（浮动模式）
            if (is_dragging_title_ && is_floating_) {
                int dx = m->x - drag_start_mouse_.x;
                int dy = m->y - drag_start_mouse_.y;
                bounds_.x = drag_start_bounds_.x + dx;
                bounds_.y = drag_start_bounds_.y + dy;
                return true;
            }
        }

        // 传递事件给内容控件
        if (content_ && !is_collapsed_) {
            return content_->handle_event(e);
        }

        return bounds_.contains(m->x, m->y);
    }

    // ===== 状态管理 =====
    void set_active(bool active) { is_active_ = active; }
    bool is_active() const { return is_active_; }

    void set_floating(bool floating) { is_floating_ = floating; }
    bool is_floating() const { return is_floating_; }

    void set_collapsed(bool collapsed) { is_collapsed_ = collapsed; }
    bool is_collapsed() const { return is_collapsed_; }

    // ===== 内容区计算 =====
    rect get_content_rect() const {
        int title_h = is_collapsed_ ? 0 : title_bar_height_;
        return rect(bounds_.x + 1, bounds_.y + title_h + 1,
                    bounds_.width - 2, bounds_.height - title_h - 2);
    }

    // ===== 尺寸 =====
    void set_title_bar_height(int h) { title_bar_height_ = h; }
    int get_title_bar_height() const { return title_bar_height_; }

private:
    dock_panel_info info_;
    control_base* content_ = nullptr;

    // 标题栏矩形
    rect title_bar_rect() const {
        return rect(bounds_.x, bounds_.y, bounds_.width, title_bar_height_);
    }

    // 状态
    bool is_active_ = false;
    bool is_floating_ = false;
    bool is_collapsed_ = false;
    int title_bar_height_ = 28;

    // 按钮区域
    rect close_btn_rect_;
    rect float_btn_rect_;
    bool close_btn_hovered_ = false;
    bool float_btn_hovered_ = false;
    bool title_bar_hovered_ = false;

    // 拖拽状态
    bool is_dragging_title_ = false;
    point drag_start_mouse_;
    rect drag_start_bounds_;

    // 回调
    std::function<void()> on_close_;
    std::function<void()> on_toggle_float_;
    std::function<void()> on_drag_start_;
};

// ===== 停靠系统控件 =====
// 管理所有停靠区域和面板，支持拖拽排列
class dock_system : public control_base {
public:
    static constexpr control_type get_static_type() {
        return control_type::dock_system;
    }

    static control_base* create() { return new dock_system(); }

    dock_system() {
        bounds_ = rect(0, 0, 800, 600);
    }

    control_type get_type() const override {
        return control_type::dock_system;
    }

    // ===== 面板注册与取消注册 =====
    void register_panel(const dock_panel_info& info) {
        // 检查是否已注册
        for (auto& p : registered_panels_) {
            if (p.id == info.id) return;
        }
        registered_panels_.push_back(info);
    }

    void unregister_panel(const std::string& id) {
        registered_panels_.erase(
            std::remove_if(registered_panels_.begin(), registered_panels_.end(),
                [&id](const dock_panel_info& p) { return p.id == id; }),
            registered_panels_.end());
    }

    const dock_panel_info* find_registered_panel(const std::string& id) const {
        for (auto& p : registered_panels_) {
            if (p.id == id) return &p;
        }
        return nullptr;
    }

    const std::vector<dock_panel_info>& get_registered_panels() const {
        return registered_panels_;
    }

    // ===== 面板显示/隐藏 =====
    void show_panel(const std::string& id) {
        // 如果已存在于某个区域，激活它
        for (auto& [region, panels] : region_panels_) {
            for (auto& p : panels) {
                if (p->get_panel_id() == id) {
                    p->set_visible(true);
                    activate_panel(id);
                    return;
                }
            }
        }

        // 检查浮动窗口
        for (auto& fw : floating_windows_) {
            if (fw.panel_id == id) {
                auto* panel = find_panel(id);
                if (panel) {
                    panel->set_visible(true);
                    return;
                }
            }
        }

        // 新创建面板
        auto* info = find_registered_panel(id);
        if (!info) return;

        auto* panel = create_panel(*info);
        dock_region region = info->default_region;
        add_panel_to_region(panel, region);
        recalc_layout();
    }

    void hide_panel(const std::string& id) {
        auto* panel = find_panel(id);
        if (panel) {
            panel->set_visible(false);
        }
    }

    void close_panel(const std::string& id) {
        auto* panel = find_panel(id);
        if (!panel) return;

        // 从区域中移除
        for (auto& [region, panels] : region_panels_) {
            auto it = std::remove_if(panels.begin(), panels.end(),
                [&id](dock_panel* p) { return p->get_panel_id() == id; });
            if (it != panels.end()) {
                panels.erase(it, panels.end());
                // 移除 splitter 中的对应部分
                rebuild_region_splitter(region);
                break;
            }
        }

        // 从浮动窗口中移除
        floating_windows_.erase(
            std::remove_if(floating_windows_.begin(), floating_windows_.end(),
                [&id](const floating_window& fw) { return fw.panel_id == id; }),
            floating_windows_.end());

        // 从面板列表中移除
        active_panels_.erase(
            std::remove_if(active_panels_.begin(), active_panels_.end(),
                [&id](const std::unique_ptr<dock_panel>& p) { return p->get_panel_id() == id; }),
            active_panels_.end());

        recalc_layout();
    }

    // ===== 面板查询 =====
    dock_panel* find_panel(const std::string& id) {
        for (auto& p : active_panels_) {
            if (p->get_panel_id() == id) return p.get();
        }
        return nullptr;
    }

    const dock_panel* find_panel(const std::string& id) const {
        for (auto& p : active_panels_) {
            if (p->get_panel_id() == id) return p.get();
        }
        return nullptr;
    }

    void activate_panel(const std::string& id) {
        active_panel_id_ = id;
        for (auto& p : active_panels_) {
            p->set_active(p->get_panel_id() == id);
        }
    }

    const std::string& get_active_panel_id() const { return active_panel_id_; }

    // ===== 区域管理 =====
    void set_region_size(dock_region region, int size) {
        region_sizes_[region] = std::max(min_region_size_, size);
        recalc_layout();
    }

    int get_region_size(dock_region region) const {
        auto it = region_sizes_.find(region);
        return it != region_sizes_.end() ? it->second : default_region_size_;
    }

    // ===== 浮动窗口管理 =====
    void float_panel(const std::string& id) {
        auto* panel = find_panel(id);
        if (!panel) return;

        // 从原区域移除
        for (auto& [region, panels] : region_panels_) {
            auto it = std::remove(panels.begin(), panels.end(), panel);
            if (it != panels.end()) {
                panels.erase(it, panels.end());
                rebuild_region_splitter(region);
                break;
            }
        }

        // 设为浮动
        panel->set_floating(true);
        panel->set_bounds(rect(100, 100, 300, 200)); // 默认浮动位置

        // 记录浮动窗口
        floating_window fw;
        fw.panel_id = id;
        fw.window_rect = panel->get_bounds();
        fw.is_active = true;
        floating_windows_.push_back(fw);

        recalc_layout();
    }

    void dock_panel_to_region(const std::string& id, dock_region region) {
        auto* panel = find_panel(id);
        if (!panel) return;

        // 如果正在浮动，从浮动列表移除
        floating_windows_.erase(
            std::remove_if(floating_windows_.begin(), floating_windows_.end(),
                [&id](const floating_window& fw) { return fw.panel_id == id; }),
            floating_windows_.end());

        panel->set_floating(false);
        add_panel_to_region(panel, region);
        recalc_layout();
    }

    // ===== 拖拽预览 =====
    void set_drag_preview(const drag_preview_state& preview) {
        drag_preview_ = preview;
    }

    const drag_preview_state& get_drag_preview() const { return drag_preview_; }
    void clear_drag_preview() { drag_preview_.active = false; }

    // ===== 区域可见性 =====
    void set_region_visible(dock_region region, bool visible) {
        region_visibility_[region] = visible;
        recalc_layout();
    }

    bool is_region_visible(dock_region region) const {
        auto it = region_visibility_.find(region);
        if (it != region_visibility_.end()) return it->second;
        // 默认显示，如果区域有面板则可见
        auto pit = region_panels_.find(region);
        return pit != region_panels_.end() && !pit->second.empty();
    }

    // ===== 分隔条大小 =====
    void set_splitter_width(int w) { splitter_width_ = w; }
    int get_splitter_width() const { return splitter_width_; }

    // ===== 渲染 =====
    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        auto& pal = theme_manager::get().palette();

        // 渲染中心区域背景
        rect center_rect = get_center_rect();
        renderer->draw_rect(center_rect, pal.background);

        // 渲染各停靠区域
        if (is_region_visible(dock_region::left)) {
            render_region(renderer, dock_region::left);
        }
        if (is_region_visible(dock_region::right)) {
            render_region(renderer, dock_region::right);
        }
        if (is_region_visible(dock_region::top)) {
            render_region(renderer, dock_region::top);
        }
        if (is_region_visible(dock_region::bottom)) {
            render_region(renderer, dock_region::bottom);
        }

        // 渲染中心区域（splitter 或直接内容）
        render_center_region(renderer);

        // 渲染分隔条
        render_splitters(renderer);

        // 渲染拖拽预览
        if (drag_preview_.active) {
            render_drag_preview(renderer);
        }
    }

    // ===== 事件处理 =====
    bool handle_event(ui_event& e) override {
        if (!enabled_ || !visible_) return false;

        auto* m = e.mouse();
        if (!m) return false;

        // 分隔条拖拽
        if (handle_splitter_drag(e)) return true;

        // 区域面板事件
        for (auto& [region, panels] : region_panels_) {
            for (auto* panel : panels) {
                if (panel->is_visible() && panel->handle_event(e)) {
                    return true;
                }
            }
        }

        // 中心区域事件
        if (center_splitter_) {
            if (center_splitter_->handle_event(e)) return true;
        }

        // 浮动窗口事件
        for (auto& fw : floating_windows_) {
            auto* panel = find_panel(fw.panel_id);
            if (panel && panel->is_visible() && panel->handle_event(e)) {
                return true;
            }
        }

        return bounds_.contains(m->x, m->y);
    }

    // ===== 布局 =====
    void on_parent_resize(const rect& available) override {
        mixin::layout_mixin<control_base>::on_parent_resize(bounds_, available);
        recalc_layout();
    }

    // ===== 布局重新计算 =====
    void recalc_layout() {
        calc_region_rects();
        layout_region_panels();
        layout_center_region();
        layout_floating_windows();
    }

    // ===== 获取各区域矩形 =====
    rect get_region_rect(dock_region region) const {
        auto it = region_rects_.find(region);
        return it != region_rects_.end() ? it->second : rect();
    }

    rect get_center_rect() const {
        return center_rect_;
    }

    // ===== 面板列表访问 =====
    const std::vector<dock_panel*>& get_region_panels(dock_region region) const {
        static std::vector<dock_panel*> empty;
        auto it = region_panels_.find(region);
        return it != region_panels_.end() ? it->second : empty;
    }

    const std::vector<floating_window>& get_floating_windows() const {
        return floating_windows_;
    }

    // ===== 回调 =====
    void set_on_panel_closed(std::function<void(const std::string&)> cb) {
        on_panel_closed_ = std::move(cb);
    }
    void set_on_panel_floated(std::function<void(const std::string&)> cb) {
        on_panel_floated_ = std::move(cb);
    }
    void set_on_panel_docked(std::function<void(const std::string&, dock_region)> cb) {
        on_panel_docked_ = std::move(cb);
    }
    void set_on_panel_activated(std::function<void(const std::string&)> cb) {
        on_panel_activated_ = std::move(cb);
    }
    void set_on_layout_changed(std::function<void()> cb) {
        on_layout_changed_ = std::move(cb);
    }

private:
    // ===== 面板数据 =====
    std::vector<dock_panel_info> registered_panels_;              // 已注册面板信息
    std::vector<std::unique_ptr<dock_panel>> active_panels_;      // 活跃面板实例
    std::unordered_map<dock_region, std::vector<dock_panel*>> region_panels_;  // 区域 -> 面板映射
    std::vector<floating_window> floating_windows_;               // 浮动窗口列表
    std::string active_panel_id_;                                  // 当前激活面板 ID

    // ===== 布局数据 =====
    std::unordered_map<dock_region, rect> region_rects_;          // 各区域矩形
    rect center_rect_;                                             // 中心区域矩形
    std::unordered_map<dock_region, int> region_sizes_;           // 各区域尺寸
    std::unordered_map<dock_region, bool> region_visibility_;     // 各区域可见性
    std::unique_ptr<split_panel> center_splitter_;                // 中心区域分割器

    // ===== 分隔条状态 =====
    int splitter_width_ = 4;
    int min_region_size_ = 50;
    int default_region_size_ = 260;
    bool is_dragging_splitter_ = false;
    dock_region dragging_splitter_region_ = dock_region::center;
    int drag_splitter_start_ = 0;
    int drag_splitter_start_size_ = 0;

    // ===== 拖拽预览 =====
    drag_preview_state drag_preview_;

    // ===== 回调 =====
    std::function<void(const std::string&)> on_panel_closed_;
    std::function<void(const std::string&)> on_panel_floated_;
    std::function<void(const std::string&, dock_region)> on_panel_docked_;
    std::function<void(const std::string&)> on_panel_activated_;
    std::function<void()> on_layout_changed_;

    // ===== 创建面板实例 =====
    dock_panel* create_panel(const dock_panel_info& info) {
        auto panel = std::make_unique<dock_panel>();
        panel->set_panel_info(info);

        // 创建内容控件
        if (info.factory) {
            auto* content = info.factory();
            if (content) {
                panel->set_content(content);
            }
        }

        auto* ptr = panel.get();
        active_panels_.push_back(std::move(panel));

        // 设置回调
        ptr->set_on_close([this, id = info.id]() {
            close_panel(id);
            if (on_panel_closed_) on_panel_closed_(id);
        });
        ptr->set_on_toggle_float([this, id = info.id]() {
            auto* p = find_panel(id);
            if (p && p->is_floating()) {
                dock_panel_to_region(id, dock_region::left);
                if (on_panel_docked_) on_panel_docked_(id, dock_region::left);
            } else {
                float_panel(id);
                if (on_panel_floated_) on_panel_floated_(id);
            }
        });
        ptr->set_on_drag_start([this, id = info.id]() {
            // 开始拖拽预览
            drag_preview_.active = true;
            drag_preview_.source_panel_id = id;
        });

        return ptr;
    }

    // ===== 面板添加到区域 =====
    void add_panel_to_region(dock_panel* panel, dock_region region) {
        auto& panels = region_panels_[region];
        if (std::find(panels.begin(), panels.end(), panel) == panels.end()) {
            panels.push_back(panel);
        }
        rebuild_region_splitter(region);
    }

    // ===== 重建区域分割器 =====
    void rebuild_region_splitter(dock_region region) {
        auto& panels = region_panels_[region];
        // 清理空面板的指针
        panels.erase(
            std::remove_if(panels.begin(), panels.end(),
                [](dock_panel* p) { return !p || !p->is_visible(); }),
            panels.end());
    }

    // ===== 计算各区域矩形 =====
    void calc_region_rects() {
        rect available = bounds_;
        int sw = splitter_width_;

        // 左区域
        int left_w = 0;
        if (is_region_visible(dock_region::left)) {
            left_w = get_region_size(dock_region::left);
            region_rects_[dock_region::left] = rect(
                available.x, available.y, left_w, available.height);
            available.x += left_w + sw;
            available.width -= left_w + sw;
        }

        // 右区域
        int right_w = 0;
        if (is_region_visible(dock_region::right)) {
            right_w = get_region_size(dock_region::right);
            region_rects_[dock_region::right] = rect(
                available.x + available.width - right_w, available.y,
                right_w, available.height);
            available.width -= right_w + sw;
        }

        // 上区域
        int top_h = 0;
        if (is_region_visible(dock_region::top)) {
            top_h = get_region_size(dock_region::top);
            region_rects_[dock_region::top] = rect(
                available.x, available.y, available.width, top_h);
            available.y += top_h + sw;
            available.height -= top_h + sw;
        }

        // 下区域
        int bottom_h = 0;
        if (is_region_visible(dock_region::bottom)) {
            bottom_h = get_region_size(dock_region::bottom);
            region_rects_[dock_region::bottom] = rect(
                available.x, available.y + available.height - bottom_h,
                available.width, bottom_h);
            available.height -= bottom_h + sw;
        }

        // 中心区域
        center_rect_ = available;
        region_rects_[dock_region::center] = center_rect_;
    }

    // ===== 布局区域面板 =====
    void layout_region_panels() {
        for (auto& [region, panels] : region_panels_) {
            rect region_rect = get_region_rect(region);
            if (region_rect.width <= 0 || region_rect.height <= 0) continue;

            int count = static_cast<int>(panels.size());
            if (count == 0) continue;

            // 确定面板排列方向
            bool is_horizontal = (region == dock_region::top || region == dock_region::bottom);
            int panel_size = is_horizontal
                ? region_rect.width / count
                : region_rect.height / count;

            int pos = 0;
            for (auto* panel : panels) {
                if (!panel) continue;
                if (is_horizontal) {
                    panel->set_bounds(rect(
                        region_rect.x + pos, region_rect.y,
                        panel_size, region_rect.height));
                } else {
                    panel->set_bounds(rect(
                        region_rect.x, region_rect.y + pos,
                        region_rect.width, panel_size));
                }
                pos += panel_size;
            }
        }
    }

    // ===== 布局中心区域 =====
    void layout_center_region() {
        if (center_rect_.width <= 0 || center_rect_.height <= 0) return;

        // 中心区域使用 split_panel 或直接布局
        if (!center_splitter_) {
            center_splitter_ = std::make_unique<split_panel>();
        }
        center_splitter_->set_bounds(center_rect_);
    }

    // ===== 布局浮动窗口 =====
    void layout_floating_windows() {
        for (auto& fw : floating_windows_) {
            auto* panel = find_panel(fw.panel_id);
            if (panel) {
                panel->set_bounds(fw.window_rect);
            }
        }
    }

    // ===== 渲染区域 =====
    void render_region(ui_renderer* renderer, dock_region region) {
        auto& pal = theme_manager::get().palette();
        rect region_rect = get_region_rect(region);

        if (region_rect.width <= 0 || region_rect.height <= 0) return;

        // 绘制区域背景
        renderer->draw_rect(region_rect, pal.surface_variant, pal.outline_variant, 1);

        // 渲染区域内的面板
        auto it = region_panels_.find(region);
        if (it != region_panels_.end()) {
            for (auto* panel : it->second) {
                if (panel && panel->is_visible()) {
                    panel->render(renderer);
                }
            }
        }
    }

    // ===== 渲染中心区域 =====
    void render_center_region(ui_renderer* renderer) {
        if (center_splitter_ && center_rect_.width > 0 && center_rect_.height > 0) {
            center_splitter_->render(renderer);
        }
    }

    // ===== 渲染分隔条 =====
    void render_splitters(ui_renderer* renderer) {
        auto& pal = theme_manager::get().palette();
        int sw = splitter_width_;

        auto render_splitter = [&](dock_region region, bool is_horizontal) {
            if (!is_region_visible(region)) return;
            rect r = get_region_rect(region);
            if (r.width <= 0 || r.height <= 0) return;

            rect splitter_rect;
            if (is_horizontal) {
                // 上下区域的分隔条在底部/顶部
                splitter_rect = rect(r.x, r.y + r.height, r.width, sw);
            } else {
                // 左右区域的分隔条在右侧/左侧
                splitter_rect = rect(r.x + r.width, r.y, sw, r.height);
            }
            renderer->draw_rect(splitter_rect, pal.outline_variant, color::transparent(), 0);
        };

        render_splitter(dock_region::left, false);
        render_splitter(dock_region::right, false);
        render_splitter(dock_region::top, true);
        render_splitter(dock_region::bottom, true);
    }

    // ===== 渲染拖拽预览 =====
    void render_drag_preview(ui_renderer* renderer) {
        if (!drag_preview_.active) return;

        auto& pal = theme_manager::get().palette();

        // 绘制区域高亮指示器
        if (drag_preview_.show_indicator) {
            // 目标区域高亮边框
            rect target_rect;
            switch (drag_preview_.target_region) {
                case dock_region::left:
                    target_rect = get_region_rect(dock_region::left);
                    if (target_rect.width <= 0) {
                        target_rect = rect(bounds_.x, bounds_.y,
                            get_region_size(dock_region::left), bounds_.height);
                    }
                    break;
                case dock_region::right:
                    target_rect = get_region_rect(dock_region::right);
                    if (target_rect.width <= 0) {
                        int w = get_region_size(dock_region::right);
                        target_rect = rect(bounds_.x + bounds_.width - w,
                            bounds_.y, w, bounds_.height);
                    }
                    break;
                case dock_region::top:
                    target_rect = get_region_rect(dock_region::top);
                    if (target_rect.height <= 0) {
                        target_rect = rect(bounds_.x, bounds_.y,
                            bounds_.width, get_region_size(dock_region::top));
                    }
                    break;
                case dock_region::bottom:
                    target_rect = get_region_rect(dock_region::bottom);
                    if (target_rect.height <= 0) {
                        int h = get_region_size(dock_region::bottom);
                        target_rect = rect(bounds_.x, bounds_.y + bounds_.height - h,
                            bounds_.width, h);
                    }
                    break;
                default:
                    target_rect = center_rect_;
                    break;
            }

            // 绘制半透明高亮区域
            if (target_rect.width > 0 && target_rect.height > 0) {
                color highlight = pal.primary.with_alpha(60);
                renderer->draw_rect(target_rect, highlight, pal.primary, 2);
            }
        }

        // 绘制预览虚线框
        if (drag_preview_.preview_rect.width > 0 && drag_preview_.preview_rect.height > 0) {
            rect pr = drag_preview_.preview_rect;
            // 使用半透明边框表示预览
            color preview_color = pal.primary.with_alpha(120);
            // 绘制虚线效果的边框
            renderer->draw_rect(rect(pr.x, pr.y, pr.width, 2), preview_color);  // 上
            renderer->draw_rect(rect(pr.x, pr.y + pr.height - 2, pr.width, 2), preview_color);  // 下
            renderer->draw_rect(rect(pr.x, pr.y, 2, pr.height), preview_color);  // 左
            renderer->draw_rect(rect(pr.x + pr.width - 2, pr.y, 2, pr.height), preview_color);  // 右
        }
    }

    // ===== 分隔条拖拽处理 =====
    bool handle_splitter_drag(ui_event& e) {
        auto* m = e.mouse();
        if (!m) return false;

        if (e.type == ui_event_type::mouse_button_down) {
            // 检查是否点击了分隔条
            for (auto region : {dock_region::left, dock_region::right,
                                dock_region::top, dock_region::bottom}) {
                if (!is_region_visible(region)) continue;
                rect r = get_region_rect(region);
                if (r.width <= 0 || r.height <= 0) continue;

                rect splitter_rect;
                int sw = splitter_width_;
                if (region == dock_region::left) {
                    splitter_rect = rect(r.x + r.width, r.y, sw, r.height);
                } else if (region == dock_region::right) {
                    splitter_rect = rect(r.x - sw, r.y, sw, r.height);
                } else if (region == dock_region::top) {
                    splitter_rect = rect(r.x, r.y + r.height, r.width, sw);
                } else {
                    splitter_rect = rect(r.x, r.y - sw, r.width, sw);
                }

                if (splitter_rect.contains(m->x, m->y)) {
                    is_dragging_splitter_ = true;
                    dragging_splitter_region_ = region;
                    drag_splitter_start_ = (region == dock_region::left || region == dock_region::right) ? m->x : m->y;
                    drag_splitter_start_size_ = get_region_size(region);
                    return true;
                }
            }
        }

        if (e.type == ui_event_type::mouse_button_up) {
            is_dragging_splitter_ = false;
            if (on_layout_changed_) on_layout_changed_();
            return false;
        }

        if (e.type == ui_event_type::mouse_motion && is_dragging_splitter_) {
            int current = (dragging_splitter_region_ == dock_region::left ||
                          dragging_splitter_region_ == dock_region::right) ? m->x : m->y;
            int delta = current - drag_splitter_start_;

            // 左右区域：正方向向右/左
            if (dragging_splitter_region_ == dock_region::left) {
                delta = current - drag_splitter_start_;
            } else if (dragging_splitter_region_ == dock_region::right) {
                delta = drag_splitter_start_ - current;
            } else if (dragging_splitter_region_ == dock_region::top) {
                delta = current - drag_splitter_start_;
            } else { // bottom
                delta = drag_splitter_start_ - current;
            }

            int new_size = std::max(min_region_size_,
                drag_splitter_start_size_ + delta);
            set_region_size(dragging_splitter_region_, new_size);
            return true;
        }

        return false;
    }
};

} // namespace control
} // namespace ui
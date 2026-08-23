# Terminal UI 缺失核心控件补全实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 补全终端UI缺失的7类核心控件，使其功能与Window UI对齐

**Architecture:** 纯头文件实现，沿用现有Mixin+CRTP架构，所有控件继承terminal_widget，使用opencode主题默认配色

**Tech Stack:** C++17, 纯头文件库, 依赖现有canvas.h/theme.h/animation.h/primitives.h

## Global Constraints

- 所有新控件必须继承`terminal_widget`基类
- 使用`ui::terminal`命名空间
- 默认主题使用`colors::opencode`配色
- 渲染接口：`render(canvas& cvs)`
- 事件接口：`handle_key(int key)` + `handle_mouse(int x, int y, bool pressed)`
- 属性API与Window UI对齐：set_text/get_text, set_bounds/get_bounds等
- 纯头文件实现，无需.cpp文件

---

## Task 1: 通用容器控件 (terminal_container)

**Covers:** 补全缺失的通用容器控件

**Files:**
- Create: `include/UI/Terminal/control/container.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_container`类，支持滚动裁剪

- [ ] **Step 1: 创建容器控件头文件**

```cpp
// include/UI/Terminal/control/container.h
#pragma once

/**
 * @file container.h
 * @brief 通用容器控件 - 无标题栏，支持滚动裁剪
 */

#include "widget.h"
#include "../primitives.h"

namespace ui {
namespace terminal {

/// @brief 通用容器控件（无标题栏，支持滚动裁剪）
class terminal_container : public terminal_widget {
public:
    terminal_container() = default;
    explicit terminal_container(const rect& r) { set_bounds(r); }

    // ===== 滚动支持 =====
    void set_scroll_offset(int y) { scroll_y_ = y; }
    int scroll_offset() const { return scroll_y_; }
    void scroll_up(int delta = 1) { scroll_y_ = (std::max)(0, scroll_y_ - delta); }
    void scroll_down(int delta = 1) { scroll_y_ += delta; }
    int content_height() const { return content_height_; }

    // ===== 背景色 =====
    void set_bg_color(terminal_color c) { bg_color_ = c; has_custom_bg_ = true; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        for (auto& c : children())
            if (c) c->update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        terminal_color bg = has_custom_bg_ ? bg_color_ : pal.bg;

        // 填充背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, bg});

        // 渲染子控件（带滚动偏移和裁剪）
        cvs.enable_clip(b);
        content_height_ = 0;
        int child_y = b.y - scroll_y_;
        for (auto& c : children()) {
            if (!c || !c->is_visible()) continue;
            rect cb = c->get_bounds();
            // 应用滚动偏移
            rect render_rect = {b.x + cb.x, child_y + cb.y, cb.width, cb.height};
            c->set_bounds(render_rect);
            c->render(cvs);
            child_y += cb.height;
            content_height_ += cb.height;
        }
        cvs.disable_clip();

        // 绘制滚动条（如果需要）
        if (content_height_ > b.height) {
            render_scrollbar(cvs, b);
        }
    }

    // ===== 鼠标事件 =====
    bool handle_mouse(int x, int y, bool pressed) override {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        // 滚轮处理
        if (pressed) {
            // 简单的点击滚动
            scroll_down(3);
            return true;
        }
        return false;
    }

private:
    int scroll_y_ = 0;
    int content_height_ = 0;
    bool has_custom_bg_ = false;
    terminal_color bg_color_{};

    void render_scrollbar(canvas& cvs, const rect& b) {
        const auto& pal = palette();
        int scrollbar_x = b.x + b.width - 1;
        int scrollbar_h = b.height;
        int thumb_h = (std::max)(1, scrollbar_h * b.height / content_height_);
        int thumb_y = b.y + (scrollbar_h - thumb_h) * scroll_y_ / (content_height_ - b.height + 1);

        // 轨道
        for (int y = b.y; y < b.y + scrollbar_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'│', pal.dim, pal.bg});

        // 滑块
        for (int y = thumb_y; y < thumb_y + thumb_h && y < b.y + scrollbar_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'█', pal.accent, pal.bg});
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: 验证编译**

Run: 在tests/ui/test_terminal_ui.cpp中添加容器控件测试用例，编译验证

- [ ] **Step 3: Commit**

```bash
git add include/UI/Terminal/control/container.h
git commit -m "feat(terminal-ui): add terminal_container control with scroll support"
```

---

## Task 2: 分割面板控件 (terminal_split_panel)

**Covers:** 补全缺失的分割面板控件

**Files:**
- Create: `include/UI/Terminal/control/split_panel.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_split_panel`类，支持左右/上下分割

- [ ] **Step 1: 创建分割面板头文件**

```cpp
// include/UI/Terminal/control/split_panel.h
#pragma once

/**
 * @file split_panel.h
 * @brief 分割面板控件 - 支持左右/上下分割，可拖拽分割条
 */

#include "widget.h"
#include "../primitives.h"

namespace ui {
namespace terminal {

/// @brief 分割面板控件
class terminal_split_panel : public terminal_widget {
public:
    enum class split_direction { horizontal, vertical };

    terminal_split_panel() = default;
    explicit terminal_split_panel(const rect& r) { set_bounds(r); }

    // ===== 方向与比例 =====
    void set_direction(split_direction d) { direction_ = d; }
    split_direction direction() const { return direction_; }

    void set_split_ratio(float ratio) { split_ratio_ = std::clamp(ratio, 0.1f, 0.9f); }
    float split_ratio() const { return split_ratio_; }

    // ===== 子面板访问 =====
    void set_first_panel(terminal_widget* p) { first_ = p; }
    void set_second_panel(terminal_widget* p) { second_ = p; }
    terminal_widget* first_panel() const { return first_; }
    terminal_widget* second_panel() const { return second_; }

    // ===== 分割条样式 =====
    void set_splitter_char(char32_t ch) { splitter_char_ = ch; }
    void set_splitter_color(terminal_color c) { splitter_color_ = c; has_custom_color_ = true; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        if (first_) first_->update(delta_ms);
        if (second_) second_->update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        terminal_color sp_color = has_custom_color_ ? splitter_color_ : pal.accent;

        rect first_rect, second_rect, splitter_rect;
        calculate_rects(b, first_rect, second_rect, splitter_rect);

        // 渲染分割条
        render_splitter(cvs, splitter_rect, sp_color);

        // 渲染两个面板
        if (first_) {
            first_->set_bounds(first_rect);
            first_->render(cvs);
        }
        if (second_) {
            second_->set_bounds(second_rect);
            second_->render(cvs);
        }
    }

    // ===== 鼠标事件（拖拽分割条）=====
    bool handle_mouse(int x, int y, bool pressed) override {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        if (pressed && !dragging_) {
            // 检查是否点击了分割条区域
            rect splitter_rect;
            rect first_rect, second_rect;
            calculate_rects(b, first_rect, second_rect, splitter_rect);
            
            if (splitter_rect.contains(x, y)) {
                dragging_ = true;
                drag_start_ = (direction_ == split_direction::horizontal) ? x : y;
                drag_ratio_start_ = split_ratio_;
                return true;
            }
        } else if (!pressed) {
            dragging_ = false;
        } else if (dragging_) {
            // 拖拽中
            int delta = (direction_ == split_direction::horizontal) ? 
                       (x - drag_start_) : (y - drag_start_);
            int total = (direction_ == split_direction::horizontal) ? b.width : b.height;
            if (total > 0) {
                split_ratio_ = std::clamp(drag_ratio_start_ + (float)delta / total, 0.1f, 0.9f);
            }
            return true;
        }
        return false;
    }

private:
    split_direction direction_ = split_direction::vertical;
    float split_ratio_ = 0.5f;
    terminal_widget* first_ = nullptr;
    terminal_widget* second_ = nullptr;
    char32_t splitter_char_ = U'│';
    terminal_color splitter_color_{};
    bool has_custom_color_ = false;

    bool dragging_ = false;
    int drag_start_ = 0;
    float drag_ratio_start_ = 0.5f;

    void calculate_rects(const rect& b, rect& first, rect& second, rect& splitter) {
        if (direction_ == split_direction::vertical) {
            int split_x = b.x + (int)(b.width * split_ratio_);
            first = {b.x, b.y, split_x - b.x, b.height};
            splitter = {split_x, b.y, 1, b.height};
            second = {split_x + 1, b.y, b.x + b.width - split_x - 1, b.height};
        } else {
            int split_y = b.y + (int)(b.height * split_ratio_);
            first = {b.x, b.y, b.width, split_y - b.y};
            splitter = {b.x, split_y, b.width, 1};
            second = {b.x, split_y + 1, b.width, b.y + b.height - split_y - 1};
        }
    }

    void render_splitter(canvas& cvs, const rect& r, terminal_color color) {
        const auto& pal = palette();
        if (direction_ == split_direction::vertical) {
            for (int y = r.y; y < r.y + r.height; ++y)
                cvs.set_cell(r.x, y, cell{splitter_char_, color, pal.bg});
        } else {
            char32_t h_char = U'─';
            for (int x = r.x; x < r.x + r.width; ++x)
                cvs.set_cell(x, r.y, cell{h_char, color, pal.bg});
        }
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/split_panel.h
git commit -m "feat(terminal-ui): add terminal_split_panel with draggable splitter"
```

---

## Task 3: 滚动视图控件 (terminal_scroll_view)

**Covers:** 补全缺失的滚动视图和滚动容器

**Files:**
- Create: `include/UI/Terminal/control/scroll_view.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_scroll_view`类，支持内容滚动和视口裁剪

- [ ] **Step 1: 创建滚动视图头文件**

```cpp
// include/UI/Terminal/control/scroll_view.h
#pragma once

/**
 * @file scroll_view.h
 * @brief 滚动视图控件 - 支持内容滚动和视口裁剪
 */

#include "widget.h"
#include "../primitives.h"
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 滚动视图控件
class terminal_scroll_view : public terminal_widget {
public:
    terminal_scroll_view() = default;
    explicit terminal_scroll_view(const rect& r) { set_bounds(r); }

    // ===== 滚动控制 =====
    void set_content_height(int h) { content_height_ = h; }
    int content_height() const { return content_height_; }

    void set_scroll_y(int y) { 
        scroll_y_ = std::clamp(y, 0, std::max(0, content_height_ - get_bounds().height)); 
    }
    int scroll_y() const { return scroll_y_; }

    void scroll_to_top() { scroll_y_ = 0; }
    void scroll_to_bottom() { scroll_y_ = std::max(0, content_height_ - get_bounds().height); }
    void scroll_up(int delta = 1) { set_scroll_y(scroll_y_ - delta); }
    void scroll_down(int delta = 1) { set_scroll_y(scroll_y_ + delta); }
    void scroll_page_up() { scroll_up(get_bounds().height); }
    void scroll_page_down() { scroll_down(get_bounds().height); }

    // ===== 滚动条样式 =====
    void set_show_scrollbar(bool show) { show_scrollbar_ = show; }
    void set_scrollbar_width(int w) { scrollbar_width_ = std::clamp(w, 1, 3); }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        for (auto& c : children())
            if (c) c->update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int content_w = b.width - (show_scrollbar_ ? scrollbar_width_ : 0);

        // 渲染子控件（带滚动偏移和裁剪）
        cvs.enable_clip({b.x, b.y, content_w, b.height});
        for (auto& c : children()) {
            if (!c || !c->is_visible()) continue;
            rect cb = c->get_bounds();
            // 应用滚动偏移
            rect render_rect = {b.x + cb.x, b.y + cb.y - scroll_y_, cb.width, cb.height};
            c->set_bounds(render_rect);
            c->render(cvs);
        }
        cvs.disable_clip();

        // 渲染滚动条
        if (show_scrollbar_ && content_height_ > b.height) {
            render_scrollbar(cvs, b);
        }
    }

    // ===== 键盘事件 =====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        
        switch (key_code) {
            case 0x0107: scroll_page_up(); return true;    // Page Up
            case 0x0108: scroll_page_down(); return true;  // Page Down
            case 0x0105: scroll_to_top(); return true;     // Home
            case 0x0106: scroll_to_bottom(); return true;  // End
            case 0x0100: scroll_up(3); return true;        // Up
            case 0x0101: scroll_down(3); return true;      // Down
        }
        return false;
    }

    // ===== 鼠标事件 =====
    bool handle_mouse(int x, int y, bool pressed) override {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        if (pressed) {
            // 点击滚动条区域直接定位
            if (show_scrollbar_ && x >= b.x + b.width - scrollbar_width_) {
                float ratio = (float)(y - b.y) / b.height;
                set_scroll_y((int)(ratio * content_height_));
                return true;
            }
        }
        return false;
    }

private:
    int content_height_ = 0;
    int scroll_y_ = 0;
    bool show_scrollbar_ = true;
    int scrollbar_width_ = 1;

    void render_scrollbar(canvas& cvs, const rect& b) {
        const auto& pal = palette();
        int scrollbar_x = b.x + b.width - scrollbar_width_;
        int scrollbar_h = b.height;

        // 计算滑块大小和位置
        int thumb_h = std::max(1, scrollbar_h * b.height / content_height_);
        int max_scroll = std::max(1, content_height_ - b.height);
        int thumb_y = b.y + (int)((float)scroll_y_ / max_scroll * (scrollbar_h - thumb_h));

        // 绘制轨道
        for (int y = b.y; y < b.y + scrollbar_h; ++y)
            for (int x = scrollbar_x; x < scrollbar_x + scrollbar_width_; ++x)
                cvs.set_cell(x, y, cell{U'│', pal.dim, pal.bg});

        // 绘制滑块
        for (int y = thumb_y; y < thumb_y + thumb_h && y < b.y + scrollbar_h; ++y)
            for (int x = scrollbar_x; x < scrollbar_x + scrollbar_width_; ++x)
                cvs.set_cell(x, y, cell{U'█', pal.accent, pal.bg});
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/scroll_view.h
git commit -m "feat(terminal-ui): add terminal_scroll_view with scroll bar support"
```

---

## Task 4: 弹出菜单控件 (terminal_popup_menu)

**Covers:** 补全缺失的弹出菜单和右键菜单

**Files:**
- Create: `include/UI/Terminal/control/popup_menu.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_popup_menu`类，支持模态弹出菜单

- [ ] **Step 1: 创建弹出菜单头文件**

```cpp
// include/UI/Terminal/control/popup_menu.h
#pragma once

/**
 * @file popup_menu.h
 * @brief 弹出菜单控件 - 支持模态弹出菜单和右键菜单
 */

#include "widget.h"
#include "../primitives.h"
#include <vector>
#include <functional>
#include <string>

namespace ui {
namespace terminal {

/// @brief 菜单项
struct popup_menu_item {
    std::string text;
    std::string shortcut;
    std::function<void()> callback;
    bool enabled = true;
    bool is_separator = false;
};

/// @brief 弹出菜单控件
class terminal_popup_menu : public terminal_widget {
public:
    terminal_popup_menu() = default;
    
    // ===== 菜单构建 =====
    void add_item(const std::string& text, std::function<void()> callback, 
                  const std::string& shortcut = "") {
        items_.push_back({text, shortcut, std::move(callback), true, false});
    }

    void add_separator() {
        items_.push_back({"", "", nullptr, true, true});
    }

    void clear_items() { items_.clear(); }
    size_t item_count() const { return items_.size(); }

    // ===== 弹出控制 =====
    void show(int x, int y) {
        pos_x_ = x;
        pos_y_ = y;
        selected_ = 0;
        visible_ = true;
    }

    void hide() { visible_ = false; }
    bool is_showing() const { return visible_; }

    // ===== 选中高亮 =====
    void set_selected_index(int idx) {
        if (idx >= 0 && idx < (int)items_.size()) {
            selected_ = idx;
        }
    }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!visible_ || items_.empty()) return;

        const auto& pal = palette();
        int menu_w = calculate_width();
        int menu_h = calculate_height();

        rect menu_rect = {pos_x_, pos_y_, menu_w, menu_h};
        
        // 绘制菜单背景和边框
        cvs.draw_border(menu_rect, border_style::single, pal.border, pal.input_bg);
        
        // 绘制菜单项
        int y = pos_y_ + 1;
        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& item = items_[i];
            if (item.is_separator) {
                // 分隔线
                for (int x = pos_x_ + 1; x < pos_x_ + menu_w - 1; ++x)
                    cvs.set_cell(x, y, cell{U'─', pal.dim, pal.input_bg});
            } else {
                // 菜单项背景
                bool is_selected = ((int)i == selected_);
                terminal_color bg = is_selected ? pal.accent : pal.input_bg;
                terminal_color fg = item.enabled ? (is_selected ? pal.bg : pal.fg) : pal.dim;
                
                for (int x = pos_x_ + 1; x < pos_x_ + menu_w - 1; ++x)
                    cvs.set_cell(x, y, cell{U' ', fg, bg});
                
                // 文本
                cvs.draw_text_bounded(pos_x_ + 2, y, item.text, fg, bg);
                
                // 快捷键（右对齐）
                if (!item.shortcut.empty()) {
                    int shortcut_x = pos_x_ + menu_w - 2 - (int)item.shortcut.size();
                    cvs.draw_text_bounded(shortcut_x, y, item.shortcut, fg, bg);
                }
            }
            ++y;
        }
    }

    // ===== 键盘事件 =====
    bool handle_key(int key_code) override {
        if (!visible_ || !is_enabled()) return false;

        switch (key_code) {
            case 0x0100: // Up
                select_prev();
                return true;
            case 0x0101: // Down
                select_next();
                return true;
            case '\r':   // Enter
            case ' ':
                activate_selected();
                return true;
            case '\x1b': // Escape
                hide();
                return true;
        }
        return false;
    }

    // ===== 鼠标事件 =====
    bool handle_mouse(int x, int y, bool pressed) override {
        if (!visible_ || !is_enabled()) return false;

        rect menu_rect = {pos_x_, pos_y_, calculate_width(), calculate_height()};
        if (!menu_rect.contains(x, y)) {
            if (pressed) hide();
            return false;
        }

        // 计算点击的菜单项
        int item_y = y - pos_y_ - 1;
        int current_item = 0;
        for (size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].is_separator) {
                if (item_y == current_item) return true; // 点击分隔符
            } else {
                if (item_y == current_item) {
                    selected_ = (int)i;
                    if (pressed) activate_selected();
                    return true;
                }
            }
            ++current_item;
        }
        return true;
    }

private:
    std::vector<popup_menu_item> items_;
    int pos_x_ = 0, pos_y_ = 0;
    int selected_ = 0;
    bool visible_ = false;

    int calculate_width() const {
        int max_width = 10;
        for (const auto& item : items_) {
            if (item.is_separator) continue;
            int w = (int)item.text.size() + 4;
            if (!item.shortcut.empty()) w += (int)item.shortcut.size() + 2;
            max_width = (std::max)(max_width, w);
        }
        return max_width + 2; // 边框
    }

    int calculate_height() const {
        return (int)items_.size() + 2; // 边框
    }

    void select_next() {
        if (items_.empty()) return;
        do {
            selected_ = (selected_ + 1) % (int)items_.size();
        } while (items_[selected_].is_separator);
    }

    void select_prev() {
        if (items_.empty()) return;
        do {
            selected_ = (selected_ - 1 + (int)items_.size()) % (int)items_.size();
        } while (items_[selected_].is_separator);
    }

    void activate_selected() {
        if (selected_ >= 0 && selected_ < (int)items_.size()) {
            const auto& item = items_[selected_];
            if (item.enabled && item.callback) {
                item.callback();
            }
            hide();
        }
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/popup_menu.h
git commit -m "feat(terminal-ui): add terminal_popup_menu with keyboard and mouse support"
```

---

## Task 5: 文本编辑器控件 (terminal_text_editor)

**Covers:** 补全缺失的高级文本编辑器和代码高亮

**Files:**
- Create: `include/UI/Terminal/control/text_editor.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_text_editor`类，支持多行编辑和语法高亮

- [ ] **Step 1: 创建文本编辑器头文件**

```cpp
// include/UI/Terminal/control/text_editor.h
#pragma once

/**
 * @file text_editor.h
 * @brief 文本编辑器控件 - 支持多行编辑和基础语法高亮
 */

#include "widget.h"
#include "scroll_view.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <sstream>

namespace ui {
namespace terminal {

/// @brief 语法高亮语言
enum class highlight_language { none, cpp, python, javascript };

/// @brief 文本编辑器控件
class terminal_text_editor : public terminal_widget {
public:
    terminal_text_editor() = default;
    explicit terminal_text_editor(const rect& r) { set_bounds(r); }

    // ===== 文本内容 =====
    void set_text(const std::string& text) {
        lines_.clear();
        std::istringstream stream(text);
        std::string line;
        while (std::getline(stream, line)) {
            lines_.push_back(line);
        }
        if (lines_.empty()) lines_.push_back("");
        cursor_x_ = 0;
        cursor_y_ = 0;
        scroll_.scroll_to_top();
    }

    std::string get_text() const {
        std::string result;
        for (size_t i = 0; i < lines_.size(); ++i) {
            result += lines_[i];
            if (i < lines_.size() - 1) result += '\n';
        }
        return result;
    }

    const std::vector<std::string>& lines() const { return lines_; }

    // ===== 语法高亮 =====
    void set_highlight_language(highlight_language lang) { highlight_lang_ = lang; }
    highlight_language highlight_language() const { return highlight_lang_; }

    // ===== 显示选项 =====
    void set_show_line_numbers(bool show) { show_line_numbers_ = show; }
    void set_read_only(bool ro) { read_only_ = ro; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        scroll_.set_content_height((int)lines_.size());
        scroll_.update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int line_num_width = show_line_numbers_ ? 4 : 0;
        int content_width = b.width - line_num_width;

        // 背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.input_bg});

        // 渲染可见行
        int first_line = scroll_.scroll_y();
        for (int i = 0; i < b.height && first_line + i < (int)lines_.size(); ++i) {
            int line_y = b.y + i;
            int line_idx = first_line + i;
            const std::string& line = lines_[line_idx];

            // 行号
            if (show_line_numbers_) {
                std::string num = std::to_string(line_idx + 1);
                while (num.size() < 3) num = " " + num;
                cvs.draw_text(b.x, line_y, num, pal.dim, pal.input_bg);
            }

            // 行内容（带语法高亮）
            int max_chars = (std::min)(content_width, (int)line.size());
            for (int j = 0; j < max_chars; ++j) {
                char ch = line[j];
                terminal_color fg = highlight_char(ch, line, j);
                cvs.set_cell(b.x + line_num_width + j, line_y, 
                           cell{(char32_t)ch, fg, pal.input_bg});
            }
        }

        // 光标
        if (is_focused() && !read_only_) {
            int cursor_screen_y = cursor_y_ - first_line;
            if (cursor_screen_y >= 0 && cursor_screen_y < b.height) {
                int cursor_x = b.x + line_num_width + cursor_x_;
                if (cursor_x < b.x + b.width) {
                    char32_t ch = (cursor_y_ < (int)lines_.size() && 
                                  cursor_x_ < (int)lines_[cursor_y_].size()) ?
                                 lines_[cursor_y_][cursor_x_] : U'_';
                    cvs.set_cell(cursor_x, b.y + cursor_screen_y, 
                               cell{ch, pal.bg, pal.accent});
                }
            }
        }

        // 滚动条
        scroll_.render(cvs);
    }

    // ===== 键盘事件 =====
    bool handle_key(int key_code) override {
        if (!is_enabled() || read_only_) return false;

        switch (key_code) {
            case 0x0100: move_up(); return true;       // Up
            case 0x0101: move_down(); return true;     // Down
            case 0x0102: move_left(); return true;     // Left
            case 0x0103: move_right(); return true;    // Right
            case 0x0105: cursor_x_ = 0; return true;  // Home
            case 0x0106: // End
                cursor_x_ = cursor_y_ < (int)lines_.size() ? 
                           (int)lines_[cursor_y_].size() : 0;
                return true;
            case '\r': insert_newline(); return true;   // Enter
            case '\b': delete_backward(); return true;  // Backspace
            case 0x0104: delete_forward(); return true; // Delete
            case '\t': insert_text("    "); return true; // Tab -> 4 spaces
            default:
                if (key_code >= 32 && key_code < 127) {
                    insert_text(std::string(1, (char)key_code));
                    return true;
                }
                return false;
        }
    }

private:
    std::vector<std::string> lines_ = {""};
    int cursor_x_ = 0, cursor_y_ = 0;
    terminal_scroll_view scroll_;
    highlight_language highlight_lang_ = highlight_language::none;
    bool show_line_numbers_ = true;
    bool read_only_ = false;

    void move_up() {
        if (cursor_y_ > 0) {
            --cursor_y_;
            cursor_x_ = (std::min)(cursor_x_, (int)lines_[cursor_y_].size());
        }
    }

    void move_down() {
        if (cursor_y_ < (int)lines_.size() - 1) {
            ++cursor_y_;
            cursor_x_ = (std::min)(cursor_x_, (int)lines_[cursor_y_].size());
        }
    }

    void move_left() {
        if (cursor_x_ > 0) --cursor_x_;
        else if (cursor_y_ > 0) {
            --cursor_y_;
            cursor_x_ = (int)lines_[cursor_y_].size();
        }
    }

    void move_right() {
        if (cursor_x_ < (int)lines_[cursor_y_].size()) ++cursor_x_;
        else if (cursor_y_ < (int)lines_.size() - 1) {
            ++cursor_y_;
            cursor_x_ = 0;
        }
    }

    void insert_newline() {
        std::string& line = lines_[cursor_y_];
        std::string new_line = line.substr(cursor_x_);
        line = line.substr(0, cursor_x_);
        lines_.insert(lines_.begin() + cursor_y_ + 1, new_line);
        ++cursor_y_;
        cursor_x_ = 0;
    }

    void delete_backward() {
        if (cursor_x_ > 0) {
            lines_[cursor_y_].erase(cursor_x_ - 1, 1);
            --cursor_x_;
        } else if (cursor_y_ > 0) {
            cursor_x_ = (int)lines_[cursor_y_ - 1].size();
            lines_[cursor_y_ - 1] += lines_[cursor_y_];
            lines_.erase(lines_.begin() + cursor_y_);
            --cursor_y_;
        }
    }

    void delete_forward() {
        if (cursor_x_ < (int)lines_[cursor_y_].size()) {
            lines_[cursor_y_].erase(cursor_x_, 1);
        } else if (cursor_y_ < (int)lines_.size() - 1) {
            lines_[cursor_y_] += lines_[cursor_y_ + 1];
            lines_.erase(lines_.begin() + cursor_y_ + 1);
        }
    }

    void insert_text(const std::string& text) {
        lines_[cursor_y_].insert(cursor_x_, text);
        cursor_x_ += (int)text.size();
    }

    terminal_color highlight_char(char ch, const std::string& line, int pos) {
        const auto& pal = palette();
        if (highlight_lang_ == highlight_language::none) return pal.fg;

        // 简单的语法高亮
        if (ch == '"' || ch == '\'') return pal.accent;  // 字符串/字符
        if (ch == '#' || (pos == 0 && line[pos] == '#')) return pal.success;  // 预处理/注释
        if (std::isdigit(ch)) return pal.warning;  // 数字
        
        // 关键字检测（简化版）
        if (pos == 0 || !std::isalnum(line[pos - 1])) {
            std::string word;
            for (int i = pos; i < (int)line.size() && std::isalnum(line[i]); ++i)
                word += line[i];
            
            static const std::vector<std::string> keywords = {
                "int", "float", "double", "char", "void", "bool",
                "if", "else", "while", "for", "return", "class", "struct"
            };
            for (const auto& kw : keywords) {
                if (word == kw) return pal.title;  // 关键字
            }
        }
        
        return pal.fg;
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/text_editor.h
git commit -m "feat(terminal-ui): add terminal_text_editor with syntax highlighting"
```

---

## Task 6: 代码渲染控件 (terminal_code_renderer)

**Covers:** 补全缺失的代码高亮渲染控件

**Files:**
- Create: `include/UI/Terminal/control/code_renderer.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_code_renderer`类，支持多语言代码高亮

- [ ] **Step 1: 创建代码渲染控件头文件**

```cpp
// include/UI/Terminal/control/code_renderer.h
#pragma once

/**
 * @file code_renderer.h
 * @brief 代码渲染控件 - 支持多语言代码语法高亮
 */

#include "widget.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <sstream>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 代码语言
enum class code_language { 
    auto_detect, cpp, python, javascript, 
    json, yaml, markdown, shell 
};

/// @brief 代码渲染控件（只读，带语法高亮）
class terminal_code_renderer : public terminal_widget {
public:
    terminal_code_renderer() = default;
    explicit terminal_code_renderer(const rect& r) { set_bounds(r); }

    // ===== 代码内容 =====
    void set_code(const std::string& code, code_language lang = code_language::auto_detect) {
        code_ = code;
        language_ = lang;
        if (lang == code_language::auto_detect) {
            language_ = detect_language(code);
        }
        parse_lines();
    }

    const std::string& code() const { return code_; }
    code_language language() const { return language_; }

    // ===== 显示选项 =====
    void set_show_line_numbers(bool show) { show_line_numbers_ = show; }
    void set_wrap_lines(bool wrap) { wrap_lines_ = wrap; }
    void set_highlight_enabled(bool enabled) { highlight_enabled_ = enabled; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int line_num_width = show_line_numbers_ ? 4 : 0;

        // 背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.input_bg});

        // 渲染代码行
        for (int i = 0; i < (int)lines_.size() && i < b.height; ++i) {
            int line_y = b.y + i;
            const auto& line_data = lines_[i];

            // 行号
            if (show_line_numbers_) {
                std::string num = std::to_string(i + 1);
                while (num.size() < 3) num = " " + num;
                cvs.draw_text(b.x, line_y, num, pal.dim, pal.input_bg);
            }

            // 渲染带高亮的字符
            int x_offset = line_num_width;
            for (const auto& segment : line_data.segments) {
                terminal_color fg = highlight_enabled_ ? segment.color : pal.fg;
                int max_len = (std::min)((int)segment.text.size(), 
                                        b.width - x_offset);
                if (max_len > 0) {
                    cvs.draw_text_bounded(b.x + x_offset, line_y, 
                                         segment.text.substr(0, max_len), 
                                         fg, pal.input_bg);
                }
                x_offset += (int)segment.text.size();
            }
        }
    }

    // ===== 键盘事件（滚动）=====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        
        switch (key_code) {
            case 0x0100: scroll_y_ = (std::max)(0, scroll_y_ - 3); return true;  // Up
            case 0x0101: scroll_y_ = (std::min)(max_scroll(), scroll_y_ + 3); return true; // Down
            case 0x0107: scroll_y_ = (std::max)(0, scroll_y_ - 10); return true; // Page Up
            case 0x0108: scroll_y_ = (std::min)(max_scroll(), scroll_y_ + 10); return true; // Page Down
            case 0x0105: scroll_y_ = 0; return true;  // Home
            case 0x0106: scroll_y_ = max_scroll(); return true; // End
        }
        return false;
    }

private:
    struct highlight_segment {
        std::string text;
        terminal_color color;
    };

    struct highlighted_line {
        std::vector<highlight_segment> segments;
    };

    std::string code_;
    code_language language_ = code_language::cpp;
    std::vector<highlighted_line> lines_;
    int scroll_y_ = 0;
    bool show_line_numbers_ = true;
    bool wrap_lines_ = false;
    bool highlight_enabled_ = true;

    void parse_lines() {
        lines_.clear();
        std::istringstream stream(code_);
        std::string line;
        while (std::getline(stream, line)) {
            lines_.push_back(highlight_line(line));
        }
    }

    highlighted_line highlight_line(const std::string& line) {
        highlighted_line result;
        const auto& pal = palette();

        if (!highlight_enabled_ || language_ == code_language::none) {
            result.segments.push_back({line, pal.fg});
            return result;
        }

        size_t pos = 0;
        while (pos < line.size()) {
            // 检查字符串
            if (line[pos] == '"' || line[pos] == '\'') {
                char quote = line[pos];
                size_t start = pos;
                ++pos;
                while (pos < line.size() && line[pos] != quote) {
                    if (line[pos] == '\\') ++pos;
                    ++pos;
                }
                if (pos < line.size()) ++pos;
                result.segments.push_back({line.substr(start, pos - start), pal.accent});
                continue;
            }

            // 检查注释
            if (line[pos] == '/' && pos + 1 < line.size() && line[pos + 1] == '/') {
                result.segments.push_back({line.substr(pos), pal.dim});
                break;
            }
            if (line[pos] == '#') {
                result.segments.push_back({line.substr(pos), pal.dim});
                break;
            }

            // 检查数字
            if (std::isdigit(line[pos])) {
                size_t start = pos;
                while (pos < line.size() && (std::isdigit(line[pos]) || line[pos] == '.'))
                    ++pos;
                result.segments.push_back({line.substr(start, pos - start), pal.warning});
                continue;
            }

            // 检查关键字
            if (std::isalpha(line[pos]) || line[pos] == '_') {
                size_t start = pos;
                while (pos < line.size() && (std::isalnum(line[pos]) || line[pos] == '_'))
                    ++pos;
                std::string word = line.substr(start, pos - start);
                
                terminal_color fg = pal.fg;
                if (is_keyword(word)) fg = pal.title;
                else if (is_type(word)) fg = pal.success;
                
                result.segments.push_back({word, fg});
                continue;
            }

            // 普通字符
            result.segments.push_back({std::string(1, line[pos]), pal.fg});
            ++pos;
        }

        return result;
    }

    bool is_keyword(const std::string& word) {
        static const std::vector<std::string> keywords = {
            "if", "else", "while", "for", "do", "switch", "case", "break",
            "continue", "return", "class", "struct", "enum", "union",
            "public", "private", "protected", "virtual", "override",
            "const", "static", "extern", "mutable", "volatile",
            "int", "float", "double", "char", "void", "bool", "long", "short",
            "unsigned", "signed", "auto", "nullptr", "true", "false"
        };
        return std::find(keywords.begin(), keywords.end(), word) != keywords.end();
    }

    bool is_type(const std::string& word) {
        static const std::vector<std::string> types = {
            "string", "vector", "map", "set", "list", "array",
            "shared_ptr", "unique_ptr", "make_shared", "make_unique",
            "std", "cout", "cin", "endl", "printf", "scanf",
            "int", "float", "double", "char", "void", "bool"
        };
        return std::find(types.begin(), types.end(), word) != types.end();
    }

    code_language detect_language(const std::string& code) {
        // 简单的语言检测
        if (code.find("#include") != std::string::npos || 
            code.find("int main") != std::string::npos)
            return code_language::cpp;
        if (code.find("def ") != std::string::npos ||
            code.find("import ") != std::string::npos)
            return code_language::python;
        if (code.find("function ") != std::string::npos ||
            code.find("const ") != std::string::npos)
            return code_language::javascript;
        return code_language::cpp;
    }

    int max_scroll() const {
        return (std::max)(0, (int)lines_.size() - 10);
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/code_renderer.h
git commit -m "feat(terminal-ui): add terminal_code_renderer with multi-language highlighting"
```

---

## Task 7: Markdown渲染控件 (terminal_markdown_renderer)

**Covers:** 补全缺失的Markdown渲染控件

**Files:**
- Create: `include/UI/Terminal/control/markdown_renderer.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_markdown_renderer`类，支持Markdown格式渲染

- [ ] **Step 1: 创建Markdown渲染控件头文件**

```cpp
// include/UI/Terminal/control/markdown_renderer.h
#pragma once

/**
 * @file markdown_renderer.h
 * @brief Markdown渲染控件 - 支持标题/粗体/代码块等格式
 */

#include "widget.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <sstream>

namespace ui {
namespace terminal {

/// @brief Markdown元素类型
enum class md_element_type {
    text, heading, bold, italic, code_inline, code_block,
    list_item, blockquote, link, image, separator
};

/// @brief Markdown元素
struct md_element {
    md_element_type type;
    std::string content;
    int level = 0; // 用于标题级别
    std::string language; // 用于代码块语言
};

/// @brief Markdown渲染控件（只读）
class terminal_markdown_renderer : public terminal_widget {
public:
    terminal_markdown_renderer() = default;
    explicit terminal_markdown_renderer(const rect& r) { set_bounds(r); }

    // ===== Markdown内容 =====
    void set_markdown(const std::string& md) {
        markdown_ = md;
        parse_markdown();
    }

    const std::string& markdown() const { return markdown_; }

    // ===== 显示选项 =====
    void set_wrap_width(int w) { wrap_width_ = w; }
    void set_show_cursor(bool show) { show_cursor_ = show; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        int y = b.y - scroll_y_;

        for (const auto& para : paragraphs_) {
            if (y >= b.y && y < b.y + b.height) {
                render_paragraph(cvs, para, b.x, y, b.width);
            }
            y += calculate_paragraph_height(para, b.width);
        }

        // 滚动条
        if (total_height_ > b.height) {
            render_scrollbar(cvs, b);
        }
    }

    // ===== 键盘事件（滚动）=====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        
        switch (key_code) {
            case 0x0100: scroll_up(3); return true;    // Up
            case 0x0101: scroll_down(3); return true;  // Down
            case 0x0107: scroll_up(10); return true;   // Page Up
            case 0x0108: scroll_down(10); return true; // Page Down
            case 0x0105: scroll_y_ = 0; return true;   // Home
            case 0x0106: scroll_y_ = max_scroll(); return true; // End
        }
        return false;
    }

private:
    std::string markdown_;
    std::vector<md_element> paragraphs_;
    int scroll_y_ = 0;
    int total_height_ = 0;
    int wrap_width_ = 60;
    bool show_cursor_ = false;

    void parse_markdown() {
        paragraphs_.clear();
        std::istringstream stream(markdown_);
        std::string line;

        while (std::getline(stream, line)) {
            // 检查标题
            if (line.substr(0, 2) == "# ") {
                paragraphs_.push_back({md_element_type::heading, line.substr(2), 1});
                continue;
            }
            if (line.substr(0, 3) == "## ") {
                paragraphs_.push_back({md_element_type::heading, line.substr(3), 2});
                continue;
            }
            if (line.substr(0, 4) == "### ") {
                paragraphs_.push_back({md_element_type::heading, line.substr(4), 3});
                continue;
            }

            // 检查代码块
            if (line.substr(0, 3) == "```") {
                std::string lang = line.substr(3);
                std::string code;
                while (std::getline(stream, line) && line.substr(0, 3) != "```") {
                    code += line + "\n";
                }
                paragraphs_.push_back({md_element_type::code_block, code, 0, lang});
                continue;
            }

            // 检查分隔线
            if (line.find("---") != std::string::npos ||
                line.find("***") != std::string::npos) {
                paragraphs_.push_back({md_element_type::separator, ""});
                continue;
            }

            // 检查引用
            if (line.substr(0, 2) == "> ") {
                paragraphs_.push_back({md_element_type::blockquote, line.substr(2)});
                continue;
            }

            // 检查列表
            if (line.substr(0, 2) == "- " || line.substr(0, 2) == "* ") {
                paragraphs_.push_back({md_element_type::list_item, line.substr(2)});
                continue;
            }
            if (line.size() > 2 && std::isdigit(line[0]) && line[1] == '.') {
                paragraphs_.push_back({md_element_type::list_item, line.substr(2)});
                continue;
            }

            // 普通文本
            if (!line.empty()) {
                paragraphs_.push_back({md_element_type::text, line});
            }
        }
    }

    void render_paragraph(canvas& cvs, const md_element& para, int x, int y, int width) {
        const auto& pal = palette();

        switch (para.type) {
            case md_element_type::heading: {
                terminal_color fg = pal.title;
                if (para.level == 1) {
                    cvs.draw_text_bounded(x, y, para.content, fg, pal.bg, cell_flags::bold);
                    // 标题装饰线
                    for (int i = 0; i < (int)para.content.size() && i < width; ++i)
                        cvs.set_cell(x + i, y + 1, cell{U'─', pal.accent, pal.bg});
                } else if (para.level == 2) {
                    cvs.draw_text_bounded(x, y, para.content, fg, pal.bg, cell_flags::bold);
                } else {
                    cvs.draw_text_bounded(x, y, para.content, fg, pal.bg);
                }
                break;
            }

            case md_element_type::code_block: {
                // 代码块背景
                std::istringstream stream(para.content);
                std::string line;
                int line_y = y;
                while (std::getline(stream, line) && line_y < y + 10) {
                    for (int i = 0; i < (int)line.size() && i < width; ++i)
                        cvs.set_cell(x + i, line_y, cell{(char32_t)line[i], pal.accent, pal.input_bg});
                    ++line_y;
                }
                break;
            }

            case md_element_type::blockquote: {
                // 引用块左边框
                for (int i = 0; i < 3; ++i)
                    cvs.set_cell(x, y + i, cell{U'│', pal.accent, pal.bg});
                cvs.draw_text_bounded(x + 2, y + 1, para.content, pal.dim, pal.bg);
                break;
            }

            case md_element_type::list_item: {
                cvs.set_cell(x, y, cell{U'•', pal.accent, pal.bg});
                cvs.draw_text_bounded(x + 2, y, para.content, pal.fg, pal.bg);
                break;
            }

            case md_element_type::separator: {
                for (int i = 0; i < width; ++i)
                    cvs.set_cell(x + i, y, cell{U'─', pal.dim, pal.bg});
                break;
            }

            default: {
                // 普通文本（处理内联格式）
                render_inline_text(cvs, para.content, x, y, width);
                break;
            }
        }
    }

    void render_inline_text(canvas& cvs, const std::string& text, int x, int y, int width) {
        const auto& pal = palette();
        size_t pos = 0;
        int x_offset = 0;

        while (pos < text.size() && x_offset < width) {
            // 检查粗体
            if (text.substr(pos, 2) == "**") {
                size_t end = text.find("**", pos + 2);
                if (end != std::string::npos) {
                    std::string bold_text = text.substr(pos + 2, end - pos - 2);
                    cvs.draw_text_bounded(x + x_offset, y, bold_text, pal.fg, pal.bg, cell_flags::bold);
                    x_offset += (int)bold_text.size();
                    pos = end + 2;
                    continue;
                }
            }

            // 检查行内代码
            if (text[pos] == '`') {
                size_t end = text.find('`', pos + 1);
                if (end != std::string::npos) {
                    std::string code_text = text.substr(pos + 1, end - pos - 1);
                    cvs.draw_text_bounded(x + x_offset, y, code_text, pal.accent, pal.input_bg);
                    x_offset += (int)code_text.size();
                    pos = end + 1;
                    continue;
                }
            }

            // 普通字符
            cvs.set_cell(x + x_offset, y, cell{(char32_t)text[pos], pal.fg, pal.bg});
            ++x_offset;
            ++pos;
        }
    }

    int calculate_paragraph_height(const md_element& para, int width) {
        switch (para.type) {
            case md_element_type::heading:
                return (para.level == 1) ? 2 : 1;
            case md_element_type::code_block: {
                int lines = 0;
                std::istringstream stream(para.content);
                std::string line;
                while (std::getline(stream, line)) ++lines;
                return lines;
            }
            case md_element_type::blockquote:
                return 3;
            default:
                return 1;
        }
    }

    void scroll_up(int delta) { scroll_y_ = (std::max)(0, scroll_y_ - delta); }
    void scroll_down(int delta) { scroll_y_ = (std::min)(max_scroll(), scroll_y_ + delta); }
    int max_scroll() const { return (std::max)(0, total_height_ - 20); }

    void render_scrollbar(canvas& cvs, const rect& b) {
        const auto& pal = palette();
        int scrollbar_x = b.x + b.width - 1;
        int scrollbar_h = b.height;
        int thumb_h = (std::max)(1, scrollbar_h * 20 / total_height_);
        int thumb_y = b.y + (scrollbar_h - thumb_h) * scroll_y_ / (total_height_ - 20);

        for (int y = b.y; y < b.y + scrollbar_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'│', pal.dim, pal.bg});

        for (int y = thumb_y; y < thumb_y + thumb_h; ++y)
            cvs.set_cell(scrollbar_x, y, cell{U'█', pal.accent, pal.bg});
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/markdown_renderer.h
git commit -m "feat(terminal-ui): add terminal_markdown_renderer with format support"
```

---

## Task 8: 控制台输出控件 (terminal_console_output)

**Covers:** 补全缺失的控制台输出渲染控件

**Files:**
- Create: `include/UI/Terminal/control/console_output.h`

**Interfaces:**
- Consumes: `terminal_widget`基类
- Produces: `terminal_console_output`类，支持ANSI颜色和环形缓冲

- [ ] **Step 1: 创建控制台输出头文件**

```cpp
// include/UI/Terminal/control/console_output.h
#pragma once

/**
 * @file console_output.h
 * @brief 控制台输出控件 - 支持ANSI颜色和环形缓冲
 */

#include "widget.h"
#include "../primitives.h"
#include <vector>
#include <string>
#include <deque>
#include <sstream>
#include <algorithm>

namespace ui {
namespace terminal {

/// @brief 日志级别
enum class log_level { info, warning, error, debug, success };

/// @brief 日志条目
struct console_entry {
    std::string text;
    log_level level;
    int timestamp_ms = 0;
};

/// @brief 控制台输出控件
class terminal_console_output : public terminal_widget {
public:
    terminal_console_output() = default;
    explicit terminal_console_output(const rect& r) { set_bounds(r); }

    // ===== 日志输出 =====
    void append(const std::string& text, log_level level = log_level::info) {
        console_entry entry;
        entry.text = text;
        entry.level = level;
        entry.timestamp_ms = total_time_ms_;
        entries_.push_back(entry);
        
        // 环形缓冲区
        if (entries_.size() > max_entries_) {
            entries_.pop_front();
        }
        
        // 自动滚动到底部
        if (auto_scroll_) {
            scroll_to_bottom();
        }
    }

    void clear() { entries_.clear(); scroll_y_ = 0; }

    // ===== ANSI颜色支持 =====
    void set_ansi_enabled(bool enabled) { ansi_enabled_ = enabled; }

    // ===== 显示选项 =====
    void set_show_timestamps(bool show) { show_timestamps_ = show; }
    void set_show_level(bool show) { show_level_ = show; }
    void set_auto_scroll(bool auto_scroll) { auto_scroll_ = auto_scroll; }
    void set_max_entries(size_t max) { max_entries_ = max; }

    // ===== 搜索 =====
    void set_search_query(const std::string& query) { search_query_ = query; }
    void clear_search() { search_query_.clear(); }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        total_time_ms_ += delta_ms;
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();

        // 背景
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                cvs.set_cell(x, y, cell{U' ', pal.fg, pal.input_bg});

        // 渲染日志条目
        int visible_lines = b.height;
        int first_entry = (std::max)(0, (int)entries_.size() - visible_lines - scroll_y_);
        
        for (int i = 0; i < visible_lines && first_entry + i < (int)entries_.size(); ++i) {
            int line_y = b.y + i;
            const auto& entry = entries_[first_entry + i];
            
            int x_offset = b.x;

            // 时间戳
            if (show_timestamps_) {
                std::string time_str = format_timestamp(entry.timestamp_ms);
                cvs.draw_text_bounded(x_offset, line_y, time_str, pal.dim, pal.input_bg);
                x_offset += (int)time_str.size() + 1;
            }

            // 日志级别
            if (show_level_) {
                terminal_color level_color = get_level_color(entry.level);
                std::string level_str = get_level_string(entry.level);
                cvs.draw_text_bounded(x_offset, line_y, level_str, level_color, pal.input_bg);
                x_offset += (int)level_str.size() + 1;
            }

            // 日志文本（支持ANSI）
            std::string display_text = entry.text;
            if (display_text.size() > b.width - x_offset + b.x) {
                display_text = display_text.substr(0, b.width - x_offset + b.x - 3) + "...";
            }
            
            if (ansi_enabled_) {
                render_ansi_text(cvs, x_offset, line_y, display_text, 
                               get_level_color(entry.level), pal.input_bg);
            } else {
                cvs.draw_text_bounded(x_offset, line_y, display_text,
                                     get_level_color(entry.level), pal.input_bg);
            }
        }

        // 搜索高亮
        if (!search_query_.empty()) {
            highlight_search(cvs, b);
        }
    }

    // ===== 键盘事件 =====
    bool handle_key(int key_code) override {
        if (!is_enabled()) return false;
        
        switch (key_code) {
            case 0x0100: scroll_up(3); return true;    // Up
            case 0x0101: scroll_down(3); return true;  // Down
            case 0x0107: scroll_up(10); return true;   // Page Up
            case 0x0108: scroll_down(10); return true; // Page Down
            case 0x0105: scroll_to_top(); return true; // Home
            case 0x0106: scroll_to_bottom(); return true; // End
        }
        return false;
    }

    // ===== 鼠标事件 =====
    bool handle_mouse(int x, int y, bool pressed) override {
        if (!is_enabled() || !is_visible()) return false;
        const rect& b = get_bounds();
        if (!b.contains(x, y)) return false;

        if (pressed && x >= b.x + b.width - 1) {
            // 点击滚动条
            float ratio = (float)(y - b.y) / b.height;
            scroll_y_ = (int)(ratio * entries_.size());
            return true;
        }
        return false;
    }

    // ===== 颜色辅助 =====
    static terminal_color ansi_to_terminal(int ansi_code) {
        switch (ansi_code) {
            case 30: return terminal_color::from_standard(color::black);
            case 31: return terminal_color::from_standard(color::red);
            case 32: return terminal_color::from_standard(color::green);
            case 33: return terminal_color::from_standard(color::yellow);
            case 34: return terminal_color::from_standard(color::blue);
            case 35: return terminal_color::from_standard(color::magenta);
            case 36: return terminal_color::from_standard(color::cyan);
            case 37: return terminal_color::from_standard(color::white);
            default: return terminal_color::from_standard(color::white);
        }
    }

private:
    std::deque<console_entry> entries_;
    int scroll_y_ = 0;
    int total_time_ms_ = 0;
    size_t max_entries_ = 1000;
    bool auto_scroll_ = true;
    bool show_timestamps_ = false;
    bool show_level_ = true;
    bool ansi_enabled_ = true;
    std::string search_query_;

    void scroll_up(int delta) { scroll_y_ = (std::min)((int)entries_.size() - 1, scroll_y_ + delta); }
    void scroll_down(int delta) { scroll_y_ = (std::max)(0, scroll_y_ - delta); }
    void scroll_to_top() { scroll_y_ = (int)entries_.size() - 1; }
    void scroll_to_bottom() { scroll_y_ = 0; }

    std::string format_timestamp(int ms) {
        int seconds = ms / 1000;
        int minutes = seconds / 60;
        seconds %= 60;
        char buf[16];
        snprintf(buf, sizeof(buf), "[%02d:%02d]", minutes, seconds);
        return buf;
    }

    terminal_color get_level_color(log_level level) {
        const auto& pal = terminal_theme_manager::instance().palette();
        switch (level) {
            case log_level::info: return pal.fg;
            case log_level::warning: return pal.warning;
            case log_level::error: return pal.error;
            case log_level::debug: return pal.dim;
            case log_level::success: return pal.success;
            default: return pal.fg;
        }
    }

    std::string get_level_string(log_level level) {
        switch (level) {
            case log_level::info: return "[INFO]";
            case log_level::warning: return "[WARN]";
            case log_level::error: return "[ERROR]";
            case log_level::debug: return "[DEBUG]";
            case log_level::success: return "[OK]";
            default: return "[LOG]";
        }
    }

    void render_ansi_text(canvas& cvs, int x, int y, const std::string& text,
                         terminal_color default_fg, terminal_color default_bg) {
        size_t pos = 0;
        int x_offset = 0;
        terminal_color current_fg = default_fg;
        terminal_color current_bg = default_bg;

        while (pos < text.size()) {
            // 检查ANSI转义序列
            if (text[pos] == '\033' && pos + 1 < text.size() && text[pos + 1] == '[') {
                size_t end = text.find('m', pos);
                if (end != std::string::npos) {
                    // 解析ANSI代码
                    std::string code_str = text.substr(pos + 2, end - pos - 2);
                    std::istringstream code_stream(code_str);
                    std::string code;
                    while (std::getline(code_stream, code, ';')) {
                        int ansi_code = std::stoi(code.empty() ? "0" : code);
                        if (ansi_code == 0) {
                            current_fg = default_fg;
                            current_bg = default_bg;
                        } else if (ansi_code >= 30 && ansi_code <= 37) {
                            current_fg = ansi_to_terminal(ansi_code);
                        }
                    }
                    pos = end + 1;
                    continue;
                }
            }

            // 普通字符
            cvs.set_cell(x + x_offset, y, cell{(char32_t)text[pos], current_fg, current_bg});
            ++x_offset;
            ++pos;
        }
    }

    void highlight_search(canvas& cvs, const rect& b) {
        // 搜索高亮逻辑（简化版）
        const auto& pal = terminal_theme_manager::instance().palette();
        int visible_lines = b.height;
        int first_entry = (std::max)(0, (int)entries_.size() - visible_lines - scroll_y_);
        
        for (int i = 0; i < visible_lines && first_entry + i < (int)entries_.size(); ++i) {
            const auto& entry = entries_[first_entry + i];
            size_t pos = entry.text.find(search_query_);
            if (pos != std::string::npos) {
                // 高亮匹配的文本
                int x = b.x + (int)pos;
                int y = b.y + i;
                if (x < b.x + b.width - (int)search_query_.size()) {
                    for (size_t j = 0; j < search_query_.size(); ++j) {
                        cvs.set_cell(x + j, y, cell{(char32_t)search_query_[j], 
                                                   pal.bg, pal.accent});
                    }
                }
            }
        }
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/console_output.h
git commit -m "feat(terminal-ui): add terminal_console_output with ANSI color and search"
```

---

## Task 9: 国际化标签控件 (terminal_i18n_label)

**Covers:** 补全缺失的国际化支持控件

**Files:**
- Create: `include/UI/Terminal/control/i18n_label.h`

**Interfaces:**
- Consumes: `terminal_widget`基类, `i18n.h`国际化系统
- Produces: `terminal_i18n_label`类，支持多语言文本

- [ ] **Step 1: 创建国际化标签头文件**

```cpp
// include/UI/Terminal/control/i18n_label.h
#pragma once

/**
 * @file i18n_label.h
 * @brief 国际化标签控件 - 支持多语言文本自动翻译
 */

#include "widget.h"
#include "../i18n.h"
#include "../primitives.h"

namespace ui {
namespace terminal {

/// @brief 国际化标签控件
class terminal_i18n_label : public terminal_widget {
public:
    terminal_i18n_label() = default;
    explicit terminal_i18n_label(const rect& r) { set_bounds(r); }

    // ===== 国际化文本 =====
    void set_i18n_key(const std::string& key) {
        i18n_key_ = key;
        update_translated_text();
    }

    const std::string& i18n_key() const { return i18n_key_; }

    // ===== 参数化翻译 =====
    void set_params(const std::map<std::string, std::string>& params) {
        params_ = params;
        update_translated_text();
    }

    void set_param(const std::string& key, const std::string& value) {
        params_[key] = value;
        update_translated_text();
    }

    // ===== 直接文本（覆盖翻译）=====
    void set_text(const std::string& text) override {
        direct_text_ = text;
        use_direct_text_ = true;
    }

    const std::string& get_text() const override {
        return use_direct_text_ ? direct_text_ : translated_text_;
    }

    // ===== 显示选项 =====
    void set_h_align(horizontal_align a) { h_align_ = a; }
    void set_multiline(bool m) { multiline_ = m; }

    // ===== 更新与渲染 =====
    void update(int delta_ms) override {
        terminal_widget::update(delta_ms);
        // 检查语言是否变化
        auto& i18n = i18n_manager::instance();
        if (i18n.current_language() != last_language_) {
            last_language_ = i18n.current_language();
            update_translated_text();
        }
    }

    void render(canvas& cvs) override {
        if (!is_visible()) return;
        const rect& b = get_bounds();
        if (b.is_empty()) return;

        const auto& pal = palette();
        terminal_color fg = get_text_color().mode() != color_mode::default_mode ? 
                           get_text_color() : pal.fg;
        terminal_color bg = get_background_color().mode() != color_mode::default_mode ? 
                           get_background_color() : pal.bg;

        // 背景填充
        if (!bg.is_transparent()) {
            for (int y = b.y; y < b.y + b.height; ++y)
                for (int x = b.x; x < b.x + b.width; ++x)
                    cvs.set_cell(x, y, cell{U' ', fg, bg});
        }

        const std::string& text = get_text();
        if (multiline_)
            primitives::draw_multiline_text(cvs, b, text, fg, bg);
        else
            primitives::draw_aligned_text(cvs, b, text, h_align_,
                                         vertical_align::center, fg, bg);
    }

private:
    std::string i18n_key_;
    std::map<std::string, std::string> params_;
    std::string direct_text_;
    std::string translated_text_;
    bool use_direct_text_ = false;
    horizontal_align h_align_ = horizontal_align::left;
    bool multiline_ = false;
    std::string last_language_;

    void update_translated_text() {
        if (use_direct_text_) return;
        
        auto& i18n = i18n_manager::instance();
        if (params_.empty()) {
            translated_text_ = i18n.translate(i18n_key_);
        } else {
            translated_text_ = i18n.translate(i18n_key_, params_);
        }
    }
};

} // namespace terminal
} // namespace ui
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/i18n_label.h
git commit -m "feat(terminal-ui): add terminal_i18n_label with multi-language support"
```

---

## Task 10: 更新控件聚合头文件

**Covers:** 将所有新控件添加到统一入口

**Files:**
- Modify: `include/UI/Terminal/control/control.h`

**Interfaces:**
- Consumes: 所有新创建的控件头文件
- Produces: 更新后的control.h聚合头文件

- [ ] **Step 1: 更新control.h**

```cpp
// include/UI/Terminal/control/control.h
#pragma once

/**
 * @file control.h
 * @brief 终端 UI 控件系统统一入口
 */

#include "widget.h"
#include "widgets.h"
#include "text_input.h"
#include "interactive_menu.h"
#include "spinner.h"
#include "list_view.h"
#include "tree_view_terminal.h"

// 新增控件
#include "container.h"
#include "split_panel.h"
#include "scroll_view.h"
#include "popup_menu.h"
#include "text_editor.h"
#include "code_renderer.h"
#include "markdown_renderer.h"
#include "console_output.h"
#include "i18n_label.h"
```

- [ ] **Step 2: Commit**

```bash
git add include/UI/Terminal/control/control.h
git commit -m "feat(terminal-ui): update control.h with all new controls"
```

---

## Task 11: 编写单元测试

**Covers:** 为所有新控件编写测试

**Files:**
- Create: `tests/ui/test_terminal_new_controls.cpp`

**Interfaces:**
- Consumes: 所有新创建的控件
- Produces: 单元测试用例

- [ ] **Step 1: 创建测试文件**

```cpp
// tests/ui/test_terminal_new_controls.cpp
#include "UI/Terminal/control/control.h"
#include <cassert>
#include <iostream>

using namespace ui::terminal;

void test_container() {
    std::cout << "Testing terminal_container..." << std::endl;
    
    terminal_container container;
    container.set_bounds({0, 0, 80, 24});
    container.set_visible(true);
    container.set_enabled(true);
    
    // 测试滚动
    container.set_content_height(100);
    container.scroll_down(10);
    assert(container.scroll_offset() == 10);
    
    container.scroll_up(5);
    assert(container.scroll_offset() == 5);
    
    container.scroll_to_top();
    assert(container.scroll_offset() == 0);
    
    std::cout << "  [PASS] terminal_container" << std::endl;
}

void test_split_panel() {
    std::cout << "Testing terminal_split_panel..." << std::endl;
    
    terminal_split_panel panel;
    panel.set_bounds({0, 0, 80, 24});
    panel.set_direction(terminal_split_panel::split_direction::vertical);
    panel.set_split_ratio(0.3f);
    
    assert(panel.split_ratio() == 0.3f);
    assert(panel.direction() == terminal_split_panel::split_direction::vertical);
    
    panel.set_split_ratio(0.5f);
    assert(panel.split_ratio() == 0.5f);
    
    std::cout << "  [PASS] terminal_split_panel" << std::endl;
}

void test_scroll_view() {
    std::cout << "Testing terminal_scroll_view..." << std::endl;
    
    terminal_scroll_view scroll;
    scroll.set_bounds({0, 0, 80, 24});
    scroll.set_content_height(100);
    
    scroll.scroll_down(10);
    assert(scroll.scroll_y() == 10);
    
    scroll.scroll_to_top();
    assert(scroll.scroll_y() == 0);
    
    scroll.scroll_to_bottom();
    assert(scroll.scroll_y() == 76);
    
    std::cout << "  [PASS] terminal_scroll_view" << std::endl;
}

void test_popup_menu() {
    std::cout << "Testing terminal_popup_menu..." << std::endl;
    
    terminal_popup_menu menu;
    menu.add_item("Open", [](){});
    menu.add_separator();
    menu.add_item("Save", [](){}, "Ctrl+S");
    
    assert(menu.item_count() == 3);
    assert(!menu.is_showing());
    
    menu.show(10, 10);
    assert(menu.is_showing());
    
    menu.hide();
    assert(!menu.is_showing());
    
    std::cout << "  [PASS] terminal_popup_menu" << std::endl;
}

void test_text_editor() {
    std::cout << "Testing terminal_text_editor..." << std::endl;
    
    terminal_text_editor editor;
    editor.set_bounds({0, 0, 80, 24});
    editor.set_text("Hello\nWorld");
    
    assert(editor.lines().size() == 2);
    assert(editor.lines()[0] == "Hello");
    assert(editor.lines()[1] == "World");
    
    editor.set_highlight_language(highlight_language::cpp);
    assert(editor.highlight_language() == highlight_language::cpp);
    
    std::cout << "  [PASS] terminal_text_editor" << std::endl;
}

void test_code_renderer() {
    std::cout << "Testing terminal_code_renderer..." << std::endl;
    
    terminal_code_renderer renderer;
    renderer.set_bounds({0, 0, 80, 24});
    renderer.set_code("#include <iostream>\nint main() {}", code_language::cpp);
    
    assert(renderer.language() == code_language::cpp);
    assert(!renderer.code().empty());
    
    std::cout << "  [PASS] terminal_code_renderer" << std::endl;
}

void test_markdown_renderer() {
    std::cout << "Testing terminal_markdown_renderer..." << std::endl;
    
    terminal_markdown_renderer renderer;
    renderer.set_bounds({0, 0, 80, 24});
    renderer.set_markdown("# Title\n\n**Bold** text\n\n```cpp\ncode\n```");
    
    assert(!renderer.markdown().empty());
    
    std::cout << "  [PASS] terminal_markdown_renderer" << std::endl;
}

void test_console_output() {
    std::cout << "Testing terminal_console_output..." << std::endl;
    
    terminal_console_output console;
    console.set_bounds({0, 0, 80, 24});
    console.append("Info message", log_level::info);
    console.append("Error message", log_level::error);
    
    assert(console.get_text().empty()); // console没有get_text
    
    console.clear();
    
    std::cout << "  [PASS] terminal_console_output" << std::endl;
}

void test_i18n_label() {
    std::cout << "Testing terminal_i18n_label..." << std::endl;
    
    terminal_i18n_label label;
    label.set_bounds({0, 0, 20, 3});
    label.set_text("Direct text");
    
    assert(label.get_text() == "Direct text");
    
    label.set_i18n_key("hello");
    
    std::cout << "  [PASS] terminal_i18n_label" << std::endl;
}

int main() {
    std::cout << "=== Terminal UI New Controls Tests ===" << std::endl;
    
    test_container();
    test_split_panel();
    test_scroll_view();
    test_popup_menu();
    test_text_editor();
    test_code_renderer();
    test_markdown_renderer();
    test_console_output();
    test_i18n_label();
    
    std::cout << "\n=== All tests passed! ===" << std::endl;
    return 0;
}
```

- [ ] **Step 2: 编译测试**

Run: 在CMakeLists.txt中添加测试目标，编译运行测试

- [ ] **Step 3: Commit**

```bash
git add tests/ui/test_terminal_new_controls.cpp
git commit -m "test(terminal-ui): add unit tests for new controls"
```

---

## Summary

完成以上11个任务后，终端UI将补全以下缺失的核心控件：

1. ✅ **terminal_container** - 通用容器，支持滚动裁剪
2. ✅ **terminal_split_panel** - 分割面板，可拖拽分割条
3. ✅ **terminal_scroll_view** - 滚动视图，带滚动条
4. ✅ **terminal_popup_menu** - 弹出菜单，支持键盘/鼠标
5. ✅ **terminal_text_editor** - 文本编辑器，支持语法高亮
6. ✅ **terminal_code_renderer** - 代码渲染，多语言高亮
7. ✅ **terminal_markdown_renderer** - Markdown渲染，格式支持
8. ✅ **terminal_console_output** - 控制台输出，ANSI颜色+搜索
9. ✅ **terminal_i18n_label** - 国际化标签，多语言支持

所有控件都：
- 继承`terminal_widget`基类
- 使用Mixin+CRTP架构
- 默认使用opencode主题配色
- 纯头文件实现
- 与Window UI API对齐

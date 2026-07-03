# Window Titlebar Phase A Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Fix 9 issues in window_titlebar.h/cpp to improve titlebar functionality, theme integration, and user experience.

**Architecture:** Modify existing window_titlebar class to support window adapter interaction, double-click maximize, right-click context menu, theme-based colors, resize handles, title overflow protection, and proper hit testing.

**Tech Stack:** C++20, SDL2, existing UI framework (window_manager, window_context, ui_window_adapter)

---

## File Structure

**Files to modify:**
- `include/UI/Window/window_titlebar.h` - Add new methods and members
- `src/ui_core/window_titlebar.cpp` - Implement new functionality

**Dependencies:**
- `include/UI/Window/window_manager.h` - Window management
- `include/UI/Window/window_context.h` - Window context
- `include/UI/Window/adapter/ui_window_adapter.h` - Adapter interface
- `include/UI/Window/core/ui_context.h` - UI context interface
- `include/UI/Window/window_theme.h` - Theme definitions

---

## Task 1: Fix A1 - Window Adapter Interaction

**Covers:** A1
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Add window_context pointer member**

In `include/UI/Window/window_titlebar.h`, add private member:
```cpp
window_context* m_window_context = nullptr;
```

- [ ] **Step 2: Add setter method**

In `include/UI/Window/window_titlebar.h`, add public method:
```cpp
void set_window_context(window_context* ctx) { m_window_context = ctx; }
```

- [ ] **Step 3: Update on_minimize() implementation**

In `src/ui_core/window_titlebar.cpp`, replace current `on_minimize()`:
```cpp
void window_titlebar::on_minimize() {
    print(MES::_log, "<Titlebar> 最小化窗口");
    if (m_window_context && m_window_context->adapter() && m_window_context->adapter()->get_ui_context()) {
        m_window_context->adapter()->get_ui_context()->set_min_size(0, 0);
        // SDL2 specific: minimize window
        SDL_Window* sdl_win = static_cast<SDL_Window*>(m_window_context->adapter()->get_native_window_handle());
        if (sdl_win) {
            SDL_MinimizeWindow(sdl_win);
        }
    }
}
```

- [ ] **Step 4: Update on_maximize_toggle() implementation**

In `src/ui_core/window_titlebar.cpp`, replace current `on_maximize_toggle()`:
```cpp
void window_titlebar::on_maximize_toggle() {
    m_maximized = !m_maximized;
    print(MES::_log, "<Titlebar> 切换最大化: " + std::string(m_maximized ? "是" : "否"));
    if (m_window_context && m_window_context->adapter() && m_window_context->adapter()->get_ui_context()) {
        m_window_context->adapter()->get_ui_context()->set_fullscreen(m_maximized);
    }
}
```

- [ ] **Step 5: Update on_close() implementation**

In `src/ui_core/window_titlebar.cpp`, replace current `on_close()`:
```cpp
void window_titlebar::on_close() {
    print(MES::_log, "<Titlebar> 关闭窗口");
    if (m_window_context) {
        m_window_context->on_close();
        window_manager::get().close_window(m_window_id);
    }
}
```

- [ ] **Step 6: Update drag logic**

In `src/ui_core/window_titlebar.cpp`, in `handle_event()` mouse_motion case, replace drag logic:
```cpp
if (m_dragging) {
    if (m_window_context && m_window_context->adapter() && m_window_context->adapter()->get_ui_context()) {
        int wx, wy;
        m_window_context->adapter()->get_ui_context()->get_position(wx, wy);
        m_window_context->adapter()->get_ui_context()->set_position(
            wx + mx - m_drag_offset_x,
            wy + my - m_drag_offset_y);
    }
    return true;
}
```

- [ ] **Step 7: Update scene initialization**

In `include/UI/Window/scene.h`, in `init_titlebar()` method, add:
```cpp
void init_titlebar(const window_theme& wtheme, const std::string& title, window_context* ctx = nullptr) {
    if (wtheme.titlebar.enabled) {
        m_titlebar = std::make_unique<window_titlebar>();
        m_titlebar->set_theme(wtheme.titlebar);
        m_titlebar->set_title(title);
        m_titlebar->set_window_id(m_bound_window);
        m_titlebar->set_window_context(ctx);
        m_titlebar->set_bounds(rect(0, 0, m_width, wtheme.titlebar.height));
    }
}
```

- [ ] **Step 8: Update window_manager.cpp**

In `src/ui_core/window_manager.cpp`, in `create_window()`, update titlebar initialization:
```cpp
if (cfg.custom_titlebar) {
    const auto& wtheme = theme_manager::get().active_window_theme();
    ctx->get_scene().init_titlebar(wtheme, cfg.title, ctx.get());
}
```

---

## Task 2: Fix A2 - Double-Click Maximize

**Covers:** A2
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Add double-click handling in handle_event**

In `src/ui_core/window_titlebar.cpp`, in `handle_event()`, add case for double-click:
```cpp
case ui_event_type::mouse_button_down: {
    if (mouse->button == 1) { // 左键
        if (m_hover_close) { m_pressed_close = true; return true; }
        if (m_hover_minimize) { m_pressed_minimize = true; return true; }
        if (m_hover_maximize) { m_pressed_maximize = true; return true; }
        if (m_hover_titlebar && m_theme.draggable) {
            // 双击检测
            static auto last_click_time = std::chrono::steady_clock::now();
            auto now = std::chrono::steady_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_click_time).count();
            
            if (duration < 300) { // 双击时间阈值
                on_maximize_toggle();
                last_click_time = now;
                return true;
            }
            last_click_time = now;
            
            start_drag(mx, my);
            return true;
        }
    }
    return false;
}
```

- [ ] **Step 2: Add include for chrono**

In `src/ui_core/window_titlebar.cpp`, add at top:
```cpp
#include <chrono>
```

---

## Task 3: Fix A3 - Right-Click System Menu

**Covers:** A3
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Add right-click menu method declaration**

In `include/UI/Window/window_titlebar.h`, add private method:
```cpp
void show_system_menu(int x, int y);
```

- [ ] **Step 2: Implement right-click menu**

In `src/ui_core/window_titlebar.cpp`, add implementation:
```cpp
void window_titlebar::show_system_menu(int x, int y) {
    // 创建系统菜单（还原、移动、大小、最小化、最大化、关闭）
    // 这里使用简单的文本菜单，实际实现需要 popup 控件
    print(MES::_log, "<Titlebar> 显示系统菜单 at (" + std::to_string(x) + ", " + std::to_string(y) + ")");
    
    // TODO: 实现实际的系统菜单
    // 可以使用 context_menu 控件或自定义实现
}
```

- [ ] **Step 3: Add right-click handling in handle_event**

In `src/ui_core/window_titlebar.cpp`, in `handle_event()`, add case for right-click:
```cpp
case ui_event_type::mouse_button_down: {
    if (mouse->button == 1) { // 左键
        // ... existing left-click code
    }
    else if (mouse->button == 3) { // 右键
        if (m_hover_titlebar) {
            show_system_menu(mx, my);
            return true;
        }
    }
    return false;
}
```

---

## Task 4: Fix A4 - Application Icon Rendering

**Covers:** A4
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Add icon surface member**

In `include/UI/Window/window_titlebar.h`, add private member:
```cpp
void* m_icon_surface = nullptr;  // SDL_Surface* for icon
```

- [ ] **Step 2: Add icon setter method**

In `include/UI/Window/window_titlebar.h`, add public method:
```cpp
void set_icon(void* surface) { m_icon_surface = surface; }
```

- [ ] **Step 3: Update render_icon implementation**

In `src/ui_core/window_titlebar.cpp`, replace `render_icon()`:
```cpp
void window_titlebar::render_icon(ui_renderer* r) {
    if (!m_icon_surface || !r) return;
    
    // SDL2 specific: convert surface to texture and render
    SDL_Surface* surface = static_cast<SDL_Surface*>(m_icon_surface);
    if (!surface) return;
    
    // Create texture from surface (temporary, should be cached)
    SDL_Renderer* sdl_renderer = static_cast<SDL_Renderer*>(r->get_native_renderer());
    if (!sdl_renderer) return;
    
    SDL_Texture* texture = SDL_CreateTextureFromSurface(sdl_renderer, surface);
    if (!texture) return;
    
    SDL_Rect dest = {m_icon_rect.x, m_icon_rect.y, m_icon_rect.width, m_icon_rect.height};
    SDL_RenderCopy(sdl_renderer, texture, nullptr, &dest);
    SDL_DestroyTexture(texture);
}
```

- [ ] **Step 4: Add get_native_renderer to ui_renderer**

In `include/UI/Window/core/ui_renderer.h`, add virtual method:
```cpp
virtual void* get_native_renderer() const { return nullptr; }
```

In `src/ui_core/backend/sdl2/sdl2_renderer.h`, override:
```cpp
void* get_native_renderer() const override { return m_renderer; }
```

---

## Task 5: Fix A5 - Theme-Based Colors

**Covers:** A5
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Review current theme usage**

Check if current implementation uses theme colors properly. Current `window_titlebar_theme` already defines colors.

- [ ] **Step 2: Remove any hardcoded colors**

In `src/ui_core/window_titlebar.cpp`, ensure all color values come from `m_theme`:
- Background: `m_theme.background`
- Text: `m_theme.text_color`
- Hover: `m_theme.hover_color`
- Pressed: `m_theme.pressed_color`
- Close hover: `m_theme.close_hover`
- Close pressed: `m_theme.close_pressed`
- Close text: `m_theme.close_text`

- [ ] **Step 3: Add theme validation**

In `src/ui_core/window_titlebar.cpp`, in `set_theme()`:
```cpp
void window_titlebar::set_theme(const window_titlebar_theme& theme) {
    m_theme = theme;
    // 确保颜色值有效
    if (m_theme.background.a == 0) m_theme.background = color::from_hex(0x2D2D2D);
    if (m_theme.text_color.a == 0) m_theme.text_color = color::from_hex(0xFFFFFF);
}
```

---

## Task 6: Fix A6 - Resize Handles

**Covers:** A6
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Add resize handle members**

In `include/UI/Window/window_titlebar.h`, add private members:
```cpp
// Resize handles
rect m_resize_left;
rect m_resize_right;
rect m_resize_top;
rect m_resize_bottom;
rect m_resize_top_left;
rect m_resize_top_right;
rect m_resize_bottom_left;
rect m_resize_bottom_right;
bool m_resizing = false;
int m_resize_edge = 0;
```

- [ ] **Step 2: Add update_resize_rects method**

In `include/UI/Window/window_titlebar.h`, add private method:
```cpp
void update_resize_rects();
```

- [ ] **Step 3: Implement update_resize_rects**

In `src/ui_core/window_titlebar.cpp`:
```cpp
void window_titlebar::update_resize_rects() {
    const int handle_size = 6;
    int w = bounds_.width;
    int h = bounds_.height;
    
    // 边缘 handles
    m_resize_left = rect(0, 0, handle_size, h);
    m_resize_right = rect(w - handle_size, 0, handle_size, h);
    m_resize_top = rect(0, 0, w, handle_size);
    m_resize_bottom = rect(0, h - handle_size, w, handle_size);
    
    // 角落 handles
    m_resize_top_left = rect(0, 0, handle_size, handle_size);
    m_resize_top_right = rect(w - handle_size, 0, handle_size, handle_size);
    m_resize_bottom_left = rect(0, h - handle_size, handle_size, handle_size);
    m_resize_bottom_right = rect(w - handle_size, h - handle_size, handle_size, handle_size);
}
```

- [ ] **Step 4: Add resize handling in handle_event**

In `src/ui_core/window_titlebar.cpp`, in `handle_event()`, add resize logic:
```cpp
// 在 mouse_motion case 中添加
if (m_resizing && m_window_context && m_window_context->adapter() && m_window_context->adapter()->get_ui_context()) {
    int wx, wy;
    m_window_context->adapter()->get_ui_context()->get_position(wx, wy);
    int ww = m_window_context->adapter()->get_ui_context()->get_width();
    int wh = m_window_context->adapter()->get_ui_context()->get_height();
    
    int dx = mx - m_drag_offset_x;
    int dy = my - m_drag_offset_y;
    
    // 根据 resize_edge 调整窗口大小和位置
    if (m_resize_edge & 1) { // 左
        wx += dx;
        ww -= dx;
    }
    if (m_resize_edge & 2) { // 右
        ww += dx;
    }
    if (m_resize_edge & 4) { // 上
        wy += dy;
        wh -= dy;
    }
    if (m_resize_edge & 8) { // 下
        wh += dy;
    }
    
    if (ww > 100 && wh > 100) { // 最小尺寸限制
        m_window_context->adapter()->get_ui_context()->set_position(wx, wy);
        m_window_context->adapter()->get_ui_context()->set_size(ww, wh);
    }
    
    m_drag_offset_x = mx;
    m_drag_offset_y = my;
    return true;
}
```

- [ ] **Step 5: Update render to show resize handles**

In `src/ui_core/window_titlebar.cpp`, in `render()`:
```cpp
void window_titlebar::render(ui_renderer* r) {
    if (!r || !visible_) return;
    
    update_button_rects();
    update_resize_rects();
    
    render_background(r);
    if (m_theme.show_icon) render_icon(r);
    render_title(r);
    render_minimize_button(r);
    render_maximize_button(r);
    render_close_button(r);
    
    // 如果窗口无边框，绘制 resize handles（可选，用于视觉提示）
    // render_resize_handles(r);
}
```

---

## Task 7: Fix A7 - Title Overflow Protection

**Covers:** A7
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Update render_title to handle overflow**

In `src/ui_core/window_titlebar.cpp`, update `render_title()`:
```cpp
void window_titlebar::render_title(ui_renderer* r) {
    int text_x = m_theme.show_icon
        ? m_icon_rect.x + m_icon_rect.width + 8
        : bounds_.x + 8;
    int text_y = bounds_.y + (bounds_.height - text_metrics::line_height(get_font())) / 2;
    
    // 标题文字不超出按钮区域
    int max_text_width = m_minimize_rect.x - text_x - 8;
    if (max_text_width > 0 && !m_title.empty()) {
        // 如果标题太长，截断并添加省略号
        std::string display_title = m_title;
        if (text_metrics::text_width(display_title, get_font()) > max_text_width) {
            // 简单截断：从右向左删除字符直到适应宽度
            while (!display_title.empty() && 
                   text_metrics::text_width(display_title + "...", get_font()) > max_text_width) {
                display_title.pop_back();
            }
            display_title += "...";
        }
        
        r->draw_text(display_title, point(text_x, text_y),
                     get_font(), m_theme.text_color);
    }
}
```

---

## Task 8: Fix A8 - Complete Theme Usage

**Covers:** A8
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Audit current theme usage**

Review all color references in window_titlebar.cpp to ensure they use m_theme members.

- [ ] **Step 2: Add missing theme properties if needed**

Check if `window_titlebar_theme` needs additional properties:
- Border color for titlebar
- Shadow for titlebar
- Animation durations

- [ ] **Step 3: Update theme initialization**

In `include/UI/Window/window_theme.h`, ensure `window_titlebar_theme` has all needed properties.

---

## Task 9: Fix A9 - Hit Test for Drag Exclusion

**Covers:** A9
**Files:** `include/UI/Window/window_titlebar.h`, `src/ui_core/window_titlebar.cpp`

- [ ] **Step 1: Update drag detection logic**

In `src/ui_core/window_titlebar.cpp`, in `handle_event()` mouse_button_down case:
```cpp
if (m_hover_titlebar && m_theme.draggable) {
    // 确保不在按钮区域内开始拖动
    if (!m_hover_close && !m_hover_minimize && !m_hover_maximize) {
        start_drag(mx, my);
        return true;
    }
}
```

- [ ] **Step 2: Verify hover detection**

Ensure `m_hover_titlebar` is only true when mouse is over titlebar but NOT over any button:
```cpp
m_hover_titlebar = bounds_.contains(mx, my) &&
    !m_hover_minimize && !m_hover_maximize && !m_hover_close;
```

---

## Task 10: Update scene.h Integration

**Covers:** A1
**Files:** `include/UI/Window/scene.h`

- [ ] **Step 1: Update init_titlebar signature**

Update `init_titlebar()` to accept window_context pointer:
```cpp
void init_titlebar(const window_theme& wtheme, const std::string& title, window_context* ctx = nullptr) {
    if (wtheme.titlebar.enabled) {
        m_titlebar = std::make_unique<window_titlebar>();
        m_titlebar->set_theme(wtheme.titlebar);
        m_titlebar->set_title(title);
        m_titlebar->set_window_id(m_bound_window);
        m_titlebar->set_window_context(ctx);
        m_titlebar->set_bounds(rect(0, 0, m_width, wtheme.titlebar.height));
    }
}
```

- [ ] **Step 2: Add forward declaration**

In `include/UI/Window/scene.h`, add forward declaration:
```cpp
class window_context;
```

---

## Task 11: Update window_manager.cpp Integration

**Covers:** A1
**Files:** `src/ui_core/window_manager.cpp`

- [ ] **Step 1: Update create_window to pass context**

In `src/ui_core/window_manager.cpp`, update titlebar initialization:
```cpp
if (cfg.custom_titlebar) {
    const auto& wtheme = theme_manager::get().active_window_theme();
    ctx->get_scene().init_titlebar(wtheme, cfg.title, ctx.get());
}
```

---

## Task 12: Testing

**Covers:** All
**Files:** None (test existing functionality)

- [ ] **Step 1: Compile and verify**

Run build command:
```bash
cmake --build build --config Debug
```

- [ ] **Step 2: Run existing tests**

Run test executable:
```bash
./build/Debug/test_window_ui.exe
```

- [ ] **Step 3: Manual verification**

1. Create window with custom titlebar
2. Test minimize/maximize/close buttons
3. Test double-click maximize
4. Test right-click context menu
5. Test window dragging
6. Test title overflow with small window
7. Test resize handles (if implemented)

---

## Commit Plan

After each task, commit with descriptive message:
```bash
git add include/UI/Window/window_titlebar.h src/ui_core/window_titlebar.cpp
git commit -m "feat(titlebar): [Task N] - [Description]"
```

Example commits:
- `feat(titlebar): Task 1 - Fix window adapter interaction`
- `feat(titlebar): Task 2 - Add double-click maximize`
- `feat(titlebar): Task 3 - Add right-click system menu`
- etc.
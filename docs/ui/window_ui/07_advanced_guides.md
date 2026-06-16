# Window UI 模块：高级指南

---

## 1. 性能优化

### 1.1 控件批处理渲染

**问题**：每个控件单独发起 draw call 会导致 GPU 状态切换频繁，性能下降。

**解决方案**：`rhi_ui_renderer` 使用 OpenGL VAO/VBO 批处理四边形图元，将多个绘制命令合并为单次 draw call。

```cpp
// ✅ Good: 利用批处理优化
// rhi_ui_renderer 内部自动批处理
// 开发者只需正常调用 draw_* 方法
renderer->draw_rounded_rect(rect1, 4, color1, border1, 1);
renderer->draw_rounded_rect(rect2, 4, color2, border2, 1);
renderer->draw_rounded_rect(rect3, 4, color3, border3, 1);
// 这三个调用会被合并为一次 GPU 调用（如果状态兼容）
```

**最佳实践**：
1. 按类型分组绘制：先绘制所有背景，再绘制所有边框，最后绘制所有文本。
2. 减少 `push_scissor` / `pop_scissor` 调用频率。
3. 使用 `begin_frame()` / `end_frame()` 管理批处理边界。

### 1.2 虚拟列表（Virtual List）

**问题**：`scroll_list` 包含数千个项时，全部创建控件会导致内存和渲染瓶颈。

**解决方案**：仅创建可见区域的控件，滚动时复用。

```cpp
// ✅ Good: 大数据量列表优化
class virtual_scroll_list : public ui::control_base {
public:
    void set_items(const std::vector<std::string>& items) {
        items_ = items;
        visible_start_ = 0;
        visible_end_ = std::min((int)items_.size(), max_visible_);
    }

    void render(ui_renderer* renderer) override {
        // 仅渲染可见区域
        for (int i = visible_start_; i < visible_end_; i++) {
            auto local_y = (i - visible_start_) * item_height_;
            render_item(renderer, items_[i], local_y);
        }
    }

    void handle_scroll(int delta) {
        visible_start_ = std::max(0, std::min(visible_start_ + delta,
                                               (int)items_.size() - max_visible_));
        visible_end_ = std::min(visible_start_ + max_visible_, (int)items_.size());
    }

private:
    std::vector<std::string> items_;
    int visible_start_ = 0;
    int visible_end_ = 0;
    int max_visible_ = 20;
    int item_height_ = 28;
};
```

### 1.3 字体图集缓存

**问题**：频繁创建/销毁字体实例会导致 GPU 内存碎片。

**解决方案**：`font_manager` 使用 `unordered_map<tuple<family, size>, ui_font*>` 缓存字体实例。

```cpp
// ✅ Good: 字体缓存使用
auto& fm = ui::font_manager::get();

// 第一次调用：创建并缓存
auto* font1 = fm.get_font("Arial", 14);   // 创建新实例

// 第二次调用：返回缓存
auto* font2 = fm.get_font("Arial", 14);   // font1 == font2

// 不同大小：创建新缓存
auto* font3 = fm.get_font("Arial", 18);   // 新实例
```

### 1.4 事件处理防抖与节流

**问题**：高频事件（如 `mouse_move`）可能导致过多重绘。

**解决方案**：对非关键事件进行防抖/节流。

```cpp
// ✅ Good: 输入防抖
class debounced_input : public ui::text_input {
public:
    void set_debounce_ms(int ms) { debounce_ms_ = ms; }

    bool handle_event(ui_event& e) override {
        bool result = text_input::handle_event(e);
        if (e.type == ui_event_type::text_input) {
            auto now = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - last_change_).count();
            if (elapsed >= debounce_ms_) {
                if (on_debounced_change) on_debounced_change(get_text());
                last_change_ = now;
            }
        }
        return result;
    }

    std::function<void(const std::string&)> on_debounced_change;

private:
    int debounce_ms_ = 300;
    std::chrono::steady_clock::time_point last_change_;
};
```

### 1.5 内存泄漏防范

**问题**：单例和控件生命周期管理不当可能导致内存泄漏。

**解决方案**：

```cpp
// ✅ Good: 控件生命周期管理
// 方式1：scene 自动管理（推荐）
auto* btn = scene.add_control<ui::button>(...);
// scene 析构时自动释放所有控件

// 方式2：手动管理（不推荐）
auto* btn = new ui::button();
// ... 使用 ...
delete btn;  // 必须手动释放

// ✅ Good: 单例清理（v3.3.0 增强）
int main() {
    auto& wm = ui::window_manager::get();
    // ... 应用逻辑 ...
    wm.shutdown_all();  // 内部自动执行：
                        // 1. font_manager::instance().clear()   — 释放缓存字体
                        // 2. sdl2_font_cache::instance().clear() — 释放 LRU 字体缓存
                        // 3. 逆序关闭所有窗口
    return 0;
}

// ❌ Bad: 手动调用 TTF_Quit 但未清理 font_manager
// → font_manager 析构时访问已释放资源 → 崩溃
TTF_Quit();
// font_manager 的 sdl2_font 析构时调用 TTF_CloseFont → 已经无效

// ❌ Bad: 静态单例在 DLL 卸载时的析构顺序问题
// 解决：使用 Meyer's Singleton（函数内 static）
static window_manager& get() {
    static window_manager instance;  // 函数退出时析构
    return instance;
}
```

---

## 2. 复杂场景集成

### 2.1 跨窗口通信

**场景**：主编辑器窗口需要将内容变化通知到预览窗口。

```cpp
// ✅ Good: 基于事件的跨窗口通信
class cross_window_mediator {
public:
    // 注册窗口
    void register_window(const std::string& name, ui::window_id id) {
        windows_[name] = id;
    }

    // 发送消息到目标窗口
    void send(const std::string& target, const std::string& message) {
        auto it = windows_.find(target);
        if (it == windows_.end()) return;

        auto& wm = ui::window_manager::get();
        auto* ctx = wm.get_window_ptr(it->second);
        if (!ctx) return;

        auto event = ui::ui_event::text_input(message);
        ctx->push_event(std::move(event));
    }

    // 接收消息
    void on_receive(const std::string& name,
                    std::function<void(const std::string&)> handler) {
        handlers_[name] = std::move(handler);
    }

private:
    std::unordered_map<std::string, ui::window_id> windows_;
    std::unordered_map<std::string,
        std::function<void(const std::string&)>> handlers_;
};

// 使用
cross_window_mediator mediator;
mediator.register_window("editor", editor_win_id);
mediator.register_window("preview", preview_win_id);

// 编辑器窗口发送更新
mediator.send("preview", editor->get_text());

// 预览窗口接收更新
mediator.on_receive("preview", [](const std::string& content) {
    preview_display->set_text(content);
});
```

### 2.2 自定义后端开发

**场景**：需要实现一个新的渲染后端（如 Vulkan）。

```cpp
// ✅ Good: 实现自定义后端
class vulkan_renderer : public ui::ui_renderer {
public:
    // 实现所有纯虚方法
    void draw_rect(const rect& bounds, const color& fill,
                   const color& border, int border_width) override {
        // Vulkan 绘制矩形实现
    }

    void draw_text(const std::string& text, const point& position,
                   ui_font* font, const color& color) override {
        // Vulkan 文本绘制实现
    }

    // ... 其他方法 ...

    render_stats get_stats() const override { return stats_; }

private:
    render_stats stats_;
};

// 注册后端
static bool _vulkan_registered = []() {
    ui::ui_backend_registry::get().register_backend(
        ui::ui_backend_type::custom,  // 需要扩展枚举
        [](ui::ui_window_adapter* adapter) -> ui::ui_context* {
            return new vulkan_context(adapter);
        }
    );
    return true;
}();
```

### 2.3 主题扩展

**场景**：创建企业品牌自定义主题。

```cpp
// ✅ Good: 创建自定义主题
auto brand_theme = std::make_shared<ui::theme>();
brand_theme->name = "CorpBrand";
brand_theme->type = ui::theme_type::dark;

// 品牌色
brand_theme->palette.primary = ui::color(0x00, 0x7A, 0xCC);  // 企业蓝
brand_theme->palette.primary_variant = ui::color(0x00, 0x5A, 0x99);
brand_theme->palette.on_primary = ui::color(0xFF, 0xFF, 0xFF);
brand_theme->palette.background = ui::color(0x12, 0x12, 0x12);
brand_theme->palette.surface = ui::color(0x1E, 0x1E, 0x1E);
brand_theme->palette.text_primary = ui::color(0xE0, 0xE0, 0xE0);

// 品牌字体
brand_theme->typography.font_family = "Segoe UI";
brand_theme->typography.title_size = 28;

// 品牌度量
brand_theme->metrics.radius_md = 6;

// 窗口外观
brand_theme->window.background = ui::color(0x00, 0x3D, 0x6B);
brand_theme->window.text = ui::color(0xFF, 0xFF, 0xFF);

// 注册并应用
ui::theme_manager::get().register_theme(brand_theme);
ui::theme_manager::get().set_active("CorpBrand");
```

### 2.4 国际化（i18n）

```cpp
// ✅ Good: i18n 控件使用
// 1. 注册翻译表
std::unordered_map<std::string, std::string> en_translations = {
    {"save", "Save"}, {"cancel", "Cancel"}, {"error", "Error"}
};
std::unordered_map<std::string, std::string> zh_translations = {
    {"save", "保存"}, {"cancel", "取消"}, {"error", "错误"}
};

// 2. 创建 i18n 控件
auto* save_btn = scene.add_control<ui::i18n_button>(
    ui::rect{0, 0, 100, 36}, "save");  // key = "save"

auto* cancel_btn = scene.add_control<ui::i18n_button>(
    ui::rect{120, 0, 100, 36}, "cancel");

auto* error_label = scene.add_control<ui::i18n_label>(
    ui::rect{0, 50, 200, 24}, "error");

// 3. 语言切换
void switch_language(const std::string& lang) {
    current_translations = (lang == "zh") ? zh_translations : en_translations;
    // i18n 控件自动通过全局翻译函数更新文本
}
```

### 2.5 测试与调试

#### 单元测试架构

```cpp
// ✅ Good: 测试组织（参考 test_window_ui.cpp）
// Phase A: 纯逻辑测试（不创建窗口）
TEST_CASE("Core Types") {
    ui::color c = ui::color::from_hex(0xFF0000FF);
    EXPECT_EQ(c.r, 255);
    EXPECT_EQ(c.g, 0);
    EXPECT_EQ(c.b, 0);
    EXPECT_EQ(c.a, 255);
}

TEST_CASE("Theme Palette") {
    ui::theme_palette pal;
    pal.primary = ui::color::blue();
    EXPECT_FALSE(pal.primary.is_transparent());
}

TEST_CASE("Factory Registration") {
    auto& reg = ui::factory_registry::get();
    EXPECT_TRUE(reg.is_registered("button"));
    EXPECT_TRUE(reg.is_registered("label"));
    EXPECT_TRUE(reg.is_registered("text_input"));
}

TEST_CASE("Control API Consistency") {
    ui::button btn;
    btn.set_text("Test");
    EXPECT_EQ(btn.get_text(), "Test");

    btn.set_name("test_btn");
    EXPECT_EQ(btn.get_name(), "test_btn");

    btn.set_visible(false);
    EXPECT_FALSE(btn.is_visible());
}

// Phase B: 可视化测试（需要窗口）
TEST_CASE("Visual: Button Rendering") {
    auto& wm = ui::window_manager::get();
    auto win = wm.create_window({.title = "Test", .width = 800, .height = 600});
    auto& ctx = wm.get_window(win);
    auto& scene = ctx.get_scene();

    auto* btn = scene.add_control<ui::button>(
        ui::rect{100, 100, 120, 40}, "Click Me");

    bool clicked = false;
    btn->on_click = [&]() { clicked = true; };

    // 模拟点击事件
    auto click_event = ui::ui_event::mouse_down(160, 120, 1);
    scene.handle_event(click_event);
    auto release_event = ui::ui_event::mouse_up(160, 120, 1);
    scene.handle_event(release_event);

    EXPECT_TRUE(clicked);
    wm.close_window(win);
}

// P3-3: Mock 渲染器测试（无需创建窗口）
#include "ui/window/core/mock_renderer.h"

TEST_CASE("Mock Renderer: Button Rendering") {
    ui::mock_renderer renderer;
    ui::control::button btn;
    btn.set_bounds({10, 10, 100, 30});
    btn.set_text("Click Me");
    btn.render(&renderer);  // 不崩溃 = 通过

    // 验证绘制命令
    EXPECT_EQ(renderer.draw_call_count(), 2);  // bg + text
    auto& cmds = renderer.get_commands();
    EXPECT_EQ(cmds[0].type, ui::primitive_type::rounded_rect);
}

TEST_CASE("Mock Renderer: Text Editor Search") {
    ui::mock_renderer renderer;
    ui::control::text_editor editor;
    editor.set_bounds({0, 0, 800, 600});
    editor.set_text("hello world\nfoo bar\nhello again");
    editor.render(&renderer);

    editor.set_search_text("hello");
    int count = editor.find_all();
    EXPECT_EQ(count, 2);
    editor.find_next();
    EXPECT_EQ(editor.get_current_match_index(), 1);
    editor.replace_all();
    EXPECT_EQ(editor.get_search_result_count(), 0);
}
```

#### 可视化调试技巧

```cpp
// ✅ Good: 控件边界可视化（调试用）
void debug_render_bounds(ui::control_base* ctrl, ui::renderer* renderer) {
    renderer->draw_rect(ctrl->get_bounds(),
                        ui::color(255, 0, 0, 50),  // 半透明红色填充
                        ui::color(255, 0, 0, 255),  // 红色边框
                        1);
}

// ✅ Good: 性能统计输出
void print_render_stats(ui::renderer* renderer) {
    auto stats = renderer->get_stats();
    std::cout << "Draw calls: " << stats.draw_calls
              << " | Triangles: " << stats.triangles
              << " | Texture switches: " << stats.texture_switches
              << std::endl;
}
```

---

## 3. 自定义控件开发指南

### 3.1 控件开发清单

创建自定义控件时，请按以下清单逐步实现：

| 步骤 | 任务 | 说明 |
|---|---|---|
| 1 | 继承 `control_base` | 实现 `get_type()` 返回 `control_type::custom` |
| 2 | 实现 `render()` | 使用 `renderer->draw_*()` 方法绘制 |
| 3 | 实现 `handle_event()` | 处理鼠标/键盘事件，返回 `true` 消费事件 |
| 4 | 实现 `hit_test()` | 通常使用 `bounds_.contains(px, py)` |
| 5 | 注册到工厂 | 使用 `factory_registry::get().register_type<YourControl>("name")` |
| 6 | 添加头文件到 `control.h` | 统一入口 |
| 7 | 编写单元测试 | 覆盖状态管理和事件处理 |

### 3.2 控件状态管理模板

```cpp
class my_custom_control : public ui::control_base {
public:
    control_type get_type() override { return ui::control_type::custom; }

    void render(ui_renderer* renderer) override {
        if (!visible_ || !renderer) return;

        // 1. 根据状态选择颜色
        color bg = get_state_color();

        // 2. 绘制背景
        renderer->draw_rounded_rect(bounds_, radius_, bg, border_color_, border_width_);

        // 3. 绘制文本
        if (font_ && !text_.empty()) {
            auto text_pos = get_text_position();
            renderer->draw_text(text_, text_pos, font_, text_color_);
        }

        // 4. 绘制子控件（如有）
        for (auto* child : children_) {
            child->render(renderer);
        }
    }

    bool handle_event(ui_event& event) override {
        if (!enabled_ || !visible_) return false;

        // 先分发给子控件
        for (auto it = children_.rbegin(); it != children_.rend(); ++it) {
            if ((*it)->handle_event(event)) return true;
        }

        // 处理自身事件
        return handle_self_event(event);
    }

private:
    color get_state_color() const {
        switch (state_) {
            case control_state::hovered:  return hover_color_;
            case control_state::pressed:  return press_color_;
            case control_state::focused:  return focus_color_;
            case control_state::disabled: return disabled_color_;
            default:                      return background_color_;
        }
    }

    bool handle_self_event(ui_event& event) {
        auto* m = event.mouse();
        if (!m) return false;

        switch (event.type) {
        case ui_event_type::mouse_button_down:
            if (hit_test(m->x, m->y)) {
                state_ = control_state::pressed;
                return true;
            }
            break;
        case ui_event_type::mouse_button_up:
            if (state_ == control_state::pressed) {
                state_ = hit_test(m->x, m->y) ? control_state::hovered
                                               : control_state::normal;
                if (on_click) on_click();
                return true;
            }
            break;
        case ui_event_type::mouse_motion:
            if (hit_test(m->x, m->y)) {
                state_ = (m->button) ? control_state::pressed
                                     : control_state::hovered;
            } else {
                state_ = control_state::normal;
            }
            break;
        }
        return false;
    }

    int radius_ = 4;
    color hover_color_, press_color_, focus_color_, disabled_color_;
    std::vector<control_base*> children_;

public:
    std::function<void()> on_click;
};
```

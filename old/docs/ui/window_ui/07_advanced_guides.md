# Window UI 模块：高级使用指南

## 1. Mock 渲染器测试指南（v4.0 新增）

### 概述

`mock_renderer` 允许你创建无需窗口的控件单元测试。所有绘制命令被记录在 `mock_renderer` 内部。

### 基本用法

```cpp
#include <UI/Window/core/mock_renderer.h>
#include <UI/Window/core/text_metrics.h>
#include <UI/Window/control/model/button.h>

TEST(button_render_test) {
    auto renderer = std::make_unique<mock_renderer>();
    
    auto btn = model::create<button>();
    btn->set_text("Click Me");
    btn->set_bounds({10, 10, 100, 30});
    
    // Mock 测试
    btn->render(renderer.get());
    EXPECT_TRUE(renderer->was_draw_rect_called());
    EXPECT_GE(renderer->draw_call_count(), 2); // 背景 + 文本
}

TEST(button_event_test) {
    auto renderer = std::make_unique<mock_renderer>();
    auto btn = model::create<button>();
    btn->set_bounds({0, 0, 50, 20});
    
    // 模拟鼠标点击
    auto evt = ui_event::mouse_down({25, 10});
    btn->handle_event(evt);
    
    // 验证状态
    EXPECT_TRUE(btn->is_pressed());
}
```

### 裁剪测试

```cpp
TEST(scissor_test) {
    auto renderer = std::make_unique<mock_renderer>();
    
    renderer->push_scissor({0, 0, 100, 100});
    renderer->push_scissor({10, 10, 50, 50});
    
    EXPECT_EQ(renderer->scissor_stack_depth(), 2);
    EXPECT_TRUE(renderer->has_scissor({10, 10, 50, 50}));
    
    renderer->pop_scissor();
    EXPECT_EQ(renderer->scissor_stack_depth(), 1);
}
```

### 集成测试框架

```cpp
class MockUITest : public ::testing::Test {
protected:
    void SetUp() override {
        renderer_ = std::make_unique<mock_renderer>();
        scene_ = std::make_unique<scene>(nullptr, window_id(), 800, 600);
    }
    
    void TearDown() override {
        scene_->clear_controls();
    }
    
    std::unique_ptr<mock_renderer> renderer_;
    std::unique_ptr<scene> scene_;
};
```

**测试覆盖范围**（52 个测试用例，8 组）：
- Checkbox 测试
- Progress Bar 测试
- Dropdown 测试
- Slider 测试
- Scroll List 测试
- Layout 测试
- Text Display 测试
- Factory Registration 测试

## 2. 自定义事件转换器（v4.0 新增）

### 概述

通过实现 `event_converter` 接口，可以为 Window UI 添加新的窗口系统后端（如 GLFW、Win32、Qt 嵌入等）。

### 创建自定义转换器

```cpp
#include <UI/Window/core/event_converter.h>

class win32_event_converter : public event_converter {
public:
    std::optional<ui_event> convert(const void* platform_event) override {
        auto* msg = static_cast<const MSG*>(platform_event);
        
        switch (msg->message) {
        case WM_MOUSEMOVE: {
            vec2 pos{(float)LOWORD(msg->lParam), (float)HIWORD(msg->lParam)};
            return ui_event::mouse_move(pos);
        }
        case WM_KEYDOWN: {
            uint32_t key = map_virtual_key(msg->wParam);
            return ui_event::key_down(key);
        }
        // ... 更多消息映射
        }
        
        return std::nullopt;
    }
    
    ui_event_type get_event_type(const void* platform_event) override { /* ... */ }
    bool has_window_id(const void* platform_event) const override { /* ... */ }
    window_id extract_window_id(const void* platform_event) const override { /* ... */ }
    bool is_quit_event(const void* platform_event) const override { /* ... */ }
    bool is_text_input_event(const void* platform_event) const override { /* ... */ }
    bool needs_special_routing(const void* platform_event) const override { /* ... */ }
    bool handle_special_event(const void* platform_event, window_context* ctx) override { /* ... */ }
    const char* name() const override { return "Win32"; }
};
```

### 注入自定义转换器

```cpp
// 在 window_manager 初始化时注入
auto* wm = window_manager::instance();
wm->set_event_converter(std::make_unique<win32_event_converter>());
```

## 3. 字符度量与 text_metrics（v4.0 新增）

### 概述

消除 12 处硬编码字符宽度，通过 `text_metrics` 统一字符度量。

### 使用示例

```cpp
#include <UI/Window/core/text_metrics.h>

float font_size = 16.0f;

// 英文字符宽度
float w = text_metrics::char_width(font_size);  // ≈ 9.6 (16 * 3/5)

// UTF-8 字符宽度（含 CJK 判断）
const char* text = "Hello世界";
float total = 0;
while (*text) {
    total += text_metrics::char_width_utf8(text, font_size);
    text++;  // 跳过已处理的 UTF-8 字符
}

// 文本总宽度
float width = text_metrics::text_width("Hello World", font_size);

// 行高
float height = text_metrics::line_height(font_size);  // ≈ 19.2 (16 * 1.2)
```

### 降级策略

- 无法获取字体度量时，使用 `font_size * 3/5` 作为字符宽度 fallback
- CJK 字符自动检测（Unicode 区间），宽度 = 2 × 英文字符宽度
- 零分配：所有计算均为纯数学运算，无堆分配

### 迁移指南（从硬编码到 text_metrics）

```cpp
// 旧代码（硬编码）
float char_w = font_size * 9;     // ❌ 错误假设
float char_w = font_size / 2;     // ❌ 不准确
float char_w = font_size * 3 / 5; // ❌ 手动计算，散落 12 处

// 新代码
float char_w = text_metrics::char_width(font_size);     // ✅ 统一度量
float total = text_metrics::text_width(text, font_size); // ✅ 安全准确
```

## 4. 焦点导航指南（v4.0 新增）

### 概述

Window UI 支持 TAB 键循环焦点导航，通过深度优先遍历控件树实现。

### 启用焦点

控件默认不可聚焦。需要覆盖 `is_focusable()` 虚方法：

```cpp
class custom_button : public control_base {
    bool is_focusable() const override { return enabled_ && visible_; }
    
    void set_focused(bool focused) override {
        if (focused_ == focused) return;
        focused_ = focused;
        // 更新视觉状态（高亮边框等）
    }
    
    bool is_focused() const override { return focused_; }
    
    void render(ui_renderer* renderer) override {
        control_base::render(renderer);
        if (focused_) {
            // 绘制焦点高亮边框
            renderer->draw_border(bounds(), theme_manager::get()
                .get_active(get_window_id())->border_focused, 2.0f);
        }
    }
};
```

### 键盘导航

```cpp
// 自动 TAB 导航（Scene 自动处理）
// Tab: 正向遍历可聚焦控件
// Shift+Tab: 逆向遍历可聚焦控件
// Enter: 激活聚焦的控件
// Escape: 取消焦点

// 手动控制
scene.navigate_focus(false);      // 正向（Tab）
scene.navigate_focus(true);       // 逆向（Shift+Tab）
```

### 容器内焦点

容器控件包含子控件时，子控件自动参与焦点遍历：

```cpp
scene.set_focused_control(my_button);  // 手动设置焦点
auto* focused = scene.focused_control();  // 获取当前焦点控件
```

## 5. Sidebar 侧边栏集成（v4.0 新增）

### 基本集成

```cpp
#include <UI/Window/control/model/sidebar.h>

// 创建侧边栏
auto sb = model::create<sidebar>();
sb->set_bounds({0, 0, 220, window_height});

// 配置导航结构
sidebar_tab main_tab;
main_tab.id = "main";
main_tab.label = "主菜单";
main_tab.icon = "☰";

// 添加分级和项目
sidebar_section tools;
tools.title = "工具";
tools.items = {
    {"editor", "编辑器", "✏️", [](){ /* 切换到编辑器 */ }},
    {"terminal", "终端", "💻", [](){ /* 打开终端 */ }}
};

sidebar_section project;
project.title = "项目";
project.children = {
    {"recent", "🕐", {
        {"recent1", "项目A", "", [](){}},
        {"recent2", "项目B", "", [](){}}
    }}
};

main_tab.sections = {tools, project};
sb->add_tab(main_tab);
sb->set_active_tab("main");

// 回调
sb->on_item_selected([](const std::string& id) {
    // 导航项被选中
});

// 配置
sb->set_search_enabled(true);    // 启用搜索过滤
sb->set_resizable(true);          // 启用拖拽调整宽度
sb->collapse_to_icons(false);     // 初始为展开状态

scene.add_control_model(sb);
```

### 折叠/展开

```cpp
sb->collapse_to_icons(true);  // 折叠为图标模式（窄侧边栏）
sb->collapse_to_icons(false); // 展开为完整模式

// 在折叠模式下，侧边栏仅显示图标
// 鼠标悬停在图标上时，显示 tooltip
// 点击图标展开对应部分
```

### 搜索过滤

```cpp
sb->set_search_text("编译");
// 过滤后仅显示包含"编译"的导航项
// 空搜索文本恢复完整显示
```

## 6. 控件容器与子控件管理（v4.0 新增）

### Panel 折叠

```cpp
auto pnl = model::create<panel>();
pnl->set_text("设置");
pnl->set_collapsible(true);

// 添加子控件
auto btn = model::create<button>("保存");
pnl->add_child(btn);

auto lbl = model::create<label>("选项:");
pnl->add_child(lbl);

// 折叠/展开
pnl->set_collapsed(true);   // 折叠（仅显示标题栏 + ▶）
pnl->toggle_collapsed();    // 切换折叠状态
```

### 子控件遍历

```cpp
// 在控件树中查找
control_base* child = panel_->find_child("save_button");

// 遍历子控件
panel_->for_each_child([](control_base* child) {
    if (auto* btn = dynamic_cast<button*>(child)) {
        btn->set_enabled(false);
    }
});

// 移除子控件
panel_->remove_child(some_child);
panel_->clear_children();  // 清除所有子控件
```

## 7. 资源清理顺序（安全指南）

### 正确析构顺序

```cpp
// ❌ 不安全：直接调用 TTF_Quit
TTF_Quit();  // 此时 font_manager 中仍有 TTF_Font*

// ✅ 安全：先清理 UI 资源
window_manager::instance()->shutdown_all();
// → 内部顺序：
//   1. 释放所有纹理/字体（shared_ptr 析构）
//   2. font_manager::instance().clear()
//   3. sdl2_font_cache::instance().clear()
//   4. 清理窗口表
//   5. 调用方再安全调用：TTF_Quit(); SDL_Quit();
```

### 无边框窗口重建

```cpp
// ✅ 安全重建（P1 修复）
ctx->set_borderless(true);
// → 内部自动：
//   1. m_device.reset() 释放设备资源
//   2. 调用适配器重建窗口
//   3. 重新创建设备

// ❌ 旧行为（P0 bug）
ctx->set_borderless(true);
// → 窗口重建后，m_device 悬垂指针 → crash
```

## 8. 性能优化指南

### 渲染优化

1. **使用批处理渲染**：RHI 后端自动批处理，避免大量小 draw call
2. **脏矩形更新**：非必要情况下避免全屏重新绘制
3. **纹理图集**：角色图标、常用小图使用纹理图集减少状态切换
4. **字体缓存**：常用字符串预渲染到缓存纹理
5. **transient 纹理**：一次性文本使用传输纹理，避免持久缓存

### 事件处理优化

1. **事件过滤**：在 `handle_event` 中尽早判断事件类型，减少无效转换
2. **焦点路由**：聚焦控件的键盘事件优先处理
3. **批量分发**：`drain_events()` 批量分发，减少调度开销

### 内存优化

1. **虚拟滚动**：`scroll_list` 使用虚拟模式，数千项也保持低内存
2. **共享纹理**：`image` 使用 `shared_ptr<ui_texture>`，相同图片共享纹理实例
3. **字体引用**：`font_manager` 不接管所有权，减少引用计数管理开销

---

**下一节**：进入 **Phase 8**：反模式与常见陷阱。

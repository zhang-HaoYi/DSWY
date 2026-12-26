# My_lib WindowUI 模块文档

**版本**: v3.13.1 · **最后更新**: 2026-11-28

---

## v3.11.7 变更（1.14.33）

- **控件裁剪矩形**（`control/model.h`）：`control::model` 新增可选裁剪 `set_clip_rect(rect)` / `clear_clip_rect()`——渲染时压入/弹出 scissor（`push_scissor`/`pop_scissor`），用于滚动区域内的控件避免越界绘制（如聊天气泡限制在消息区内，不再覆盖输入框）
- **scene 滚轮兜底回调**（`scene.h`）：新增公共成员 `on_wheel`（`std::function<bool(ui_event&)>`）——`handle_event` 中控件层无人消费滚轮事件（如自由气泡布局的消息区）时调用，回调返回 `true` 表示已消费；滚轮值位于 `event.mouse()->wheel_y`
- **IME 候选窗修复**（`src/UI/core/window_manager.cpp`）：`create_window` 创建原生 SDL 窗口前设置 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`，修复 Windows 下 SDL2 窗口中文输入法候选窗不显示（仅 composition 输入生效）的问题

---

## v3.11.6 变更（1.14.21）

- **新增控件**：`control::color_picker`（HSV 色相环+SV 选色，`on_change` 实时回调）、`control::image_popup`（弹出式图片窗口，标题栏+关闭按钮，图片等比缩放，`set_image_rgb/rgba` 实时帧上传，`on_close` 回调）——均注册进 `control_type` 与 scene 工厂，详见开发手册 §27/§28
- **事件修复**：`window_titlebar` 不再无条件消费全窗口左键 `mouse_button_up`（此前内容区所有按钮 `on_click` 无法触发）；`canvas` 默认不消费鼠标事件（被动绘制面，交互走 `set_on_event`）
- **渲染修复**：`label` 默认背景透明（`a==0` 哨兵不再被主题回填为不透明底）；标题栏 —/□/× 符号加宽至 3px（GL 下 1~2px 图元因半像素对齐丢失）

---

## 概述

WindowUI 是 My_lib 的跨平台窗口 GUI 子系统，采用四层架构：

```
多窗口管理层: window_manager / window_context / window_id
    ↓
适配器层: SDL2 / OpenGL / DirectX 12
    ↓
核心抽象: ui_renderer / ui_context / ui_event / ui_types
    ↓
控件体系: control_base → 25 种内置控件
    ↓
主题系统: theme_manager + theme_palette + window_theme (Fluent / Material)
```

- **多窗口**: `window_manager` 全局单例管理 N 个窗口，单事件泵路由
- **窗口主题**: `window_theme` 独立于控件主题，管理窗口壳外观（无边框、标题栏、透明度）
- **自绘标题栏**: `window_titlebar` 跨平台统一外观，拖拽/最大化/最小化/关闭
- **后端着色器无关**: 通过纯虚接口 `ui_renderer` 解耦绘制与后端
- **控件组合**: 支持 `panel` 嵌套任意子控件
- **双主题**: Fluent Design + Material Design 开箱即用
- **事件统一**: `ui_event` 统一封装鼠标/键盘/窗口事件，携带 `source_window_id` 溯源
- **声明式布局引擎 (S2)**: `include/UI/declarative/layout.h` + `layout_solver.h`（`src/UI/core/declarative/layout_solver.cpp`）
  提供约束驱动、两趟（measure + layout）求解的 flex 布局引擎——`layout_descriptor` 描述容器（row/column、主/次轴
  对齐、gap、padding、子级 flex 权重、min/max、百分比）与叶子（尺寸/弹性/边距/align_self）；`box_solver` 纯函数
  求解整棵 `ui_node` 树为「节点 → bounds」映射，编译期由编译器 `set_bounds` 写回控件，替代绝对坐标硬编码。
  未声明布局的节点保留绝对坐标路径（向后兼容）。

---

## 目录结构

```
include/UI/Window/
├── README.md                ← 本文档
├── control.h                ← 控件系统统一入口 (包含 model 目录下所有控件)
├── theme.h                  ← 主题系统 (theme_manager + theme_palette + window_theme 集成)
├── scene.h                  ← 场景管理 + 内置控件注册 + 标题栏集成
├── window_id.h              ← 窗口 ID（薄封装 uid::UID）
├── window_context.h         ← 单窗口全状态容器（适配器 + 场景 + 事件队列 + 焦点）
├── window_manager.h         ← 窗口管理器全局单例（多窗口生命周期 + 事件路由）
├── window_theme.h           ← 窗口壳主题结构体（边框/阴影/透明度/标题栏）
├── window_titlebar.h        ← 跨平台自绘标题栏控件
│
├── control/                 ← 控件系统
│   ├── base.h               ← 控件基类 control_base
│   ├── model.h              ← 控件模型 + 工厂注册表 factory_registry
│   ├── text_input.h         ← 文本输入框控件 (v3.0 重写继承 control_base)
│   ├── canvas.h             ← canvas 画布控件 (v3.11.5: renderer 直通/软件帧缓冲两模式互斥，纯回调无虚基类)
│   ├── sw_framebuffer.h     ← 软件帧缓冲公共工具 (v3.11.5: 纯 CPU RGBA + 绘图原语，供 canvas 模式 B 复用)
│   ├── clipboard.h          ← 跨平台剪贴板操作
│   ├── file_dialog.h        ← 跨平台文件对话框
│   │
│       └── model/               ← 内置控件实现 (18 种 + i18n_label)
│       ├── button.h         ← 按钮 (filled / text / outlined 三种变体)
│       ├── label.h          ← 标签
│       ├── i18n_label.h     ← 国际化标签 (继承 label)
│       ├── text_display.h   ← 文本展示 (可滚动)
│       ├── text_editor.h    ← VSCode 风格文本编辑器 (C++ 语法高亮)
│       ├── panel.h          ← 容器面板 (可嵌套+折叠) + 分割面板
│       ├── popup.h          ← 弹出窗口 / 弹出菜单
│       ├── toolbar.h        ← 工具栏 + 状态栏
│       ├── scroll_list.h    ← 可滚动列表
│       ├── context_menu.h   ← 右键上下文菜单
│       ├── checkbox.h       ← 复选框
│       ├── progress_bar.h   ← 进度条
│       ├── slider.h         ← 滑块
│       ├── image.h          ← 图片控件
│       ├── dropdown.h       ← 下拉菜单
│       ├── container.h      ← 通用容器
│       ├── sidebar.h        ← 现代化侧边栏 (多级嵌套导航 + Tab 栏 + 搜索 + 双边缘拖拽)
│       ├── markdown_renderer.h ← Markdown 渲染控件 (打字机效果 + 代码块)
│       ├── code_renderer.h  ← 代码语法高亮控件 (多语言支持)
│       ├── console_output.h ← 控制台输出控件 (环形缓冲+ANSI色+搜索高亮)
│       └── layout.h         ← 布局管理器
│
├── core/                    ← 核心抽象层
│   ├── ui_core.h            ← 核心入口 / 版本字符串 (ui_get_version())
│   ├── ui_types.h           ← 基础类型: color / rect / point / control_type 枚举
│   ├── ui_context.h         ← UI 上下文抽象接口
│   ├── ui_device.h          ← UI 设备抽象接口
│   ├── ui_renderer.h        ← 渲染器抽象接口 (draw_rect / draw_text / draw_rounded_rect 等)
│   ├── ui_event.h           ← 事件系统 (mouse_event / key_event / window_event)
│   ├── style.h              ← CSS 风格样式系统 (style 基类)
│   ├── font_manager.h       ← 字体管理器 (单例, 统一字体查找)
│   ├── text_metrics.h       ← P3-7: 字符度量抽象层 (消除硬编码字符宽度)
│   ├── event_converter.h    ← P3-2: 事件转换器接口 (后端事件 → ui_event)
│   └── mock_renderer.h      ← P3-3: Mock 渲染器 (无窗口控件单元测试)
│
├── adapter/                 ← 窗口适配器层
│   ├── ui_window_adapter.h  ← 适配器基类
│   ├── sdl2_window_adapter.h
│   ├── opengl_window_adapter.h
│   └── dx12_window_adapter.h
│
├── backend/                 ← 后端实现
│   ├── backend_registry.h   ← 后端注册中心 (工厂模式)
│   ├── sdl2/                ← SDL2 后端 (全功能)
│   │   ├── sdl2_backend.h
│   │   ├── sdl2_context.h
│   │   ├── sdl2_renderer.h
│   │   ├── sdl2_device.h
│   │   ├── sdl2_font.h
│   │   ├── sdl2_texture.h
│   │   └── sdl2_event_converter.h  ← P3-2: SDL2 事件转换器
│   └── rhi/                 ← RHI 后端 (基于渲染硬件接口)
│       ├── rhi_backend.h
│       ├── rhi_ui_context.h
│       ├── rhi_ui_device.h
│       ├── rhi_ui_renderer.h
│       ├── rhi_ui_font_impl.h
│       ├── rhi_ui_texture_impl.h
│       └── glyph_atlas.h    ← 字形图集 (shelf packing + UV 坐标)
│
└── utils/
    ├── color.h              ← 颜色工具函数
    ├── geometry.h           ← 几何工具
    └── event_converter.h    ← 事件转换辅助
```

---

## 核心类型

### `color` (ui_types.h)

统一 RGBA 8-bit 结构体，所有控件均使用 `color`（v3.0 已消除 `uint32_t` 遗留）：

```cpp
struct color {
    uint8_t r, g, b, a;

    static color transparent();         // {0,0,0,0}
    static color white();               // {255,255,255,255}
    static color from_hex(uint32_t);    // 0xRRGGBB 或 0xRRGGBBAA
    color with_alpha(uint8_t a) const;  // 透明通道覆写
    color lighter(float factor) const;  // 变亮
};
```

透明度检查约定（控件渲染使用）：
- `if (bg.a > 0)` 绘制背景
- `if (border.a > 0)` 绘制边框
- `color::transparent()` 作为"未设置/使用主题色"的默认值

### `rect` 与 `point`

```cpp
struct point { int x, y; };
struct rect {
    int x, y, width, height;
    bool contains(int px, int py) const;
};
```

### `control_type` 枚举

当前已全部实现的 23 种控件类型：

完整枚举状态映射：

| 枚举值 | 状态 | 实现文件 |
|--------|------|---------|
| `button` | ✅ 已实现 | `model/button.h` |
| `label` | ✅ 已实现 | `model/label.h` |
| `i18n_label` | ✅ 已实现 | `model/i18n_label.h` |
| `text_display` | ✅ 已实现 | `model/text_display.h` |
| `text_editor` | ✅ 已实现 | `model/text_editor.h` |
| `text_input` | ✅ 已实现 | `text_input.h` |
| `panel` | ✅ 已实现 | `model/panel.h` |
| `split_panel` | ✅ 已实现 | `model/panel.h` |
| `popup_menu` | ✅ 已实现 | `model/popup.h` |
| `toolbar` | ✅ 已实现 | `model/toolbar.h` |
| `status_bar` | ✅ 已实现 | `model/toolbar.h` |
| `scroll_view` | ✅ 已实现 | `model/scroll_list.h` |
| `list_view` | ✅ 已实现 | `model/scroll_list.h` |
| `context_menu` | ✅ 已实现 | `model/context_menu.h` |
| `layout` | ✅ 已实现 | `model/layout.h` |
| `checkbox` | ✅ 已实现 | `model/checkbox.h` |
| `slider` | ✅ 已实现 | `model/slider.h` |
| `progress_bar` | ✅ 已实现 | `model/progress_bar.h` |
| `image` | ✅ 已实现 | `model/image.h` |
| `dropdown` | ✅ 已实现 | `model/dropdown.h` |
| `container` | ✅ 已实现 | `model/container.h` |
| `sidebar` | ✅ 已实现 | `model/sidebar.h` |
| `markdown_renderer` | ✅ 已实现 | `model/markdown_renderer.h` |
| `code_renderer` | ✅ 已实现 | `model/code_renderer.h` |
| `console_output` | ✅ 已实现 | `model/console_output.h` |
| `canvas` | ✅ 已实现 | `control/canvas.h` (v3.11.5) |

---

## 控件体系

### 基类 `control_base` (control/base.h)

所有控件的统一基类，提供：

```cpp
// ===== 生命周期 =====
virtual void render(ui_renderer* renderer);   // 绘制
virtual void update(int delta_ms);             // 帧更新 (可选)

// ===== 属性 =====
virtual void set_text(const std::string& text);
virtual const std::string& get_text() const;
virtual void set_font(ui_font* font);          // v3.0 新增：基类空实现
virtual ui_font* get_font() const;             // v3.0 新增：基类返回 nullptr
void set_position(int x, int y);
void set_size(int w, int h);
int get_x() const; int get_y() const;
int get_width() const; int get_height() const;
void set_enabled(bool e);
void set_visible(bool v);
bool is_visible() const { return visible_; }
bool is_enabled() const { return enabled_; }

// ===== 事件 (虚方法, 控件重写) =====
virtual bool on_mouse_down(ui_event& e);
virtual bool on_mouse_up(ui_event& e);
virtual bool on_mouse_move(ui_event& e);
virtual bool on_mouse_enter();
virtual bool on_mouse_leave();
virtual bool on_key_down(ui_event& e);
virtual bool on_key_up(ui_event& e);
virtual bool on_text_input(ui_event& e);

// ===== 命中检测 =====
bool hit_test(int x, int y) const;
bool hit_test(const point& p) const;

// ===== P3-4: 焦点管理 =====
virtual bool is_focusable() const;    // 可获得键盘焦点
virtual void set_focused(bool f);     // 设置/取消焦点
virtual bool is_focused() const;      // 是否拥有焦点

// ===== P3-5: 子控件遍历 =====
virtual const std::vector<control_base*>& children() const;
virtual void for_each_child(std::function<void(control_base*, int depth)> cb, int depth = 0);
virtual control_base* find_child(std::function<bool(control_base*)> predicate);
virtual control_base* find_child_by_name(const std::string& name);

// ===== 布局拉伸 (v3.6.0) =====
void set_stretch_mode(stretch_mode mode);      // manual/fill/fill_h/fill_v/anchor
stretch_mode get_stretch_mode() const;
virtual void on_parent_resize(const rect& available);  // 父容器通知可用空间变化
void set_anchor(int x, int y);                           // anchor 模式参考原点
```

### 控件一览

| 控件 | 文件 | 关键特性 |
|------|------|---------|
| **Button** | `model/button.h` | 3 种变体 (filled/text/outlined)，4 状态 (normal/hover/pressed/disabled) |
| **Label** | `model/label.h` | 文本标签，阴影，主题色自动 |
| **i18n Label** | `model/i18n_label.h` | Label 子类，自动翻译 text |
| **Text Input** | `text_input.h` | 单行输入，占位文本，密码模式，验证器 (v3.0 继承 control_base) |
| **Text Display** | `model/text_display.h` | 可滚动文本展示 |
| **Text Editor** | `model/text_editor.h` | VSCode 风格，C++ 语法高亮，行号，查找替换，自动缩进，括号匹配，多光标，代码片段，小地图 |
| **Panel** | `model/panel.h` | 容器面板 (可嵌套+可折叠)，标题栏，子控件管理 |
| **Split Panel** | `model/panel.h` | 双面板，可拖拽分割条 |
| **Popup** | `model/popup.h` | 模态弹窗，自定义按钮 |
| **Toolbar** | `model/toolbar.h` | 工具栏，项目/分隔符，激活状态 |
| **Status Bar** | `model/toolbar.h` | 状态栏，多段布局 |
| **Scroll List** | `model/scroll_list.h` | 可滚动项目列表，支持图标 |
| **Context Menu** | `model/context_menu.h` | 右键菜单，键盘导航，滚动条 |
| **Layout** | `model/layout.h` | 水平/垂直/网格布局 |
| **Checkbox** | `model/checkbox.h` | 三态复选框（unchecked/checked/partial），on_change 回调 |
| **Progress Bar** | `model/progress_bar.h` | 确定/不确定进度条，可选百分比文字 |
| **Slider** | `model/slider.h` | 水平滑块，步长对齐，拖拽交互，on_change 回调 |
| **Image** | `model/image.h` | 图片展示，`shared_ptr<ui_texture>` 防悬垂，4 种缩放模式 |
| **Dropdown** | `model/dropdown.h` | 下拉菜单（ComboBox），项目列表，选中回调 |
| **Container** | `model/container.h` | 通用子控件容器，无标题栏，支持滚动裁剪 |
| **Sidebar** | `model/sidebar.h` | 现代化侧边栏，多级嵌套导航，Tab 栏，搜索过滤，双边缘拖拽，折叠为图标 |
| **Markdown Renderer** | `model/markdown_renderer.h` | Markdown 渲染控件，打字机效果，标题/粗体/代码块 |
| **Code Renderer** | `model/code_renderer.h` | 代码语法高亮控件，多语言支持（C++/JS/Python） |
| **Console Output** | `model/console_output.h` | 控制台输出，环形缓冲区，ANSI 16色，搜索高亮，滚动条自动隐藏 |

### 用法示例

#### Button

```cpp
#include "UI/Window/control/model/button.h"
using namespace ui;

control::button btn;
btn.set_position(100, 50);
btn.set_size(120, 36);
btn.set_text("Click Me");
btn.set_style_variant(control::button_style_variant::filled);
btn.set_on_click([]() { /* 点击回调 */ });
```

#### Panel 嵌套控件

```cpp
control::panel pnl;
pnl.set_position(10, 10);
pnl.set_size(300, 200);
pnl.set_text("Panel Title");  // 转发到 set_title，等价于 set_title()

auto* btn = new control::button();
btn->set_text("Nested Button");
pnl.add_child(btn);
```

#### Text Input (v3.0 API)

```cpp
#include "UI/Window/control/text_input.h"

control::text_input input;
input.set_position(50, 50);
input.set_size(200, 32);
input.set_placeholder("Enter your name...");
input.set_max_length(20);
input.set_on_change([](const std::string& s) { /* 实时变化 */ });
input.set_on_submit([](const std::string& s) { /* 回车提交 */ });
input.set_text("default value");
input.set_password_mode(true);        // 密码模式
input.set_read_only(false);

// 通过基类指针访问 (验证虚函数一致性)
control::control_base* base = &input;
base->set_text("via base");
assert(base->get_text() == "via base");
```

#### Context Menu (v3.0 API)

```cpp
control::context_menu menu;
menu.add_item("Open", [this]() { open_file(); }, "Ctrl+O");     // 新重载
menu.add_action("Save", [this]() { save_file(); }, "Ctrl+S");   // 向后兼容
menu.add_separator();
menu.add_item(full_item);  // 完整菜单项
```

#### Text Editor

```cpp
control::text_editor editor;
editor.set_text("int main() {\n    return 0;\n}");

// 获取全文 (v3.0 新增)
std::string code = editor.get_text();
```

#### Sidebar

```cpp
auto* sb = scene.add_control<ui::control::sidebar>(ui::rect{0, 0, 260, 600});
sb->set_show_search(true);
sb->set_show_tabs(true);

// Tab 管理
sb->add_tab({"资源管理器", 0});
sb->add_tab({"搜索", 1});
sb->select_tab(0);

// 多级嵌套分区
ui::control::sidebar_section project;
project.title = "项目文件";
project.id = 100;
project.expanded = true;

ui::control::sidebar_item item1;
item1.text = "main.cpp";
item1.id = 1;
item1.on_click = [](int id) { /* 打开文件 */ };
project.items.push_back(item1);

// 子分区（无限嵌套）
ui::control::sidebar_section src;
src.title = "src";
src.id = 200;
src.expanded = true;
ui::control::sidebar_item sub_item;
sub_item.text = "engine.cpp";
sub_item.id = 2;
src.items.push_back(sub_item);
project.children.push_back(src);

sb->add_section(project);

// 选择回调
sb->set_on_item_select([](int id) {
    std::cout << "选中: " << id << std::endl;
});
```

#### Console Output

```cpp
auto* console = scene.add_control<ui::control::console_output>("");
console->set_bounds(ui::rect{60, 370, 680, 200});
console->set_search_query("error");
console->set_show_line_numbers(true);
console->set_auto_scroll(true);

// 追加不同级别日志（支持 ANSI 转义色）
console->append("[INFO] 服务启动成功", ui::control::log_level::info);
console->append("[ERROR] 连接超时", ui::control::log_level::error);
console->append("[WARN] 内存使用 92%", ui::control::log_level::warning);
console->append("\x1b[32mANSI 绿色文本\x1b[0m", ui::control::log_level::info);

// 清空日志
console->clear();
```

---

## HTML 文本化布局

> **已移除（2026-09-03）**：旧「坐标快照」HTML 文本化布局机制（`include/UI/Window/html/`：
> `ui_html_loader.h/.cpp`、`ui_html_serializer.h/.cpp`、`ui_html_error.hpp`、`ui_html_mapping.h`、
> `js_animation_bridge.h/.cpp` 及其测试 `test_ui_html_layout/visual/js_animation`）已被升级到
> `ui::declarative::semantic`（`UI/declarative/html_semantic.h`，语义声明 HTML → ui_node IR）
> + `UI/declarative/js_binding.h`（JS 声明式绑定）取代，相关文件与接口已删除，不再提供硬编码坐标的
> 保存/加载；请改用语义声明式入口（详见 `docs/开发手册/ui/window_ui/10_declarative.md`）。

---

## 样式与主题

所有控件颜色来自 `theme_manager` 单例，支持运行时的主题切换。

**v3.0 颜色规范**：
- 控件内部结构体（如 `toolbar_item`）的默认颜色改为 `color::transparent()`
- 渲染时若 `a == 0`，则从当前主题 `pal` 自动解析：
  - `bg_color.a > 0 ? bg_color : pal.surface_variant` 
  - `text_color.a > 0 ? text_color : pal.on_surface`
- 这消除了硬编码 RGB，支持动态主题切换

```cpp
// main() 中设置
theme_manager::get().set_theme(theme_type::material_light);

// 获取主题色板
auto& pal = theme_manager::get().palette();
color button_bg = pal.primary;
color surface = pal.surface;
```

### 内置主题

| 主题 | theme_type | 风格 |
|------|-----------|------|
| Fluent Dark | `fluent_dark` | 深色，蓝紫主色 |
| Fluent Light | `fluent_light` | 浅色，蓝紫主色 |
| Material Dark | `material_dark` | 深色，蓝绿主色 |
| Material Light | `material_light` | 浅色，蓝绿主色 |

---

## 后端支持

| 后端 | 适配器 | 状态 |
|------|--------|------|
| SDL2 | `sdl2_window_adapter`, `sdl2_backend` | ✅ 全功能 |
| DirectX 12 | `dx12_window_adapter`, `rhi_backend` | ✅ 渲染+纹理+UI 出图（里程碑A，RHI-only 原生 HLSL） |
| OpenGL | `opengl_window_adapter`, `rhi_backend` | ✅ 渲染+纹理 |

后端通过 `backend_registry` 注册，`scene` 统一管理：

```cpp
auto scene = ui::control::scene();
scene.init(sdl_adapter);
    // 或
    scene.init(dx12_adapter);
```

### Scene 生命周期

`scene` 提供状态机管理，支持四种过渡状态。场景可被 `scene_manager` 堆栈管理：

| 方法 | 说明 |
|------|------|
| `init(adapter)` | 初始化场景（绑定窗口适配器） |
| `on_enter()` | 进入场景时调用（启动动画 / 重置状态） |
| `on_exit()` | 离开场景时调用（暂停 / 保存状态） |
| `on_pause()` | 窗口失焦（暂停计时器 / 渲染） |
| `on_resume()` | 重新获得焦点（恢复计时器） |
| `update(delta_ms)` | 每帧更新所有控件（帧率独立） |
| `render()` | 渲染所有控件到当前后端 |
| `navigate_focus(backward)` | P3-4: TAB/Shift+Tab 焦点导航（深度优先树顺序） |


---

## 测试

| 文件 | 内容 | 运行方式 |
|------|------|---------|
| `test_window_ui.cpp` | 统一测试套件：主题 API、控件渲染、事件交互、API 一致性、多窗口、无边框切换 | `test_window_ui.exe` |

**测试分组**：
- **Phase A**：纯逻辑测试（颜色、类型、工厂注册、API 一致性、布局拉伸）
- **Phase B**：可视化测试（主题切换、控件交互、多窗口、无边框切换）
- **Group 10 (API 一致性)**：text_input / panel / popup / text_editor / context_menu
- **A10 (布局拉伸引擎)**：stretch_mode 5 种模式 / split_panel 比例 / scene resize / container 递归

---

## 更新记录

- **v3.13.1 (2026-11-28)**：`label` 背景语义修复（反哺入库，T5）
  - `control/model/label.h` 的 `apply_label_theme()` 不再经 `style::apply_theme_defaults` 把 alpha=0 的 `bg_color` 回填成不透明主题表面色：默认 label 保持透明，显式设过背景色的调用方行为不变（`bg_explicit = bg_color.a > 0` 仍在 apply 之前求值）
  - 手册：`docs/开发手册/ui/Window/control/model/label.md` §5.1（修复前后帧级对比 + FAQ 两条）
  - 注意：依赖「主题回填得到不透明背景」的既有调用方会变透明（库级默认语义变更，跨示例观感由 T7 覆盖）
- **v3.13.0 (2026-11-27)**：3D 视图渲染件族 + 视图取点工具 + property_grid 增补（反哺入库，T4）
  - 新增 `render/layer_state.h`（`view_layer` 九类图层枚举与开关状态，纯 CPU）、`render/view_scene_data.h`（图层数据容器 + `pseudo_color` 伪彩口径）、`render/view_renderer.h`（header-only GL 绘制，需 OpenGL 4.6 + GLEW，按 `layer_state` 开关画九类图层）——三者均**不依赖 engine**，族总览见 `docs/开发手册/ui/Window/render/README.md`
  - 新增 `interaction/pick_tool.h`：视图取点工具状态机 `pick_tool_state`（Move Camera / Select / 2D Pose Estimate / 2D Nav Goal / Set Home，鼠标事件 → 视口内取点 → 回调），**纯逻辑、不依赖 engine**（engine 侧纯数学在 `engine/core/pick_math.h`，两侧由应用层接线）
  - `control/model/property_grid.h` 增补：`set_button_visible` / `button_visible` / `button_rect` 逐按钮显隐（按目标图隐藏 Duplicate）；渲染侧标签省略号截断、折叠标记 ASCII 化（`v`/`>`）、工具栏暗底浅字配色（#2B3540/#E9F0F6）
  - 手册：`docs/开发手册/ui/Window/render/{layer_state,view_scene_data,view_renderer,README}.md`、`docs/开发手册/ui/Window/interaction/pick_tool.md`，`control/model/property_grid.md` 同步增补
- **v3.12.0 (2026-11-27)**：`property_grid` 属性表格控件（反哺入库，T2）
  - 新增 `control/model/property_grid.h`（声明）+ `src/UI/core/property_grid.cpp` / `property_grid_render.cpp`（实现，已登记进 `src/UI/core/CMakeLists.txt`）：rviz Displays 风格属性树——扁平行数据（`id/parent_id`）+ DFS 可见列表 + 展开/折叠/展开全部/折叠全部 + 六种值列行内控件（label/text/checkbox/dropdown/spinbox/color，复用库内既有控件与 `color_picker`，**零新第三方依赖**）+ 底部 Add/Duplicate/Remove/Rename 按钮组（使能随选中联动，禁用配色由网格自改）
  - `control_type` 枚举新增 `property_grid`（位于 `custom` 前，仿 `canvas` 先例），`scene::ensure_builtin_controls` 自动注册工厂；**整体覆盖 `handle_event`**（基类 switch 无 `mouse_wheel` 分支），滚轮/键盘/文本/弹层转发全走此入口
  - 回声安全：程序化 `set_row_value`/`select_row`/`expand_*` 一律不触发回调（`suppress_callbacks_` 抑制行内控件 `set_*` 自身的回调转发）；用户交互路径正常触发 `on_value_changed/on_value_commit/on_select/on_expand_changed`
  - 内联改名（Enter/失焦提交，`set_on_rename_request` 为逃生口）、取色器内联展开、spinbox 步进三角与滚轮步进、纵向滚动条、TAB/焦点经 `children()` 暴露给 scene
  - **挂载约定**：必须作为顶层 scene 控件（`container`/`panel` 不转发 wheel/key/text_input）；T3 装配请用 `add_control_model<property_grid>()`
  - 测试：`tests/ui/test_property_grid.cpp`（可见列表 DFS/展开折叠、回声安全、按钮使能联动、`remove_row` 递归、点击选中事件路径）
  - 手册：`docs/开发手册/ui/Window/control/model/property_grid.md`

- **v3.11.7 (2026-09-18)**：控件裁剪矩形 + scene 滚轮兜底 + IME 候选窗修复
  - `control::model`（`control/model.h`）新增可选裁剪矩形 `set_clip_rect(rect)` / `clear_clip_rect()`：渲染时压入/弹出 scissor，滚动区域内控件不越界绘制（灵枢聊天气泡限制在消息区内）
  - `scene`（`scene.h`）新增公共滚轮兜底回调 `on_wheel`（`std::function<bool(ui_event&)>`）：`handle_event` 中 `dispatch_to_controls` 未消费且事件为 `mouse_wheel` 时调用，返回 `true` 即已消费；滚轮值在 `event.mouse()->wheel_y`
  - `window_manager::create_window`（`src/UI/core/window_manager.cpp`）：创建原生 SDL 窗口前 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`，修复 Windows 下 SDL2 窗口中文输入法候选窗不显示

- **v3.11.5 (2026-09-12)**：内置 `canvas` 控件 + `sw_framebuffer` 公共工具
  - 新增 `control/canvas.h`：调用者自行绘制的空白画布，**纯回调设计（无虚基类）**；`control_type` 枚举新增 `canvas`（位于 `custom` 前），`scene::ensure_builtin_controls` 自动注册工厂；`control_type::custom` 标记为「实验槽位」（单槽位谁注册谁独占，新代码改用 canvas）
  - **两种绘制模式（同实例互斥，software 优先并 `_war` 告警）**：模式 A `set_paint(fn(ui_renderer*, rect, float))` renderer 直通零开销；模式 B `enable_software_buffer()` + `set_software_paint(fn(sw_framebuffer&, rect, float))`，canvas 托管纹理生命周期（仅尺寸变化重建 + 脏标记才 upload；`set_continuous(false)` 关闭每帧自动置脏）
  - 新增 `control/sw_framebuffer.h`（`ui::sw_framebuffer`）：纯 CPU RGBA 帧缓冲 + 基础绘图原语（clear/blend/add/line/disc/ring），提炼自 examples/大庚剑阵
  - 钩子：`set_on_event` / `set_on_attach`（首帧 render 触发一次）/ `set_on_resize`（content 变化，软模式已自动重建缓冲）；`set_device` 缺省从 `font_manager` 取
  - 语义约定：rect 均为逻辑像素（与 ui_renderer 同坐标系）；framebuffer 尺寸=content 尺寸 1:1；上屏走 `draw_texture` 标准 alpha 混合；布局建议显式 size 或 stretch（无 size 且父容器 shrink-to-fit 会塌缩为 0）；canvas 不持有回调捕获对象所有权（悬垂由调用者负责）
  - examples/大庚剑阵重构：删除文件私有 sw_framebuffer 与 custom 工厂注册；`sword_canvas` 控件类改为普通逻辑类 `sword_painter`（update/render 保留）；改挂两个内置 canvas——动画层模式 B、HUD 文字层模式 A（文字无法进 framebuffer 且两模式互斥，后挂在上层）；主循环 `wm.update(dt)` 后调 `painter.update(dt)`；SDL2 与 GL（`--gl`）两模式冒烟通过
  - 手册：`docs/开发手册/ui/window_ui/05_api_builtin_controls.md` 新增 canvas 章节

- **v3.11.4 (2026-09-12)**：render_backend 分发 + 平台适配器工厂钩子
  - `ui_config`（`core/ui_types.h`）与 `frameless_spec`（`declarative/frameless_window.h`）新增 `render_backend` 字段（`ui_backend_type`，缺省 `sdl2` 保持历史行为），`make_ui_config` 直映
  - `window_manager` 新增平台适配器工厂钩子 `set_platform_adapter_factory()/has_platform_adapter_factory()`：`create_window` 按 `render_backend` 分发；SDL2 为内置缺省路径，opengl/directx12 等由后端模块注册工厂后启用，**未注册时告警回退 SDL2**（解耦 ui_core 与 GLEW/HLSL 实现）
  - `ui_rhi` 静态注册器（`src/UI/rhi/rhi_backend_register.cpp`）注册 opengl 适配器工厂（`create_opengl_adapter`）；`opengl_window_adapter::shutdown` 补齐 `owns_window=true` 时销毁原生窗口的所有权语义（对齐 `sdl2_window_adapter`）
  - examples/大庚剑阵：命令行 `--gl`/`--opengl` 切 GL 后端（标题栏加 `[OpenGL]` 后缀），CMakeLists 追加 WHOLE_ARCHIVE 链接 `mylib_ui_rhi`；画布渲染走 `ui_device/ui_texture/ui_renderer` 抽象本就后端无关，无需改动；SDL2 与 GL 两模式验证通过

- **v3.11.3 (2026-09-12)**：GL/RHI 窗口缩放响应 + 文本基线修复
  - `rhi_ui_context::set_size`：由头文件内联改为 cpp 实现（`src/UI/rhi/rhi_ui_context.cpp`）——外部 SDL 窗口存在时同步调用 `SDL_SetWindowSize` 同步 OS 窗口尺寸；尺寸实际变化回投 `SDL_WINDOWEVENT_RESIZED` → window_manager 路由 → `window_context::on_resize` → 场景重排，与 SDL2 后端行为对齐（此前自绘标题栏边缘拖拽缩放只改投影、OS 窗口不动）
  - `rhi_ui_renderer::draw_text`：标准/SDF 两条路径统一 `y = p.y + font->get_ascent()`（参数 p 为文本顶部；stbtt 的 `glyph.y_offset` 为基线相对偏移、负值=基线上方），修复 GL 文本整体上飘约一个 ascent
  - 文档：根目录新增 `DX12_已知缺损问题.md`（SDF 退化几何三角化 / scissor 未下发 / 图集 handle 悬空回退白纹理 / resize 后交换链未重建及验收方式）

- **v3.11.2 (2026-09-11)**：DX12 UI 出图链路接通（里程碑A）+ demo 重构
  - DX12 后端 UI 覆盖层不再依赖 GL：`rhi_ui_renderer` 在 RHI-only 模式下全面守卫裸 GL 调用、批次纹理去 GL 化（ID3D12Resource* 句柄 + 注册表）、`flush_batch_rhi` 接通 DX 录制（上传→render pass→pipeline→根常量→绑定→draw→submit）；DX12 侧配套反射式图形根签名（b0 根常量 + t0 SRV 表 + s0 采样器）、输入布局按 VS 反射语义匹配、`dx12_texture` 懒建 SRV + 真实 `upload_data()`、回缓冲 COMMON→PRESENT 状态机、`begin/end_ui_render_pass`；字体图集纹理路径仅 DX12 启用（GL 行为逐行等价不变）
  - `window_ui_demo`：命令行参数优先选后端（`1|2|3`/`--backend=N`/`--sdl2/--gl/--dx12`），无参数弹非阻塞菜单（5 秒超时默认 SDL2，ESC 取消）；删除 SEH 兜底（DX12 初始化失败由适配器干净回退）；RHI 主循环改交互循环 + ESC/关闭窗口退出
  - **遗留**：DX12 下 SDF 圆角矩形/SDF 文本降级几何三角化；scissor 仅维护栈未下发生效；每批次 submit_and_wait（正确性优先）；图集增长旧句柄可能悬空（回退白纹理不崩溃）。v3.11.1 的「DX12 UI 覆盖层仍为 OpenGL 实现、demo SEH 优雅退出」遗留项已解决

- **v3.11.1 (2026-09-03)**：声明式重构验收修补 T1–T3
  - **T1 声明式 view 视图**：新增 `include/UI/declarative/view.h` + `src/UI/core/declarative/view.cpp`（`ui::declarative::view`）——把编译完成的声明式 `ui_node` 挂载到 scene 上可视、`relayout(viewport)` 复用 S2 `box_solver` 重算并回填控件 bounds、窗口 resize 自动重排；`content_viewport` 扣除自绘标题栏高（代码层抹除占画布）；scene 新增 `add_declarative_relayout`/`remove` 钩子 + `lifetime_token`（防 scene 先析构悬垂）；`unmount()` 卸载；compiler 的 `compile` 增加可选 `node_control_list` 快照出口、`window_titlebar` 新增 `height()`；`tests/ui/test_window_ui_declarative.cpp`（17 用）
  - **T2 sdl2 资源析构安全**：`sdl2_context` 新增 `m_owns_renderer`（消 renderer 二次释放，宿主复用不重复销毁、initialize 成功显式 owns）；`sdl2_device` 析构回调改捕获共享 `sdl2_device_stats`（shared_ptr + atomic，消 device 悬垂、font/texture 晚析构仍安全）；`window_context` 析构先 `m_scene.reset()` 再 `adapter->shutdown()`；`set_borderless` owns 守卫 + re-init 不泄漏；`tests/ui/test_sdl2_destructor_safety.cpp`（命令行真后端集成验证，未注册 CTest）
  - **T3 window_ui_demo 验收程序**：新增 `tests/ui/window_ui_demo.cpp`（终端选后端 SDL2/OpenGL/DX12），端到端体现声明式 UI（view+布局+resize 重排+标题栏抹除）、frameless 无边框外壳、控件、主题令牌+T 键切换、async 后台任务+回投、数据绑定、干净退出
  - **遗留**：DX12 后端 UI 覆盖层仍为 OpenGL 实现（`rhi_ui_context`/`rhi_ui_renderer` 依赖 GL 上下文，DX12 窗口无 GL → 无法真正渲染 UI，demo 的 DX12 分支 SEH 检测后优雅退出、不作为 DX12 UI 渲染验收，改造留待后续）；尾端线程池访问早析构日志的无害静态析构崩溃不改

- **v3.11.0 (2026-09-03)**：声明式 + 无阻塞重构（S0–S4.5 交付，详 `docs/开发手册/ui/window_ui/10_declarative.md`）
  - **S0 主题令牌**：`declarative/theme_tokens.h` + `src/UI/core/declarative/theme_resolver.cpp`——`resolve(token)→token_resolve{color,hit}`、未知令牌透明回退、主题切换订阅 `add_theme_listener`；`test_theme_tokens` 通过
  - **S1 声明式地基**：`declarative/ui_node.h`（IR）+ `dsl.h`（代码内联 builder）+ `data_binding.h`（绑定骨架）+ `compiler.{h,cpp}`（`compile`/`materialize`），编译为现有控件树；`test_declarative_basic` 通过
  - **S2 声明式布局引擎**：`declarative/layout.h` + `layout_solver.{h,cpp}`（`box_solver` 约束+两趟求解）替代绝对坐标硬编码；`test_declarative_layout` 通过
  - **S3 无阻塞异步**：`declarative/async.h` + `src/UI/core/declarative/async.cpp`——后台调度（解析/编译/布局）+ 线程安全回投 `post_to_ui`/`drain_ui_tasks` + `mount_view`/`mount_async`，主循环去忙等；`test_declarative_async` 通过
  - **S4 HTML 语义＋JS 绑定**：`declarative/html_semantic.h`（语义 HTML → IR，与 DSL 同 IR 同编译器）+ `declarative/js_binding.h`（JS 声明式绑定 `js:expr`）；`test_html_semantic` 通过
  - **S4.5 无边框外壳**：`declarative/frameless_window.h` + `src/UI/core/declarative/frameless_window.cpp`（窗口壳/无边框布局声明式工厂 + RHI 窗口属性补齐）；`test_frameless_window` 通过
  - 控件库对外接口零改动；旧坐标快照 HTML（`html/ui_html_loader.h`、`ui_html_serializer.h`、`js_animation_bridge.h` 等）已移除（迁移至语义声明 `html_semantic` + JS 声明式绑定）

- **v3.10.0 (2026-07-13)**：HTML 文本化布局保存/加载器
  - 新增 `ui::html` 桥接层：`ui_html_mapping.h`、`ui_html_serializer.h/.cpp`、`ui_html_loader.h/.cpp`
  - 支持控件树 ↔ HTML 双向转换，panel/container 子控件正确嵌套序列化
  - 样式同步机制连接 Mixin 属性与控件真实 `style_`
  - 新增 `test_ui_html_layout.cpp`（13 项单元测试）和 `test_ui_html_visual.cpp`（自绘制标题栏可视化测试）
  - 修复 `panel` 被错误强转为 `container*` 导致的加载崩溃

- **v3.9.1 (2026-07-02)**：头文件循环依赖清理
  - 解除 `control.h` ↔ `control/model.h` 循环 include
  - 移除 `control.h` 中的 `namespace ui` 别名定义块
  - 补充 `scene.h` 缺失的 `control/model/console_output.h` 包含
  - 修正 `control/model/i18n_label.h` 路径深度错误

- **v3.6.0 (2026-06-21)**：窗口自适应拉伸布局引擎
  - **`stretch_mode` 枚举**（新增）：manual / fill / fill_h / fill_v / anchor
  - **`control_base` 布局 API**：`set_stretch_mode()` + `on_parent_resize(rect)` + `set_anchor()`
  - **`container` 布局传播**：`get_content_rect()` 虚方法 + `layout_children(depth)` 递归
  - **`scene` 布局触发**：`on_resize(w, h)` + `layout_all_controls()`
  - **`window_context` resize 事件**：`drain_events()` 拦截 `window_resize` → 触发布局
  - **`panel` 布局适配**：`on_parent_resize()` 覆写，通知子控件使用新内容区
  - **`split_panel` 比例模式**：`set_split_ratio(float)` / `get_split_ratio()`，resize 时自动保持比例
  - 11 项 A10 单元测试，91/91 全部通过

- **v3.5.0 (2026-06-17)**：Sidebar 侧边栏控件 + Panel 子控件管理扩展
  - **`sidebar` 控件**（新增）：现代化侧边栏，~750 行 header-only
    - 多级嵌套导航：`sidebar_section` 递归嵌套结构 + `sidebar_item` 导航项
    - Tab 栏：`sidebar_tab` 支持多页切换
    - 搜索过滤：实时子串匹配，不区分大小写
    - 双边缘拖拽：左右两侧均可调整宽度
    - 折叠为图标模式：`collapse_to_icons()` 收缩为窄条
    - 键盘导航：↑↓←→ / Enter / Escape / Home / End
    - 滚动条：内容超出时自动滚动
    - 20 色主题样式：`sidebar_style` 从 `theme_palette` 解析
  - **`panel` 扩展**：实现文档承诺但代码未实现的功能
    - 子控件管理：`add_child()` / `remove_child()` / `clear_children()` / `children()` 重写
    - 折叠功能：`set_collapsible()` / `set_collapsed()` / `toggle_collapsed()`
    - 折叠渲染：只渲染标题栏 + 折叠指示器（▶/▼），子控件事件转发
  - 新增 `control_type::sidebar` 枚举值 + 工厂注册
  - 设计文档：`docs/sidebar_dock_design.md`

- **v3.4.0 (2026-06-16)**：审查报告 P3 长期优化（6/7 项完成）
  - **P3-7 字符度量抽象层**：新增 `text_metrics.h`，消除 12 处硬编码字符宽度
  - **P3-5 子控件遍历接口**：`control_base` 新增 `children()` / `for_each_child()` / `find_child()` / `find_child_by_name()`
  - **P3-4 TAB 焦点导航**：`scene::navigate_focus()` 深度优先树顺序焦点切换 + `is_focusable()`/`set_focused()`/`is_focused()` 接口
  - **P3-2 SDL 耦合解耦**：`event_converter.h` 接口 + `sdl2_event_converter.h` 实现，核心路由不再直接访问 SDL_Event
  - **P3-3 Mock 渲染器**：`mock_renderer.h` + `mock_font.h` + `mock_texture.h`，无窗口控件单元测试
  - **P3-1 text_editor 6 项功能**：查找替换、自动缩进、括号匹配、多光标、代码片段、小地图
  - context_menu.h / text_editor.h / text_display.h / window_titlebar.cpp 全面使用 text_metrics

- **v3.3.0 (2026-06-16)**：审查修复 — P0+P1+P2 全部完成
  - **P0 阻断性修复**：
    - Phase B 崩溃保护：`theme_manager::get().init()` 显式初始化
    - Scene 5 事件类型修正：`mouse_down` → `mouse_move` + 新增 `mouse_wheel` 支持
    - `clipboard.h` Shell 注入修复：Linux `system()` → `popen()` 安全管道
    - `SDL_TEXTINPUT` 路由修复：基于 `m_focused` 直接路由到焦点窗口
  - **P1 高优先修复**：
    - `clipboard.h` Unicode 完整支持：Windows `CF_TEXT` → `CF_UNICODETEXT`（copy/paste/has_text）
    - `text_editor` 渲染顺序修正：选区背景绘制提前到文本之前
    - `font_manager` 静态析构安全：`shutdown_all()` 中显式 `clear()` + `sdl2_font_cache::clear()`
    - `set_borderless` 渲染器悬垂修复：重建前 `m_device.reset()`，重建后重新创建 device
  - **P2 改进**：
    - `image` 控件裸指针 → `std::shared_ptr<ui_texture>`（兼容旧接口）
    - `ui_device` 计数器递减回调（`sdl2_texture`/`sdl2_font` 析构回调递减计数器）
    - `rhi_ui_renderer::create_texture()` 返回 `std::unique_ptr<ui_texture>`
    - 文档-代码一致性修复（事件分发顺序、`ui_event` 签名 `win_id` 参数、`ui_backend_registry` API）

- **v3.2.0 (2026-06-14)**：多窗口系统 + 窗口主题
  - 新增 `window_id`（封装 `uid::UID`），唯一标识每个窗口
  - 新增 `window_context`：单窗口全状态容器（适配器、场景、事件队列、焦点隔离）
  - 新增 `window_manager` 全局单例：多窗口生命周期管理、单事件泵路由
  - 新增 `window_theme` + `window_theme_manager`：窗口壳主题体系（无边框、阴影、透明度、标题栏）
  - 新增 `window_titlebar`：跨平台自绘标题栏控件（拖拽、最小化/最大化/关闭）
  - 扩展 `ui_config`：8 个新字段（位置、尺寸约束、无边框、全屏、置顶、透明度、自定义标题栏）
  - 扩展 `ui_context`：9 个纯虚方法（窗口属性读写）
  - 扩展 `ui_event`：新增 `source_window_id` 字段 + 工厂方法重载
  - 实现 SDL2 后端：`sdl2_context` 完整实现窗口属性 API
  - 实现 RHI 存根：`rhi_ui_context` 窗口属性占位实现
  - `theme_manager` 集成：`set_active()` 自动选择匹配的 `window_theme`
  - `scene` 集成：`bind_window()`、`init_titlebar()`、标题栏优先渲染/事件
  - 新增 `src/UI/core/` 模块 + `mylib_ui_core` 静态库
  - 新增 `examples/test_multi_window.cpp` 多窗口演示示例
  - 构建系统：为 MSVC 添加 `/FS` 全局编译选项，修复 PDB 竞争 C1041

- **v3.1.0 (2026-06-14)**：控件体系补全（6 种新控件）
  - 新增 `checkbox`：三态复选框，主题化颜色，on_change 回调
  - 新增 `progress_bar`：确定/不确定模式，可选百分比文字
  - 新增 `slider`：水平拖拽滑块，步长对齐，on_change 回调
  - 新增 `image`：文件加载与纹理指针，4 种缩放模式（fit/fill/stretch/center）
  - 新增 `dropdown`：ComboBox 风格下拉列表，项目管理/选中回调
  - 新增 `container`：无标题栏通用容器，子控件管理，滚动裁剪
  - 6 种控件全部注册到 factory_registry，可工厂创建
  - 20/20 内置控件完整覆盖所有预定义 control_type

- **v3.0.1 (2026-06-13)**：README 全量更新
  - 补充 Scene 生命周期文档
  - 完善 control_type 枚举状态映射表（14 已实现 / 6 未实现）
  - 补全测试清单（新增 test_editor_window）
  - 同步目录结构描述（14 控件）

- **v3.0.0 (2026-06-13)**：API 一致性审查与重构
  - `text_input` 重写继承 `control_base`，`uint32_t`→`color` 颜色体系
  - `control_base` 新增 `virtual set_font()/get_font()`，消除 7 处重复
  - `panel`/`popup` 新增 `set_text()/get_text()`→`set_title()` 转发
  - `text_editor` 新增 `get_text()` 全文拼接 + `cached_text_` 缓存
  - `context_menu` 新增 `add_item(text,callback)` 重载，`add_action` 委派
  - `toolbar`/`split_panel`/`popup_button` 消除 6 处硬编码 RGB → 运行时从主题 `pal` 解析
  - 修复 `context_menu::render_scrollbar()` 中 `pal` 未声明的预存 bug
  - `test_theme.cpp` 新增 14 项 API 一致性测试（Group 10）
  - 40/40 测试全部通过

- **v3.8.0 (2026-06-27)**：阶段 E+F 完成
  - 阶段 E：Markdown 渲染器优化
    - 代码块渲染优化（`code_renderer::render_block()` 静态方法）
    - 块展开动画（淡入+上滑，ease_out_cubic 缓动）
    - 视觉效果（标题装饰线、代码块阴影、引用块左竖线）
  - 阶段 F：控件动画增强
    - button：hover 背景色过渡、按下缩放 0.97
    - checkbox：勾号旋转出现动画
    - slider：拖拽时 thumb 弹性缩放 1.2
    - progress_bar：值变化时平滑过渡
    - popup：打开遮罩淡入+scale 缩放
    - text_editor：滚动条 2s 无操作自动隐藏
  - 验收测试：新增 3 项阶段E测试，总计 22/22 通过

- **v2.3.0 (2026-06-04)**：新增 `text_editor` 控件
  - VSCode Dark+ 主题配色方案
  - C++ 语法高亮（关键字、字符串、注释、数字、预处理器指令）
  - 行号显示与光标定位
  - 滚动支持与多行文本处理

- **v2.2.0 (2026-06-04)**：完成阶段二 控件重构
  - 引入 `control_base` 统一基类
  - 完成 panel 子控件管理
  - 新增 scene 场景管理与控件注册

- **v2.1.0 (2026-06-03)**：主题系统
  - Fluent / Material 设计语言主题
  - 运行时可切换主题
  - 全局调色板管理

- **v2.0.0 (2026-06-01)**：基础 API 重构
  - 引入 `ui_renderer` 抽象接口
  - 统一的颜色、事件、样式系统

- **v1.0.0 (2026-05-06)**：初始版本
  - 基础窗口创建与事件处理
  - 简单绘图与控件支持
  - SDL2 后端实现

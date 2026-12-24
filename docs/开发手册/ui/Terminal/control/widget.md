# widget 开发手册

> 模块文件：`include/UI/Terminal/control/widget.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：终端控件统一基类 `terminal_widget`（6 个 Mixin 组合 + CRTP + `enable_shared_from_this`）与容器控件 `terminal_panel`。
> 交叉链接：[../README.md](../README.md)、[control.md](./control.md)、[mixin/mixin_entry.md](./mixin/mixin_entry.md)、[widgets.md](./widgets.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

与 Window 侧 `control_base` 架构对齐：属性、样式、布局、事件、层级、动画六个职责拆到 [mixin/](./mixin/mixin_entry.md)，基类只留渲染与树操作。分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [mixin/property_mixin.md](./mixin/property_mixin.md) | 文本 / 位置 / 状态 | `terminal_widget` 的属性来源 |
| [../../canvas.md](../../canvas.md) | 逐格绘制 | `render(canvas&)` 的绘制目标 |
| [../../theme.md](../../theme.md) | 主题 | `palette()` 优先控件覆盖，再全局主题 |

设计要点：

1. `render(canvas&)` 是纯虚函数，所有控件必须实现；`update` / `handle_key` / `handle_mouse` 有可复用的默认实现（T10A 起鼠标为统一虚入口）。
2. 所有控件共享基类自带的 `children_` 列表，叶节点与容器用同一套树接口。
3. 主题支持单控件覆盖：`set_theme_override` 存裸指针，控件渲染取 `palette()`。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/control/widget.h"
```

头文件内部相对引入：

```text
widget.h
├── ../types.h / ../canvas.h / ../theme.h / ../animation.h / ../primitives.h / ../text_utils.h
│       → include/UI/Terminal/ 下同名头文件
└── mixin/mixin_entry.h → include/UI/Terminal/control/mixin/mixin_entry.h（6 个 Mixin）
```

标准库依赖：`<string>`、`<vector>`、`<memory>`、`<functional>`。链接目标：`mylib_ui_terminal`。

## 3. 类型定义

### 3.1 class terminal_widget（私有成员）

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `palette_` | `const terminal_palette*` | `nullptr` | 主题覆盖指针，不拥有所有权 |
| `children_` | `std::vector<terminal_widget_ptr>` | 空 | 真实子控件列表 |

继承关系（与实现一致）：`property_mixin<terminal_widget>`、`style_mixin<terminal_widget>`、`layout_mixin<terminal_widget>`、`event_handler<terminal_widget>`、`hierarchy_mixin<terminal_widget>`、`animation_mixin<terminal_widget>`、`std::enable_shared_from_this<terminal_widget>`。`terminal_widget_ptr` 是 `std::shared_ptr<terminal_widget>` 别名。

### 3.2 class terminal_panel::layout_mode

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `absolute` | 子控件按自身 `bounds` 画（默认） | 自由布局 |
| `vertical` | 纵向排：x、width 取内容区，y 顺排 | 表单、列表面板 |
| `horizontal` | 横向排：y、height 取内容区，x 顺排 | 工具条面板 |

`terminal_panel` 私有字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `title_` | `std::string` | 空 | 标题，非空时画带标题边框 |
| `border_style_` | `border_style` | `rounded` | 边框风格 |
| `show_border_` | `bool` | `true` | 是否画边框 |
| `layout_` | `layout_mode` | `absolute` | 子控件布局 |

## 4. API 参考

### 4.1 terminal_widget 行为接口

```cpp
virtual ~terminal_widget() = default;
virtual void update(int delta_ms);
virtual void render(canvas& cvs) = 0;
virtual bool handle_key(int key);
virtual bool handle_mouse(const terminal_mouse_event& mouse, const rect& bounds);
void set_hovered(bool hovered) override;
bool is_hovered() const;
virtual bool is_focusable() const;
```

| 参数 | 说明 |
|---|---|
| `delta_ms` | 本帧毫秒数，默认实现推进动画补间 |
| `cvs` | 目标画布 |
| `key` | 键码，见 [../../terminal_ui.md §3.4](../../terminal_ui.md) |

`update` 默认实现即 [mixin/animation_mixin.md](./mixin/animation_mixin.md) 的补间推进；`handle_key` 默认返回 `false`；`is_focusable` 默认 `false`。

`handle_mouse` 默认实现：move 离开 `bounds` 时连带清除子树悬浮态；命中 `bounds` 时置自身悬浮态并先清子树悬浮态，再按每个子控件自身 `get_bounds()`（绝对坐标，与 `render` 同系）逆序分发给可见子控件，任一子控件消费即停，不再分发给其余子控件；move 命中即消费，其余事件由自身或子控件的返回值决定。

### 4.2 terminal_widget 树操作

```cpp
std::vector<terminal_widget_ptr>& children() override;
const std::vector<terminal_widget_ptr>& children() const override;
void add_child(const terminal_widget_ptr& child);
terminal_widget* find_by_name(const std::string& name) const;
void for_each(const std::function<void(terminal_widget&)>& fn);
terminal_widget* focused_widget();
void collect_focusable(std::vector<terminal_widget*>& out);
```

| 参数 | 说明 |
|---|---|
| `child` | 子控件共享指针，空指针忽略 |
| `name` | 控件名（[mixin/property_mixin.md](./mixin/property_mixin.md) 的 `name_`） |
| `fn` | 遍历回调，空函数对象跳过自身但仍遍历子树 |
| `out` | 可聚焦控件输出向量（深度优先顺序） |

| 返回值 | 含义 |
|---|---|
| `find_by_name` | 命中的控件（含自身），未命中返回 `nullptr` |
| `focused_widget` | 子树中第一个 `is_focused()` 的控件，无则 `nullptr` |

处理流程（`find_by_name`，与实现一致）：先比自身 `get_name()`，命中返回 `this`（const 方法内 `const_cast`）；否则深度优先遍历 `children()` 逐个递归。

### 4.3 terminal_widget 主题

```cpp
void set_theme_override(const terminal_palette* p);
const terminal_palette& palette() const;
```

| 返回值 | 含义 |
|---|---|
| `palette()` | `palette_` 非空时返回其指向的调色板，否则 `terminal_theme_manager::instance().palette()` |

### 4.4 terminal_panel

```cpp
terminal_panel() = default;
explicit terminal_panel(const rect& r);

void set_title(const std::string& t);
const std::string& title() const;
void set_border_style(border_style b);
border_style get_border_style() const;
void set_show_border(bool b);
bool show_border() const;
void set_layout(layout_mode m);
layout_mode layout() const;
rect content_rect() const;
void update(int delta_ms) override;
void render(canvas& cvs) override;
```

| 参数 | 说明 |
|---|---|
| `r` | 初始 `bounds` |
| `t` | 标题，同时写入 `text_`（`set_text`） |
| `b` | 边框风格 / 是否画边框 |
| `m` | 子控件布局模式 |

`content_rect()`：未画边框（或风格为 `none`）时返回 `get_bounds()`；否则四边各内缩 1，宽高取 `max(0, 原值 - 2)`（与实现一致）。

处理流程（`render`，与实现一致）：

1. `!is_visible()` 或 `bounds` 为空直接返回。
2. 有边框：标题非空走 `primitives::draw_titled_border`（边框色 `pal.border`、边框背景 `pal.bg`、标题色 `pal.title`），否则 `canvas::draw_border`。
3. `vertical` / `horizontal` 走线性布局渲染子控件；`absolute` 直接按子控件自身 `bounds` 渲染。

线性布局规则（与实现一致）：竖排时子控件 `x = content.x`、`width = content.width`、`height <= 0` 补 1、`y` 从 `content.y` 起按高度顺排；横排对称。分配结果经 `set_bounds` 写回子控件。

## 5. 行为详解

| 场景 | 行为 | 依据 |
|---|---|---|
| 任意控件调用 `children()` | 返回基类 `children_`，可增删 | 覆写了 `hierarchy_mixin` 的静态空表 |
| `find_by_name` 在 const 对象上 | 返回非 const 指针 | 实现内 `const_cast`（与实现一致） |
| `set_theme_override` 传入栈上对象 | 控件持有悬垂风险 | 存裸指针，无所有权 |
| 面板线性布局 | 每帧按顺序重算并覆盖子控件 `bounds` | `render_linear_layout` 内 `set_bounds` |
| 子控件超出内容区 | 不裁剪，照常画到画布 | 无裁剪逻辑（与实现一致） |
| `add_child(nullptr)` | 忽略 | 判空 |

> ⚠️ `set_theme_override` 只保存指针。调色板必须是静态对象或生命周期覆盖所有渲染帧的成员，栈上临时对象会在函数返回后悬垂。

> ⚠️ 线性布局会覆盖子控件位置。`layout` 为 `vertical` / `horizontal` 时不要依赖手写的 `set_position` 结果，布局以渲染时分配的为准。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/control/widget.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    auto panel = std::make_shared<terminal_panel>(rect{0, 0, 20, 6});
    panel->set_title("demo");
    panel->set_layout(terminal_panel::layout_mode::vertical);

    auto child = std::make_shared<terminal_panel>(rect{0, 0, 0, 2});
    child->set_show_border(false);
    panel->add_child(child);

    std::cout << panel->children().size() << "\n";
    std::cout << (panel->find_by_name("x") == nullptr) << "\n";

    canvas cvs(20, 6);
    cvs.clear();
    panel->render(cvs);
    std::cout << (panel->content_rect().width == 18) << "\n";
    std::cout << child->get_y() << "\n";   // 线性布局从 content.y=1 开始
    return 0;
}
```

预期输出：

```text
1
1
1
1
```

## 8. 常见问题

**控件要不要用 `shared_ptr` 创建？** 树接口按 `terminal_widget_ptr` 传递，`enable_shared_from_this` 也要求共享所有权。直接栈上构造只能当独立控件用，不能挂进容器树。

**`update` 为什么要调基类？** 基类负责推进注册的补间（[mixin/animation_mixin.md](./mixin/animation_mixin.md)）。漏调会让按钮按下、勾选这类动画停住。

**面板标题会翻译吗？** 会。`draw_titled_border` 内部对标题调 `tr()`（[../../primitives.md §4.5](../../primitives.md)）。
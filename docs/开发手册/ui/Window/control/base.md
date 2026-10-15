# base 开发手册

> 模块文件：`include/UI/Window/control/base.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件基类 `control_base`，用 Mixin 组合方式提供属性、样式、布局、事件、层级与动画六类能力。
> 交叉链接：[README.md](../README.md)、[model.md](./model.md)、[mixin/mixin_entry.md](./mixin/mixin_entry.md)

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

`control_base` 是全部内置控件的根。它本身只定义类型信息、渲染、事件入口与树遍历，其余能力由六个 Mixin 提供：

| Mixin | 提供的能力 | 手册 |
|---|---|---|
| `property_mixin<control_base>` | 文本、名称、位置、尺寸、状态 | [mixin/property_mixin.md](./mixin/property_mixin.md) |
| `style_mixin<control_base>` | 颜色、边框、主题回填 | [mixin/style_mixin.md](./mixin/style_mixin.md) |
| `layout_mixin<control_base>` | 拉伸模式、锚点、父容器适配 | [mixin/layout_mixin.md](./mixin/layout_mixin.md) |
| `event_handler<control_base>` | 鼠标/键盘/文本事件回调 | [mixin/event_handler.md](./mixin/event_handler.md) |
| `hierarchy_mixin<control_base>` | 子控件列表管理 | [mixin/hierarchy_mixin.md](./mixin/hierarchy_mixin.md) |
| `animation_mixin<control_base>` | 动画按需创建与推进 | [mixin/animation_mixin.md](./mixin/animation_mixin.md) |

设计要点：

1. 派生类必须实现 `get_type()` 与 `render()`，其余虚函数按需重写。
2. 焦点与字体在基类是空实现，可聚焦控件（按钮、输入框等）自行重写三个焦点接口。
3. 事件入口 `handle_event` 统一做启用/可见门槛，再按事件类型分发到 `event_handler` 的各回调。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/base.h"
```

头文件内部相对引入：

```text
base.h
├── ../core/ui_types.h（control_type、control_state、rect、color）
├── ../core/ui_event.h（ui_event）
├── ../core/ui_renderer.h（ui_renderer）
├── ../core/animation.h（动画）
├── mixin/mixin_entry.h（六个 Mixin 的聚合入口）
├── ../../../message/print.hpp（日志）
└── <functional>、<memory>、<string>、<vector>
```

链接目标：无独立编译单元，全部内联。

## 3. 类型定义

### 3.1 class control_base（抽象类）

| 成员 | 类型 | 说明 |
|---|---|---|
| `bounds_`、`enabled_`、`visible_` 等 | 来自 `property_mixin` | 位置、尺寸、状态 |
| `children()` | 来自 `hierarchy_mixin` | 子控件列表 |

`control_type`、`control_state` 的取值见 [../core/ui_types.md](../core/ui_types.md)。

## 4. API 参考

### 4.1 必须实现的纯虚接口

```cpp
virtual control_type get_type() const = 0;
virtual void render(ui_renderer* renderer) = 0;
```

### 4.2 帧更新与事件入口

```cpp
virtual void update(float delta_time);          // 转发 update_animation(delta_time)
virtual bool handle_event(ui_event& e);
```

`handle_event` 流程（与实现一致）：① `enabled_` 或 `visible_` 为假返回 `false`；② 按 `e.type` 分发：`mouse_button_down` → `on_mouse_down`，`mouse_button_up` → `on_mouse_up`，`mouse_motion` → `on_mouse_move`，`key_down` → `on_key_down`，`key_up` → `on_key_up`，`text_input` → `on_text_input`；③ 其他事件类型返回 `false`。

| 参数 | 类型 | 说明 |
|---|---|---|
| `e` | `ui_event&` | 事件对象，回调可修改 |
| 返回 | `bool` | `true` 表示已消费 |

### 4.3 布局适配

```cpp
virtual void on_parent_resize(const rect& available);
```

转发 `layout_mixin::on_parent_resize(bounds_, available)`，按拉伸模式调整自身 bounds。`stretch_mode` 各取值见 [mixin/layout_mixin.md](./mixin/layout_mixin.md)。

### 4.4 焦点与字体（基类空实现）

```cpp
virtual bool is_focusable() const;   // 默认 false
virtual void set_focused(bool focused);   // 默认无操作
virtual bool is_focused() const;     // 默认 false
virtual void set_font(ui_font* font);     // 默认无操作
virtual ui_font* get_font() const;   // 默认 nullptr
```

### 4.5 子控件遍历

```cpp
virtual void for_each_child(std::function<void(control_base*, int depth)> callback, int depth = 0);
virtual control_base* find_child(std::function<bool(control_base*)> predicate);
virtual control_base* find_child_by_name(const std::string& name);
```

| 方法 | 行为（与实现一致） |
|---|---|
| `for_each_child` | 先序深度优先：对每个非空子控件调 `callback(child, depth)`，再递归 `depth + 1` |
| `find_child` | 先对自身测试 `predicate`，命中返回 `this`；否则深度优先查子树，返回首个命中 |
| `find_child_by_name` | 等价 `find_child`，谓词为 `c->get_name() == name` |

## 5. 行为详解

- 事件入口的门槛是"启用且可见"。隐藏或禁用的控件连 `on_mouse_*` 都不会触发，`model::handle_event` 也有同样的门槛（见 [model.md](./model.md)）。
- `update` 只驱动动画，控件的逐帧逻辑要重写 `update` 并自行调用基类实现。

> ⚠️ 头文件注释写 `for_each_child` 的"callback 返回 true 继续、false 中断"，但实现里回调签名是 `void(control_base*, int)`，无法中断遍历。以实现为准：想中断就用 `find_child`。

> ⚠️ `find_child` 的谓词会先作用于 `this`。只在子控件中查找时，谓词要显式排除自身，例如 `[](control_base* c){ return c != this && ...; }`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/base.h"

using namespace ui;
using namespace ui::control;

class my_box : public control_base {
public:
    control_type get_type() const override { return control_type::custom; }
    void render(ui_renderer* r) override {
        if (r && visible_) r->draw_rect(bounds_, background_color());
    }
    bool is_focusable() const override { return true; }
};

int main() {
    my_box box;
    box.set_position(10, 10);
    box.set_size(120, 40);

    // 自身不匹配（名字为空），返回 nullptr
    auto* found = box.find_child_by_name("ghost");
    return found == nullptr ? 0 : 1;
}
```

预期输出：程序返回 0（无控制台输出）。

> 示例未编译运行。`background_color()` 等样式接口见 [mixin/style_mixin.md](./mixin/style_mixin.md)。

## 8. 常见问题

**重写 `handle_event` 还是重写 `on_mouse_down`？** 只关心具体事件就重写 `on_mouse_down` 等回调，基类的启用/可见门槛和分发仍然生效；只有需要完全自定义事件路由时才重写 `handle_event`。

**`get_font()` 返回 `nullptr` 正常吗？** 正常。基类不持有字体，需要字体的控件要么重写 `get_font()`（如 [../window_titlebar.md](../window_titlebar.md) 取 `font_manager` 默认字体），要么在渲染时自行解析。

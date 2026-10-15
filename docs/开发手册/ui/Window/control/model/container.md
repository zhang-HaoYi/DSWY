# container 开发手册

> 模块文件：`include/UI/Window/control/model/container.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：通用子控件容器，无标题栏，支持子控件管理、滚动偏移与内容区布局传播。
> 交叉链接：[README.md](../../README.md)、[panel.md](./panel.md)、[../base.md](../base.md)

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

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [panel.md](./panel.md) | 带标题栏的容器 | 多了标题、折叠与内容区偏移 |
| [layout.md](./layout.md) | 布局计算 | 与容器正交，可配合使用 |

设计要点：两套子控件列表分工明确：`children_` 是裸指针用于渲染与布局，`child_models_` 持有 model 所有权保证生命周期。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/container.h"
```

内部引入：`../base.h`、`layout.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`<vector>`、`<algorithm>`、`<memory>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct container_style : public style

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `fill_color` | `color` | `transparent` | 填充色，默认取 `theme.palette.surface`（`apply_container_theme`） |

## 4. API 参考

```cpp
void add_child(control_base* child);
void adopt_child_model(std::unique_ptr<model> child_model);
void remove_child(control_base* child);
void clear_children();
const std::vector<control_base*>& children() const override;
std::vector<control_base*>& children() override;
size_t child_count() const;
void set_scroll_offset(int x, int y);   int scroll_x() const;  int scroll_y() const;
void set_scrollable(bool);              bool is_scrollable() const;
void set_style(const container_style&); container_style& get_style();
void set_background_color / set_border_color / set_border_width(...);
void to_child(control_base* child, int* x, int* y) const;
virtual rect get_content_rect() const;
void layout_children(int depth = 0);
void render(ui_renderer*) override;
bool on_mouse_down / on_mouse_up / on_mouse_move / on_mouse_enter / on_mouse_leave(...) override;
static control_base* create();
```

| 方法 | 行为（与实现一致） |
|---|---|
| `add_child` | 空指针忽略；加入 `children_`，不接管所有权 |
| `adopt_child_model` | model 非空且内含控件时加入 `child_models_`，由容器析构释放 |
| `set_scroll_offset` | 保存偏移后 `clamp_scroll()` 夹取到合法范围 |
| `get_content_rect` | 默认返回 `bounds_`，子类（如 panel）可扣除标题栏 |
| `layout_children` | 对每个子控件调 `on_parent_resize(content)`，子控件是 `container` 时递归（深度 > 32 停止） |

## 5. 行为详解

- 滚动默认关闭（`scrollable_ = false`）。滚动偏移只影响渲染与命中坐标的换算（`to_child`）。
- 事件由场景分发到容器后，容器再按内部逻辑转发给子控件；只遍历子控件的代码用 `children()`。

> ⚠️ `add_child` 不持有裸指针的所有权，源码注释明确 `set_parent` 尚未实现。要让容器管理生命周期，用 `adopt_child_model` 传入 `std::unique_ptr<model>`，或自己保证控件比容器活得久。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/container.h"
#include "UI/Window/control/model/label.h"

using namespace ui;
using namespace ui::control;

int main() {
    container box;
    box.set_bounds(rect(0, 0, 320, 240));
    box.set_scrollable(true);

    // model 版本：所有权交给容器
    auto m = std::make_unique<model>();
    m->load(label::get_static_type());
    m->get<label>()->set_text("child");
    box.adopt_child_model(std::move(m));

    box.set_scroll_offset(0, 10000);   // 会被 clamp
    box.layout_children();
    return box.child_count() == 1 ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。`clamp_scroll` 的合法范围以内容尺寸为准。

## 8. 常见问题

**`children()` 里为什么看不到 `adopt_child_model` 的控件？** `child_models_` 里的 model 只有在渲染/遍历路径把内部控件挂进 `children_` 后才可见；两套列表的职责见上文。用 `adopt_child_model` 时通常同时 `add_child` 内部控件指针。

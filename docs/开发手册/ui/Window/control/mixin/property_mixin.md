# property_mixin 开发手册

> 模块文件：`include/UI/Window/control/mixin/property_mixin.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：控件基础属性，管理文本、名称、位置、尺寸、可见性、启用状态与控件状态。
> 交叉链接：[README.md](../../README.md)、[mixin_entry.md](./mixin_entry.md)、[../base.md](../base.md)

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

| Mixin | 分工 | 与本模块的关系 |
|---|---|---|
| [style_mixin.md](./style_mixin.md) | 颜色与边框 | 与本模块同为控件静态属性 |
| [layout_mixin.md](./layout_mixin.md) | 拉伸与锚点 | 读写本模块的 `bounds_` |
| [event_handler.md](./event_handler.md) | 事件与命中 | 用本模块的 `bounds_` 做命中检测 |

设计要点：CRTP 模板（`template<typename Derived>`），派生类通过 `derived()` 取自身指针；全部属性带默认值，构造后即可用。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/mixin/property_mixin.h"
```

内部引入 `core/ui_types.h`（`rect`、`control_state`）、`utils/geometry.h`、`<string>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 template<typename Derived> class property_mixin

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `text_` | `std::string` | 空 | 文本内容 |
| `name_` | `std::string` | 空 | 控件名称（查找用） |
| `bounds_` | `rect` | 全 0 | 位置与尺寸 |
| `visible_` | `bool` | `true` | 可见性 |
| `enabled_` | `bool` | `true` | 启用状态 |
| `state_` | `control_state` | `normal` | 控件状态 |

## 4. API 参考

```cpp
virtual void set_text(const std::string& text);
virtual const std::string& get_text() const;
virtual void set_name(const std::string& name);
virtual const std::string& get_name() const;
virtual void set_position(int x, int y);
virtual int get_x() const;  virtual int get_y() const;
virtual void set_size(int w, int h);
virtual int get_width() const;  virtual int get_height() const;
virtual void set_bounds(const rect& r);
virtual rect get_bounds() const;
virtual void set_visible(bool visible);  virtual bool is_visible() const;
virtual void set_enabled(bool enabled);  virtual bool is_enabled() const;
virtual control_state get_state() const;
virtual void set_state(control_state s);
```

| 方法 | 返回 | 说明 |
|---|---|---|
| `set_position` / `set_size` | 无 | 把位置、尺寸写入 `bounds_`，`get_x()` 等读取同一字段 |
| `set_bounds` / `get_bounds` | `rect` | 一次性设置/读取整个矩形 |
| `set_state` | 无 | 只写 `state_`，不联动 `visible_`/`enabled_`（联动逻辑在 [model.md](../model.md) 的 `set_state`） |

## 5. 行为详解

- 默认可见且启用，`control_base::handle_event` 的门槛就来自这两个标志（见 [../base.md](../base.md)）。
- 本 Mixin 的 `set_state` 不做状态联动。`hidden` 只改状态值，控件照样渲染；要真正隐藏走 `set_visible(false)` 或 `model::set_state`。

> ⚠️ `set_state(control_state::hidden)` 不等于隐藏。`scene::render` 跳过的是 `control_state::hidden`，但 `model::render` 还额外跳过 `disabled`，两处口径不同，见 [../scene.md](../../scene.md)。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/mixin/property_mixin.h"

using namespace ui;
using namespace ui::control::mixin;

struct props : property_mixin<props> {};

int main() {
    props p;
    p.set_text("hello");
    p.set_bounds(rect(10, 20, 100, 30));
    return (p.get_x() == 10 && p.get_width() == 100 && p.is_visible()) ? 0 : 1;
}
```

预期输出：程序返回 0。

> 示例未编译运行。

## 8. 常见问题

**`set_text` 对所有控件都有效吗？** 基类实现只保存字符串。控件要在文本变化时重排或重绘（如 [../model/label.md](../model/label.md)），需要自己重写 `set_text`。

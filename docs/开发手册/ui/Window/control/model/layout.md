# layout 开发手册

> 模块文件：`include/UI/Window/control/model/layout.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：布局计算工具集（margin/spacing 与水平、垂直、网格、边界、锚点五种布局器），输出各子项的 rect。
> 交叉链接：[README.md](../../README.md)、[container.md](./container.md)、[dock_layout.md](./dock_layout.md)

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

本文件在命名空间 `ui::layout`，与控件正交：布局器只做矩形计算，把结果通过回调交给调用方摆放控件。五种布局器都继承 `layout_base`。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/layout.h"
```

内部引入：`core/ui_types.h`、`core/ui_renderer.h`、`<vector>`、`<functional>`、`<array>`、`<unordered_map>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct layout_margin

| 字段 | 类型 | 默认值 |
|---|---|---|
| `left` / `top` / `right` / `bottom` | `int` | `0` |

构造：`layout_margin()`、`layout_margin(int all)`、`layout_margin(int h, int v)`（left/right=h，top/bottom=v）、`layout_margin(int l, int t, int r, int b)`。

### 3.2 struct layout_spacing

| 字段 | 默认值 |
|---|---|
| `horizontal` | `4` |
| `vertical` | `4` |

### 3.3 enum class border_layout::region

| 枚举值 | 序号 | 含义 |
|---|---|---|
| `center` | 0 | 中央 |
| `top` / `bottom` / `left` / `right` | 1 / 2 / 3 / 4 | 四边 |

### 3.4 enum class anchor_layout::anchor（位标志）

| 标志 | 值 | 含义 |
|---|---|---|
| `none` | 0 | 无锚定 |
| `left` / `top` / `right` / `bottom` | 1 / 2 / 4 / 8 | 单边锚定 |
| `fill_horizontal` | `left \| right` | 水平铺满 |
| `fill_vertical` | `top \| bottom` | 垂直铺满 |
| `fill` | `fill_horizontal \| fill_vertical` | 四向铺满 |
| `center_horizontal` / `center_vertical` | 0 | 居中（不置位） |

## 4. API 参考

### 4.1 layout_base（抽象基类）

```cpp
virtual void apply(rect& bounds) = 0;
virtual void reset() = 0;
void set_margin(const layout_margin& m);
void set_spacing(const layout_spacing& s);
```

### 4.2 horizontal_layout

```cpp
void add_item(int width, std::function<void(const rect&)> callback = nullptr);
void apply(rect& bounds) override;  void reset() override;
const std::vector<rect> get_item_bounds() const;
void for_each_item(std::function<void(int index, const rect& bounds)> callback) const;
```

### 4.3 vertical_layout

```cpp
void add_item(int height, std::function<void(const rect&)> callback = nullptr);
void add_stretch();
void apply(rect& bounds) override;  void reset() override;
const std::vector<rect> get_item_bounds() const;
void for_each_item(std::function<void(int index, const rect& bounds)> callback) const;
```

`add_stretch` 增加一个弹性占位项，吸收剩余高度。

### 4.4 grid_layout

```cpp
grid_layout(int cols, int rows);
void set_cell_size(int width, int height);
void apply(rect& bounds) override;  void reset() override;
rect get_cell(int col, int row) const;
const std::vector<rect>& get_cells() const;
void for_each_cell(std::function<void(int col, int row, const rect& bounds)> callback) const;
```

### 4.5 border_layout

```cpp
void set_region(region r, int size);
void apply(rect& bounds) override;  void reset() override;
rect get_region_bounds(region r) const;
```

### 4.6 anchor_layout

```cpp
void set_anchor(int flags);  void set_offset(const layout_margin& offset);
void set_preferred_size(const size& s);
void apply(rect& bounds) override;  void reset() override;
rect get_result() const;
rect calculate(const rect& container, const size& preferred_size) const;
```

## 5. 行为详解

- `apply(rect& bounds)` 就地把可用区域分给各子项，`get_item_bounds()` / `get_cell()` / `get_region_bounds()` / `get_result()` 读取结果；`reset()` 清空累计状态，布局器可复用。
- `horizontal_layout::apply` 与 `vertical_layout::apply` 按 margin、spacing 顺序排布；垂直版还处理 `add_stretch` 的弹性分配。
- `anchor_layout::calculate` 按锚点位标志与 preferred_size 计算结果矩形，`apply` 只是把结果写入 `result_`。

> ⚠️ `anchor_layout::anchor` 的 `center_horizontal` / `center_vertical` 值都是 0，居中等于不设置任何锚点位。代码里写 `center_horizontal | top` 等价于 `top`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/layout.h"
#include <iostream>

using namespace ui;
using namespace ui::layout;

int main() {
    horizontal_layout h;
    h.set_margin(layout_margin(8));
    h.set_spacing(layout_spacing{10, 10});
    h.add_item(100);
    h.add_item(150);

    rect area(0, 0, 400, 30);
    h.apply(area);
    std::cout << h.get_item_bounds().size() << "\n";  // 2
    return 0;
}
```

预期输出：

```text
2
```

> 示例未编译运行。

## 8. 常见问题

**这是控件吗？** 不是，`ui::layout` 里都是纯计算类。要把布局结果落到控件上，在 `add_item` 的回调里调 `set_position` / `set_size`。

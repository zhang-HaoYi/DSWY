# types 开发手册

> 模块文件：`include/UI/Terminal/types.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：定义终端 UI 的基础几何类型（`point` / `size` / `rect`）、单元格样式标志与绘制枚举。
> 交叉链接：[README.md](README.md)、[text_utils.md](./text_utils.md)、[color.md](./color.md)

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

本模块只包含无行为的值类型与枚举，被 `canvas.h`、`primitives.h`、`control/` 下全部控件直接引用。与相邻模块的分工：

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [text_utils.md](./text_utils.md) | UTF-8 解码、显示宽度、截断 | 文本尺寸计算结果填入 `size` / `rect` |
| [color.md](./color.md) | 颜色模型与 ANSI 转义 | 与 `cell_flags` 一起构成单元格样式 |
| [canvas.md](./canvas.md) | 逐格绘制与差异渲染 | 所有绘制函数以 `rect` / `point` 为坐标参数 |

设计要点：

1. 全部类型为字面类型，构造函数与方法均标注 `constexpr`，可在编译期构造坐标与矩形。
2. `rect` 的包含判断用半开区间，与终端单元格计数方式一致。
3. 样式标志 `cell_flags` 用位组合表达，提供 `|` / `&` / `~` 与 `has_flag`。

## 2. 引入方式与依赖

```cpp
#include "UI/Terminal/types.h"
```

头文件内部无相对引入，仅依赖标准库：

| 头文件 | 用途 |
|---|---|
| `<cstdint>` | `uint8_t`（`cell_flags` 底层类型） |
| `<algorithm>` | `std::max` / `std::min`（`rect::intersected`） |

链接目标：无。本头文件属于 `mylib_UI`（INTERFACE）覆盖范围，不需要额外编译单元。CMake 在 Windows 下统一定义 `NOMINMAX`，源码中 `(std::max)` 这类带括号写法也是为了避开 `max` / `min` 宏（与实现一致）。

## 3. 类型定义

### 3.1 struct point

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `x` | `int` | `0` | 横坐标（列） |
| `y` | `int` | `0` | 纵坐标（行） |

构造：`constexpr point()`、`constexpr point(int x, int y)`。

### 3.2 struct size

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `width` | `int` | `0` | 宽（列数） |
| `height` | `int` | `0` | 高（行数） |

构造：`constexpr size()`、`constexpr size(int w, int h)`。

### 3.3 struct rect

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `x` | `int` | `0` | 左上角横坐标 |
| `y` | `int` | `0` | 左上角纵坐标 |
| `width` | `int` | `0` | 宽（列数） |
| `height` | `int` | `0` | 高（行数） |

构造：`constexpr rect()`、`constexpr rect(int x, int y, int w, int h)`、`constexpr rect(const point& pos, const terminal::size& sz)`。

### 3.4 enum class cell_flags : uint8_t

| 枚举值 | 数值 | 含义 | 典型触发场景 |
|---|---|---|---|
| `none` | `0` | 无样式 | 默认单元格 |
| `bold` | `1 << 0` | 粗体 | 标题、选中项 |
| `dim` | `1 << 1` | 暗淡 | 次要信息、禁用项 |
| `italic` | `1 << 2` | 斜体 | 强调文本 |
| `underline` | `1 << 3` | 下划线 | 链接、焦点项 |
| `blink` | `1 << 4` | 闪烁 | 光标、告警 |
| `reverse` | `1 << 5` | 反色 | 高亮选中行 |
| `hidden` | `1 << 6` | 隐藏 | 密文占位 |
| `strikethrough` | `1 << 7` | 删除线 | 已删除内容 |

### 3.5 其他枚举

| 枚举 | 取值 | 含义 |
|---|---|---|
| `horizontal_align` | `left` / `center` / `right` | 水平对齐 |
| `vertical_align` | `top` / `center` / `bottom` | 垂直对齐 |
| `border_style` | `none` / `single` / `double_line` / `rounded` / `thick` / `ascii` | 边框风格（无 / 单线 / 双线 / 圆角 / 粗线 / ASCII） |
| `direction` | `horizontal` / `vertical` | 线条方向 |
| `fill_mode` | `outline` / `filled` | 矩形绘制模式（轮廓 / 填充） |

## 4. API 参考

### 4.1 point 运算

```cpp
constexpr point operator+(const point& other) const;
constexpr point operator-(const point& other) const;
constexpr point& operator+=(const point& other);
constexpr point& operator-=(const point& other);
constexpr bool operator==(const point& other) const;
constexpr bool operator!=(const point& other) const;
```

| 参数 | 说明 |
|---|---|
| `other` | 参与运算的另一个坐标点 |

逐分量加减，返回新点或修改后的自身；`==` 要求 `x`、`y` 同时相等（与实现一致）。

### 4.2 size 查询

```cpp
constexpr bool is_empty() const;   // width <= 0 || height <= 0
constexpr int area() const;        // width * height
```

| 返回值 | 含义 |
|---|---|
| `is_empty()` 为 `true` | 宽或高非正，无法容纳单元格 |
| `area()` | 单元格总数，非正尺寸时可能为 0 或负数 |

### 4.3 rect 几何方法

```cpp
constexpr point position() const;                 // point{x, y}
constexpr terminal::size dimensions() const;      // size{width, height}
constexpr int left() const;                       // x
constexpr int top() const;                        // y
constexpr int right() const;                      // x + width - 1
constexpr int bottom() const;                     // y + height - 1
constexpr bool is_empty() const;                  // width <= 0 || height <= 0
constexpr bool contains(const point& p) const;
constexpr bool contains(int px, int py) const;
constexpr bool intersects(const rect& other) const;
constexpr rect intersected(const rect& other) const;
constexpr rect translated(int dx, int dy) const;
constexpr rect operator+(const point& offset) const;
constexpr bool operator==(const rect& other) const;
constexpr bool operator!=(const rect& other) const;
```

| 参数 | 说明 |
|---|---|
| `p` / `px, py` | 待判断的坐标点 |
| `other` | 参与相交、相等判断的另一个矩形 |
| `dx, dy` | 平移偏移量 |
| `offset` | 平移偏移点（等价于 `translated(offset.x, offset.y)`） |

| 返回值 | 含义 |
|---|---|
| `contains` | 点落在 `[x, x+width) × [y, y+height)` 内 |
| `intersects` | 两矩形有公共单元格 |
| `intersected` | 公共区域矩形；无公共区域返回空 `rect{}` |
| `translated` | 平移后的矩形副本，尺寸不变 |

### 4.4 cell_flags 自由函数

```cpp
constexpr cell_flags operator|(cell_flags a, cell_flags b);
constexpr cell_flags operator&(cell_flags a, cell_flags b);
constexpr cell_flags operator~(cell_flags a);
constexpr bool has_flag(cell_flags flags, cell_flags flag);
```

| 参数 | 说明 |
|---|---|
| `a` / `b` | 参与位运算的标志 |
| `flags` | 已组合的标志集合 |
| `flag` | 要检测的单个标志位 |

`has_flag` 返回 `(flags & flag) != 0`（与实现一致）。

## 5. 行为详解

### 5.1 边界行为

| 场景 | 行为 | 依据 |
|---|---|---|
| `rect{0,0,10,4}.right()` | `9` | 返回最后有效列，不是开区间边界 |
| `rect{0,0,10,4}.bottom()` | `3` | 返回最后有效行 |
| `contains(point{10,0})`（`width=10`） | `false` | 半开区间，右边界不含 |
| 两矩形仅贴边（`other.x == x + width`） | `intersects` 为 `false` | 贴边无公共单元格 |
| `intersected` 无公共区域 | 返回 `rect{0,0,0,0}` | 与实现一致 |
| `is_empty` 遇到负宽高 | `true` | 判定条件为 `width <= 0 \|\| height <= 0` |

> ⚠️ `right()` / `bottom()` 返回的是最后一个有效坐标。遍历矩形内全部单元格时按 `<= right()` 写循环，按 `x + width` 写会多算一列。

```cpp
for (int row = r.top(); row <= r.bottom(); ++row)
    for (int col = r.left(); col <= r.right(); ++col)
        cvs.set_char(col, row, '.');
```

### 5.2 标志位语义

| 失败点 | 行为 |
|---|---|
| 对 `cell_flags` 直接比较大小 | 无定义语义，位标志只支持位运算与 `has_flag` |
| `has_flag(flags, a \| b)` 传入多个标志 | 只要其中任一位为 1 即返回 `true`，不表示"全部命中" |

需要同时判断多个标志时逐个调用 `has_flag`。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Terminal/types.h"
#include <iostream>

using namespace ui::terminal;

int main() {
    rect a{0, 0, 10, 4};
    rect b{8, 2, 6, 4};

    std::cout << a.right() << "," << a.bottom() << "\n";
    std::cout << a.intersects(b) << "\n";

    rect c = a.intersected(b);
    std::cout << c.x << "," << c.y << "," << c.width << "," << c.height << "\n";

    auto flags = cell_flags::bold | cell_flags::underline;
    std::cout << has_flag(flags, cell_flags::underline) << "\n";
    std::cout << a.contains(10, 0) << "\n";
    return 0;
}
```

预期输出：

```text
9,3
1
8,2,2,2
1
0
```

## 8. 常见问题

**`rect::right()` 和 `x + width` 该用哪个？** `right()` 是最后一列坐标（含），`x + width` 是开区间边界，两者差 1。画边框、遍历单元格用 `right()`；与外部坐标做区间比较时用 `contains()` / `intersects()`，避免手写边界。

**`cell_flags` 能用 `==` 判断是否包含某个样式吗？** 不能。`flags == cell_flags::bold` 只在集合恰好等于 `bold` 时成立，组合标志下会误判，统一用 `has_flag(flags, cell_flags::bold)`。

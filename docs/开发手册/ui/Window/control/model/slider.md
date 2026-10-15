# slider 开发手册

> 模块文件：`include/UI/Window/control/model/slider.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：水平滑块控件，支持值域、步长对齐、拖拽交互与 `on_change` 回调。
> 交叉链接：[README.md](../../README.md)、[progress_bar.md](./progress_bar.md)、[../base.md](../base.md)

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
| [progress_bar.md](./progress_bar.md) | 只读进度 | 同为值域控件，滑块可交互 |

设计要点：值域整数 + 步长；鼠标按下/拖动/抬起全流程驱动，值变化触发 `on_change`。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/slider.h"
```

内部引入：`../base.h`、`layout.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`<functional>`、`<string>`、`<algorithm>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct slider_style : public style

| 字段 | 类型 | 默认值 | 主题回填（`apply_slider_theme`） |
|---|---|---|---|
| `track_color` | `color` | `transparent` | `surface_variant` |
| `active_color` | `color` | `transparent` | `primary` |
| `thumb_color` | `color` | `transparent` | `primary` |
| `thumb_border` | `color` | `transparent` | `outline` |
| `hover_active_color` | `color` | `transparent` | `primary_container` |
| `track_height` | `int` | `4` | 轨道高度 |
| `thumb_radius` | `int` | `8` | 滑块半径 |
| `thumb_hover_scale` | `int` | `12` | hover 半径 |

### 3.2 回调

`change_handler = std::function<void(int value)>`。

## 4. API 参考

```cpp
void set_range(int min_val, int max_val);   int get_min() const;  int get_max() const;
void set_value(int val);                    int value() const;
void set_step(int step);                    int step() const;
float normalized_value() const;
void on_change(change_handler handler);
void set_style(const slider_style&);        slider_style& get_style();
void render(ui_renderer*) override;
bool on_mouse_down / on_mouse_up / on_mouse_move / on_mouse_enter / on_mouse_leave(...) override;
static control_base* create();
```

`set_step` 用 `std::max(1, step)` 保证步长至少为 1。`normalized_value()` 返回 0.0 到 1.0 的当前比例。

## 5. 行为详解

位置到值的映射（`update_value_from_pos`，与实现一致）：① 可用轨道宽 = `bounds_.width - thumb_radius*2 - 4`，小于 2 时不动；② 轨道起点 = `bounds_.x + thumb_radius + 2`；③ 比例夹到 0..1，线性映射到 `[min_, max_]`；④ `step_ > 1` 时按步长四舍五入对齐；⑤ 夹取后 `set_value`。

事件：`on_mouse_down` 进入拖拽并立即按点击位置更新值；`on_mouse_move` 拖拽中持续更新；`on_mouse_up` 结束拖拽；`on_mouse_enter` / `on_mouse_leave` 切换 hover 动画（`thumb_scale_`）。

> ⚠️ 步长对齐发生在映射后，`min_` 不一定落在步长网格上。需要严格网格时把 `min_` 设为步长的倍数。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/slider.h"
#include <iostream>

using namespace ui;
using namespace ui::control;

int main() {
    slider sl;
    sl.set_bounds(rect(10, 10, 200, 24));
    sl.set_range(0, 100);
    sl.set_step(10);
    sl.on_change([](int v) { std::cout << v << "\n"; });

    sl.set_value(37);
    std::cout << sl.value() << "\n";          // 37（set_value 不做步长对齐）
    std::cout << sl.normalized_value() << "\n"; // 0.37
    return 0;
}
```

预期输出：

```text
37
0.37
```

> 示例未编译运行。

## 8. 常见问题

**`set_value` 会按步长取整吗？** 不会，只有鼠标映射路径（`update_value_from_pos`）做步长对齐。程序赋值请自行对齐。

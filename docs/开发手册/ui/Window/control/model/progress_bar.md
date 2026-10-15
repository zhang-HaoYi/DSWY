# progress_bar 开发手册

> 模块文件：`include/UI/Window/control/model/progress_bar.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：进度条控件，支持确定/不确定两种模式、值域范围、可选百分比文字与平滑动画。
> 交叉链接：[README.md](../../README.md)、[../base.md](../base.md)、[slider.md](./slider.md)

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
| [slider.md](./slider.md) | 可交互取值 | 同为值域控件，进度条只展示 |

设计要点：值域用整数区间表达，`progress()` 给出 0 到 1 的归一化值；不确定模式是循环移动的条纹动画。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/model/progress_bar.h"
```

内部引入：`../base.h`、`layout.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`、`<string>`、`<cmath>`。链接目标：无独立编译单元。

## 3. 类型定义

### 3.1 struct progress_bar_style : public style

| 字段 | 类型 | 默认值 | 主题回填（`apply_progress_bar_theme`） |
|---|---|---|---|
| `track_color` | `color` | `transparent` | `surface_variant` |
| `fill_color` | `color` | `transparent` | `primary` |
| `text_color` | `color` | `transparent` | `on_surface` |
| `track_height` | `int` | `8` | 轨道高度 |
| `show_text` | `bool` | `false` | 是否显示百分比 |
| `text_size` | `int` | `12` | 百分比字号 |
| `indeterminate_speed` | `float` | `200.0f` | 条纹动画速度（像素/秒） |

## 4. API 参考

```cpp
void set_range(int min_val, int max_val);   int get_min() const;  int get_max() const;
void set_value(int val);                    int value() const;
float progress() const;
void set_indeterminate(bool);               bool is_indeterminate() const;
void update(float delta_time) override;
void set_show_text(bool);                   bool show_text() const;
void set_style(const progress_bar_style&);  progress_bar_style& get_style();
void set_font_size(int);                    int get_font_size() const;
void render(ui_renderer*) override;
static control_base* create();
```

| 方法 | 行为 |
|---|---|
| `set_value` | 夹到 `[min_, max_]`；动画关闭时同步 `animated_value_` |
| `progress()` | 当前值在值域内的 0.0 到 1.0 比例 |
| `update` | 每帧推进填充动画；不确定模式推进条纹时间 |

## 5. 行为详解

- 默认值域 `[0, 100]`、当前值 0；`set_range` 之后值不会自动重算，需再 `set_value`。
- 渲染分两条路径：确定模式画轨道 + 填充（可选百分比文字），不确定模式走 `render_indeterminate` 画循环条纹。
- 动画默认开启（`animation_enabled_`，速度 3.0），`animated_value_` 平滑逼近目标值。

> ⚠️ `set_value` 不做动画同步（除非动画被关闭）。动画开启时画面上的填充位置会滞后于 `value()`，读数据以 `value()` 为准。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/model/progress_bar.h"
#include <iostream>

using namespace ui;
using namespace ui::control;

int main() {
    progress_bar pb;
    pb.set_bounds(rect(10, 10, 240, 16));
    pb.set_range(0, 50);
    pb.set_value(70);                      // 夹到 50
    std::cout << pb.value() << "\n";       // 50
    std::cout << pb.progress() << "\n";    // 1
    pb.set_indeterminate(true);
    pb.update(0.016f);
    return 0;
}
```

预期输出：

```text
50
1
```

> 示例未编译运行。

## 8. 常见问题

**`progress()` 在值域相同时返回什么？** 分母为 `max_ - min_`，`set_range` 未给出有效区间时该值退化，返回值以实现的除法结果为准；使用时保证 `max_ > min_`。

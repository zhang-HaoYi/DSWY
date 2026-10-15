# color_picker 手册

> 模块文件：`include/UI/Window/control/model/color_picker.h`（声明与实现同文件，全部内联）
> 职责：提供 HSV 选色控件 color_picker（色相环 + SV 方块 + 预览条 + 标签），并内聚 HSV 与 RGB 互转工具
> 交叉链接：[base.md §4](../base.md)、[font_manager.md §4](../../core/font_manager.md)

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

color_picker 把调色盘做成原生控件：左侧色相环选色相，右侧 SV 方块选饱和度与明度，下方预览条与文字标签展示当前色。绘制全部走 ui_renderer 图元（线、矩形、圆），与渲染后端无关。拖动选色与 set_hsv 编程设值都会触发 on_change(h, s, v)。控件类型为 `control_type::color_picker`，实现全部在头文件内。原型来自 examples/大庚剑阵 的手绘调色盘。

## 2 引入方式与依赖

```cpp
#include <UI/Window/control/model/color_picker.h>
```

依赖 `control/base.h`、`utils/color.h`、`core/font_manager.h`、`core/style.h`。标签字体经 font_manager::get_font("default", 12) 取用。经 `mylib_ui_core` 目标使用。

## 3 类型定义

本模块没有独立结构体，状态都在 color_picker 成员里。取值约定：h、s、v 均为 0.0 到 1.0 的 float，h 以 1.0 为一圈；RGB 输出为 0 到 255 的 uint8_t。回调别名 change_handler 为 `std::function<void(float h, float s, float v)>`。

几何常量：k_pad 为 10.0f（环心与方块到控件边缘的留白）；默认 ring_outer 60、ring_inner 45、sv_size 70。set_ring_radii 中 inner 大于等于 outer 时自动取 outer 的 0.75 倍。

## 4 API 参考

### class ui::control::color_picker

| 接口 | 签名 | 说明 |
| --- | --- | --- |
| 静态类型 | `static constexpr control_type get_static_type()` | 返回 control_type::color_picker |
| 工厂 | `static control_base* create()` | 返回 new color_picker |
| 类型 | `control_type get_type() const override` | 返回 control_type::color_picker |
| HSV 转 RGB | `static void hsv_to_rgb(float h, float s, float v, uint8_t& r, uint8_t& g, uint8_t& b)` | 静态工具 |
| 设值 | `void set_hsv(float h, float s, float v)` | hue 环绕、s/v clamp，值变化才回调 |
| 取值 | `float hue() const` / `saturation()` / `value()` |  |
| 取 RGB | `void get_rgb(uint8_t& r, uint8_t& g, uint8_t& b) const` | 走 hsv_to_rgb |
| 回调 | `void on_change(change_handler handler)` | 拖动与 set_hsv 触发 |
| 环半径 | `void set_ring_radii(float outer, float inner)` / `float ring_outer()` / `ring_inner()` |  |
| 方块边长 | `void set_sv_size(float sz)` / `float sv_size()` |  |
| 推荐宽高 | `float preferred_width() const` / `preferred_height() const` | 含预览条与标签 |
| 背景/边框 | `void set_background_color(const color&)` / `set_border_color(const color&)` override |  |
| 标签 | `void set_label_text(const std::string&)` / `set_label_color(const color&)` 及对应 getter | 默认"当前颜色" |
| 渲染 | `void render(ui_renderer* renderer) override` |  |
| 鼠标 | `bool on_mouse_down(ui_event&)` / `on_mouse_move(ui_event&)` / `on_mouse_up(ui_event&)` override | 环与方块的点击拖动 |

## 5 行为详解

布局由几何参数派生。环心在 (bounds_.x + k_pad + ring_outer, bounds_.y + k_pad + ring_outer)，SV 方块左上角在环心右侧 ring_outer + 15、垂直居中于环。预览条在方块正下方 8 像素处，高 16；标签再往下 28 像素。preferred_width 与 preferred_height 汇总这些尺寸，set_bounds 前建议按它们设尺寸。

渲染分三段。色相环用 360 条径向线近似：每度一条线，从内半径画到外半径，颜色取该度数的纯色（hsv_to_rgb(deg/360, 1, 1)），线宽 2。当前色相用一个半径 6 的圆指示，圆心在环带中线。SV 方块先铺当前色相的纯色，再叠加两条渐变：逐列白线从左到右 alpha 递减（白到透明），逐行黑线从上到下 alpha 递增（透明到黑），饱和度往右增、明度往下减。指示圆心在 (sat * sv_size, (1 - val) * sv_size)。预览条用 get_rgb 的实色填 16 像素高矩形并描深色边。

事件交互上，on_mouse_down 命中环带（到环心距离在 inner-3 与 outer+3 之间）进入色相拖动，命中方块进入 SV 拖动，两者都立刻按鼠标位置更新一次值。on_mouse_move 只要处于拖动状态就持续更新，不检查 bounds，指针移出控件仍可拖。on_mouse_up 复位拖动标志。set_hsv 在三个值都与当前一致时直接返回，不触发回调。

> ⚠️ on_change 在拖动过程中高频触发（每次 mouse move 一次），回调里做重活会拖垮帧率。需要节流时在回调侧自己控制。

> ⚠️ set_hsv 的去重条件是三个值完全相等才跳过。浮点运算让同一颜色经不同路径回来时可能不完全相等，回调仍会触发。

> ⚠️ 环带命中放宽到内外各 3 像素，紧贴环内侧或外侧的点击也会被当作选色相。SV 方块与环带区域在极端参数下可能重叠（sv_size 过大时），命中顺序是环带优先。

## 6 旧版兼容接口

set_background_color、get_background_color、set_border_color、get_border_color 覆盖基类接口，颜色存控件自身成员，不再走 style_mixin 的默认背景。旧代码按基类语义设色的写法依然有效，效果就是改这几个成员。

## 7 完整示例

```cpp
#include <UI/Window/control/model/color_picker.h>

ui::control::color_picker picker;
picker.set_position(20, 20);
picker.set_size(picker.preferred_width(), picker.preferred_height());
picker.set_label_text("主色");

picker.on_change([](float h, float s, float v) {
    // 实时拿到 HSV
});
picker.set_hsv(0.55f, 0.8f, 0.9f);   // 触发一次 on_change

uint8_t r, g, b;
picker.get_rgb(r, g, b);             // 当前颜色的 RGB

picker.render(renderer);
```

示例未编译运行。

## 8 常见问题

**怎么拿到 RGB？**
get_rgb 直接输出三个 0 到 255 的通道值，内部走静态的 hsv_to_rgb，也可以在外面单独调用这个转换函数。

**拖动时指针移出控件还有效吗？**
有效。on_mouse_move 不做 bounds 命中检查，按下后在哪里都继续更新，抬起结束。

**色相环的 0 度在哪里？**
右边是 0 度（红），顺时针（屏幕向下）为正，与绘制的 360 条线一致。

# ui_renderer 模块手册

> 模块文件：include/UI/Window/core/ui_renderer.h
> 职责：定义渲染器、字体、纹理三类抽象接口与批处理命令、统计数据结构
> 交叉链接：[ui_types.md §3](ui_types.md)、[ui_device.md §4](ui_device.md)、[mock_renderer.md §4](mock_renderer.md)

ui_renderer.h 是渲染层的契约文件。控件只调用这里声明的绘制方法，具体由 SDL2、RHI 或 mock 后端实现。文件同时定义字形数据、字体与纹理抽象、批处理用的 draw_command 与 render_stats。

> ⚠️ 使用前须知：draw_icon 是唯一带空默认实现的虚函数，后端不实现时静默无操作；draw_shadow 的默认阴影色 0x00000040 是八位十六进制，按 [ui_types.md §5](ui_types.md) 的解析规则 alpha 为 0x40；render_stats 的多个字段没有任何接口读写，只有 draw_calls 与 vertices 与统计接口对应。

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

## 1 模块定位

ui_renderer 定义绘制命令的最小完备集：矩形、圆角矩形、文本、纹理、图片、线、圆、路径、图标、阴影、渐变，加上混合模式、批处理、性能统计和裁剪栈。ui_font 抽象字形获取与文本度量，ui_texture 抽象纹理存储与更新。控件层（control/base.h 各控件的 render）只依赖这三个抽象，后端实现各自对接平台 API。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/ui_renderer.h"
```

依赖 ui_types.h、ui_event.h 与标准库 vector、memory。ui_font、ui_texture、ui_device 在此互相前置声明，避免循环包含。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `ui_renderer` | 纯虚渲染器接口，见第 4 节。 |
| `ui_glyph` | 字形数据：width、height、x_offset、y_offset、advance_x、advance_y（float）、texture（shared_ptr<ui_texture>）、图集 UV 四值（uv_u0/v0/u1/v1）、use_atlas_uv（false 表示独立纹理）。 |
| `ui_font` | 纯虚字体接口。 |
| `ui_texture` | 纯虚纹理接口。 |
| `draw_command` | 批处理命令：type、bounds、fill_color、border_color、border_width、border_radius、elevation（0-5）、shadow_offset_x/y、gradient_colors[4]（左上、右上、左下、右下）、texture、font、text、blend（默认 alpha）。 |
| `render_stats` | 统计：draw_calls、vertices、triangles、texture_binds、shader_binds、frame_time_ms。 |

## 4 API 参考

### 4.1 ui_renderer 绘制命令

| 函数 | 说明 |
|------|------|
| `set_blend_mode(blend_mode)` | 设置混合模式。 |
| `draw_rect(rect, fill, border = transparent, border_width = 0)` | 矩形，边框色透明表示无边框。 |
| `draw_text(string, point, ui_font*, color)` | 在基点绘制文本。 |
| `draw_texture(ui_texture*, dest, src = nullptr, tint = white)` | 低层纹理绘制，src 指定源区域，nullptr 表示整张。 |
| `draw_image(ui_texture*, dest, mode = fit, angle = 0.0f, tint = white)` | 高层图片绘制，支持缩放模式与旋转（角度制）。 |
| `draw_line(point, point, color, width = 1)` | 线段。 |
| `draw_circle(point center, int radius, fill, border = transparent)` | 圆。 |
| `draw_path(const std::vector<point>&, color, width = 1)` | 折线路径。 |
| `draw_icon(rect, void* icon_surface)` | 平台原生 surface 图标，带空默认实现。 |
| `draw_rounded_rect(rect, radius, fill, border = transparent, border_width = 0)` | 圆角矩形。注释说明 SDL2 用几何组合、RHI 用 shader SDF。 |
| `draw_shadow(rect, elevation, shadow_color = 0x00000040, offset_x = 1, offset_y = 2)` | 阴影层，elevation 范围 0-5。 |
| `draw_gradient_rect(rect, top_left, top_right, bottom_left, bottom_right)` | 四角插值渐变。 |

非虚便捷函数：`draw_gradient_v(rect, top, bottom)` 与 `draw_gradient_h(rect, left, right)`，内部转调 draw_gradient_rect。

### 4.2 批处理与统计

| 函数 | 说明 |
|------|------|
| `begin_batch()` / `end_batch()` / `flush()` | 批处理区间与提交。 |
| `get_draw_call_count()` / `get_vertex_count()` / `reset_stats()` | 绘制调用数、顶点数、重置统计。 |
| `push_scissor(rect)` / `pop_scissor()` / `get_current_scissor()` | 裁剪栈。 |

### 4.3 ui_font

| 函数 | 说明 |
|------|------|
| `bool get_glyph(char32_t, ui_glyph&)` | 取字形数据。 |
| `size measure_text(const std::string&)` | 测量整串尺寸。 |
| `int get_font_size()` / `const std::string& get_font_path()` | 字号与路径。 |
| `int get_line_height()` / `get_ascent()` / `get_descent()` | 行高、上升、下降。 |
| `void* get_native_handle()` | 平台句柄。 |

### 4.4 ui_texture

| 函数 | 说明 |
|------|------|
| `int get_width()` / `get_height()` / `texture_format get_format()` | 尺寸与格式。 |
| `bool update_data(const void* data, int w, int h, texture_format)` | 更新纹理数据。 |
| `void* get_native_handle()` | 平台句柄。 |

## 5 行为详解

draw_rect 的 border 参数默认透明，border_width 仅在边框色非透明时有意义。draw_image 与 draw_texture 的分工是：draw_texture 只做源矩形到目标矩形的拷贝，draw_texture 的 src 为 nullptr 时拉伸整张纹理；draw_image 额外承担缩放模式（stretch/fit/fill/center）与旋转，具体几何由后端实现。

draw_shadow 的 elevation 语义是层级越高阴影越大越深，shadow_color 是基色，offset 控制方向。draw_gradient_rect 的四个角颜色做双线性插值，draw_gradient_v/h 只是把两侧颜色复制成四角的简写。

批处理接口的约束是 begin_batch 与 end_batch 之间录制命令、flush 提交。统计接口独立于批处理，get_draw_call_count 与 get_vertex_count 的计数口径由后端定义，reset_stats 清零。

裁剪栈 push/pop 必须配对，get_current_scissor 返回栈顶，空栈行为由后端定义。控件在 render 中常用它限制滚动内容的可见区域。

ui_glyph 的 use_atlas_uv 决定采样方式：true 时从纹理图集按 uv 四值取子区域，false 时 texture 字段指向独立字形纹理。advance_x/advance_y 负责光标推进，x_offset/y_offset 负责字形相对基点的摆位。

draw_command 与 render_stats 是数据记录结构。draw_command 覆盖了全部绘制命令的参数面；render_stats 里的 triangles、texture_binds、shader_binds、frame_time_ms 在本头文件中没有对应的读写接口，属于给后端预留的记录位。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例通过抽象接口绘制一段带渐变背景的界面。示例未编译运行。

```cpp
#include "UI/Window/core/ui_renderer.h"

void draw_panel(ui_renderer* r, ui_font* font, ui_texture* logo) {
    rect panel(20, 20, 240, 120);

    r->begin_batch();
    r->draw_gradient_v(panel, color::from_hex(0x223344), color::from_hex(0x112233));
    r->draw_rounded_rect(panel, 8, color::transparent(), color::gray(), 1);
    r->draw_text("标题", point(36, 36), font, color::white());
    if (logo) {
        r->draw_image(logo, rect(36, 64, 32, 32), ui_scale_mode::fit);
    }
    r->draw_line(point(36, 112), point(244, 112), color::dark_gray());
    r->end_batch();

    r->flush();

    size_t calls = r->get_draw_call_count();
    (void)calls;
    r->reset_stats();
}
```

## 8 常见问题

**后端没实现 draw_icon 会报错吗？** 不会。它是唯一带空默认实现的虚函数，调用被静默忽略。需要图标能力时先确认后端覆盖了它。

**draw_shadow 的默认颜色 0x00000040 是全透明黑吗？** 按 [ui_types.md §5](ui_types.md) 的 from_hex 规则，该值大于 0xFFFFFF，按 RRGGBBAA 解析，得到黑色加 alpha 0x40 的半透明阴影色。

**measure_text 返回的 size 怎么用？** 取 width 与 height 两个字段。多行文本的行高请用 ui_font::get_line_height，measure_text 的 height 口径由各后端定义。

**统计数字和渲染器里看到的对不上？** get_draw_call_count 与 get_vertex_count 的统计口径由后端实现决定，批处理可能把多次 draw 合并成一次提交。以具体后端的说明为准。

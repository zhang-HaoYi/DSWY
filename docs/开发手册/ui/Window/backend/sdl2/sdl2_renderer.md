# sdl2_renderer 模块手册

> 模块文件：include/UI/Window/backend/sdl2/sdl2_renderer.h（全部实现内联在头文件中，无对应 .cpp）
> 职责：基于 SDL_Renderer 的 2D 绘制实现，覆盖矩形、圆角、圆、文本、纹理、渐变、阴影、路径与裁剪。
> 交叉链接：[core/ui_renderer.md §4](../../core/ui_renderer.md)、[sdl2_device.md §1](sdl2_device.md)、[sdl2_texture.md §4](sdl2_texture.md)、[sdl2_font.md §4](sdl2_font.md)

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 旧版兼容接口](#6-旧版兼容接口)
- [7 完整示例](#7-完整示例)
- [8 常见问题](#8-常见问题)

> ⚠️ 使用前须知（以下均经源码逐条核验）
> 1. `flush()` 是空实现，`begin_batch()`/`end_batch()` 只切换 `m_batching` 标志，批处理没有实际合批效果。
> 2. `draw_text()` 每次调用都 `TTF 渲染 → 建纹理 → 绘制 → 销毁纹理`，无缓存，高频文本开销大。
> 3. `draw_gradient_rect()` 逐像素 `SDL_RenderDrawPoint`，复杂度 O(w·h)。
> 4. `draw_path()` 忽略 `width` 参数（形参标注 `[[maybe_unused]]`），折线恒为 1 像素宽。
> 5. `draw_line()` 的粗线由 width 条平行偏移线叠成，端点不封闭，斜线端部有缺口。
> 6. `draw_image()` 的 `ui_scale_mode::fill` 会把绘制区域放大到超出 dest 矩形，不自带裁剪，依赖调用方 `push_scissor`。
> 7. `get_current_scissor()` 在空栈时返回 `{0, 0, 10000, 10000}` 虚拟矩形，与「无裁剪」并不等价。
> 8. `draw_text`/`draw_texture`/`draw_image` 用 `dynamic_cast` 识别类型，传入非 sdl2 系实现的对象时静默不画。

## 1 模块定位

`sdl2_renderer` 继承 [core/ui_renderer.md §4](../../core/ui_renderer.md) 的 `ui_renderer` 接口，把绘制调用翻译成 `SDL_Render*` 系列命令。它被 [sdl2_device.md §4](sdl2_device.md) 创建并持有，[sdl2_context.md §4](sdl2_context.md) 的 `begin_frame`/`end_frame` 转发到它的 `reset_stats`/`flush`。

| 相邻模块 | 分工 | 本模块与之的关系 |
|---|---|---|
| [core/ui_renderer.md](../../core/ui_renderer.md) | `ui_renderer`、`rect`、`color`、`blend_mode` | 继承并实现全部虚函数 |
| [sdl2_texture.md](sdl2_texture.md) | 纹理封装 | `draw_texture`/`draw_image` 取 `get_sdl_texture()` |
| [sdl2_font.md](sdl2_font.md) | 字体封装 | `draw_text` 用 `render_text_blended` 产表面 |
| [sdl2_device.md](sdl2_device.md) | 设备 | 创建并持有本类 |

设计要点：

1. 全部绘制直接下 SDL 命令，无内部顶点缓冲，统计为近似计数。
2. 圆角矩形采用「scissor + 三矩形 + 四角圆」组合（方案 B 注释），不依赖 SDL 圆角 API。
3. 阴影用 Material 风格 alpha 层级表叠子层模拟模糊衰减。

## 2 引入方式与依赖

```cpp
#include <UI/Window/backend/sdl2/sdl2_renderer.h>
```

头文件内部引入树：

```text
sdl2_renderer.h
├── #include "../../core/ui_renderer.h"   → include/UI/Window/core/ui_renderer.h
├── #include "sdl2_texture.h"             → include/UI/Window/backend/sdl2/sdl2_texture.h
├── #include "sdl2_font.h"                → include/UI/Window/backend/sdl2/sdl2_font.h
├── <SDL2/SDL.h> <SDL2/SDL_ttf.h>
└── 标准库：<stack> <cmath>
```

| 依赖 | 用途 |
|---|---|
| SDL2 | 全部绘制命令 |
| SDL_ttf | 文本表面渲染（经 sdl2_font） |
| mylib_ui_sdl2 | 链接目标（构建目标 mylib_ui_sdl2） |

## 3 类型定义

本模块不定义新类型。混合模式映射（`to_sdl_blend_mode`）：

| `blend_mode` | SDL 混合模式 |
|---|---|
| `none` | `SDL_BLENDMODE_NONE` |
| `alpha` | `SDL_BLENDMODE_BLEND` |
| `additive` | `SDL_BLENDMODE_ADD` |
| `multiply` | `SDL_BLENDMODE_MOD` |
| 其他 | `SDL_BLENDMODE_BLEND` |

成员字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_renderer` | `SDL_Renderer*` | 构造传入 | 底层渲染器，不负责销毁 |
| `m_draw_calls` | `size_t` | 0 | 绘制调用统计（近似值） |
| `m_vertices` | `size_t` | 0 | 顶点统计（近似值） |
| `m_batching` | bool | false | 批处理标志，仅置位不生效 |
| `m_scissor_stack` | `std::stack<rect>` | 空 | 裁剪矩形栈 |

阴影 alpha 层级表（`draw_shadow` 内静态常量，Material 风格，每层 3 个子层）：

| elevation | 子层 alpha（层 0/1/2） |
|---|---|
| 0 | 0.00 / 0.00 / 0.00 |
| 1 | 0.12 / 0.08 / 0.04 |
| 2 | 0.16 / 0.12 / 0.08 |
| 3 | 0.19 / 0.15 / 0.10 |
| 4 | 0.22 / 0.18 / 0.12 |
| 5 | 0.26 / 0.21 / 0.15 |

## 4 API 参考

### 4.1 构造与混合

#### `explicit sdl2_renderer(SDL_Renderer* renderer)`

- 成功值：构造完成，并 `SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND)` 默认启用 alpha 混合。
- 失败值：`renderer` 为空抛 `ui_error("Cannot create sdl2_renderer from null SDL_Renderer")`。

#### `void set_blend_mode(blend_mode mode)`

映射后 `SDL_SetRenderDrawBlendMode`，映射表见 §3。

### 4.2 基础形状

#### `void draw_rect(const rect& r, const color& fill, const color& border, int border_width)`

| 参数 | 类型 | 说明 |
|---|---|---|
| r | `const rect&` | 矩形区域 |
| fill | `const color&` | 填充色，`a == 0` 跳过 |
| border | `const color&` | 边框色，`a == 0` 跳过 |
| border_width | int | 边框宽度（像素），≤0 跳过边框 |

- 处理流程（与实现一致）：
  1. `fill.a > 0`：`SDL_RenderFillRect`，统计 draw_calls +1、vertices +4。
  2. `border.a > 0 && border_width > 0`：循环 `border_width` 次，每次对内缩 i 像素的矩形 `SDL_RenderDrawRect` 画一圈轮廓，合计统计 draw_calls +1、vertices +4。

> ⚠️ 边框由多圈同心轮廓叠成，斜角处观感与实心边框带不同。

#### `void draw_line(const point& p1, const point& p2, const color& c, int width)`

- `width <= 1`：单条 `SDL_RenderDrawLine`。
- `width > 1`：计算单位法向量，`i` 从 `-width/2` 到 `width/2` 逐条画平行偏移线。
- 端点重合（length == 0）时不画线；统计恒 draw_calls +1、vertices +2。

#### `void draw_circle(const point& center, int radius, const color& fill, const color& border)`

| 参数 | 说明 |
|---|---|
| center / radius | 圆心与半径 |
| fill | `a > 0` 时逐像素填充圆盘（`x²+y² ≤ r²`） |
| border | `a > 0` 时八路对称 Bresenham 画 1 像素圆描边（`draw_circle_outline`） |

统计只加 draw_calls +1，不加 vertices。与 [rhi_ui_renderer.md §4](../rhi/rhi_ui_renderer.md) 的 `draw_circle` 相反，本实现的 border 参数生效。

#### `void draw_rounded_rect(const rect& r, int radius, const color& fill, const color& border, int border_width)`

- 处理流程（与实现一致）：
  1. 半径钳制：`radius > min(w,h)/2` 时取 `max(0, min(w,h)/2)`；`radius <= 0` 转 `draw_rect` 并返回。
  2. `push_scissor(r)` 裁剪到目标区域。
  3. 有边框（`border.a > 0 && border_width > 0`）：先用边框色画 `fill_rounded_rect_core(r, radius, border)`，再对内缩 `border_width` 的矩形用填充色画 `fill_rounded_rect_core(inner, max(0, radius-border_width), fill)`（inner 尺寸非正时跳过）。
  4. 仅填充时画 `fill_rounded_rect_core(r, radius, fill)`。
  5. `pop_scissor()`，统计 draw_calls +1、vertices += 12 + 16*radius。

`fill_rounded_rect_core`（私有）：三个矩形（中段 + 上下条）加四个角圆（逐像素填充），不计数、不推裁剪。

#### `void draw_shadow(const rect& r, int elevation, const color& shadow_color, int offset_x, int offset_y)`

| 参数 | 类型 | 说明 |
|---|---|---|
| elevation | int | 阴影层级，≤0 或 shadow_color.a==0 直接返回；>5 钳到 5 |
| shadow_color | `const color&` | 阴影基色，alpha 按层级表比例缩放 |
| offset_x / offset_y | int | 阴影偏移 |

- 处理流程（与实现一致）：
  1. `blur_span = 1 + elevation`；三个子层各按 `alpha_table[elevation][layer]` 取 alpha。
  2. 每层 `spread = layer * blur_span / 2`，`d` 从 `-spread` 到 `spread` 步进 `1 + layer`，对偏移 `(offset_x + d, offset_y + d)` 的矩形画 `fill_rounded_rect_core(sr, 2, lc)`。
  3. 统计 draw_calls += elevation * 3（估算值，与实际 SDL 调用数不同）。

### 4.3 文本与纹理

#### `void draw_text(const std::string& text, const point& p, ui_font* font, const color& c)`

- 空文本、空 font、`dynamic_cast<sdl2_font*>` 失败、字体无效、表面或纹理创建失败，任一情况静默返回。
- 正常路径：`render_text_blended` 产表面 → `SDL_CreateTextureFromSurface` → `SDL_RenderCopy` 到 `(p.x, p.y)` → `SDL_DestroyTexture`，统计 draw_calls +1、vertices +4。

> ⚠️ 每次调用都新建并销毁纹理，无文本缓存。高频文本应自行缓存 `SDL_Texture`。

#### `void draw_texture(ui_texture* tex, const rect& dest, const rect* src, const color& tint)`

| 参数 | 类型 | 说明 |
|---|---|---|
| tex | `ui_texture*` | 需为 `sdl2_texture`，否则静默返回 |
| dest | `const rect&` | 目标矩形 |
| src | `const rect*` | 可空；非空时按源矩形裁剪绘制 |
| tint | `const color&` | 非白色时先 `SDL_SetTextureColorMod`/`AlphaMod`，绘制后复位为 255/255/255/255 |

统计 draw_calls +1、vertices +4。

#### `void draw_image(ui_texture* tex, const rect& dest, ui_scale_mode mode = ui_scale_mode::fit, float angle = 0.0f, const color& tint = color::white())`

| 参数 | 类型 | 说明 |
|---|---|---|
| mode | `ui_scale_mode` | fit / fill / center / stretch |
| angle | float | 旋转角（度），非 0 用 `SDL_RenderCopyEx`，中心点与翻转均为空/无 |

缩放模式（`mode != stretch` 且纹理尺寸有效时）：

| 模式 | 行为 |
|---|---|
| `fit` | 等比缩放到 dest 内，居中，留边 |
| `fill` | 等比放大到覆盖 dest，居中，超出部分不裁剪 |
| `center` | 原尺寸居中，dest 尺寸被忽略 |
| `stretch` | 拉伸填满 dest |

源矩形恒为 `nullptr`（整张纹理）。tint 处理与 `draw_texture` 相同。统计 draw_calls +1、vertices +4。

#### `void draw_icon(const rect& dest, void* icon_surface)`

- `icon_surface` 为空静默返回；内部按 `SDL_Surface*` 转纹理、`SDL_RenderCopy`、销毁纹理。
- 统计 draw_calls +1、vertices +4。

### 4.4 路径与渐变

#### `void draw_path(const std::vector<point>& points, const color& c, [[maybe_unused]] int width)`

- 点数 < 2 静默返回。
- 逐段 `SDL_RenderDrawLine` 折线；`width` 参数被忽略。
- 统计 draw_calls +1、vertices += points.size()。

#### `void draw_gradient_rect(const rect& r, const color& top_left, const color& top_right, const color& bottom_left, const color& bottom_right)`

- 宽或高 ≤ 0 静默返回。
- 每行先按垂直参数 t 对左右两色做通道插值，行内再按水平参数 s 对两个行色插值，逐像素 `SDL_RenderDrawPoint`。
- 统计 draw_calls +1、vertices += w*h。

### 4.5 批处理与统计

| 签名 | 行为 |
|---|---|
| `void begin_batch()` | `m_batching = true` |
| `void end_batch()` | `m_batching = false` 并调用 `flush()` |
| `void flush()` | 空实现，无任何命令提交动作 |
| `size_t get_draw_call_count() const` | `m_draw_calls` |
| `size_t get_vertex_count() const` | `m_vertices` |
| `void reset_stats()` | 两个计数清零 |

### 4.6 裁剪

#### `void push_scissor(const rect& r)`

压栈并 `SDL_RenderSetClipRect(m_renderer, &sdl_rect)`。

#### `void pop_scissor()`

- 空栈时静默返回。
- 弹栈后栈空：`SDL_RenderSetClipRect(m_renderer, nullptr)` 取消裁剪。
- 非空：恢复栈顶矩形为裁剪区。

#### `rect get_current_scissor() const`

空栈返回 `{0, 0, 10000, 10000}`，否则返回栈顶。

#### `SDL_Renderer* get_sdl_renderer() const`

返回 `m_renderer`。

## 5 行为详解

### 5.1 统计口径

| API | draw_calls | vertices | 备注 |
|---|---|---|---|
| `draw_rect` | +1（填充）/ +1（边框） | 各 +4 | 边框多圈只计一次 |
| `draw_text` / `draw_texture` / `draw_image` / `draw_icon` | +1 | +4 | 一致 |
| `draw_line` | +1 | +2 | 与宽度无关 |
| `draw_circle` | +1 | 不加 | |
| `draw_rounded_rect` | +1 | +12 + 16*radius | 估算 |
| `draw_shadow` | +elevation*3 | 不加 | 估算，非真实调用数 |
| `draw_gradient_rect` | +1 | +w*h | 按像素计 |
| `draw_path` | +1 | +points.size() | |

统计为近似值，`begin_frame` 时由 [sdl2_context.md §4.2](sdl2_context.md) 调用 `reset_stats()` 清零。

### 5.2 性能敏感路径

| 路径 | 复杂度 | 说明 |
|---|---|---|
| `draw_gradient_rect` | O(w·h) | 每像素一次 `SDL_RenderDrawPoint` |
| `fill_circle` / `fill_rounded_rect_core` 角圆 | O(r²) | 逐像素判圆填充 |
| `draw_text` | 每次 TTF 渲染 + 纹理创建/销毁 | 无缓存 |
| `draw_line` 粗线 | O(width) 条线 | 平行偏移近似 |

### 5.3 边界与静默失败

| 情况 | 行为 |
|---|---|
| font/tex 为 `nullptr` 或 `dynamic_cast` 失败 | 静默不画，无日志 |
| 文本为空 | 静默不画 |
| `draw_path` 点数 < 2 | 静默不画 |
| `draw_shadow` elevation ≤ 0 或阴影 alpha 为 0 | 静默不画 |
| `draw_gradient_rect` 尺寸非正 | 静默不画 |
| `pop_scissor` 空栈 | 静默返回 |

## 6 旧版兼容接口

无 deprecated 接口。`flush()` 保留空实现以满足 `ui_renderer` 契约，无历史批处理实现被移除的记录。

## 7 完整示例

> 以下示例依据源码推导，示例未编译运行。

### 7.1 面板：圆角、边框与阴影

```cpp
#include <UI/Window/backend/sdl2/sdl2_renderer.h>

void draw_panel(ui::sdl2_renderer& r) {
    ui::rect panel = {50, 50, 300, 200};
    r.draw_shadow(panel, 3, ui::color{0, 0, 0, 255}, 0, 4);          // ① 阴影先画
    r.draw_rounded_rect(panel, 8,
        ui::color{245, 245, 245, 255},                               // ② 填充
        ui::color{200, 200, 200, 255}, 1);                           // ③ 1px 边框
}
```

### 7.2 文本与纹理

```cpp
#include <UI/Window/backend/sdl2/sdl2_renderer.h>

void draw_content(ui::sdl2_renderer& r, ui::sdl2_font& font, ui::sdl2_texture& tex) {
    r.draw_text("hello", ui::point{60, 60}, &font, ui::color{0, 0, 0, 255});
    r.draw_image(&tex, ui::rect{60, 90, 64, 64}, ui::ui_scale_mode::fit);
}
```

### 7.3 裁剪与渐变背景

```cpp
#include <UI/Window/backend/sdl2/sdl2_renderer.h>

void draw_scrolled(ui::sdl2_renderer& r) {
    r.push_scissor(ui::rect{0, 0, 200, 400});                        // ① 裁剪到视口
    r.draw_gradient_rect(ui::rect{0, 0, 200, 400},
        ui::color{255, 255, 255, 255}, ui::color{220, 220, 220, 255},
        ui::color{200, 200, 200, 255}, ui::color{180, 180, 180, 255}); // ② 逐像素
    r.pop_scissor();                                                  // ③ 恢复
}
```

## 8 常见问题

**`begin_batch()` 之后为什么性能没有变化？**
`flush()` 是空实现，批处理标志不改变任何绘制行为。所有绘制调用即时下 SDL 命令，合批需要另行实现。

**`draw_text` 每帧绘制大量文本时很慢？**
每次调用都做 TTF 渲染并新建/销毁纹理。把不变的文本预渲染为 `SDL_Texture` 并用 `draw_texture` 重复绘制。

**`draw_path` 的线宽为什么不起作用？**
该参数标注 `[[maybe_unused]]` 并被忽略，实现只画 1 像素折线。需要粗线时改用 `draw_line` 的宽度参数（平行线近似）或自行扩边。

**`draw_image` 的 fill 模式为什么会画出 dest 区域？**
fill 等比放大到覆盖 dest，超出部分不裁剪。需要严格边界时在绘制前 `push_scissor(dest)`。

**`get_current_scissor()` 返回的 10000 见方矩形是什么？**
空裁剪栈时的占位值，表示没有有效裁剪矩形。用它做命中判断会把「无裁剪」误当成一个巨大裁剪区，判断裁剪状态应自行跟踪 push/pop 次数。

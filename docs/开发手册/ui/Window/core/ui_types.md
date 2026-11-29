# ui_types 模块手册

> 模块文件：include/UI/Window/core/ui_types.h
> 职责：定义 WindowUI 的基础枚举、几何与颜色结构、异常类型与窗口配置
> 交叉链接：[ui_core.md §2](ui_core.md)、[ui_renderer.md §3](ui_renderer.md)、[../control/model/layout.md §3](../control/model/layout.md)

ui_types.h 是核心层的类型底座，只依赖 cstdint、string、stdexcept，不包含其他 UI 头文件。核心层与控件层的几何计算、颜色处理、配置传递都以本文件的类型为准。

> ⚠️ 使用前须知：rect::contains 是半开区间，右边缘与下边缘上的点判定为不含；color::from_hex 仅当参数大于 0xFFFFFF 时才按 RRGGBBAA 八位解析，写 0x00RRGGBB 形式会落入六位分支；color::from_float 不做钳制，超出 [0,1] 的输入会按静态转换截断。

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

ui_types.h 集中定义五类内容：后端与绘制原语的枚举、控件类型与状态枚举、point/size/rect/color 四个值类型、ui_error 异常类、ui_config 窗口配置结构。它把跨模块共享的数据形态固定下来，渲染器接口、事件结构、控件基类都引用这里的类型。

## 2 引入方式与依赖

```cpp
#include "UI/Window/core/ui_types.h"
```

仅依赖标准库 cstdint、string、stdexcept。rect::intersect 内部把 std::max 与 std::min 写成 (std::max)(...) 形式，对 Windows 的 min/max 宏有防御作用。

## 3 类型定义

### 3.1 枚举

| 枚举 | 取值 |
|------|------|
| `ui_backend_type` | none、sdl2（SDL2 渲染器后端）、opengl（OpenGL 渲染后端）、vulkan（预留）、webui、directx12（经 RHI 抽象，原生 HLSL）。 |
| `primitive_type` | rect、rounded_rect、text、texture、line、circle、path、shadow、gradient_rect。 |
| `gradient_direction` | vertical、horizontal、diagonal_tl_br、diagonal_bl_tr。 |
| `blend_mode` | none、alpha、additive、multiply。 |
| `text_align` | left、center、right、justify。 |
| `layout_direction` | horizontal、vertical、grid。 |
| `texture_format` | rgba8、rgb8、rgba16f、rgba32f、r8。 |
| `ui_scale_mode` | stretch（拉伸填充）、fit（保持比例适应容器）、fill（保持比例填满，可能裁剪）、center（居中不缩放）。 |
| `stretch_mode : uint8_t` | manual（手动定位，默认）、fill、fill_h、fill_v、anchor（锚点定位，保持相对偏移不改尺寸）。 |
| `control_type` | none 及全部控件类型，见下表。 |
| `control_state` | normal、hovered、pressed、focused、disabled、hidden。 |

control_type 完整取值：none、button、label、text_input、checkbox、slider、progress_bar、image、container、panel、scroll_view、list_view、dropdown、text_display、text_editor、scroll_list、popup、popup_menu、toolbar、context_menu、split_panel、status_bar、i18n_label、i18n_button、sidebar、markdown_renderer、code_renderer、console_output、tree_view、dock_system、dock_layout、canvas、color_picker、image_popup、property_grid、custom。其中 custom 注释标明是实验槽位，单槽位谁注册谁独占，新代码应使用 canvas。

### 3.2 值类型

| 类型 | 字段 | 说明 |
|------|------|------|
| `point` | x、y（int，默认 0） | 支持加、减、标量乘、相等比较。 |
| `size` | width、height（int，默认 0） | 支持相等比较。 |
| `rect` | x、y、width、height（int，默认 0） | 见 4.3。 |
| `color` | r、g、b、a（uint8_t，a 默认 255） | 见 4.4。 |

### 3.3 异常与配置

`ui_error` 继承 std::runtime_error，构造函数接收消息字符串。

`ui_config` 字段与默认值：

| 字段 | 默认值 | 说明 |
|------|--------|------|
| title | "WindowUI Application" | 窗口标题 |
| width / height | 800 / 600 | 窗口尺寸 |
| resizable / vsync / high_dpi | true / true / true | 可缩放、垂直同步、高 DPI |
| target_fps | 60 | 目标帧率 |
| clear_color | 0x1E1E1E | 清屏色 |
| x / y | -1 / -1 | 窗口位置，-1 表示窗口系统居中 |
| min_width / min_height | 0 / 0 | 最小尺寸约束 |
| max_width / max_height | 0 / 0 | 最大尺寸约束 |
| borderless | true | 无边框窗口（注释标注阶段 B 默认值） |
| fullscreen | false | 全屏 |
| always_on_top | false | 置顶 |
| opacity | 1.0f | 窗口不透明度 |
| transparent_bg | false | 透明背景 |
| custom_titlebar | true | 自绘标题栏 |
| render_backend | ui_backend_type::sdl2 | 渲染后端选择，window_manager::create_window 据此选适配器 |

## 4 API 参考

### 4.1 point

构造：默认、point(int x, int y)。运算符 +、-、*（int 标量）、==、!=。

### 4.2 size

构造：默认、size(int w, int h)。运算符 ==、!=。

### 4.3 rect

| 函数 | 行为 |
|------|------|
| `int get_left/get_top/get_right/get_bottom()` | 右边界为 x + width，下边界为 y + height。 |
| `point get_position()` / `size get_size()` / `point get_center()` | 中心点为 x + width/2（整数除法）。 |
| `bool contains(int px, int py)` | 半开区间命中，px 在 [x, x+width) 且 py 在 [y, y+height)。 |
| `bool contains(const point&)` | 同上。 |
| `bool intersects(const rect&)` | 两矩形有面积重叠返回 true。 |
| `rect intersect(const rect&)` | 返回重叠部分；无重叠返回零值 rect。 |
| `rect offset(int ox, int oy)` | 平移副本，尺寸不变。 |
| `rect inflate(int dx, int dy)` | 四边各扩 dx、dy，宽高增加 2 倍增量。 |
| 运算符 ==、!= | 逐字段比较。 |

### 4.4 color

静态工厂：from_hex(uint32_t)、from_rgb、from_rgba、from_float(float r, g, b, a = 1.0f)、transparent、white、black、red、green、blue、yellow、cyan、magenta、gray、light_gray、dark_gray。

实例函数：with_alpha(uint8_t) 返回换 alpha 的副本；lighter(float factor = 0.3f) 向白色靠拢；darker(float factor = 0.3f) 各通道乘 (1 - factor)；运算符 ==、!=。

## 5 行为详解

rect::contains 排除右边界与下边界。两个相邻矩形刚好贴边时，贴边线上的点只属于左侧或上侧矩形，命中测试不会出现双归属。

intersects 用面积重叠判定，贴边不算相交。intersect 在 left 小于 right 且 top 小于 bottom 时返回重叠矩形，否则返回默认构造的零值 rect（x、y、width、height 全 0），调用方无法用 (0,0,0,0) 区分真实重叠结果，需先查 intersects 或看 width、height 是否为正。

color::from_hex 的解析分支以 0xFFFFFF 为界：大于它按 0xRRGGBBAA 拆出四个通道，否则按 0xRRGGBB 解析并置 alpha 为 255。写八位十六进制时必须保证数值大于 0xFFFFFF，高字节为 0 的写法（例如 0x001E1E80）会掉进六位分支，被解释成 RGB(0x1E1E80) 加不透明 alpha。

color::from_float 用 static_cast<uint8_t>(分量 * 255.0f) 直接转换，不 clamp 也不四舍五入。传入 1.2 或 -0.1 这类越界值时，结果由浮点到整数的截断规则决定，不能假定饱和到 0 或 255。

lighter 的混合方向是每通道加 (255 - 通道) * factor 并钳到 255，factor 为 0 时原样返回。darker 是线性缩小，factor 为 1 时得纯黑（alpha 不变）。

ui_config 中 min_width、max_width 等约束字段为 0 时的解释权在各后端适配器，本文件不定义语义。render_backend 的注释指明 sdl2 是默认且全功能的选择，opengl 走 RHI GL 路径。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例演示几何运算与颜色构造。示例未编译运行。

```cpp
#include "UI/Window/core/ui_types.h"

using namespace ui;

rect panel(10, 10, 200, 100);
rect child(150, 60, 100, 80);

bool hit = panel.contains(209, 109);        // true
bool overlap = panel.intersects(child);     // true
rect shared = panel.intersect(child);       // {150, 60, 60, 50}
rect wide = panel.inflate(4, 4);            // {6, 6, 208, 108}

color brand = color::from_hex(0x1E1E80FF);  // 八位：RGBA
color bg = color::from_hex(0x1E1E1E);       // 六位：不透明
color soft = bg.lighter(0.2f);
color line = brand.with_alpha(128);
```

## 8 常见问题

**为什么右边缘上的坐标点不命中？** contains 用的是 [x, x + width) 半开区间，右边界像素属于 x + width 起的下一个矩形。拖拽手柄、贴边吸附等逻辑按此设计。

**from_hex 传 0x00FF0080 想要半透明色，为什么颜色不对？** 0x00FF0080 的数值是 16711808，小于 0xFFFFFF（16777215），掉进六位分支，被解释成 RGB(0xFF0080) 加不透明 alpha。八位写法必须让数值大于 0xFFFFFF，例如 0xFF0080FF；更稳妥的做法是直接调用 from_rgba(0xFF, 0x00, 0x80, 0xFF)，绕开分支歧义。

**vulkan 后端能直接用吗？** 不能。ui_backend_type::vulkan 在枚举里标注为预留，配套适配器未实现。

**control_type::custom 是什么？** 注释说明它是实验槽位，同一时间只能被一个实现注册占用。新控件应基于 canvas 或新增独立 control_type，不要占用 custom。

**为什么新控件（如 property_grid）的枚举插在 custom 前面？** `custom` 是单槽位实验槽位，插在它后面可以保证不改变 custom 的既有相对位置语义与历史取值顺序（先例：`canvas` 也是插在 `custom` 前）。新控件一律新增独立枚举值，禁止占用 `custom`。

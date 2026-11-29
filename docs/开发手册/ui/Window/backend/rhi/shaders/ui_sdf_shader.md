# ui_sdf_shader 模块手册

> 模块文件：include/UI/Window/backend/rhi/shaders/ui_sdf_shader.h
> 职责：SDF 圆角矩形着色器源码常量，程序化绘制填充与边框
> 交叉链接：[ui_main_shader.md §4](ui_main_shader.md)、[ui_sdf_text_shader.md §4](ui_sdf_text_shader.md)、[../rhi_ui_renderer.md §5](../rhi_ui_renderer.md)

ui_sdf_shader.h 用有符号距离场在片元阶段算圆角矩形，不依赖纹理。GLSL 与 HLSL 各一套，顶点阶段与 [ui_main_shader.md](ui_main_shader.md) 同构。

> ⚠️ 使用前须知：HLSL 顶点着色器把 u_projection 声明为 row_major，ui_main_shader 的同名矩阵没有 row_major 修饰，两个文件的布局约定不一致；抗锯齿过渡带固定为 1 像素宽（smoothstep(-1, 0, dist)），不可配置。
>
> **覆盖率方向（本轮修正，历史缺陷）**：旧实现的边框分支写作 `border_factor = smoothstep(-1.0, 0.0, dist)`，而距离场约定**内部为负**、外部为正，于是 `dist < 0` 落在 smoothstep 下界之外被夹到 0 ⇒ **填充区整体 alpha = 0**，只有紧贴边界约 1 像素的一圈会上屏。这就是「圆角矩形填充大面积缺墨」的根因，曾迫使控件侧（`property_grid` 工具栏按钮、`dropdown` 弹层）额外用 `draw_rect` 补底衬。现在两个分支统一为 `cov_outer = 1.0 - smoothstep(-1.0, 0.0, dist)`。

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

几何三角化的圆角矩形在大半径下顶点多、边缘锯齿明显。SDF 方案把圆角判定放进片元着色器：顶点只画一个四边形，片元按到圆角矩形边界的距离做填充、边框和抗锯齿。rhi_ui_renderer 的 draw_sdf_rounded_rect 用它替代三角化路径。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/shaders/ui_sdf_shader.h"
```

只依赖 string。命名空间 ui::rhi_shaders。

## 3 类型定义

无类定义。

## 4 API 参考

| 名称 | 说明 |
|------|------|
| `k_ui_sdf_vs_glsl` | GLSL 顶点着色器，与 ui_main 同构（a_position、a_tex_coord、a_color、u_projection）。 |
| `k_ui_sdf_fs_glsl` | GLSL 片元着色器。uniform：u_rect(vec4: x,y,w,h)、u_radius、u_color、u_border_width、u_border_color。 |
| `ui_sdf_combined_glsl()` | "#vertex\n" 加顶点源码加 "\n#fragment\n" 加片元源码。 |
| `k_ui_sdf_vs_hlsl` | HLSL 顶点着色器，cbuffer b0，u_projection 声明为 row_major float4x4。 |
| `k_ui_sdf_fs_hlsl` | HLSL 片元着色器，cbuffer b0：u_rect、u_radius、u_border_width、u_pad0、u_color、u_border_color。 |

## 5 行为详解

片元阶段把插值 UV 映射到 [-1, 1]，乘半尺寸得到相对矩形中心的坐标，交给 sdRoundedBox(p, half_size, r) 求距离。sdRoundedBox 是标准的圆角盒距离函数（q = abs(p) - b + r；min(max(q.x,q.y),0) + length(max(q,0)) - r）。距离单位为**像素**，内部为负、外部为正。

### 5.1 覆盖率（填充算法）

```
cov_outer = 1.0 - smoothstep(-1.0, 0.0, dist)   // 内部 ⇒ 1，边界 1px 反走样后 ⇒ 0
```

- **无边框模式**（`u_border_width == 0`）：`frag = vec4(u_color.rgb, u_color.a * cov_outer) * v_color`。
- **边框模式**（`u_border_width > 0`）：先算内缩一个边框宽的填充覆盖率
  `cov_fill = min(1.0 - smoothstep(-1.0, 0.0, dist + u_border_width), cov_outer)`，
  边框环覆盖率 `cov_border = cov_outer - cov_fill`（恒 `>= 0`，两者是**差集**关系，
  不会像旧实现那样用 `mix()` 把两层颜色混脏）。
  随后按 fill-over-border 做直通 alpha 合成，与管线的 `src_alpha / 1-src_alpha` 混合一致：

```
a_fill   = u_color.a * cov_fill
a_border = u_border_color.a * cov_border
out_a    = a_fill + a_border * (1 - a_fill)
premul   = u_color.rgb * a_fill + u_border_color.rgb * a_border * (1 - a_fill)
out_rgb  = out_a > 0 ? premul / out_a : 0
frag     = vec4(out_rgb, out_a) * v_color
```

GLSL 与 HLSL 变体逐行同式，改动必须两边同步。

### 5.2 抗锯齿带宽

抗锯齿带写死为距离 0 附近的一像素过渡（`smoothstep(-1.0, 0.0, ...)`），分辨率或 DPI 提高后该带相对变窄。

### 5.3 对比度基线（暗底浅字）

按钮 / 弹层等控件在暗色基调下使用「暗底浅字」。以 `property_grid` 工具栏按钮为例：
按钮填充 `#2B3540`，文字 `#E9F0F6`。按 WCAG 2.x 相对亮度公式计算对比度
（`(L_light + 0.05) / (L_dark + 0.05)`，sRGB 通道先线性化）：

| 底色 | 字色 | 对比度 | 判定 |
|---|---|---|---|
| `#2B3540` 按钮可用态 | `#E9F0F6` | **10.83 : 1** | 达标（AA 大文本门槛 3:1、AA 正文 4.5:1） |
| `#222930` 按钮禁用态 | `#8593A0` | **4.68 : 1** | 达标（禁用态按 AA 正文口径） |

> **2026-11-29 更正（修复轮 P3）**：禁用态一格早前记 4.59:1，按本节公式直算为
> **4.68:1**（质量轮独立复算同值），系早前计算误差、**非口径差异**；两值均达标。

实测口径见 [../rhi_ui_renderer.md §6](../rhi_ui_renderer.md)：先取按钮矩形内出现次数最多的
颜色作为「实际底色」，再取亮度最高的文字像素作「实际字色」，两相比较。修复前由于
填充缺墨，实测对比度只有约 **4.4 : 1**（底色被未绘制的暗色冲淡；该值的原图已随
`%TEMP%\uirhi_batch` 清理丢失、不可复算，见 [../rhi_ui_renderer.md §6.0](../rhi_ui_renderer.md)），
修复后回升到 10.8 : 1。

### 5.4 矩阵布局问题

与 [ui_main_shader.md §5](ui_main_shader.md) 相同但表现相反：本文件 HLSL 顶点声明 row_major float4x4 u_projection，ui_main 的 HLSL 则用无修饰的 float4x4 并以注释称其按列主序解读。同一 C++ 端投影矩阵喂给两个着色器会得到不同的变换结果，接入时必须统一（DX12 路径目前以实测为准）。

> 注：GL 路径上 SDF 圆角仅在 `m_sdf_shader_valid` 为真且非 RHI-only 模式时启用；
> RHI-only（DX12）模式本模块的 `draw_sdf_rounded_rect` 直接守卫降级为几何三角化
> 路径（见 [../rhi_ui_renderer.md §5](../rhi_ui_renderer.md) 的圆角几何一节），
> 因此本文件的 HLSL 变体当前不参与 UI 出图。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例取组合源码构建 SDF 管线。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/shaders/ui_sdf_shader.h"

void build_sdf_pipeline() {
    std::string src = ui::rhi_shaders::ui_sdf_combined_glsl();
    (void)src;

    // uniform 约定：u_rect = {x, y, w, h}，u_radius 为像素半径
    // u_border_width = 0 表示无边框
}
```

## 8 常见问题

**圆角矩形只画出一圈轮廓、内部是透明的？** 覆盖率方向写反了。距离场内部为负，必须用 `1.0 - smoothstep(-1.0, 0.0, dist)`；直接写 `smoothstep(-1.0, 0.0, dist)` 会让 `dist < 0` 被夹成 0 ⇒ 填充区 alpha = 0。这是本模块历史缺陷的形态，参见本文开头须知。

**边框粗细不受控或边缘糊？** 抗锯齿带是一像素固定值，边框宽度按像素在距离场里累加。高 DPI 下请按缩放因子换算 u_border_width 与 u_radius。

**边框与填充的交界发脏（半透明时尤其明显）？** 说明用了 `mix()` 叠色。正确做法是算两个覆盖率之差 `cov_border = cov_outer - cov_fill`，再做 fill-over-border 的 alpha 合成（§5.1）。

**DX12 下圆角矩形位置不对？** 核对投影矩阵主序。本文件 HLSL 用 row_major，与 ui_main_shader 的声明不一致，两者需统一后验证。注意 RHI-only（DX12）路径当前不走本 SDF 着色器，而是降级为几何三角化。

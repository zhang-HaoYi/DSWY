# ui_sdf_shader 模块手册

> 模块文件：include/UI/Window/backend/rhi/shaders/ui_sdf_shader.h
> 职责：SDF 圆角矩形着色器源码常量，程序化绘制填充与边框
> 交叉链接：[ui_main_shader.md §4](ui_main_shader.md)、[ui_sdf_text_shader.md §4](ui_sdf_text_shader.md)、[../rhi_ui_renderer.md §5](../rhi_ui_renderer.md)

ui_sdf_shader.h 用有符号距离场在片元阶段算圆角矩形，不依赖纹理。GLSL 与 HLSL 各一套，顶点阶段与 [ui_main_shader.md](ui_main_shader.md) 同构。

> ⚠️ 使用前须知：HLSL 顶点着色器把 u_projection 声明为 row_major，ui_main_shader 的同名矩阵没有 row_major 修饰，两个文件的布局约定不一致；抗锯齿过渡带固定为 1 像素宽（smoothstep(-1, 0, dist)），不可配置。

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

片元阶段把插值 UV 映射到 [-1, 1]，乘半尺寸得到相对矩形中心的坐标，交给 sdRoundedBox(p, half_size, r) 求距离。sdRoundedBox 是标准的圆角盒距离函数（q = abs(p) - b + r；min(max(q.x,q.y),0) + length(max(q,0)) - r）。

边框模式（u_border_width 大于 0）：外圈为边框色，内圈（dist 加边框宽度）为填充色，border_factor 与 fill_factor 两层 smoothstep 混合，alpha 乘 border_factor。无边框模式：alpha 为 1 减 smoothstep(-1, 0, dist)，只做填充抗锯齿。两个模式的输出都再乘顶点色 v_color，调用方可用顶点色做整体染色。

抗锯齿带写死为距离 0 附近的一像素过渡（smoothstep(-1.0, 0.0, ...)），分辨率或 DPI 提高后该带相对变窄。

矩阵布局问题与 [ui_main_shader.md §5](ui_main_shader.md) 相同但表现相反：本文件 HLSL 顶点声明 row_major float4x4 u_projection，ui_main 的 HLSL 则用无修饰的 float4x4 并以注释称其按列主序解读。同一 C++ 端投影矩阵喂给两个着色器会得到不同的变换结果，接入时必须统一（DX12 路径目前以实测为准）。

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

**边框粗细不受控或边缘糊？** 抗锯齿带是一像素固定值，边框宽度按像素在距离场里累加。高 DPI 下请按缩放因子换算 u_border_width 与 u_radius。

**DX12 下圆角矩形位置不对？** 核对投影矩阵主序。本文件 HLSL 用 row_major，与 ui_main_shader 的声明不一致，两者需统一后验证。

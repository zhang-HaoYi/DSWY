# ui_sdf_text_shader 模块手册

> 模块文件：include/UI/Window/backend/rhi/shaders/ui_sdf_text_shader.h
> 职责：SDF 文本着色器源码常量，对字形图集做距离场反走样
> 交叉链接：[ui_sdf_shader.md §4](ui_sdf_shader.md)、[../glyph_atlas.md §5](../glyph_atlas.md)、[../rhi_ui_font_impl.md §5](../rhi_ui_font_impl.md)

ui_sdf_text_shader.h 只提供片元阶段，顶点阶段直接复用 [ui_sdf_shader.md](ui_sdf_shader.md) 的常量。字形图集按 SDF 存储（alpha 通道是距离值），片元按 u_sdf_scale 做 smoothstep 得到边缘覆盖率。

> ⚠️ 使用前须知：SDF 字形要求图集以距离场格式生成（rhi_ui_font_impl 的 SDF 模式），普通灰度字形直接用会出现实心方块或糊边；u_sdf_scale 是唯一的清晰度调节旋钮，过小导致笔画变粗粘连。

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

SDF 文本的优势是字形图集分辨率有限时仍能平滑缩放。图集纹素存的不是覆盖率而是到字形边缘的距离，片元用阈值 0.5 加对称过渡带还原覆盖率。本文件就是这个还原过程的着色器，配对的图集生成见 [../glyph_atlas.md](../glyph_atlas.md)，SDF 位图生成见 [../rhi_ui_font_impl.md §5](../rhi_ui_font_impl.md) 的 generate_sdf。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/shaders/ui_sdf_text_shader.h"
```

依赖 string 与 ui_sdf_shader.h（复用顶点常量）。

## 3 类型定义

无类定义。

## 4 API 参考

| 名称 | 说明 |
|------|------|
| `k_ui_sdf_text_fs_glsl` | GLSL 片元着色器。uniform：u_texture(sampler2D)、u_sdf_scale(float)。采样 alpha 通道作距离值。 |
| `ui_sdf_text_combined_glsl()` | "#vertex\n" 加 k_ui_sdf_vs_glsl 加 "\n#fragment\n" 加本片元源码。 |
| `k_ui_sdf_text_fs_hlsl` | HLSL 片元着色器，t0 纹理、s0 采样器、cbuffer b0: u_sdf_scale 加 3 个填充浮点。 |

## 5 行为详解

片元逻辑两端一致：dist = texture(u_texture, uv).a；alpha = smoothstep(0.5 - u_sdf_scale, 0.5 + u_sdf_scale, dist)；输出 rgb 取顶点色，a 为顶点 alpha 乘 alpha。顶点阶段不换，颜色插值照旧。

u_sdf_scale 控制过渡带半宽：值越大边缘越软（笔画视觉变粗），值越小边缘越锐（锯齿风险增加）。它没有物理单位，按图集的 spread 与缩放比经验调参。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例构建 SDF 文本管线并设置缩放因子。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/shaders/ui_sdf_text_shader.h"

void build_text_pipeline() {
    std::string src = ui::rhi_shaders::ui_sdf_text_combined_glsl();
    (void)src;

    float sdf_scale = 0.12f;   // 过渡带半宽，按图集 spread 调参
    (void)sdf_scale;
}
```

## 8 常见问题

**文字变成实心方块？** 字形图集不是 SDF 格式。需在 rhi_ui_font_impl 开启 SDF 模式（set_sdf_mode(true)）并确保图集走 generate_sdf 生成。

**文字边缘发虚或笔画粘连？** u_sdf_scale 过大。逐步减小并对照图集 spread 验证；极端缩放下要重新生成更大 spread 的距离场。

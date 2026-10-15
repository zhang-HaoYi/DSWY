# ui_main_shader 模块手册

> 模块文件：include/UI/Window/backend/rhi/shaders/ui_main_shader.h
> 职责：UI 主批渲染着色器源码常量，覆盖矩形、纹理四边形与字形图集的统一渲染
> 交叉链接：[ui_sdf_shader.md §3](ui_sdf_shader.md)、[../rhi_ui_renderer.md §5](../rhi_ui_renderer.md)

ui_main_shader.h 是着色器源码的单一真源，按"一个阶段一个 inline const char*"的约定存放 GLSL 与 HLSL 两套变体，另有拼接函数供 RHI 设备路径使用。

> ⚠️ 使用前须知：GLSL 组合源码用 #vertex / #fragment 标记切分，旧的 #ifdef _FRAGMENT 守卫解析器不识别；文件头注释说 HLSL 投影矩阵是"行主序"，shader 代码内的注释说是"列主序"，两处描述互相矛盾，以 C++ 端实际传矩阵的布局为准。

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

UI 的矩形、纹理、字形走同一套图元批：顶点带位置、UV、颜色，片元把顶点色与纹理色相乘。ui_main_shader 承载这套渲染的着色器源码，GLSL 460 core 用于 OpenGL 路径，HLSL SM 5.0 用于 DX12 的 RHI-only 路径。圆角矩形与 SDF 文本另有专用着色器，见 [ui_sdf_shader.md](ui_sdf_shader.md) 与 [ui_sdf_text_shader.md](ui_sdf_text_shader.md)。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/shaders/ui_main_shader.h"
```

只依赖标准库 string。命名空间 ui::rhi_shaders。

## 3 类型定义

无类定义，只有常量与函数。

## 4 API 参考

| 名称 | 说明 |
|------|------|
| `k_ui_main_vs_glsl` | GLSL 460 顶点着色器。输入 a_position(vec2)、a_tex_coord(vec2)、a_color(vec4)，uniform u_projection(mat4)，输出 v_tex_coord、v_color。 |
| `k_ui_main_fs_glsl` | GLSL 片元着色器，输出 v_color * texture(u_texture, uv)。 |
| `ui_main_combined_glsl()` | 返回 "#vertex\n" + 顶点源码 + "\n#fragment\n" + 片元源码。 |
| `k_ui_main_vs_hlsl` | HLSL 顶点着色器，cbuffer b0 = u_projection，语义 POSITION0/TEXCOORD0/COLOR0，t0 为纹理。 |
| `k_ui_main_fs_hlsl` | HLSL 片元着色器，Texture2D t0 加 SamplerState s0，返回 input.color * 采样色。 |

## 5 行为详解

GLSL 与 HLSL 变体保持同一顶点布局与 uniform 语义：位置经 u_projection 变换到 NDC，UV 与颜色直通插值。HLSL 的 VSInput/PSInput 结构显式声明语义，cbuffer 绑定 b0，纹理 t0，采样器 s0。

存储约定（见头注释）：每个阶段一个常量，组合源码现场拼接。gl_shader::parse_shader_code 依赖 #vertex / #fragment 标记切分阶段，旧格式的 #ifdef _FRAGMENT 守卫不会被解析，属于历史缺陷，本文件已按新标记书写。

矩阵布局的矛盾点：文件头的 HLSL 注释写"行主序 mat4，与 GL 端 m_projection 一致"，而 k_ui_main_vs_hlsl 内部注释写"列主序（HLSL 默认）：C++ 端 m_projection 按 OpenGL 约定以列主序存储，平移在 m[12..15]"，并称 HLSL column_major 以相同方式解读。两种说法对同一段代码给出了相反的布局描述，接入 DX12 时以实测为准（见 [ui_sdf_shader.md §5](ui_sdf_shader.md) 中 row_major 声明的同类问题）。

## 6 旧版兼容接口

旧的 #ifdef _FRAGMENT 片段守卫格式已废弃，注释明确其不会被解析。

## 7 完整示例

以下示例把组合源码交给 RHI 着色器解析。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/shaders/ui_main_shader.h"

void build_shader() {
    std::string src = ui::rhi_shaders::ui_main_combined_glsl();
    // 交给 rhi::opengl::gl_shader::parse / gl_shader::parse_shader_code
    (void)src;

    const char* hlsl_vs = ui::rhi_shaders::k_ui_main_vs_hlsl;
    const char* hlsl_ps = ui::rhi_shaders::k_ui_main_fs_hlsl;
    (void)hlsl_vs; (void)hlsl_ps;
}
```

## 8 常见问题

**着色器解析器报找不到阶段标记？** 组合源码必须走 *_combined_glsl() 生成的 #vertex / #fragment 标记格式。手写旧式 #ifdef _FRAGMENT 守卫不会被识别。

**DX12 下矩形位置偏移或翻转？** 优先核对投影矩阵布局。本文件对 HLSL 矩阵主序的注释自相矛盾，需按 C++ 端 m_projection 的实际存储约定（列主序、平移在 m[12..15]）统一。

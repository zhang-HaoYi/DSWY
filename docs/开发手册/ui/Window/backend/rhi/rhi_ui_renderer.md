# rhi_ui_renderer 模块手册

> 模块文件：include/UI/Window/backend/rhi/rhi_ui_renderer.h
> 实现文件：src/ui_rhi/rhi_ui_renderer.cpp
> 职责：RHI 后端的 ui_renderer 实现，图元批渲染（直接 GL 路径与 RHI-only 路径双模式）
> 交叉链接：[../../core/ui_renderer.md §4](../../core/ui_renderer.md)、[shaders/ui_main_shader.md §5](shaders/ui_main_shader.md)、[rhi_ui_context.md §5](rhi_ui_context.md)

rhi_ui_renderer 是 UI 渲染的执行体。默认走直接 GL 调用（PIMPL 隐藏 GL 类型），注入 rhi::device 后切换到 RHI-only 模式，为 DX12 出图（里程碑 A 已接通 RTV、barrier、SRV 根参数）。批处理、裁剪栈、SDF 着色器都在这里落地。

> ⚠️ 使用前须知：RHI-only 模式下不得触碰裸 GL（DX 窗口无 GL 上下文，触碰即访问违例）；draw_circle 的 border 参数在头文件签名里被注释为未使用；DX 纹理注册表只增不减，destroy_texture 仅尽力反注册，查不到句柄时回退白纹理。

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

控件的每个绘制调用在这里变成顶点与索引，按批次刷给 GPU。两条路径共享同一套命令接口：直接 GL（OpenGL 窗口）与 RHI-only（DX12 等无 GL 上下文的窗口）。SDF 圆角矩形与 SDF 文本用专用着色器，其余走主批着色器。

## 2 引入方式与依赖

```cpp
#include "UI/Window/backend/rhi/rhi_ui_renderer.h"
```

依赖 ../../core/ui_renderer.h、ui_types.h、rhi_ui_texture_impl.h、rhi/utils/utf8.h、rhi/device.h、rhi/resources.h 与 memory、vector、stack、string、unordered_map、cstdio。GL 状态 PIMPL（ui_renderer_opengl_state）在 .cpp 定义。

## 3 类型定义

| 类型 | 说明 |
|------|------|
| `rhi_ui_vertex` | x、y、u、v（float）加 rgba（uint8_t）。 |
| `rhi_rendering_resources` | RHI 资源集合：vertex/fragment shader、pipeline、pipeline_layout、render_pass、vertex/index buffer、command_pool/buffer，valid 标志。 |
| `rhi_ui_renderer` | ui_renderer 实现。 |

## 4 API 参考

### 4.1 生命周期与帧

| 函数 | 说明 |
|------|------|
| `bool initialize(int w, int h)` | 直接 GL 路径初始化。 |
| `bool initialize(int w, int h, rhi::device*)` | RHI-only 模式（device 非空时置 m_rhi_only_mode）。 |
| `void shutdown()` / `resize(w, h)` | 关闭与尺寸变更。 |
| `begin_frame()` / `end_frame()` / `clear(const color&)` | 帧起止与清屏。 |
| `void set_clear_color(const color&)` | DX12 RHI-only 清屏色（GL 忽略）。 |
| `bool rhi_output_ready() const` | RHI-only 出图链路是否接通（里程碑 A 已通）。 |

### 4.2 绘制命令

实现 [../../core/ui_renderer.md §4](../../core/ui_renderer.md) 的全部命令：set_blend_mode、draw_rect、draw_text、draw_texture、draw_image、draw_line、draw_circle、draw_rounded_rect、draw_shadow、draw_gradient_rect、draw_path、draw_icon（基类默认空实现未覆盖）、begin_batch、end_batch、flush。

| 函数 | 说明 |
|------|------|
| `get_draw_call_count()/get_vertex_count()/reset_stats()` | 统计。 |
| `push_scissor(rect)/pop_scissor()/get_current_scissor()` | 裁剪栈，空栈返回视口矩形。 |
| `create_texture(w, h, data = nullptr)` | 返回 unique_ptr<ui_texture>，调用方持有。 |
| `destroy_texture(ui_texture*)` | 销毁并尽力反注册 DX 纹理句柄。 |

## 5 行为详解

初始化分叉：无 device 走直接 GL（create_shader_program、create_buffers 建 GL 资源）；有 device 走 initialize_rhi_resources 建 RHI 管线（按设备后端选 GLSL 或 HLSL 源码），此后禁止裸 GL 调用。两种模式共用 m_vertices、m_indices 与 flush_batch/flush_batch_rhi 的分发。

批处理：begin_batch 置 m_in_batch，绘制命令写进顶点/索引缓冲，end_batch 或 flush 触发提交。DX12 路径是全帧一个命令列表、末尾统一提交（m_dx_cmd_recording），且每帧首批才 clear（m_dx_frame_cleared），避免多批次互相抹除。

DX12 纹理跟踪：m_dx_tex_registry 把原生句柄（ID3D12Resource*）映射到 rhi::texture*，注释明确"只增不减；destroy_texture 尽力反注册。查不到 ⇒ 回退白纹理，不崩溃"。m_dx_white_tex 是 1x1 白纹理，供无纹理的矩形、渐变、圆角采样。

SDF 路径：draw_sdf_rounded_rect 在着色器可用时单 drawcall 绘制（m_sdf_shader_valid），不可用时回退 add_rounded_rect_vertices 三角化。文本 SDF 走 m_sdf_text_shader（m_sdf_text_shader_valid）。着色器初始化失败不影响主批。

裁剪栈用 std::stack<rect>，push 时立即 apply_scissor，pop 恢复上层或清空。get_current_scissor 空栈返回 {0, 0, m_current_width, m_current_height}（视口），与 [mock_renderer.md §5](../../core/mock_renderer.md) 恒返回零矩形的行为不同。

统计口径：draw_rect、纹理、文本各计 1 次 draw call 与 4 顶点；draw_shadow 按 elevation 计数；draw_gradient_rect 计 width*height 顶点。reset_stats 只清两个计数。

## 6 旧版兼容接口

无。

## 7 完整示例

以下示例在 RHI-only 模式下画一个圆角矩形。示例未编译运行。

```cpp
#include "UI/Window/backend/rhi/rhi_ui_renderer.h"

void draw(ui::rhi_ui_renderer& r, ui::rhi::device* dev) {
    r.initialize(1280, 720, dev);      // RHI-only
    r.begin_frame();
    r.set_clear_color(ui::color(30, 30, 30, 255));

    r.begin_batch();
    r.draw_rounded_rect(ui::rect(40, 40, 200, 120), 8,
                        ui::color::from_hex(0x223344));
    r.end_batch();

    r.end_frame();
    (void)r.rhi_output_ready();
}
```

## 8 常见问题

**DX12 窗口上一画就崩？** RHI-only 模式里出现了裸 GL 调用。检查是否误走了 initialize(w, h) 无设备版本，或自定义绘制绕过本类直接调 GL。

**纹理画成纯白？** DX 句柄没注册进 m_dx_tex_registry（destroy 后残留句柄或外部纹理未注册），回退了白纹理。用 create_texture 或 register_dx_texture 登记。

**统计顶点数怎么算的？** 每命令按固定口径累加（矩形 4、渐变 width*height），不是 GPU 真实顶点数。

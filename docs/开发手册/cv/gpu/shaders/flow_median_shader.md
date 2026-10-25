# flow_median_shader 手册

> 模块文件：`include/CV/gpu/shaders/flow_median_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：rg16f 二维向量场 3×3 中值滤波计算着色器（GLSL + HLSL 双变体）。R8 新增，R13 泛化命名。
> 交叉链接：[optical_flow_shader.md](./optical_flow_shader.md)、[flow_consistency_shader.md](./flow_consistency_shader.md)、[frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ R13 起本算子对任意 rg16f 场通用：光流场、R13 的可见性图（`x=vis_fwd`/`y=vis_bwd`）均适用。代码无"仅光流"硬编码语义，仅注释曾写死"光流"。改造时勿加硬编码。

目录：
1. [职责](#1)
2. [binding 布局](#2)
3. [push constant 布局](#3)
4. [线程映射](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)

<a id="1"></a>
## 1. 职责

3×3 邻域中值滤波 rg16f 二维向量场（edge-preserving 去噪）。

| 项 | 说明 |
|---|---|
| 中值 | x/y 两分量各自独立取中值：9 个采样的 x 分量做 9 元素插入排序升序取中间元素（索引 4），y 分量同样独立排序取中值 |
| 分量独立 | 两分量排序互不影响（与"对 9 个 vec2 按 x 排序取中、按 y 排序取中"语义一致，实现取分量独立排序这一最简清晰形式） |
| 动机（R8） | 块匹配光流为整数量化 + 每像素独立 SAD，存在孤立噪点，经 warp 双线性采样放大后表现为边缘抖动；中值滤波保边去噪后的光流再进 warp |
| R13 扩展 | 亦用于可见性图 `visMap`（⑦¾ 批）：消除遮挡边界逐像素 vis 跳变 |
| 边界 | 邻域采样 clamp 到整图边界 `[0, width-1] × [0, height-1]`（注意是整图边界不是 tile 边界） |
| 输出 | 中值后的 `vec2` 经 rg16f 存储（GLSL 写 `vec4(median, 0, 1)`，HLSL 直接写 `float2`） |
| 精度（R2） | FP16 存储、FP32 计算，带宽减半 |
| tile 窗口切分 | 只处理 `[tile_offset, tile_end)` 窗口内的输出像素，tile 覆盖整图时与整图单次 dispatch 完全等价 |

使用时机（R8）："只对 L0 最终层做一次，中间层不做，省成本。" R13 起对可见性图同样在最终层做一次。

常量定义：

```cpp
inline const char* k_flow_median_glsl = R"(#version 430 ...)";
inline const char* k_flow_median_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_flow_median_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `src_flow` | rg16f | 可读不写 | 输入向量场 |
| `binding = 1` | `dst_flow` | rg16f | writeonly | 输出向量场 |

HLSL：`u0 = src_flow`、`u1 = dst_flow`。

DX12 侧 `src_flow` 为 `R16G16_FLOAT` UAV load，依赖可选特性 `TypedUAVLoadAdditionalFormats`（与 [optical_flow_shader.md](./optical_flow_shader.md) refine、[flow_upsample_shader.md](./flow_upsample_shader.md) 读流同一约束）。

<a id="3"></a>
## 3. push constant 布局

6 个全 `int`，无 float 参数。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 向量场整图宽（邻域采样 clamp 边界） |
| `1_1` | `height` | int | 向量场整图高 |
| `1_2` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_3` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_4` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_5` | `tile_end_y` | int | tile 右下开区间边界 Y |

HLSL `cbuffer b0`（`FlowMedianParams`）6 个 int 同序。

约束：`width/height` 是向量场整图尺寸（邻域采样 clamp 边界）；`tile_end` 须与整图边界取 `min`；tile 宽高 `<= 0` 时调用方回退整图单 tile。

<a id="4"></a>
## 4. 线程映射

| 项 | 值 |
|---|---|
| `local_size` | 16×16（HLSL `[numthreads(16,16,1)]`） |
| 全局 ID | 每输出像素一个 |
| 坐标 | `coord = tile_offset + 全局 ID` |
| 早退 | `coord.x >= tile_end_x` 或 `coord.y >= tile_end_y` 直接返回 |

16×16（逐像素，无块匹配共享内存），与 [frame_blend_shader.md](./frame_blend_shader.md)、[motion_compensate_shader.md](./motion_compensate_shader.md) 一致。

<a id="5"></a>
## 5. 行为详解

### 5.1 分量独立中值

9 个采样（3×3 邻域）的 x 分量做插入排序升序取索引 4（中位数），y 分量同样独立排序取中值。两分量排序互不影响。

源码注释（`median9`）："与'对 9 个 vec2 按 x 排序取中、按 y 排序取中'语义一致，实现取分量独立排序这一最简清晰形式。"

### 5.2 边界 clamp

邻域采样 clamp 到**整图边界** `[0, width-1] × [0, height-1]`（不是 tile 边界）。这与 [optical_flow_shader.md](./optical_flow_shader.md)、[motion_compensate_shader.md](./motion_compensate_shader.md) 的 clamp 逻辑一致，保证 tile 切分不影响结果。

### 5.3 使用时机

| 场景 | 调用点 | 说明 |
|---|---|---|
| 光流场（R8） | `generate_interpolated_frame` 的 GL 批处理第③批 | 只对 L0 最终层做一次，中间层不做（省成本） |
| 可见性图（R13） | DX12 合并路径的 ⑦¾ 批 | 消除遮挡边界逐像素 vis 跳变 |
| 单算子光流（R8） | `compute_optical_flow` 的 GL 路径 | `config.apply_median` 为真时 |

`config.apply_median` 控制光流场的中值滤波；可见性图的中值滤波由 `config.occlusion_aware` 间接控制（DX12 合并路径固定做）。

### 5.4 与 CPU 侧的对比

CPU 侧无独立的中值滤波实现（`interpolation::frame_interpolation` 的 CPU 路径不做中值）。GPU 独有能力。

<a id="6"></a>
## 6. 完整示例

本 shader 由 `compute_optical_flow` 与 `generate_interpolated_frame` 的光流链自动调用，门面不直接暴露。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl =
        CV::gpu::shaders::get_flow_median_shader(gpu_backend_type::opengl);
    const char* hlsl =
        CV::gpu::shaders::get_flow_median_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);

    // push constant：6 个全 int
    int pc[6] = {
        1280, 720,            // width, height（整图，邻域 clamp 边界）
        0, 0, 1280, 720       // tile_offset_x/y, tile_end_x/y
    };
    std::printf("push constant ints: %d\n", 6);
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：能用于可见性图吗？**
能（R13 起泛化命名，§1）。`x=vis_fwd`/`y=vis_bwd` 的 rg16f 场与光流场同构，中值滤波语义相同。

**Q2：为什么只对 L0 最终层做？**
省成本（§5.3）。中间层的光流是 refine 的初值，噪点会被 refine 修正，无需额外滤波。

**Q3：`apply_median` 开关影响什么？**
光流场的中值滤波（§5.3）。可见性图的中值滤波由 DX12 合并路径固定做，不受此开关控制。

**Q4：中值滤波会让光流变平滑吗？**
保边去噪（§1）。3×3 中值对孤立噪点有效，但不平滑边缘。要平滑需用高斯或双边滤波（本 shader 不提供）。

**Q5：x/y 分量独立排序的语义。**
对 9 个 `vec2` 分别按 x 排序取中、按 y 排序取中（§5.1）。与"对 9 个 vec2 按 x 排序后取整个 vec2"不同（后者会保留 x 中位数对应的原始 y）。工程内取前者（分量独立）。

**Q6：`src_flow` 与 `dst_flow` 能是同一纹理吗？**
不能。同一纹理读写冲突（无 double buffer）。上层用 ping-pong 双纹理（[../gpu_backend.md](../gpu_backend.md) §5.2）。

**Q7：`TypedUAVLoadAdditionalFormats` 不支持会怎样？**
`src_flow`（`R16G16_FLOAT`）的 UAV load 静默返回 0，输出全 0。调用方按同一 flag 门控（§2）。

**Q8：中值滤波的邻域是 3×3 还是 5×5？**
固定 3×3（§1）。要更大邻域需改造着色器。

**Q9：`local_size` 是 16×16 还是 8×8？**
16×16（逐像素，§4）。

**Q10：能用于 rgba8 向量场吗？**
不能。本 shader 针对 rg16f（二维向量场）。rgba8 的中值滤波需另写。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| `src_flow` 与 `dst_flow` 同纹理无校验 | 同一纹理读写冲突，未定义行为 |
| 分量独立中值的语义选择 | 工程内取"分量独立"（§5.1），与"整体 vec2 中位数"语义不同，是否符合产品预期需确认 |
| 仅 3×3 邻域 | 固定，无参数化。要更大邻域需改造 |

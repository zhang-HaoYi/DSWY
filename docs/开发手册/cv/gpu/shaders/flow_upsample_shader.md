# flow_upsample_shader 手册

> 模块文件：`include/CV/gpu/shaders/flow_upsample_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：光流初值上采样计算着色器（GLSL + HLSL 双变体）。**单文件含两个着色器对**：金字塔层间 2× 上采样（R5）与倍率自适应上采样（R1）。
> 交叉链接：[optical_flow_shader.md](./optical_flow_shader.md)、[flow_median_shader.md](./flow_median_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ 一个文件、四个常量、两个选择器。`get_flow_upsample_shader` 取 2× 专用变体，`get_flow_upsample_scale_shader` 取倍率自适应变体。两者的 binding 与 push constant **完全一致**（§2、§3），差异只在采样坐标与幅值缩放数学（§5.2）。改造时勿混用。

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

本文件含两套着色器：

### 1.1 金字塔层间 2× 上采样（`k_flow_upsample_glsl` / `k_flow_upsample_hlsl`，R5）

上层（低分辨率）光流双线性上采样 ×2 为本层 refine 的初值流，替代原 CPU 侧 `readback → cv::resize ×2 → upload` 的层间往返（层间不再需要 CPU 读回/上传）。

| 项 | 说明 |
|---|---|
| 采样坐标 | `src = coord * 0.5`（本层像素对应上层坐标） |
| 双线性 | `floor` 得整数邻域 `p0`、`f = fract`，`result = mix(mix(v00, v10, f.x), mix(v01, v11, f.x), f.y)` |
| 4 邻域边界 | clamp 到 `[0, src_width-1] × [0, src_height-1]` |
| 值 ×2 | 上层位移对应本层分辨率翻倍（与 CPU 路径 `initial_flow *= 2.0` 一致） |
| 精度（R2） | `src`/`dst` 均 rg16f，FP16 存储、FP32 计算，带宽减半 |
| DX12 特性 | `R16G16_FLOAT` 与 `R32G32_FLOAT` 同属可选特性 `TypedUAVLoadAdditionalFormats` 的保证范围，调用方按同一 flag 门控（不支持时入口强制 `levels==1`，本 shader 不被调度） |

### 1.2 倍率自适应上采样（`k_flow_upsample_scale_glsl` / `k_flow_upsample_scale_hlsl`，R1）

任意整数倍率上采样（`dst = src × k`，`k ∈ {2,4,8}`），金字塔顶层流 → 整图流。供 DX12 合并插帧 `low_res_backward` 的反向整图 upsample 批使用。

与 2× 专用算子的差异**仅采样坐标与幅值缩放数学**：

| 项 | 2× 专用（1.1） | 倍率自适应（1.2） |
|---|---|---|
| 采样坐标 | `s = coord * 0.5` | `s = (coord+0.5) × src/dst − 0.5`（像素中心对齐） |
| 值缩放 | ×2（固定） | ×`(dst/src)`（逐维独立），2× 时恰为 ×2 |
| 适用倍率 | 仅 2× | `k ∈ {2,4,8}`（任意整数倍） |
| binding / push constant / cbuffer / 线程映射 | 完全一致 | 完全一致 |

R1 修复的动机："2× 专用算子写死 `s = coord*0.5 / up*2.0`，`levels>=3` 时（src/dst 为 1/4、1/8）采样坐标错倍、流幅值应 ×dst/src 实仅 ×2，反向流全链被污染，故独立成算子，原金字塔 2× 路径不动（逐位不变）。"

常量定义：

```cpp
inline const char* k_flow_upsample_glsl / _hlsl          // R5 2× 专用
inline const char* k_flow_upsample_scale_glsl / _hlsl    // R1 倍率自适应
```

选择器：`get_flow_upsample_shader(backend)`、`get_flow_upsample_scale_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

两个变体完全一致。

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `src_flow` | rg16f | 可读不写 | 上层（低分辨率）光流 |
| `binding = 1` | `dst_flow` | rg16f | writeonly | 本层初值流（输出） |

HLSL：`u0 = src_flow`、`u1 = dst_flow`。

DX12 侧 `src_flow` 为 `R16G16_FLOAT` UAV load，依赖 `TypedUAVLoadAdditionalFormats`（与 [optical_flow_shader.md](./optical_flow_shader.md) refine、[flow_median_shader.md](./flow_median_shader.md) 读流同一约束）。

<a id="3"></a>
## 3. push constant 布局

两个变体完全一致，8 个全 `int`，无 float 参数。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `src_width` | int | 上层（低分辨率）流场宽 |
| `1_1` | `src_height` | int | 上层流场高 |
| `1_2` | `dst_width` | int | 本层输出宽 |
| `1_3` | `dst_height` | int | 本层输出高 |
| `1_4` | `tile_offset_x` | int | tile 左上角全局坐标 X（本层坐标系） |
| `1_5` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_6` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_7` | `tile_end_y` | int | tile 右下开区间边界 Y |

HLSL `cbuffer b0`（`FlowUpsampleParams`）8 个 int 同序。

约束（着色器注释）：

| 项 | 说明 |
|---|---|
| `dst ≈ src × 2`（2× 专用） | 逐维 `(d+1)/2` 的逆关系不要求精确，采样坐标一律按 `coord * 0.5 + clamp` 边界处理 |
| `dst = src × k`（倍率自适应） | `k ∈ {2,4,8}`，逐维独立 |
| `tile_offset` | 本层坐标系的全局坐标 |
| `tile_end` | 须与本层整图边界取 `min`；tile 宽高 `<= 0` 时调用方回退整图单 tile |

<a id="4"></a>
## 4. 线程映射

| 项 | 值 |
|---|---|
| `local_size` | 8×8（HLSL `[numthreads(8,8,1)]`） |
| 全局 ID | 每本层输出像素一个 |
| 坐标 | `coord = tile_offset + 全局 ID` |
| 早退 | `coord.x >= tile_end_x` 或 `coord.y >= tile_end_y` 直接返回 |

8×8 与块匹配类一致（[optical_flow_shader.md](./optical_flow_shader.md) 同为 8×8），与逐像素类的 16×16 区分（[../compute_shaders.md](../compute_shaders.md) §4.1）。

<a id="5"></a>
## 5. 行为详解

### 5.1 2× 专用变体的采样

`src = coord * 0.5`：本层坐标除 2 得上层坐标。双线性 4 邻域 clamp 到上层边界。值 ×2。

### 5.2 倍率自适应变体的采样

`s = (coord + 0.5) × src/dst − 0.5`（像素中心对齐），双线性 4 邻域 clamp 到上层边界。值 ×`(dst/src)`（逐维独立）。

| 倍率 | 采样坐标 | 值缩放 |
|---|---|---|
| 2× | `s ≈ coord * 0.5`（与 2× 专用近似，但有 0.5 中心偏移） | ×2 |
| 4× | `s ≈ coord * 0.25` | ×4 |
| 8× | `s ≈ coord * 0.125` | ×8 |

> ⚠️ 与 2× 专用变体的细微差异：中心对齐的 `+0.5/-0.5` 偏移让 2× 时结果与 2× 专用**接近但不逐位一致**。工程内两条路径用途不重叠（2× 专用走金字塔层间，倍率自适应走 `low_res_backward`），不对比。要复现金字塔 2× 路径的结果，必须用 2× 专用算子。

### 5.3 层间链路（R5）

原 CPU 路径：`readback → cv::resize ×2 → upload`（每层一次 CPU 往返）。R5 起用本 shader 在 GPU 上完成，层间不再读回上传。上层流在 GPU 上保持 rg16f，只在最终层读回一次（[../gpu_backend.md](../gpu_backend.md) §5.4）。

### 5.4 与 CPU 侧的对比

CPU 侧无独立的 upsample 实现（`interpolation::frame_interpolation` 的 CPU 路径直接 `cv::resize` 流场，值 ×2）。差异：

| 项 | GPU（本 shader） | CPU（`cv::resize`） |
|---|---|---|
| 格式 | rg16f（半精度） | FP32（`CV_32FC2`） |
| 精度 | FP16 存储、FP32 计算 | FP32 |
| 中心对齐 | 倍率自适应有 `+0.5/-0.5` 偏移 | `cv::resize` 默认 `INTER_LINEAR`（中心对齐） |
| 值缩放 | ×`(dst/src)`（逐维） | 代码内 `initial_flow *= 2.0`（固定） |

CPU 侧的 `cv::resize` 用默认 `INTER_LINEAR`，与 GPU 的双线性在中心对齐语义上接近但不逐位一致。

<a id="6"></a>
## 6. 完整示例

两个变体都由 `compute_optical_flow` 与 `generate_interpolated_frames` 的金字塔链自动调用，门面不直接暴露。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    // 1. 2× 专用变体（金字塔层间）
    const char* up_glsl =
        CV::gpu::shaders::get_flow_upsample_shader(gpu_backend_type::opengl);
    const char* up_hlsl =
        CV::gpu::shaders::get_flow_upsample_shader(gpu_backend_type::directx12);
    std::printf("up glsl head: %.12s, hlsl cbuffer: %d\n",
                up_glsl,
                std::strstr(up_hlsl, "cbuffer") != nullptr ? 1 : 0);

    // 2. 倍率自适应变体（R1，low_res_backward）
    const char* up_scale_glsl =
        CV::gpu::shaders::get_flow_upsample_scale_shader(gpu_backend_type::opengl);
    std::printf("scale variant has same binding: %d\n",
                std::strstr(up_scale_glsl, "src_flow") != nullptr ? 1 : 0);

    // 3. push constant（两变体一致）：8 个全 int
    int pc[8] = {
        320, 180,             // src_width, src_height（上层）
        640, 360,             // dst_width, dst_height（本层，2×）
        0, 0, 640, 360        // tile_offset_x/y, tile_end_x/y
    };
    std::printf("push constant ints: %d（两变体一致）\n", 8);
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：两个变体能混用吗？**
binding 与 push constant 完全一致（§2、§3），但采样坐标与值缩放不同（§5.2）。金字塔层间用 2× 专用，`low_res_backward` 用倍率自适应。混用会让流幅值或采样坐标错位。

**Q2：`dst = src × k`，`k` 不是 2/4/8。**
倍率自适应支持任意整数倍（`k ∈ {2,4,8}` 是工程内实际用到的）。非整数倍（如 1.5）时采样坐标与值缩放的数学仍适用（`s = (coord+0.5) × src/dst − 0.5`），但输出精度受 rg16f 限制。

**Q3：`src_width/height` 与 `dst_width/height` 不是整数倍关系。**
着色器不校验。采样坐标用 `src/dst` 比值算，非整数倍时仍能跑，但语义偏离（上层流的分辨率比不对应）。上层调用方保证整数倍。

**Q4：`TypedUAVLoadAdditionalFormats` 不支持会怎样？**
`src_flow`（`R16G16_FLOAT`）的 UAV load 静默返回 0，refine 退化为盲搜。调用方按同一 flag 门控（不支持时入口强制 `levels==1`），本 shader 不被调度（§1.1）。

**Q5：输出是初值流还是最终流？**
初值流。下游是 [optical_flow_shader.md](./optical_flow_shader.md) 的 refine 变体（`initial_flow` 绑定），在初值邻域 `±search_radius` 内细化。

**Q6：能不能传 float 的坐标？**
`push_constant_1_N` 全 `int`（本算子无 float 参数），§3。

**Q7：2× 专用与倍率自适应在 2× 时结果一致吗？**
接近但不逐位一致（中心对齐的 `+0.5/-0.5` 偏移差异，§5.2）。工程内不对比，用途不重叠。

**Q8：tile 切分对上采样有影响吗？**
无。采样坐标 clamp 到整图边界，tile 之间无信息共享，tile 覆盖整图时与整图 dispatch 逐位一致。

**Q9：`local_size` 是 8×8 还是 16×16？**
8×8（块匹配类，[../compute_shaders.md](../compute_shaders.md) §4.1）。

**Q10：能否用 CPU 的 `cv::resize` 结果喂 GPU refine？**
可以（都传 rg16f 初值流），但精度与中心对齐语义不同（§5.4）。要复现 GPU 金字塔链，用本 shader。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| 非整数倍率无校验 | `dst = src × k` 的整数倍约束由上层保证，着色器不校验 |
| 2× 专用与倍率自适应的 2× 结果差异 | 中心对齐偏移导致接近但不逐位一致（§5.2），工程内不对比 |
| `src_width/height` 与 `dst` 尺寸不匹配无校验 | 越界读或语义偏离 |

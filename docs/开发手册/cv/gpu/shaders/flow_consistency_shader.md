# flow_consistency_shader 手册

> 模块文件：`include/CV/gpu/shaders/flow_consistency_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：光流前后向一致性可见性图计算着色器（GLSL + HLSL 双变体）。R10 新增。
> 交叉链接：[frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md)、[flow_median_shader.md](./flow_median_shader.md)、[optical_flow_shader.md](./optical_flow_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ 本 shader 的输出 `vis_map` 是 [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md) 的输入，二者必须配对使用。R13 起 `vis_map` 是单张 rg16f（`x=vis_fwd`/`y=vis_bwd`），R13 之前是两张 r32f。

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

前后向光流一致性检测，产出可见性图。

| 项 | 说明 |
|---|---|
| 正向分支 | 对正向流每像素 `p`，取 `f = flow_fwd[p]`，目标点 `q = p + f`（clamp 到整图边界）对 `flow_bwd` 手动双线性采样得 `bwd_q`，一致性误差 `err = length(f + bwd_q)` |
| 反向分支 | 完全对称：`f' = flow_bwd[p]`，对 `flow_fwd` 在 `p + f'` 双线性采样，误差同式，vis 写 `vis_map[p].y` |
| 单 pass | 一次 dispatch 同时产出正反两通道可见性（3 个绑定各司其职，无批内写读依赖） |
| vis 衰减 | 软坡度线性：`err <= k_vis_err_low` 全可靠（1.0）、`>= k_vis_err_high` 全不可靠（0.0）、中间线性过渡 |
| 输出（R13） | 单张 rg16f（`x=vis_fwd`/`y=vis_bwd`）。R13 前是两张 r32f |
| 精度（R2） | FP16 存储、FP32 计算，带宽减半 |
| 采样边界 | clamp 到整图边界 `[0, width-1] × [0, height-1]`（不是 tile 边界） |
| tile 窗口切分 | 只处理 `[tile_offset, tile_end)` 窗口内的输出像素，tile 覆盖整图时与整图单次 dispatch 完全等价 |

理想光流下反向量相加为 0（`f + bwd_q ≈ 0`），遮挡/边界失配处 `err` 显著增大。

常量定义：

```cpp
inline const char* k_flow_consistency_glsl = R"(#version 430 ...)";
inline const char* k_flow_consistency_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_flow_consistency_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `flow_fwd` | rg16f | 可读不写 | 正向光流 |
| `binding = 1` | `flow_bwd` | rg16f | 可读不写 | 反向光流 |
| `binding = 2` | `vis_map` | rg16f | writeonly | 可见性图（`x=vis_fwd`/`y=vis_bwd`） |

HLSL：`u0 = flow_fwd`、`u1 = flow_bwd`、`u2 = vis_map`。

DX12 侧 `flow_fwd/flow_bwd` 读与 `vis_map` 读写均为 `R16G16_FLOAT` UAV，依赖可选特性 `TypedUAVLoadAdditionalFormats`（与 [flow_median_shader.md](./flow_median_shader.md)、[optical_flow_shader.md](./optical_flow_shader.md) refine、[flow_upsample_shader.md](./flow_upsample_shader.md) 读流同一约束）。

<a id="3"></a>
## 3. push constant 布局

6 个全 `int`，无 float 参数。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 流场/可见性图整图宽（采样 clamp 边界） |
| `1_1` | `height` | int | 流场/可见性图整图高 |
| `1_2` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_3` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_4` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_5` | `tile_end_y` | int | tile 右下开区间边界 Y |

HLSL `cbuffer b0`（`FlowConsistencyParams`）6 个 int 同序。

<a id="4"></a>
## 4. 线程映射

| 项 | 值 |
|---|---|
| `local_size` | 16×16（HLSL `[numthreads(16,16,1)]`） |
| 全局 ID | 每输出像素一个 |
| 坐标 | `coord = tile_offset + 全局 ID` |
| 早退 | `coord.x >= tile_end_x` 或 `coord.y >= tile_end_y` 直接返回 |

<a id="5"></a>
## 5. 行为详解

### 5.1 一致性误差

```text
f = flow_fwd[p]
q = p + f                     // clamp 到整图边界
bwd_q = bilinear(flow_bwd, q) // 手动双线性采样
err = length(f + bwd_q)
```

理想光流下 `f + bwd_q ≈ 0`（正反向量抵消），遮挡/边界失配处 `err` 显著增大。反向分支对称（`vis_map[p].y`）。

### 5.2 vis 软坡度衰减

| `err` | vis |
|---|---|
| `<= k_vis_err_low` | 1.0（全可靠） |
| `>= k_vis_err_high` | 0.0（全不可靠） |
| 中间 | 线性过渡 |

软坡度而非二值硬阈值的原因（R10 实测）："边缘像素 `err` 逐帧抖动，二值 vis 在 0/1 间跳变 + blend 归一化权重随 vis 突变产生果冻感，线性衰减使权重随误差平滑过渡。"

阈值 `k_vis_err_low`/`k_vis_err_high` 定义在着色器内部（不通过 push constant 传）。

### 5.3 R13 的合并

| 版本 | 输出 |
|---|---|
| R10-R12 | 两张 r32f（`vis_fwd`、`vis_bwd` 各一张） |
| R13 起 | 单张 rg16f（`x=vis_fwd`/`y=vis_bwd`） |

合并动机（源码注释）："下游 ⑦¾ vis 中值批复用同格式算子 [flow_median_shader.md](./flow_median_shader.md)，需 RG 双通道打包。" 即 [flow_median_shader.md](./flow_median_shader.md) 是 rg16f 的分量独立中值，天然处理 `x/y` 两通道，合并后可直接复用。

### 5.4 与 [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md) 的配对

本 shader 产出 `vis_map`，[frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md) 消费。两者必须配对，格式一致（R13 起均为 rg16f）。

R10 修复轮移除了 [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md) 的 `flow_fwd/flow_bwd` 绑定：可靠度已由本 shader 编码进 `vis_map`，下游不再读光流场。

### 5.5 使用时机

`config.occlusion_aware = true` 时启用（仅 DX12 合并路径，[../gpu_backend.md](../gpu_backend.md) §5.6）。GL 路径忽略 `occlusion_aware`，不调用本 shader。

<a id="6"></a>
## 6. 完整示例

本 shader 由 `generate_interpolated_frames` 的 DX12 合并路径自动调用（`config.occlusion_aware = true` 时），门面不直接暴露。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl =
        CV::gpu::shaders::get_flow_consistency_shader(gpu_backend_type::opengl);
    const char* hlsl =
        CV::gpu::shaders::get_flow_consistency_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);
    std::printf("has vis_map binding: %d\n",
                std::strstr(glsl, "vis_map") != nullptr ? 1 : 0);

    // push constant：6 个全 int
    int pc[6] = {
        1280, 720,            // width, height
        0, 0, 1280, 720       // tile_offset_x/y, tile_end_x/y
    };
    std::printf("push constant ints: %d\n", 6);
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：`vis_map` 是一张还是两张？**
R13 起单张 rg16f（`x=vis_fwd`/`y=vis_bwd`），之前是两张 r32f（§5.3）。当前实现是单张。

**Q2：`err` 的阈值在哪定义？**
着色器内部常量 `k_vis_err_low`/`k_vis_err_high`（§5.2），不通过 push constant 传。要调整需改造着色器。

**Q3：为什么用软坡度而非二值？**
避免"果冻感"（§5.2 的 R10 实测动机）。二值 vis 在边缘跳变会让 blend 权重突变。

**Q4：GL 路径能用本 shader 吗？**
GL 路径忽略 `config.occlusion_aware`，不调用本 shader（§5.5）。要遮挡感知必须 DX12。

**Q5：`vis_map` 需要滤波吗？**
建议（R13 起）用 [flow_median_shader.md](./flow_median_shader.md) 做 3×3 中值，消除遮挡边界逐像素 vis 跳变。直接用原始输出可能出现边界抖动。

**Q6：`vis_map` 值域是 0..1 还是 0..255？**
0..1（float），§5.2。rgba8 的 alpha 才是 0..255。

**Q7：能否传 float 的阈值？**
`push_constant_1_N` 全 `int`（本算子无 float 参数），§3。阈值在着色器内部。

**Q8：`q = p + f` 的 clamp 是必要的吗？**
是（§5.1）。`p + f` 可能越界（光流指向图外），clamp 后双线性采样安全。

**Q9：与 [optical_flow_shader.md](./optical_flow_shader.md) 的关系？**
本 shader 的输入 `flow_fwd/flow_bwd` 是 [optical_flow_shader.md](./optical_flow_shader.md) 的输出。顺序：光流 → 一致性 → vis 中值 → 遮挡感知混合。

**Q10：dispatch 是 16×16 还是 8×8？**
16×16（逐像素，§4）。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| 阈值 `k_vis_err_low`/`k_vis_err_high` 不可调 | 着色器内部常量，需改造才能调整 |
| R13 合并后的兼容性 | 单张 rg16f 与旧的两张 r32f 不兼容，跨版本复现需注意 |
| 仅 DX12 路径实现 | GL 路径忽略 `occlusion_aware`，跨后端行为不一致 |
| `vis_map` 尺寸与流场不一致无校验 | 越界写，未定义行为 |

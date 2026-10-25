# frame_blend_occlusion_shader 手册

> 模块文件：`include/CV/gpu/shaders/frame_blend_occlusion_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：遮挡感知帧加权混合计算着色器（GLSL + HLSL 双变体）。R10 新增，是 [frame_blend_shader.md](./frame_blend_shader.md)（R9 固定权重）的遮挡感知扩展。
> 交叉链接：[frame_blend_shader.md](./frame_blend_shader.md)、[flow_consistency_shader.md](./flow_consistency_shader.md)、[motion_compensate_shader.md](./motion_compensate_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ 与 [frame_blend_shader.md](./frame_blend_shader.md) 的 binding 数与 push constant 布局都不同：多一个 `vis_map` 绑定（4 个对 3 个），push constant 用 `time_ratio` 替代 `weight1/weight2`，且无 `hole_filling`。两者不可混用。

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

两帧逐像素加权混合，权重按可见性图自适应（R9 固定权重的遮挡感知扩展）。

| 项 | 说明 |
|---|---|
| 可见性 | `vis1 = vis_map[coord].x`（前向光流可靠度）、`vis2 = vis_map[coord].y`（反向可靠度），取值 0..1 |
| 自适应权重 | `w1 = (1-t)*vis1`、`w2 = t*vis2`、`sum = w1+w2` |
| 双侧皆空洞 | `sum < 1e-4`（如双向遮挡）回退 `w1 = 1-t, w2 = t` 再归一化，数学上与 R9 固定权重混合完全一致（`sum = 1`），保证最坏情况不劣于原行为 |
| 输出 | `out = (w1*c1 + w2*c2) / sum`（w1/w2 先归一化再与 c1/c2 相加，回退时 `w1/sum = 1-t`、`w2/sum = t`，两支数学一致） |
| vis 读取 | 在 `coord` 直读（**不做经 `s1 = coord + flow*t` 的间接采样**） |
| tile 窗口切分 | 只处理 `[tile_offset, tile_end)` 窗口内的输出像素，tile 覆盖整图时与整图单次 dispatch 完全等价 |

`vis` 直读的原因（源码注释）："warp 用的就是 `coord` 处的流，光流可靠度同样定义在 `coord` 处像素上。间接采样在运动边缘处与实际所用流错位 1~2px，门控与内容错配致碎片化（R10 修复轮修复；原双线性采样 helper 已删）。"

常量定义：

```cpp
inline const char* k_frame_blend_occlusion_glsl = R"(#version 430 ...)";
inline const char* k_frame_blend_occlusion_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_frame_blend_occlusion_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `frame1` | rgba8 | readonly | 前向补偿帧 `warp(prev, flow_fwd, t)` |
| `binding = 1` | `frame2` | rgba8 | readonly | 反向补偿帧 `warp(curr, flow_bwd, 1-t)` |
| `binding = 2` | `vis_map` | rg16f | readonly | 可见性图（`x = vis_fwd`、`y = vis_bwd`），R13 起为单张 |
| `binding = 3` | `output_frame` | rgba8 | writeonly | 输出帧 |

HLSL：`u0 = frame1`、`u1 = frame2`、`u2 = vis_map`、`u3 = output_frame`。

> ⚠️ R10 修复轮移除了 `flow_fwd/flow_bwd` 绑定：光流场不再被本 shader 读取，可靠度已由 [flow_consistency_shader.md](./flow_consistency_shader.md) 编码进 `vis_map`。绑定数是 4（不是 6）。

各图尺寸须一致（着色器约束）。

<a id="3"></a>
## 3. push constant 布局

GLSL `push_constant_1_N` 与 HLSL `cbuffer b0`（`BlendOcclusionParams`）字段序严格一致：6 个 int 在前 + 1 个 float 收尾。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 帧/可见性图宽（像素） |
| `1_1` | `height` | int | 帧/可见性图高 |
| `1_2` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_3` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_4` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_5` | `tile_end_y` | int | tile 右下开区间边界 Y |
| `1_6` | `time_ratio` | float（位模式） | 插值时刻比例，`[0,1]` |

构造器：`make_blend_occlusion_push_constants(width, height, off_x, off_y, end_x, end_y, time_ratio)`（`gpu_backend.cpp`）。

与 [frame_blend_shader.md](./frame_blend_shader.md) 的差异：

| 项 | 本 shader（R10） | [frame_blend_shader.md](./frame_blend_shader.md)（R9） |
|---|---|---|
| push constant 数 | 7 | 9 |
| 权重来源 | `time_ratio`（派生 `1-t`/`t`） | `weight1/weight2` 直传 |
| `hole_filling` | 无（用 `vis_map` 替代） | 有（0/1） |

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

### 5.1 动机（R10）

源码注释："运动边缘处前后向两张补偿图内容互斥（一侧来自被遮挡的错误源像素），固定权重混合使边缘沿运动方向拖成长条（面条）；可见性权重将被遮挡侧权重压低，边缘主要取未遮挡侧内容。"

修复路径：

| 阶段 | 手段 |
|---|---|
| R9 | 固定权重 `(1-t, t)`，无遮挡处理 |
| R10（本 shader） | 可见性自适应权重（`vis_map`） |
| R13 | `vis_map` 从两张 r32f 合并为单张 rg16f（`x=vis_fwd/y=vis_bwd`），下游 vis 中值批复用 [flow_median_shader.md](./flow_median_shader.md) 的同格式算子 |

### 5.2 可见性图的产生

`vis_map` 由 [flow_consistency_shader.md](./flow_consistency_shader.md) 产出（单 pass 同时产出正反两通道），经 [flow_median_shader.md](./flow_median_shader.md) 3×3 中值滤波（R13 起）后传入本 shader。

一致性误差 `err = length(f + bwd_q)`：理想光流下反向量相加为 0，遮挡/边界失配处 `err` 显著增大。vis 按软坡度线性衰减：

| `err` | vis |
|---|---|
| `<= k_vis_err_low` | 1.0（全可靠） |
| `>= k_vis_err_high` | 0.0（全不可靠） |
| 中间 | 线性过渡 |

软坡度而非二值硬阈值的原因："边缘像素 `err` 逐帧抖动，二值 vis 在 0/1 间跳变 + blend 归一化权重随 vis 突变产生果冻感（R10 实测修复），线性衰减使权重随误差平滑过渡。"

### 5.3 vis 直读 vs 间接采样

| 采样方式 | 结果 |
|---|---|
| 直读 `vis_map[coord]`（当前实现） | 可靠度定义在 `coord` 处像素，与 warp 用的流一致 |
| 间接 `vis_map[coord + flow*t]`（R10 前的实现） | 运动边缘处与实际所用流错位 1~2px，门控与内容错配致碎片化 |

间接采样的双线性 helper 已删（源码注释）。改造时勿恢复。

### 5.4 双侧皆空洞的回退

`sum < 1e-4`（`w1+w2` 趋 0，双向遮挡）时回退 `w1 = 1-t, w2 = t`，与 R9 固定权重混合完全一致（`sum = 1`）。语义：最坏情况不劣于原行为。

### 5.5 与 CPU 侧的对比

CPU 侧无对应实现。`interpolation::frame_interpolation` 的 CPU 路径用 `cv::addWeighted` 固定权重（无 vis 概念）。遮挡感知是 GPU 独有能力。

<a id="6"></a>
## 6. 完整示例

本 shader 由 `generate_interpolated_frame` 的 DX12 合并路径自动调用（`config.occlusion_aware = true` 时），门面不直接暴露。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl =
        CV::gpu::shaders::get_frame_blend_occlusion_shader(gpu_backend_type::opengl);
    const char* hlsl =
        CV::gpu::shaders::get_frame_blend_occlusion_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);
    std::printf("has vis_map binding: %d\n",
                std::strstr(glsl, "vis_map") != nullptr ? 1 : 0);

    // push constant：6 int + 1 float（time_ratio 位模式）
    int pc[7] = {
        1280, 720,            // width, height
        0, 0, 1280, 720,      // tile_offset_x/y, tile_end_x/y
        0                     // time_ratio（float 位模式，这里给 0 = 全取 frame1）
    };
    float t = 0.5f;
    std::memcpy(&pc[6], &t, sizeof(float));
    std::printf("push constant ints: %d, t bits=%08x\n",
                7, static_cast<unsigned>(pc[6]));
    return 0;
}
```

要点：

| 要点 | 说明 |
|---|---|
| 4 个 binding（不是 3） | 多 `vis_map`，见 §2 |
| push constant 7 个 | `time_ratio` 替代 `weight1/weight2`，无 `hole_filling`，见 §3 |
| vis 从一致性着色器来 | [flow_consistency_shader.md](./flow_consistency_shader.md) 产出，经 [flow_median_shader.md](./flow_median_shader.md) 滤波 |
| 仅 DX12 合并路径使用 | GL 路径忽略 `occlusion_aware`（[../gpu_backend.md](../gpu_backend.md) §5.6） |

<a id="7"></a>
## 7. 常见问题

**Q1：为什么绑定数是 4 而不是 6？**
R10 修复轮移除了 `flow_fwd/flow_bwd` 绑定，可靠度已编码进 `vis_map`（§2）。老的 6 绑定实现已废弃。

**Q2：`vis_map` 是两张还是一张？**
R13 起是单张 rg16f（`x=vis_fwd`/`y=vis_bwd`），之前是两张 r32f。当前实现是单张（§5.1）。

**Q3：GL 路径能用本 shader 吗？**
GL 路径忽略 `config.occlusion_aware`，走 [frame_blend_shader.md](./frame_blend_shader.md)（固定权重）。要遮挡感知必须 DX12（[../gpu_backend.md](../gpu_backend.md) §5.6）。

**Q4：`time_ratio` 传 0 或 1。**
0 时 `w1 = 1*vis1`、`w2 = 0`，全取 frame1（但 vis1 低时仍可能回退）。1 时反之。中间值是自适应加权。

**Q5：双侧 vis 都为 0 会怎样？**
`sum < 1e-4` 触发回退，用固定权重 `(1-t, t)`（§5.4）。最坏情况与 R9 一致，不会更差。

**Q6：`vis_map` 未滤波会怎样？**
直接用一致性着色器的原始输出（无中值滤波），遮挡边界逐像素 vis 跳变，混合结果可能出现"果冻感"（§5.2 的软坡度动机）。R13 起用 [flow_median_shader.md](./flow_median_shader.md) 滤波，建议保持。

**Q7：vis 值域是 0..1 还是 0..255？**
0..1（float）。rgba8 的 alpha 才是 0..255，vis_map 是 rg16f（半精度浮点）。

**Q8：能不能传 float 的 `time_ratio`？**
`push_constant_1_N` 是 int，`time_ratio` 以 `uint32` 位模式传入（[../compute_shaders.md](../compute_shaders.md) §5.1）。

**Q9：与 [frame_blend_shader.md](./frame_blend_shader.md) 的 `hole_filling` 什么关系？**
两者是不同时期的遮挡处理：`hole_filling` 是 R3 的 alpha 软填充（基于 warp 的边界有效性），本 shader 是 R10 的 vis 自适应权重（基于光流一致性）。R10 更精确（识别遮挡而非只识别边界），但需要 `vis_map` 输入。

**Q10：dispatch 是 16×16 还是 8×8？**
16×16（逐像素，无邻域共享内存），与 [frame_blend_shader.md](./frame_blend_shader.md) 一致。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| `time_ratio` 值域无校验 | 传越界值时 `1-t`/`t` 派生权重异常，由 `clamp` 兜底 |
| `vis_map` 尺寸无校验 | 与帧不一致时越界读，未定义行为 |
| 双侧皆空洞回退固定权重 | 设计选择（保证最坏情况不劣于 R9），是否符合产品预期需确认 |
| 仅 DX12 路径实现 | GL 路径忽略 `occlusion_aware`，跨后端行为不一致 |

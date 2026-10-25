# optical_flow_shader 手册

> 模块文件：`include/CV/gpu/shaders/optical_flow_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：块匹配光流计算着色器（GLSL + HLSL 双变体）。**单文件含两个着色器对**：全搜索块匹配（金字塔顶层）与粗到细局部细化（金字塔非顶层，R4）。
> 交叉链接：[flow_upsample_shader.md](./flow_upsample_shader.md)、[flow_median_shader.md](./flow_median_shader.md)、[motion_compensate_shader.md](./motion_compensate_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ 一个文件、四个常量、两个选择器。`get_optical_flow_shader` 取全搜索变体，`get_optical_flow_refine_shader` 取细化变体。两者 binding 不同（细化多一个 `initial_flow`）、push constant 字段序不同（细化多 `search_radius` 与 `refine_static_skip`）。改造时勿混用。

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

### 1.1 全搜索块匹配（`k_optical_flow_glsl` / `k_optical_flow_hlsl`）

每输出像素一线程，在 `±search_range` 邻域内穷举候选位移 `(sx, sy)`，取 `block_size × block_size` 窗口 RGB 三通道绝对差之和（SAD）最小者作为该像素光流。

| 项 | 说明 |
|---|---|
| `search_range` | `int(max_disp)`，`max_disp` 为 float（位模式） |
| `half_block` | `block_size / 2`，块内遍历范围 `[-half_block, half_block)`（半开） |
| 边界 | 前一帧/当前帧采样坐标均 clamp 到 `[0, width-1] × [0, height-1]` |
| 输出 | `vec2(best_flow)` 经 rg16f 存储（GLSL 写 `vec4(flow, 0, 1)`，HLSL 直接写 `float2`） |
| 精度（R2） | 光流链全链半精度：FP16 存储、FP32 计算，带宽减半。半精度尾数 10 bit 对 ±128px 位移的量化误差 `< 0.01px` |

### 1.2 粗到细局部细化（`k_optical_flow_refine_glsl` / `k_optical_flow_refine_hlsl`，R4）

金字塔非顶层细化。初值光流由上层（低分辨率）流经 [flow_upsample_shader.md](./flow_upsample_shader.md) 上采样得到，每输出像素在初值邻域 `±search_radius` 内穷举 `disp = round(init) + (sx, sy)`，取块 SAD 最小者。

与全搜索的差异仅两处：候选范围（局部 `±search_radius` 对比全图 `±search_range`）与初值（上层流对比 `(0,0)`），块窗口 SAD 逻辑逐行复制。边界 clamp、tile 切分、SAD 阈值 1e10、输出格式一致。

初值流经 rg16f 可读 image（`initial_flow`），GLSL 用 `imageLoad` 对齐坐标，不做硬件双线性。DX12 侧 rg16f 与 rg32f 同属可选特性 `TypedUAVLoadAdditionalFormats` 的保证范围，调用方按同一 flag 门控（不支持时入口强制 `levels==1`，本变体不被调度）。

<a id="2"></a>
## 2. binding 布局

### 2.1 全搜索

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `prev_frame` | rgba8 | readonly | 前一帧 |
| `binding = 1` | `curr_frame` | rgba8 | readonly | 当前帧 |
| `binding = 2` | `flow_output` | rg16f | writeonly | 光流输出（R2 半精度） |

HLSL：`u0 = prev_frame`、`u1 = curr_frame`、`u2 = flow_output`。

### 2.2 细化

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `prev_level` | rgba8 | readonly | 本层前帧 |
| `binding = 1` | `curr_level` | rgba8 | readonly | 本层当前帧 |
| `binding = 2` | `initial_flow` | rg16f | 可读不写 | 初值流（来自上层 upsample） |
| `binding = 3` | `flow_output` | rg16f | writeonly | 本层输出流 |

HLSL：`u0 = prev_level`、`u1 = curr_level`、`u2 = initial_flow`、`u3 = flow_output`。

<a id="3"></a>
## 3. push constant 布局

### 3.1 全搜索（9 个参数）

GLSL `push_constant_1_N` 与 HLSL `cbuffer b0`（`FlowParams`）字段序严格一致：7 个 int 在前 + 1 个 float + 1 个 int 收尾。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 帧宽（像素） |
| `1_1` | `height` | int | 帧高 |
| `1_2` | `block_size` | int | 匹配块边长（**偶数**） |
| `1_3` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_4` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_5` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_6` | `tile_end_y` | int | tile 右下开区间边界 Y |
| `1_7` | `max_disp` | float（位模式） | 最大搜索位移（像素） |
| `1_8` | `flow_subpixel` | int | R11 亚像素抛物线拟合开关（0/1） |

### 3.2 细化（10 个参数）

GLSL 与 HLSL `cbuffer b0`（`FlowRefineParams`）字段序严格一致，10 个全 int，无 float 参数。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 帧宽 |
| `1_1` | `height` | int | 帧高 |
| `1_2` | `block_size` | int | 匹配块边长 |
| `1_3` | `search_radius` | int | 局部搜索半径（`±search_radius`） |
| `1_4` | `tile_offset_x` | int | tile 左上角 X |
| `1_5` | `tile_offset_y` | int | tile 左上角 Y |
| `1_6` | `tile_end_x` | int | tile 右下开区间 X |
| `1_7` | `tile_end_y` | int | tile 右下开区间 Y |
| `1_8` | `flow_subpixel` | int | 亚像素拟合开关（0/1） |
| `1_9` | `refine_static_skip` | int | R1 静态像素跳过开关（0/1） |

两个变体的 push constant 数量与字段序不同（9 对 10，`max_disp` 对 `search_radius`，`refine_static_skip` 仅细化有）。`make_flow_push_constants` 与 `make_refine_push_constants` 在 `gpu_backend.cpp` 中是两个独立构造器，不要混用。

着色器内部常量（不通过 push constant 传）：

| 常量 | 值 | 说明 |
|---|---|---|
| SAD 阈值 | `1e10` | 初始 min_sad |
| 拟合分母阈值 `k_sad_parabola_epsilon` | `1e-3` | 平顶/退化判定 |

<a id="4"></a>
## 4. 线程映射

| 项 | 值 |
|---|---|
| `local_size` | 8×8（HLSL `[numthreads(8,8,1)]`） |
| 全局 ID | 每输出像素一个 |
| 坐标 | `coord = tile_offset + 全局 ID` |
| 早退 | `coord.x >= tile_end_x` 或 `coord.y >= tile_end_y` 直接返回 |

块匹配类用 8×8（共享内存预算），与逐像素类的 16×16 区分（[../compute_shaders.md](../compute_shaders.md) §4.1）。

<a id="5"></a>
## 5. 行为详解

### 5.1 亚像素抛物线拟合（R11）

整数最优偏移 `(dx, dy)` 及其最小 SAD（`sad0`）求得后，取 x 轴 ±1 邻域 `sad_xm = SAD(dx-1, dy)`、`sad_xp = SAD(dx+1, dy)`（y 轴同理），三点拟合抛物线顶点作为亚像素修正：

```text
denom   = sad_xm - 2·sad0 + sad_xp
delta_x = 0.5·(sad_xm - sad_xp) / denom,  clamp 到 [-0.5, 0.5]
```

| 规则 | 说明 |
|---|---|
| 退化判定 | `denom <= k_sad_parabola_epsilon`（1e-3）视为平顶/退化，`delta = 0` |
| 越界 clamp | ±1 邻域候选越出搜索范围时先 clamp 回合法搜索范围（全搜索的 `±search_range`、细化的 `round(init) ± search_radius`）再算 SAD，保证 `sad_xm/sad_xp` 总有定义 |
| SAD 一致性 | 邻域 SAD 与主循环共用同一 `block_sad` 实现，保证拟合点与 argmin 语义逐位一致 |
| 开关 | `flow_subpixel = 0` 时整段拟合跳过（省 4 次块 SAD 计算），`delta` 恒为 0，行为与 R10 及之前完全一致 |

输出流 = `(dx + delta_x, dy + delta_y)`。

### 5.2 refine 静态像素跳过（R1）

`refine_static_skip = 1` 时，初值光流 L1 范数 `< 0.25` 的像素直接输出初值，跳过邻域穷举与亚像素拟合。省计算量，代价是静止区域的亚像素精度丢失。

### 5.3 SAD 早退（R1）

`block_sad` 增加 `sad_limit` 上限参数，累加中达到上限立即返回。主循环传当前 `min_sad`、拟合段传 `1e10`。只省无效累加，`argmin` 结果不变（逐位一致）。

### 5.4 半精度（R2）

| 环节 | 格式 | 说明 |
|---|---|---|
| 光流存储 | `rg16f` | FP16，带宽减半 |
| 计算 | FP32 | SAD 累加、抛物线拟合在 FP32 |
| 量化误差 | `< 0.01px` | 尾数 10 bit 对 ±128px 位移 |
| DX12 读流 | `TypedUAVLoadAdditionalFormats` | rg16f/rg32f 读依赖该可选特性，不支持时入口强制 `levels==1` |

溢出范围：位移绝对值超约 ±65504 时 FP16 溢出为 `inf`，本层不检测（[../gpu_backend.md](../gpu_backend.md) §5.4）。

### 5.5 tile 等价性

块匹配采样 clamp 到整图边界（不是 tile 边界），tile 之间无信息共享。tile 覆盖整图时与整图单次 dispatch 逐位一致，无需 overlap 余量。

### 5.6 与 CPU 侧 Farneback 的对比

GPU 侧是块匹配（SAD 穷举）加亚像素拟合，CPU 侧是 `cv::calcOpticalFlowFarneback`（多项式展开）。两者是完全不同的算法，输出的光流场质量与速度特征不同，不能互换复现。CPU 侧 Farneback 六参数（`poly_n`、`poly_sigma` 等）在 GPU 路径不消费（[../../interpolation/interpolation_config.md](../../interpolation/interpolation_config.md)）。

<a id="6"></a>
## 6. 完整示例

经 `CV::gpu::ComputeManager::instance().get_backend().compute_optical_flow` 调用的完整可编译示例见 [../gpu_backend.md](../gpu_backend.md) §6。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    // 1. 全搜索变体（金字塔顶层）
    const char* flow_glsl =
        CV::gpu::shaders::get_optical_flow_shader(gpu_backend_type::opengl);
    const char* flow_hlsl =
        CV::gpu::shaders::get_optical_flow_shader(gpu_backend_type::directx12);
    std::printf("flow glsl head: %.12s, hlsl cbuffer: %d\n",
                flow_glsl,
                std::strstr(flow_hlsl, "cbuffer") != nullptr ? 1 : 0);

    // 2. 细化变体（金字塔非顶层，R4）
    const char* refine_glsl =
        CV::gpu::shaders::get_optical_flow_refine_shader(gpu_backend_type::opengl);
    std::printf("refine has initial_flow binding: %d\n",
                std::strstr(refine_glsl, "initial_flow") != nullptr ? 1 : 0);

    // 3. 全搜索 push constant：7 int + 1 float + 1 int
    int pc_full[9] = {
        1280, 720,            // width, height
        8,                    // block_size（偶数）
        0, 0, 1280, 720,      // tile_offset_x/y, tile_end_x/y
        0,                    // max_disp（float 位模式，这里给 0 = 不搜索）
        1                     // flow_subpixel（R11 亚像素拟合）
    };
    float max_disp = 16.0f;
    std::memcpy(&pc_full[7], &max_disp, sizeof(float));

    // 4. 细化 push constant：10 个全 int
    int pc_refine[10] = {
        640, 360,             // width, height（本层分辨率）
        8,                    // block_size
        2,                    // search_radius
        0, 0, 640, 360,       // tile_offset_x/y, tile_end_x/y
        1,                    // flow_subpixel
        1                     // refine_static_skip（R1 静态像素跳过）
    };
    std::printf("full pc=%d ints, refine pc=%d ints\n", 9, 10);
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：`get_optical_flow_shader` 与 `get_optical_flow_refine_shader` 的区别？**
前者是全搜索（金字塔顶层，`max_disp` 搜索范围），后者是粗到细细化（非顶层，`search_radius` 搜索范围，需 `initial_flow` 输入）。两套 binding 与 push constant 都不同（§2、§3），不可混用。

**Q2：`block_size` 传奇数会怎样。**
着色器注释要求偶数（`half_block = block_size / 2` 整数除法）。传奇数时 `half_block` 截断，块窗口实际是 `block_size-1` 或不匹配，SAD 语义偏离预期。上层 `interpolation_config` 不强制校验（[../../interpolation/interpolation_config.md](../../interpolation/interpolation_config.md)）。

**Q3：亚像素拟合（`flow_subpixel = 1`）让结果更准还是更快？**
更准（亚像素精度），更慢（多 4 次块 SAD）。关掉（`0`）退回整数量化，行为与 R10 一致。调参时先关掉排查问题，再打开优化精度。

**Q4：`refine_static_skip` 开关影响哪些区域？**
初值光流 L1 范数 `< 0.25` 的像素（静止区域）。这些像素直接输出初值，跳过搜索与拟合。要全图亚像素精度需关闭。

**Q5：DX12 日志提示"光流计算将回退单层 full-search 路径"。**
设备不支持 `TypedUAVLoadAdditionalFormats`，refine 层读 rg 流会静默返回 0，因此强制 `levels=1`（只有顶层全搜索，无 refine）。见 [../gpu_backend.md](../gpu_backend.md) Q7。

**Q6：输出的光流单位是什么？**
像素位移向量，`vec2(dx, dy)`，正值表示向右/向下。存储为 rg16f（半精度）。

**Q7：`max_disp` 传太大。**
搜索范围是 `±int(max_disp)`，计算量是 `(2*max_disp+1)^2` 次块 SAD。传 128 时每像素 257² ≈ 66049 次块 SAD，会显著变慢。典型值 8-32。

**Q8：能不能用 CPU 侧的 Farneback 光流结果喂 GPU 的 warp？**
可以（`motion_compensate` 只需要 `CV_32FC2` 的光流场），但精度与语义不同。GPU 自己的 warp 用 rg16f，CPU 的 Farneback 是 FP32，混合使用需注意单位一致。

**Q9：为什么细化变体的 push constant 是 10 个全 int 而全搜索有 float？**
字段序规则（int 在前、float 在尾）一致，只是细化变体没有 float 参数（`search_radius` 是 int，不是 float 的 `max_disp`）。见 §3.2。

**Q10：tile 切分对 SAD 有影响吗？**
无。块匹配采样 clamp 到整图边界，tile 之间无信息共享，tile 覆盖整图时与整图 dispatch 逐位一致（§5.5）。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| `block_size` 偶数约束无强制校验 | 上层不校验，奇数时 SAD 语义偏离 |
| 半精度溢出未检测 | 位移超约 ±65504 时 `rg16f` 溢出为 `inf`，无告警 |
| 与 CPU Farneback 的算法差异 | 完全不同的算法（块匹配对多项式展开），不能互换复现，手册已说明 |

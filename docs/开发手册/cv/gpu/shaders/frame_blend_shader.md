# frame_blend_shader 手册

> 模块文件：`include/CV/gpu/shaders/frame_blend_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：帧加权混合计算着色器（GLSL + HLSL 双变体）。两帧逐像素加权混合，支持 R3 空洞填充。
> 交叉链接：[motion_compensate_shader.md](./motion_compensate_shader.md)、[frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ 本 shader 是固定权重混合（R9 之前的基线版本）。遮挡感知混合是 [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md)（R10 扩展，多一个 `vis_map` 绑定、`time_ratio` 替代 `weight1/weight2`）。两者不可混用。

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

两帧逐像素加权混合。纯逐像素操作，无邻域采样，两帧坐标一一对应。

| 项 | 说明 |
|---|---|
| 基本公式 | `result = clamp(frame1 * weight1 + frame2 * weight2, 0.0, 1.0)` |
| 权重 | 由 push constant 传入，典型 `weight1 = 1-t`、`weight2 = t` |
| 空洞填充（R3，可选） | `hole_filling = 1` 时读 `frame1/frame2` 的 alpha 做有效性加权（见 §5.1） |
| tile 窗口切分（R2） | 只处理 `[tile_offset, tile_end)` 窗口内的输出像素，tile 覆盖整图时与整图单次 dispatch 完全等价 |

常量定义：

```cpp
inline const char* k_frame_blend_glsl = R"(#version 430 ...)";
inline const char* k_frame_blend_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_frame_blend_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `frame1` | rgba8 | readonly | 帧 1（含 alpha，`hole_filling` 时读） |
| `binding = 1` | `frame2` | rgba8 | readonly | 帧 2（含 alpha，同上） |
| `binding = 2` | `output_frame` | rgba8 | writeonly | 输出帧 |

HLSL：`u0 = frame1`、`u1 = frame2`、`u2 = output_frame`。

两输入帧与输出帧尺寸须一致（着色器约束）。

<a id="3"></a>
## 3. push constant 布局

GLSL `push_constant_1_N` 与 HLSL `cbuffer b0`（`BlendParams`）字段序严格一致：6 个 int 在前 + 2 个 float + 1 个 int 收尾。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 帧宽（像素） |
| `1_1` | `height` | int | 帧高 |
| `1_2` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_3` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_4` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_5` | `tile_end_y` | int | tile 右下开区间边界 Y |
| `1_6` | `weight1` | float（位模式） | 帧 1 权重 |
| `1_7` | `weight2` | float（位模式） | 帧 2 权重 |
| `1_8` | `hole_filling` | int | R3 空洞填充开关（0/1） |

构造器：`make_blend_push_constants(width, height, off_x, off_y, end_x, end_y, w1, w2, hole_filling)`（`gpu_backend.cpp`）。

字段序规则（int 在前、float 在尾）一致，`hole_filling` 是 int 因此排在 float 之后（末位）。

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

### 5.1 空洞填充（R3，`hole_filling = 1`）

`frame1/frame2` 的 alpha 是 warp 的软有效性标记（`n*255/4`，见 [motion_compensate_shader.md](./motion_compensate_shader.md) §5.1）。权重按有效性衰减后归一化：

```text
w1' = weight1 * a1,  w2' = weight2 * a2
sum = w1' + w2'
若 sum < 1e-3（双侧皆空洞，如双向遮挡）：回退 w1 = weight1, w2 = weight2（与 R9 固定权重混合完全一致，sum = 1）
out = (w1 * c1 + w2 * c2) / sum
```

| 情况 | 结果 |
|---|---|
| 单侧空洞（一侧 alpha 低） | 另一侧权重归一化后主导，空洞由有效侧独自填充 |
| 双侧皆空洞（`sum < 1e-3`） | 回退固定权重混合（数学上与 R9 一致），最坏情况不劣于原行为 |
| `hole_filling = 0` | 整向量权重混合，与旧行为逐位一致（不读 alpha） |

单侧空洞的语义：前向补偿图（`warp(prev, flow_fwd, t)`）在遮挡区是错误的源像素，alpha 低；后向补偿图（`warp(curr, flow_bwd, 1-t)`）同理。空洞填充让有效侧主导，减少"面条"拖尾。但这是**软填充**，不是补洞算法（见 Q5）。

### 5.2 与遮挡感知混合的对比

| 项 | 本 shader（R9） | [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md)（R10） |
|---|---|---|
| 权重来源 | 固定 `(weight1, weight2)` | `vis_map` 自适应（`w1 = (1-t)*vis1`, `w2 = t*vis2`） |
| 绑定数 | 3 | 4（多 `vis_map`） |
| push constant | 9（含 `weight1/weight2` + `hole_filling`） | 7（`time_ratio` 替代两权重，无 `hole_filling`） |
| 遮挡处理 | 无（靠 `hole_filling` 的 alpha 软填充） | 有（可见性权重压低遮挡侧） |
| 双侧皆空洞 | 回退固定权重 | 回退固定权重 |

R10 的动机（源码注释）："运动边缘处前后向两张补偿图内容互斥（一侧来自被遮挡的错误源像素），固定权重混合使边缘沿运动方向拖成长条（面条）"。可见性权重把被遮挡侧权重压低，边缘主要取未遮挡侧内容。

### 5.3 权重语义

`weight1/weight2` 是任意 float（典型 `1-t`/`t`），不做归一化约束（`hole_filling = 0` 时）。`hole_filling = 1` 时归一化由 shader 内部完成。

传负权重或超 1 权重会让结果超出 `[0,1]`，由 `clamp` 兜底。`clamp` 是最终输出的，中间累加不 clamp（FP32 精度足够）。

### 5.4 与 CPU 侧的对比

CPU 侧无独立的 blend 实现（`interpolation::frame_interpolation` 的 CPU 路径直接 `cv::addWeighted`）。差异：

| 项 | GPU（本 shader） | CPU（`cv::addWeighted`） |
|---|---|---|
| alpha 空洞填充 | 有（`hole_filling`） | 无 |
| 权重归一化 | 可选 | 无（`addWeighted` 不归一化） |
| clamp | 有 | 无（结果溢出由 `CV_8U` 饱和） |

`hole_filling` 是 GPU 独有能力，CPU 路径无对应机制。

<a id="6"></a>
## 6. 完整示例

经 `CV::gpu::ComputeManager::instance().get_backend().blend_frames` 调用的完整可编译示例见 [../gpu_backend.md](../gpu_backend.md) §6。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl =
        CV::gpu::shaders::get_frame_blend_shader(gpu_backend_type::opengl);
    const char* hlsl =
        CV::gpu::shaders::get_frame_blend_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);

    // push constant：6 int + 2 float + 1 int（hole_filling 收尾）
    int pc[9] = {
        1280, 720,            // width, height
        0, 0, 1280, 720,      // tile_offset_x/y, tile_end_x/y
        0, 0,                 // weight1, weight2（float 位模式）
        1                     // hole_filling（R3 空洞填充）
    };
    float w1 = 0.5f, w2 = 0.5f;
    std::memcpy(&pc[6], &w1, sizeof(float));
    std::memcpy(&pc[7], &w2, sizeof(float));
    std::printf("push constant ints: %d, w1 bits=%08x\n",
                9, static_cast<unsigned>(pc[6]));
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：`hole_filling = 1` 后仍能看到"面条"拖尾。**
`hole_filling` 只是软填充（alpha 加权），不解决遮挡区的错误源像素。要遮挡感知混合用 [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md)（R10）。

**Q2：`weight1 + weight2` 不等于 1。**
`hole_filling = 0` 时不归一化，结果按 `clamp` 兜底。`hole_filling = 1` 时归一化。要严格线性插值，`hole_filling = 0` 且 `weight1 + weight2 = 1`。

**Q3：alpha 从哪来？**
`motion_compensate` 的输出（R3 软有效性标记，`n*255/4`）。直接传普通 `cv::Mat`（无 alpha 语义）时，`hole_filling = 1` 会把 rgb 当 alpha 解读，结果异常。前置约束：`frame1/frame2` 必须是 `motion_compensate` 的输出（含有效 alpha）。

**Q4：两帧权重能否不同时间步？**
可以。`weight1/weight2` 是任意 float，不强制 `1-t`/`t`。但语义上是线性混合，非线性插值需自己计算权重。

**Q5：`hole_filling` 是补洞算法吗？**
不是。它是软填充（alpha 加权归一化），双侧皆空洞时回退固定权重混合（§5.1）。真正的补洞（如 inpainting）不在本 shader 范围。

**Q6：`hole_filling = 0` 与 `1` 结果差异。**
只在有 alpha 信息时差异明显。`hole_filling = 0` 完全不读 alpha（与旧行为逐位一致），`1` 时按 alpha 加权。

**Q7：能不能传 float 的权重？**
`push_constant_1_N` 是 int，`weight1/weight2` 以 `uint32` 位模式传入（[../compute_shaders.md](../compute_shaders.md) §5.1）。

**Q8：`clamp(0, 1)` 在 rgba8 上的效果？**
rgba8 的值域本就是 0..1（归一化后），`clamp` 防止中间累加溢出。实际对 CV_8U 的效果是饱和到 0/255。

**Q9：为什么 `hole_filling` 排在末位？**
字段序规则：int 在前、float 在尾，`hole_filling` 是 int 因此在 float 之后（末位）。见 §3 与 [../compute_shaders.md](../compute_shaders.md) §5.1。

**Q10：dispatch 需要几个 tile？**
`make_tile_grid(width, height, make_max_tile_dim(device, 16, k_max_texture_dimension))`，与 `motion_compensate` 同一套（16×16 工作组）。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| `weight1/weight2` 无值域校验 | 负权重或超 1 权重由 `clamp` 兜底，语义偏离无告警 |
| `frame1/frame2` 必须含有效 alpha | `hole_filling = 1` 时前置约束，未校验则结果异常 |
| 双侧皆空洞时回退固定权重 | 设计选择（保证最坏情况不劣于 R9），是否符合产品预期需确认 |

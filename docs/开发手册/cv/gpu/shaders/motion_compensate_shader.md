# motion_compensate_shader 手册

> 模块文件：`include/CV/gpu/shaders/motion_compensate_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：光流运动补偿（前向扭曲）计算着色器（GLSL + HLSL 双变体）。按光流场对输入帧做双线性重采样。
> 交叉链接：[optical_flow_shader.md](./optical_flow_shader.md)、[frame_blend_shader.md](./frame_blend_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)

> ⚠️ 这是 warp 原语，**不加负号**。插值时前一帧传 `time_ratio`、后一帧传 `-time_ratio`，符号由 `generate_interpolated_frame` 内部处理（R12 修复）。直接调用时传什么值就按什么偏移，不替你做符号翻转。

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

每输出像素一线程，按光流场对输入帧做双线性重采样。

| 项 | 说明 |
|---|---|
| 采样坐标 | `target = coord + flow * time_ratio`（`flow` 取自 `flow_field` 同坐标处的 `vec2`） |
| 边界 | `target` clamp 到 `[0, width-1] × [0, height-1]` 后双线性插值 |
| 双线性 | `floor(target)` 得整数邻域 `p0`，`f = fract(target)`，`result = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y)` |
| 软有效性标记（R3，恒开启） | 统计双线性 4 邻域中落在 `[0,width-1]×[0,height-1]` 内的数目 `n`（clamp 前坐标判断），输出 `alpha = n*255/4`。全在内 255 / 全出界 0 / 部分出界软过渡 |
| rgb | clamp 后双线性插值，与 alpha 独立 |

`alpha` 是下游 [frame_blend_shader.md](./frame_blend_shader.md) 与 [frame_blend_occlusion_shader.md](./frame_blend_occlusion_shader.md) 的有效性加权输入。`hole_filling` 关闭时 alpha 被忽略（`convert_back_from_rgba` 丢 alpha，CPU 结果不受影响）。

tile 窗口切分（R2）：只处理 `[tile_offset, tile_end)` 窗口内的输出像素。整图纹理常驻时扭曲采样 clamp 天然全局正确，tile 无需 overlap 余量，tile 覆盖整图时与整图单次 dispatch 完全等价。

常量定义：

```cpp
inline const char* k_motion_compensate_glsl = R"(#version 430 ...)";
inline const char* k_motion_compensate_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_motion_compensate_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `input_frame` | rgba8 | readonly | 输入帧 |
| `binding = 1` | `flow_field` | rg16f | readonly | 光流场（同尺寸） |
| `binding = 2` | `output_frame` | rgba8 | writeonly | 输出帧 |

HLSL：`u0 = input_frame`、`u1 = flow_field`、`u2 = output_frame`。

`flow_field` 与 `output_frame` 尺寸须与 `width/height` 一致（着色器约束）。

<a id="3"></a>
## 3. push constant 布局

GLSL `push_constant_1_N` 与 HLSL `cbuffer b0`（`WarpParams`）字段序严格一致：6 个 int 在前 + 1 个 float 收尾（`time_ratio` 以 `uint32` 位模式传入）。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 帧宽（像素） |
| `1_1` | `height` | int | 帧高 |
| `1_2` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_3` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_4` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_5` | `tile_end_y` | int | tile 右下开区间边界 Y |
| `1_6` | `time_ratio` | float（位模式） | 插值时刻比例，`[0,1]` |

构造器：`make_warp_push_constants(width, height, off_x, off_y, end_x, end_y, time_ratio)`（`gpu_backend.cpp`）。

`time_ratio` 的值域约束是 `∈ [0,1]`（注释）。传负值或大于 1 时 `target = coord + flow * t` 会偏移出预期范围，clamp 后产生拉伸/压缩，无错误报告。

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

### 5.1 软有效性标记（R3）

`alpha = n * 255 / 4`，`n` 是双线性 4 邻域中落在整图边界内的数目（clamp **前**坐标判断）。

| `n` | `alpha` | 含义 |
|---|---|---|
| 4 | 255 | 全在内，完全有效 |
| 3 | 191 | 部分出界，软过渡 |
| 2 | 127 | 半出界 |
| 1 | 63 | 大部分出界 |
| 0 | 0 | 全出界，无效 |

下游 [frame_blend_shader.md](./frame_blend_shader.md) 的 `hole_filling = 1` 时读 alpha 做有效性加权：权重 `w' = weight * a` 后归一化。单侧空洞由另一侧独自填充，双侧皆空洞（`w1'+w2' < 1e-3`）回退原样混合兜底。`hole_filling = 0` 时 alpha 被忽略（整向量权重混合，与旧行为逐位一致）。

> ⚠️ `alpha` 是 8 位量化（`n*255/4`），所以只有 5 个离散值（0/63/127/191/255）。需要连续有效性权重时，这 5 级可能不足。

### 5.2 时间语义与符号（R12）

`target = coord + flow * time_ratio`：

| `time_ratio` | 效果 |
|---|---|
| 0 | `target = coord`，输出 = 输入（无偏移） |
| 1 | `target = coord + flow`，按光流偏移 |
| 0.5 | 半程偏移 |

插值场景（[../gpu_backend.md](../gpu_backend.md) §5.3）：

| 帧 | `time_ratio` 传值 | 语义 |
|---|---|---|
| 前一帧 `prev` | `+t` | 向未来偏移 |
| 后一帧 `curr` | `-t` | 向过去偏移 |

修复前两帧同号偏移，中间帧出现双重鬼影与"面条状"拖尾。修复后符号相反，两帧在 `t` 时刻对齐。

> ⚠️ 这是 `generate_interpolated_frame` 内部的调用约定，不是 shader 层的自动行为。单独调用 `CV::gpu::ComputeManager::instance().get_backend().motion_compensate(frame, flow, t)` 时不会加负号。

### 5.3 双线性与边缘

`floor(target)` 得 `p0`，`f = fract(target)`。4 邻域坐标 clamp 到 `[0, width-1] × [0, height-1]`（边缘复制）。alpha 的 `n` 统计用 clamp **前**坐标，所以边缘像素的 alpha 会降低（部分邻域在图外）。

### 5.4 与 CPU 侧的对比

CPU 侧无对应实现（`interpolation::frame_interpolation` 的 CPU 路径用 `cv::remap` 做 warp，见 [../../interpolation/frame_interpolation.md](../../interpolation/frame_interpolation.md)）。差异：

| 项 | GPU（本 shader） | CPU（`cv::remap`） |
|---|---|---|
| 插值 | 双线性（GPU） | 双线性（OpenCV） |
| alpha 标记 | 有（软有效性） | 无 |
| 精度 | FP32 | float |
| 边缘 | clamp 复制 | OpenCV `BORDER_REPLICATE` |

`alpha` 是 GPU 独有，是 `hole_filling` 与遮挡感知的前提。CPU 路径无对应机制。

<a id="6"></a>
## 6. 完整示例

经 `CV::gpu::ComputeManager::instance().get_backend().motion_compensate` 调用的完整可编译示例见 [../gpu_backend.md](../gpu_backend.md) §6。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl =
        CV::gpu::shaders::get_motion_compensate_shader(gpu_backend_type::opengl);
    const char* hlsl =
        CV::gpu::shaders::get_motion_compensate_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);

    // push constant：6 int + 1 float（time_ratio 位模式）
    int pc[7] = {
        1280, 720,            // width, height
        0, 0, 1280, 720,      // tile_offset_x/y, tile_end_x/y
        0                     // time_ratio（float 位模式，这里给 0 = 无偏移）
    };
    float t = 0.5f;
    std::memcpy(&pc[6], &t, sizeof(float));
    std::printf("push constant ints: %d, t bits=%08x\n",
                7, static_cast<unsigned>(pc[6]));
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：中间帧出现"面条状"拖尾或双重鬼影。**
先确认源码是当前版本（R12 修过 warp 符号）。若用的是 `generate_interpolated_frame`，符号应自动处理；若自己调 `motion_compensate`，需对两帧分别传 `+t` 与 `-t`。

**Q2：`time_ratio` 传负值。**
原语不做符号处理，负值会让 `target = coord + flow * t` 反向偏移。插值场景的负号是调用方的约定（§5.2）。

**Q3：alpha 值只有 5 级。**
`n*255/4` 是 8 位量化（§5.1）。要连续权重需改造着色器（用 float alpha 或浮点纹理）。

**Q4：边缘一圈 alpha 是 0 或部分低值。**
设计如此：alpha 的 `n` 统计用 clamp 前坐标，边缘像素的部分邻域在图外，`n < 4`。需要全图有效时先 pad。

**Q5：`hole_filling = 1` 后边缘有空洞。**
`hole_filling` 只在两帧权重都趋 0 时回退混合，单侧空洞由另一侧独自填充。真正的空洞（两帧 alpha 都 0）无法填充，会保留混合结果。这是"软填充"，不是补洞算法。

**Q6：能不能传 float 的 `time_ratio`？**
`push_constant_1_N` 是 int，`time_ratio` 以 `uint32` 位模式传入，着色器内 `intBitsToFloat` 还原（[../compute_shaders.md](../compute_shaders.md) §5.1）。

**Q7：输出的 alpha 会到 CPU 吗？**
`convert_back_from_rgba` 只还原 rgb，丢 alpha。CPU 侧拿不到 alpha，需要 alpha 时不能用门面 `CV::gpu::interpolate_frame`。

**Q8：`flow_field` 尺寸与帧不同会怎样。**
着色器约束要求一致（§2）。不一致会越界读，未定义行为。上层 `motion_compensate` 不校验。

**Q9：能否用任意格式的光流？**
必须 `rg16f`（半精度）。`CV_32FC2` 的 CPU 光流传入前需转 `rg16f` 上传（`convert_flow_to_half`）。

**Q10：dispatch 是 16×16 还是 8×8？**
16×16（逐像素，无邻域共享内存）。与 [frame_blend_shader.md](./frame_blend_shader.md) 一致，与 [optical_flow_shader.md](./optical_flow_shader.md) 的 8×8 不同。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| `time_ratio` 值域无校验 | 传越界值产生拉伸/压缩，无错误报告。手册已说明 |
| alpha 只有 5 级量化 | 软有效性的精度受限，见 §5.1 |
| `flow_field` 尺寸无校验 | 不一致时越界读，未定义行为 |

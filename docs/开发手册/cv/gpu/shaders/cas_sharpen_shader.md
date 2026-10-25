# cas_sharpen_shader 手册

> 模块文件：`include/CV/gpu/shaders/cas_sharpen_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：CAS 风格锐化计算着色器（GLSL + HLSL 双变体）。基于 3×3 邻域均值的锐化，可选对比度增强。
> 交叉链接：[lanczos_upscale_shader.md](./lanczos_upscale_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)、[../../scaling/cas_sharpen.md](../../scaling/cas_sharpen.md)

> ⚠️ 着色器名带 CAS，但实现不是标准 AMD CAS。源码注释口径："基于局部均值的锐化"，公式是 `sharpened = center + sharpness * (center - avg)`。与 [../../scaling/cas_sharpen.md](../../scaling/cas_sharpen.md) 的 CPU 实现同一口径（两者都不宣称符合 AMD 官方算法）。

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

每输出像素一线程，对输入帧做基于局部均值的锐化，可选对比度增强。

| 项 | 说明 |
|---|---|
| 邻域均值 | 3×3 邻域均值 `avg` |
| 锐化 | `sharpened = center + sharpness * (center - avg)` |
| 对比度（可选） | `contrast > 0` 时绕中值 0.5 拉伸：`sharpened = 0.5 + (sharpened - 0.5) * (1.0 + contrast * 0.5)` |
| 边界 | 图像最外圈 1 像素（`x<1 / x>=width-1 / y<1 / y>=height-1`）直接拷贝输入 |
| tile 窗口切分（R2） | 只处理 `[tile_offset, tile_end)` 窗口内的输出像素。整图纹理常驻时 3×3 邻域采样天然全局正确，tile 无需 overlap 余量；tile 覆盖整图时与整图单次 dispatch 完全等价 |

`sharpness` 与 `contrast` 的夹取范围与 CPU 侧一致：`sharpness ∈ [0,2]`、`contrast ∈ [0,1]`（调用方夹取，着色器不重复校验）。

常量定义：

```cpp
inline const char* k_cas_sharpen_glsl = R"(#version 430 ...)";
inline const char* k_cas_sharpen_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_cas_shader(backend)`。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `input_image` | rgba8 | readonly | 输入帧 |
| `binding = 1` | `output_image` | rgba8 | writeonly | 输出帧 |

HLSL 对应 `u0 = input_image`、`u1 = output_image`。

<a id="3"></a>
## 3. push constant 布局

GLSL `push_constant_1_N` 与 HLSL `cbuffer b0`（`SharpenParams`）字段序严格一致。8 个参数：6 个 int 在前 + 2 个 float 收尾（float 以 `uint32` 位模式传入）。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 图像宽（像素） |
| `1_1` | `height` | int | 图像高 |
| `1_2` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_3` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_4` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_5` | `tile_end_y` | int | tile 右下开区间边界 Y |
| `1_6` | `sharpness` | float（位模式） | 锐化强度，`[0,2]` |
| `1_7` | `contrast` | float（位模式） | 对比度增益，`[0,1]` |

HLSL 侧的 `cbuffer` 声明是"6 个 int（width/height + tile 4 参数，int 全部在前）+ 2 个 float（sharpness/contrast）"，即 float 在尾部。这是通用规则：int 参数排前、float 参数排尾（[../compute_shaders.md](../compute_shaders.md) §5.1）。

构造器：`make_cas_sharpen_push_constants(width, height, off_x, off_y, end_x, end_y, sharpness, contrast)`（`gpu_backend.cpp`），把 float 以 `uint32` 位模式写入。

<a id="4"></a>
## 4. 线程映射

| 项 | 值 |
|---|---|
| `local_size` | 16×16（HLSL `[numthreads(16,16,1)]`） |
| 全局 ID | 每输出像素一个 |
| 坐标 | `coord = tile_offset + 全局 ID` |
| 早退 | `coord.x >= tile_end_x` 或 `coord.y >= tile_end_y` 直接返回 |
| 边缘判断 | 基于**全局坐标**与整图 `width/height`，与 tile 无关 |

最后一条是关键：tile 内部像素若处在整图边缘，仍按整图边缘规则（拷贝输入）处理。tile 切分不会让边缘判断失效。

<a id="5"></a>
## 5. 行为详解

### 5.1 边缘处理

最外圈 1 像素（`x < 1`、`x >= width - 1`、`y < 1`、`y >= height - 1`）直接拷贝输入，不参与锐化。这与 CPU 侧一致（[../../scaling/cas_sharpen.md](../../scaling/cas_sharpen.md) 记录了同一规则）。

后果：放大后再锐化时，边缘一圈像素的锐化效果丢失。需要全图锐化时，先 pad 再锐化再裁，或接受一圈未锐化。

### 5.2 对比度增强

`contrast > 0` 时才应用，公式 `sharpened = 0.5 + (sharpened - 0.5) * (1.0 + contrast * 0.5)`。中值固定 0.5，按 rgba8 的归一化值域（0..1）拉伸。

`contrast = 0` 时该步完全跳过（`1.0 + 0 = 1.0`，乘 1 无变化）。`contrast` 夹取到 `[0,1]`，超过会过度拉伸导致饱和。

### 5.3 与 CPU 侧的差异

| 项 | GPU（本 shader） | CPU（`CV::scaling::cas_sharpen`） |
|---|---|---|
| 边缘 | 1 像素拷贝 | 1 像素拷贝 |
| 夹取 | 上层 `[0,2]`/`[0,1]` | 同 |
| 通道数非 1/3 | 返回 clone | clone 返回 |
| 精度 | FP32 | double |
| 实现 | 局部均值 | 局部均值（同一口径） |

CPU 侧对通道数非 1/3 的输入 clone 返回（原样），GPU 侧按 rgba8 处理（非 1/3/4 通道会被 `convert_to_rgba` 按 4 通道解释，结果异常）。调用方前置约束：只传 1/3/4 通道 8 位图。

### 5.4 tile 等价性

3×3 邻域采样是全局的（`coord = tile_offset + gid` + 邻域偏移 clamp 到整图边界），tile 之间无信息共享。tile 覆盖整图时与整图单次 dispatch 逐位一致。整图纹理常驻，tile 无需 overlap 余量（与 block 匹配类的光流着色器一致）。

<a id="6"></a>
## 6. 完整示例

经 `CV::gpu::cas_sharpen` 门面调用的完整可编译示例见 [../gpu.md](../gpu.md) §6。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl = CV::gpu::shaders::get_cas_shader(gpu_backend_type::opengl);
    const char* hlsl = CV::gpu::shaders::get_cas_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);

    // push constant：6 int + 2 float（float 以 uint32 位模式）
    int pc[8] = {
        1280, 720,            // width, height
        0, 0, 1280, 720,      // tile_offset_x/y, tile_end_x/y
        0, 0                  // sharpness, contrast（位模式，这里给 0 = 不锐化不对比）
    };
    float sharpness = 0.5f, contrast = 0.3f;
    std::memcpy(&pc[6], &sharpness, sizeof(float));
    std::memcpy(&pc[7], &contrast, sizeof(float));
    std::printf("push constant ints: %d, sharpness bits=%08x\n",
                8, static_cast<unsigned>(pc[6]));
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：锐化后边缘一圈没变化。**
设计如此：最外圈 1 像素拷贝输入（§5.1）。要全图锐化需先 pad。

**Q2：`sharpness` 传 2.0 画面过度锐化。**
`sharpness = 2.0` 是夹取上限，对应 `center + 2*(center - avg)`，会放大噪声。一般用 0.3-0.8。参见 [../../scaling/cas_sharpen.md](../../scaling/cas_sharpen.md) 的取值建议。

**Q3：`contrast` 传 0 后仍有轻微变化。**
`contrast = 0` 时对比度步跳过，但锐化步（`sharpness`）仍在生效。要完全不处理，`sharpness` 也传 0。

**Q4：非 1/3 通道输入会怎样。**
`convert_to_rgba` 对 `CV_8UC4` 原样返回，对其余通道数（如 `CV_8UC2`）也原样返回但按 rgba8 解释，导致结果异常。前置约束是 1/3/4 通道 8 位。

**Q5：与 `lanczos_upscale` 能共用一个 dispatcher 吗？**
不能。一个 dispatcher 只绑一个着色器（`create_pipelines` 创建 11 个独立实例）。共用需 `set_shader` 切换，编译开销大且缓存失效。

**Q6：为什么 CAS 名字与实现不符？**
命名沿用工程惯例（"CAS 风格"），实现是局部均值锐化，不是 AMD 官方 CAS 算法（§注释与 [../../scaling/cas_sharpen.md](../../scaling/cas_sharpen.md) 同一口径）。

**Q7：`binding = 0/1` 能互换吗？**
不能，读写权限固定。

**Q8：dispatch 需要几个 tile？**
`make_tile_grid(width, height, make_max_tile_dim(device, 16, k_max_texture_dimension))`，与 `lanczos_upscale` 同一套（16×16 工作组）。

**Q9：锐化结果与 CPU 不一致。**
精度差异（FP32 对 double）与通道处理差异。详见 §5.3。

**Q10：`contrast` 大于 1 会怎样。**
夹取到 1（调用方 `config.contrast` 夹取 `[0,1]`）。超过 1 会过度拉伸导致高光/阴影饱和，GPU 侧不重复校验。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| 非 1/3/4 通道输入未拦截 | GPU 侧不校验，`convert_to_rgba` 原样通过。手册已说明前置约束 |
| 与 CPU 侧的边界/退化分支差异 | 正常输入下结论一致，极端输入下未对比验证 |

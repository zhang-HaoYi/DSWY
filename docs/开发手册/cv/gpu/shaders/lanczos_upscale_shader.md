# lanczos_upscale_shader 手册

> 模块文件：`include/CV/gpu/shaders/lanczos_upscale_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：Lanczos 图像放大计算着色器（GLSL + HLSL 双变体）。
> 交叉链接：[cas_sharpen_shader.md](./cas_sharpen_shader.md)、[../compute_shaders.md](../compute_shaders.md)、[../gpu_backend.md](../gpu_backend.md)、[../../scaling/lanczos.md](../../scaling/lanczos.md)

> ⚠️ 本目录下 10 个 shader 头都是纯常量，不含可执行代码。它们定义的是 `CV::gpu::shaders::k_xxx_glsl` 与 `k_xxx_hlsl` 两个 `inline const char*`，由 `create_pipelines` 喂给 `compute_shader_dispatcher::set_shader`。描述的是 GPU 侧算法，与 CPU 侧 `CV::scaling::lanczos` 是两套独立实现。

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

每输出像素一线程，把该像素反映射到源坐标，在 `2*window_size × 2*window_size` 的源窗口内做加权采样。

| 项 | 说明 |
|---|---|
| 权重 | 可分离的 Lanczos 核 `lanczos_kernel(x, window)`，二维权重 `wx*wy` |
| 归一化 | `\|total_weight\| > 0` 时按权重和归一化；权重和接近 0 则用绝对值和 |
| 窗口完全越界 | 回退为对源图的 clamp 最近采样 |
| 越界处理 | 源索引 clamp 到 `[0, size-1]`，边缘复制 |
| tile 窗口切分（R2） | 只处理 `[tile_offset, tile_end)` 窗口内的输出像素，dispatch 维度为 tile 宽高。整图纹理常驻时，tile 窗口覆盖整图即与整图单次 dispatch 完全等价 |

`window_size > 0` 是硬约束（`push_constant` 注释）。`window_size = 3` 为典型值（CPU 侧 [../../scaling/lanczos.md](../../scaling/lanczos.md) 的默认窗口）。

常量定义：

```cpp
inline const char* k_lanczos_upscale_glsl = R"(#version 430 ...)";
inline const char* k_lanczos_upscale_hlsl = R"(...)";
```

选择器：`CV::gpu::shaders::get_lanczos_shader(backend)`，`directx12` 返回 HLSL，其余返回 GLSL。

<a id="2"></a>
## 2. binding 布局

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `input_image` | rgba8 | readonly | 源图 |
| `binding = 1` | `output_image` | rgba8 | writeonly | 目标图 |

HLSL 对应 `u0 = input_image`、`u1 = output_image`。两侧绑定序一致。

<a id="3"></a>
## 3. push constant 布局

GLSL 用 `push_constant_1_N`，HLSL 用 `cbuffer b0`（`UpscaleParams`），字段序严格一致。全部 9 个 `int`，本算子无 float 参数。

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `src_width` | int | 源图宽（像素） |
| `1_1` | `src_height` | int | 源图高 |
| `1_2` | `dst_width` | int | 目标图宽 |
| `1_3` | `dst_height` | int | 目标图高 |
| `1_4` | `window_size` | int | Lanczos 窗口（`> 0`） |
| `1_5` | `tile_offset_x` | int | tile 左上角全局坐标 X |
| `1_6` | `tile_offset_y` | int | tile 左上角全局坐标 Y |
| `1_7` | `tile_end_x` | int | tile 右下开区间边界 X |
| `1_8` | `tile_end_y` | int | tile 右下开区间边界 Y |

构造器：`make_upscale_push_constants(src_w, src_h, dst_w, dst_h, window_size, off_x, off_y, end_x, end_y)`（`gpu_backend.cpp`），9 个 `int` 全在窗口参数之后。

三条通用约束（本目录所有 shader 一致，见 [../compute_shaders.md](../compute_shaders.md) §5.1）：

1. `push_constant_1_N` 全部为 `int`，float 参数以 `uint32` 位模式传入，着色器内 `intBitsToFloat` 还原。本算子无 float 参数。
2. `N` 与 HLSL `cbuffer` 字段顺序严格一致。
3. `tile_end` 须与整图边界取 `min`；tile 宽高 `<= 0` 时调用方回退整图单 tile。

`PI = 3.14159265359` 定义在着色器内部，勿从外部传入。

<a id="4"></a>
## 4. 线程映射

| 项 | 值 |
|---|---|
| `local_size` | 16×16（HLSL `[numthreads(16,16,1)]`） |
| 全局 ID | 每输出像素一个 |
| 坐标计算 | `coord = tile_offset + 全局 ID` |
| 早退 | `coord.x >= tile_end_x` 或 `coord.y >= tile_end_y` 直接返回 |

`local_size` 必须与 `create_pipelines` 传给 `set_shader` 的值一致（本管线固定 16×16）。不一致会静默错位。

<a id="5"></a>
## 5. 行为详解

### 5.1 Lanczos 核

可分离：`w(x,y) = lanczos_kernel(x, window) * lanczos_kernel(y, window)`。`lanczos_kernel` 在 `|x| >= window` 处为 0，`x = 0` 处为 1，用 `sinc(x) * sinc(x/window)` 定义。

GPU 侧用的核公式与 CPU 侧一致（详见 [../../scaling/lanczos.md](../../scaling/lanczos.md) §5.1），但 GPU 侧浮点是 `float`（FP32），CPU 侧是 `double`，最终结果会有细微差异。半精度中间量在放大路径不适用（图像为 rgba8，权重在 FP32 累加）。

### 5.2 tile 等价性

源码注释明确"tile 窗口覆盖整图时与整图单次 dispatch 完全等价"。原因是采样坐标是全局的（`coord = tile_offset + gid`），每 tile 之间无信息共享，3×3/窗口采样天然全局正确，tile 无需 overlap 余量。

`tiles = 1`（`tile_w >= dst_w` 且 `tile_h >= dst_h`）时退化为单次 dispatch，与整图路径逐位一致。

### 5.3 边缘与退化

| 情况 | 行为 |
|---|---|
| 源索引越界 | clamp 到 `[0, size-1]`，边缘复制 |
| 权重和 `total_weight == 0` | 回退 clamp 最近采样 |
| 权重和接近 0 | 用绝对值和 `total_weight_abs` 归一化 |
| 窗口完全越界 | 同 `total_weight == 0` |

与 CPU 侧的差异：CPU 侧 `lanczos` 的退化最近邻分支是 `total_weight_abs == 0`（见 [../../scaling/lanczos.md](../../scaling/lanczos.md)），GPU 侧的触发条件是 `|total_weight| > 0` 之外的分支。两者在正常输入下结论一致，极端退化输入下可能有边界差异。

### 5.4 与 CPU 侧 `scaling::lanczos` 的对比

| 项 | GPU（本 shader） | CPU（`CV::scaling::lanczos`） |
|---|---|---|
| 浮点精度 | FP32 | double |
| 通道处理 | rgba8 整体采样 | 按通道循环，1/3/4 通道分别处理 |
| 亮度保持 | 无 | `preserve_luminance` 可选（双层保持） |
| 退化回退 | clamp 最近 | `total_weight_abs == 0` 时最近邻 |
| 边缘 | clamp 复制 | clamp 复制 |

`preserve_luminance` 是 CPU 侧独有，GPU 路径不消费。要 GPU 优先的亮度保持，需在业务层对结果做一次后处理。

<a id="6"></a>
## 6. 完整示例

不直接调用 shader，而是经 `CV::gpu::upscale` 门面。完整可编译示例见 [../gpu.md](../gpu.md) §6。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    const char* glsl = CV::gpu::shaders::get_lanczos_shader(gpu_backend_type::opengl);
    const char* hlsl = CV::gpu::shaders::get_lanczos_shader(gpu_backend_type::directx12);

    std::printf("glsl head: %.12s\n", glsl);      // "#version 43"
    std::printf("hlsl has cbuffer: %d\n",
                std::strstr(hlsl, "cbuffer") != nullptr ? 1 : 0);

    // 手动构造 9 个 int 的 push constant 数组（对应 §3 的字段序）
    int pc[9] = {
        1280, 720,        // src_width, src_height
        2560, 1440,       // dst_width, dst_height
        3,                // window_size
        0, 0, 2560, 1440  // tile_offset_x/y, tile_end_x/y（整图单 tile）
    };
    std::printf("push constant ints: %d\n", 9);
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：放大 2× 与 CPU `scaling::scale_by_ratio(2.0f)` 结果不同。**
精度差异（FP32 对 double）与通道处理方式差异。详见 §5.4。要完全一致只能用 CPU。

**Q2：`window_size` 传 0 会怎样。**
着色器注释要求 `window_size > 0`，`create_pipelines` 不校验。传 0 时 `lanczos_kernel` 分母为 0，产生 NaN 或除零，输出为未定义。上层 `CV::gpu::upscale` 也不钳制。

**Q3：tile 越界或 tile_end 不含 min 会怎样。**
`coord >= tile_end` 的早退由 `tile_end` 决定。若 `tile_end` 大于整图尺寸，超出部分会写到输出纹理之外（越界写）。GPU 实现靠 `tile_end` 与整图边界取 `min` 保证安全（构造器已做），手工构造 push constant 时务必自行 `min`。

**Q4：能不能传 float 的 `window_size`？**
不能。`push_constant_1_N` 全 `int`，`window_size` 是整数。要亚像素窗口需改着色器。

**Q5：GLSL 与 HLSL 结果一致吗？**
理论上一致（同核同算术）。实际受浮点实现差异（`sinc` 计算、`mix` 精度）影响，跨后端可能有 ULP 级差异。工程内一般不对比，只对比单后端的复现性。

**Q6：为什么 dispatch 是 16×16 而不是 8×8？**
逐像素算子（非块匹配）用 16×16，块匹配类用 8×8（共享内存预算）。改动需同步 `create_pipelines` 的 `local_size` 与 `make_max_tile_dim` 的入参，否则 tile 与工作组不匹配。

**Q7：`binding = 0` 与 `binding = 1` 能互换吗？**
不能。`input_image` 只读、`output_image` 只写，互换会触发 GLSL/HLSL 的读写权限错误（或静默写到输入纹理）。

**Q8：shader 源码串能改后重载吗？**
`compute_shader_dispatcher::set_shader` 可重复调用（在 `initialize` 之后）。但运行时改源码需要重新编译，代价大且缓存失效。生产环境应静态编译进二进制。

**Q9：为什么使用 `inline const char*` 而不是 `constexpr`？**
两者在 C++17 下对字符串常量等价。`inline` 变量保证多翻译单元不重复定义，见 [../compute_shaders.md](../compute_shaders.md) Q10。

**Q10：与 `CAS_sharpen` 管线的局部尺寸不同？**
`lanczos_upscale` 与 `cas_sharpen` 都是 16×16（逐像素）。`optical_flow` 系列是 8×8。完整对照见 [../compute_shaders.md](../compute_shaders.md) §4.1 表。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `gpu_backend.cpp` 调用点，未在本环境运行验证 |
| `window_size` 无上界校验 | 上限受浮点精度与计算量约束（`2w × 2w` 窗口），无硬限 |
| 与 CPU 侧退化分支的边界差异 | 见 §5.3，正常输入下一致，极端退化输入下未对比验证 |

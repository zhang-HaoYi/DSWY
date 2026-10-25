# compute_shaders 模块手册

> 模块文件：`include/CV/gpu/compute_shaders.h`（header-only，无对应 `.cpp`）
> 职责：`CV::gpu::shaders` 着色器门面。定义 `gpu_backend_type` 枚举，聚合 9 个 shader 头文件，提供 11 个 `get_xxx_shader(backend)` 选择器。
> 交叉链接：[gpu_backend.md](./gpu_backend.md)、[gpu_backend_decl.md](./gpu_backend_decl.md)、[gpu.md](./gpu.md)、[shaders/optical_flow_shader.md](./shaders/optical_flow_shader.md)

> ⚠️ `include/CV/cv.h` 不聚合本头。使用 `CV::gpu::gpu_backend_type` 或着色器选择器时必须显式包含。

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只做三件事：定义 `gpu_backend_type`、聚合 shader 头、按后端返回对应源码串。不编译、不校验、不缓存 |
| 存在理由 | 着色器源码本体已按"每着色器一文件"拆分到 `shaders/` 目录，本头是聚合入口，保证 `gpu_backend.cpp` 只需 include 一个头 |
| 设计要点 1 | `gpu_backend_type` 枚举定义于此而非 `gpu_backend_decl.h`。原因见 §3.1 |
| 设计要点 2 | 选择器是纯三元表达式，`directx12` 选 HLSL，其余（含 `none`、`opengl`、`vulkan`、`cpu`）一律选 GLSL |
| 设计要点 3 | 每个 shader 头同时含 GLSL 与 HLSL 两套源码串，命名统一 `k_<name>_glsl` / `k_<name>_hlsl` |
| 注释与实现的偏差 | 头部第 6 行注释写"5 个 get_xxx_shader(backend) 选择器"，实际有 11 个（见 §4）。注释过时，以实现为准 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/gpu/compute_shaders.h"    // 通常经 gpu_backend_decl.h 传递引入
```

```text
compute_shaders.h
├── <cstdint>
├── shaders/lanczos_upscale_shader.h        Lanczos 放大
├── shaders/cas_sharpen_shader.h            CAS 锐化
├── shaders/optical_flow_shader.h           块匹配光流 + 金字塔细化（R4）
├── shaders/motion_compensate_shader.h      光流运动补偿（前向扭曲）
├── shaders/frame_blend_shader.h            帧加权混合
├── shaders/flow_upsample_shader.h          光流初值上采样（R5）+ 倍率自适应变体（R1）
├── shaders/flow_median_shader.h            光流场中值滤波（R8）
├── shaders/flow_consistency_shader.h       光流前后向一致性可见性图（R10）
└── shaders/frame_blend_occlusion_shader.h  遮挡感知帧混合（R10）
```

> ⚠️ `shaders/stereo_depth_shader.h` **不在**本头的聚合列表中。它只有 GLSL 一套（无 HLSL），由 `src/CV/camera/stereo_camera.cpp` 直接包含，不在 `CV::gpu::shaders` 的选择器体系内。手册见 [shaders/stereo_depth_shader.md](./shaders/stereo_depth_shader.md)。

链接：本头不产生符号，纯内联常量与内联函数。

<a id="3"></a>
## 3. 类型定义

### 3.1 `enum class gpu_backend_type`

```cpp
enum class gpu_backend_type {
    none,
    directx12,
    opengl,
    vulkan,
    cpu
};
```

| 枚举值 | 整数 | 实际可用性 |
|---|---|---|
| `none` | 0 | 语义值（"未指定"），不是后端 |
| `directx12` | 1 | Windows 可用；`create_context` 有实现 |
| `opengl` | 2 | 跨平台；`create_context` 有实现 |
| `vulkan` | 3 | 占位，无实现（`create_context` 落 `default` 返回 `nullptr`） |
| `cpu` | 4 | 占位，无实现 |

枚举定义在本头而非 `gpu_backend_decl.h`，`.cpp` 注释（`gpu_backend_decl.h` 第 7-9 行）给出原因：`gpu_backend_decl.h` 等依赖此枚举，放这里保证单一定义点。

选择器对枚举值的处理：只有 `directx12` 走 HLSL 分支，`none`/`vulkan`/`cpu` 也返回 GLSL。这是有意为之的保守默认（见 §5.2）。

### 3.2 `CV::gpu::shaders` 命名空间中的源码串

10 个 shader 头各定义一对（`k_xxx_glsl` / `k_xxx_hlsl`），共 20 个 `inline const char*` 常量。完整清单见 §4.2。

`optical_flow_shader.h` 是唯一含两对常量的文件（`k_optical_flow_*` 与 `k_optical_flow_refine_*`）。`flow_upsample_shader.h` 同样含两对（`k_flow_upsample_*` 与 `k_flow_upsample_scale_*`）。

<a id="4"></a>
## 4. API 参考

### 4.1 11 个选择器

签名统一为 `inline const char* get_xxx_shader(gpu_backend_type backend)`，返回 `k_xxx_hlsl` 或 `k_xxx_glsl`。

| 选择器 | 返回常量 | 所属文件 | 用途 | `local_size` |
|---|---|---|---|---|
| `get_lanczos_shader` | `k_lanczos_upscale_*` | lanczos_upscale_shader.h | Lanczos 放大 | 16×16 |
| `get_cas_shader` | `k_cas_sharpen_*` | cas_sharpen_shader.h | CAS 锐化 | 16×16 |
| `get_optical_flow_shader` | `k_optical_flow_*` | optical_flow_shader.h | 块匹配光流 | 8×8 |
| `get_optical_flow_refine_shader` | `k_optical_flow_refine_*` | optical_flow_shader.h | 金字塔细化（亚像素抛物线拟合，R4） | 8×8 |
| `get_flow_upsample_shader` | `k_flow_upsample_*` | flow_upsample_shader.h | 光流初值上采样（R5） | 8×8 |
| `get_flow_upsample_scale_shader` | `k_flow_upsample_scale_*` | flow_upsample_shader.h | 倍率自适应上采样（R1，任意整数倍） | 8×8 |
| `get_flow_median_shader` | `k_flow_median_*` | flow_median_shader.h | 光流场 3×3 中值滤波（R8） | 16×16 |
| `get_motion_compensate_shader` | `k_motion_compensate_*` | motion_compensate_shader.h | 前向扭曲（warp） | 16×16 |
| `get_flow_consistency_shader` | `k_flow_consistency_*` | flow_consistency_shader.h | 前后向一致性可见性图（R10） | 16×16 |
| `get_frame_blend_shader` | `k_frame_blend_*` | frame_blend_shader.h | 帧加权混合 | 16×16 |
| `get_frame_blend_occlusion_shader` | `k_frame_blend_occlusion_*` | frame_blend_occlusion_shader.h | 遮挡感知混合（R10） | 16×16 |

`local_size` 列是 `create_pipelines` 传给 `set_shader` 的值，不是着色器内部硬编码。两者必须一致（`shader_source` 内 `layout(local_size_x=...)` 与 `create_pipelines` 的 `local_size` 匹配），否则 dispatch 静默错位。见 [gpu_backend.md](./gpu_backend.md) §5.1。

### 4.2 常量命名对照

| 常量 | 类型 | 所属文件 |
|---|---|---|
| `k_lanczos_upscale_glsl` / `_hlsl` | `inline const char*` | lanczos_upscale_shader.h |
| `k_cas_sharpen_glsl` / `_hlsl` | 同 | cas_sharpen_shader.h |
| `k_optical_flow_glsl` / `_hlsl` | 同 | optical_flow_shader.h |
| `k_optical_flow_refine_glsl` / `_hlsl` | 同 | optical_flow_shader.h |
| `k_flow_upsample_glsl` / `_hlsl` | 同 | flow_upsample_shader.h |
| `k_flow_upsample_scale_glsl` / `_hlsl` | 同 | flow_upsample_shader.h |
| `k_flow_median_glsl` / `_hlsl` | 同 | flow_median_shader.h |
| `k_motion_compensate_glsl` / `_hlsl` | 同 | motion_compensate_shader.h |
| `k_flow_consistency_glsl` / `_hlsl` | 同 | flow_consistency_shader.h |
| `k_frame_blend_glsl` / `_hlsl` | 同 | frame_blend_shader.h |
| `k_frame_blend_occlusion_glsl` / `_hlsl` | 同 | frame_blend_occlusion_shader.h |

`inline` 变量（C++17）保证多翻译单元包含不产生重复定义符号。

### 4.3 `gpu_backend_type` 的字符串映射

本头不提供 `backend_type_to_string`。该函数在 [gpu_backend_decl.md](./gpu_backend_decl.md) §4 的私有辅助中，`directx12` → `"DirectX12"`、`opengl` → `"OpenGL"`、`vulkan` → `"Vulkan"`、其余（含 `none`、`cpu`）→ `"None"`。

<a id="5"></a>
## 5. 行为详解

### 5.1 双后端同构的约定

每个着色器头同时提供 GLSL 与 HLSL 两套源码，且满足三条约束（各 shader 头注释重复声明）：

| 约束 | 说明 |
|---|---|
| `push_constant_1_N` 命名 | GLSL 侧 uniform 必须命名为 `push_constant_1_0`、`push_constant_1_1` ... |
| 全 int 参数 | float 参数以 `uint32` 位模式传入，着色器内 `intBitsToFloat` 还原 |
| 字段顺序一致 | GLSL 的 `push_constant_1_N` 序号与 HLSL `cbuffer b0` 字段顺序严格一致 |

这三条是跨后端一致性的硬约束。任何一侧改了字段序而另一侧未同步，DX12 与 OpenGL 会出现行为分叉。详情见 [shaders/optical_flow_shader.md](./shaders/optical_flow_shader.md) 的 push constant 布局。

### 5.2 为什么 `none`/`vulkan`/`cpu` 返回 GLSL

选择器的判据是 `backend == directx12`，其余一律 GLSL。原因：`create_context` 对 `vulkan`/`cpu` 返回 `nullptr`，这些枚举值在当前实现下不可能进入 `create_pipelines`。若将来加 `vulkan` 后端，选择器需显式加分支（Vulkan 用 GLSL 语法但需改 `#version` 与描述符绑定写法，不能直接用现有 GLSL）。

### 5.3 `optical_flow_shader.h` 与 `flow_upsample_shader.h` 的双常量

两个文件各含两对常量，对应两条不同的管线：

| 文件 | 第一对 | 第二对 |
|---|---|---|
| optical_flow_shader.h | `k_optical_flow_*`（块匹配全搜索） | `k_optical_flow_refine_*`（亚像素抛物线拟合，R4） |
| flow_upsample_shader.h | `k_flow_upsample_*`（金字塔层间上采样，R5） | `k_flow_upsample_scale_*`（任意整数倍率上采样，R1） |

选择器与文件不是一对一：`get_optical_flow_refine_shader` 取的是 `optical_flow_shader.h` 的第二对，`get_flow_upsample_scale_shader` 取的是 `flow_upsample_shader.h` 的第二对。改造时注意别把选择器与文件错配。

### 5.4 `stereo_depth_shader.h` 的独立性

| 项 | 说明 |
|---|---|
| 不在门面聚合列表 | 无对应 `get_xxx_shader` 选择器 |
| 只有 GLSL | 无 `k_stereo_depth_hlsl` |
| 用途 | `StereoCamera` 的视差深度计算（三段：正向匹配、反向匹配、左右一致性合成、EMA） |
| 使用方式 | `src/CV/camera/stereo_camera.cpp` 直接 `#include "CV/gpu/shaders/stereo_depth_shader.h"` |

手册见 [shaders/stereo_depth_shader.md](./shaders/stereo_depth_shader.md)。它的 `push_constant` 与 binding 约定独立于本门面体系，不受 §5.1 三条约束覆盖（因为它无 HLSL 侧）。

<a id="6"></a>
## 6. 完整示例

以下示例展示按后端选择着色器（含全部所需 `#include`，可直接编译）。未在本环境运行验证。

```cpp
#include "CV/gpu/compute_shaders.h"
#include <cstdio>
#include <cstring>

int main() {
    using CV::gpu::gpu_backend_type;

    // 1. 枚举值可直接打印（无内置字符串映射，需自行 switch）
    gpu_backend_type backend = gpu_backend_type::opengl;
    switch (backend) {
        case gpu_backend_type::directx12: std::printf("backend=DX12\n"); break;
        case gpu_backend_type::opengl:    std::printf("backend=GL\n");   break;
        default:                          std::printf("backend=other\n"); break;
    }

    // 2. 按后端取着色器源码
    const char* vs = CV::gpu::shaders::get_lanczos_shader(backend);
    std::printf("lanczos len=%zu, starts_with=#version:%d\n",
                std::strlen(vs),
                std::strncmp(vs, "#version", 8) == 0 ? 1 : 0);

    const char* vs_dx = CV::gpu::shaders::get_lanczos_shader(gpu_backend_type::directx12);
    std::printf("lanczos dx12 len=%zu, is_hlsl:%d\n",
                std::strlen(vs_dx),
                std::strncmp(vs_dx, "#version", 8) != 0 ? 1 : 0);

    // 3. 同一文件里两个选择器取不同常量
    const char* flow  = CV::gpu::shaders::get_optical_flow_shader(backend);
    const char* refine = CV::gpu::shaders::get_optical_flow_refine_shader(backend);
    std::printf("flow != refine: %d\n", flow != refine ? 1 : 0);

    // 4. 占位枚举返回 GLSL（不会进 create_pipelines，仅供参考）
    const char* v = CV::gpu::shaders::get_cas_shader(gpu_backend_type::vulkan);
    std::printf("vulkan cas is glsl: %d\n", std::strncmp(v, "#version", 8) == 0 ? 1 : 0);

    return 0;
}
```

要点：

| 要点 | 说明 |
|---|---|
| 选择器返回 `const char*` | 指向 `inline` 变量，生命周期是静态的，可长期保存 |
| 只判 `directx12` | 其余枚举（含 `none`、`cpu`）都返回 GLSL，见 §5.2 |
| 两个常量可能同一文件 | `optical_flow` 与 `optical_flow_refine` 同源文件，但地址不同 |
| 无字符串映射函数 | 本头不提供，用 `gpu_backend_decl.h` 的 `backend_type_to_string` 或自行 switch |

<a id="7"></a>
## 7. 常见问题

**Q1：`get_xxx_shader` 返回的字符串能直接编译吗？**
返回的是 GLSL 430 或 HLSL 源码文本，需交给 `rhi::compute_shader_config` 的 `shader_source` 字段，由 `compute_shader_dispatcher::set_shader` 编译。直接 `strlen` 只能看长度，不能验证语法。

**Q2：GLSL 与 HLSL 版本号是什么？**
GLSL 为 `#version 430`（各 shader 头的 `k_xxx_glsl` 开头）。HLSL 侧以 `cbuffer b0` 与 `RWTexture2D` 声明，无 `#version` 概念，shader model 由 RHI 编译参数决定（DX12 默认 `cs_5_0`）。

**Q3：`stereo_depth_shader.h` 为什么不走本门面？**
它只有 GLSL 一套，服务于 `StereoCamera` 的特定管线（三段加 EMA），与 `CV::gpu` 的通用算子集不在同一抽象层。见 §5.4。

**Q4：改了 push constant 字段顺序，为什么 OpenGL 正常 DX12 错乱？**
两条约束（§5.1）只在两侧同步改时才成立。GLSL 的 `push_constant_1_N` 序号与 HLSL `cbuffer` 字段序必须严格对齐。只改一侧会让 DX12 读到错位的字段值（float 位模式尤其明显，会变成极大的整数）。

**Q5：`get_flow_upsample_shader` 与 `get_flow_upsample_scale_shader` 的区别？**
前者是金字塔层间上采样（源与目标尺寸比固定为 2 的幂），后者是任意整数倍率上采样（`dst = src × k`），供 DX12 合并插帧的 `low_res_backward` 反向整图 upsample 批使用（R1）。两者的 push constant 布局不同，见 [shaders/flow_upsample_shader.md](./shaders/flow_upsample_shader.md)。

**Q6：头文件第 6 行注释说 5 个选择器，实际是 11 个。**
注释过时（拆分时未同步更新）。以 §4.1 表为准。这是一个注释偏差，不是功能缺陷。

**Q7：能不能直接读 `k_xxx_glsl` 常量做离线编译？**
可以，它们是 `inline const char*`。但注意 `#version 430` 与 `layout(local_size_x=...)` 必须与运行时 `create_pipelines` 传的 `local_size` 一致，否则离线编译产物与运行时不匹配。

**Q8：`gpu_backend_type::cpu` 会不会返回 CPU 着色器？**
不会。`cpu` 枚举落 `default` 分支返回 GLSL。当前无 CPU 后端实现，`create_context` 对它返回 `nullptr`。

**Q9：新增一个 shader 要改几处？**
三处：新建 `shaders/xxx_shader.h` 定义两套源码；在 `compute_shaders.h` 加 include 与 `get_xxx_shader` 选择器；在 `gpu_backend_decl.h` 加 dispatcher 成员并在 `gpu_backend.cpp` 的 `create_pipelines` 加创建与绑定。改 push constant 时两侧（GLSL/HLSL）必须同步，见 Q4。

**Q10：`inline const char*` 与 `constexpr const char*` 有区别吗？**
本头用 `inline` 变量（C++17）保证多翻译单元不重复定义。`constexpr` 也隐含 `inline`，两者在本用法下等价。改造为 `constexpr` 不会改变行为。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 头部注释写"5 个选择器"，实际 11 个 | 注释过时（`compute_shaders.h` 第 6 行）。无功能影响，建议同步注释 |
| `gpu_backend_type::vulkan` / `cpu` 无实现 | 选择器对它们返回 GLSL，`create_context` 对它们返回 `nullptr`。枚举占位未清除 |
| 选择器未对 `vulkan` 单独处理 | 将来若加 Vulkan 后端，现有 GLSL（`#version 430` + `layout(binding=...)`）与 Vulkan 的 SPIR-V 要求不匹配，需另写分支 |
| `stereo_depth_shader.h` 不在门面体系 | 设计选择（只 GLSL、供 camera 侧）。与 `CV::gpu` 算子的 push constant 约定不通用，见 §5.4 |
| 本头无 `backend_type_to_string` | 该函数在 `gpu_backend_decl.h` 的私有辅助里，不便复用。属接口可发现性问题，非缺陷 |

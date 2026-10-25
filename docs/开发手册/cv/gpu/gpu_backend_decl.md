# gpu_backend_decl 模块手册

> 模块文件：`include/CV/gpu/gpu_backend_decl.h`（纯声明头，无对应 `.cpp`；实现全部在 `src/CV/gpu/gpu_backend.cpp`）
> 职责：`GpuBackend`、`ComputeManager`、`GpuDeviceInfo` 与 `gpu_texture_cache` 前置声明的库模式声明面。
> 交叉链接：[gpu_backend.md](./gpu_backend.md)、[gpu.md](./gpu.md)、[compute_shaders.md](./compute_shaders.md)

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [旧版兼容接口](#6)
7. [完整示例](#7)
8. [常见问题](#8)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只声明类型与接口，不含算法实现。本头是"链接库时使用的那份声明" |
| 何时被使用 | `src/CV/gpu/gpu_backend.cpp` 第 15 行 `#define CV_FRAME_GPU_COMPILATION` 后包含 `gpu_backend.h`，该宏使 `gpu_backend.h` 转发到本头（`gpu_backend.h` 第 15-18 行）。外部使用者经 `gpu.h` 传递引入本头 |
| 与 `gpu_backend.h` 的分工 | 同一个类的两种形态：本头是"仅声明"，`gpu_backend.h` 的 `#else` 分支是"声明加内联实现"。二者互斥，不可同时进入同一链接 |
| 设计要点 1 | `gpu_texture_cache` 在本头只是前置声明（第 35 行），完整定义在 `.cpp` 的 `CV::gpu` 命名空间内。目的是不把 RHI 后端具体类型带进公有头 |
| 设计要点 2 | 11 个 dispatcher 成员在本头全部可见（第 152-180 行），header-only 分支只有 5 个。类布局因此不一致，混用即对象尺寸错配 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/gpu/gpu_backend_decl.h"   // 通常经 gpu.h 传递引入，不必直接包含
```

```text
gpu_backend_decl.h
├── #include "compute_shaders.h"            → gpu_backend_type、全部着色器源串、11 个 get_xxx_shader
├── #include "../../rhi/rhi.h"              → rhi::context、rhi::device、rhi::texture、backend_registry、
│                                             device_info、backend_type、extents3d、texture_* 枚举、command_pool
├── #include "../../rhi/compute_shader.h"   → rhi::compute_shader_dispatcher、compute_shader_config、
│                                             descriptor_binding、descriptor_type、shader_stage
├── #include "../scaling/scaling_config.h"  → CV::scaling::config
├── #include "../interpolation/interpolation_config.h"
│                                           → CV::interpolation::config
├── <memory> / <vector> / <string> / <chrono>
└── <opencv2/opencv.hpp>
```

三点值得注意：

| 现象 | 说明 |
|---|---|
| 对 rhi 用相对路径（`../../rhi/rhi.h`） | 依赖本文件位于 `include/CV/gpu/` 的层级。移动文件即断链 |
| `<chrono>` 被包含但本头未使用 | 成员与接口签名里没有 `std::chrono` 类型；实现文件用到 `steady_clock`。属冗余包含，不影响正确性 |
| 未包含 `message/print.hpp` | 本头的 inline 方法（第 92-125 行）不含日志调用，无需该头。header-only 分支（`gpu_backend.h`）的内联方法要 `print`，那边显式包含了 |

链接：本头不产生符号，实现由 `mylib_CV` 提供。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct GpuDeviceInfo`

```cpp
struct GpuDeviceInfo {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};
```

由 `GpuBackend::update_device_info()`（`.cpp` 第 4186-4196 行）填充，数据来源是 `m_device->get_device_info()`：

| 字段 | 来源表达式 | 备注 |
|---|---|---|
| `backend` | `m_backend_type` | 实际生效后端，不是 `initialize` 的入参 |
| `device_name` | `info.device_name` | 由 RHI 后端提供 |
| `max_work_group_size` | `info.max_compute_work_group_size` | 设备上报的单工作组最大线程数 |
| `vram_mb` | `info.dedicated_video_memory / (1024*1024)` | 整除截断；共享显存不计入，集显上常为 0 |
| `is_initialized` | 硬编码 `true` | 只在 `update_device_info()` 里置位。与 `GpuBackend::is_initialized()`（返回 `m_initialized`）含义不同，见 §9 |

`update_device_info()` 在 `initialize()` 成功路径靠后位置调用（`create_pipelines()` 之后、`m_initialized = true` 之前）。

### 3.2 `struct gpu_texture_cache`（前置声明）

本头只写 `struct gpu_texture_cache;`。完整定义在 `.cpp` 第 122-143 行，位于 `CV::gpu` 命名空间（非匿名）：

```cpp
struct gpu_texture_cache {
    lru_cache<uint64_t, std::unique_ptr<rhi::texture>> gl_textures{k_tex_cache_capacity};
#ifdef _WIN32
    lru_cache<uint64_t, std::unique_ptr<rhi::directx12::dx12_texture_staging>>
        dx12_stagings{k_tex_cache_capacity};
#endif
    void clear();   // 两个缓存一并清空
};
```

定义必须放在 `CV::gpu` 而不是匿名命名空间。`.cpp` 第 55-58 行注释给出原因：本头声明的访问器 `gpu_texture_cache& tex_cache()` 返回的是 `CV::gpu::gpu_texture_cache`，若定义在匿名命名空间会得到另一个不同类型，传引用时类型不匹配。

对使用者的影响：

| 场景 | 可行性 |
|---|---|
| 持有 `GpuBackend` 对象、调用公开算子 | 可以。缓存类型不需要可见 |
| 在 `.cpp` 之外声明 `gpu_texture_cache` 变量或访问其成员 | 不可以，是不完整类型 |
| 自行实现新的后端 impl 函数并接收缓存引用 | 只能在 `src/CV/gpu/` 编译单元内做，或把实现追加进同一文件 |

`tex_cache()` 是 private 成员（本头第 90 行声明），定义在 `.cpp` 第 3614-3616 行，返回 `*m_tex_cache`。`m_tex_cache` 在 `initialize` 中 `create_pipelines()` 之前 `make_unique` 创建。在 `initialize` 之前调用 `tex_cache()` 会解引用空 `unique_ptr`。当前所有调用点都在公开算子内部，而公开算子首行都判 `m_initialized`，实践中不会触达。

### 3.3 缓存键与槽位编码

本头第 28-34 行的注释是这段编码规则的公开说明入口，具体实现在 `.cpp`。

64 位键位段（`make_tex_cache_key`，`.cpp` 第 103-110 行）：

| 位段 | 宽度 | 内容 |
|---|---|---|
| 63..44 | 20 位 | `width & 0xFFFFF` |
| 43..24 | 20 位 | `height & 0xFFFFF` |
| 23..16 | 8 位 | `rhi::texture_format` 枚举值 |
| 15..0 | 8 位 | slot（R9 由 4 位扩为 8 位） |

槽位分段（`.cpp` 第 222-277 行的四组 `make_xxx_slot` 与注释对照表）：

| 段 | 计算式 | 实际值域 | 用途 |
|---|---|---|---|
| 通用段（GL） | 直接用绑定点 | 0..3 | 输入/输出纹理；光流 refine 另用 2/3 |
| 通用段（DX12） | `绑定点 << 1 \| 读回位` | 0..7 | 读回位区分同一绑定点的 upload 与 readback 两种 staging |
| R2 单算专用段 | 固定常量 | 44、`48+l`、`52+l`（设计区间 16..63） | DX12 单算子光流层间链：L0 读回 44、上层流 48+l、refine 初值 52+l |
| 逐层段 | `64 + level*16 + direction*8 + kind*2` | 64..127 | 金字塔各层帧（kind0）、层流（kind1）、refine 初值（kind2）、median 输出（kind3） |
| 逐帧段 | `128 + index*8 + kind*4 + direction` | 128..157 | 多中间帧的 warp 输出（kind0）与 blend 输出（kind1），仅 `index < 4` |
| 可见性图段 | `160 + kind` | 160..161 | R13 起单张 rg32f 的原始输出（kind0）与中值输出（kind1） |
| 低分辨率反向流段 | `164 + kind` | 164..165 | R1 `low_res_backward` 的反向整图流（kind0）与其中值输出（kind1） |

`kind` 的取值含义在逐层段：0=层帧输入（rgba8）、1=层流输出（rg16f）、2=refine 初值（rg16f）、3=median 输出（rg16f）。

LRU 容量 `k_tex_cache_capacity = 64`（`.cpp` 第 120 行，注释记录演进 8 → 32 → 64）。`.cpp` 第 279-296 行给出最坏并存键数核算：`levels=4`、`N=4`、`apply_median=true`、`occlusion_aware=true`、`low_res_backward=true` 时 `prev/curr 2 + 层帧 6 + 层流 8 + 初值 6 + median 2 + warp 8 + blend 4 + vis 2 + 低分辨率反向流 2 = 40 < 64`；`levels==3` 为 34，`==2` 为 28，`==1` 为 20。

`k_max_cached_middle_frames = 4`（`.cpp` 第 279 行）：`N > 4`（`factor > 5`，公开 API 未设上限）时逐帧输出超出逐帧段编码，退回函数局部 `unique_ptr` 持有，逐层纹理仍走缓存。

> ⚠️ 中途触发 LRU 驱逐的后果（`.cpp` 第 262-266 行注释）：`get_or_create` 在容量满时淘汰队尾，被淘汰的纹理对象立即析构，而调用栈上仍持有其引用的后续批 dispatch 会访问已释放对象。容量 64 的目的就是让单次插帧调用内永不驱逐。混用其他算子（放大、CAS）时残留键会挤占余量，容量 32 时余量仅 2，因此扩到 64。显存代价：64 张 640×480 RGBA8 纹理上限约 100-150MB。

### 3.4 `class GpuBackend` 成员一览

| 成员 | 类型 | 创建时机 | 说明 |
|---|---|---|---|
| `m_initialized` | `bool` | `initialize` 末尾置真 | 所有公开算子首行检查 |
| `m_backend_type` | `gpu_backend_type` | `select_backend` 结果 | 默认 `none` |
| `m_context` | `unique_ptr<rhi::context>` | `create_context` | 拥有 GL/DX12 上下文 |
| `m_device` | `shared_ptr<rhi::device>` | `m_context->get_device()` | `shared_ptr`：RHI 内部可能共享持有 |
| `m_device_info` | `GpuDeviceInfo` | `update_device_info` | 快照，不随设备状态变化更新 |
| `m_tex_cache` | `unique_ptr<gpu_texture_cache>` | `initialize`（`create_pipelines` 之前） | 声明位置在 dispatcher 之前：析构顺序为 dispatchers 先毁、缓存后清（注释第 136-137 行说明这是避免批内引用悬垂的刻意安排） |
| `m_dx12_cmd_pool` | `unique_ptr<rhi::command_pool>` | 仅 DX12 | 命令缓冲仍每次新建，池复用。池必须比其创建的命令缓冲活得久，由成员声明序保证 |
| `m_dx12_uav_load_additional_formats` | `bool` | 仅 DX12，`initialize` 检测一次 | `false` 时多处强制降级，见 §5.4 |
| 11 个 `unique_ptr<rhi::compute_shader_dispatcher>` | | `create_pipelines` | 见 §5.2 表 |

构造与析构：`GpuBackend() = default`；`~GpuBackend()` 定义在 `.cpp` 第 3609-3611 行，调 `shutdown()`。拷贝构造与拷贝赋值 `= delete`（第 52-53 行）。未声明移动操作，由于拷贝已被用户删除且含 `unique_ptr` 成员，移动构造/赋值也不会隐式生成。因此本类既不可拷贝也不可移动。

<a id="4"></a>
## 4. API 参考

本头声明的公开接口与语义（实现细节见 [gpu_backend.md](./gpu_backend.md) §5）：

| 声明 | 语义要点 |
|---|---|
| `bool initialize(gpu_backend_type preferred = none)` | 幂等（已初始化打 war 返回 `true`）；`preferred != none` 时不做可用性校验；失败不清理已建资源 |
| `void shutdown()` | 首行判 `!m_initialized` 直接返回；未初始化时不做任何释放 |
| `bool is_initialized() const` | inline，返回 `m_initialized` |
| `gpu_backend_type get_backend_type() const` | inline，返回 `m_backend_type` |
| `rhi::device* get_device() const` | inline，返回 `m_device.get()`。裸指针，有效性依赖后端存活 |
| `const GpuDeviceInfo& get_device_info() const` | inline，返回内部快照引用 |
| `cv::Mat upscale(const cv::Mat&, int, int, const CV::scaling::config& = {})` | 后端分派；未初始化或输入空返回空 Mat，无 CPU 回退 |
| `cv::Mat compute_optical_flow(prev, curr, const CV::interpolation::config& = {})` | 返回 `CV_32FC2`；DX12 下受特性门控 |
| `cv::Mat motion_compensate(frame, flow, time_ratio)` | warp 原语，不减号（原始语义） |
| `cv::Mat blend_frames(f1, f2, time_ratio)` | 权重 `1-t`/`t`；`hole_filling` 传 `false` |
| `cv::Mat generate_interpolated_frame(prev, curr, time_ratio, config = {})` | 四路径分派（GL 批处理 / DX12 合并 / DX12 逐级 / 其他后端逐级） |
| `std::vector<cv::Mat> generate_interpolated_frames(prev, curr, int factor, config = {})` | 返回 `factor-1` 帧；`factor < 2` 或输入无效返回空向量 |
| `cv::Mat cas_sharpen(const cv::Mat&, const CV::scaling::config& = {})` | 只消费 `sharpness`/`contrast` |
| `std::string get_backend_summary() const` | 四行文本，不含显存 |

私有辅助（本头内联实现，第 92-125 行）：

| 函数 | 行为 |
|---|---|
| `bool is_dx12_available()` | Windows 下查 `backend_registry` 是否注册 `directx12`；非 Windows 恒 `false`。非 static、非 const |
| `bool is_opengl_available()` | 查 `opengl` 是否注册，无平台条件（非 Windows 也查） |
| `unique_ptr<rhi::context> create_context(gpu_backend_type)` | `switch` 只处理 `directx12`（仅 Windows）与 `opengl`，其余落 `default` 返回 `nullptr` |
| `static string backend_type_to_string(gpu_backend_type)` | `directx12` → `"DirectX12"`、`opengl` → `"OpenGL"`、`vulkan` → `"Vulkan"`、`default`（含 `none` 与 `cpu`）→ `"None"` |

> ⚠️ `cpu` 枚举值没有对应字符串，会打印 `"None"`。`get_backend_summary()` 与初始化成功日志都用这个函数。当前无 CPU 后端实现，不影响运行，但读日志时注意 `"None"` 也可能来自 `cpu`。

<a id="5"></a>
## 5. 行为详解

### 5.1 声明面与实现面的成员差异

本头与 `gpu_backend.h` 的 header-only 分支声明的 `GpuBackend` 不是同一个类布局：

| 成员 | 本头（库模式） | `gpu_backend.h` header-only 分支 |
|---|---|---|
| 4 个基础成员（`m_initialized` 至 `m_device_info`） | 有 | 有 |
| `m_tex_cache` | 有 | 无 |
| `m_dx12_cmd_pool`、`m_dx12_uav_load_additional_formats` | 有（Windows） | 无 |
| dispatcher 数量 | 11 | 5（lanczos、cas、flow、warp、blend） |
| `tex_cache()` 访问器 | 有 | 无 |
| `generate_interpolated_frames` / `cas_sharpen`（`GpuBackend` 与 `ComputeManager` 层） | 有 | 无 |

后果：同一份外部代码若一处包含 `gpu.h`（走本头）、另一处包含 `gpu_backend.h`（走 header-only 分支），会产生两个不同定义的 `CV::gpu::GpuBackend`，属 ODR 违规。链接阶段表现为 `LNK2005`（`ComputeManager` 的 inline 方法与 `gpu_backend.obj` 中的定义重复），也可能表现为对象尺寸不一致引发的难以定位的问题。这正是 `gpu.h` 第 3-5 行注释警告的场景。

### 5.2 `create_pipelines()` 创建的 11 条管线

本头声明了 11 个 dispatcher 成员，`.cpp` 第 4041-4166 行逐条创建，每条都是 `make_unique` → `initialize(m_device)` → `set_shader(config)` 三步，任一步失败立即 `return false`（已创建的保留，由析构清理）。

| 成员 | 着色器选择器 | `local_size` | `name` |
|---|---|---|---|
| `m_lanczos_dispatcher` | `get_lanczos_shader` | 16×16 | `lanczos_upscale` |
| `m_cas_dispatcher` | `get_cas_shader` | 16×16 | `cas_sharpen` |
| `m_flow_dispatcher` | `get_optical_flow_shader` | 8×8 | `optical_flow` |
| `m_flow_refine_dispatcher` | `get_optical_flow_refine_shader` | 8×8 | `optical_flow_refine` |
| `m_flow_upsample_dispatcher` | `get_flow_upsample_shader` | 8×8 | `flow_upsample` |
| `m_flow_upsample_scale_dispatcher` | `get_flow_upsample_scale_shader` | 8×8 | `flow_upsample_scale` |
| `m_flow_median_dispatcher` | `get_flow_median_shader` | 16×16 | `flow_median` |
| `m_flow_consistency_dispatcher` | `get_flow_consistency_shader` | 16×16 | `flow_consistency` |
| `m_warp_dispatcher` | `get_motion_compensate_shader` | 16×16 | `motion_compensate` |
| `m_blend_dispatcher` | `get_frame_blend_shader` | 16×16 | `frame_blend` |
| `m_blend_occlusion_dispatcher` | `get_frame_blend_occlusion_shader` | 16×16 | `frame_blend_occlusion` |

要点：

| 要点 | 说明 |
|---|---|
| 块匹配类 8×8，逐像素类 16×16 | 与 tile 边长上限计算耦合：`make_max_tile_dim(device, local_size, cap)` 的 `local_size` 必须与创建管线时一致，否则按设备上报组数上限收紧出的 tile 尺寸与工作组不匹配（`.cpp` 第 358 行注释明确该约束） |
| 一个 dispatcher 只绑一个着色器 | 与 `StereoCamera` 同一约束（见 [../camera/stereo_camera.md](../camera/stereo_camera.md) §5.6）。11 条着色器对应 11 个实例 |
| 创建时机不区分后端 | 即使当前后端用不到某条管线（例如 GL 路径不使用 `m_flow_consistency_dispatcher` 与 `m_blend_occlusion_dispatcher`），也会创建并编译。GL 侧编译 GLSL 变体，DX12 侧编译 HLSL 变体 |
| 初始化耗时 | 11 条管线串行编译，体现在 `initialize()` 的耗时上 |

### 5.3 `initialize()` 的失败出口

| 步 | 失败日志 | 此时已建资源 |
|---|---|---|
| `force_register_all` 后 `select_backend` 返回 `none` | err `没有可用的GPU后端` | 无 |
| `create_context` 返回 `nullptr` | err `创建上下文失败` | 无 |
| `context->initialize()` 返回假 | err `上下文初始化失败` | `m_context` 已创建 |
| `get_device()` 返回空 | err `创建设备失败` | `m_context` 已初始化 |
| DX12 `create_command_pool()` 返回空 | err `创建DX12命令池失败` | context、device、纹理缓存 |
| `create_pipelines()` 返回假 | err `创建管线失败` | 上述全部加已创建的部分 dispatcher |

所有失败路径都不调 `shutdown()`，`m_initialized` 保持 `false`，后续公开算子全部短路返回空。已建资源在下次 `initialize()`（成员重新赋值使旧对象析构）或对象析构时释放。

> ⚠️ 本函数没有 `try/catch`。`rhi::create_context` 与 RHI 内部的 `gl_shader` 构造在着色器编译或链接失败时会抛 `rhi_error`（派生自 `std::runtime_error`），异常直接上抛给 `CV::gpu::initialize()` 的调用者。同一场景在 `StereoCamera::ensure_gpu_pipeline()` 里做了整体捕获并转成确定性降级（见 [../camera/stereo_camera.md](../camera/stereo_camera.md) §5.6）。两处策略不一致，本层是健壮性缺口，已登记 §8。

### 5.4 `m_dx12_uav_load_additional_formats` 的门控面

`.cpp` 第 3665-3686 行在 `initialize` 中检测一次（仅 DX12）：

```cpp
D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
... CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options))
    && options.TypedUAVLoadAdditionalFormats
```

为 `false` 时的三处降级（均在 `.cpp` 的 DX12 分支）：

| 位置 | 降级 |
|---|---|
| `compute_optical_flow` | 拷贝一份 `config` 为 `effective`，强制 `effective.pyramid_levels = 1`，走单层全搜索 |
| `generate_interpolated_frame` | 同上；并把 `occlusion` 计算为 `effective.occlusion_aware && flag`，即强制关闭遮挡感知 |
| `generate_interpolated_frames` | 同上 |

根因（`.cpp` 第 3660-3664 行注释）：refine 层以 `RWTexture2D<float2>` 读 `initial_flow`，D3D12 保证可 typed UAV load 的集合只含 `R32_*` 单通道格式，`R32G32_FLOAT` / `R16G16_FLOAT` 的 load 依赖该可选特性。不支持的老设备上 load 静默返回 0，refine 退化为 `(0,0) ± 2` 盲搜且没有任何报错。`median` 与 `consistency` 批读 rg 流同受此约束，分别由 `apply_median` 与 `occlusion` 门控。

检测失败时打一条 war，含"光流计算将回退单层 full-search 路径"字样，仅 `initialize` 时一次。

> ⚠️ 该字段在 `#ifdef _WIN32` 内（本头第 140-150 行）。非 Windows 下不存在该成员，`.cpp` 中对它的引用也在 `#ifdef _WIN32` 的 DX12 分支内，两侧一致。跨平台代码若需读取它必须自带条件编译。

### 5.5 `ComputeManager` 声明

| 成员/接口 | 说明 |
|---|---|
| `static ComputeManager& instance()` | 声明在本头（第 186 行），定义在 `.cpp` 第 4198-4201 行，Meyers 单例（函数局部 static） |
| `bool initialize(gpu_backend_type = none)` | 失败时打 err `<CV_GPU_Manager> GPU计算管理器初始化失败`；成功打 inf 同名"初始化成功" |
| `void shutdown()` | 转发 `m_backend.shutdown()` 并置 `m_initialized = false` |
| `GpuBackend& get_backend()` | 非 const 引用，可直接操作后端（含 `shutdown()`） |
| `bool is_initialized() const` | 管理器自己的标志，与 `m_backend.is_initialized()` 在正常路径同步 |
| `std::string get_info() const` | 定义在 `.cpp` 第 4203-4205 行，转发 `get_backend_summary()` |
| `upscale` / `upscale_by_ratio` / `cas_sharpen` / `generate_interpolated_frame` / `generate_interpolated_frames` | 五个转发，定义在 `.cpp` 第 4223 行起。各自首行判 `!m_initialized` 与输入 `empty()`；`upscale_by_ratio` 额外做 `round(cols*scale)` 尺寸换算后转发 `upscale` |
| 三个模板 `upscale_auto` / `upscale_by_ratio_auto` / `interpolate_auto` | 本头只有声明（第 209-225 行），无定义 |
| 私有构造/析构 `= default`、拷贝 `= delete` | 单例保护。析构非虚，`m_backend` 成员按声明序逆序销毁 |

三个模板 API 的实际情况：`gpu_backend.h` 的 header-only 分支给出了完整内联定义（第 184-251 行），本头只声明。全仓检索 `upscale_auto`、`upscale_by_ratio_auto`、`interpolate_auto`，出现位置只有这两个头文件自身，没有任何 `.cpp` 或测试调用它们。

> ⚠️ 库模式下调用这三个模板会编译失败：声明存在但没有任何可见定义，模板实例化时找不到定义。要使用 All-or-Nothing 模板 API，只能选 `gpu_backend.h` 的 header-only 形态，并接受与 `src/CV/gpu/gpu_backend.cpp` 不能同时进入链接的约束（否则 `LNK2005`）。手册按事实记录，未擅自补定义（源码区只读）。

三个模板的语义（按 `gpu_backend.h` 中的定义，供理解用）：

| 模板 | 流程 |
|---|---|
| `upscale_auto<Src, Dst>` | 判 `!m_initialized \|\| src.rows() == 0 \|\| src.cols() == 0` 返回 `Dst{}`；`interpolation_image_to_mat(src)` 转 Mat；GPU 结果非空则按 `Dst` 是否为 `cv::Mat` 决定直接返回或 `Dst(gpu_result)` 构造；为空则打 war 后 `scale_image_templated<Src, Dst>(src, dst_width, dst_height, config)` |
| `upscale_by_ratio_auto<Src, Dst>` | 判同上；`(int)round(src.cols() * scale)` 换算后转发 `upscale_auto` |
| `interpolate_auto<Img, Dst>` | 判 `!m_initialized \|\| prev.rows() == 0 \|\| curr.rows() == 0`；GPU 单帧结果非空则返回只含 1 个元素的 `vector<Dst>`；为空则 war 后 `interpolate_frames_templated<Img, Dst>(prev, curr, 2, config)` |

两点差异：`interpolate_auto` 返回"1 个元素"，与 CPU 侧 `interpolate` 的"factor-1 个元素"口径需按 `factor = 2` 理解才一致；它只判 `rows()`，不判 `cols()`，也不判 `prev.size() == curr.size()`。

<a id="6"></a>
## 6. 旧版兼容接口

| 项 | 说明 |
|---|---|
| `CV_FRAME_GPU_COMPILATION` 宏 | 由 `src/CV/gpu/gpu_backend.cpp` 第 15 行定义，是库模式与 header-only 模式的唯一开关。外部使用者不应自行定义；若在别处定义，`gpu_backend.h` 会退化成仅声明头，且必须能链接到 `mylib_CV` |
| header-only 分支（`gpu_backend.h` 的 `#else`） | 保留自 `CV_frame` 时代的单头形态。类布局缺 6 个 dispatcher、纹理缓存与 DX12 成员，也没有 `generate_interpolated_frames` 等接口。新代码不应使用 |

<a id="7"></a>
## 7. 完整示例

以下示例展示库模式下直接使用 `GpuBackend` 的写法（含全部所需 `#include`，可直接编译，需 OpenCV 与 RHI）。运行结果依赖 GPU 设备，未在本环境运行验证。

```cpp
#include "CV/gpu/gpu_backend_decl.h"    // 通常用 CV/gpu/gpu.h 即可，本例演示直接用类
#include "CV/scaling/image_scaling.h"   // 演示本层无回退时自行兜底
#include "message/print.hpp"
#include <opencv2/imgcodecs.hpp>
#include <cstdio>

int main() {
    CV::gpu::GpuBackend backend;                 // 非单例用法：自己持有生命周期

    if (!backend.initialize()) {                 // preferred = none，自动择优
        print(MES::_err, "后端初始化失败");
        return 1;
    }
    print(MES::_inf, "backend_type={}", static_cast<int>(backend.get_backend_type()));

    const auto& info = backend.get_device_info();
    print(MES::_inf, "device={} wgmax={} vram_mb={}（vram 不在 summary 文本中）",
          info.device_name, info.max_work_group_size, static_cast<int>(info.vram_mb));

    cv::Mat src = cv::imread("in.png", cv::IMREAD_COLOR);
    if (src.empty()) return 1;

    // 本层无 CPU 回退：回退逻辑在 CV::gpu::upscale 门面里
    CV::scaling::config sc{};
    sc.lanczos_window = 3;
    cv::Mat up = backend.upscale(src, src.cols * 2, src.rows * 2, sc);
    if (up.empty()) {
        print(MES::_war, "GPU 放大失败，本层不回退，自行调 CPU");
        up = CV::scaling::scale(src, src.cols * 2, src.rows * 2, sc).value_or(cv::Mat());
    }

    // 光流：返回 CV_32FC2（type == 13）
    CV::interpolation::config ic{};
    ic.pyramid_levels = 3;
    ic.block_size = 8;
    cv::Mat flow = backend.compute_optical_flow(src, src, ic);
    if (!flow.empty()) {
        print(MES::_inf, "flow {}x{} type={}", flow.cols, flow.rows, flow.type());
    }

    // warp 原语：time_ratio 不减号，由插值函数内部处理符号
    cv::Mat warped = backend.motion_compensate(src, flow, 0.5f);

    // 多帧插值：返回 factor-1 帧
    auto frames = backend.generate_interpolated_frames(src, src, 3, ic);
    print(MES::_inf, "中间帧数={}（期望 2）", static_cast<int>(frames.size()));

    print(MES::_log, backend.get_backend_summary());
    backend.shutdown();
    return 0;
}
```

要点：

| 要点 | 说明 |
|---|---|
| 直接用 `GpuBackend` 就没有 CPU 回退 | 回退在 `CV::gpu::upscale` 门面层。两层失败语义不同，选一层用到底 |
| `get_device_info()` 返回引用 | `shutdown()` 后引用仍有效（指向成员对象），但内容不再更新 |
| 三个 `_auto` 模板本例不调用 | 库模式下无定义，调用即编译失败，见 §5.5 |
| 与 `ComputeManager` 单例并存 | 本例建了独立后端对象，若工程别处已用 `CV::gpu::initialize()`，两处会争抢 `rhi::set_active_device` 全局指针，见 Q3 |

<a id="8"></a>
## 8. 常见问题

**Q1：`GpuBackend` 能不能拷贝或移动？**
都不能。拷贝被显式 `= delete`；移动操作因用户声明了拷贝删除而不会隐式生成，加上 `unique_ptr` 成员也要求显式定义才能移动。跨函数传递用引用或指针。

**Q2：`ComputeManager` 与 `GpuBackend` 有什么区别？**
`GpuBackend` 是可实例化的后端对象；`ComputeManager` 是持有一个 `GpuBackend` 成员的单例，额外提供 `upscale_by_ratio` 的尺寸换算与三个模板 API 声明。单例便于跨模块共享设备（`initialize` 末尾调 `rhi::set_active_device(m_device.get())`，供字体、纹理等其他组件使用），独立实例适合测试或需要第二后端的场景。

**Q3：`rhi::set_active_device` 有什么副作用？**
`GpuBackend::initialize` 成功末尾调用它，把本后端 device 注册为全局活跃设备。工程里另有模块（例如 `ui_rhi`）也设置活跃设备时，两者互相覆盖，多后端共存需注意调用顺序。`shutdown()` 不清该全局指针，释放 `m_device` 后指针悬垂，需在其他模块使用前重新 `initialize` 或由它们自行设置。

**Q4：`initialize(opengl)` 成功但插帧画面错位。**
插帧的完整特性（遮挡感知、可见性图、部分 `apply_median` 路径）只在 DX12 合并 impl 实现，GL 走批处理路径且忽略 `occlusion_aware`。此外 GL 与 DX12 的 warp `time_ratio` 符号都做过同一修复（源码标记 R12），画面呈反向偏移（鬼影、拖尾成面条）时先确认用的是当前源码而非旧本地副本。

**Q5：`get_backend_summary()` 为什么看不到显存？**
`GpuDeviceInfo::vram_mb` 有值但未拼进文本。见 §3.1 与 [gpu.md](./gpu.md) Q10。

**Q6：三个 `_auto` 模板怎么用不了？**
库模式（本头）只有声明没有定义，编译期即失败。见 §5.5 告警块。

**Q7：`shutdown()` 之后再 `initialize()` 需要外部重连设备吗？**
不需要。`initialize` 重走完整链：`force_register_all` → `select_backend` → `create_context` → `initialize` → `get_device` → 建缓存 → （DX12 命令池与特性检测）→ `create_pipelines` → `update_device_info` → `set_active_device`。未 `shutdown` 就重复 `initialize` 会打 war 并返回 `true`，不重建。

**Q8：`is_dx12_available()` 在非 Windows 恒 `false`，`is_opengl_available()` 不是。这是有意的吗？**
与实现一致：DX12 后端本身只在 Windows 提供，`create_context` 的 `directx12` 分支也在 `#ifdef _WIN32` 内。OpenGL 跨平台，因此查询不加条件。

**Q9：`local_size` 为什么不统一成 16×16？**
块匹配类着色器（`optical_flow`、`optical_flow_refine`、`flow_upsample*`）内部用共享内存装 block 匹配窗口，8×8 工作组对应窗口尺寸与共享内存占用的平衡。改 16×16 会扩大共享内存需求，可能超过设备上限。且 tile 边长上限计算依赖此值（§5.2）。

**Q10：`m_device` 用 `shared_ptr` 而 `m_context` 用 `unique_ptr`，是要我共享这个 device 吗？**
不是。`shared_ptr` 是为适配 RHI 内部对 device 的持有方式。需要其他模块使用同一设备时走 `rhi::set_active_device` 或 `get_device()`；不要把 `shared_ptr` 复制出去长期持有，那会让 device 比 context 活得久，违反释放顺序。

**Q11：为什么 `GpuBackend` 的 11 个 dispatcher 都在公有头里可见，`gpu_texture_cache` 却只前置声明？**
dispatcher 是 `rhi::compute_shader_dispatcher` 的 `unique_ptr`，该类型已由 `<rhi/compute_shader.h>` 引入公有头，无法隐藏；而 `gpu_texture_cache` 是本模块自有类型，其成员包含 DX12 具体类型 `dx12_texture_staging`，前置声明可以让公有头不引入 `<rhi/directx12/...>`。这是本头把后端具体头全部推到 `.cpp` 的同一动机（`.cpp` 第 9 行注释："后端具体头文件在此编译单元中安全包含，不污染公有接口"）。

**Q12：`vram_mb` 在集显上是 0。**
`dedicated_video_memory` 是专用显存，集显该字段为 0。本实现不读 `shared_video_memory`。

<a id="9"></a>
## 9. 待确认

| 项 | 说明 |
|---|---|
| 三个 `_auto` 模板只有声明无定义 | 源码事实：库模式下不可用，且全仓无调用者。修复（补定义或删声明）属修改源码，本模块只读，已登记 |
| `initialize()` 无 `try/catch` | RHI 内部（着色器编译失败）会抛 `rhi_error`，本层上抛给调用者。与 `StereoCamera::ensure_gpu_pipeline` 的捕获降级策略不一致 |
| `initialize()` 失败路径不清理 | 已创建的部分资源保留到下次 `initialize` 或析构。与 `StereoCamera` 的"各步失败统一走 shutdown"策略不同 |
| `shutdown()` 不清 `rhi::set_active_device` 全局指针 | 释放 `m_device` 后该指针悬垂 |
| `GpuDeviceInfo::is_initialized` 与 `GpuBackend::m_initialized` 含义重叠 | 前者由 `update_device_info()` 置位（调用点在 `m_initialized = true` 之前），后者由 `initialize` 末尾置位。两个"已初始化"标志并存易误用 |
| 类布局与 header-only 分支不一致 | 源码事实，`gpu.h` 注释已警告，无编译期防护（无 `static_assert` 或 `#error`） |
| `backend_type_to_string` 不处理 `cpu` | 落 `default` 返回 `"None"`，仅影响日志可读性 |
| 本头包含 `<chrono>` 未使用 | 冗余包含，无功能影响 |

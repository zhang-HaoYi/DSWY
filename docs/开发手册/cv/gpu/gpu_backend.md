# gpu_backend 模块手册

> 模块文件：`include/CV/gpu/gpu_backend.h` + `src/CV/gpu/gpu_backend.cpp`（4257 行）
> 职责：`CV::gpu::GpuBackend` 与 `CV::gpu::ComputeManager` —— GPU 计算后端实现。封装 RHI 上下文与 11 条计算管线，提供放大、光流、运动补偿、混合、单帧插值、多帧插值、锐化七类算子，底层分 OpenGL 与 DX12 两套实现。
> 交叉链接：[gpu_backend_decl.md](./gpu_backend_decl.md)、[gpu.md](./gpu.md)、[compute_shaders.md](./compute_shaders.md)、[../interpolation/frame_interpolation.md](../interpolation/frame_interpolation.md)、[../scaling/lanczos.md](../scaling/lanczos.md)

> ⚠️ 本头有两套形态，见 §2。库模式（`#define CV_FRAME_GPU_COMPILATION`）只放声明，实现全在 `.cpp`；header-only 模式带内联实现，与 `gpu_backend.cpp` 互斥。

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
| 职责边界 | GPU 算子执行。不做 CPU 算法实现（那是 `scaling`/`interpolation`/`algo`），不做错误码封装（失败统一返回空 `cv::Mat`），不做生命周期之外的业务编排 |
| 两层结构 | `GpuBackend` 是后端对象，持 RHI 资源与 11 个 dispatcher；`ComputeManager` 是单例包装，持一个 `GpuBackend` 并转发 |
| 与 RHI 的关系 | `mylib_rhi` 提供上下文、设备、dispatcher、纹理、描述符集、命令池。本模块不直接调 GL/DX12 API（DX12 例外，见 §5.5） |
| 设计要点 1 | 双后端同构。GL 与 DX12 的 impl 函数签名一致、push constant 布局一致（同一组构造器供两侧使用），差异只在提交模型（GL 保序即时，DX12 三段式提交） |
| 设计要点 2 | 纹理与 staging 走 LRU 缓存复用，避免逐帧创建销毁的 GL 对象开销 |
| 设计要点 3 | tile 网格切分解决 dispatch 尺寸上限，不解决纹理创建上限 |
| 设计要点 4 | 光流链默认半精度（`r16g16_float`），大分辨率位移不超约 ±65504 的场景下省一半显存带宽 |
| 失败语义 | 所有算子失败返回空 `cv::Mat` 或空 `vector`，不抛异常、不返回错误码。回退策略在 [gpu.md](./gpu.md) 门面层 |

<a id="2"></a>
## 2. 引入方式与依赖

### 2.1 两种形态

| 形态 | 触发条件 | 内容 | 使用约束 |
|---|---|---|---|
| 库模式 | 包含 `gpu_backend.h` 前已定义 `CV_FRAME_GPU_COMPILATION` | `#include "gpu_backend_decl.h"`（纯声明） | 实现由 `mylib_CV` 提供 |
| header-only | 未定义该宏 | `GpuBackend` 与 `ComputeManager` 带内联实现 | 与 `src/CV/gpu/gpu_backend.cpp` 不能同时进链接，否则 `LNK2005` |

宏的定义点在 `src/CV/gpu/gpu_backend.cpp` 第 15 行。外部使用者不应自行定义；正常经 [gpu.md](./gpu.md) 引入即库模式。两形态类布局不一致，详见 [gpu_backend_decl.md](./gpu_backend_decl.md) §5.1。

### 2.2 依赖

```text
gpu_backend.h（库模式分支）
└── gpu_backend_decl.h
    ├── compute_shaders.h → 10 个 shader 头 + get_xxx_shader 选择器
    ├── rhi/rhi.h、rhi/compute_shader.h
    ├── scaling/scaling_config.h、interpolation/interpolation_config.h
    └── <opencv2/opencv.hpp>

gpu_backend.cpp（#ifdef _WIN32 之外为跨平台，DX12 部分在 _WIN32 内）
├── gpu_backend.h（经 CV_FRAME_GPU_COMPILATION 走 decl）
├── rhi/opengl/gl_context.h、gl_resources.h   GL 上下文与纹理的 upload/readback
├── rhi/directx12/*.h（仅 Windows）           设备、纹理、staging、命令池、D3D12 特性检测
└── message/print.hpp
```

链接：`mylib_CV` 依赖 `mylib_rhi`、`mylib_message`。OpenCV 由上层提供。

### 2.3 头部对 `gpu_backend.h` 的取舍

`gpu.h` 刻意不 include 本头而 include `gpu_backend_decl.h`，理由是避免 `LNK2005` 与类布局不一致。工程里出现 "LNK2005 定义于 `ComputeManager::upscale`" 时，先检查是否有人在未定义宏的情况下包含了 `gpu_backend.h`。

<a id="3"></a>
## 3. 类型定义

`GpuBackend`、`ComputeManager`、`GpuDeviceInfo` 的公有部分见 [gpu_backend_decl.md](./gpu_backend_decl.md) §3。本节只补 `.cpp` 内部结构。

### 3.1 `lru_cache<Key, Value>`（匿名命名空间）

最小 LRU：`std::list` 加 `unordered_map`，容量写在构造器。

| 接口 | 行为 |
|---|---|
| `get(key)` | 命中返回指针并移到队首；未命中返回 `nullptr`，不创建 |
| `get_or_create(key, factory)` | 命中复用；未命中调 `factory()` 造值。容量满时驱逐队尾（`evict_oldest`），被驱逐对象析构 |
| `clear()` | 全清 |
| `size()` / `capacity()` | 统计 |

> ⚠️ 驱逐即析构。若调用栈上仍持有被驱逐纹理的引用（见 [gpu_backend_decl.md](./gpu_backend_decl.md) §3.3 的容量核算），后续批 dispatch 会访问已释放对象。容量 64 的设计目的是单次插帧调用内永不驱逐。

### 3.2 `gpu_texture_cache`

完整定义在 `.cpp`（`CV::gpu` 命名空间），公有头只有前置声明：

```cpp
struct gpu_texture_cache {
    lru_cache<uint64_t, std::unique_ptr<rhi::texture>> gl_textures{k_tex_cache_capacity};
#ifdef _WIN32
    lru_cache<uint64_t, std::unique_ptr<rhi::directx12::dx12_texture_staging>>
        dx12_stagings{k_tex_cache_capacity};
#endif
    void clear();
};
```

`gl_textures` 放的是 `rhi::texture`（GL 与 DX12 的纹理视图共用该基类），`dx12_stagings` 放的是 DX12 专有的 staging 资源。GL 路径只用前者，DX12 路径两者都用。

### 3.3 常量

| 常量 | 值 | 含义 |
|---|---|---|
| `k_max_texture_dimension` | 16384 | 纹理边长硬上限。GL 实际上限另查 `GL_MAX_TEXTURE_SIZE`（查询失败按此值兜底） |
| `k_max_tile_dimension` | 256 | 单 tile 边长上限 |
| `k_tex_cache_capacity` | 64 | LRU 容量（演进 8 → 32 → 64） |
| `k_max_cached_middle_frames` | 4 | 逐帧段槽位编码可覆盖的中间帧数。`factor > 5` 时超出，逐帧输出退回函数局部持有 |
| `k_default_group_size` | 64 | 保守工作组尺寸 |

### 3.4 `Dx12ComputeFramework`（仅 Windows）

DX12 侧的提交框架，`.cpp` 第 1432-1488 行。持有命令池引用、命令缓冲、Fence、上传与读回缓冲。公开方法：

| 方法 | 作用 |
|---|---|
| `begin()` / `end()` | 命令录制边界 |
| `record_upload(staging)` | staging → 纹理上传，`COPY_DEST` 过渡 |
| `record_uav_transition(staging)` | 输出纹理过渡到 UAV 可写 |
| `record_retire_upload(staging)` | 输入纹理退回 `COMMON`（缓存复用前提） |
| `record_download(staging)` | 输出纹理 `UAV → COMMON → COPY_SOURCE` 过渡并拷回读回缓冲 |
| `dispatch(dispatcher, w, h, tag)` | 单 tile dispatch |
| `submit_and_wait(tag)` | 提交并等 Fence |
| `upload_staging` / `readback_staging` | CPU 侧 map → memcpy → unmap |
| `end_batch_submit(dispatcher, w, h, tag)` | 批模式：一次性提交整批 dispatch |

三段式提交的固定次序（`upscale` 为例，见 §5.5）：上传与 UAV 过渡 → 提交等待 → 逐 tile dispatch → 归位与拷回 → 提交等待。

### 3.5 `tile_grid`

```cpp
struct tile_grid { int tile_w, tile_h, tiles_x, tiles_y; };
```

由 `make_tile_grid(dst_w, dst_h, max_dim)` 生成，`tile_w = tile_h = min(max_dim, max(dst_w, dst_h))`，`tiles = ceil(dim / tile)`。`make_max_tile_dim(device, local_size, cap)` 把 `cap` 按设备上报的 `max_compute_work_group_size` 收紧：

| 情况 | 结果 |
|---|---|
| `local_size * local_size <= max_work_group_size` | 返回 `cap` |
| 超过 | 返回 `floor(sqrt(max_work_group_size / local_size)) * local_size`，再与 `cap` 取小 |

`local_size` 必须与 `create_pipelines` 时传给 `set_shader` 的值一致（块匹配类 8×8，逐像素类 16×16），否则 tile 尺寸与工作组不匹配。

### 3.6 纹理格式约定

| 用途 | 格式 | 说明 |
|---|---|---|
| 图像帧 | `r8g8b8a8_unorm` | CPU 侧 `convert_to_rgba` 产出 RGBA，读回后 `convert_back_from_rgba` 还原 |
| 光流 | `r16g16_float` | 半精度。DX12 单算子路径读回为 `r32g32_float` 再位精确还原（R14），见 §5.7 |
| 可见性图 | `r32f` | R13 起单张 rg32f 级别的原始输出与中值输出（槽位 160/161） |

`convert_to_rgba` 的通道分支：1 通道走 `GRAY2RGBA`，3 通道走 `BGR2RGBA`，4 通道与其余原样返回。`convert_back_from_rgba` 对称还原。两者都在匿名命名空间，只供 impl 使用。

<a id="4"></a>
## 4. API 参考

公有接口的签名与语义见 [gpu_backend_decl.md](./gpu_backend_decl.md) §4，本节给实现细节与各算子的行为。

### 4.1 `bool initialize(gpu_backend_type preferred = none)`

完整链（`.cpp` 第 3627-3737 行）：

| 步 | 动作 | 失败出口 |
|---|---|---|
| 1 | 已初始化则 war 后返回 `true` | 幂等 |
| 2 | `rhi::force_register_all()` 主动注册所有后端（防静态注册实例被链接器裁剪），log 打印注册数 | 无 |
| 3 | `select_backend(preferred)` | 无后端：err `没有可用的GPU后端`，返回 `false` |
| 4 | `create_context(m_backend_type)` | `nullptr`：err `创建上下文失败` |
| 5 | `m_context->initialize()` | 假：err `上下文初始化失败` |
| 6 | `m_device = m_context->get_device()` | 空：err `创建设备失败` |
| 7 | `m_tex_cache = make_unique<gpu_texture_cache>()` | 无 |
| 8 | 仅 DX12：`create_command_pool()`；检测 `TypedUAVLoadAdditionalFormats` | 池空：err `创建DX12命令池失败` |
| 9 | `create_pipelines()` | 假：err `创建管线失败` |
| 10 | `update_device_info()` 填 `m_device_info` | 无 |
| 11 | `m_initialized = true`，inf 打印后端类型加设备名 | 返回 `true` |

失败路径都不调 `shutdown()`，已建资源保留到下次 `initialize` 或析构。成功末尾调 `rhi::set_active_device(m_device.get())`（副作用见 [gpu_backend_decl.md](./gpu_backend_decl.md) Q3）。

`preferred` 传非 `none` 值时直接采用，不做可用性校验。`create_context` 对 `vulkan`/`cpu` 返回 `nullptr`，落"创建上下文失败"。

### 4.2 `void shutdown()`

首行判 `!m_initialized` 直接返回，未初始化时不释放任何东西（这与 `initialize` 失败后残留资源不匹配，见 §8）。正常路径释放 11 个 dispatcher、`m_tex_cache`（先 `clear()`）、DX12 命令池、`m_device`、`m_context`，并置 `m_initialized = false`。

### 4.3 `cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height, const CV::scaling::config& config)`

分派：DX12 走 `upscale_dx12_impl`，GL 走 `upscale_opengl_impl`，其他后端返回空 Mat（无 impl）。首行判 `m_initialized` 与输入空、目标尺寸 `<= 0`。

GL 路径（`.cpp` 第 625-705 行）：

| 步 | 动作 |
|---|---|
| 1 | `query_gl_max_texture_size()` 查上限，`input.cols/rows` 或 `dst_width/dst_height` 超限则 war + 返回空 |
| 2 | `convert_to_rgba(input)` |
| 3 | 从缓存取输入、输出纹理（槽位 0、1），`upload_data` 上传输入 |
| 4 | `make_tile_grid(dst_w, dst_h, make_max_tile_dim(device, 16, k_max_texture_dimension))` 切 tile |
| 5 | 每 tile 一次 dispatch，`make_upscale_push_constants(src_w, src_h, dst_w, dst_h, config.lanczos_window, off_x, off_y, end_x, end_y)` 9 个 int |
| 6 | `readback_pixels` 读回 RGBA，`convert_back_from_rgba` 还原 |

DX12 路径（`.cpp` 第 1490-1600 行）：三段式提交（§3.4）。staging 走缓存，槽位 `(绑定点 << 1) | 读回位`：输入绑定点 0 上传位、输出绑定点 1 读回位。

> 💡 两条路径的 tile 结果与整图单次 dispatch 完全等价（着色器注释明确），`tile_w >= dst_w` 时退化为单 tile。这与 CPU 侧的 `scaling::scale` 无耦合，精度差异只来自半精度中间量与 GPU 浮点舍入。

### 4.4 `cv::Mat compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr, const CV::interpolation::config& config)`

返回 `CV_32FC2`，像素为位移向量。DX12 走 `compute_optical_flow_dx12_impl`，GL 走 `compute_optical_flow_opengl_impl`。

GL 路径结构（`.cpp` 第 705-868 行）：

| 步 | 动作 |
|---|---|
| 1 | `make_pyramid_levels(config.pyramid_levels, width, height)` 把层数夹到 `[1,4]`，并按尺寸自适应下调（小图不建多层） |
| 2 | 建金字塔帧纹理（`r8g8b8a8_unorm`），逐层 `make_layer_slot(level, dir, 0)` |
| 3 | 每层跑一次 `flow_dispatcher`（8×8，块匹配全搜索） |
| 4 | `config.refine_static_skip` 为真时跑 `flow_refine_dispatcher` 做亚像素抛物线拟合 |
| 5 | `config.apply_median` 为真时跑 `flow_median_dispatcher` 做 3×3 中值 |
| 6 | 层间上采样用 `flow_upsample_dispatcher`，逐层构造初值（`flow_upsample_scale` 变体在 scale 系数非 1 时用） |
| 7 | `convert_flow_from_half` 把读回的 rg16f 还原为 `CV_32FC2` |

DX12 路径多一层 `m_flow_upsample_scale_dispatcher` 与 `m_flow_consistency_dispatcher` 的分支（见 §5.4 与 §5.6）。

`config` 的消费矩阵见 [gpu.md](./gpu.md) §5.4。CPU 侧 Farneback 六参数在 GPU 路径不消费。

### 4.5 `cv::Mat motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio)`

warp 原语。按 `flow` 把 `frame` 采样到 `time_ratio` 处。**不加负号**：负 `time_ratio` 的语义由 `generate_interpolated_frame` 内部处理（R12 修复，见 §5.3）。

GL 路径（`.cpp` 第 869-942 行）单 dispatcher、tile 网格 16×16、`make_motion_compensate_push_constants`。

### 4.6 `cv::Mat blend_frames(const cv::Mat& f1, const cv::Mat& f2, float time_ratio)`

固定权重线性混合：`out = (1-t)*f1 + t*f2`。`hole_filling` 传 `false`（空洞填充见 §5.8）。GL 路径单 dispatch 不切 tile（`.cpp` 第 942-1015 行）。

### 4.7 `cv::Mat generate_interpolated_frame(prev, curr, time_ratio, config)`

单帧插值。四路径分派（`.cpp` 第 3731-3830 行）：

| 条件 | 路径 |
|---|---|
| GL 且 `m_flow_dispatcher` 存在 | `generate_interpolated_frame_opengl_impl`（批处理） |
| DX12 | `generate_interpolated_frames_dx12_impl`，`time_ratios` 传 `{time_ratio}`（合并提交） |
| 其他 | 逐级路径 |

GL 批处理结构（`.cpp` 第 1060-1347 行）：

| 批 | 内容 | 同步点 |
|---|---|---|
| ① | 两次光流（正向、反向），各同步读回 | 各自 `submit_and_wait` |
| ② | 上传 9 张批内纹理（prev/curr 帧、正反流、正反中值流、warp 输出、blend 输出） | GL 命令流保序 |
| ③ | median 批：正反流各一次 3×3 中值（`apply_median` 时） | `end_batch_submit` |
| ④ | warp 批：两帧各按 `time_ratio` 与 `-time_ratio` 采样 | `end_batch_submit` |
| ⑤ | blend 批：`out = (1-t)*warp1 + t*warp2`，`hole_filling` 传 `false` | `end_batch_submit` |
| ⑥ | 读回 blend 输出，`convert_back_from_rgba` 还原 | 无 |

`warp1` 用 `time_ratio`、`warp2` 用 `-time_ratio` 是 R12 的符号修复点，见 §5.3。

DX12 合并路径（`.cpp` 第 2488-3578 行）的批序见 §5.9。

### 4.8 `std::vector<cv::Mat> generate_interpolated_frames(prev, curr, int factor, config)`

多帧插值，返回 `factor - 1` 帧，`time_ratio = i / factor`（`i = 1 .. factor-1`）。

| 条件 | 处理 |
|---|---|
| `factor < 2` 或输入无效 | 返回空向量（`.cpp` 第 3833-3838 行的判据在 `ComputeManager` 层，`GpuBackend` 层同样前置） |
| `frame_count == 1` | 走 `generate_interpolated_frame` 的 DX12 逐级路径 |
| `frame_count >= 2` 且 GL | 走 GL 批处理 |
| 其余 | 走 DX12 逐级路径 |

DX12 合并路径的特性集（GL 与 DX12 逐级路径不全具备）：遮挡感知、可见性图、`apply_median` 的部分路径、`low_res_backward`。多帧与单帧的输出可因此不同，见 [gpu.md](./gpu.md) Q8。

### 4.9 `cv::Mat cas_sharpen(const cv::Mat& input, const CV::scaling::config& config)`

只消费 `sharpness`（夹取 `[0,2]`）与 `contrast`（夹取 `[0,1]`）。GL 路径（`.cpp` 第 1015-1060 行）单 dispatch、tile 16×16、`make_cas_sharpen_push_constants` 传 float 位模式。与 CPU 侧 [../scaling/cas_sharpen.md](../scaling/cas_sharpen.md) 的夹取一致，但 GPU 实现不是标准 AMD CAS（同一段注释口径）。

### 4.10 `std::string get_backend_summary() const`

四行文本，见 [gpu_backend_decl.md](./gpu_backend_decl.md) §4。不含 `vram_mb`。

<a id="5"></a>
## 5. 行为详解

### 5.1 `create_pipelines`

11 条管线的创建表见 [gpu_backend_decl.md](./gpu_backend_decl.md) §5.2。要点重述：每条 `make_unique` → `initialize(m_device)` → `set_shader(config)` 三步，任一步失败 `return false`；一个 dispatcher 只绑一个着色器；`local_size` 与 `make_max_tile_dim` 必须一致。

### 5.2 纹理缓存与槽位

键位段与槽位分段见 [gpu_backend_decl.md](./gpu_backend_decl.md) §3.3。使用要点：

| 要点 | 说明 |
|---|---|
| GL 命中后直接 `upload_data` 覆盖 | GL 纹理无状态闭环问题，无需先销毁 |
| DX12 staging 命中后走 `map → memcpy → unmap` | 与新建路径同一套流程，只是省掉 `CreateCommittedResource` |
| 缓存持有生命周期覆盖批尾执行 | 这是设计前提。批内拿到的 `rhi::texture&` 不得跨调用保存 |
| 驱逐在容量满时发生 | 见 §3.1 告警 |

### 5.3 warp 符号（R12 修复）

`motion_compensate` 本身是原语，不加负号。插值时前一帧应向"未来"偏移、后一帧向"过去"偏移，因此 `generate_interpolated_frame` 对 `warp1` 传 `time_ratio`、对 `warp2` 传 `-time_ratio`。

修复前的错误：两帧同号偏移，中间帧出现双重鬼影与"面条状"拖尾。排查建议（源码注释口径）：画面呈反向偏移或拖尾时，先确认用的是当前源码而非旧本地副本；`rhi` 中 push constant 的 float 以 `uint32` 位模式传递，正负号不需额外处理。

### 5.4 光流链的精度与格式

| 环节 | 格式 | 说明 |
|---|---|---|
| 帧金字塔 | `r8g8b8a8_unorm` | 逐层降采样 |
| 层间流 | `r16g16_float` | 半精度，位移向量 |
| refine 初值 | `r16g16_float` | 亚像素抛物线拟合的输入 |
| median 输出 | `r16g16_float` | warp 的输入 |
| DX12 单算子读回 | `r32g32_float` | 读回后位精确还原为 rg16f（R14），避免 double round-trip 丢精度 |

半精度的适用范围（源码注释口径）：位移绝对值不超过约 ±65504，覆盖全分辨率有效 ±128px 的搜索范围（`levels==4`）或 ±64px（`levels==3`）。超出范围会溢出为 `inf`，本层不检测。

`TypedUAVLoadAdditionalFormats` 为 `false` 时，DX12 侧强制 `pyramid_levels = 1` 并关闭遮挡感知，根因与三处降级见 [gpu_backend_decl.md](./gpu_backend_decl.md) §5.4。

### 5.5 DX12 三段式提交

固定次序（`upscale`、`cas_sharpen`、`compute_optical_flow` 单算子、`motion_compensate`、`blend_frames` 同构）：

| 段 | 内容 | 目的 |
|---|---|---|
| ① | `begin()` → `record_upload(src)` → `record_uav_transition(dst)` → `end()` → `submit_and_wait` | 输入就绪、输出可写 |
| ② | 逐 tile `dispatch`（非批模式每次自建命令缓冲提交等待） | tile 顺序执行，无依赖 |
| ③ | `begin()` → `record_retire_upload(src)` → `record_download(dst)` → `end()` → `submit_and_wait` → `readback_staging` | 输入退回 `COMMON`（缓存复用前提）、输出拷回 |

tile 数为 1 时与整图单次 dispatch 等价。批模式（`begin_batch`/`end_batch_submit`）把②合并为一次提交，减少命令缓冲创建与 Fence 等待次数。

### 5.6 遮挡感知与可见性图

`config.occlusion_aware` 为真时启用 `m_flow_consistency_dispatcher`（DX12 才有）。流程：反向流与正向流做一致性检验 → 产出可见性图（`r32f`，槽位 160/161）→ blend 按图做遮挡区权重调整。

> ⚠️ GL 路径忽略 `occlusion_aware`，混合权重固定 `1-t`/`t`。要在 GL 上排查遮挡问题，必须换 DX12 后端。

### 5.7 `low_res_backward`（R1）

`config.low_res_backward` 为真时，反向流在低分辨率下计算再上采样（槽位 164/165），省一次全分辨率反向匹配。代价是反向流精度下降，一致性检验阈值随之放宽。

### 5.8 空洞填充（R7）

`blend_frames` 的 `hole_filling` 参数控制空洞填充。`generate_interpolated_frame` 内部传 `false`（保持固定权重混合），需要填充时调用方显式调 `blend_frames` 并传 `true`。

### 5.9 DX12 合并插帧的批序

`.cpp` 第 2380-2500 行的注释块给出完整批次表（①至⑩）。摘要：

| 批 | 内容 |
|---|---|
| ① | 上传所有输入帧与流 |
| ② | 帧金字塔 |
| ③ | 各层光流 |
| ④ | refine 亚像素 |
| ⑤ | median |
| ⑥ | consistency（可见性图） |
| ⑦ | warp（逐中间帧） |
| ⑧ | blend（逐中间帧） |
| ⑨ | 读回 |
| ⑩ | 归位 |

覆盖 `levels ∈ {1..4}`（R13 泛化，原限 1/2/3）。`levels > 4` 防御性拒绝，回退逐级路径。`frame_count > 4` 时逐帧输出退回函数局部持有。

> ⚠️ 尺寸超限分支的返回语句与函数返回类型不一致，见 §8。

<a id="6"></a>
## 6. 完整示例

直接使用 `GpuBackend`（含全部所需 `#include`，可直接编译）。运行结果依赖 GPU 设备，未在本环境运行验证。

```cpp
#include "CV/gpu/gpu_backend.h"      // 未定义 CV_FRAME_GPU_COMPILATION 时为 header-only，
                                      // 与 mylib_CV 链接会 LNK2005，见 §2
#include "CV/gpu/gpu.h"               // 库模式入口（推荐）
#include "message/print.hpp"
#include <opencv2/imgcodecs.hpp>
#include <cstdio>

int main() {
    if (!CV::gpu::initialize()) {           // 等价于 ComputeManager 单例初始化
        print(MES::_err, "GPU 初始化失败");
        return 1;
    }

    cv::Mat a = cv::imread("prev.png", cv::IMREAD_COLOR);
    cv::Mat b = cv::imread("curr.png", cv::IMREAD_COLOR);
    if (a.empty() || b.empty()) return 1;

    // 单帧插值：time_ratio = 0.5
    CV::interpolation::config ic{};
    ic.pyramid_levels = 3;
    ic.block_size = 8;
    ic.refine_static_skip = true;
    ic.apply_median = true;
    ic.occlusion_aware = true;              // 仅 DX12 生效，GL 忽略
    cv::Mat mid = CV::gpu::interpolate_frame(a, b, 0.5f, ic);
    if (mid.empty()) {
        print(MES::_war, "插值失败（GPU 未初始化、输入无效或 dispatch 失败）");
    }

    // 多帧插值：factor = 3，返回 2 帧
    auto frames = CV::gpu::interpolate_frames(a, b, 3, ic);
    for (size_t i = 0; i < frames.size(); ++i) {
        print(MES::_inf, "第 {} 帧 {}x{}", static_cast<int>(i), frames[i].cols, frames[i].rows);
    }

    // 光流（需要时单独调用）
    CV::gpu::GpuBackend& be = CV::gpu::ComputeManager::instance().get_backend();
    cv::Mat flow = be.compute_optical_flow(a, b, ic);
    if (!flow.empty()) {
        print(MES::_inf, "flow {}x{} type={}", flow.cols, flow.rows, flow.type());  // CV_32FC2 = 13
    }

    CV::gpu::shutdown();
    return 0;
}
```

要点：

| 要点 | 说明 |
|---|---|
| 用 `gpu.h` 而非 `gpu_backend.h` | 库模式入口，避免 `LNK2005` |
| `interpolate_frame` 无 CPU 回退 | 需业务层自行兜底 |
| `occlusion_aware` 只在 DX12 生效 | GL 上调参无效果，排查时先确认后端 |
| 单例内取 `get_backend()` | 可访问 `compute_optical_flow` 等门面未暴露的算子 |

<a id="7"></a>
## 7. 常见问题

**Q1：`initialize` 报"没有可用的GPU后端"。**
`force_register_all()` 之后 `backend_registry` 仍为 0。检查 `mylib_rhi` 的后端源文件是否进入链接。日志首行会打印注册数。

**Q2：`LNK2005: 已经在 gpu_backend.obj 中定义了 ComputeManager::upscale`。**
有人在未定义 `CV_FRAME_GPU_COMPILATION` 的情况下包含了 `gpu_backend.h`，header-only 分支的内联定义与 `gpu_backend.obj` 撞车。删掉该 include 或改用 `gpu.h`。

**Q3：插值画面出现"面条状"拖尾或双重鬼影。**
先确认源码是当前版本（R12 修过 warp 符号）。再查 `config.occlusion_aware` 是否被 GL 后端忽略（§5.6），必要时切 DX12。

**Q4：大图（4K 以上）放大或插值返回空。**
GL 查 `GL_MAX_TEXTURE_SIZE`，超限打 war 并返回空（`upscale` 门面会回退 CPU，`interpolate_frame` 不回退）。DX12 侧按 16384 判，可能与实卡能力不符。

**Q5：`refine_static_skip` 打开后画面变糊。**
该开关跳过静态区域的亚像素拟合（省算力）。需要精度时关闭。参数含义详见 [../interpolation/interpolation_config.md](../interpolation/interpolation_config.md)。

**Q6：`apply_median` 打开后边缘仍然抖动。**
median 只做 3×3 中值（R8/R5 修复点），抑制块匹配整数量化与逐像素独立 SAD 的孤立噪点，不解决遮挡区与低纹理区。配合 `occlusion_aware`（DX12）排查。

**Q7：DX12 日志出现"光流计算将回退单层 full-search 路径"。**
设备不支持 `TypedUAVLoadAdditionalFormats`，refine 层读 `rg` 流静默返回 0 会退化为盲搜，因此强制 `pyramid_levels = 1` 并关闭遮挡感知。属预期降级，不是错误。

**Q8：`interpolate_frames` 与逐帧 `interpolate_frame` 结果不同。**
算子路径不同（§4.8）。DX12 合并路径有遮挡感知与可见性图，逐级路径没有。GL 下两者一致。

**Q9：为什么 `upscale` 的结果与 `CV::scaling::scale` 有细微差异？**
GPU 侧是浮点 Lanczos（半精度中间量），CPU 侧是双精度。差异幅度取决于图像内容与 `lanczos_window`。要完全一致的复现路径只能用 CPU。

**Q10：多线程能否并发调用？**
不能。纹理与 staging 缓存不加锁，DX12 命令缓冲录制与 GL 上下文都要求单线程。多帧流水线需自行串行化。

**Q11：`get_device_info().vram_mb` 为什么是 0？**
集显的 `dedicated_video_memory` 为 0，本实现不读共享显存。

**Q12：`shutdown()` 之后再 `initialize()` 需要做什么？**
不需要外部干预，`initialize` 重走完整链（见 §4.1）。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| `generate_interpolated_frames_dx12_impl` 尺寸超限分支返回类型不匹配 | 源码事实：函数返回 `std::vector<cv::Mat>`，`.cpp` 第 2516 行写的是 `return cv::Mat();`，同函数第 2505 行用 `return {};`。按 C++ 规则 `std::vector` 的 `vector(size_type)` 构造是 `explicit`，`cv::Mat` 无整数转换，copy-initialization 不通过，这一行编译不过。`mylib_CV.lib`（Release）时间戳为 2026-10-22 15:14，源文件为 10-12 22:58，说明该编译单元被构建过；构建与源码状态的对应关系需用户确认（详见交付说明）。源码区只读，未修改 |
| `initialize` 失败路径不调 `shutdown` | 已建资源保留到下次 `initialize` 或析构 |
| `shutdown` 未初始化时直接返回 | 与 `initialize` 失败后的残留资源不匹配，残留资源不会被 `shutdown` 清理 |
| DX12 尺寸上限用常量 16384 | 不查询设备实际 `MaxTexture2D`，16384 以下仍可能创建失败 |
| 半精度溢出未检测 | 位移绝对值超约 ±65504 时 `r16g16_float` 溢出为 `inf`，无告警 |
| LRU 驱逐与批内引用的耦合 | 容量 64 是设计前提，非硬保证。`factor > 5` 时逐帧输出退函数局部持有，与容量核算的假设不同 |
| `local_size` 与 `make_max_tile_dim` 一致性无编译期保障 | 不一致只表现为 tile 与工作组不匹配，难以定位 |
| 未做全量构建与真机验证 | 行为描述来自源码与源码内注释（含真机记录），未在本环境运行验证 |

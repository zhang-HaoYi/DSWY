# gpu 模块手册

> 模块文件：`include/CV/gpu/gpu.h`（header-only，无对应 `.cpp`；9 个函数全部 `inline`）
> 职责：`CV::gpu` 命名空间的门面函数集。把 `ComputeManager` 单例的 GPU 算子包装成一组自由函数，并在部分算子上补 CPU 回退。
> 交叉链接：[gpu_backend.md](./gpu_backend.md)、[gpu_backend_decl.md](./gpu_backend_decl.md)、[compute_shaders.md](./compute_shaders.md)、[../scaling/image_scaling.md](../scaling/image_scaling.md)、[../interpolation/frame_interpolation.md](../interpolation/frame_interpolation.md)

> ⚠️ `include/CV/cv.h` 不聚合 `gpu/gpu.h`。使用本模块必须显式包含。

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
| 职责边界 | 只做两件事：转发到 `ComputeManager::instance()`，以及在三个函数上补 CPU 回退。不含任何算法逻辑，不管理生命周期细节 |
| 在调用链中的位置 | 最外层。用户代码 → `CV::gpu::xxx` → `ComputeManager` → `GpuBackend` → 后端 impl（GL / DX12）→ RHI |
| 设计要点 1 | 无状态。所有函数都是对单例的转发，不需要构造对象，也没有配置项 |
| 设计要点 2 | 回退策略按算子分别决定，不统一（见 §5.1 矩阵）。这是本模块最需要记住的一张表 |
| 设计要点 3 | 失败信号统一是"空 `cv::Mat` / 空 `vector`"，不使用 `mylib::result`，也不返回 `cv_error`。与 `scaling`/`interpolation` 的 `result` 风格不同 |
| 与 `gpu_backend.h` 的关系 | 本头 include 的是 `gpu_backend_decl.h`，不是 `gpu_backend.h`。头文件第 3-5 行注释给出原因，见 §2 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/gpu/gpu.h"              // 必须直接包含
#include "message/print.hpp"          // 本头第 39/51 行用到 print(MES::_inf, ...)，
                                      // 由 gpu_backend_decl.h 的传递包含链提供
```

```text
gpu.h
├── #include "gpu_backend_decl.h"          → ComputeManager、GpuBackend、gpu_backend_type、
│                                             rhi/rhi.h、rhi/compute_shader.h、
│                                             scaling/scaling_config.h、
│                                             interpolation/interpolation_config.h
├── #include "../scaling/image_scaling.h"  → CV::scaling::scale / scale_by_ratio（upscale 回退用）
├── #include "../interpolation/frame_interpolation.h"
│                                          → CV::interpolation::interpolate（interpolate_frames 回退用）
└── #include <opencv2/opencv.hpp>          → 完整 OpenCV（注意是大伞头，编译期开销来自这里）
```

> ⚠️ 本头刻意不 include `gpu_backend.h`。源码注释给出的两条理由：`gpu_backend.h` 的 header-only 分支里 `ComputeManager` 成员是 `inline` 定义，与 `gpu_backend.obj`（库模式实现）同时进入链接会产生 `LNK2005` 重复定义；且两个分支的类布局不一致（header-only 分支的成员集比 `gpu_backend_decl.h` 少 6 个 dispatcher 与缓存成员）。若你的工程需要 header-only 形态，只能二选一，不能同时包含两者。详见 [gpu_backend.md](./gpu_backend.md) §2。

链接：`mylib_CV`（含 `src/CV/gpu/gpu_backend.cpp`），PUBLIC 依赖 `mylib_rhi`、`mylib_message`。

<a id="3"></a>
## 3. 类型定义

本头不定义任何类型。出现的 `gpu_backend_type`、`CV::scaling::config`、`CV::interpolation::config` 均来自传递包含：

| 类型 | 定义位置 | 手册 |
|---|---|---|
| `enum class gpu_backend_type` | `include/CV/gpu/compute_shaders.h` 第 41-47 行 | [compute_shaders.md](./compute_shaders.md) |
| `struct CV::scaling::config` | `include/CV/scaling/scaling_config.h` | [../scaling/scaling_config.md](../scaling/scaling_config.md) |
| `struct CV::interpolation::config` | `include/CV/interpolation/interpolation_config.h` | [../interpolation/interpolation_config.md](../interpolation/interpolation_config.md) |

<a id="4"></a>
## 4. API 参考

### 4.1 `bool initialize(gpu_backend_type preferred = gpu_backend_type::none)`

```cpp
return ComputeManager::instance().initialize(preferred);
```

转发。`preferred` 传 `none` 时由 `GpuBackend::select_backend` 自动择优（Windows 下 DX12 优先，其次 OpenGL）；传具体值则直接用该值，不做可用性校验。完整流程见 [gpu_backend.md](./gpu_backend.md) §5.1。

| 返回 | 含义 |
|---|---|
| `true` | 后端就绪（含"已初始化"的重复调用，见 §5.2） |
| `false` | 无可用后端、上下文或设备创建失败、管线创建失败、DX12 命令池创建失败 |

失败时 `ComputeManager::m_initialized` 保持 `false`，`m_backend` 可能已部分创建（`initialize` 的失败路径不调 `shutdown()`，见 [gpu_backend.md](./gpu_backend.md) §5.1）。

### 4.2 `void shutdown()`

转发 `ComputeManager::instance().shutdown()`。释放 11 个 dispatcher、纹理/staging 缓存、DX12 命令池、device、context，并置 `m_initialized = false`。可在之后重新 `initialize()`。

### 4.3 `bool is_initialized()`

返回 `ComputeManager::is_initialized()`，即管理器标志，不查询 `GpuBackend` 内部状态。两者在正常路径下同步（`ComputeManager::initialize` 只在 `m_backend.initialize` 返回 `true` 后才置位），`shutdown` 双双复位。

### 4.4 `gpu_backend_type get_current_backend()`

```cpp
return ComputeManager::instance().get_backend().get_backend_type();
```

返回实际生效的后端。未初始化时返回 `gpu_backend_type::none`（`m_backend_type` 的默认成员值），可用于区分"从未初始化"与"初始化失败后残留"。

### 4.5 `std::string get_backend_info()`

转发 `ComputeManager::get_info()` → `GpuBackend::get_backend_summary()`。

| 状态 | 内容 |
|---|---|
| 未初始化 | 单行 `"GPU后端未初始化"` |
| 已初始化 | 四行文本：`GPU后端信息:`、`  后端类型: <DirectX12/OpenGL/Vulkan/None>`、`  设备名称: <name>`、`  最大工作组: <size>` |

不含显存。`GpuDeviceInfo::vram_mb` 由 `update_device_info()` 填充，但没有进入 summary 文本，只能通过 `get_device_info()` 取（需经 `ComputeManager::instance().get_backend().get_device_info()`，本门面未暴露）。

### 4.6 `cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height, const CV::scaling::config& config = {})`

GPU 放大，失败回退 CPU。

| 参数 | 说明 |
|---|---|
| `input` | 1/3/4 通道 8 位图。非 8 位或非 1/3/4 通道的行为见 §5.3 |
| `dst_width` / `dst_height` | 目标尺寸。`<= 0` 时 GPU 与 CPU 两路都会拒绝 |
| `config` | `CV::scaling::config`。GPU 路径只消费 `lanczos_window`；其余字段见 §5.4 |

流程：

| 步 | 条件 | 结果 |
|---|---|---|
| 1 | `ComputeManager::upscale(...)` | 未初始化或 `input.empty()` 时返回空 Mat |
| 2 | 结果非空 | 直接返回 |
| 3 | 结果为空且 `!input.empty()` | inf `"<CV_GPU> GPU处理失败，回退到CPU处理"`，返回 `CV::scaling::scale(input, dst_width, dst_height, config).value_or(cv::Mat())` |
| 4 | 结果为空且 `input.empty()` | 返回空 Mat，不打日志、不回退 |

> 💡 回退调用的是 `CV::scaling::scale`（不是 `upscale`），即同一函数名可下可上，`scale` 内部按尺寸比例选路径。因此传 `dst < src` 时本函数也能工作，走的是 Lanczos 下采样语义，见 [../scaling/image_scaling.md](../scaling/image_scaling.md)。

### 4.7 `cv::Mat upscale_by_ratio(const cv::Mat& input, float scale, const CV::scaling::config& config = {})`

```cpp
cv::Mat result = ComputeManager::instance().upscale_by_ratio(input, scale, config);
if (result.empty() && !input.empty()) {
    print(MES::_inf, "<CV_GPU> GPU处理失败，回退到CPU处理");
    return CV::scaling::scale_by_ratio(input, scale, config).value_or(cv::Mat());
}
return result;
```

目标尺寸由 `ComputeManager::upscale_by_ratio` 计算：`dst_w = (int)round(input.cols * scale)`、`dst_h = (int)round(input.rows * scale)`，再转发 `upscale`。CPU 回退时由 `CV::scaling::scale_by_ratio` 自行换算一次同口径尺寸，两路的尺寸结果一致（同为 `std::round`）。

`scale <= 0` 时 `round` 出 0，`upscale` 的 `dst_width <= 0` 检查命中，GPU 返回空，回退 CPU 后同样被拒，最终返回空 Mat。

### 4.8 `cv::Mat cas_sharpen(const cv::Mat& input, const CV::scaling::config& config = {})`

```cpp
return ComputeManager::instance().cas_sharpen(input, config);
```

头文件注释明确："GPU 加速，无 CPU 回退路径，失败返回空 Mat"。

> ⚠️ 这里存在一个容易误判的能力空洞：`CV::scaling::cas_sharpen`（CPU 实现，见 [../scaling/cas_sharpen.md](../scaling/cas_sharpen.md)）是存在的，本门面函数没有用它做回退。GPU 未初始化、尺寸超限、dispatch 失败时，本函数直接返回空 Mat。想要"GPU 优先加 CPU 兜底"必须自己写：

```cpp
cv::Mat out = CV::gpu::cas_sharpen(img, cfg);
if (out.empty()) {
    out = CV::scaling::cas_sharpen(img, cfg).value_or(cv::Mat());
}
```

参数消费：GPU 路径只用 `config.sharpness` 与 `config.contrast`（夹取范围与 CPU 路径一致，`[0,2]` 与 `[0,1]`），其余字段忽略。

### 4.9 `cv::Mat interpolate_frame(const cv::Mat& prev, const cv::Mat& curr, float time_ratio, const CV::interpolation::config& config = {})`

```cpp
return ComputeManager::instance().generate_interpolated_frame(prev, curr, time_ratio, config);
```

无 CPU 回退（与 §4.10 的 `interpolate_frames` 不一致）。返回空 Mat 的情况：未初始化、`prev` 或 `curr` 为空、后端 impl 失败、尺寸超纹理上限。

`time_ratio` 语义：0 取 `prev`，1 取 `curr`，中间值线性。传入范围外的值本层不校验，交由着色器按公式计算（权重 `1-t` / `t` 会变成负数或超 1，结果出现饱和或反相）。

### 4.10 `std::vector<cv::Mat> interpolate_frames(const cv::Mat& prev, const cv::Mat& curr, int factor, const CV::interpolation::config& config = {})`

| 步 | 条件 | 结果 |
|---|---|---|
| 1 | `factor < 2 \|\| prev.empty() \|\| curr.empty()` | 返回空 `vector`（此检查在门面层，不进 `ComputeManager`） |
| 2 | `is_initialized()` 为真 | 调 `ComputeManager::generate_interpolated_frames`，结果非空即返回 |
| 3 | 上一步结果为空向量，或未初始化 | `CV::interpolation::interpolate(prev, curr, factor, config).value_or(std::vector<cv::Mat>{})` |

返回 `factor - 1` 张中间帧，`time_ratio = i / factor`（`i = 1 .. factor-1`），不含 `prev` 与 `curr` 本身。与 CPU 侧 `interpolate` 的 factor 语义一致，见 [../interpolation/frame_interpolation.md](../interpolation/frame_interpolation.md)。

> 💡 判据用的是 `frames.empty()`，不是逐元素判空。若 GPU 路径返回了 `factor-1` 个 Mat 但其中某个为空（DX12 合并 impl 的早退会返回空向量，不会返回半空向量，实际不发生），本层不会触发回退。

<a id="5"></a>
## 5. 行为详解

### 5.1 回退矩阵

| 门面函数 | 底层 GPU 函数 | 是否回退 CPU | 回退目标 | 日志 |
|---|---|---|---|---|
| `upscale` | `ComputeManager::upscale` | 是 | `CV::scaling::scale` | inf `GPU处理失败，回退到CPU处理` |
| `upscale_by_ratio` | `ComputeManager::upscale_by_ratio` | 是 | `CV::scaling::scale_by_ratio` | 同上 |
| `cas_sharpen` | `ComputeManager::cas_sharpen` | 否 | 无 | 无 |
| `interpolate_frame` | `ComputeManager::generate_interpolated_frame` | 否 | 无 | 无 |
| `interpolate_frames` | `ComputeManager::generate_interpolated_frames` | 是 | `CV::interpolation::interpolate` | 无（静默回退） |
| `initialize` / `shutdown` / `is_initialized` / `get_current_backend` / `get_backend_info` | 同名 | 不适用 | 不适用 | 由底层打 |

三条结论：

1. 只有放大类两个函数会打回退日志。`interpolate_frames` 回退时不打日志，静默换实现，两路的输出质量不同（GPU 走 Farneback 自研着色器链，CPU 走 `cv::calcOpticalFlowFarneback`），从日志看不出走了哪条路。
2. `cas_sharpen` 与 `interpolate_frame` 无回退。单帧插值失败需要业务层自己调 `CV::interpolation::interpolate_frame` 兜底。
3. 想做"统一 GPU 优先"，只有 `upscale` 系与 `interpolate_frames` 已就绪。

### 5.2 单例与生命周期

```cpp
ComputeManager& ComputeManager::instance() {
    static ComputeManager mgr;
    return mgr;
}
```

Meyers 单例（函数局部 static）。构造函数与析构函数都是 private 且 `= default`，拷贝构造与赋值 `= delete`。

| 时机 | 行为 |
|---|---|
| 首次调用任意门面函数 | 触发 `static` 对象构造，`m_initialized = false`，`m_backend` 默认构造（不创建 GPU 资源） |
| `initialize()` 重复调用 | 底层 `GpuBackend::initialize` 见 `m_initialized` 为真时打 war `GPU后端已初始化` 并返回 `true`，不重建 |
| `shutdown()` 后再 `initialize()` | 正常重建。`m_gpu_failed` 这类一次性失败标记属于 `GpuBackend` 成员，`shutdown` 不复位，但 `initialize` 会重新走完整创建链并重新置位 |
| 进程退出 | 静态析构阶段调 `~ComputeManager()` → `m_backend` 析构 → `GpuBackend::~GpuBackend()` → `shutdown()` 释放 RHI 资源 |

> ⚠️ 静态析构顺序风险。若工程里另有静态对象在其析构函数中调用 GPU 算子（例如全局渲染器缓存），它与 `ComputeManager` 的析构顺序不确定，可能访问已释放的 `m_device`。规避是显式在确定时机调用 `CV::gpu::shutdown()`，不要依赖静态析构。

> ⚠️ `GpuBackend::initialize` 失败路径不调 `shutdown()`（只有成功路径才置 `m_initialized = true`）。失败后 `m_context`/`m_device` 可能已创建、管线可能已部分创建，这些资源持有到下一次 `initialize()` 或对象析构。反复 `initialize` 失败会逐个覆盖成员（`unique_ptr` 赋值释放旧值），不累积泄漏，但也不会主动清理。

### 5.3 通道与深度约定

| 输入 | 门面与 GPU impl 的处理 |
|---|---|
| `CV_8UC3` | `convert_to_rgba` 走 `COLOR_BGR2RGBA`，输出侧 `COLOR_RGBA2BGR` 还原 |
| `CV_8UC1` | `COLOR_GRAY2RGBA` / `COLOR_RGBA2GRAY` 还原 |
| `CV_8UC4` | `convert_to_rgba` 的 `return input` 分支，原样使用（不转通道），输出也是 4 通道 |
| `CV_8UC2` 或其他通道数 | 走 `return input` 分支原样传入，但纹理格式按 `r8g8b8a8_unorm` 上传，`upload_data` 读取的字节数与纹理期望不符，属未定义行为。本层不拦截 |
| 非 8 位（`CV_16U`、`CV_32F`） | 同上，`convert_to_rgba` 不做深度转换，按 RGBA8 上传会按 4 字节/像素解释源内存，结果错乱。本层不拦截 |
| 非连续 `cv::Mat`（ROI 视图） | `cv::cvtColor` 会产出连续的新 Mat（1/3 通道路径安全）；`CV_8UC4` 非连续输入走 `return input` 分支，后续按 `data` 逐字节上传时按连续布局解释，会串位 |

> ⚠️ 尺寸超限的判据与 CPU 路径不同。GPU 侧的硬上限是纹理边长：GL 用 `glGetIntegerv(GL_MAX_TEXTURE_SIZE)` 实时查询（查询失败按常量 `k_max_texture_dimension = 16384` 兜底），DX12 直接用 `k_max_texture_dimension`。超限时 impl 打 war 并返回空 Mat，随后由门面的回退矩阵决定是否走 CPU。

### 5.4 `config` 在本层的实际消费面

| 函数 | GPU 路径消费的字段 | 被忽略的字段（相对 CPU 同名实现） |
|---|---|---|
| `upscale` / `upscale_by_ratio` | `lanczos_window` | `preserve_luminance`、`shrinkage`、`sharpness`、`contrast` 等（放大核不使用），详见 [../scaling/scaling_config.md](../scaling/scaling_config.md) 的消费方差异矩阵 |
| `cas_sharpen` | `sharpness`、`contrast` | 其余全部 |
| `interpolate_frame` / `interpolate_frames` | `pyramid_levels`、`block_size`、`flow_subpixel`、`refine_static_skip`、`hole_filling`、`apply_median`、`occlusion_aware`、`low_res_backward`（DX12 合并路径） | `use_bidirectional`、Farneback 六参数（`poly_n`、`poly_sigma`、`gv`、`it`、`flags`、`initial_flow`）等 CPU 专属项 |

完整字段表见 [../interpolation/interpolation_config.md](../interpolation/interpolation_config.md)。关键提醒：`occlusion_aware` 与 `apply_median` 只在 DX12 合并插帧路径实现，GL 路径忽略 `occlusion_aware`（维持固定权重混合）。

<a id="6"></a>
## 6. 完整示例

以下示例含全部所需 `#include`，可直接编译（需 OpenCV 与 RHI，且 `mylib_CV` 已链接）。运行结果依赖具体 GPU 设备与驱动，未在本环境运行验证。

```cpp
#include "CV/gpu/gpu.h"
#include "CV/gpu/gpu_backend.h"          // 不需要；这里仅为演示二选一，实际请删掉此行
#include "CV/scaling/image_scaling.h"
#include "CV/interpolation/frame_interpolation.h"
#include "message/print.hpp"
#include <opencv2/imgcodecs.hpp>
#include <cstdio>

int main() {
    // 1. 初始化（preferred = none 让后端自动择优）
    if (!CV::gpu::initialize()) {
        print(MES::_err, "GPU 初始化失败，全部走 CPU");
    }
    print(MES::_inf, "当前后端: {}", static_cast<int>(CV::gpu::get_current_backend()));
    print(MES::_log, CV::gpu::get_backend_info());

    // 2. 放大（GPU 失败自动回退 CPU，返回空 Mat 才代表两路都失败）
    cv::Mat src = cv::imread("input.png", cv::IMREAD_COLOR);
    if (src.empty()) {
        std::printf("读图失败\n");
        return 1;
    }
    CV::scaling::config sc{};
    sc.lanczos_window = 3;
    cv::Mat big = CV::gpu::upscale(src, src.cols * 2, src.rows * 2, sc);
    std::printf("upscale: %dx%d\n", big.cols, big.rows);

    // 按比例放大，scale = 1.5
    cv::Mat mid = CV::gpu::upscale_by_ratio(src, 1.5f, sc);

    // 3. 锐化：无 CPU 回退，需要自己兜底
    CV::scaling::config cc{};
    cc.sharpness = 0.5f;
    cc.contrast = 0.3f;
    cv::Mat sharp = CV::gpu::cas_sharpen(mid, cc);
    if (sharp.empty()) {
        print(MES::_war, "GPU 锐化不可用，转 CPU");
        sharp = CV::scaling::cas_sharpen(mid, cc).value_or(cv::Mat());
    }

    // 4. 单帧插值：无 CPU 回退
    cv::Mat prev = src, curr = src;          // 演示用同一帧，实际为相邻两帧
    CV::interpolation::config ic{};
    ic.pyramid_levels = 3;
    ic.block_size = 8;
    cv::Mat one = CV::gpu::interpolate_frame(prev, curr, 0.5f, ic);
    if (one.empty()) {
        print(MES::_war, "单帧插值失败，转 CPU");
        one = CV::interpolation::interpolate_frame(prev, curr, 0.5f, ic).value_or(cv::Mat());
    }

    // 5. 多帧插值：门面已内置 CPU 回退，失败判据只有"空向量"
    auto frames = CV::gpu::interpolate_frames(prev, curr, 3, ic);
    print(MES::_inf, "插入帧数: {}（期望 factor-1 = 2）", static_cast<int>(frames.size()));
    for (size_t i = 0; i < frames.size(); ++i) {
        if (frames[i].empty()) {
            print(MES::_err, "第 {} 张中间帧为空", static_cast<int>(i));
        }
    }

    // 6. 显式关闭（不依赖静态析构顺序）
    CV::gpu::shutdown();
    std::printf("is_initialized after shutdown: %d\n", CV::gpu::is_initialized() ? 1 : 0);
    return 0;
}
```

要点：

| 要点 | 说明 |
|---|---|
| 第 2 行的 include 是反面示例 | `gpu.h` 与 `gpu_backend.h` 的 header-only 分支不可同时使用，见 §2 告警 |
| `get_current_backend()` 返回枚举 | 打印数值不便读，转成字符串需自行 switch 或调 `get_backend_info()` |
| 判成功的统一方式 | `!mat.empty()` / `!vec.empty()`，不看错误码 |
| 结束前显式 `shutdown()` | 避免静态析构顺序问题 |

<a id="7"></a>
## 7. 常见问题

**Q1：`initialize()` 返回 `false`，日志是"没有可用的GPU后端"。**
`rhi::backend_registry::instance().is_backend_registered` 对 DX12 与 OpenGL 都返回假。`GpuBackend::initialize` 开头会调 `rhi::force_register_all()` 主动注册（源码注释说明原因：静态库链接时静态注册实例可能被链接器裁剪），若仍为 0 个，说明 RHI 后端目标没有进入链接。检查工程是否链接了 `mylib_rhi` 及其后端源文件，日志首行会打印注册了几个后端。

**Q2：`initialize(gpu_backend_type::vulkan)` 返回 `false`。**
`select_backend` 对非 `none` 的入参直接返回该值（不做可用性检查），随后 `create_context` 的 `switch` 只处理 `directx12`（仅 Windows）与 `opengl`，`vulkan` 与 `cpu` 落 `default` 返回 `nullptr`，打 err"创建上下文失败"。枚举里的 `vulkan`/`cpu` 是占位值，当前无实现。

**Q3：`upscale` 和 `CV::scaling::scale` 的结果尺寸不同。**
两者都是 `round(src * scale)` 口径（`upscale_by_ratio` 走 `std::round`），同尺寸时一致。不同点在小数舍入的实现位置：本层尺寸由 `ComputeManager` 算，`scaling` 由 `scale_by_ratio` 算，两处都用 `std::round`，不会分叉。若确实不一致，检查是否传入的是 `upscale`（绝对尺寸）而非 `upscale_by_ratio`。

**Q4：放大 4K 到 8K 返回空 Mat。**
8K 边长 7680，未超 16384，但 GL 侧上限取决于实卡 `GL_MAX_TEXTURE_SIZE`（常见 16384，部分集显 8192 或 4096）。日志会有"图像尺寸超过GL纹理上限(...)"。随后回退 CPU（`upscale` 有回退），CPU 路径能出结果，只是慢。DX12 侧固定按 16384 判，可能与实卡实际能力不符。

**Q5：`cas_sharpen` 返回空，但 `upscale` 正常。**
两者都用 `m_cas_dispatcher` / `m_lanczos_dispatcher`，同一设备同一管线集。`cas_sharpen` 返回空的常见原因：未初始化（`ComputeManager::cas_sharpen` 首行判 `!m_initialized`）、输入空、尺寸超上限。日志里若没有"CAS dispatch failed"说明根本没进 impl。要确定性结果请用 §4.8 的自兜底写法。

**Q6：`interpolate_frame` 失败没有日志。**
本层不打日志（无回退，也就无回退提示）。底层 impl 的失败会打 err（dispatch 失败、读回失败、纹理创建失败）或 war（尺寸超限）。若完全没有日志，说明 `ComputeManager::generate_interpolated_frame` 在入口判 `prev.empty() || curr.empty()` 就返回了。

**Q7：`interpolate_frames(prev, curr, 2)` 返回 1 张还是 2 张。**
返回 1 张（`factor - 1`）。`factor = 2` 表示在相邻两帧之间插 1 张，`time_ratio = 1/2 = 0.5`。想同时拿到端点需自行拼接 `prev` 与 `curr`。

**Q8：为什么 `interpolate_frames` 的结果与逐帧调 `interpolate_frame` 不同。**
两种实现的算子路径不同。`interpolate_frames` 在 DX12 走合并提交 impl（`generate_interpolated_frames_dx12_impl`，光流链只算一次，多个 `time_ratio` 在同一批内展开）；`interpolate_frame` 走单帧路径。GL 下 `interpolate_frames` 是循环调单帧 impl，与逐个调用结果一致。亚像素拟合与中值滤波的启用条件在两条路径有细微差异（见 [gpu_backend.md](./gpu_backend.md) §5.4），画面差异以 DX12 更明显。

**Q9：能否指定必须用 OpenGL 或必须用 DX12。**
`initialize(gpu_backend_type::opengl)` / `initialize(gpu_backend_type::directx12)`。非 Windows 下传 `directx12` 会落 `default` 返回 `nullptr` 从而初始化失败。传 `none` 时 Windows 下 DX12 优先（只要 RHI 注册了 DX12 后端），不看实卡是否更合适。

**Q10：`get_backend_info()` 里没有显存。**
`get_backend_summary()` 的文本只拼了四行，不含 `vram_mb`。要显存需 `ComputeManager::instance().get_backend().get_device_info().vram_mb`。

**Q11：多线程同时调这些函数安全吗。**
不安全。`GpuBackend` 的纹理/staging 缓存明确"当前为单线程使用，缓存不加锁"（`gpu_backend.cpp` 注释）。GL 上下文与创建线程亲和，DX12 的 immediate context 与命令录制也不支持并发。多帧流水线需自行串行化。

**Q12：`upscale` 传 ROI（`img(cv::Rect(...))`）出错。**
`CV_8UC3` 的 ROI 经 `cvtColor` 会产出连续新 Mat，正常。`CV_8UC4` 的 ROI 直接原样传给 `upload_data`，按连续布局解释非连续内存，图像会错行。传 ROI 前先 `clone()`。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| `cas_sharpen` 与 `interpolate_frame` 无 CPU 回退 | 源码事实（gpu.h 第 58-67 行注释与实现一致）。是否属有意取舍需产品口径确认；手册已给出业务层兜底写法 |
| `interpolate_frames` 回退时不打日志 | 与 `upscale` 系不一致，静默换实现会影响结果可解释性。源码事实，未修改 |
| `gpu_backend_type::vulkan` / `cpu` 无实现 | `create_context` 不处理，`select_backend` 不校验。枚举值存在但不可用 |
| `get_backend_summary()` 不含 `vram_mb` | `GpuDeviceInfo` 有该字段并被填充，未进入文本。属实现未完成项 |
| DX12 侧尺寸上限用常量 16384 而非查询设备 | GL 侧查询 `GL_MAX_TEXTURE_SIZE`，DX12 侧不查询。在 16384 上限之下的设备仍可能创建失败，此时走 impl 内部的创建失败分支 |
| 非 8 位、2 通道、非连续 4 通道输入未拦截 | 本层与 impl 均只判 `empty()`。手册按事实描述并给出输入前置要求 |
| 门面与 `gpu_backend.h` 的 header-only 分支同时包含会产生 LNK2005 | 源码注释已声明，未在编译层强制（无 `#error` 保护） |

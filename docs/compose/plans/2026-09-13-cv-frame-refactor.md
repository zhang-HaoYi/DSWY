# CV_frame 全量重构实施计划

> **目标：** 将 CV_frame 模块从混乱的技术债务状态重构为风格统一、内存安全、头源分离的规范化子库，并更名为 CV。

> **架构：** 按功能拆分为 8 个子目录（concepts/scaling/interpolation/hash/gpu/camera/capture/io + algo），公共 API 统一返回 `result<T, E>`，内部保留 `print()` 日志，命名规范 CamelCase 类名 + snake_case 函数名 + `m_` 成员前缀。

> **技术栈：** C++20, OpenCV, RHI (GL/DX12), DXGI/D3D11 (screen capture), stb_image, nlohmann/json, thread pool

## 全局约束

- 命名规范：类名 CamelCase、函数 snake_case、成员变量 `m_` 前缀、枚举值 snake_case
- 错误处理：公共 API 返回 `mylib::result<T, E>`，错误码用 `cv_error` 枚举，内部保留 `print(MES::_log/_inf/_war/_err, "<CV_模块名> 消息")`
- 头源分离：所有非 trivial inline 函数拆为 .h（声明）+ .cpp（实现）
- 模块命名空间：`CV`（顶层），子模块 `CV::scaling`、`CV::hash`、`CV::gpu` 等
- 平台：Windows 为主（screen_capture 依赖 DXGI），Linux 编译桩预留
- 编译：MSVC /W3 零警告，C++20
- **双层 API 设计**：每个子模块提供两层 API：
  - **Mat 层**（`cv::Mat`）：面向快速集成，内部实现层，声明在 `.h`，实现在 `.cpp`
  - **Concept 泛型层**（`ReadableImage`/`ContiguousImage`）：面向跨后端联动（RHI `GpuImage<T>`、SDL 纹理、自定义容器），声明在 `.h`（template inline），通过 `image_to_mat` / `mat_to_image` 桥接 Mat 层
  - 泛型层返回值同样为 `result<Dst, cv_error>`，与 Mat 层一致
  - GPU 后端路径：`GpuImage<T>` → RHI buffer 零拷贝 → GPU compute → `GpuImage<T>` 输出（不经 Mat）

### SDL / RHI 联动模式

```
                    ┌─────────────────────────────────────┐
                    │          用户输入源                   │
                    │  cv::Mat / GpuImage<T> / SDL_Texture │
                    └──────────┬──────────────────────────┘
                               │
                    ┌──────────▼──────────────────────────┐
                    │     Concept 泛型层 (template)        │
                    │  ReadableImage / ContiguousImage     │
                    │  返回 result<Dst, cv_error>          │
                    └──────┬──────────────┬───────────────┘
                           │              │
              ┌────────────▼──┐    ┌──────▼────────────┐
              │  CPU 路径      │    │  GPU 直通路径      │
              │  image_to_mat │    │  GpuImage → RHI    │
              │  → Mat 层处理  │    │  → compute shader  │
              │  → mat_to_image│   │  → GpuImage 输出   │
              └────────────┬──┘    └──────┬────────────┘
                           │              │
                    ┌──────▼──────────────▼──────────────┐
                    │          result<Dst, cv_error>      │
                    │  Dst = cv::Mat / GpuImage<T> / ...  │
                    └─────────────────────────────────────┘
```

**联动示例：**

```cpp
// 1. cv::Mat → 缩放 → cv::Mat（传统路径）
auto result = CV::scaling::scale(mat, 1920, 1080);

// 2. GpuImage → 缩放 → GpuImage（RHI 零拷贝）
auto gpu_result = CV::scaling::scale_gpu(gpu_img, 1920, 1080);

// 3. 任意 ReadableImage → 缩放 → cv::Mat
auto result = CV::scaling::scale(my_custom_image, 1920, 1080);

// 4. SDL_Texture → 获取 Mat → 缩放 → 回写 SDL
// （SDL 纹理需要平台层提供 pixels 访问，属于后续子任务）
```

---

## 文件变更总览

### 删除
| 文件 | 原因 |
|------|------|
| `include/CV_frame/yolo/` 整个目录 | AI 模块有自研推理引擎，冗余 |
| `include/CV_frame/camera/camera.h` | 旧实现，被 camera_base + rgb_camera 替代 |
| `include/CV_frame/stb_image_frame/image.h` | 替换为精简版 io/stb_image |

### 新建/重写
| 文件 | 职责 |
|------|------|
| `include/CV/cv.h` | 模块入口（替代 cv_frame.h） |
| `include/CV/error.h` | `cv_error` 枚举定义 |
| `include/CV/scaling/image_scaling.h` | 缩放 API 声明 |
| `include/CV/scaling/lanczos.h` | Lanczos 核函数声明 |
| `include/CV/scaling/cas_sharpen.h` | CAS 锐化声明 |
| `src/CV/scaling/image_scaling.cpp` | 缩放实现 |
| `src/CV/scaling/lanczos.cpp` | Lanczos 实现 |
| `src/CV/scaling/cas_sharpen.cpp` | CAS 实现 |
| `include/CV/interpolation/frame_interpolation.h` | 帧插值声明 |
| `src/CV/interpolation/frame_interpolation.cpp` | 帧插值实现 |
| `include/CV/algo/felzenszwalb.h` | 图像分割声明 |
| `src/CV/algo/felzenszwalb.cpp` | 图像分割实现 |
| `include/CV/io/stb_image.h` | 精简 load/save 声明 |
| `src/CV/io/stb_image.cpp` | 精简 load/save 实现 |
| `include/CV/capture/screen_capture.h` | 屏幕捕获声明（RAII） |
| `src/CV/capture/screen_capture.cpp` | 屏幕捕获实现 |
| `src/CV/cv.cpp` | 模块入口实现 |

### 保留（改名/改成员前缀）
| 原文件 | 新文件 | 变更 |
|--------|--------|------|
| `concepts/image_concepts.h` | `CV/concepts/image_concepts.h` | 补 value_type 约束 |
| `concepts/gpu_image.h` | `CV/concepts/gpu_image.h` | 成员改 m_ 前缀 |
| `concepts/cv_mat_adapter.h` | `CV/concepts/cv_mat_adapter.h` | 微调 |
| `concepts/rhi_allocator.h` | `CV/concepts/rhi_allocator.h` | 微调 |
| `image_hash/*` | `CV/hash/*` | 命名对齐 |
| `gpu/*` | `CV/gpu/*` | 成员改 m_ 前缀 |
| `camera/camera_base.h` | `CV/camera/camera_base.h` | 命名对齐 |
| `camera/rgb_camera.h` | `CV/camera/rgb_camera.h` | 命名对齐 |
| `interpolation/scene_change_detect.h` | `CV/interpolation/scene_change_detect.h` | 保留 inline |
| `window_manager.h` | `CV/capture/window_manager.h` | 命名对齐 |

---

## Task 1: 错误码定义 + 模块入口

**Covers:** [S2, S4, S5]

**Files:**
- Create: `include/CV/error.h`
- Create: `include/CV/cv.h`
- Create: `src/CV/cv.cpp`
- Modify: `CMakeLists.txt`（添加 CV 子目录）

**Interfaces:**
- Produces: `CV::cv_error` 枚举, `CV::set_num_threads()`, `CV::cuda_device_count()`

- [ ] **Step 1: 创建 error.h — cv_error 枚举**

```cpp
// include/CV/error.h
#pragma once

#include "../../result/result.hpp"  // mylib::result

namespace CV {

enum class cv_error {
    empty_input,
    invalid_param,
    gpu_failure,
    device_not_found,
    io_failure,
    not_initialized,
    already_initialized,
    platform_unsupported,
};

} // namespace CV
```

- [ ] **Step 2: 创建 cv.h — 模块入口**

```cpp
// include/CV/cv.h
#pragma once

#include <opencv2/core.hpp>

namespace CV {

inline int cuda_device_count() {
    return cv::cuda::getCudaEnabledDeviceCount();
}

void set_num_threads(int num_threads = -1);

} // namespace CV
```

- [ ] **Step 3: 创建 cv.cpp — 入口实现**

```cpp
// src/CV/cv.cpp
#include "CV/cv.h"
#include <opencv2/core.hpp>

void CV::set_num_threads(int num_threads) {
    if (num_threads <= 0 || num_threads >= cv::getNumberOfCPUs()) {
        cv::setNumThreads(cv::getNumberOfCPUs());
    } else {
        cv::setNumThreads(num_threads);
    }
}
```

- [ ] **Step 4: CMakeLists.txt 添加 CV 子目录**

在顶层 CMakeLists.txt 中添加：
```cmake
add_subdirectory(src/CV)
```

创建 `src/CV/CMakeLists.txt`：
```cmake
add_library(mylib_CV STATIC
    cv.cpp
)
target_include_directories(mylib_CV PUBLIC
    ${CMAKE_SOURCE_DIR}/include
)
target_link_libraries(mylib_CV PUBLIC
    mylib_result
    ${OpenCV_LIBS}
)
```

- [ ] **Step 5: 编译验证**

```bash
cmake --build build --target mylib_CV
```

- [ ] **Step 6: Commit**

```bash
git add include/CV/error.h include/CV/cv.h src/CV/cv.cpp src/CV/CMakeLists.txt
git commit -m "refactor(CV): 创建模块入口和错误码定义，模块从 cv_frame 更名为 CV"
```

---

## Task 2: Concepts 子模块迁移

**Covers:** [S2, S4]

**Files:**
- Create: `include/CV/concepts/image_concepts.h`
- Create: `include/CV/concepts/gpu_image.h`
- Create: `include/CV/concepts/cv_mat_adapter.h`
- Create: `include/CV/concepts/rhi_allocator.h`

**Interfaces:**
- Produces: `CV::ReadableImage`, `CV::ContiguousImage`, `CV::GpuImage<T>`, `CV::CvMatAdapter`, `CV::RHIBufferAllocator`

- [ ] **Step 1: 创建 image_concepts.h — 补 value_type 约束**

```cpp
// include/CV/concepts/image_concepts.h
#pragma once

#include <concepts>
#include <cstddef>

namespace CV {

template<typename T, typename Pixel>
concept ReadableImage = requires(T img, int r, int c) {
    typename T::value_type;
    { img.rows() } -> std::convertible_to<int>;
    { img.cols() } -> std::convertible_to<int>;
    { img.channels() } -> std::convertible_to<int>;
    { img.template at<Pixel>(r, c) } -> std::convertible_to<Pixel>;
};

template<typename T, typename Pixel>
concept HasDataAccess = requires(T img) {
    { img.data } -> std::convertible_to<const Pixel*>;
} || requires(T img) {
    { img.data() } -> std::convertible_to<const Pixel*>;
};

template<typename T, typename Pixel>
concept ContiguousImage = ReadableImage<T, Pixel> && HasDataAccess<T, Pixel> && requires(T img) {
    { img.pitch() } -> std::convertible_to<size_t>;
    { img.is_continuous() } -> std::convertible_to<bool>;
};

} // namespace CV
```

- [ ] **Step 2: 创建 gpu_image.h — 成员改 m_ 前缀**

将原 `concepts/gpu_image.h` 内容迁移，成员变量从 `m_buffer/m_rows/...` 保持（已经是 m_ 前缀），检查无误。唯一变更：`at()` 模板参数改为 `P`（与 concept 一致）。

- [ ] **Step 3: 创建 cv_mat_adapter.h + rhi_allocator.h**

从原文件迁移，命名空间从 `CV` 保持不变，`static_assert` 保持。

- [ ] **Step 4: 编译验证**

确保包含 `CV/concepts/image_concepts.h` 的编译单元能通过 concept 检查。

- [ ] **Step 5: Commit**

```bash
git add include/CV/concepts/
git commit -m "refactor(CV): 迁移 concepts 子模块，补齐 value_type 约束"
```

---

## Task 3: Scaling 子模块头源分离

**Covers:** [S2, S4, S5, S6]

**Files:**
- Create: `include/CV/scaling/scaling_config.h`
- Create: `include/CV/scaling/lanczos.h`
- Create: `include/CV/scaling/cas_sharpen.h`
- Create: `include/CV/scaling/image_scaling.h`
- Create: `src/CV/scaling/lanczos.cpp`
- Create: `src/CV/scaling/cas_sharpen.cpp`
- Create: `src/CV/scaling/image_scaling.cpp`

**Interfaces:**
- Consumes: `CV::cv_error`, `CV::result<T,E>`
- Produces: `CV::scaling::scale()`, `CV::scaling::scale_by_ratio()`, `CV::scaling::lanczos()`, `CV::scaling::cas_sharpen()`, `CV::scaling::scaling_config`

- [ ] **Step 1: 创建 scaling_config.h**

```cpp
// include/CV/scaling/scaling_config.h
#pragma once

namespace CV::scaling {

struct config {
    float sharpness = 0.0f;
    float contrast = 0.0f;
    bool use_lanczos = true;
    bool use_cas = true;
    int lanczos_window = 3;
};

} // namespace CV::scaling
```

- [ ] **Step 2: 创建 lanczos.h — 声明**

```cpp
// include/CV/scaling/lanczos.h
#pragma once

#include <opencv2/core.hpp>
#include "scaling_config.h"
#include "../error.h"
#include "../../result/result.hpp"

namespace CV::scaling {

float lanczos_kernel(float x, int window);

result<cv::Mat, cv_error> lanczos(const cv::Mat& src, int dst_w, int dst_h, int window = 3);

cv::Mat preserve_luminance(const cv::Mat& src, const cv::Mat& dst);

} // namespace CV::scaling
```

- [ ] **Step 3: 创建 cas_sharpen.h — 声明**

```cpp
// include/CV/scaling/cas_sharpen.h
#pragma once

#include <opencv2/core.hpp>
#include "../error.h"
#include "../../result/result.hpp"

namespace CV::scaling {

result<cv::Mat, cv_error> cas_sharpen(const cv::Mat& img, float sharpness = 0.0f, float contrast = 0.0f);

} // namespace CV::scaling
```

- [ ] **Step 4: 创建 image_scaling.h — 双层 API 声明**

```cpp
// include/CV/scaling/image_scaling.h
#pragma once

#include <opencv2/core.hpp>
#include "scaling_config.h"
#include "../error.h"
#include "../concepts/image_concepts.h"
#include "../../result/result.hpp"

namespace CV::scaling {

// ==========================================
// Mat 层 — 面向快速集成，实现在 .cpp
// ==========================================
result<cv::Mat, cv_error> scale(const cv::Mat& src, int dst_w, int dst_h, const config& = {});
result<cv::Mat, cv_error> scale_by_ratio(const cv::Mat& src, float ratio, const config& = {});
result<cv::Mat, cv_error> downscale(const cv::Mat& src, float ratio);

// ==========================================
// Concept 泛型层 — 面向跨后端联动
// 支持: GpuImage<T>(RHI), CvMatAdapter, 自定义 ReadableImage 容器
// GPU 路径: GpuImage → RHI buffer 零拷贝 → compute → GpuImage（不经 Mat）
// CPU 路径:  任意 ReadableImage → image_to_mat → Mat 层处理 → mat_to_image 返回
// ==========================================
template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
result<Dst, cv_error> scale(const Src& src, int dst_w, int dst_h, const config& = {});

template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
result<Dst, cv_error> scale_by_ratio(const Src& src, float ratio, const config& = {});

// ==========================================
// GPU 直通层 — GpuImage 零拷贝路径（不经 Mat 转换）
// 需要 CV::gpu::ComputeManager 已初始化
// ==========================================
template<typename Pixel>
result<GpuImage<Pixel>, cv_error> scale_gpu(const GpuImage<Pixel>& src, int dst_w, int dst_h, const config& = {});

} // namespace CV::scaling
```

- [ ] **Step 5: 实现 lanczos.cpp**

将原 `image_scaling.h` 中 `lanczos_kernel`、`preserve_luminance`、`lanczos_upscale` 的实现移入，改为 `result` 返回值，`print()` 保留做日志。

```cpp
// src/CV/scaling/lanczos.cpp
#include "CV/scaling/lanczos.h"
#include <opencv2/opencv.hpp>
#include <cmath>
#include "../../message/print.hpp"

// ... 将原 inline 实现迁移，print(MES::_err, ...) 保留
// 返回值改为 result<cv::Mat, cv_error>
```

- [ ] **Step 6: 实现 cas_sharpen.cpp**

同理迁移，改为 `result` 返回。

- [ ] **Step 7: 实现 image_scaling.cpp**

将 `scale()`、`scale_by_ratio()`、`downscale()` 实现移入。模板函数保留在头文件。

- [ ] **Step 8: 更新 CMakeLists.txt**

```cmake
target_sources(mylib_CV PRIVATE
    cv.cpp
    scaling/lanczos.cpp
    scaling/cas_sharpen.cpp
    scaling/image_scaling.cpp
)
```

- [ ] **Step 9: 编译验证**

```bash
cmake --build build --target mylib_CV
```

- [ ] **Step 10: Commit**

```bash
git add include/CV/scaling/ src/CV/scaling/ src/CV/CMakeLists.txt
git commit -m "refactor(CV): Scaling 子模块头源分离，API 改为 result<T,E> 返回"
```

---

## Task 4: Interpolation 子模块头源分离

**Covers:** [S2, S4, S5, S6]

**Files:**
- Create: `include/CV/interpolation/interpolation_config.h`
- Create: `include/CV/interpolation/frame_interpolation.h`
- Create: `include/CV/interpolation/scene_change_detect.h`
- Create: `src/CV/interpolation/frame_interpolation.cpp`

**Interfaces:**
- Consumes: `CV::cv_error`, `CV::scaling::preserve_luminance`
- Produces: `CV::interpolation::interpolate()`, `CV::interpolation::interpolate_adaptive()`, `CV::interpolation::detect_scene_change()`

- [ ] **Step 1: 创建 interpolation_config.h**

```cpp
// include/CV/interpolation/interpolation_config.h
#pragma once

namespace CV::interpolation {

struct config {
    bool use_bidirectional = true;
    float pyr_scale = 0.5f;
    int levels = 2;
    int winsize = 15;
    int iterations = 2;
    int poly_n = 5;
    double poly_sigma = 1.1;
};

} // namespace CV::interpolation
```

- [ ] **Step 2: 迁移 scene_change_detect.h**

保留 inline（纯函数，轻量），命名空间改为 `CV::interpolation`。

- [ ] **Step 3: 创建 frame_interpolation.h — 双层 API 声明**

```cpp
// include/CV/interpolation/frame_interpolation.h
#pragma once

#include <opencv2/core.hpp>
#include <vector>
#include "interpolation_config.h"
#include "../error.h"
#include "../concepts/image_concepts.h"
#include "../../result/result.hpp"

namespace CV::interpolation {

// ==========================================
// Mat 层 — 实现在 .cpp
// ==========================================
result<bool, cv_error> compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr, cv::Mat& flow, const config& = {});
result<cv::Mat, cv_error> motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
result<cv::Mat, cv_error> blend_frames(const cv::Mat& f1, const cv::Mat& f2, float time_ratio);
result<cv::Mat, cv_error> generate_intermediate(const cv::Mat& prev, const cv::Mat& curr, float time_ratio, const config& = {});
result<std::vector<cv::Mat>, cv_error> interpolate(const cv::Mat& prev, const cv::Mat& curr, int factor, const config& = {});
result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error> interpolate_adaptive(const cv::Mat& prev, const cv::Mat& curr, int min_factor, int max_factor, const config& = {});

// ==========================================
// Concept 泛型层 — 跨后端联动
// ==========================================
template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
result<std::vector<Dst>, cv_error> interpolate(const Img& prev, const Img& curr, int factor, const config& = {});

template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error> interpolate_adaptive(const Img& prev, const Img& curr, int min_factor, int max_factor, const config& = {});

} // namespace CV::interpolation
```

- [ ] **Step 4: 实现 frame_interpolation.cpp**

从原 `frame_interpolation.h` 迁移全部实现，print 保留，返回值改 result。

- [ ] **Step 5: 更新 CMakeLists + 编译验证**

- [ ] **Step 6: Commit**

```bash
git add include/CV/interpolation/ src/CV/interpolation/ src/CV/CMakeLists.txt
git commit -m "refactor(CV): Interpolation 子模块头源分离，API 改为 result<T,E> 返回"
```

---

## Task 5: Hash 子模块命名迁移

**Covers:** [S2, S4]

**Files:**
- Rename: `include/CV_frame/image_hash/*` → `include/CV/hash/*`
- Rename: `src/CV_frame/hash_*.cpp` → `src/CV/hash/*.cpp`

**Interfaces:**
- 命名空间从 `CV::image_hash` 改为 `CV::hash`
- 类名 `hash_database` → `HashDatabase`，`hash_library` → `HashLibrary`

- [ ] **Step 1: 迁移文件到新目录**

```bash
mkdir -p include/CV/hash src/CV/hash
# 移动文件
```

- [ ] **Step 2: 命名空间和类名对齐**

所有文件中：
- `namespace CV::image_hash` → `namespace CV::hash`
- `class hash_database` → `class HashDatabase`
- `class hash_library` → `class HashLibrary`
- 成员变量统一 `m_` 前缀

- [ ] **Step 3: 编译验证 + Commit**

```bash
git add include/CV/hash/ src/CV/hash/
git commit -m "refactor(CV): Hash 子模块迁移到 CV::hash 命名空间，类名 CamelCase"
```

---

## Task 6: GPU 子模块命名迁移

**Covers:** [S2, S4]

**Files:**
- Rename: `include/CV_frame/gpu/*` → `include/CV/gpu/*`
- Rename: `include/CV_frame/gpu/gpu_backend.h` → 拆分为声明 + detail

**Interfaces:**
- `CV::gpu::gpu_backend` → `CV::gpu::GpuBackend`
- `CV::gpu::gpu_compute_manager` → `CV::gpu::ComputeManager`
- `CV::gpu::scaling_config` → `CV::scaling::config`（已在 Task 3 定义）
- `CV::gpu::interpolation_config` → `CV::interpolation::config`（已在 Task 4 定义）

- [ ] **Step 1: 迁移文件 + 重命名类**

- [ ] **Step 2: 解耦 config 依赖**

`gpu_backend.h` 中的 `scaling_config` 和 `interpolation_config` 改为引用 `CV::scaling::config` 和 `CV::interpolation::config`。

- [ ] **Step 3: 成员变量改 m_ 前缀**

- [ ] **Step 4: 编译验证 + Commit**

```bash
git add include/CV/gpu/ src/CV/gpu/
git commit -m "refactor(CV): GPU 子模块命名对齐，config 解耦到 scaling/interpolation"
```

---

## Task 7: Camera 子模块迁移

**Covers:** [S2, S4]

**Files:**
- Delete: `include/CV_frame/camera/camera.h`（旧实现）
- Rename: `include/CV_frame/camera/camera_base.h` → `include/CV/camera/camera_base.h`
- Rename: `include/CV_frame/camera/rgb_camera.h` → `include/CV/camera/rgb_camera.h`
- Delete: `include/CV_frame/camera/realsense_camera.h`（如有，确认是否保留）

**Interfaces:**
- `CV::camera_base` → `CV::CameraBase`
- `CV::RGB_Camera` → `CV::RgbCamera`
- `using camera = RGB_Camera` → `using Camera = RgbCamera`

- [ ] **Step 1: 删除旧 camera.h**

- [ ] **Step 2: 迁移 + 重命名**

成员变量统一 `m_` 前缀（`is_initialized_` → `m_is_initialized` 等）。

- [ ] **Step 3: 编译验证 + Commit**

```bash
git add include/CV/camera/
git commit -m "refactor(CV): Camera 子模块迁移，删除旧实现，命名对齐"
```

---

## Task 8: Capture 子模块头源分离 + RAII

**Covers:** [S2, S4, S6]

**Files:**
- Create: `include/CV/capture/screen_capture.h`（声明）
- Create: `src/CV/capture/screen_capture.cpp`（实现，RAII 管理 D3D11/COM）
- Rename: `include/CV_frame/window_manager.h` → `include/CV/capture/window_manager.h`

**Interfaces:**
- `CV::screen_capture` → `CV::ScreenCapture`
- `CV::monitor_info` → `CV::MonitorInfo`
- COM/D3D11 资源用 RAII wrapper 管理（`ComPtr` 或自定义）

- [ ] **Step 1: 定义 RAII wrapper**

```cpp
// include/CV/capture/com_ptr.h
#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>

namespace CV::capture {

template<typename T>
struct ComPtr {
    T* ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { if (ptr) ptr->Release(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& o) noexcept : ptr(o.ptr) { o.ptr = nullptr; }
    T** operator&() { return &ptr; }
    T* get() const { return ptr; }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

} // namespace CV::capture
```

- [ ] **Step 2: 创建 screen_capture.h — 声明**

类名 `ScreenCapture`，成员 `m_` 前缀，D3D11 资源用 `ComPtr`。

- [ ] **Step 3: 实现 screen_capture.cpp**

从原 659 行 header-only 迁移到 .cpp，消除 header-only 编译负担。

- [ ] **Step 4: 迁移 window_manager.h**

仅改命名空间和类名。

- [ ] **Step 5: 编译验证 + Commit**

```bash
git add include/CV/capture/ src/CV/capture/
git commit -m "refactor(CV): Capture 子模块头源分离，D3D11 资源 RAII 管理"
```

---

## Task 9: Stb_image 精简为 load/save 工具

**Covers:** [S2, S6]

**Files:**
- Delete: `include/CV_frame/stb_image_frame/image.h`
- Create: `include/CV/io/stb_image.h`
- Create: `src/CV/io/stb_image.cpp`

**Interfaces:**
- Produces: `CV::io::load_image()`, `CV::io::save_image()`

- [ ] **Step 1: 创建 stb_image.h — 精简声明**

```cpp
// include/CV/io/stb_image.h
#pragma once

#include <string>
#include <filesystem>
#include <opencv2/core.hpp>
#include "../error.h"
#include "../../result/result.hpp"

namespace CV::io {

result<cv::Mat, cv_error> load_image(const std::filesystem::path& path, int desired_channels = 4);
result<bool, cv_error> save_image(const cv::Mat& image, const std::filesystem::path& path);

} // namespace CV::io
```

- [ ] **Step 2: 实现 stb_image.cpp**

用 stb_image 实现 load/save，砍掉 Image_Manager 单例和手动引用计数。

- [ ] **Step 3: 编译验证 + Commit**

```bash
git add include/CV/io/ src/CV/io/
git commit -m "refactor(CV): stb_image 精简为纯 load/save 工具，砍掉 Image_Manager"
```

---

## Task 10: Algo 子模块 — Felzenszwalb 迁移

**Covers:** [S2, S4, S6]

**Files:**
- Create: `include/CV/algo/felzenszwalb.h`
- Create: `src/CV/algo/felzenszwalb.cpp`

**Interfaces:**
- `CV::felzenszwalb_segmentation` → `CV::algo::felzenszwalb()`
- `CV::get_mats_from_labels` → `CV::algo::get_mats_from_labels()`

- [ ] **Step 1: 创建 felzenszwalb.h — 声明**

```cpp
// include/CV/algo/felzenszwalb.h
#pragma once

#include <opencv2/core.hpp>
#include <vector>
#include "../error.h"
#include "../../result/result.hpp"

namespace CV::algo {

result<cv::Mat, cv_error> felzenszwalb(const cv::Mat& img, float sigma = 0.8f, float k = 125.0f, int min_size = 200, bool colored = false);
result<std::vector<cv::Mat>, cv_error> get_mats_from_labels(const cv::Mat& image, const cv::Mat& labels);
result<std::vector<cv::Mat>, cv_error> get_mats_from_colored(const cv::Mat& image, const cv::Mat& colored);

} // namespace CV::algo
```

- [ ] **Step 2: 实现 felzenszwalb.cpp**

从原 354 行头文件迁移，函数定义移入 .cpp，消除 O(n²) 查找（用 `std::unordered_set` 替代 `std::find`）。

- [ ] **Step 3: 编译验证 + Commit**

```bash
git add include/CV/algo/ src/CV/algo/
git commit -m "refactor(CV): Felzenszwalb 迁移到 algo 子模块，头源分离，修复 O(n²)"
```

---

## Task 11: 顶层 cv.h 入口整合

**Covers:** [S2, S3]

**Files:**
- Modify: `include/CV/cv.h`

**Interfaces:**
- `cv.h` 聚合所有子模块的公共头文件

- [ ] **Step 1: 更新 cv.h**

```cpp
// include/CV/cv.h
#pragma once

// 子模块
#include "concepts/image_concepts.h"
#include "scaling/image_scaling.h"
#include "interpolation/frame_interpolation.h"
#include "interpolation/scene_change_detect.h"
#include "hash/hash_types.h"
#include "hash/hash_database.h"
#include "hash/hash_library.h"
#include "gpu/gpu.h"
#include "camera/rgb_camera.h"
#include "capture/screen_capture.h"
#include "capture/window_manager.h"
#include "algo/felzenszwalb.h"
#include "io/stb_image.h"
#include "error.h"

namespace CV {

inline int cuda_device_count();
void set_num_threads(int num_threads = -1);

} // namespace CV
```

- [ ] **Step 2: 编译验证 + Commit**

```bash
git commit -m "refactor(CV): 顶层 cv.h 整合所有子模块"
```

---

## Task 12: 更新外部引用 + 删除旧目录

**Covers:** [S2, S3]

**Files:**
- Delete: `include/CV_frame/` 整个目录（确认无外部引用后）
- Modify: 所有引用 `CV_frame` 的 CMakeLists.txt 和源文件

**Interfaces:**
- 所有外部 include 从 `"CV_frame/xxx.h"` 改为 `"CV/xxx.h"`

- [ ] **Step 1: 全局搜索 CV_frame 引用**

```bash
rg "CV_frame" --include "*.h" --include "*.cpp" --include "*.hpp" --include "CMakeLists.txt"
```

- [ ] **Step 2: 批量替换**

所有 `#include "...CV_frame/..."` → `#include "CV/..."`

- [ ] **Step 3: 更新 CMakeLists.txt**

移除旧 `CV_frame` 目录引用，确保新 `CV` 目录正确链接。

- [ ] **Step 4: 删除旧目录**

```bash
rm -rf include/CV_frame src/CV_frame
```

- [ ] **Step 5: 全量编译验证**

```bash
cmake --build build
```

- [ ] **Step 6: Commit**

```bash
git add -A
git commit -m "refactor(CV): 删除旧 CV_frame 目录，全局引用迁移到 CV"
```

---

## Task 13: 测试重写

**Covers:** [S2, S3]

**Files:**
- Delete: `tests/cv/test_CV_frame.cpp`（占位桩）
- Delete: `tests/cv/test_image_hash.cpp`（旧命名）
- Delete: `tests/cv/test_cv_frame_gpu.cpp`（旧命名）
- Rewrite: `tests/cv/CMakeLists.txt`
- Create: `tests/cv/test_cv_scaling.cpp`
- Create: `tests/cv/test_cv_hash.cpp`
- Create: `tests/cv/test_cv_concepts.cpp`
- Create: `tests/cv/test_cv_camera.cpp`
- Create: `tests/cv/test_cv_interpolation.cpp`
- Create: `tests/cv/test_cv_capture.cpp`
- Create: `tests/cv/test_cv_algo.cpp`
- Create: `tests/cv/test_cv_io.cpp`

**CMake 风格约定：**
- 输出目录：`${CMAKE_BINARY_DIR}/tests/$<CONFIG>/cv`
- 简单测试用 `mylib_add_simple_test(TARGET_NAME DEPENDS...)`
- 需要额外链接的用 `mylib_add_executable(NAME ... SOURCES ... DEPENDS ...)`
- 依赖名不带 `mylib_` 前缀（函数自动拼接）
- CTest 注册：`add_test(NAME TARGET_NAME COMMAND TARGET_NAME)`

- [ ] **Step 1: 重写 CMakeLists.txt**

```cmake
# ==============================================================================
# CV 模块测试
# 可执行程序统一输出至 build/tests/<构建类型>/cv/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/cv
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/cv")

# --- 基础功能测试（依赖 CV 核心 + OpenCV） ---
if(OpenCV_FOUND)
    mylib_add_simple_test(test_cv_concepts     CV debug_test)
    mylib_add_simple_test(test_cv_scaling      CV debug_test)
    mylib_add_simple_test(test_cv_hash         CV debug_test)
    mylib_add_simple_test(test_cv_interpolation CV debug_test)
    mylib_add_simple_test(test_cv_algo         CV debug_test)
    mylib_add_simple_test(test_cv_io           CV debug_test)
    mylib_add_simple_test(test_cv_camera       CV debug_test)
else()
    mylib_add_simple_test(test_cv_concepts     message)
endif()

# --- 屏幕捕获测试（Windows + DXGI） ---
if(WIN32 AND OpenCV_FOUND)
    mylib_add_simple_test(test_cv_capture CV debug_test)
endif()

# --- GPU 加速测试（需要 RHI 后端） ---
if(OpenCV_FOUND AND OpenGL_FOUND AND glfw3_FOUND)
    mylib_add_executable(
        NAME test_cv_gpu
        SOURCES test_cv_gpu.cpp
        DEPENDS CV
    )
    target_link_libraries(test_cv_gpu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_gpu>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
        ${OpenCV_LIBS}
    )
    target_compile_definitions(test_cv_gpu PRIVATE
        CV_GPU_ENABLED
        CV_FRAME_GPU_COMPILATION
        USE_GLFW
    )
    add_test(NAME test_cv_gpu COMMAND test_cv_gpu)
else()
    mylib_add_simple_test(test_cv_gpu message)
endif()
```

- [ ] **Step 2: 创建 test_cv_concepts.cpp — concept 验证**

```cpp
// tests/cv/test_cv_concepts.cpp
#include "CV/concepts/image_concepts.h"
#include "CV/concepts/cv_mat_adapter.h"
#include "CV/concepts/gpu_image.h"
#include <opencv2/opencv.hpp>
#include "debug/test.hpp"

using namespace CV;

// 自定义测试容器，满足 ReadableImage
struct TestImage {
    using value_type = cv::Vec3b;
    std::vector<cv::Vec3b> data_;
    int rows_ = 0, cols_ = 0, ch_ = 3;

    TestImage(int r, int c) : rows_(r), cols_(c), data_(r * c) {}

    int rows() const { return rows_; }
    int cols() const { return cols_; }
    int channels() const { return ch_; }

    template<typename P>
    P at(int r, int c) const { return static_cast<P>(data_[r * cols_ + c]); }
};

TEST(concept_readable_image) {
    // cv::Mat 满足 ReadableImage
    cv::Mat mat = cv::Mat::zeros(10, 10, CV_8UC3);
    static_assert(ReadableImage<cv::Mat, cv::Vec3b>);

    // 自定义容器满足 ReadableImage
    TestImage img(10, 10);
    static_assert(ReadableImage<TestImage, cv::Vec3b>);

    // CvMatAdapter 满足 ReadableImage
    CvMatAdapter adapter(mat);
    static_assert(ReadableImage<CvMatAdapter, cv::Vec3b>);
}

TEST(concept_contiguous_image) {
    cv::Mat mat = cv::Mat::zeros(10, 10, CV_8UC3);
    static_assert(ContiguousImage<cv::Mat, cv::Vec3b>);
}
```

- [ ] **Step 3: 创建 test_cv_scaling.cpp — 缩放 API 测试**

```cpp
// tests/cv/test_cv_scaling.cpp
#include "CV/scaling/image_scaling.h"
#include "CV/scaling/lanczos.h"
#include "CV/scaling/cas_sharpen.h"
#include <opencv2/opencv.hpp>
#include "debug/test.hpp"

TEST(scaling_basic) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    cv::circle(src, cv::Point(50, 50), 30, cv::Scalar(255, 128, 0), -1);

    auto result = CV::scaling::scale(src, 200, 200);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().cols, 200);
    EXPECT_EQ(result.value().rows, 200);
}

TEST(scaling_empty_input) {
    cv::Mat empty;
    auto result = CV::scaling::scale(empty, 100, 100);
    EXPECT_FALSE(result.ok());
    EXPECT_EQ(result.error(), CV::cv_error::empty_input);
}

TEST(scaling_identity) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::scale(src, 100, 100);
    ASSERT_TRUE(result.ok());
    // 同尺寸应返回 clone
}

TEST(scaling_by_ratio) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::scale_by_ratio(src, 2.0f);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().cols, 200);
    EXPECT_EQ(result.value().rows, 200);
}

TEST(lanczos_basic) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::lanczos(src, 200, 200);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().cols, 200);
}

TEST(cas_sharpen_basic) {
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::cas_sharpen(src, 0.5f, 0.3f);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().cols, 100);
}

TEST(scaling_concept_api) {
    // 验证泛型层能接受 cv::Mat（最简单的 ReadableImage）
    cv::Mat src = cv::Mat::zeros(100, 100, CV_8UC3);
    auto result = CV::scaling::scale(src, 200, 200);
    ASSERT_TRUE(result.ok());
}
```

- [ ] **Step 4: 创建 test_cv_hash.cpp — 哈希测试（迁移旧 test_image_hash）**

从旧 `test_image_hash.cpp` 迁移，命名空间从 `CV::image_hash` 改为 `CV::hash`，类名改为 `HashDatabase`/`HashLibrary`。

- [ ] **Step 5: 创建 test_cv_interpolation.cpp — 插帧测试**

- [ ] **Step 6: 创建 test_cv_algo.cpp — Felzenszwalb 测试**

- [ ] **Step 7: 创建 test_cv_io.cpp — stb_image load/save 测试**

- [ ] **Step 8: 创建 test_cv_camera.cpp — 相机 API 编译验证**

- [ ] **Step 9: 创建 test_cv_capture.cpp — 屏幕捕获编译验证**（Windows only）

- [ ] **Step 10: 编译验证**

```bash
cmake --build build --target test_cv_concepts test_cv_scaling test_cv_hash
ctest -R test_cv_
```

- [ ] **Step 11: Commit**

```bash
git add tests/cv/
git commit -m "test(CV): 重写 CV 模块测试，按子模块拆分，对齐新命名和 API"
```

---

## 后续子任务（非本次主任务）

### Sub-task A: 截图现代化
- DXGI Desktop Duplication → Windows Graphics Capture (WGC) API
- Linux: X11 `XGetImage` / PipeWire
- 窗口捕获优化：原生窗口捕获替代全屏截图+裁切
- 平台抽象层统一接口

---

# 实现方提示词

> 以下内容可直接复制给实现 agent 使用。

```
你将执行 CV_frame 模块的全量重构计划。计划文件位于：
docs/compose/plans/2026-09-13-cv-frame-refactor.md

## 你的任务

按照计划文件中的 Task 1 → Task 13 顺序逐步执行。每个 Task 完成后必须：
1. 编译通过（cmake --build build --target mylib_CV）
2. 测试通过（ctest -R test_cv_）
3. git commit

## 关键约束（不可违反）

1. **命名规范**：
   - 类名 CamelCase：`ImageHash`、`GpuBackend`、`ScreenCapture`
   - 函数名 snake_case：`get_image()`、`compute_optical_flow()`
   - 成员变量 m_ 前缀：`m_buffer`、`m_is_initialized`
   - 命名空间：`CV` 顶层，子模块 `CV::scaling`、`CV::hash` 等

2. **错误处理**：
   - 公共 API 返回 `mylib::result<T, E>`
   - 错误码用 `CV::cv_error` 枚举（定义在 `include/CV/error.h`）
   - 内部保留 `print(MES::_log/_inf/_war/_err, "<CV_模块名> 消息")` 做日志
   - 不要用空值/bool 做错误传递

3. **双层 API**：
   - Mat 层：`result<cv::Mat, cv_error> scale(const cv::Mat&, ...)` — 声明在 .h，实现在 .cpp
   - Concept 泛型层：`result<Dst, cv_error> scale(const Src&, ...)` — template inline 在 .h
   - GPU 直通层：`result<GpuImage<Pixel>, cv_error> scale_gpu(...)` — 不经 Mat

4. **头源分离**：
   - 所有非 trivial 函数从 inline 改为 .h（声明）+ .cpp（实现）
   - 保留 inline 的例外：concept 定义、轻量纯函数（如 scene_change_detect、hamming_distance）

5. **内存安全**：
   - 消除裸 new/delete（camera.h 的 `cap = new VideoCapture` → `unique_ptr`）
   - screen_capture 的 COM/D3D11 资源用 RAII wrapper（`ComPtr<T>`）
   - stb_image 砍掉 Image_Manager 单例，改为简单函数

6. **CMake 风格**：
   - 测试输出到 `build/tests/$<CONFIG>/cv/`
   - 简单测试：`mylib_add_simple_test(target_name DEPENDS...)`
   - 复杂测试：`mylib_add_executable(NAME ... SOURCES ... DEPENDS ...)`
   - 依赖名不带 `mylib_` 前缀（函数自动拼接）
   - 测试用 `debug::test` 框架（EXPECT_*/ASSERT_* 宏）

7. **删除清单**：
   - `include/CV_frame/yolo/` 整个目录
   - `include/CV_frame/camera/camera.h`（旧实现）
   - `include/CV_frame/stb_image_frame/image.h`（替换为精简版）
   - 旧 `tests/cv/` 下所有测试文件（重写）

## 执行建议

- **先完成 T1-T2**（基础设施），确保编译通过
- **T3-T4**（scaling/interpolation）是最大工作量，逐文件迁移
- **T5-T7**（hash/gpu/camera）主要是重命名，风险低
- **T8**（screen_capture RAII）需要注意 COM 生命周期
- **T9-T10**（stb/algo）相对独立
- **T11-T12**（整合+清理）最后做
- **T13**（测试）每完成一个子模块就写对应测试，不要攒到最后

## 参考文件

- 旧模块头文件：`include/CV_frame/`
- 旧测试：`tests/cv/`
- 项目 CMake 辅助函数：`cmake/ModuleHelpers.cmake`
- 测试 CMake 模板：`tests/runtime/CMakeLists.txt`、`tests/rhi/CMakeLists.txt`
- debug::test 框架：`include/debug/test.hpp`
- result 类型：`include/result/result.hpp`
- 错误处理参考：`include/message/print.hpp`

## 完成标准

- [ ] 所有 Task 1-13 完成
- [ ] `cmake --build build` 全量编译零 error
- [ ] `ctest -R test_cv_` 全部 PASS
- [ ] 旧 `include/CV_frame/` 目录已删除
- [ ] 无裸 new/delete、无 COM 手动 Release
- [ ] 所有公共 API 返回 result<T, E>
```

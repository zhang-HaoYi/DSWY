# cv 聚合入口手册

> 模块文件：声明 `include/CV/cv.h`；实现 `src/CV/cv.cpp`
> 职责：CV 分支的聚合头文件，一次性引入常用子模块，并提供两个全局函数。
> 交叉链接：分支总览 [../README.md](./README.md)（本文件位于手册树根，写作 `README.md`）；错误码 [error.md](./error.md)。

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

`cv.h` 是"包含一次即可用大部分 CV 能力"的便捷入口，本身不实现算法：

| 关系 | 说明 |
|---|---|
| 聚合范围 | `concepts`、`scaling`、`interpolation`、`hash`（types/database/library）、`algo/felzenszwalb`、`io`、`plot`、`camera/rgb_camera`、`error` |
| **不**聚合 | `algo/orb.h`、`gpu/*`、`capture/*`、`camera/stereo_camera.h`、`hash/hash_algorithms.h`/`hash_utils.h`（后两者经 `hash_database`/`hash_library` 间接可得） |
| 自身实现 | 只有 `set_num_threads` 一个函数体在 `src/CV/cv.cpp`；`cuda_device_count` 内联在头里 |

设计要点（逐条可对源码验证）：

1. `cuda_device_count()` 是 `inline` 且函数体固定 `return 0;`——本分支未接入 CUDA，该值是占位而非探测结果。
2. `set_num_threads` 的声明不带默认值写进头文件之外：头中声明为 `void set_num_threads(int num_threads = -1);`，`src/CV/cv.cpp` 的定义 `void set_num_threads(int num_threads)` 重复默认实参会由编译器处理（定义处不再写默认值），默认值以头文件为准 = `-1`。
3. 实现文件只额外 include `<opencv2/core.hpp>`，因此它依赖 OpenCV 的 `cv::setNumThreads` / `cv::getNumberOfCPUs`。

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/cv.h"
```

内部一级引入（逐字来自 `cv.h`，顺序即书写顺序）：

```text
cv.h
├── concepts/image_concepts.h
├── scaling/image_scaling.h
├── interpolation/frame_interpolation.h
├── interpolation/scene_change_detect.h
├── hash/hash_types.h
├── hash/hash_database.h
├── hash/hash_library.h
├── algo/felzenszwalb.h
├── io/stb_image.h
├── plot/plot.h
├── camera/rgb_camera.h
└── error.h
```

平台头：无。标准库/OpenCV 依赖：`src/CV/cv.cpp` 需要 `<opencv2/core.hpp>`。链接目标：`mylib_CV`。

<a id="3"></a>
## 3. 类型定义

本头文件不定义类型，仅转发。命名空间为 `CV`（非嵌套子空间）。

<a id="4"></a>
## 4. API 参考

### 4.1 cuda_device_count

签名（逐字，`include/CV/cv.h`）：

```cpp
inline int cuda_device_count();
```

| 参数 | 类型 | 说明 |
|---|---|---|
| （无） | — | — |

返回：恒为 `0`。

处理流程（与实现一致）：

1. 直接 `return 0;`。

> ⚠️ 不要用本函数判断"是否有 GPU 加速可用"。CV 的 GPU 能力由 `CV::gpu::initialize()` 与 `CV::gpu::get_current_backend()` 决定（DX12/OpenGL，走 RHI，与 CUDA 无关），见 [gpu/gpu.md](./gpu/gpu.md)。

### 4.2 set_num_threads

签名（逐字）：

```cpp
// 声明（include/CV/cv.h）
void set_num_threads(int num_threads = -1);

// 定义（src/CV/cv.cpp）
void set_num_threads(int num_threads);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `num_threads` | `int` | `-1` | 期望的 OpenCV 内部并行线程数 |

处理流程（与实现一致）：

1. `num_threads <= 0` **或** `num_threads >= cv::getNumberOfCPUs()` → `cv::setNumThreads(cv::getNumberOfCPUs())`（取满 CPU 数）。
2. 否则（`0 < num_threads < CPU 数`）→ `cv::setNumThreads(num_threads)`。

无返回值、无错误码。

> 💡 传 `0` 或负数的语义是"用满 CPU"，而不是 OpenCV 惯用的"单线程自动判断"。要限制为 1 线程须显式传 `1`（前提 `getNumberOfCPUs() > 1`，否则会走满核分支）。

<a id="5"></a>
## 5. 行为详解

| 项 | 行为 |
|---|---|
| 作用域 | `cv::setNumThreads` 是进程级全局状态，影响后续所有 OpenCV 并行原语（`resize`、`cvtColor`、`calcOpticalFlowFarneback` 等），与 CV 模块自身调用顺序无关 |
| 调用时机 | 任意时刻可调用，重复调用以最后一次为准；建议程序启动早期统一设定 |
| 哈希并行 | `CV::hash::compute_all` 等用的是 `thread::get_pool()`，**不受**本函数影响 |
| `cuda_device_count` | 恒定 0，不参与任何后端选择逻辑 |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/cv.h"
#include <cstdio>

int main() {
    // ① 限制 OpenCV 内部并行度为 2（机器 CPU 数需 > 2 才生效）
    CV::set_num_threads(2);

    // ② CUDA 占位查询：当前实现恒为 0
    std::printf("cuda devices = %d\n", CV::cuda_device_count());   // 预期输出：cuda devices = 0

    // ③ cv.h 已可直接使用的能力（无需再 include）
    cv::Mat img = cv::Mat::zeros(256, 256, CV_8UC3);
    auto r = CV::scaling::scale(img, 512, 512);                    // scaling
    auto db = CV::hash::HashDatabase("t");                         // hash
    (void)db;
    std::printf("scale ok = %d\n", static_cast<int>(r.ok()));      // 预期输出：scale ok = 1
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**`#include "CV/cv.h"` 后为什么找不到 `CV::algo::OrbDetector`？**
`cv.h` 的聚合清单里没有 `algo/orb.h`（只有 `algo/felzenszwalb.h`）。ORB 需单独 `#include "CV/algo/orb.h"`，见 [algo/orb.md](./algo/orb.md)。

**为什么 `#include "CV/cv.h"` 后 `CV::gpu::upscale` 不存在？**
GPU 便捷入口独立成头：`#include "CV/gpu/gpu.h"`，见 [gpu/gpu.md](./gpu/gpu.md)。这样设计避免不使用 GPU 的编译单元被迫拉入 RHI 依赖。

**`set_num_threads(0)` 是不是单线程？**
不是。`num_threads <= 0` 走"取满 CPU 数"分支。单线程请传 `1`。

**`cuda_device_count()` 返回 0 说明没有显卡？**
不能这样推断。该函数是硬编码占位，与设备实际情况无关。

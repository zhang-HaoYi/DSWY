# image_concepts 模块手册

> 模块文件：`include/CV/concepts/image_concepts.h`（header-only，仅 concept 模板定义，无对应 `.cpp`）
> 职责：定义图像容器两层 concept —— `ReadableImage` 与 `ContiguousImage`（含辅助 concept `HasDataAccess`）。
> 交叉链接：[gpu_image.md](./gpu_image.md)、[cv_mat_adapter.md](./cv_mat_adapter.md)、[../scaling/image_scaling.md](../scaling/image_scaling.md)、[../interpolation/frame_interpolation.md](../interpolation/frame_interpolation.md)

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
| 职责边界 | 只声明"什么样的类型算一张可读图像 / 一张连续内存图像"，不含任何运行时逻辑 |
| 消费者 | `scaling::scale`/`scale_by_ratio` 模板层、`interpolation::interpolate`/`interpolate_adaptive` 模板层均以 `ReadableImage` 作约束；`ContiguousImage` 供 GPU 上传 / SIMD 场景使用 |
| 设计要点 1 | 统一为**函数调用语义**：`rows()`/`cols()`/`channels()`/`at<Pixel>(r,c)` 全是方法。`cv::Mat` 的 `rows`/`cols` 是成员变量却被 static_assert 判为满足（见 §5），自定义容器请实现方法 |
| 设计要点 2 | concept 带两个模板参数 `<T, Pixel>`，`at<>` 的像素类型由调用方显式给出 |
| 设计要点 3 | `HasDataAccess` 允许 `data` 成员或 `data()` 函数两种写法（`requires` 的 `||` 关系） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/concepts/image_concepts.h"   // 通常经 CV/cv.h 间接引入
```

依赖：`<concepts>`、`<cstddef>`；需要 C++20（concept 语法）。

<a id="3"></a>
## 3. 类型定义

### 3.1 `ReadableImage<T, Pixel>`

要求的表达式（逐字来自源码）：

| 表达式 | 返回约束 |
|---|---|
| `img.rows()` | `std::convertible_to<int>` |
| `img.cols()` | `std::convertible_to<int>` |
| `img.channels()` | `std::convertible_to<int>` |
| `img.template at<Pixel>(r, c)` | `std::convertible_to<Pixel>` |

其中 `r`、`c` 为 `int` 行/列下标。

### 3.2 `HasDataAccess<T, Pixel>`

| 表达式（二选一满足即可） | 返回约束 |
|---|---|
| `img.data`（成员变量） | `std::convertible_to<const Pixel*>` |
| `img.data()`（成员函数） | `std::convertible_to<const Pixel*>` |

### 3.3 `ContiguousImage<T, Pixel>`

| 组成 | 说明 |
|---|---|
| `ReadableImage<T, Pixel>` | 继承全部读取要求 |
| `HasDataAccess<T, Pixel>` | 可取连续像素指针 |
| `img.pitch()` | `std::convertible_to<size_t>` |
| `img.is_continuous()` | `std::convertible_to<bool>` |

<a id="4"></a>
## 4. API 参考

concept 不是可调用 API，用法是作为约束：

```cpp
template<CV::ReadableImage Src>            // 约束形式 A
void f(const Src& img);

template<typename Src> requires CV::ReadableImage<Src, typename Src::value_type>
auto g(const Src& src);                     // 约束形式 B（scaling 模板层用这种）
```

> ⚠️ 形式 B 要求容器自带 `value_type`（`scaling/image_scaling.h` 的 `image_to_mat` 读的是 `typename Src::value_type`）。只满足 concept 但没有 `value_type` 别名的类型，能过 `ReadableImage` 检查却在 `scale` 实例化时编译失败。`CV::GpuImage<Pixel>` 已提供 `using value_type = Pixel;`。

<a id="5"></a>
## 5. 行为详解

各类型对 concept 的满足情况（逐条核对接口 + 全仓库引用检索）：

| 类型 | `ReadableImage` | `ContiguousImage` | 核对依据 |
|---|---|---|---|
| `cv::Mat` | 未经验证 | 未经验证 | `concepts/cv_mat_adapter.h` 写有 `static_assert(ReadableImage<cv::Mat, ...>)` 与 `static_assert(ContiguousImage<cv::Mat, ...>)`，但该头在本仓库**没有任何编译单元 include**，static_assert 从未参与编译。标准 `cv::Mat` 无 `pitch()` / `is_continuous()`（OpenCV 提供的是 `isContinuous()`），`ContiguousImage<cv::Mat, ...>` 一旦被引用大概率编译失败 |
| `CV::GpuImage<Pixel>` | 接口齐备 | 接口齐备 | 类内提供 `rows()/cols()/channels()/at<P>()/data()/pitch()/is_continuous()`；其头文件末尾的 `static_assert` 被注释掉（原文注明"需要在包含 OpenCV 的上下文中进行"） |
| `CV::CvMatAdapter` | 接口齐备 | 接口齐备 | `cv_mat_adapter.h` 定义全套方法；仅 `ReadableImage` 有 static_assert（同样未参与编译） |

> ⚠️ 传 `cv::Mat` 时匹配的是**非模板重载**（`scaling/image_scaling.h` 顶部声明、`image_scaling.cpp` 实现；`interpolation` 同理），不走 concept 模板层。模板层真正面向自定义帧容器（如 `GpuImage`）：必须自带 `value_type` 别名并实现 `rows()/cols()/channels()/at<P>()`；要用 GPU/SIMD 路径再补 `data`/`pitch`/`is_continuous`。

> 💡 `concepts/cv_mat_adapter.h`、`concepts/gpu_image.h`、`concepts/rhi_allocator.h` 三个头在仓库内互相引用但**无外部使用者**（全库检索除自身外零命中），属预接入 RHI 零拷贝链路的待启用代码；首次引用时请先编译验证其中的 static_assert。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/concepts/image_concepts.h"
#include <opencv2/core.hpp>
#include <vector>
#include <type_traits>

// 自定义 8UC3 帧容器：std::vector 存储，满足两层 concept
struct RawFrame {
    using value_type = cv::Vec3b;
    int r_, c_, ch_;
    std::vector<cv::Vec3b> px;
    size_t pitch_ = 0;

    int rows() const { return r_; }
    int cols() const { return c_; }
    int channels() const { return ch_; }
    template<typename P> P at(int r, int c) const { return px[r * c_ + c]; }
    const cv::Vec3b* data() const { return px.data(); }
    size_t pitch() const { return pitch_; }
    bool is_continuous() const { return true; }
};

static_assert(CV::ReadableImage<RawFrame, cv::Vec3b>);
static_assert(CV::ContiguousImage<RawFrame, cv::Vec3b>);

int main() {
    // 满足 ReadableImage + value_type 即可直接进 scaling 模板层
    extern RawFrame f;
    auto r = CV::scaling::scale<RawFrame>(f, 1280, 720);   // 需 #include "CV/scaling/image_scaling.h"
    return r.ok() ? 0 : 1;
}
```

<a id="7"></a>
## 7. 常见问题

**我的类型有 `at()` 但没写模板参数，为什么不满足 `ReadableImage`？**
concept 要求的是 `img.template at<Pixel>(r, c)`，`at` 必须是成员模板。非模板的 `at(r,c)` 不满足。

**`data` 成员和 `data()` 函数能同时存在吗？**
`HasDataAccess` 用 `||` 组合两个 `requires`，任一满足即可；两者都存在不会导致 concept 歧义（表达式各自合法）。但 `ContiguousImage` 的其他要求（`pitch()`/`is_continuous()`）仍需自备。

**为什么 `channels()` 是必须的？OpenCV 之外很多图像只有单通道概念。**
concept 无默认实现，`channels()` 必须存在；单通道容器返回 `1` 即可。

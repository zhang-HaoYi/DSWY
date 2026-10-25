# cv_mat_adapter 模块手册

> 模块文件：`include/CV/concepts/cv_mat_adapter.h`（header-only struct + static_assert，无对应 `.cpp`）
> 职责：提供 `CvMatAdapter` 轻量包装，使 `cv::Mat` 以"函数调用语义"满足 `ReadableImage`/`ContiguousImage`；并用 static_assert 记录 `cv::Mat` 本身的 concept 符合性。
> 交叉链接：[image_concepts.md](./image_concepts.md)、[gpu_image.md](./gpu_image.md)、[../README.md](../README.md) §4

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
| 职责边界 | 纯适配层，无算法；`data()` 返回 `const uchar*`（注意是 `uchar`，不是模板像素类型） |
| 与相邻模块正交 | `image_concepts` 给约束、本头给 `cv::Mat` 的实现、`gpu_image` 给 RHI buffer 的实现 |
| 设计要点 1 | `struct` + 单个 `const cv::Mat& m` 引用成员，`explicit` 构造，零拷贝包装；生命周期由调用方保证 |
| 设计要点 2 | `pitch()` 取 `m.step[0]`（真实行字节步长，支持 ROI/非连续 Mat），`is_continuous()` 转 `m.isContinuous()` |
| 设计要点 3 | `channels()` 转 `m.channels()`（函数），`rows()/cols()` 转 `m.rows/m.cols`（成员变量） |
| 使用现状 | 本仓库无任何编译单元 include 本头（`grep -r` 除自身零命中），static_assert 从未参与编译 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/concepts/cv_mat_adapter.h"   // 需要 OpenCV 完整头
```

```text
cv_mat_adapter.h
├── <opencv2/opencv.hpp>
└── #include "image_concepts.h"  → include/CV/concepts/image_concepts.h
```

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct CvMatAdapter`

| 字段 | 类型 | 说明 |
|---|---|---|
| `m` | `const cv::Mat&` | 被包装的 Mat（引用，不持有所有权） |

成员接口：

| 成员 | 返回 | 实现 |
|---|---|---|
| `explicit CvMatAdapter(const cv::Mat& mat)` | — | 存引用 |
| `rows()` | `int` | `return m.rows;` |
| `cols()` | `int` | `return m.cols;` |
| `channels()` | `int` | `return m.channels();` |
| `template<typename P> at(int r, int c) const` | `P` | `return m.at<P>(r, c);` |
| `data()` | `const uchar*` | `return m.data;` |
| `pitch()` | `size_t` | `return m.step[0];` |
| `is_continuous()` | `bool` | `return m.isContinuous();` |

> ⚠️ 本 struct **没有** `value_type` 别名。直接把 `CvMatAdapter` 传给 `scaling::scale` 模板层会因 `typename Src::value_type` 不存在而编译失败。要用模板层请自备 `using value_type = ...;`，或直接走 `cv::Mat` 非模板重载。

### 3.2 头内 static_assert（逐条）

```cpp
static_assert(ReadableImage<cv::Mat, cv::Vec3b>);
static_assert(ReadableImage<cv::Mat, cv::Vec3f>);
static_assert(ReadableImage<cv::Mat, cv::Vec3i>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3b>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3f>);
static_assert(ContiguousImage<cv::Mat, cv::Vec3i>);
static_assert(ReadableImage<CvMatAdapter, cv::Vec3b>);
```

> ⚠️ 7 条断言中有 6 条针对 `cv::Mat`。`ContiguousImage` 要求 `pitch()` 与 `is_continuous()`，而标准 `cv::Mat` 只有 `step`（成员数组）与 `isContinuous()`（驼峰）——这 3 条 `ContiguousImage<cv::Mat, ...>` 在标准 OpenCV 下无法成立。由于本头无人 include，矛盾未被暴露。若你要启用本头，预期需要按项目实际修改断言清单或补 cv::Mat 扩展；**手册不做超出源码的猜测性结论**。

<a id="4"></a>
## 4. API 参考

无函数返回错误码；全部为 inline 访问器。使用约束见 §3 表与 §5。

<a id="5"></a>
## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 传入 ROI Mat（`img(rect)`） | `rows()/cols()` 为 ROI 尺寸，`at<P>(r,c)` 走 `m.at`（自动带 step/offset），`data()` 返回 ROI 首字节，`pitch()` 为 `step[0]`（整图行步长，不等于 ROI 宽×elemSize） |
| 传入非连续 Mat | `is_continuous()` 返回 false；`data()` 只有首行有效的风险由调用方判断 |
| 传入空 Mat | `rows()/cols()` 返回 0；`at<P>()` 触发 OpenCV 断言异常（本适配层不做空判定） |
| 引用悬垂 | 本 struct 不持有 Mat，包装对象活得比 Mat 久即 UB |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/concepts/cv_mat_adapter.h"
#include <cstdio>

int main() {
    cv::Mat img(480, 640, CV_8UC3, cv::Scalar(10, 20, 30));
    CV::CvMatAdapter a(img);                    // 零拷贝包装

    std::printf("%dx%dx%d pitch=%zu continuous=%d\n",
                a.rows(), a.cols(), a.channels(),  // 预期输出：
                a.pitch(), static_cast<int>(a.is_continuous()));
                                              //   480x640x3 pitch=1920 continuous=1

    cv::Vec3b p = a.at<cv::Vec3b>(10, 20);
    std::printf("bgr=(%d,%d,%d)\n", p[0], p[1], p[2]);   // 预期输出：bgr=(10,20,30)

    cv::Mat roi = img(cv::Rect(100, 100, 64, 48));
    CV::CvMatAdapter r(roi);
    std::printf("roi pitch=%zu continuous=%d\n",
                r.pitch(), static_cast<int>(r.is_continuous()));  // pitch 仍为整图步长 1920
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**`CvMatAdapter` 与直接传 `cv::Mat` 给 `scale` 有什么区别？**
直接传 `cv::Mat` 命中 `image_scaling.h` 的非模板重载（`src/CV/scaling/image_scaling.cpp` 实现，带空输入日志）。`CvMatAdapter` 是为了在泛型代码里统一"函数调用语义"接口用的，且它缺 `value_type`，不能进模板层。

**`data()` 为什么是 `const uchar*` 而不是 `const P*`？**
逐字实现如此（`return m.data;`）。`HasDataAccess<T, Pixel>` 要求可 `convertible_to<const Pixel*>`，`uchar*` 到 `cv::Vec3b*` 不满足隐式转换，因此 `ContiguousImage<CvMatAdapter, cv::Vec3b>` 实际并不成立（头中只断言了 `ReadableImage`）。用单通道 `uchar` 场景时才有意义。

**能改这个头把 static_assert 修好吗？**
这是未被使用的预接入代码，修改前先确认没有并行工作在此文件；改动后须实际编译一次再落库。

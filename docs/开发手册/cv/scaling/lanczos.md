# lanczos 模块手册

> 模块文件：声明 `include/CV/scaling/lanczos.h`；实现 `src/CV/scaling/lanczos.cpp`
> 职责：Lanczos 核函数（inline）、Lanczos 上采样、亮度保持。
> 交叉链接：[scaling_config.md](./scaling_config.md)、[image_scaling.md](./image_scaling.md)、[cas_sharpen.md](./cas_sharpen.md)、[../gpu/shaders/lanczos_upscale_shader.md](../gpu/shaders/lanczos_upscale_shader.md)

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
| 职责边界 | 只做上采样与亮度补偿，不做锐化；下采样请用 `downscale`（INTER_AREA） |
| 与相邻模块正交 | `cas_sharpen` 负责锐化、`image_scaling` 负责组合调度；本模块的 `lanczos()` 内部已自带一次 `preserve_luminance` |
| 设计要点 1 | 手写实现，逐目标像素采样 `2*window × 2*window` 邻域，不用 `cv::resize`。单线程 CPU，开销随面积与 window 平方增长 |
| 设计要点 2 | 采样坐标用像素中心对齐：`src_x = (dst_x + 0.5) * x_ratio - 0.5`，与着色器版语义一致 |
| 设计要点 3 | 邻域越界靠 clamp 到 `[0, size-1]` 处理（边缘复制），不是补零 |
| 设计要点 4 | 权重归一化有两档：`|total_weight| > 0.01` 用代数和归一，否则用绝对值和归一（抑制 Lanczos 负瓣导致的权重抵消） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/scaling/lanczos.h"
```

```text
lanczos.h
├── <cmath>（+ #define _USE_MATH_DEFINES / M_PI 兜底宏）
├── <opencv2/opencv.hpp>
├── #include "mylib/result.hpp"   → include/mylib/result.hpp
└── #include "CV/error.h"         → include/CV/error.h
```

实现文件额外依赖 `message/print.hpp`（空输入时打 `_err` 日志）。链接目标：`mylib_CV`。

<a id="3"></a>
## 3. 类型定义

无类型定义。命名空间 `CV::scaling`。

<a id="4"></a>
## 4. API 参考

### 4.1 `lanczos_kernel`

签名（逐字，header-only inline）：

```cpp
inline float lanczos_kernel(float x, int window);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `x` | `float` | 归一化距离（以像素为单位的目标-源偏移） |
| `window` | `int` | Lanczos 核的 a 值 |

返回：核值。处理流程（与实现一致）：

1. `x == 0.0f` → 返回 `1.0f`。
2. `|x| >= window` → 返回 `0.0f`。
3. 否则返回 `window * sin(πx) * sin(πx/window) / (πx * πx)`。

> ⚠️ `window <= 0` 时第 2 步恒成立（返回 0）或除零，结果不可用。

### 4.2 `lanczos`

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> lanczos(
    const cv::Mat& src, int dst_width, int dst_height, int window = 3);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `src` | `const cv::Mat&` | — | 输入图；实现覆盖 `channels()==3` 与 `channels()==1` 两条分支 |
| `dst_width` | `int` | — | 目标宽 |
| `dst_height` | `int` | — | 目标高 |
| `window` | `int` | `3` | 核窗口（每轴采样 `2*window` 邻域） |

成功：`cv::Mat`，尺寸 `dst_height × dst_width`，`type()` 与 `src` 相同（3 通道分支输出 `CV_8UC3`，单通道分支输出 `CV_8UC1`），且已经过 `preserve_luminance`。

失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `src.empty()` | `empty_input` | `print(MES::_err, "<CV_Scaling> lanczos: 输入图像为空！")` |
| `dst_width <= 0` 或 `dst_height <= 0` | **不报错**：`cv::Mat result(dst_height, dst_width, ...)` 尺寸为 0，随后 `preserve_luminance(src, 空 dst)` 返回 `empty_input` | 无（间接） |
| `src.channels()` 为 2 或 >3 | 输出全 0（既不进 3 通道分支也不进 1 通道分支），再经亮度保持（`dst` 均值 0 → 不调整，返回 clone） | 无 |
| `preserve_luminance` 失败 | 原样透传其错误 | 无 |

处理流程（与实现一致，逐条对应源码分支）：

1. `src.empty()` → 失败 `empty_input`。
2. `src_width == dst_width && src_height == dst_height` → 返回 `src.clone()`（**不**经过亮度保持）。
3. 建 `cv::Mat result(dst_height, dst_width, src.type())`；计算 `x_ratio = src_width/dst_width`、`y_ratio = src_height/dst_height`。
4. 按通道数分派：
   - 3 通道：对每个目标像素算 `src_x/src_y`，`x_start = floor(src_x) - window + 1`（y 同理），遍历 `ky, kx ∈ [0, 2*window)` 累加 `sum`（Vec3f）、`total_weight`、`total_weight_abs`；采样坐标 raw 值先算核权再 clamp 到合法索引。
   - 1 通道：同构逻辑，像素类型 `uchar`。
   - 其他通道数：跳过所有分支（result 保持初始未初始化状态，见上表）。
5. 每像素归一化：`total_weight_abs > 0` 时按 `|total_weight| > 0.01` 二选一取分母；结果逐通道 clamp 到 `[0, 255]` 后 `std::round` 写回。
6. `total_weight_abs == 0` 时退化为最近邻（`int(src_x)` clamp 后直采）。
7. 调 `preserve_luminance(src, result)`，失败透传，成功返回其值。

### 4.3 `preserve_luminance`

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> preserve_luminance(
    const cv::Mat& src, const cv::Mat& dst);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `src` | `const cv::Mat&` | 参考图（取其平均亮度） |
| `dst` | `const cv::Mat&` | 待调整图（返回值与它同尺寸） |

成功：`cv::Mat`，`CV_8U` 深度（走亮度调整分支时经 `CV_32F` 中转再转回 8U；不调整分支返回 `dst.clone()`）。

失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `src.empty() \|\| dst.empty()` | `empty_input` | 无 |

处理流程（与实现一致）：

1. 空输入判定 → 失败。
2. `cv::mean` 分别取两图各通道均值；按 `0.299*R + 0.587*G + 0.114*B` 计算 luma。索引写死 `mean[2]`=R、`mean[1]`=G、`mean[0]`=B（BGR 约定）。
3. 两个 luma 都 `> 0` 时算 `ratio = src_luma / dst_luma`。
4. `ratio` 超出 `[0.97, 1.03]` 才调整：先夹取到 `[0.8, 1.2]`，再 `dst → CV_32F → *ratio → CV_8U` 返回。
5. 其余情况（含任一 luma 为 0、ratio 在 ±3% 内）返回 `dst.clone()`。

> ⚠️ 单通道图也会走 `mean[2]`、`mean[1]`。`cv::mean` 对单通道 Mat 返回的 Scalar 只有 `[0]` 有效，`[1]`/`[2]` 是 0，故 luma 实为 `0.114 * mean[0]`，缩放后仍等价于按灰度均值调整，但系数只有 0.114。比值不受系数影响（分子分母同一式子），行为正确；只是别把这里的 luma 当作标准亮度理解。

> ⚠️ 纯黑图（luma=0）不调整。`lanczos` 内部已调用一次 `preserve_luminance`，`scale` 在 Lanczos 之后又调一次，两次叠加。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 下采样 | 支持（`x_ratio > 1`），但没有低通预处理，会明显混叠。下采样请走 `downscale` |
| 精度 | 全程 float32 累加 + `std::round`，无 SIMD 优化；4K→8K 单帧为秒级 |
| 非连续输入 | 直接 `src.at<>()`，正确性不受影响，性能略降 |
| 通道数支持 | 1 与 3；2 / 4 通道走不到任何分支（4 通道输出未初始化数据） |
| 与 GPU 版的差异 | GPU 版（`../gpu/shaders/lanczos_upscale_shader.md`）走 RGBA8 纹理，支持任意输入通道（先 `convert_to_rgba`），核函数一致但归一化条件用 `\|total_weight\| > 0`，且完全越界时回退 clamp 最近采样 |
| 双重亮度保持 | `lanczos()` 内部一次、`scaling::scale()` 末尾再一次；两次都基于原 `src` 的 luma，第二次通常落在 ±3% 内不触发调整 |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/scaling/lanczos.h"
#include <cstdio>

int main() {
    cv::Mat gray(480, 640, CV_8UC1, cv::Scalar(128));
    auto rg = CV::scaling::lanczos(gray, 1280, 960);          // 单通道放大
    std::printf("gray %dx%d type=%d ok=%d\n",                // 预期输出：
                rg.value().cols, rg.value().rows,             //   gray 1280x960 type=0 ok=1
                rg.value().type(), static_cast<int>(rg.ok()));

    cv::Mat bgr = cv::Mat::zeros(540, 960, CV_8UC3);
    auto rc = CV::scaling::lanczos(bgr, 1920, 1080, 2);       // window=2 更快
    std::printf("bgr ok=%d\n", static_cast<int>(rc.ok()));    // 预期输出：bgr ok=1

    cv::Mat empty;
    auto bad = CV::scaling::lanczos(empty, 100, 100);
    if (!bad.ok()) std::printf("%s\n", CV::cv_error_message(bad.error()));  // 空输入
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**为什么 4 通道 BGRA 放大后结果全是随机值？**
`lanczos` 只实现了 3 通道与 1 通道分支，其他通道数不进任何循环，`result` 未写入。BGRA 请先 `cvtColor` 转 BGR 或用 `cv::Mat` 的通道分离分别放大。

**`lanczos(src, src.cols, src.rows)` 会亮度漂移吗？**
不会，同尺寸分支直接 `clone()` 返回，亮度保持被跳过。

**为什么放大后整体偏暗/偏亮被自动纠正了？**
`preserve_luminance` 在对 `src` 与 `dst` 的 luma 差异超过 ±3% 时按比值（夹取 0.8..1.2）整体缩放。要关掉这个行为，只能用 `cv::resize` 自行放大，或在 `scale` 里传 `use_lanczos=false`（`INTER_CUBIC` 分支后仍然会调用 `preserve_luminance`，因此也无法跳过）。

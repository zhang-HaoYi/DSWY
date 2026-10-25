# image_scaling 模块手册

> 模块文件：声明 `include/CV/scaling/image_scaling.h`（Mat 层声明 + 模板层全实现）；实现 `src/CV/scaling/image_scaling.cpp`（Mat 层三个函数）
> 职责：缩放调度层。把 `lanczos`/`resize(INTER_CUBIC)`/`cas_sharpen`/`preserve_luminance` 组合成 `scale`、`scale_by_ratio`、`downscale` 三个入口，并提供 concept 泛型重载。
> 交叉链接：[scaling_config.md](./scaling_config.md)、[lanczos.md](./lanczos.md)、[cas_sharpen.md](./cas_sharpen.md)、[../concepts/image_concepts.md](../concepts/image_concepts.md)、[../gpu/gpu.md](../gpu/gpu.md)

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
| 职责边界 | 组合调度；不含插值核实现 |
| 双层 API | 同一函数名两组实现：`cv::Mat` 非模板版（在 `.cpp`）与 `ReadableImage` 模板版（在 `.h` 内联） |
| 设计要点 1 | 放大走 Lanczos 或 INTER_CUBIC，缩小不走本模块的 Lanczos（有独立的 `downscale` 用 INTER_AREA） |
| 设计要点 2 | 所有成功路径末端统一过 `preserve_luminance`（除"同尺寸 + 无锐化"分支） |
| 设计要点 3 | 模板版与 Mat 版逻辑等价但有细微差异：模板版同尺寸分支在"有锐化"时只跑 CAS；Mat 版同尺寸分支同样只跑 CAS。两者在 `lanczos` 失败时的错误传递方式一致（透传 error） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/scaling/image_scaling.h"    // "CV/cv.h" 已含
```

```text
image_scaling.h
├── <opencv2/opencv.hpp> / <cmath> / <type_traits>
├── #include "mylib/result.hpp"
├── #include "CV/error.h"
├── #include "CV/scaling/scaling_config.h"
├── #include "CV/scaling/lanczos.h"
├── #include "CV/scaling/cas_sharpen.h"
└── #include "CV/concepts/image_concepts.h"
```

实现文件（`.cpp`）额外依赖 `message/print.hpp`。

<a id="3"></a>
## 3. 类型定义

无新类型。`CV::scaling::config` 见 [scaling_config.md](./scaling_config.md)。

<a id="4"></a>
## 4. API 参考

按"Mat 层 → 模板层"分组。

### 4.1 `scale`（Mat 层）

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> scale(
    const cv::Mat& src,
    int dst_width,
    int dst_height,
    const config& cfg = config());
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `src` | `const cv::Mat&` | — | 输入（推荐 8UC1/8UC3） |
| `dst_width` | `int` | — | 目标宽，必须 > 0 |
| `dst_height` | `int` | — | 目标高，必须 > 0 |
| `cfg` | `const config&` | `config()` | 见 §5 分支矩阵 |

成功：`cv::Mat`，尺寸 `dst_height × dst_width`。
失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `src.empty()` | `empty_input` | `_err`："scale: 输入图像为空！" |
| `dst_width<=0 \|\| dst_height<=0` | `invalid_param` | `_err`："scale: 目标尺寸无效！" |
| `lanczos` 失败 | 透传其错误码 | 透传（`lanczos` 内部日志） |
| `cv::resize`（CUBIC 分支） | 无失败通道 | `_log`："使用双三次插值" |
| `cas_sharpen` 失败 | 透传 | 无 |
| `preserve_luminance` 失败 | 透传 | 无 |

处理流程（与实现一致）：

1. 空输入 / 尺寸非法判定。
2. `src.cols == dst_width && src.rows == dst_height`：`cfg.sharpness > 0 || cfg.contrast > 0` → 返回 `cas_sharpen(src, ...)`；否则返回 `src.clone()`。
3. `cfg.use_lanczos` → `lanczos(src, dst_width, dst_height, cfg.lanczos_window)`（失败透传），打 `_log` "使用 Lanczos 上采样算法"；否则 `cv::resize(..., INTER_CUBIC)` 并打 `_log` "使用双三次插值"。
4. `cfg.use_cas && (sharpness > 0 || contrast > 0)` → `cas_sharpen(result_mat, ...)` 替换结果，打 `_log` 带参数值。
5. `preserve_luminance(src, result_mat)`，失败透传，成功返回其值。

### 4.2 `scale_by_ratio`（Mat 层）

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> scale_by_ratio(
    const cv::Mat& src, float scale_ratio, const config& cfg = config());
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `scale_ratio` | `float` | — | 必须 `> 0`；`< 1` 也可用（但缩小建议用 `downscale`） |

失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `src.empty()` | `empty_input` | `_err` |
| `scale_ratio <= 0` | `invalid_param` | `_err`："缩放比例必须大于 0！" |
| `scale_ratio` 极小导致目标尺寸为 0 | 由 `scale` 判定为 `invalid_param` | `_err`："目标尺寸无效！" |

流程：`dst = round(src.size * scale_ratio)` → 转调 `scale`。

### 4.3 `downscale`

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> downscale(const cv::Mat& src, float scale);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `scale` | `float` | 必须落在开区间 `(0, 1)`；`>= 1` 视为非法 |

失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `src.empty()` | `empty_input` | `_err` |
| `scale <= 0.0f \|\| scale >= 1.0f` | `invalid_param` | `_err`："缩放比例必须在 (0, 1) 范围内！" |
| `preserve_luminance` 失败 | 透传 | 无 |

处理流程：

1. 两项输入校验。
2. `dst = round(src.size * scale)`，`cv::resize(..., INTER_AREA)`。
3. `preserve_luminance(src, result)`，透传结果。

> ⚠️ `downscale` 没有 `config` 参数：不支持锐化叠加，`scale_ratio == 1.0` 会被拒绝（`>= 1` 判非法），要原尺寸 clone 请用 `scale(src, src.cols, src.rows)`。

### 4.4 `image_to_mat` / `mat_to_image`（模板辅助，inline）

```cpp
template<ReadableImage Src> inline cv::Mat image_to_mat(const Src& src);
template<typename Dst>      inline Dst  mat_to_image(const cv::Mat& mat);
```

| 函数 | 行为 |
|---|---|
| `image_to_mat` | 新建 `CV_8UC(src.channels())` 的 Mat，逐像素 `at<>()` 拷贝；分支依据 `Src::value_type` 是 `cv::Vec3b` / `cv::Vec3f` / 其他（其他按 `Vec3b` 处理） |
| `mat_to_image<Dst>` | `Dst` 是 `cv::Mat` 时返回 `mat.clone()`；否则返回 `Dst(mat)`（要求 `Dst` 有接受 `cv::Mat` 的构造） |

> ⚠️ `image_to_mat` 新建的 Mat 类型是 `CV_8UC(channels)`，而 `Src::value_type` 可能是 `cv::Vec3f`。此时 `mat.at<cv::Vec3b>(r,c)` 与源写入的 8U 存储类型不一致，实际写入的是 `CV_8UC3` 的 `Vec3b` 通道（`if constexpr` 分支按 `Vec3f` 走 `mat.at<cv::Vec3f>`，而 Mat 是 8UC3，`at<Vec3f>` 越界访问）。结论：`Src::value_type` 必须与 `CV_8UC(channels)` 元素大小匹配（即 `cv::Vec3b` 或 `uchar`）。

### 4.5 `scale` / `scale_by_ratio`（模板层）

签名（逐字，`image_scaling.h`）：

```cpp
template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
mylib::result<Dst, cv_error> scale(
    const Src& src, int dst_width, int dst_height,
    const config& cfg = config());

template<typename Src, typename Dst = cv::Mat>
    requires ReadableImage<Src, typename Src::value_type>
mylib::result<Dst, cv_error> scale_by_ratio(
    const Src& src, float scale_ratio,
    const config& cfg = config());
```

模板参数：

| 参数 | 默认 | 约束 |
|---|---|---|
| `Src` | — | `ReadableImage<Src, Src::value_type>` |
| `Dst` | `cv::Mat` | `cv::Mat`（走 clone）或可 `Dst(cv::Mat)` 构造的容器 |

与 Mat 层的差异（逐条对照实现）：

| 点 | Mat 层 | 模板层 |
|---|---|---|
| 空输入判定 | `src.empty()` | `src.rows() == 0 \|\| src.cols() == 0` |
| 同尺寸 + 无锐化 | `src.clone()` | `mat_to_image<Dst>(mat_src)`（内含 clone） |
| 同尺寸 + 有锐化 | `cas_sharpen(src, ...)`（失败透传，返回 Dst 转换前的类型） | 先 `cas_sharpen` 再 `mat_to_image<Dst>` |
| Lanczos 失败 | `return lr;`（同类型透传） | `failure(lr.error())`（**丢失 `message()` 文本**） |
| 日志 | 有（`_err`/`_log`） | 无 |
| `scale_by_ratio` 目标尺寸 | `round(src.cols * ratio)` | `round(src.cols() * ratio)` |

> ⚠️ 模板层的失败路径只携带错误码、不携带原始 `message()`（`cv_error::...::failure(lr.error())` 未传第二参数）。需要详细错误文本时优先用 Mat 层。

<a id="5"></a>
## 5. 行为详解

分支矩阵（`scale`，两层同构）：

| 条件 | 插值 | CAS | 亮度保持 | 返回 |
|---|---|---|---|---|
| `src.empty()` / rows/cols 为 0 | — | — | — | `empty_input` |
| `dst_width<=0` 或 `dst_height<=0` | — | — | — | `invalid_param` |
| 同尺寸 + `sharpness<=0 && contrast<=0` | 跳过 | 跳过 | 跳过 | clone |
| 同尺寸 + 任一 `>0` | 跳过 | 执行 | 跳过 | CAS 结果 |
| 异尺寸 + `use_lanczos=true` | `lanczos(window)` | 视 `use_cas` | 执行 | 最终结果 |
| 异尺寸 + `use_lanczos=false` | `INTER_CUBIC` | 视 `use_cas` | 执行 | 最终结果 |

| 主题 | 行为 |
|---|---|
| 缩小走 `scale` | 允许（`dst` 小于 `src`），但会调用手写 Lanczos（无低通预处理，混叠明显）。建议缩小用 `downscale` |
| 通道支持 | Mat 层：1 / 3 通道效果正确；2 / 4 通道时 Lanczos 分支不覆盖（`INTER_CUBIC` 分支可正常处理任意通道，但亮度保持的 luma 权重按 BGR 写死） |
| 非连续输入 | Lanczos 用 `.at<>()`，正确；`cv::resize` 要求连续或 ROI，OpenCV 内部会处理 |
| 重复调用 | 无状态，全部参数显式传入 |
| 与 GPU 的衔接 | `gpu::upscale` 在 GPU 返回空时回退 `CV::scaling::scale(input, ...).value_or(cv::Mat())`，即 `cfg.use_lanczos` 与 `cfg.lanczos_window` 会一并生效 |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/scaling/image_scaling.h"
#include <cstdio>

int main() {
    cv::Mat src(540, 960, CV_8UC3, cv::Scalar(60, 120, 200));

    // ① 典型：Lanczos3 放大到 1080p，带轻锐化
    CV::scaling::config cfg;
    cfg.sharpness = 0.4f;
    auto up = CV::scaling::scale(src, 1920, 1080, cfg);
    std::printf("up ok=%d %dx%d\n", static_cast<int>(up.ok()),
                up.value().cols, up.value().rows);     // 预期输出：up ok=1 1920x1080

    // ② 缩小：必须用 downscale（INTER_AREA），scale 的 ratio>=1 限制不适用
    auto dn = CV::scaling::downscale(src, 0.5f);
    std::printf("dn ok=%d %dx%d\n", static_cast<int>(dn.ok()),
                dn.value().cols, dn.value().rows);     // 预期输出：dn ok=1 480x270

    // ③ downscale 传 1.0 会被拒
    auto bad = CV::scaling::downscale(src, 1.0f);
    if (!bad.ok()) std::printf("%s\n", CV::cv_error_message(bad.error()));  // 无效参数

    // ④ 按比例放大 2x
    auto r2 = CV::scaling::scale_by_ratio(src, 2.0f);
    std::printf("r2 %dx%d\n", r2.value().cols, r2.value().rows);  // 预期输出：r2 1920x1080

    // ⑤ 错误处理范式
    auto r5 = CV::scaling::scale(cv::Mat(), 100, 100);
    switch (r5.error()) {
        case CV::cv_error::empty_input:
            std::puts("empty");   break;   // 预期走到这里
        case CV::cv_error::invalid_param:
            std::puts("param");   break;
        default: break;
    }
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**`scale(src, src.cols, src.rows, cfg)` 传 `cfg.sharpness=0` 是 no-op 吗？**
是，返回 clone，不跑 Lanczos，也不做亮度保持。

**为什么模板层调用 `scale` 编译报 `incomplete type` 或 `value_type` 不存在？**
`Src` 必须有 `using value_type = ...;`，且 `ReadableImage<Src, Src::value_type>` 要成立。`cv::Mat` 没有 `value_type`，所以 `cv::Mat` 命中的是 Mat 层非模板重载；给自定义容器补上别名即可（`GpuImage` 已自带）。

**`downscale` 之后想再锐化怎么办？**
`downscale` 不接受 `config`。做法是 `downscale` 后再 `cas_sharpen`，或用 `scale(src, w, h, cfg)`（需接受走 Lanczos 而非 INTER_AREA）。

**Lanczos 太慢，想快但接受质量下降？**
`cfg.use_lanczos = false` 走 `cv::resize(INTER_CUBIC)`（OpenCV 内部有 SIMD 优化）；或者用 GPU 路径 `CV::gpu::upscale`。

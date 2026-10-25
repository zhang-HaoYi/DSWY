# frame_interpolation 模块手册

> 模块文件：声明 `include/CV/interpolation/frame_interpolation.h`（Mat 层六个函数声明 + 模板层两个函数与一个转换辅助全内联）；实现 `src/CV/interpolation/frame_interpolation.cpp`（Mat 层六个函数）
> 职责：CPU 侧光流法帧插值。Farneback 光流 → 运动补偿 warp → 加权 blend，含单向/双向分支与快速运动回退。
> 交叉链接：[interpolation_config.md](./interpolation_config.md)、[scene_change_detect.md](./scene_change_detect.md)、[../gpu/gpu.md](../gpu/gpu.md)（GPU 路径与回退方向）、[../concepts/image_concepts.md](../concepts/image_concepts.md)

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
| 职责边界 | 只做相邻两帧之间的中间帧生成；不做多帧时序融合、不做 GOP 缓存 |
| 双层 API | Mat 层（`.cpp` 实现，含日志）+ 模板层（`.h` 内联，含场景切换门控） |
| 设计要点 1 | 光流用 `cv::calcOpticalFlowFarneback(..., OPTFLOW_FARNEBACK_GAUSSIAN)`，前向流（prev→curr） |
| 设计要点 2 | warp 采样方向为 `coord - ratio*flow`：`generate_intermediate` 调 `motion_compensate` 时传**负** `time_ratio`（源码注释标为 R12 符号修复）；`motion_compensate` 自身语义仍是 `+flow*ratio` |
| 设计要点 3 | 快速运动区域自适应降级：光流幅值 >15 的像素占比 >80% 时整体退回线性混合 |
| 设计要点 4 | 慢速区域按 20% 光流权重 + 80% 线性权重混合，快速区域按 90% 线性 + 10% 光流（源码 `fast_weight = mask*0.90 + (1-mask)*0.20`，`slow_weight = 1 - fast_weight`，最终 `linear*fast_weight + optical*slow_weight`） |

> 💡 设计要点 4 的读法：`mask=255→1` 的像素 `fast_weight=0.90`，即**快速运动区取 90% 线性 + 10% 光流**；静止区 `fast_weight=0.20`，即取 20% 线性 + 80% 光流。这与"光流在慢速区更可靠"的直觉一致，但变量名容易误读，请以上式为准。

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/interpolation/frame_interpolation.h"   // "CV/cv.h" 已含
```

```text
frame_interpolation.h
├── <opencv2/opencv.hpp> / <vector> / <utility> / <cmath> / <type_traits>
├── #include "../../message/print.hpp"
├── #include "../../mylib/result.hpp"
├── #include "../error.h"
├── #include "../concepts/image_concepts.h"
├── #include "interpolation_config.h"
└── #include "scene_change_detect.h"
```

命名空间 `CV::interpolation`。链接目标 `mylib_CV`。

<a id="3"></a>
## 3. 类型定义

本头不定义类型；参数结构见 [interpolation_config.md](./interpolation_config.md)。

<a id="4"></a>
## 4. API 参考

### 4.1 `compute_optical_flow`（Mat 层）

```cpp
mylib::result<bool, cv_error> compute_optical_flow(
    const cv::Mat& prev_frame,
    const cv::Mat& curr_frame,
    cv::Mat& flow,
    const config& cfg = config());
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `prev_frame` / `curr_frame` | `const cv::Mat&` | — | 相邻两帧，尺寸须一致 |
| `flow` | `cv::Mat&`（出参） | — | 输出光流 `CV_32FC2`，由 `calcOpticalFlowFarneback` 分配 |
| `cfg` | `const config&` | `config()` | 仅消费 `pyr_scale`/`levels`/`winsize`/`iterations`/`poly_n`/`poly_sigma` |

成功：`true`。

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| 任一帧 `empty()` | `empty_input`（msg "输入帧为空"） | `_err` |
| 两帧 `size()` 不同 | `invalid_param`（msg "输入帧尺寸不匹配"） | `_err` |
| OpenCV 内部异常（如深度非 8U/32F） | 不返回错误码，异常向上抛出 | 无 |

流程（与实现一致）：

1. 两项输入校验。
2. `channels()==3` → `cvtColor(BGR2GRAY)`；否则 `clone()` 当灰度用（注意：1 通道走 clone，2/4 通道走 clone 后 Farneback 会拒绝）。
3. `cv::calcOpticalFlowFarneback(prev, curr, flow, cfg.pyr_scale, cfg.levels, cfg.winsize, cfg.iterations, cfg.poly_n, cfg.poly_sigma, cv::OPTFLOW_FARNEBACK_GAUSSIAN)`。
4. 返回 `success(true)`。

### 4.2 `motion_compensate`（Mat 层）

```cpp
mylib::result<cv::Mat, cv_error> motion_compensate(
    const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `frame` | `const cv::Mat&` | 待变形帧 |
| `flow` | `const cv::Mat&` | `CV_32FC2`，尺寸须与 `frame` 一致 |
| `time_ratio` | `float` | 时间比例；插帧调用方传**负值**（见 §1 设计要点 2） |

成功：`cv::Mat`，尺寸与 `frame` 相同。
失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `frame.empty() \|\| flow.empty()` | `empty_input`（msg "输入帧或光流为空"） | `_err` |
| `flow.size() != frame.size()` | 无错误码，`map_x/map_y` 按 `frame` 尺寸建、读取 `flow.at<Vec2f>(y,x)` 越界（UB） | 无 |

流程：

1. 空判定。
2. 建 `result = zeros(frame.size(), frame.type())` 与 `map_x/map_y`（`CV_32F`）。
3. 逐像素 `target = (x + flow[0]*ratio, y + flow[1]*ratio)` 写映射表。
4. `cv::remap(frame, result, map_x, map_y, INTER_LINEAR, BORDER_REPLICATE)`。
5. 返回 `result`。

### 4.3 `blend_frames`（Mat 层）

```cpp
mylib::result<cv::Mat, cv_error> blend_frames(
    const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio);
```

`frame2` 权重 = `time_ratio`，`frame1` 权重 = `1 - time_ratio`，`cv::addWeighted(..., 0.0, result)`。

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| 任一空 | `empty_input`（msg "输入帧为空"） | `_err` |
| 尺寸不同 | `invalid_param`（msg "输入帧尺寸不匹配"） | `_err` |

> 💡 `time_ratio` 未做区间校验；传 `<0` 或 `>1` 会得到外推结果并饱和到 8U。

### 4.4 `generate_intermediate`（Mat 层）

```cpp
mylib::result<cv::Mat, cv_error> generate_intermediate(
    const cv::Mat& prev_frame, const cv::Mat& curr_frame,
    float time_ratio, const config& cfg = config());
```

成功：`cv::Mat` 中间帧。

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| 任一帧空 | `empty_input`（"输入帧为空"） | `_err` |
| 前向光流失败 | `gpu_failure`（"光流计算失败"） | `_err` |
| 运动补偿失败 | `gpu_failure`（"运动补偿失败"） | `_err` |
| `time_ratio <= 0 或 >= 1` | **成功**：`ratio<=0.5` 返回 `prev.clone()`，否则 `curr.clone()` | `_war` |
| 反向光流/补偿失败 | 成功降级：`warped_curr = curr.clone()` | `_war`（仅反向光流失败时） |
| `blend_frames` 失败 | 成功降级：返回 prev/curr 线性混合 | `_war` |
| 快速运动占比 > 0.8 | 成功降级：返回线性混合 | `_log` |

流程（与实现一致，逐步对应分支）：

1. 空判定；`time_ratio` 越界判定（走上表第 4 行）。
2. `compute_optical_flow(prev, curr, flow, cfg)`；复用同一个 `flow` 变量给反向流（第 8 步会覆盖它）。
3. `split(flow)` → `magnitude` → `threshold(mag, mask, 15.0, 255.0)` 得快速运动掩码；掩码转 float 并归一 `[0,1]`。
4. `motion_compensate(prev, flow, -time_ratio)` 得 `warped_prev`。
5. `cfg.use_bidirectional == false`：`linear = addWeighted(prev, 1-t, curr, t)`；`warped_prev = addWeighted(warped_prev, 0.5, linear, 0.5)`；返回。
6. 双向：`compute_optical_flow(curr, prev, flow, cfg)`（同一 `flow` 复用）。失败 → `warped_curr = curr.clone()`；成功 → `motion_compensate(curr, flow, -(1 - time_ratio))`，失败同样兜底 clone。
7. `blend_frames(warped_prev, warped_curr, time_ratio)` 得光流结果；失败 → 返回线性混合。
8. 计算 `linear_result = addWeighted(prev, 1-t, curr, t)`。
9. `fast_motion_ratio = countNonZero(mask) / (rows*cols)`；`> 0.8` → 返回 `linear_result`。
10. 逐通道融合：`blended = linear_ch * fast_weight + optical_ch * slow_weight`，其中 `fast_weight = mask_f*0.90 + (1-mask_f)*0.20`，`slow_weight = 1 - fast_weight`；转回 8U 后 `merge` 返回。

> ⚠️ 第 2 步与第 6 步复用同一个 `cv::Mat flow` 变量：前向流在第 3、4 步用完，第 6 步被反向流覆盖。这是实现事实，但意味着任何在双向分支里想在第 6 步之后再用前向流的改动都必须先复制一份。

### 4.5 `interpolate`（Mat 层）

```cpp
mylib::result<std::vector<cv::Mat>, cv_error> interpolate(
    const cv::Mat& prev_frame, const cv::Mat& curr_frame,
    int factor, const config& cfg = config());
```

| 参数 | 说明 |
|---|---|
| `factor` | 插帧倍率，须 `>= 2`；生成 `factor-1` 张中间帧，`time_ratio = i/factor`（i=1..factor-1） |

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `factor < 2` | `invalid_param`（"插帧倍率必须 >= 2"） | `_err` |
| 单帧 `generate_intermediate` 失败 | 跳过该帧，继续循环 | 由 `generate_intermediate` 打 |

**注意**：Mat 层 `interpolate` 不做场景切换检测；模板层做。

### 4.6 `interpolate_adaptive`（Mat 层）

```cpp
mylib::result<std::pair<std::vector<cv::Mat>, std::vector<float>>, cv_error> interpolate_adaptive(
    const cv::Mat& prev_frame, const cv::Mat& curr_frame,
    int min_factor, int max_factor, const config& cfg = config());
```

| 参数 | 说明 |
|---|---|
| `min_factor` / `max_factor` | 倍率区间；须 `min_factor >= 2` 且 `max_factor >= min_factor` |

返回 `pair<帧序列, 对应 time_ratio 序列>`。

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `min_factor < 2 \|\| max_factor < min_factor` | `invalid_param`（"倍率参数无效"） | `_err` |
| 光流计算失败 | `gpu_failure`（"光流计算失败"） | `_err` |

流程：

1. 参数校验。
2. `compute_optical_flow` → 逐像素求幅值均值 `avg_magnitude`（双重 `.at<Vec2f>` 遍历，无 SIMD）。
3. `motion_ratio = min(1, avg_magnitude / 50)`；`adaptive_factor = min_factor + (int)((max_factor - min_factor) * motion_ratio)`。
4. 按 `adaptive_factor` 生成中间帧，同时记录每张帧的 `time_ratio`。
5. 返回 pair（单帧生成失败则跳过，两个 vector 长度保持同步）。

### 4.7 `interpolation_image_to_mat`（inline 辅助）

```cpp
template<typename Src> inline cv::Mat interpolation_image_to_mat(const Src& src);
```

行为与 `scaling::image_to_mat` 同构（新建 `CV_8UC(channels)` 逐像素拷贝）。同样要求 `Src::value_type` 为 `cv::Vec3b`（`Vec3f` 分支存在但目标 Mat 是 8UC3，会类型错位）。

### 4.8 `interpolate` / `interpolate_adaptive`（模板层）

```cpp
template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
inline mylib::result<std::vector<Dst>, cv_error> interpolate(
    const Img& prev, const Img& curr, int factor, const config& cfg = config());

template<typename Img, typename Dst = cv::Mat>
    requires ReadableImage<Img, typename Img::value_type>
inline mylib::result<std::pair<std::vector<Dst>, std::vector<float>>, cv_error> interpolate_adaptive(
    const Img& prev, const Img& curr, int min_factor, int max_factor, const config& cfg = config());
```

与 Mat 层的差异：

| 点 | Mat 层 | 模板层 |
|---|---|---|
| 场景切换门控 | 无 | `interpolate` 与 `interpolate_adaptive` 均先调 `detect_scene_change`，判切换则返回成功 + 空结果 |
| 输入转换 | 直接使用 | 每次调用 `interpolation_image_to_mat` 转成 Mat（循环内重复转换） |
| `interpolate_adaptive` 的光流失败码 | `gpu_failure` | 同为 `gpu_failure` |
| 帧空判定 | `result && !value().empty()` | `!intermediate_result` 判失败并 `continue`（模板层不判 empty，只判 result） |

> ⚠️ 模板层 `interpolate` 的场景切换门控把 `prev`/`curr` 转成 Mat 时**在同一个 if 表达式里调用了两次** `interpolation_image_to_mat(prev)` 与 `interpolation_image_to_mat(curr)`，随后循环内每张中间帧又各转两次。大图像 + 高倍率时这是显著开销，不是笔误可忽略的量级。

<a id="5"></a>
## 5. 行为详解

失败点与各降级路径的返回汇总（`generate_intermediate`）：

| 失败点 | `use_bidirectional=true` | `use_bidirectional=false` | 返回值形态 |
|---|---|---|---|
| 前向光流失败 | `gpu_failure` | `gpu_failure` | 失败 |
| 前向补偿失败 | `gpu_failure` | `gpu_failure` | 失败 |
| 反向光流失败 | 兜底 `curr.clone()` 继续 | 不进入 | 成功（质量降级） |
| blend 失败 | 返回线性混合 | 不进入 | 成功（降级） |
| 快速运动占比 >0.8 | 返回线性混合 | 不进入 | 成功（降级） |

| 主题 | 行为 |
|---|---|
| 输入深度 | Farneback 要求 8U 或 32F 单/多通道灰度；本模块把 3 通道转灰度，其他通道直接 clone 后交给 OpenCV（2 通道会抛 `cv::Exception`） |
| 光流幅值阈值 | 15.0（写死在 `generate_intermediate`），`interpolate_adaptive` 的运动幅值归一基准是 50.0（写死） |
| 帧率无关 | 本模块只看两帧内容，不感知时间戳；`time_ratio` 由调用方按倍率算 |
| 幂等 | 相同输入 + 相同 cfg → 相同输出（Farneback 确定性） |
| 线程 | 无内部并行；上层多线程插帧各自独立（OpenCV 内部并行受 `CV::set_num_threads` 影响） |
| GPU 对比 | GPU 路径的 warp/blend/光流由着色器实现，含金字塔、亚像素、遮挡、空洞填充等 CPU 没有的能力；CPU 路径独有 `use_bidirectional` 与"快速运动整体降级" |

<a id="6"></a>
## 6. 完整示例

### 6.1 典型用法：2x 插帧

```cpp
#include "CV/interpolation/frame_interpolation.h"
#include <cstdio>

int main() {
    cv::Mat prev(480, 640, CV_8UC3, cv::Scalar(40, 40, 40));
    cv::Mat curr = prev.clone();
    cv::rectangle(curr, {120, 80}, {260, 200}, cv::Scalar(200, 200, 200), -1);  // 目标右移

    auto frames = CV::interpolation::interpolate(prev, curr, 2);
    if (frames.ok()) {
        std::printf("插入 %zu 帧\n", frames.value().size());   // 预期输出：插入 1 帧
    }
    return 0;
}
```

### 6.2 进阶用法：逐比率生成中间帧 + 自适应倍率

```cpp
#include "CV/interpolation/frame_interpolation.h"
#include <cstdio>

int main() {
    cv::Mat prev = cv::Mat::zeros(720, 1280, CV_8UC3);
    cv::Mat curr = cv::Mat::zeros(720, 1280, CV_8UC3);
    cv::circle(prev, {300, 360}, 60, cv::Scalar(255, 255, 255), -1);
    cv::circle(curr, {700, 360}, 60, cv::Scalar(255, 255, 255), -1);

    CV::interpolation::config cfg;
    cfg.levels = 3;             // Farneback 金字塔层数
    cfg.use_bidirectional = false;  // 单向提速

    // ① 单张任意比率
    auto mid = CV::interpolation::generate_intermediate(prev, curr, 0.3f, cfg);
    std::printf("mid %dx%d\n", mid.value().cols, mid.value().rows);  // 预期输出：mid 1280x720

    // ② 自适应倍率：运动大 → 靠近 max_factor
    auto adapt = CV::interpolation::interpolate_adaptive(prev, curr, 2, 4, cfg);
    if (adapt.ok()) {
        std::printf("帧数=%zu 比率先个=%.3f\n",
                    adapt.value().first.size(),
                    adapt.value().second.empty() ? 0.f : adapt.value().second[0]);
    }
    return 0;
}
```

### 6.3 错误处理范式

```cpp
#include "CV/interpolation/frame_interpolation.h"
#include <cstdio>

int main() {
    cv::Mat a(480, 640, CV_8UC3, cv::Scalar(0)), b(480, 640, CV_8UC3, cv::Scalar(0));

    auto r = CV::interpolation::interpolate(a, b, 1);      // 倍率非法
    if (!r.ok()) {
        using CV::cv_error;
        switch (r.error()) {
            case cv_error::invalid_param:
                std::printf("参数: %s\n", r.message().c_str());   // 预期输出：参数: 插帧倍率必须 >= 2
                break;
            case cv_error::gpu_failure:
                std::puts("光流或补偿失败");                          break;
            default:
                std::puts(CV::cv_error_message(r.error()));
        }
    }

    cv::Mat small(64, 64, CV_8UC3), big(480, 640, CV_8UC3);
    auto f = CV::interpolation::interpolate(small, big, 2);   // 尺寸不一致
    if (!f.ok()) std::puts("尺寸不一致导致内部失败");         // 两帧尺寸不同由 Farneback 抛异常，此处演示须自行规避
    return 0;
}
```

> 未运行验证：示例 6.3 的第二段仅示意"尺寸不一致"场景。`interpolate` 本身不做两帧尺寸校验，实际由 `cv::calcOpticalFlowFarneback` 抛 `cv::Exception`；生产代码请在调用前自行比对 `size()`。

<a id="7"></a>
## 7. 常见问题

**为什么插出来的中间帧内容往运动的反方向偏？**
检查是不是自己调 `motion_compensate` 时传了正的 `time_ratio`。本模块内部（`generate_intermediate`）传的是负值，因为 Farneback 给出的是前向流，反向重构采样点是 `coord - ratio*flow`。`motion_compensate` 作为公共 API 语义保持不变（加号）。

**`interpolate` 返回 0 帧但没有报错？**
两种可能：`generate_intermediate` 内部失败被跳过（有 `_err`/`_war` 日志）；或使用了模板层且检测到场景切换（成功 + 空）。看日志前缀 `<CV_Interpolation>` 区分。

**`gpu_failure` 出现在 CPU 路径？**
正常。`cv_error::gpu_failure` 在本分支的所有返回点都在 CPU Farneback 路径，见 [../error.md](../error.md) §3。

**要更快的插帧怎么办？**
`CV::gpu::interpolate_frames(prev, curr, factor, cfg)`（GPU 全链路一次算完，失败自动回退本模块 CPU 路径），见 [../gpu/gpu.md](../gpu/gpu.md)。

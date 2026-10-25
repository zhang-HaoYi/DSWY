# scene_change_detect 模块手册

> 模块文件：`include/CV/interpolation/scene_change_detect.h`（header-only inline，无对应 `.cpp`）
> 职责：两个确定性纯函数判断两帧是否发生场景切换，供插帧前置门控。
> 交叉链接：[frame_interpolation.md](./frame_interpolation.md)、[interpolation_config.md](./interpolation_config.md)、[../README.md](../README.md) §4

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
| 职责边界 | 只输出 bool；不写日志、不返回错误码、不修改输入 |
| 设计要点 1 | 文件头声明"确定性纯函数 / CPU 和 GPU 共用同一份源码，确保行为一致"；实现用整数直方图 + 巴氏距离，避免浮点不确定性 |
| 设计要点 2 | 尺寸不匹配一律判为场景切换（`return true`）；任一输入为空一律判为**非**切换（`return false`） |
| 设计要点 3 | 两函数阈值语义不同：直方图版比较巴氏距离（0..1，默认 0.35），快检版比较"变化像素占比"（默认 0.3） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/interpolation/scene_change_detect.h"   // "CV/cv.h" 已含
```

依赖：`<opencv2/opencv.hpp>`、`<cmath>`。命名空间 `CV::interpolation`。

<a id="3"></a>
## 3. 类型定义

无。

<a id="4"></a>
## 4. API 参考

### 4.1 `detect_scene_change`

签名（逐字）：

```cpp
inline bool detect_scene_change(
    const cv::Mat& prev, const cv::Mat& curr,
    float threshold = 0.35f);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `prev` / `curr` | `const cv::Mat&` | — | 相邻两帧；`channels() >= 3` 时按 BGR 转灰度，否则直接当灰度用 |
| `threshold` | `float` | `0.35f` | 巴氏距离阈值，`diff > threshold` 判切换 |

返回：`true` = 场景切换。

处理流程（与实现一致）：

1. `prev.empty() || curr.empty()` → `false`。
2. `prev.size() != curr.size()` → `true`。
3. 通道数 ≥3 → `cvtColor(BGR2GRAY)`；否则原样使用（**不复制**，只读）。
4. `calcHist` 计算 256 级灰度直方图。
5. `normalize(..., 0, 1, NORM_MINMAX)`（注意：归一化到 [0,1] 的**最大值缩放**，不是概率密度归一）。
6. `compareHist(..., HISTCMP_BHATTACHARYYA)` 得 `diff`。
7. 返回 `diff > threshold`。

### 4.2 `detect_scene_change_fast`

签名（逐字）：

```cpp
inline bool detect_scene_change_fast(
    const cv::Mat& prev, const cv::Mat& curr,
    float threshold = 0.3f, int sample_step = 4);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `threshold` | `float` | `0.3f` | 变化像素占比阈值 |
| `sample_step` | `int` | `4` | 降采样步长（`resize` 比例 `1.0/sample_step`） |

返回：`true` = 场景切换。

处理流程：

1. 空/尺寸判定同上。
2. 灰度转换同上。
3. `resize(..., INTER_AREA)` 各缩 `1/sample_step`。
4. `absdiff` → `threshold(diff, mask, 30, 255, THRESH_BINARY)`：差值固定阈值 30（写死，不可配）。
5. `countNonZero(mask) / (rows*cols)` 得占比，返回 `> threshold`。

> ⚠️ `sample_step <= 0` 时 `1.0/sample_step` 为 inf/NaN，`cv::resize` 会断言失败抛 `cv::Exception`。本模块不捕获异常。

<a id="5"></a>
## 5. 行为详解

| 输入 | `detect_scene_change` | `detect_scene_change_fast` |
|---|---|---|
| 任一空 Mat | `false` | `false` |
| 尺寸不同 | `true` | `true` |
| 完全相同帧 | `false`（diff=0） | `false`（占比 0） |
| 单帧全黑 vs 全白 | `true` | `true` |
| 只有 ROI 内小幅位移 | `false`（直方图对位移不敏感） | 取决于位移幅度是否超 30 灰阶 |
| `channels()==2` 或 `4` | **走原样分支**（`channels()>=3` 为真时 `cvtColor(BGR2GRAY)` 对 4 通道 BGRA 可用；2 通道不进 cvtColor，`calcHist` 对 2 通道 Mat 会报错抛异常） | 同（`absdiff` 对 2 通道可用，占比计算仍成立） |
| `CV_16U` 灰度输入 | `calcHist` 的范围 `[0,256]` 按 8U 设定，16U 数据会被当作超范围值处理，结果不可信 | `resize` 支持，差值阈值 30 的语义按 16U 量程偏小 |

> 💡 深度必须是 `CV_8U`。两函数都没有深度校验。

调用点（源码内）：`interpolation/frame_interpolation.h` 模板层的 `interpolate` 与 `interpolate_adaptive` 在开头调用 `detect_scene_change`（默认阈值），判定切换时返回**成功 + 空 vector**（不是失败）。Mat 层 `frame_interpolation.cpp` 的 `interpolate`/`interpolate_adaptive` **不做**场景切换检测。`detect_scene_change_fast` 在本仓库内无调用者，供上层自行使用。

<a id="6"></a>
## 6. 完整示例

```cpp
#include "CV/interpolation/scene_change_detect.h"
#include <cstdio>

int main() {
    cv::Mat a = cv::Mat::zeros(480, 640, CV_8UC3);
    cv::Mat b(480, 640, CV_8UC3, cv::Scalar(255, 255, 255));   // 全白，直方图与 a 完全不交
    cv::Mat c = a.clone();
    cv::rectangle(c, {10, 10}, {100, 100}, cv::Scalar(255, 255, 255), -1);

    // ① 全黑 vs 全白：两函数均应判为切换
    std::printf("black/white: hist=%d fast=%d\n",
        static_cast<int>(CV::interpolation::detect_scene_change(a, b)),
        static_cast<int>(CV::interpolation::detect_scene_change_fast(a, b)));

    // ② 全黑 vs 9% 面积白块：提至 0.9 阀值后均不判切换（默认阀值下结果取决于占比，
    //    白块占比 90*90/(480*640) ≈ 2.6% < 0.3，fast 版也不切换）
    std::printf("small patch: hist=%d fast=%d\n",
        static_cast<int>(CV::interpolation::detect_scene_change(a, c, 0.9f)),
        static_cast<int>(CV::interpolation::detect_scene_change_fast(a, c, 0.9f)));

    // ③ 空输入：固定返回 false（不切换）
    cv::Mat empty;
    std::printf("empty: %d\n",
        static_cast<int>(CV::interpolation::detect_scene_change(empty, a)));
    return 0;
}
```

未运行验证：本节示例输出未实际编译执行（本地无 OpenCV 构建产物），上述判定的推导依据：① 两直方图非零 bin 完全不交且各自归一化后峰值均为 1 → 巴氏距离达上限 1；② fast 版变化占比 ≈ 2.6% 低于 0.3；③ 空输入分支。

<a id="7"></a>
## 7. 常见问题

**插帧返回空 vector 是失败吗？**
不是，`ok()` 为 true。模板层 `interpolate` 在检测到场景切换时提前返回空的中间帧列表，语义是"这里不该插帧"。想区分"场景切换"与"全失败"要自己再判一次 `detect_scene_change`。

**为什么两帧直方图一样但内容差别很大却没检测出切换？**
直方图检测对纹理布局不敏感。此时用 `detect_scene_change_fast`（按像素差占比），或提高灵敏度前先确认阈值语义。

**`NORM_MINMAX` 归一化到 [0,1] 会不会影响巴氏距离？**
会。巴氏距离定义要求概率分布；这里用 min-max 缩放到 [0,1]（最大值恒为 1），OpenCV 的 `HISTCMP_BHATTACHARYYA` 内部仍按其公式计算，默认阈值 0.35 是按这一实际行为标定的。改归一化方式会导致阈值失效。

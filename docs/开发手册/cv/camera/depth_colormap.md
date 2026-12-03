# depth_colormap 模块手册

> 模块文件：`include/CV/camera/depth_colormap.h`（header-only，全部 `inline`，无对应 `.cpp`）
> 职责：深度图 → 伪彩图渲染。百分位裁剪（1%/99%）剔除离群值 + 固定量程钳制 + 近暖远冷色表（深度图惯例）+ 无效像素置黑；同时把本次渲染实际使用的区间 `DepthRange` 交回调用方。
> 交叉链接：[stereo_camera.md](./stereo_camera.md)（米制深度与"全蓝"缺陷的成因）、[realsense_camera.md](./realsense_camera.md)（RealSense 深度预览的同口径局部实现）、[camera_base.md](./camera_base.md)（`DepthUnit` 与有效判据）、[error.md](../error.md)（`cv_error` 全表）、[../README.md](../README.md) §1（CV 分支返回值硬约定）
> 验收测试：[test_cv_depth_colormap.cpp](../../../../tests/cv/test_cv_depth_colormap.cpp)（目标 `test_cv_depth_colormap`，11 用例，见 §5.8）

## 目录

- [1 模块定位](#1-模块定位)
- [2 引入方式与依赖](#2-引入方式与依赖)
- [3 类型定义](#3-类型定义)
- [4 API 参考](#4-api-参考)
- [5 行为详解](#5-行为详解)
- [6 完整示例](#6-完整示例)
- [7 常见问题](#7-常见问题)

## 1 模块定位

本头只做一件事：**把一张浮点深度图渲染成一张 BGR 伪彩图**，并顺带告知调用方"这次渲染用了哪一段深度区间"。

| 项 | 说明 |
|---|---|
| 职责边界 | 深度图 → 伪彩图。不做深度计算（SGBM / 光流 / 视差换算都不在本头）、不做单位换算（米与视差都收，本头只看数值方向）、不做点云、不做时域滤波 |
| 输入 | `CV_32FC1` 单通道浮点图。值可以是米（双目/RealSense 米制深度），也可以是视差（像素单位），本头**不关心单位**，只关心"数值大的一端是远还是近" |
| 输出 | `CV_8UC3` BGR 伪彩图 + `DepthRange{lo_, hi_}`（本次实际使用的归一化区间） |
| 与 `StereoCamera` 的关系 | 完全解耦。`StereoCamera` 只产深度图，不知道本头存在；本头只吃 `cv::Mat`，不依赖任何相机类。二者在 demo 里拼起来用（`tests/cv/test_cv_stereo_camera.cpp`），但库层面没有依赖 |
| 与 `scaling/` 的关系 | 不重叠。`scaling` 做尺寸变换（放大/缩小/锐化），本头做值域到颜色的映射 |
| 与 `algo/` 的关系 | 不重叠。`algo` 做特征与分割，不碰单通道深度的可视化 |
| 落位理由 | 放 `camera/` 而非 `scaling/` 或 `algo/`：它只依赖 `cv::Mat`，但它服务的唯一场景是**深度相机的可视化**（双目米制深度、RealSense 深度图），与 scaling / algo 的职责都不重叠；后续深度后处理（点云、量程截断）也大概率长在 `camera/` 下，同目录便于一起演进 |
| 引入任务 | T10（真机"深度图全蓝"缺陷的库内修复；此前测试与 examples 各写一遍 min/max 归一化） |

### 1.1 为什么需要它：`Z = 60/d` 是双曲线

双目改为米制输出后，深度值由视差换算而来：

```text
Z(m) = fx × baseline_m / d        默认标定下 fx = 1000 px、baseline_m = 0.06 m
     = 60 / d
```

这是一条**双曲线**：视差 `d` 趋近 0 时深度趋于无穷。

| 视差 `d`（像素） | 深度 `Z`（米） |
|---|---|
| 96 | 0.625 |
| 60 | 1.0 |
| 6 | 10 |
| 0.6 | 100 |
| 0.1 | 600 |
| 0.06 | 1000 |

历史做法是**全图 min/max 线性归一化**。只要有一个噪声像素视差为 `0.1`，深度就是 `600 m`，`max` 被拉到 600，`scale = 255 / (600 - 0.625) ≈ 0.42`；真实场景 2 m 的像素算出 `(2 - 0.625) × 0.42 ≈ 0.58`，取整为 **0**，而 `COLORMAP_JET(0)` 是深蓝——于是整幅深度图看起来**全蓝**，完全看不出深度结构。

真机实测（[test_cv_depth_colormap.cpp](../../../../tests/cv/test_cv_depth_colormap.cpp) 的 `synthetic_scene_with_outlier` 用例，640×480、0.6 m 近处 + 0.6→8 m 渐变 + 8 m 远处 + 60 个 600 m 野点，2026-12-02 Release）：

| 口径 | 量程 | 2 m 像素的 JET 索引 | 近处均值 BGR | 远处均值 BGR | 色差 |
|---|---|---|---|---|---|
| 修复前（全图 min/max） | `min=0.600` `max=600.000` `scale=0.425425` | **0**（深蓝） | (128,0,0) | (140,0,0) | 约 12（几乎同色） |
| 修复后（1%/99% 百分位） | `lo=0.600 m` `hi=8.795 m` | — | (0,0,128) 暖色 | (228,0,0) 冷色 | **355.9** |

视差模式没有这个问题：视差有天然上界（`num_disparities` 通常 96），离群值拉不动量程。

### 1.2 修复的三件事

| # | 修复 | 落点 |
|---|---|---|
| 1 | 百分位裁剪：取有效像素的 1% / 99% 分位数剔除离群值，再用固定量程钳制 | `depth_range_percentile` |
| 2 | 色表方向：近处暖色（红）、远处冷色（蓝），符合深度图惯例 | `DepthColormapParams::invert_` |
| 3 | 下沉到库：测试与 examples 共用同一份实现，不再各写一遍归一化 | 本头 |

## 2 引入方式与依赖

```cpp
#include "CV/camera/depth_colormap.h"    // 必须直接包含：CV/cv.h 不含本头
```

> ⚠️ `include/CV/cv.h` 的聚合树里没有 `camera/depth_colormap.h`（只有 `camera/rgb_camera.h`）。只用 `cv.h` 的代码看不到本头。

```text
depth_colormap.h
├── <opencv2/core.hpp>        cv::Mat
├── <opencv2/imgproc.hpp>     cv::applyColorMap（构建 JET 查表）
├── <algorithm> <cstddef> <limits> <vector>
├── #include "CV/error.h"          → cv_error
└── #include "mylib/result.hpp"    → mylib::result<T, E>
```

依赖只有三样：**OpenCV（core + imgproc）+ `CV/error.h` + `mylib/result.hpp`**。不依赖 `camera_base.h`、不依赖 RHI、不依赖线程池、不依赖 `message/print.hpp`。

| 项 | 说明 |
|---|---|
| header-only | 全部函数 `inline`；无链接产物，不需要改 `src/CV/CMakeLists.txt` |
| ODR | `detail::jet_lut()` 用函数内 `static const cv::Mat`，C++ 保证 inline 函数的静态局部只有一份，且首次调用线程安全初始化（Magic Statics）；调用方只拿 `const` 引用，不可修改 |
| 链接 | 消费方只需已链接 `mylib_CV`（或自行链 OpenCV）与 OpenCV 的 `opencv_core` / `opencv_imgproc` |
| 线程安全 | 两个公开函数都不写全局状态；`output` 由调用方持有，多线程各自持有 `output` 即安全 |

```text
依赖方向（无反方向）：
使用方 TU
└── CV/camera/depth_colormap.h
    ├── CV/error.h            （CV 分支公共错误枚举）
    ├── mylib/result.hpp      （返回值包装）
    └── OpenCV core / imgproc
StereoCamera / RealSenseCamera 都不引用本头，本头也不引用任何相机头。
```

## 3 类型定义

全部在 `namespace CV` 内。内部实现放在 `namespace CV::detail`（STANDARDS §1.2 允许的第三级内部细分）。

### 3.1 `struct DepthRange`

百分位裁剪后的有效区间（与输入同单位：米或像素）。

```cpp
struct DepthRange {
    double lo_ = 0.0;  ///< 下界（invert_ 为 true 时映射到暖色端）
    double hi_ = 0.0;  ///< 上界（invert_ 为 true 时映射到冷色端）
};
```

| 字段 | 类型 | 默认值 | 含义 |
|---|---|---|---|
| `lo_` | `double` | `0.0` | 归一化下界。`invert_ = true` 时它对应暖色端（米制深度即"最近"） |
| `hi_` | `double` | `0.0` | 归一化上界。`invert_ = true` 时它对应冷色端（米制深度即"最远"） |

独立成结构体而不是两个 `double` 出参：调用方要把它同时喂给 OSD 文字、点云截断与告警阈值，成对传递才不会出现"只取了 `lo` 忘了 `hi`"的错配。

### 3.2 `struct DepthColormapParams`

```cpp
struct DepthColormapParams {
    double low_percentile_ = 0.01;
    double high_percentile_ = 0.99;
    float min_range_ = 0.0f;
    float max_range_ = 0.0f;
    bool invert_ = true;
    bool valid_requires_positive_ = true;
    int histogram_bins_ = 512;
};
```

| 字段 | 类型 | 默认值 | 约束 | 语义 |
|---|---|---|---|---|
| `low_percentile_` | `double` | `0.01` | `[0, 1]`，且必须 `< high_percentile_` | 下分位：剔除**近处**离群值。`0` 表示不裁下界 |
| `high_percentile_` | `double` | `0.99` | `[0, 1]`，且必须 `> low_percentile_` | 上分位：剔除**远处**离群值（米制下这就是 600 m 噪声像素的挡板）。`1` 表示不裁上界 |
| `min_range_` | `float` | `0.0f` | `> 0` 才生效 | 固定量程下界：`lo = max(百分位下界, min_range_)`。**只钳制、不扩张**；与百分位区间无交集时回退，本参数不生效 |
| `max_range_` | `float` | `0.0f` | `> 0` 才生效；与 `min_range_` 同时 `> 0` 时不得小于它 | 固定量程上界：`hi = min(百分位上界, max_range_)`。**只钳制、不扩张**；与百分位区间无交集时回退，本参数不生效 |
| `invert_` | `bool` | `true` | 无 | 色表方向。`true`：输入值**小**的一端为暖色（米制深度即近处，深度图惯例）；`false`：输入值大的一端为暖色 |
| `valid_requires_positive_` | `bool` | `true` | 无 | 有效像素判据。`true`：`v > 0` 才算有效（米制无效哨兵 `0.0f`、视差无效哨兵 `-1000.0f` 都被排除）；`false`：只要有限值就算有效（视差可为负的场景）。NaN 与 inf 在任何取值下都判无效 |
| `histogram_bins_` | `int` | `512` | `[16, 4096]` | 直方图桶数。决定分位精度粒度，也决定单帧的桶清零开销 |

**命名说明**：类型名用大驼峰（STANDARDS §1.1 对新建结构体的要求），成员带尾下划线同按该条执行。与同目录存量 `stereo_depth_params`（蛇形、成员无尾下划线）不同——本类型是新建代码，按现行规范命名，不沿用存量风格。

**桶数与精度的关系**（精度口径：桶宽 = `(max - min) / 桶数`，取桶边界会把区间向外扩最多一个桶宽）：

| 量程场景 | span | 512 桶的桶宽 | 建议 |
|---|---|---|---|
| 常规量程（0.6 ~ 10 m） | 约 9.4 m | 约 18 mm | 512 足够，误差可忽略 |
| 量程被极端离群值撑到 600 m | 约 600 m | 约 1.2 m | 上调到 4096（桶宽约 0.15 m） |

### 3.3 `namespace CV::detail` 内部实现

| 符号 | 签名 | 说明 |
|---|---|---|
| `depth_pixel_valid` | `inline bool depth_pixel_valid(float v, bool requires_positive)` | 有效像素判据。`requires_positive` 时要求 `v > 0 && v < +inf`；否则要求 `v == v && v > -inf && v < +inf` |
| `jet_lut` | `inline const cv::Mat& jet_lut()` | 1×256 灰度斜坡经 `cv::applyColorMap(..., cv::COLORMAP_JET)` 得到的 256 个 BGR 三元组；`static const`，只读 |

`detail` 里的两个函数**不是公开 API**：`detail::` 前缀是"内部"的显式信号，外部代码不应调用（本手册列出它们只为解释行为，见 §5.3、§5.4）。

## 4 API 参考

两个公开函数都在 `namespace CV` 内，都是 `inline`，都有默认参数 `const DepthColormapParams& params = {}`。

| 函数 | 说明 |
|---|---|
| `mylib::result<DepthRange, cv_error> depth_range_percentile(const cv::Mat& depth, const DepthColormapParams& params = {})` | **只算区间、不渲染**。供调用方复用于 OSD 显示、点云截断、告警阈值 |
| `mylib::result<DepthRange, cv_error> depth_to_colormap(const cv::Mat& depth, cv::Mat& output, const DepthColormapParams& params = {})` | 深度图 → 伪彩图（`CV_8UC3` BGR），结果写入 `output`；返回值是本次渲染实际使用的区间 |

### 4.1 `depth_range_percentile`

```cpp
inline mylib::result<DepthRange, cv_error> depth_range_percentile(
    const cv::Mat& depth,
    const DepthColormapParams& params = {});
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `depth` | `const cv::Mat&` | 输入深度图。**必须是 `CV_32FC1`**；空 Mat 与类型不符都会失败 |
| `params` | `const DepthColormapParams&` | 渲染参数，默认 `{}` 即 1%/99% + 无固定量程 + 近暖远冷 + 512 桶 |

返回 `mylib::result<DepthRange, cv_error>`：

| 情形 | 返回 | `message()` |
|---|---|---|
| 成功 | `success(DepthRange{lo_, hi_})` | 空 |
| `depth.empty()` | `failure(empty_input, ...)` | `深度图为空` |
| 类型不是 `CV_32FC1` | `failure(invalid_param, ...)` | `深度图类型须为 CV_32FC1` |
| 分位数不在 `[0,1]` 或 `low >= high` | `failure(invalid_param, ...)` | `分位数须在 [0,1] 且下分位小于上分位` |
| 桶数不在 `[16, 4096]` | `failure(invalid_param, ...)` | `直方图桶数须在 [16,4096]` |
| `min_range_ > 0 && max_range_ > 0 && max_range_ < min_range_` | `failure(invalid_param, ...)` | `固定量程上界小于下界` |
| 有效像素数为 0 | `failure(empty_input, ...)` | `深度图无有效像素` |
| 有效像素全为同一深度值（`span == 0`，无可区分的深度结构） | `failure(invalid_param, ...)` | `有效范围上界不大于下界（有效像素全为同一深度值，无可区分的深度结构）` |

流程：参数校验 → 第一遍扫描求有效像素 min/max 与计数 → 第二遍填直方图 → 累计计数定位分位所在桶并取桶边界 → 固定量程钳制（压空则回退到百分位区间）→ 检查 `hi > lo`。

固定量程与百分位区间**无交集**时不失败：回退到百分位原区间并仍返回成功，该场景下 `min_range_` / `max_range_` 不生效（见 §5.5）。

取桶边界而非桶内插值：边界略向外扩（最多各扩一个桶宽），宁可多保留一点动态范围也不把真实像素裁到端点色。

### 4.2 `depth_to_colormap`

```cpp
inline mylib::result<DepthRange, cv_error> depth_to_colormap(
    const cv::Mat& depth,
    cv::Mat& output,
    const DepthColormapParams& params = {});
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `depth` | `const cv::Mat&` | 输入深度图，`CV_32FC1`（米或视差，调用方自定，本函数不关心单位，只看数值方向） |
| `output` | `cv::Mat&` | **输出参数**。成功时被 `create(depth.rows, depth.cols, CV_8UC3)` 并逐像素写满；失败时**保持原样不动**（不会留下半成品） |
| `params` | `const DepthColormapParams&` | 同上 |

返回 `mylib::result<DepthRange, cv_error>`：成功给出**本次渲染实际使用的** `[lo, hi]`；失败时错误码与描述沿用 `depth_range_percentile`（内部先调它，失败即原样转发 `error()` 与 `message()`）。

### 4.3 为什么返回值是 `mylib::result<DepthRange, cv_error>` 而不是 `bool`

CV 分支的硬约定（[../README.md](../README.md) §1「各模块共同遵守的硬约定」）：除 GPU 后端与相机采集类外，处理函数一律返回 `mylib::result<T, cv_error>`，不抛异常。本头是新代码，遵守该约定。

`T` 选 `DepthRange` 而不是 `void`/`bool` 有两个理由：

| 理由 | 说明 |
|---|---|
| 省掉一次全图扫描 | OSD 要显示"当前深度范围"。若返回值只有 `bool`，调用方得自己再扫一遍 1280×720 = 92 万像素求 min/max；而渲染时区间**已经算好了**，直接交回即可 |
| 文字读数与颜色映射同一口径 | OSD 显示的就是伪彩图实际用的那一套区间，看图时不会被"全图 min/max"的假范围误导（离群值会把 min/max 拉爆，恰好是本头要修的问题） |

### 4.4 为什么 `output` 是输出参数而不是返回值

| 方案 | 逐帧开销 |
|---|---|
| 返回 `cv::Mat`（本头采用的反面） | 每帧新建一个 1280×720×3 的 `cv::Mat`，约 2.7 MB 分配 + 释放 |
| 输出参数 `cv::Mat&`（本头采用） | `output.create(rows, cols, CV_8UC3)`：尺寸与类型不变时**零分配**，直接覆盖旧缓冲区 |

逐帧调用（相机预览、录像回放）是主要场景，因此选输出参数。返回值让给 `DepthRange`，两个需求同时满足。

## 5 行为详解

### 5.1 百分位裁剪：为什么不用排序

1280×720 = **92 万像素**。若每帧对全图排序求分位数，是 `O(n log n)` 的毫秒级开销，对 30 fps 的预览是纯浪费。本头改用**直方图法**：

| 步骤 | 复杂度 | 做什么 |
|---|---|---|
| ① 第一遍扫描 | `O(n)` | 求有效像素的 `min` / `max` / 计数（直方图分桶必须先知道量程） |
| ② 第二遍扫描 | `O(n)` | 按 `bin = (v - min) × bins / span` 填直方图（用乘法，无除法） |
| ③ 累计计数 | `O(bins)`（512） | 从头累加，首次越过 `low_pct × count` / `high_pct × count` 的桶即分位所在桶 |
| ④ 渲染 | `O(n)` | 归一化 + 钳制 + 反色 + 查表 + 无效置黑，一遍循环完成 |

总计两遍 `O(n)` 扫描 + 一遍渲染 + 一遍 512 桶的累计。桶数组是 `std::vector<std::size_t>(512)`，约 4 KB，栈外一次分配。

两处实现细节：

| 细节 | 原因 |
|---|---|
| 分位目标用 `accumulated >= target` 比较，且用 `low_found` / `high_found` 守卫"首次命中" | 累计计数一旦越过目标就永远保持越过；不加守卫会让 `low_bin` 一路被改写到 `high_bin` |
| 浮点误差可能让上界值算出 `bin == bins`，钳到最后一桶 | 否则越界写 `histogram[bins]` |

分位为 0 时：`low_target = 0`，累计计数在第一个桶就 `>= 0` 成立，`low_bin = 0`，下界取到 `value_min`——正好是"不裁下界"的语义。分位为 1 时：`high_target = valid_count`，累计到最后一个非空桶时恰好 `>= target` 成立，取该桶右沿后由 `if (hi > value_max) hi = value_max` 收回到 `value_max`——正好是"不裁上界"的语义。若因浮点边界始终没越过目标，`high_bin` 兜底为 `bins - 1`，同样收到 `value_max`。

### 5.2 色表反转：近处暖色、远处冷色

深度图惯例是**近处暖色（红）、远处冷色（蓝）**。本头的实现是**对归一化值取反**，而不是对图像做空间翻转：

```text
t = (v - lo) / (hi - lo)          钳到 [0, 1]
invert_ == true 时：t = 1 - t
index = (int)(t × 255 + 0.5)      钳到 [0, 255]
BGR   = JET_LUT[index]
```

| 做法 | 效果 |
|---|---|
| 归一化值取反（本头采用） | 等价于把仿射系数取反，一次减法；近处 `v` 小 → `t` 大 → 查表得到暖色端 |
| `cv::flip`（不采用） | 空间翻转会把图像左右/上下镜像，深度结构位置全错；而且多一遍全图读写 |

实测（`invert_near_warm_far_cool` 用例，两像素 0.6 m / 8.0 m）：

| 设置 | 近处 0.6 m | 远处 8.0 m |
|---|---|---|
| `invert_ = true`（米制深度） | B 更小、R 更大（暖） | B 更大、R 更小（冷） |
| `invert_ = false`（视差图） | B 更大、R 更小（冷） | B 更小、R 更大（暖） |

> ⚠️ **视差图输入时必须置 `invert_ = false`**：视差越大越近，与米制深度的大小方向相反。用 `true` 会把近处染成蓝色——这是"全蓝"缺陷修好后仍会踩的第二个坑。双目 demo 的写法就是 `cmap_params.invert_ = depth_is_meters;`。

### 5.3 JET 查表：为什么不用 `cv::applyColorMap` 直接处理整幅图

`cv::applyColorMap` 收的是整幅 `Mat`，无法逐像素调用。若先对整幅归一化图 `applyColorMap`、再逐像素改写无效像素，要多两遍全图读写。本头的做法是**预建 256 项查表**：

```text
1×256 CV_8UC1 灰度斜坡 (0..255)
  └── cv::applyColorMap(ramp, colored, cv::COLORMAP_JET)
        └── 1×256 CV_8UC3，共 256 个 BGR 三元组
              └── 渲染循环里 lut + index * 3 直接取三个字节
```

一次循环同时完成归一化、钳制、反色、无效置黑与查表。查表是 `static const cv::Mat`（函数内静态局部），首次调用时线程安全初始化，之后零开销——这也是性能测试要"预热一次"的原因（`jet_lut` 的初始化不应计入计时）。

### 5.4 无效像素置纯黑 (0,0,0)

无效像素（按 `valid_requires_positive_` 判定）在输出里是**纯黑 `(0,0,0)`**，不是 `JET(0)` 的深蓝（B 约 128）：

| 方案 | 后果 |
|---|---|
| `JET(0)` 深蓝（不采用） | "没有深度"与"最近的深度"在图上同色，整帧无效时看起来像贴脸，无法与真实近景区分 |
| 纯黑 `(0,0,0)`（本头采用） | 无效区域一眼可辨；相机早期帧整帧无效时是纯黑而不是一片蓝 |

无效判据（`detail::depth_pixel_valid`）：

| `valid_requires_positive_` | 判为有效 | 说明 |
|---|---|---|
| `true`（默认） | `v > 0 && v < +inf` | 米制无效哨兵 `0.0f`、视差无效哨兵 `-1000.0f` 都被排除；NaN 参与比较恒 false，天然无效 |
| `false` | `v == v && v > -inf && v < +inf` | 视差可为负的场景；NaN 用 `v == v` 排除，inf 用双向比较排除 |

**只对 inf 做一次上界比较，不调 `std::isfinite`**：`+inf` 满足 `v > 0`，若放进来量程直接变无穷，`hi` 变 inf 后整幅图归一化全塌到 0，又回到"全蓝"。而 `std::isfinite` 在部分实现里是带位运算的非内联库函数，热循环里代价明显。

实测（`nan_and_inf_are_invalid` 用例）：2×4 全 1.0 的图里塞入 NaN、+inf、2.0，量程只由有限有效值决定（1.0 ~ 2.0），NaN 与 inf 两个像素都渲染成纯黑。

### 5.5 固定量程钳制：只收窄，不扩张，压空则回退

```text
percentile_lo = lo; percentile_hi = hi
if (min_range_ > 0) lo = max(lo, min_range_)
if (max_range_ > 0) hi = min(hi, max_range_)
if (!(hi > lo)) { lo = percentile_lo; hi = percentile_hi; }   // 压空回退
```

| 情形 | 结果 |
|---|---|
| 百分位区间**落在**固定量程内（如场景 0.5~8 m，`min_range_ = 0.3`） | 以百分位结果为准，`lo` 仍是 0.5，**不会**被拉到 0.3 |
| 百分位区间**超出**固定量程（如场景 0.5~100 m，`max_range_ = 10`） | 上界被钳到 10，100 m 的部分全部钳到上界色 |
| 百分位区间与固定量程**无交集**（如场景 25~60 m，`max_range_ = 20`） | 回退到百分位原区间，**返回成功**，该场景下量程参数不生效 |
| `min_range_` 大于 `hi`（如场景 0.5~8 m，`min_range_ = 20`） | 同上一行：回退到百分位区间并成功，不再返回 `invalid_param` |

语义是"**最多看到多远 / 最近看到多近**"，不是"必须铺满这个量程"。

**为什么压空要回退而不是钳到端点**：另一种直觉做法是把区间钳到 `[0, max_range_]` 或 `[min_range_, max_range_]`，但那样全场景超限时所有像素都会被钳到同一端点色，整幅图变成单一颜色，仍然看不出深度结构——只是把"整帧失败"换成了"整帧单色"。回退到百分位区间能保留真实深度层次，代价仅是该退化场景下量程参数不生效。真机缺陷背景：室外场景整体在 25~60 m、demo 固定 `max_range_ = 20` 时，历史实现整帧返回 `invalid_param`，深度面板永久停在 `waiting...`。

`span == 0`（全帧同一深度）仍必须拒绝：此时回退前后都满足 `percentile_lo == percentile_hi`，第二条 `hi > lo` 检查会拦住，回退逻辑不会把它误放行。

**`max_range_` 的典型用法**：双目 demo 用 `20.0f`（[test_cv_stereo_camera.cpp](../../../../tests/cv/test_cv_stereo_camera.cpp)）。理由：1280×720、`num_disparities = 96` 下，20 m 对应视差 `60 / 20 = 3` 像素，再远已是不可靠的歧义匹配；钳掉可避免偶尔的中等离群值（如 30 m）把整幅图的动态范围吃掉一半。视差模式则置 `0.0f`（视差有天然上界，不需要钳）。

### 5.6 归一化用 `float` 而不是 `double`

输入是 `float`，映射到 256 级查表后再量化，`double` 多出的精度落在 `1/256` 的量化步长里完全体现不出来；而 `float` 的乘加吞吐是 `double` 的两倍（x64 从 SSE2 起，`float` 向量化 4 路、`double` 2 路），热循环里差值可观。因此 `lo` 与 `1/(hi-lo)` 都先转成 `float` 再进循环。

### 5.7 性能数据

[test_cv_depth_colormap.cpp](../../../../tests/cv/test_cv_depth_colormap.cpp) 的 `percentile_histogram_perf` 用例（Release，复用同一个 `output` 缓冲区，模拟逐帧调用走 `Mat::create` 零分配路径，20 次平均，首次调用预热不计时）：

| 分辨率 | 像素数 | 单帧耗时（T10 实现轮记录） | 本轮复测 |
|---|---|---|---|
| 1280×720 | 92.16 万 | **2.496 ms** | 2.598 ms（负载下波动到 2.75 ~ 5.72 ms） |
| 640×480 | 30.72 万 | **0.904 ms** | 0.857 ms（负载下波动到 0.96 ~ 1.88 ms） |

结论：耗时随像素数近似线性增长（像素数 3.0 倍 → 实现轮记录 2.76 倍、本轮复测 3.03 倍），符合"两遍线性扫描 + 一遍渲染"的复杂度预期。1280×720 单帧 2.5 ms 相对 33 ms 的帧预算约占 7.6%，逐帧调用可接受。

> 💡 性能读数依机器与构建类型而异，测试里**只打印读数、不做硬断言**（Debug 构建下硬断言会误报）。唯一断言是数值正确性（输出不塌成单色）。

### 5.8 验收测试与用例对应

[test_cv_depth_colormap.cpp](../../../../tests/cv/test_cv_depth_colormap.cpp)（目标 `test_cv_depth_colormap`，注册于 [tests/cv/CMakeLists.txt](../../../../tests/cv/CMakeLists.txt)，2026-12-03 T11 实测 17/17 全绿）：

| 用例 | 钉住什么 | 本手册对应节 |
|---|---|---|
| `normal_scene_distinct_colors` | 正常深度图输出非全同色（唯一颜色数 > 100），近远颜色差异明显，区间贴合输入量程 | §5.1、§5.2 |
| `synthetic_scene_with_outlier` | 含 60 个 600 m 野点时百分位裁剪把 `hi` 拉回 10 m 以内且不削掉真实 8 m 远处；打印修复前/后对照证据 | §1.1、§5.1 |
| `all_invalid_returns_error` | 全 0（米制哨兵）与全 `-1000.0f`（视差哨兵）都返回 `empty_input` | §5.4 |
| `empty_mat_returns_error` | 空 Mat 返回 `empty_input`，且失败时 `output` 保持为空（无半成品） | §4.2、§5.4 |
| `wrong_type_returns_error` | `CV_8UC1` 与 `CV_8UC3` 都返回 `invalid_param` | §7 |
| `invert_near_warm_far_cool` | `invert_ = true` 近处更暖；`invert_ = false` 方向翻转 | §5.2 |
| `invalid_pixels_render_black` | 无效像素是纯黑 `(0,0,0)` 而非深蓝，且有效像素不被误置黑 | §5.4 |
| `max_range_clamps_upper` | `max_range_ = 10` 把 0.5~100 m 的渐变上界钳到 10，超界像素同色；`min_range_ = 5` 把下界抬到 5 | §5.5 |
| `all_beyond_max_range_falls_back` | 全场景 25~60 m 配 `max_range_ = 20` 时成功，区间等于不带量程的百分位区间（真机缺陷回归） | §5.5 |
| `all_below_min_range_falls_back` | 全场景 0.1~0.2 m 配 `min_range_ = 0.5` 时成功，区间回退到百分位原区间 | §5.5 |
| `max_range_still_applies_when_overlapping` | 回归保护：区间与量程有交集时钳制仍正常生效，回退逻辑不影响正常路径 | §5.5 |
| `constant_depth_still_rejected` | 全帧同一深度仍返回 `invalid_param`，回退逻辑不误放行 | §5.5、§7 |
| `beyond_max_range_still_renders` | 全场景超量程时 `depth_to_colormap` 能出图、有层次，且无效像素仍纯黑 | §4.2、§5.5 |
| `percentile_boundary_exact_count` | 分位目标计数与首个非空桶累计恰好相等时 `lo` 落在 `value_min`，钉住累计比较是 `>=` 而非 `>`（变异测试 M5） | §5.1 |
| `range_percentile_matches_render` | `depth_range_percentile` 与 `depth_to_colormap` 对同一输入给出完全相同的区间（1e-9） | §4.3 |
| `nan_and_inf_are_invalid` | NaN / inf 不参与统计、量程保持有限、两像素渲染成纯黑 | §5.4 |
| `percentile_histogram_perf` | 两档分辨率的单帧耗时读数 + 数值不塌色 | §5.7 |

## 6 完整示例

```cpp
#include "CV/camera/depth_colormap.h"

#include <opencv2/core.hpp>

#include <cstdio>

int main() {
    // ① 合成一张 64x48 的深度图（CV_32FC1，单位米）
    //    上半部 0.6 m（近处桌面）、下半部 8.0 m（远处地面），再放两个特殊像素
    cv::Mat depth(48, 64, CV_32FC1);
    for (int y = 0; y < depth.rows; ++y) {
        float* row = depth.ptr<float>(y);
        const float v = (y < depth.rows / 2) ? 0.6f : 8.0f;
        for (int x = 0; x < depth.cols; ++x) {
            row[x] = v;
        }
    }
    depth.at<float>(0, 63) = 600.0f;  // 视差 0.1 的歧义匹配：Z = 60 / 0.1
    depth.at<float>(47, 0) = 0.0f;    // 米制无效哨兵

    // ② 渲染（默认参数：1%/99% 百分位 + 近暖远冷 + 512 桶）
    CV::DepthColormapParams params;
    cv::Mat color;
    const auto result = CV::depth_to_colormap(depth, color, params);
    if (!result.ok()) {
        std::printf("渲染失败: %s\n", result.message().c_str());
        return 1;
    }

    // ③ 返回值就是本次渲染实际使用的区间，OSD 直接用，不必再扫一遍
    std::printf("渲染区间 lo=%.3f m hi=%.3f m\n", result.value().lo_, result.value().hi_);
    std::printf("输出 %dx%d type=%d\n", color.cols, color.rows, color.type());

    // ④ 三处取样：近处（暖）、远处（冷）、无效像素（纯黑）
    const cv::Vec3b near_px = color.at<cv::Vec3b>(10, 10);
    const cv::Vec3b far_px = color.at<cv::Vec3b>(40, 10);
    const cv::Vec3b bad_px = color.at<cv::Vec3b>(47, 0);
    std::printf("近处 0.6 m BGR=(%d,%d,%d)\n", near_px[0], near_px[1], near_px[2]);
    std::printf("远处 8.0 m BGR=(%d,%d,%d)\n", far_px[0], far_px[1], far_px[2]);
    std::printf("无效像素 BGR=(%d,%d,%d)\n", bad_px[0], bad_px[1], bad_px[2]);

    // ⑤ 只求区间不渲染：供点云截断、告警阈值复用
    const auto range = CV::depth_range_percentile(depth, params);
    if (range.ok()) {
        std::printf("仅求区间 lo=%.3f m hi=%.3f m\n", range.value().lo_, range.value().hi_);
    }
    return 0;
}
```

预期输出（MSVC 19.44 / C++20 / Release，本轮实测）：

```text
渲染区间 lo=0.600 m hi=8.795 m
输出 64x48 type=16
近处 0.6 m BGR=(0,0,128)
远处 8.0 m BGR=(228,0,0)
无效像素 BGR=(0,0,0)
仅求区间 lo=0.600 m hi=8.795 m
```

逐项核算：

| 输出项 | 为什么是这个值 |
|---|---|
| `lo=0.600` | 上半部 24 行全是 0.6 m（1536 像素，扣除被改成 600 的 `(0,63)` 后 1535 个有效），占 3071 个有效像素的约 50%，1% 分位（30 个像素）在第一个桶就被越过，`low_bin = 0`，桶左沿即 `value_min = 0.6` |
| `hi=8.795` | 有效像素共 3071 个（0.6 m 1535 个 + 8.0 m 1535 个 + 600 m 1 个），99% 目标是 3040。累计到桶 6 时已有 3070 ≥ 3040，`high_bin = 6`，取该桶**右沿**：`0.6 + 7 × 1.1707 ≈ 8.795`（向外扩一个桶宽，见 §5.1）。600 m 野点落在桶 511，累计早已在桶 6 越过目标，因此被 99% 裁剪剔除 |
| `type=16` | `CV_8UC3` 的枚举值（`CV_8U = 0`，`CV_8UC3 = 0 + (3-1) << 3 = 16`） |
| 近处 `(0,0,128)` | 0.6 m 就是 `lo` → `t = 0` → `invert_ = true` 时 `t = 1` → `index = 255` → `JET(255)` 暖色端，B=0、R=128 |
| 远处 `(228,0,0)` | 8.0 m：`t = (8.0 - 0.6) / 8.1949 ≈ 0.903` → 反色后 `t ≈ 0.097` → `index ≈ 25` → `JET(25)` 冷色端，B=228、R=0 |
| 无效像素 `(0,0,0)` | `0.0f` 不满足 `v > 0`，被置纯黑（若走 `JET(0)` 会是深蓝 `(128,0,0)`，与"最近处"同色） |

编译与链接（本示例只用到 OpenCV 的 core + imgproc）：

```bat
cl /nologo /std:c++20 /EHsc /utf-8 ^
   /I"<仓库根>\include" ^
   /I"<vcpkg>\installed\x64-windows\include" ^
   /I"<vcpkg>\installed\x64-windows\include\opencv4" ^
   demo.cpp /link /LIBPATH:"<vcpkg>\installed\x64-windows\lib" ^
   opencv_core4.lib opencv_imgproc4.lib
```

## 7 常见问题

**Q1：深度图还是"全蓝"，是不是本头没生效？**
先确认三件事：①是否真的调了 `CV::depth_to_colormap`（而不是自己手写的 `convertTo` + `applyColorMap`）；②`invert_` 是否设对——米制深度用 `true`，**视差图必须 `false`**，设反了会把近处染成蓝色（见 §5.2）；③是否 `ok()` 为真但 `hi` 异常大。可用 `result.value().hi_` 打印实际量程：正常的双目室内场景 `hi` 应在个位数到几十米；若 `hi` 还是 600 量级，说明百分位参数被改成了 `high_percentile_ = 1.0`（不裁上界）。

**Q2：`max_range_` 设了 20，为什么近处 0.5 m 的像素没有被截断到 20 以外？**
因为固定量程**只钳制、不扩张**（§5.5）。`max_range_` 只收窄上界，`min_range_` 只抬高下界；真实区间落在固定量程内时以百分位结果为准。`min_range_ = 0.3` 不会把 0.5 m 的场景强行拉到 0.3 m 起。

**Q2b：整个场景都比 `max_range_` 远（比如室外 25~60 m 配 `max_range_ = 20`），会不会拿不到图？**
不会。固定量程与百分位区间无交集时回退到百分位原区间并仍返回成功（§5.5），此场景下 `max_range_` 不生效、深度层次照常保留。历史实现会在这种输入上整帧返回 `invalid_param`（深度面板停在 `waiting...`），T11 已改为回退语义。

**Q3：把 `low_percentile_` 设成 `high_percentile_` 会怎样？**
返回 `invalid_param`，`message()` 为 `分位数须在 [0,1] 且下分位小于上分位`。判据是 `low_pct >= 0 && low_pct <= 1 && high_pct >= 0 && high_pct <= 1 && low_pct < high_pct`，注意用的是 `!(...)` 形式——NaN 也会被这条拒绝（NaN 参与任何比较都是 false）。

**Q4：整帧都是同一个深度值（比如全 1.0 m）为什么会失败？**
`span = value_max - value_min = 0`，跳过直方图，`lo == hi == 1.0`，末尾 `hi > lo` 检查失败，返回 `invalid_param`，`message()` 为 `有效范围上界不大于下界（有效像素全为同一深度值，无可区分的深度结构）`。这种输入没有任何可区分的深度结构，渲染成单色没有意义，属有意拒绝而非 bug。注意此处的判断与固定量程无关：即使配了与 1.0 m 无交集的量程，回退逻辑（§5.5）也不会放行，因为回退前后 `lo` 与 `hi` 始终相等。

**Q5：传三通道图会怎样？单通道 `CV_8UC1` 呢？**
两者都返回 `invalid_param`，`message()` 为 `深度图类型须为 CV_32FC1`。判据是 `depth.type() != CV_32FC1` 的严格相等比较，因此：
- `CV_8UC1`（8 位灰度，最常见的"看起来像深度图"的形态）被拒；
- `CV_8UC3`（BGR 彩图）被拒；
- `CV_32FC3`（三通道浮点）同样被拒——**本头只接受单通道浮点深度**。
需要从 16 位深度转过来时，先 `convertTo(CV_32FC1)`（并乘 `depth_scale` 换成米），再调本头。

**Q6：全无效（全 0）或空 Mat 为什么是 `empty_input` 而不是 `invalid_param`？**
`empty_input` 表示"输入里没有可用数据"：空 Mat 直接判 `empty_input`；全 0（或全 `-1000.0f`）扫描后 `valid_count == 0`，也判 `empty_input`。相机早期帧整帧无效是常态（见 [stereo_camera.md](./stereo_camera.md) §5），调用方按 `empty_input` 画占位提示即可，不必当错误处理。

**Q7：失败时 `output` 会变成什么？**
**保持原样不动**。`depth_to_colormap` 先调 `depth_range_percentile`，失败即返回，`output.create(...)` 还没执行。因此"上一帧的伪彩图"不会被清空或写坏，也不会留下半成品（`empty_mat_returns_error` 用例断言失败后 `output.empty()` 仍为真）。

**Q8：`depth_range_percentile` 和 `depth_to_colormap` 给出的区间会不一样吗？**
不会。`depth_to_colormap` 内部就是调 `depth_range_percentile` 并原样返回它的 `DepthRange`。`range_percentile_matches_render` 用例用 1e-9 的容差钉住这一点。需要区间但不需要图（例如只做点云截断）时，调前者省掉一遍渲染。

**Q9：为什么 `histogram_bins_` 有上下界？**
`< 16` 时分位精度太粗（桶宽超过量程的 1/16，裁剪位置误差肉眼可见）；`> 4096` 时桶数组的分配与清零开销超过精度收益。越界返回 `invalid_param`，`message()` 为 `直方图桶数须在 [16,4096]`。

**Q10：`valid_requires_positive_ = false` 什么时候用？**
视差模式下 `min_disparity` 可以设为负值做调试，此时合法视差可能是负数。置 `false` 后判据放宽为"任何有限值"，负视差参与统计与渲染。注意米制深度**不要**置 `false`：米制没有负值，放宽后无效哨兵 `0.0f` 会被当成有效值，深度最小值恒为 0、均值被拉低（与 [stereo_camera.md](./stereo_camera.md) §3.3 的 `z > 0` 口径一致）。

**Q11：能不能直接喂 `RealSenseCamera` 的深度图？**
能。RealSense 深度恒为米制 `CV_32FC1`、无效哨兵 `0.0f`，与本头默认参数（`valid_requires_positive_ = true`、`invert_ = true`）完全对齐。注意 `RealSenseCamera` 自己的四面板预览用的是一份**独立的局部实现**（见 [realsense_camera.md](./realsense_camera.md) §5），两者口径一致但实现独立，改一侧时不要以为另一侧会跟着变。

**Q12：这个头会不会拖慢编译？**
很轻：只 include `opencv2/core.hpp` 与 `opencv2/imgproc.hpp`（后者是为了 `cv::applyColorMap`），加上 4 个标准库头与两个仓库内的小头。不拉 `camera_base.h`（也就不会连带 `windows.h`、`mfapi.h`、`thread/pool.hpp`）。只做深度可视化的 TU 直接 include 本头，比经 `stereo_camera.h` 引入便宜得多。

# orb 模块手册

> 模块文件：声明 `include/CV/algo/orb.h`；实现 `src/CV/algo/orb.cpp`
> 职责：ORB 特征检测/描述（含 CLAHE 预处理、均匀网格筛选、LSD 线特征）与三种描述子匹配（BF / Good / FLANN-LSH）。
> 交叉链接：[felzenszwalb.md](./felzenszwalb.md)、[../error.md](../error.md)、[../camera/rgb_camera.md](../camera/rgb_camera.md)、[../README.md](../README.md) §4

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
| 职责边界 | 只做特征提取与匹配；不做单应估计、不做大场景拼接（调用方自行接 `cv::findHomography`） |
| 两种使用形态 | `OrbDetector`（复用 ORB 实例与灰度缓冲，适合逐帧）；四个自由函数（每次构造独立 detector，适合单次调用） |
| 设计要点 1 | 参数最大化透传 `cv::ORB::create`；默认值针对低纹理 + 均匀分布场景调低 `fast_threshold`（10） |
| 设计要点 2 | 均匀网格筛选：按网格分桶、桶内 response 降序 + 桶内贪心 NMS、**跨桶互不抑制**，避免特征扎堆 |
| 设计要点 3 | CLAHE 与 LSD 都是"配置了才启用"（`clahe_clip > 0`、`enable_lsd = true`），默认关闭 |
| 设计要点 4 | 日志去重：`last_logged_count_` 记录上次打印的检出数量，数量不变不重复打日志（逐帧调用不刷屏） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/algo/orb.h"      // 注意：CV/cv.h 不含本头
```

```text
orb.h
├── <opencv2/core.hpp> / <opencv2/features2d.hpp>（cv::ORB）
├── <opencv2/imgproc.hpp>（cv::CLAHE）
├── <vector>
├── #include "CV/error.h"
└── #include "mylib/result.hpp"
```

实现文件额外依赖：`<opencv2/features2d.hpp>`（`BFMatcher`/`FlannBasedMatcher`/`LineSegmentDetector`）、`message/print.hpp`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct OrbConfig`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `n_features` | `int` | `500` | 最大特征点数，透传 `cv::ORB::create` |
| `scale_factor` | `float` | `1.2f` | 图像金字塔缩放系数 |
| `n_levels` | `int` | `8` | 金字塔层数 |
| `edge_threshold` | `int` | `31` | 边缘忽略宽度 |
| `first_level` | `int` | `0` | 起始金字塔层 |
| `wta_k` | `int` | `2` | 描述子 WTA 采样点数（注释建议 2 或 3） |
| `patch_size` | `int` | `31` | 描述子采样窗口 |
| `fast_threshold` | `int` | `10` | FAST 阈值（默认值低于 OpenCV 的 20，适配低纹理） |
| `nms_threshold` | `float` | `4.0f` | NMS 距离阈值（像素），`<=0` 禁用 NMS |
| `score_type` | `cv::ORB::ScoreType` | `HARRIS_SCORE` | 打分方式（`HARRIS_SCORE` / `FAST_SCORE`） |
| `uniform_grid` | `bool` | `true` | 启用网格均匀筛选 |
| `uniform_grid_cell` | `int` | `32` | 网格尺寸（像素），`<=0` 视为禁用网格 |
| `clahe_clip` | `float` | `0.0f` | `>0` 启用 CLAHE（建议 2.0f），0 关闭 |
| `clahe_tile` | `int` | `8` | CLAHE 分块数（tile×tile） |
| `enable_lsd` | `bool` | `false` | 启用 LSD 线段检测（仅输出线段，无线段描述子） |

### 3.2 `struct OrbResult`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `key_points` | `std::vector<cv::KeyPoint>` | 空 | 筛选后的关键点 |
| `descriptors` | `cv::Mat` | 空 | 与 `key_points` 同序的描述子（`CV_8U`，N×32） |
| `detected_count` | `int` | `0` | 等于 `key_points.size()` |
| `line_segments` | `std::vector<cv::Vec4f>` | 空 | `(x1,y1,x2,y2)`，仅 `enable_lsd=true` 时填充 |

### 3.3 `class OrbDetector`

| 成员 | 签名 |
|---|---|
| 构造 | `explicit OrbDetector(const OrbConfig& cfg = {})` |
| 检测+描述 | `mylib::result<OrbResult, cv_error> detect_and_compute(const cv::Mat& image, const cv::Mat& mask = cv::Mat())` |
| 仅检测 | `mylib::result<std::vector<cv::KeyPoint>, cv_error> detect(const cv::Mat& image, const cv::Mat& mask = cv::Mat())` |
| private | `prepare_gray`、`grid_select`，成员 `cfg_` / `orb_` / `clahe_` / `gray_buf_` / `last_logged_count_` |

<a id="4"></a>
## 4. API 参考

### 4.1 `OrbDetector` 构造

流程：

1. `cv::ORB::create(n_features, scale_factor, n_levels, edge_threshold, first_level, wta_k, score_type, patch_size, fast_threshold)`（九参数顺序即源码顺序）。
2. `clahe_clip > 0` → `cv::createCLAHE(clahe_clip, Size(clahe_tile, clahe_tile))`。

无错误通道；参数非法由 OpenCV 内部断言决定。

### 4.2 `detect_and_compute`

```cpp
mylib::result<OrbResult, cv_error> detect_and_compute(
    const cv::Mat& image, const cv::Mat& mask = cv::Mat());
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `image` | `const cv::Mat&` | — | 输入图；`channels() >= 3` 走 BGR2GRAY，否则 copyTo 当灰度 |
| `mask` | `const cv::Mat&` | 空 | 空即全图有效；非空传给 ORB（`cv::noArray()` 与 mask 二选一） |

成功：`OrbResult`。失败：

| 失败点 | 返回 | 附带 message |
|---|---|---|
| `image.empty()` | `empty_input` | "输入图像为空" |
| `prepare_gray` 返回非 success | 透传该码 | "灰度预处理失败"（当前 `prepare_gray` 恒返回 `success`，此分支不可达） |

流程（与实现一致）：

1. 空输入判定。
2. `prepare_gray`：`channels() >= 3` → `cvtColor(BGR2GRAY, gray_buf_)`，否则 `image.copyTo(gray_buf_)`（注释说明：拷贝到成员缓冲以保证 CLAHE 输入/输出生命周期一致）；`clahe_` 存在则 `apply(gray_buf_, gray_buf_)` 原地增强。
3. `orb_->detectAndCompute(gray_buf_, mask.empty() ? noArray() : mask, key_points, descriptors)`。
4. 网格筛选（条件：`(uniform_grid || nms_threshold > 0) && key_points.size() > 1`）：
   - `grid_select(key_points)` 得保留下标。
   - 同步过滤 `key_points` 与 `descriptors`（描述子按 `row(idx).copyTo(new_row(i))` 逐行搬）。
5. `detected_count = key_points.size()`。
6. `enable_lsd` → `createLineSegmentDetector()->detect(gray_buf_, lines)` 写入 `line_segments`。
7. 日志去重后返回。

> ⚠️ 关键点数为 1 时跳过筛选分支（`size() > 1` 条件），此时 `descriptors` 保持 ORB 原始输出，未做行重排。

> ⚠️ `grid_select` 在 `uniform_grid=false 且 nms_threshold>0` 时走"全局 response 降序 + 全局 NMS"；两者都关闭时（`nms_threshold<=0`）返回全部下标（按 response 降序），不剔除。

> ⚠️ 第 4 步中 `filtered_desc` 在 `descriptors` 为空时保持空 Mat（例如全图无特征）。

### 4.3 `detect`

签名同 4.2，返回 `std::vector<cv::KeyPoint>`。与 `detect_and_compute` 差异：只调 `orb_->detect`，不做描述子，不做 LSD；筛选只过滤关键点 vector。

> 💡 `orb_->detect` 调用未传 mask（源码为 `orb_->detect(gray_buf_, key_points, mask.empty() ? cv::noArray() : mask)`，实际有传）。两者 mask 语义一致。

### 4.4 `grid_select`（private，行为对使用者可见）

| 配置组合 | 行为 |
|---|---|
| `uniform_grid=false` 且 `nms_threshold<=0` | 返回全部下标，按 `response` 降序 |
| `uniform_grid=false` 且 `nms_threshold>0` | 全局 response 降序 + 全局贪心 NMS（两两距离 `< nms_threshold` 抑制） |
| `uniform_grid=true` 且 `uniform_grid_cell<=0` | 同上（`cell<=0` 视作禁用网格） |
| `uniform_grid=true` 且 `cell>0` 且 `nms_threshold>0` | 以特征点坐标极值建网格分桶，桶内 response 降序 + 桶内贪心 NMS；跨桶不抑制（比较时用 `dx>=cell \|\| dy>=cell` 快速跳过不同桶） |
| `uniform_grid=true` 且 `nms_threshold<=0` | 仍进网格分支，但 `thr2 = 0` 使距离条件永不成立，等价"桶内全保留" |

> ⚠️ 网格范围取的是**所有特征点的坐标极值**，不是图像尺寸。特征集中在左上角时，网格覆盖范围只到该区域，`cell` 的绝对意义随之改变。

### 4.5 自由函数

```cpp
mylib::result<OrbResult, cv_error> orb_detect_and_compute(
    const cv::Mat& image, const OrbConfig& cfg = {}, const cv::Mat& mask = cv::Mat());
mylib::result<std::vector<cv::KeyPoint>, cv_error> orb_detect(
    const cv::Mat& image, const OrbConfig& cfg = {}, const cv::Mat& mask = cv::Mat());
```

各自 `OrbDetector detector(cfg); return detector.detect_and_compute(image, mask);`。每次调用重建 ORB 实例，逐帧使用请改用 `OrbDetector`。

### 4.6 `orb_match`（BF）

```cpp
mylib::result<std::vector<cv::DMatch>, cv_error> orb_match(
    const cv::Mat& desc1, const cv::Mat& desc2);
```

流程：`BFMatcher(NORM_HAMMING, /*crossCheck=*/true)` → `match` → 按 `distance` 升序排序 → `_log` 输出匹配数。

失败：任一描述子为空 → `empty_input`（"描述子为空"）。

> 交叉检查（crossCheck）意味着 A→B 与 B→A 必须互为最近邻才保留，结果条数 `<= min(M,N)`，更严格但更少。

### 4.7 `orb_match_good`（KNN + Lowe ratio）

```cpp
mylib::result<std::vector<cv::DMatch>, cv_error> orb_match_good(
    const cv::Mat& desc1, const cv::Mat& desc2, float ratio_thresh = 0.75f);
```

流程：`BFMatcher(NORM_HAMMING)`（**无 crossCheck**）→ `knnMatch(..., 2)` → 保留 `m[0].distance < ratio_thresh * m[1].distance` 的首邻 → 按 `distance` 升序排序 → `_log` "良好匹配 X/Y"。

失败：空描述子 → `empty_input`。

> ⚠️ 只有 KNN 返回 2 个邻居时 (`m.size() == 2`) 才做 ratio 判定；`desc2` 只有 1 条描述子时所有 KNN 结果 size==1，全部被丢弃，返回空 vector（成功但无匹配）。

### 4.8 `orb_match_flann`（FLANN + LSH）

```cpp
mylib::result<std::vector<cv::DMatch>, cv_error> orb_match_flann(
    const cv::Mat& desc1, const cv::Mat& desc2, float ratio_thresh = 0.75f);
```

流程：

1. 空判定 → `empty_input`。
2. `desc1.type() != CV_8U || desc2.type() != CV_8U` → `invalid_param`（"FLANN/LSH 匹配要求 CV_8U 描述子"）。
3. `cv::flann::LshIndexParams(12, 20, 1)`（12 张哈希表 / key 20 位 / 多探查 1 次）构造 `FlannBasedMatcher`。
4. `knnMatch(..., 2)` → ratio test（同 4.7）→ 升序排序 → `_log` "FLANN 匹配 X/Y"。

> 💡 LSH 召回有限，ratio test 需要 2 个近邻，故 `knnMatch(k=2)` 而不是 1。大规模特征（数千条以上）时明显快于 BF。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 输入深度 | 按 `cv::Vec3b`/灰度处理，`channels()>=3` 即 `cvtColor(BGR2GRAY)`。4 通道输入会走 BGR2GRAY（OpenCV 支持 4 通道源） |
| 空图 / 无纹理图 | `detectAndCompute` 可能返回 0 个关键点、空 descriptors；结果为成功 + 空集合 |
| 幂等 | 同图 + 同配置输出一致（ORB 无随机性）；`gray_buf_` 复用不会在多次调用间累积（每次覆盖写入） |
| CLAHE 原地 | `clahe_->apply(gray_buf_, gray_buf_)` 原地；同一 detector 多次调用不残留 |
| 描述子与关键点同步 | 网格筛选同步重排 `descriptors` 行，索引严格对应 |
| 线程安全 | detector 实例有可变成员（`gray_buf_`、`last_logged_count_`），**不可**跨线程共享同一实例 |
| 日志量 | 检出数量变化才打印；逐帧稳定场景几乎无日志 |

错误码小结：本模块只使用 `empty_input` 与 `invalid_param`（后者仅 FLANN 的类型校验）。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

### 6.1 典型用法：单次检测 + 匹配

```cpp
#include "CV/algo/orb.h"
#include <cstdio>

int main() {
    cv::Mat img1(480, 640, CV_8UC3, cv::Scalar(30, 30, 30));
    cv::Mat img2 = img1.clone();
    for (int i = 0; i < 60; ++i) {                       // 画一些纹理保证有特征
        cv::Point p(20 + i * 8, 30 + (i % 7) * 50);
        cv::circle(img1, p, 6, cv::Scalar(200, 200, 200), -1);
        cv::circle(img2, p + cv::Point(4, 2), 6, cv::Scalar(200, 200, 200), -1);
    }

    auto r1 = CV::algo::orb_detect_and_compute(img1);
    auto r2 = CV::algo::orb_detect_and_compute(img2);
    if (!r1.ok() || !r2.ok()) { std::puts("检测失败"); return 1; }

    std::printf("kp=%d/%d\n", r1.value().detected_count, r2.value().detected_count);

    auto m = CV::algo::orb_match_good(r1.value().descriptors, r2.value().descriptors);
    std::printf("good matches=%zu\n", m.value().size());
    return 0;
}
```

### 6.2 进阶用法：低纹理增强 + 线特征 + 复用实例逐帧

```cpp
#include "CV/algo/orb.h"
#include <cstdio>
#include <vector>

int main() {
    CV::algo::OrbConfig cfg;
    cfg.n_features = 800;
    cfg.clahe_clip = 2.0f;        // 启用 CLAHE（低纹理场景收益明显）
    cfg.clahe_tile = 8;
    cfg.enable_lsd = true;        // 附带线段检测
    cfg.uniform_grid_cell = 24;   // 更细的均匀网格

    CV::algo::OrbDetector det(cfg);   // 实例复用，避免逐帧重建 ORB

    std::vector<cv::Mat> frames(3, cv::Mat(360, 640, CV_8UC3, cv::Scalar(15, 15, 15)));
    for (size_t f = 0; f < frames.size(); ++f) {
        cv::line(frames[f], {50, 40 + 30 * (int)f}, {520, 200}, {180, 180, 180}, 2);
        auto r = det.detect_and_compute(frames[f]);
        if (r.ok())
            std::printf("frame %zu: kp=%d lines=%zu\n", f,
                        r.value().detected_count, r.value().line_segments.size());
    }
    return 0;
}
```

### 6.3 错误处理范式

```cpp
#include "CV/algo/orb.h"
#include <cstdio>

int main() {
    cv::Mat desc_bad = cv::Mat::zeros(10, 32, CV_32F);   // 非 8U
    cv::Mat desc_ok  = cv::Mat::ones(10, 32, CV_8U);

    auto f = CV::algo::orb_match_flann(desc_bad, desc_ok);
    if (!f.ok()) {
        using CV::cv_error;
        std::printf("code=%d msg=%s\n", static_cast<int>(f.error()), f.message().c_str());
        // 预期输出：code=2 msg=FLANN/LSH 匹配要求 CV_8U 描述子
    }

    cv::Mat empty;
    auto e = CV::algo::orb_match(empty, desc_ok);
    std::printf("empty case: %s\n", CV::cv_error_message(e.error()));  // 预期输出：空输入
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**为什么 `orb_match` 结果比 `orb_match_good` 多/少？**
`orb_match` 用 crossCheck 的一对一匹配，`orb_match_good` 用 KNN + ratio test。前者严格互匹配、后者允许单向；数量关系取决于描述子分布，不存在恒多恒少。

**特征点全挤在一个角上怎么办？**
开 `uniform_grid`（默认已开），必要时减小 `uniform_grid_cell`。网格分桶 + 桶内 NMS 就是为解决扎堆设计的。注意网格范围按特征点极值算（§4.4）。

**`detect` 和 `detect_and_compute` 的筛选结果点数一样吗？**
一样（同样的 `grid_select` 逻辑与同样的条件 `size() > 1`）。差异只在描述子与 LSD。

**要拿线段做什么后处理？**
`line_segments` 是 `(x1,y1,x2,y2)` 的 `cv::Vec4f` 列表，来自 `cv::LineSegmentDetector::detect`，不含描述子，不能直接跨帧匹配。

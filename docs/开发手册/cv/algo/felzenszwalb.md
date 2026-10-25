# felzenszwalb 模块手册

> 模块文件：声明 `include/CV/algo/felzenszwalb.h`；实现 `src/CV/algo/felzenszwalb.cpp`
> 职责：Felzenszwalb 快速图分割（超像素），输出整数标签图或彩色标签图；附两版"按区域裁剪子图"的提取函数。
> 交叉链接：[orb.md](./orb.md)、[../error.md](../error.md)、[../README.md](../README.md) §4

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
| 职责边界 | 只做像素级分割与区域 bbox 裁剪；不做轮廓多边形化、不做掩码输出 |
| 算法骨架 | 相邻像素建边 → 边权 = RGB 平方距离 → 按权升序（并行排序）→ 并查集贪心合并（阈值 `Int(C)+k/|C|`）→ 小区域强制并入邻居 |
| 设计要点 1 | `k` 在进入算法前做 `k = k*k` 平方（与权重的平方距离量纲匹配） |
| 设计要点 2 | 边只连右邻与下邻（每像素最多 2 条边），总边数约 `2N` |
| 设计要点 3 | 彩色图用固定种子 `cv::RNG rng(12345)` 生成各区域颜色，同图重复调用颜色稳定 |
| 设计要点 4 | 边排序用 `std::sort(std::execution::par_unseq, ...)`，依赖 TBB/PSSE 并行算法 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/algo/felzenszwalb.h"   // "CV/cv.h" 已含
```

```text
felzenszwalb.h
├── <opencv2/core.hpp> / <vector>
├── #include "CV/error.h"
└── #include "mylib/result.hpp"
```

实现文件额外依赖：`<opencv2/opencv.hpp>`、`<set>`、`<unordered_set>`、`<execution>`、`<algorithm>`、`message/print.hpp`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct Edge`

| 成员 | 类型 | 说明 |
|---|---|---|
| `a`, `b` | `int` | 像素线性索引（`y*width + x`） |
| `weight` | `float` | RGB 平方距离 |
| `operator<` | `bool` | 按 `weight` 升序（供排序） |

构造：`Edge(int a, int b, float w)`。

### 3.2 inline 辅助

```cpp
inline cv::Vec3f get_pixel(const cv::Mat& smoothed, int y, int x);
inline float color_distance(const cv::Vec3f& c1, const cv::Vec3f& c2);
```

| 函数 | 行为 |
|---|---|
| `get_pixel` | `smoothed.at<cv::Vec3f>(y, x)`。**要求 Mat 类型为 `CV_32FC3`** |
| `color_distance` | `dr²+dg²+db²`，返回平方距离（不开方） |

<a id="4"></a>
## 4. API 参考

### 4.1 `felzenszwalb`

签名（逐字）：

```cpp
mylib::result<cv::Mat, cv_error> felzenszwalb(
    const cv::Mat& img,
    float sigma = 0.8f,
    float k = 125.0f,
    int min_size = 200,
    bool colored = false);
```

| 参数 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `img` | `const cv::Mat&` | — | `CV_8UC3` 或 `CV_32FC3` |
| `sigma` | `float` | `0.8f` | 高斯模糊 σ（`GaussianBlur`，核尺寸传 `Size(0,0)` 由 σ 推导） |
| `k` | `float` | `125.0f` | 区域阈值超参；头注释给出经验值：100 精细 / 300 中等 / 500 粗略 |
| `min_size` | `int` | `200` | 最小区域像素数，小于该值的区域被强制并入邻居 |
| `colored` | `bool` | `false` | `true` 返回 `CV_8UC3` 彩色标签图；`false` 返回 `CV_32SC1` 整数标签图 |

成功：标签图（尺寸与输入一致）。
失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `img.empty() \|\| img.channels() != 3` | `empty_input` | `_err` "<felzenszwalb> 输入图像为空，或通道不为3" |
| `type()` 既非 `CV_8UC3` 也非 `CV_32FC3` | `invalid_param` | `_err` "<felzenszwalb> 输入图像格式不正确！" |

处理流程（与实现一致）：

1. 两项输入校验（顺序：先空/通道，再类型）。
2. `CV_8UC3` → `convertTo(image, CV_32F)`（值域仍 0..255）；`CV_32FC3` → `clone()`。
3. `k = k * k`。
4. `cv::GaussianBlur(image, image, Size(0,0), sigma, sigma)`。
5. 建边：逐像素，右邻存在则加 `(idx, idx+1, color_distance)`；下邻存在则加 `(idx, idx+width, ...)`。`edges.reserve(N*2)`。
6. `std::sort(par_unseq, edges.begin(), edges.end())`（按 `Edge::operator<` 升序）。
7. `Universe u; u.init(N, k)`：每像素一个集合，`size=1`、`threshold=k`。
8. 贪心合并：对每条边取两端根 `a`/`b`，若不同根，取 `c = min(threshold[a], threshold[b])`，`e.weight <= c` 时 `join(a,b,e.weight,k)`，其中 `threshold[new_root] = edge_w + k/size`。
9. 小区域清理：再次遍历全部边，两端根不同且任一端 `size < min_size` → 无条件 `join`。
10. 建标签图：遍历 `0..N-1` 找根，根→连续 label 映射（从 0 递增），写 `labels.at<int>(y,x)`。
11. `colored` 分支：新建 `CV_8UC3`，固定种子 RNG 逐区域 `setTo(color, labels == seg_id)`，返回彩色图；否则返回 `labels`。

### 4.2 `get_mats_from_labels`

```cpp
mylib::result<std::vector<cv::Mat>, cv_error> get_mats_from_labels(
    const cv::Mat& image, const cv::Mat& labels);
```

| 参数 | 说明 |
|---|---|
| `image` | 原图（裁剪源） |
| `labels` | 必须 `CV_32SC1` 或 `CV_8UC1`，尺寸与 `image` 一致 |

失败：

| 失败点 | 返回 | 附带日志 |
|---|---|---|
| `labels.empty() \|\| image.empty() \|\| labels.size() != image.size()` | `empty_input` | `_err` |
| `labels.type()` 非 `CV_32SC1`/`CV_8UC1` | `invalid_param` | `_err` |

流程：

1. 两项校验。
2. `unordered_set<int> seen` 收集唯一标签（首次出现顺序记录进 `unique_labels`）。
3. 每个标签：`mask = (labels == label)` → `findNonZero` → `boundingRect` → `image(bbox).clone()` 追加。
4. `points` 为空时 `continue`（该标签被跳过，不产生输出）。

> ⚠️ 输出是**区域外接矩形裁剪图**，不是区域掩码抠图：矩形内其他区域像素会被带进来。要干净抠图需自行用 `mask` 做 `copyTo(dst, mask)`。

> ⚠️ `CV_8UC1` 标签图会用 `MatConstIterator_<int>` 遍历，字节宽度不匹配（8UC1 每元素 1 字节，`at<int>` 语义 4 字节）。源码允许 `CV_8UC1` 但迭代路径按 `int` 解读，实际应传 `felzenszwalb(colored=false)` 的 `CV_32SC1` 输出。

### 4.3 `get_mats_from_colored`

```cpp
mylib::result<std::vector<cv::Mat>, cv_error> get_mats_from_colored(
    const cv::Mat& image, const cv::Mat& colored);
```

失败：`colored.empty() || image.empty() || colored.size() != image.size()` → `empty_input`（`_err`）。

流程：

1. 校验（**不校验类型**）。
2. `colored.type() != CV_8UC3` → `convertTo(colored_8u, CV_8UC3)`。
3. `std::set<cv::Vec3b, Vec3bCompare>` 收集唯一颜色（字典序排序）。
4. 每个颜色：`split` → 三通道分别比较 → `mask = b&g&r` → `findNonZero` → `boundingRect` → 裁剪 clone。

> ⚠️ `cv::split(colored_8u, channels)` 在逐颜色循环**内部**（每个颜色都 split 一次）。颜色数多时代价为 `O(颜色数 × 像素数)`，明显高于 labels 版本。

> ⚠️ 不同区域可能撞色（固定种子的 `rng.uniform(0,256)³` 在大 label 数下会重复），撞色的两个区域会被当作同一"颜色"合并出一个跨越两区域的 bbox。用 `get_mats_from_labels` 可规避。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 标签连续性 | `false` 分支输出的 label 从 0 起连续，但**不保证**与原区域面积或位置有任何顺序关系 |
| 区域数控制 | 只能通过 `k`（阈值）与 `min_size`（合并下限）间接控制；无"目标区域数"参数 |
| `sigma` 为 0 | `GaussianBlur` 核 0×0 + σ=0 → OpenCV 视为不做模糊（保留原图）；实测行为以 OpenCV 为准 |
| `k` 很小 | `k=1` 时 `threshold` 初值 1，几乎不合并 → 超像素极碎，`min_size` 兜底会把小区域吞进邻近 |
| 大图内存 | `edges` 每条边含 `int,int,float`（可能带对齐），约 2N 条；4K 图（33MP）边集是数百 MB 量级 |
| 并行 | `par_unseq` 排序需要 `<execution>` 与 TBB（MSVC 需 `/std:c++17` + `<pschtask>` 或 TBB）；不可用时编译期即报错 |
| 确定性 | 并行排序不稳定但比较键唯一（同权边顺序可能变化），极端情况下合并顺序差异可致 label 编号不同；彩色分支颜色由固定种子保证一致 |
| 输入通道 | 必须 3 通道；单通道图需先 `cvtColor(GRAY2BGR)` |

错误码使用：`empty_input`（空/通道/尺寸）、`invalid_param`（类型/格式）。

<a id="6"></a>
## 6. 完整示例

```cpp
#include "CV/algo/felzenszwalb.h"
#include <cstdio>

int main() {
    cv::Mat img(480, 640, CV_8UC3, cv::Scalar(200, 200, 200));
    cv::rectangle(img, {80, 60}, {300, 260}, cv::Scalar(30, 30, 200), -1);
    cv::circle(img, {480, 200}, 90, cv::Scalar(40, 180, 40), -1);

    // ① 整数标签图
    auto labels = CV::algo::felzenszwalb(img, 0.8f, 125.0f, 200, false);
    if (!labels.ok()) { std::printf("分割失败\n"); return 1; }
    std::printf("labels %dx%d type=%d\n", labels.value().cols,
                labels.value().rows, labels.value().type());        // 预期输出：640x480 type=0（CV_32SC1）

    // ② 按标签裁剪子图
    auto mats = CV::algo::get_mats_from_labels(img, labels.value());
    std::printf("regions=%zu\n", mats.value().size());

    // ③ 彩色分割图可视化
    auto colored = CV::algo::felzenszwalb(img, 0.8f, 300.0f, 200, true);
    std::printf("colored %dx%d type=%d\n", colored.value().cols,
                colored.value().rows, colored.value().type());     // 640x480 type=16(CV_8UC3)

    // ④ 错误处理范式
    cv::Mat gray(480, 640, CV_8UC1);
    auto bad = CV::algo::felzenszwalb(gray);
    if (!bad.ok()) std::printf("%s\n", CV::cv_error_message(bad.error()));  // 空输入（通道≠3）
    return 0;
}
```

> 未运行验证：区域数量与 label 上界依赖具体图像与参数，本环境未编译执行；`type` 与错误分支结论来自源码逐条核对。

<a id="7"></a>
## 7. 常见问题

**分割结果太碎/太粗，调哪个参数？**
`k` 控制粒度（注释给的口径：100 精细 / 300 中等 / 500 粗略），注意内部会 `k = k*k`；`min_size` 控制最小区域（低于它会被强制并入邻居）。`sigma` 调预处理平滑强度。

**返回的 `labels` 能直接当掩码用吗？**
可以。`(labels == id)` 得到该区域二值掩码。`get_mats_from_*` 给的是 bbox 裁剪，不是掩码抠图（见 §4.2）。

**为什么 `get_mats_from_colored` 比 labels 版慢很多？**
每个唯一颜色都重新 `split` 整图并做三通道比较（§4.3）。区域多时优先用 `get_mats_from_labels`。

**`colored=true` 的颜色每次运行都不一样？**
不会。RNG 种子固定 12345，同一分割流程颜色可复现；但撞色会让多区域共用一个颜色。

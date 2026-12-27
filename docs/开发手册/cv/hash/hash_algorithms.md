# hash_algorithms 模块手册

> 模块文件：声明 `include/CV/hash/hash_algorithms.h`；实现 `src/CV/hash/hash_algorithms.cpp`
> 职责：四种感知/统计哈希的图像→`uint64_t` 计算，以及四合一并行计算 `compute_all`。
> 交叉链接：[hash_types.md](./hash_types.md)、[hash_utils.md](./hash_utils.md)、[hash_database.md](./hash_database.md)、[../README.md](../README.md) §4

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
| 职责边界 | 纯计算，无状态、不落盘；返回裸 `hash_value`（无错误码，空输入不校验） |
| 设计要点 1 | 三个几何哈希都走"灰度 → resize → 比较 → 置位"同一模式；比较方向各不相同（见 §5 表） |
| 设计要点 2 | `compute_all` 用 `thread::get_pool().submit` 把四种哈希并到 4 个任务，再逐个 `get()` 串行汇合 |
| 设计要点 3 | 全部函数**不做输入校验**：空 `cv::Mat` 会让 `cvtColor`/`resize` 抛 `cv::Exception`，调用方需自行防御 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/hash/hash_algorithms.h"   // "CV/cv.h" 不含（cv.h 只含 types/database/library，
                                        // 二者已 include hash_algorithms.h 的实现，声明可见）
```

> 💡 实际路径：`hash_database.h` 和 `hash_library.h` 不 include `hash_algorithms.h`（只在 `.cpp` 中 include），因此 `#include "CV/cv.h"` **看不到** `average_hash` 等函数声明。要用这四个自由函数须显式 `#include "CV/hash/hash_algorithms.h"` 或 `#include "CV/hash/image_hash.h"`（后者是门面头）。

```text
hash_algorithms.h
├── <opencv2/opencv.hpp>
├── #include "hash_types.h"
└── #include "../../thread/pool.hpp"   → include/thread/pool.hpp
```

<a id="3"></a>
## 3. 类型定义

无新类型（复用 `CV::hash::hash_value` / `CombinedHash`，见 [hash_types.md](./hash_types.md)）。

<a id="4"></a>
## 4. API 参考

### 4.1 `average_hash`

```cpp
hash_value average_hash(const cv::Mat& image);
```

流程（与实现一致）：

1. `channels() > 1` → `cvtColor(BGR2GRAY)`；否则原样。
2. `resize` 到 `8×8`（默认 `INTER_LINEAR`）。
3. `mean(resized)[0]` 取全局均值 `mean`。
4. 遍历 64 像素，`resized.at<uchar>(y,x) >= mean` 时置位 `hash |= 1ull << (y*8 + x)`。

返回：位序为行优先，`(y,x)` 对应 bit `y*8+x`（bit0 = 左上）。

| 输入 | 行为 |
|---|---|
| 空 Mat | `cvtColor`/`resize` 抛 `cv::Exception` |
| 纯色图 | 全部像素 `>= mean` 成立 → 返回全 1（`0xFFFFFFFFFFFFFFFF`） |
| 16U / 32F | `at<uchar>` 按 8U 解读，结果错乱 |

### 4.2 `difference_hash`

```cpp
hash_value difference_hash(const cv::Mat& image);
```

流程：

1. 灰度化同上。
2. `resize` 到 `9×8`（宽 9、高 8）。
3. 遍历 `y ∈ [0,8)`、`x ∈ [0,8)`：`resized.at<uchar>(y,x) > resized.at<uchar>(y,x+1)` 时置 bit `y*8+x`。

> 每行比较 8 次，最后一列只作为右侧操作数参与，不单独置位。

### 4.3 `perceptual_hash`

```cpp
hash_value perceptual_hash(const cv::Mat& image);
```

流程：

1. 灰度化。
2. `resize` 到 `32×32` → `convertTo(CV_32F)`。
3. `cv::dct(float_img)`（2D DCT）。
4. 取左上 `8×8` ROI（低频）。
5. 求 ROI 均值 `mean`，`low_freq.at<float>(y,x) > mean` 时置 bit `y*8+x`。

> 💡 与常见 pHash 实现一致：均值比较时**排除 DC 分量与否未做特殊处理**，本实现包含 (0,0) DC 项参与均值与比较。

### 4.4 `color_hist_hash`

```cpp
hash_value color_hist_hash(const cv::Mat& image);
```

流程（与实现一致）：

1. `channels()==1` → `cvtColor(GRAY2BGR)`；否则原样当 BGR。
2. `split` 成 B/G/R 三通道，各算 16 bin 直方图（范围 `[0,256]`）。
3. 各直方图 `normalize(..., 0, 15, NORM_MINMAX)`（缩放到整数 0..15，即每 bin 4 bit）。
4. 打包：`for i in 0..15`，`pos = 3*i`
   - `hash |= bv << pos`
   - `hash |= gv << (pos + 16)`
   - `hash |= rv << (pos + 32)`

> ⚠️ 该打包方式有两个实现级缺陷，手册如实记录：
> 1. **位域重叠**：每个 bin 值占 4 bit，但 `pos` 每次只前进 3。相邻 bin 的位区间重叠 1 bit（i=0 的 bv 占 bit 0..3，i=1 的 bv 占 bit 3..6），`|=` 叠加后无法反解出各 bin 计数。它仍是一个稳定的 64 位指纹（同图同值），但"颜色直方图哈希"的信息容量已被重叠损失。
> 2. **移位越界（未定义行为）**：`rv` 的移位量 `pos+32 = 3i+32`，`i >= 11` 时移位量达到 65..77，超过 `uint64_t` 的 63 位上限；`i == 15` 时 `gv` 的移位量 61 也使 4 位值跨到 bit 64。C++ 标准下移位量 ≥ 类型宽度是 UB，实际结果依平台（x86 通常按移位量模 64 处理）。
> 结论：`color_hist_hash` 的输出在同机、同编译配置下稳定可用，但**不宜作为跨平台/跨版本持久化的指纹**，也不宜在数据库里长期混用不同构建生成的 `chash`。已在待确认清单登记。

### 4.5 `compute_all`

```cpp
CombinedHash compute_all(const cv::Mat& image);
```

流程：

1. `thread::get_pool().submit(...)` 提交四个 lambda（分别调四种哈希）。
2. 依次 `f1.get()`…`f4.get()` 组装 `CombinedHash{ahash, dhash, phash, chash}` 返回。

| 失败点 | 表现 |
|---|---|
| 线程池未初始化 | 由 `thread::pool` 自身行为决定（本函数不检查）；若池未就绪，`submit` 语义见 runtime 分支手册（docs/开发手册/runtime/03_api_thread_pool.md） |
| 空输入 | 异常在任务线程内抛出，`get()` 时重新抛出 |

<a id="5"></a>
## 5. 行为详解

四种哈希的比较方向与置位规则对照：

| 函数 | 采样尺寸 | 比较 | 置位条件 | 位数使用 |
|---|---|---|---|---|
| `average_hash` | 8×8 | 与全局均值 | `>= mean` | 64（全用） |
| `difference_hash` | 9×8（宽 9） | 与右邻像素 | `> 右邻` | 64 |
| `perceptual_hash` | 32×32 → DCT → 8×8 | 与低频块均值 | `> mean` | 64 |
| `color_hist_hash` | 直方图 BGR 各 16 bin | 无比较，直接打包 | — | 64（含重叠与越界，见 §4.4） |

| 主题 | 行为 |
|---|---|
| 尺寸/长宽比 | 三种几何哈希都 resize 到固定小尺寸，长宽比失真被吸收；宽高比极端不同的图可能得到相近哈希 |
| 旋转/镜像 | 均不 invariant（dHash 方向敏感，pHash 的 DCT 低频同样敏感） |
| 灰度输入 | 三种几何哈希支持（`channels()>1` 才转灰度）；`color_hist_hash` 也支持（1 通道转 BGR） |
| 性能 | 单张 1080p：四哈希并一次约几毫秒（resize 主导）；`compute_all` 的 4 任务并发收益有限 |
| 稳定性 | 除 `color_hist_hash` 的 UB 外，其余三个跨平台稳定 |

<a id="6"></a>
## 6. 完整示例

```cpp
#include "CV/hash/hash_algorithms.h"
#include "CV/hash/hash_utils.h"
#include <cstdio>

int main() {
    cv::Mat img(480, 640, CV_8UC3, cv::Scalar(30, 90, 150));
    cv::rectangle(img, {80, 60}, {400, 300}, cv::Scalar(255, 255, 255), -1);

    std::printf("a=%016llx\n", (unsigned long long)CV::hash::average_hash(img));
    std::printf("d=%016llx\n", (unsigned long long)CV::hash::difference_hash(img));
    std::printf("p=%016llx\n", (unsigned long long)CV::hash::perceptual_hash(img));

    CV::hash::CombinedHash ch = CV::hash::compute_all(img);   // 需要 thread::pool 已初始化
    cv::Mat similar = img.clone();
    cv::rectangle(similar, {82, 62}, {402, 302}, cv::Scalar(250, 250, 250), -1);

    auto ch2 = CV::hash::compute_all(similar);
    std::printf("combined_sim=%.4f dist=%d\n",
                CV::hash::combined_similarity(ch, ch2),
                CV::hash::combined_distance(ch, ch2));   // 近似图：相似度接近 1.0

    // 纯色图：所有像素均 == 均值，aHash 的 `>= mean` 全部成立 → 64 位全 1
    cv::Mat black = cv::Mat::zeros(64, 64, CV_8UC3);
    std::printf("black_ahash=%016llx\n",
                (unsigned long long)CV::hash::average_hash(black));  // 预期输出：ffffffffffffffff
    return 0;
}
```

> 未运行验证：前三个哈希的具体十六进制值未在本环境编译执行；"纯色图 aHash = 全 1"（置位条件 `>= mean` 全部成立）与"近似图 combined 相似度接近 1.0"两条为源码分支推导结论。

<a id="7"></a>
## 7. 常见问题

**传空 Mat 为什么不返回错误而是崩溃/抛异常？**
本模块四个函数返回裸 `hash_value`，无错误通道。空输入会在 OpenCV 调用处抛 `cv::Exception`。调用前请自行判 `empty()`。

**`compute_all` 一定比顺序调四个函数快吗？**
不一定。四个任务并发提交，但每个内部又是单线程 OpenCV 调用，且 resize/DCT 本身已享受 OpenCV 内部并行。线程池饱和时 `compute_all` 反而更慢。

**`color_hist_hash` 的哈希能反解出各 bin 计数吗？**
不能。见 §4.4 的位域重叠说明。

**换一种 resize 插值会不会影响检索结果？**
会。三种几何哈希都依赖 resize 后的像素值，改插值方式即改指纹。数据库里的旧哈希需重建。

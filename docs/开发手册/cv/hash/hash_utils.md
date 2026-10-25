# hash_utils 模块手册

> 模块文件：`include/CV/hash/hash_utils.h`（header-only inline，无对应 `.cpp`）
> 职责：汉明距离与相似度计算（单哈希 / 组合哈希四个函数）。
> 交叉链接：[hash_types.md](./hash_types.md)、[hash_algorithms.md](./hash_algorithms.md)、[hash_database.md](./hash_database.md)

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
| 职责边界 | 四个无状态 inline 数学函数；不做图像计算、不做校验 |
| 设计要点 1 | 单哈希相似度分母写死 `64.0`（位宽），组合哈希分母写死 `256.0`（4 × 64） |
| 设计要点 2 | `combined_distance` 是四个 `hamming_distance` 的算术和，非加权；四种哈希权重相等 |
| 设计要点 3 | 汉明计数用 `std::bitset<64>::count()`，编译器可优化为 `popcnt` |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/hash/hash_utils.h"
```

依赖：`<bitset>`、`<algorithm>`、`hash_types.h`。命名空间 `CV::hash`。

<a id="3"></a>
## 3. 类型定义

无。

<a id="4"></a>
## 4. API 参考

### 4.1 `hamming_distance`

```cpp
inline int hamming_distance(hash_value h1, hash_value h2);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `h1` / `h2` | `hash_value`（`uint64_t`） | 两个 64 位哈希 |

返回：`[0, 64]`。流程：`std::bitset<64>(h1 ^ h2).count()`。

### 4.2 `similarity`

```cpp
inline double similarity(hash_value h1, hash_value h2);
```

返回：`1.0 - hamming_distance(h1,h2) / 64.0`，范围 `[0.0, 1.0]`。

### 4.3 `combined_distance`

```cpp
inline int combined_distance(const CombinedHash& h1, const CombinedHash& h2);
```

返回：`a + d + p + c` 四项汉明距离之和，范围 `[0, 256]`。

### 4.4 `combined_similarity`

```cpp
inline double combined_similarity(const CombinedHash& h1, const CombinedHash& h2);
```

返回：`1.0 - combined_distance(h1,h2) / 256.0`。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 相同输入 | `hamming_distance(h,h) = 0`，`similarity = 1.0` |
| 全反输入 | `hamming = 64`，`similarity = 0.0` |
| `chash` 权重 | 组合相似度里 `chash` 与其他三项等权，但其本身存在打包重叠问题（[hash_algorithms.md](./hash_algorithms.md) §4.4），实际判别力低于名义 64 位 |
| 阈值口径 | `find_similar` 用距离阈值（整数，默认 5）；`find_combined` 与 `HashLibrary::search` 用相似度阈值（默认 0.85，等价距离 ≤ 38） |
| 类型 | `similarity` 返回 `double`；`hamming_distance` 的除法 `/64.0` 为浮点除法，无整型截断 |

常见阈值换算：

| 距离阈值（单哈希） | 等价相似度 |
|---|---|
| 0 | 1.000 |
| 5 | 0.922 |
| 10 | 0.844 |
| 16 | 0.750 |

| 相似度阈值（组合） | 等价总距离 |
|---|---|
| 0.85 | ≤ 38 |
| 0.90 | ≤ 25 |
| 0.95 | ≤ 12 |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/hash/hash_utils.h"
#include <cstdio>

int main() {
    CV::hash::hash_value a = 0xFF00FF00FF00FF00ull;
    CV::hash::hash_value b = 0xFF00FF00FF00FF0Full;   // 低 4 位不同

    std::printf("dist=%d sim=%.4f\n",
                CV::hash::hamming_distance(a, b),
                CV::hash::similarity(a, b));           // 预期输出：dist=4 sim=0.9375

    CV::hash::CombinedHash c1{1, 2, 3, 4};
    CV::hash::CombinedHash c2{1, 2, 3, 4};
    std::printf("combined sim=%.3f dist=%d\n",
                CV::hash::combined_similarity(c1, c2),
                CV::hash::combined_distance(c1, c2));  // 预期输出：combined sim=1.000 dist=0
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**为什么不用 `__builtin_popcountll`？**
实现选了 `std::bitset<64>::count()`，主流编译器会降级为 popcnt，性能同级且可移植。

**组合相似度阈值设多少合适？**
0.85 是 `find_combined` 与 `HashLibrary::search` 的默认值（总距离 ≤ 38，平均每种哈希差 9.5 位）。对色彩敏感的场景可提到 0.9；对裁剪/缩放容忍度高的场景可降到 0.8。

**这些函数会做输入校验吗？**
不校验，也不需要：入参是纯数值，任何 `uint64_t` 都合法。

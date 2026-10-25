# hash_types 模块手册

> 模块文件：`include/CV/hash/hash_types.h`（header-only，无对应 `.cpp`）
> 职责：图像哈希的类型基础——`hash_value`、`hash_type` 枚举、`HashEntry`、`SearchResult`、`CombinedHash`，以及按类型读写条目的两个 inline 辅助。
> 交叉链接：[hash_algorithms.md](./hash_algorithms.md)、[hash_utils.md](./hash_utils.md)、[hash_database.md](./hash_database.md)、[../README.md](../README.md) §4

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
| 职责边界 | 只有数据定义与两个 switch 读写函数，无算法 |
| 设计要点 1 | 四种哈希都用同一个 `uint64_t` 承载，含义由 `hash_type` 区分 |
| 设计要点 2 | `HashEntry` 一条记录同时存四种哈希，检索时按 `hash_type` 选一列，避免分表 |
| 设计要点 3 | 主键是 `uid::UID`（来自 `include/id/uid.hpp`），持久化时以 `long long` 落盘 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/hash/hash_types.h"     // 通常经 hash_database.h 或 CV/cv.h 引入
```

依赖：`<cstdint>`、`<vector>`、`<string>`、`../../id/uid.hpp`（→ `include/id/uid.hpp`）。命名空间 `CV::hash`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `using hash_value = uint64_t;`

### 3.2 `enum class hash_type : uint8_t`

| 枚举值 | 底层值 | 含义 | 典型触发场景 |
|---|---|---|---|
| `average` | 0 | 均值哈希 aHash（8×8 与均值比较） | `find_similar` 的 `type` 实参；`index_[0]` |
| `difference` | 1 | 差值哈希 dHash（9×8 相邻像素比较） | `index_[1]` |
| `perceptual` | 2 | 感知哈希 pHash（32×32 DCT 低频） | `find_similar` 的默认 `type`；`index_[2]` |
| `color_hist` | 3 | 颜色直方图哈希（BGR 各 16 bin 位打包） | `index_[3]` |

> ⚠️ 枚举底层值与 `HashDatabase::index_[]` 数组下标一一对应（`index_[4]`），新增枚举值必须同时扩数组，否则越界。

### 3.3 `struct HashEntry`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `uid` | `uid::UID` | 默认构造 | 主键 |
| `ahash` | `hash_value` | `0` | 均值哈希 |
| `dhash` | `hash_value` | `0` | 差值哈希 |
| `phash` | `hash_value` | `0` | 感知哈希 |
| `chash` | `hash_value` | `0` | 颜色直方图哈希 |

### 3.4 `struct SearchResult`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `uid` | `uid::UID` | 默认构造 | 命中条目主键 |
| `score` | `double` | `0.0` | 相似度。`find_exact` 恒 `1.0`；`find_similar` 为 `1 - hamming/64`；`find_combined` 为 `1 - distance/256` |

### 3.5 `struct CombinedHash`

四字段 `ahash`/`dhash`/`phash`/`chash`，均 `hash_value = 0`。`compute_all` 的返回类型。

<a id="4"></a>
## 4. API 参考

### 4.1 `get_hash`

```cpp
inline hash_value get_hash(const HashEntry& e, hash_type type);
```

流程：`switch` 四路返回对应字段，`default` 返回 `0`。用于按类型取条目某列（`find_similar` 并行分块内部使用）。

### 4.2 `set_hash`

```cpp
inline void set_hash(HashEntry& e, hash_type type, hash_value v);
```

流程：`switch` 四路写对应字段，`default` 不写。

> ⚠️ `set_hash` 在本仓库当前无调用者（`HashDatabase::add` 直接逐字段赋值）。它是为增量重建索引预留的接口，行为未受测试覆盖。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 空哈希值歧义 | 四种哈希都可能自然得到 `0`（例如纯色图的 aHash 全 1 非零，但全黑图 dHash = 0）。`find_exact(0, ...)` 会命中所有哈希为 0 的条目 |
| `chash` 的位分布 | `color_hist_hash` 用 16 轮 `pos += 3` 的方式打包，每轮向 bit 位 `[pos, pos+3)`、`[pos+16, pos+19)`、`[pos+32, pos+35)` 区间写入 4 位 bin 值，区间存在**互相覆盖**（详见 [hash_algorithms.md](./hash_algorithms.md) §4.4）。`get_hash(e, color_hist)` 取到的就是这个打包结果，仍可用于汉明比较 |
| 组合距离量纲 | `CombinedHash` 四列各 64 bit，`combined_distance` 上界 256，`combined_similarity = 1 - d/256` |

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/hash/hash_database.h"
#include <cstdio>

int main() {
    CV::hash::HashEntry e;
    e.uid.generate();
    e.phash = 0xF0F0F0F0F0F0F0F0ull;

    std::printf("phash=%016llx\n", (unsigned long long)CV::hash::get_hash(e, CV::hash::hash_type::perceptual));
    // 预期输出：phash=f0f0f0f0f0f0f0f0

    CV::hash::set_hash(e, CV::hash::hash_type::average, 123);
    std::printf("ahash=%llu\n", (unsigned long long)e.ahash);   // 预期输出：ahash=123

    CV::hash::SearchResult r{e.uid, CV::hash::get_hash(e, CV::hash::hash_type::perceptual)};
    (void)r;
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**能只存一种哈希吗？**
`HashEntry` 结构固定四列，`HashDatabase::add` 恒调 `compute_all` 算齐四种。想省算力只能不用数据库，单独调 `CV::hash::perceptual_hash`。

**`hash_type` 的值能直接当索引用吗？**
`HashDatabase` 内部确实以 `index_[static_cast<int>(type)]` 使用（4 个槽位）。但这是私有实现细节，公开接口请用 `get_hash`/`set_hash`。

**`uid::UID` 怎么打印？**
`get_uuid()` 返回字符串形式，`get_uid()` 返回 `long long`；`HashLibrary` 归档图片文件名用的就是 `get_uuid()`。

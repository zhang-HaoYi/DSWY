# image_hash 模块手册

> 模块文件：`include/CV/hash/image_hash.h`（门面头，仅 7 行 include，无对应 `.cpp`）
> 职责：一次性引入 `hash` 子模块全部公开头文件。
> 交叉链接：[hash_types.md](./hash_types.md)、[hash_algorithms.md](./hash_algorithms.md)、[hash_utils.md](./hash_utils.md)、[hash_database.md](./hash_database.md)、[hash_library.md](./hash_library.md)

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
| 职责边界 | 无代码，只做聚合。等价于 `hash` 子模块的 `cv.h` |
| 与 `CV/cv.h` 的差异 | `cv.h` 引入了 `hash_types`、`hash_database`、`hash_library`，**未**引入 `hash_algorithms.h` 与 `hash_utils.h`。要直接调用 `average_hash`/`similarity` 等自由函数，需要引入本门面头（或单独引入那两个头） |
| 设计要点 | 引入顺序无副作用（各头之间已用 `#pragma once` 自洽） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/hash/image_hash.h"
```

完整引入树（逐字来自源码）：

```text
image_hash.h
├── hash_types.h
├── hash_utils.h
├── hash_algorithms.h
├── hash_database.h
└── hash_library.h
```

传递依赖：`<opencv2/opencv.hpp>`、`<nlohmann/json.hpp>`（经 `hash_library.h`）、`../../thread/pool.hpp`、`../../id/uid.hpp`、`<filesystem>`。

<a id="3"></a>
## 3. 类型定义

无。

<a id="4"></a>
## 4. API 参考

无 API。引入本头后可用的符号（按头分列）：

| 来源头 | 符号 |
|---|---|
| `hash_types.h` | `hash_value`、`hash_type`、`HashEntry`、`SearchResult`、`CombinedHash`、`get_hash`、`set_hash` |
| `hash_utils.h` | `hamming_distance`、`similarity`、`combined_distance`、`combined_similarity` |
| `hash_algorithms.h` | `average_hash`、`difference_hash`、`perceptual_hash`、`color_hist_hash`、`compute_all` |
| `hash_database.h` | `CV::hash::HashDatabase` |
| `hash_library.h` | `CV::hash::LibraryInfo`、`CV::hash::HashLibrary`、`to_json`、`from_json` |

> 💡 本头会带入 `nlohmann/json.hpp`（重量级编译开销）。只用单张图算哈希时，引 `hash_algorithms.h` + `hash_utils.h` 更省编译时间。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 全局别名 | `hash_database.h` 与 `hash_library.h` 都在**全局作用域**定义 `namespace fs = std::filesystem;`，`hash_library.h` 另定义 `using json = nlohmann::json;`。引入本头即引入这两个全局别名，可能与既有代码冲突 |
| 头文件保护 | 全部 `#pragma once`，重复包含无副作用 |

> ⚠️ `using json = nlohmann::json;` 位于全局命名空间是 `hash_library.h` 的实现事实。若你的工程另有 `json` 名称（例如 rapidjson 的 `using json = ...`），二者会冲突。规避方式：不要在同一编译单元同时引入 `CV/hash/image_hash.h`（或 `hash_library.h`）与另一套 JSON 别名。

<a id="6"></a>
## 6. 完整示例

> ⚠️ 以下示例为源码推导，未在本环境运行验证；编译与运行结果以实际工程为准。

```cpp
#include "CV/hash/image_hash.h"
#include <cstdio>

int main() {
    cv::Mat img(256, 256, CV_8UC3, cv::Scalar(10, 20, 30));

    CV::hash::CombinedHash ch = CV::hash::compute_all(img);   // 需要 thread::pool 已初始化
    std::printf("a=%016llx p=%016llx\n",
                (unsigned long long)ch.ahash,
                (unsigned long long)ch.phash);

    std::printf("self_sim=%.1f\n", CV::hash::similarity(ch.phash, ch.phash));  // 预期输出：self_sim=1.0
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**只想要 `HashDatabase`，需要引入本头吗？**
不用。`#include "CV/hash/hash_database.h"` 或直接用 `#include "CV/cv.h"` 即可，`cv.h` 已包含 database 与 library。

**引入本头后 `json` 这个类型名被污染了？**
是的，来源是 `hash_library.h` 的全局 `using json = nlohmann::json;`。请改为只引入所需的子头。

**门面头会不会引入 `capture`/`gpu`？**
不会，本头只覆盖 `hash` 子模块。

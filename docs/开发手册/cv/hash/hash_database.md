# hash_database 模块手册

> 模块文件：声明 `include/CV/hash/hash_database.h`；实现 `src/CV/hash/hash_database.cpp`
> 职责：`HashDatabase` —— 图像哈希的内存索引、并行相似检索与二进制持久化。
> 交叉链接：[hash_types.md](./hash_types.md)、[hash_algorithms.md](./hash_algorithms.md)、[hash_utils.md](./hash_utils.md)、[hash_library.md](./hash_library.md)、[../README.md](../README.md) §4

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [旧版兼容接口](#6)
7. [完整示例](#7)
8. [常见问题](#8)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 只管哈希条目与检索；**不保存图片原文件**（原图归档是 `HashLibrary` 的职责） |
| 与相邻模块正交 | 计算交给 `hash_algorithms`，比较交给 `hash_utils`，元数据与图片文件交给 `hash_library` |
| 设计要点 1 | 四张倒排索引 `index_[4]`：`hash_value → vector<条目下标>`，`exact` 查询 O(1) |
| 设计要点 2 | 相似检索按 1024 条一块投给线程池并行扫描，块内结果先各自收集，最后合并按 score 降序排序 |
| 设计要点 3 | 条目删除用 `vector::erase` + 全量 `rebuild_index()`，O(n) |
| 设计要点 4 | 构造即建目录 + `load()`；对象可拷贝（`= default`），拷贝出的实例共享同一目录，多实例并发 `save()` 会互相覆盖 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/hash/hash_database.h"    // "CV/cv.h" 已含
```

```text
hash_database.h
├── <vector> / <unordered_map> / <filesystem> / <string> / <opencv2/opencv.hpp>
├── #include "hash_types.h"
└── #include "../../thread/pool.hpp"
```

实现文件额外 include：`hash_algorithms.h`、`hash_utils.h`、`file/path.hpp`（`file::get_executable_path`）、`message/print.hpp`、`<fstream>`、`<algorithm>`、`<numeric>`。

命名空间 `CV::hash`；本头在**全局**定义 `namespace fs = std::filesystem;`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `class HashDatabase` 成员

| 字段（private） | 类型 | 说明 |
|---|---|---|
| `name_` | `std::string` | 库名（目录名） |
| `entries_` | `std::vector<HashEntry>` | 条目存储，下标即索引值 |
| `index_` | `std::unordered_map<hash_value, std::vector<size_t>>[4]` | 四张倒排索引，下标 = `(int)hash_type` |
| `db_path_` | `fs::path` | 库目录（构造时确定） |

公开接口一览：

| 成员 | 签名 | 说明 |
|---|---|---|
| 构造 | `explicit HashDatabase(const std::string& name = "default")` | 建目录 + `load()` |
| 拷贝/移动 | `= default` 四种 | 值语义，注意共享目录 |
| `add` | `uid::UID add(const cv::Mat& image)` | 自动生成 UID |
| `add` | `uid::UID add(const cv::Mat& image, uid::UID uid)` | 指定 UID |
| `add_batch` | `void add_batch(const std::vector<std::pair<cv::Mat, uid::UID>>& images)` | 批量插入 |
| `find_exact` | `std::vector<SearchResult> find_exact(hash_value hash, hash_type type) const` | 精确命中 |
| `find_similar` | `std::vector<SearchResult> find_similar(const cv::Mat& image, int threshold = 5, hash_type type = hash_type::perceptual) const` | 单哈希相似 |
| `find_combined` | `std::vector<SearchResult> find_combined(const cv::Mat& image, double threshold = 0.85) const` | 四合一相似 |
| `remove` | `void remove(uid::UID uid)` | 删除条目 |
| `save` / `load` | `void save() const` / `void load()` | 二进制持久化 |
| `size` / `name` | `size_t size() const` / `const std::string& name() const` | 查询 |
| （private） | `rebuild_index` / `save_binary` / `load_binary` | 内部辅助 |

<a id="4"></a>
## 4. API 参考

### 4.1 构造

```cpp
explicit HashDatabase(const std::string& name = "default");
```

流程（与实现一致）：

1. `root = file::get_executable_path().parent_path() / "res" / "hash_data" / name_`。
2. `!fs::exists(root)` → `fs::create_directories(root)`。
3. `db_path_ = root`。
4. 调 `load()`（存在 `entries.dat` 则读入并 `rebuild_index()`）。

> ⚠️ 路径基准是**可执行文件所在目录**，不是当前工作目录，也不是源码目录。同一 name 的库在换机器/换构建输出目录后位置会变。

### 4.2 `add`

```cpp
uid::UID add(const cv::Mat& image);
uid::UID add(const cv::Mat& image, uid::UID uid);
```

流程：

1. `compute_all(image)` 算四种哈希（走线程池）。
2. 填 `HashEntry`，`push_back` 进 `entries_`。
3. 四个索引各插一条 `hash → 下标`。
4. 返回 UID。

| 失败点 | 表现 |
|---|---|
| 空 Mat | `compute_all` 内部抛 `cv::Exception`（本方法无错误码） |
| 重复 UID | **不检查**，允许同 UID 多条记录；`remove` 只删第一条 |

第二个重载不自动生成 UID，允许调用方用外部主键（`HashLibrary::add_image(image, uid, category)` 就走这条路）。

### 4.3 `add_batch`

```cpp
void add_batch(const std::vector<std::pair<cv::Mat, uid::UID>>& images);
```

流程：逐张 `compute_all` 生成 `new_entries` → `entries_.insert` 尾部追加 → 按 `base + i` 补索引。

> 💡 与循环调 `add` 的区别只有索引写入的批量化；哈希计算仍是逐张串行调 `compute_all`（每次内部并发 4 任务）。

### 4.4 `find_exact`

```cpp
std::vector<SearchResult> find_exact(hash_value hash, hash_type type) const;
```

| 参数 | 说明 |
|---|---|
| `hash` | 待查哈希值 |
| `type` | 查哪一列索引 |

返回：所有该列哈希等于 `hash` 的条目，`score` 恒为 `1.0`，顺序为索引插入序（不保证与 `entries_` 下标序一致）。

流程：`index_[type].find(hash)` → 命中则逐下标构造 `{uid, 1.0}`；未命中返回空 vector。

无错误码。查空库返回空 vector。

### 4.5 `find_similar`

```cpp
std::vector<SearchResult> find_similar(
    const cv::Mat& image, int threshold = 5,
    hash_type type = hash_type::perceptual) const;
```

| 参数 | 默认值 | 说明 |
|---|---|---|
| `threshold` | `5` | 汉明距离上界，`<= threshold` 收录 |
| `type` | `perceptual` | 查询用哪种哈希，同时也是比较列 |

流程（与实现一致）：

1. 按 `type` 计算查询哈希（`switch` 四路）。
2. 以 1024 条为块，投线程池并行：块内对每条取 `get_hash(entries_[i], type)`，`hamming_distance(query,h) <= threshold` 则记录 `{uid, similarity(query,h)}`。
3. 全部 `get()` 后合并各块结果。
4. 按 `score` **降序**排序返回。

> ⚠️ `threshold` 为负数时结果恒空（`hamming >= 0` 恒不 `<= 负值`），不报错。

> ⚠️ 该函数是 `const` 但会调用 `thread::get_pool()` 并发读 `entries_`。并发调用 `find_similar` 与 `add` 不属于安全用法（类内无锁）。

### 4.6 `find_combined`

```cpp
std::vector<SearchResult> find_combined(const cv::Mat& image, double threshold = 0.85) const;
```

与 `find_similar` 同构，差异：查询哈希用 `compute_all` 得四合一；打分用 `combined_similarity`；收录条件为 `score >= threshold`（**含等于**，而 `find_similar` 用的是距离 `<=`，两者都含边界）。

### 4.7 `remove`

```cpp
void remove(uid::UID uid);
```

流程：`find_if` 按 `uid == ` 找第一条 → `erase` → `rebuild_index()`（全量重建四张索引）。未找到则静默返回（不报错、无日志）。

> ⚠️ 只删内存条目，**不触发持久化**。要落盘须再调 `save()`。

### 4.8 `save` / `load`

```cpp
void save() const;   // 写 db_path_/entries.dat
void load();         // 读 db_path_/entries.dat（不存在则跳过）
```

二进制格式（逐条对应 `save_binary`）：

| 段 | 类型 | 字节 | 说明 |
|---|---|---|---|
| 头部 | `size_t` | 8（64 位平台） | 条目数 |
| 每条 ×5 | `long long` + 4×`hash_value` | 8 + 32 = 40 | `uid.get_uid()`、`ahash`、`dhash`、`phash`、`chash`，`reinterpret_cast` 直写 |

流程 `load_binary`：读 count → 逐条读 5 个字段 → `e.uid.set(std::to_string(uid_val))` 还原 UID → `rebuild_index()`。

| 失败点 | 表现 |
|---|---|
| `save`：`ofstream` 打不开 | 静默返回，不报错 |
| `load`：文件不存在 | 跳过（`entries_` 保持现状） |
| `load`：文件截断/损坏 | `read` 失败但代码不检查流状态，可能把未初始化数据推入条目 |
| 跨平台 | `size_t`/`long long` 直写，32 位与 64 位平台二进制不互认 |

> ⚠️ `load()` 不清空已有 `entries_` 前会先 `entries_.clear()`（`load_binary` 内部有 clear），所以重复 `load()` 不会重复累积。但 `load()` 之后新加的条目会被下一次 `load()` 丢弃——内存与磁盘没有事务语义。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| 排序稳定性 | `find_similar`/`find_combined` 结果按 `score` 降序；相同 score 的相对顺序取决于线程完成顺序，**不保证稳定** |
| 并发写 | 类无内部锁；`add` 与 `find_*` 并发是数据竞争 |
| 检索复杂度 | `find_similar` 为全表扫描 O(n)（并行常数），与 `threshold` 大小无关；`index_` 只服务 `find_exact` |
| 内存增长 | `entries_` 只增不减（除 `remove`），每条约 40 字节量级 |
| UID 往返 | 落盘用 `get_uid()`（`long long`），读回用 `set(std::to_string(v))`。若 UID 系统依赖 UUID 字符串形态，往返后仅保留数值部分（见 `id/uid.hpp` 的 `set/generate` 语义） |
| 空库 | `size()==0`；三种检索都返回空 vector |

错误码对照：`HashDatabase` 的所有方法都不返回 `cv_error`（返回类型是 UID / vector / void）。哈希计算失败以 `cv::Exception` 形式抛出。

<a id="6"></a>
## 6. 旧版兼容接口

无 deprecated 接口。

<a id="7"></a>
## 7. 完整示例

```cpp
#include "CV/hash/hash_database.h"
#include "thread/pool.hpp"
#include <cstdio>

int main() {
    thread::get_pool().initialize(4);          // compute_all 依赖线程池

    CV::hash::HashDatabase db("gallery");      // 建目录 + 自动 load 已有 entries.dat

    cv::Mat a(480, 640, CV_8UC3, cv::Scalar(20, 60, 100));
    cv::Mat b = a.clone();
    cv::rectangle(b, {50, 50}, {250, 200}, cv::Scalar(200, 200, 200), -1);
    cv::Mat c = cv::Mat::zeros(480, 640, CV_8UC3);

    db.add(a);
    db.add(b);
    db.add(c);
    std::printf("size=%zu\n", db.size());      // 预期输出：size=3

    auto hits = db.find_similar(a, 10, CV::hash::hash_type::perceptual);
    for (const auto& h : hits)
        std::printf("hit uid=%s score=%.4f\n", h.uid.get_uuid().c_str(), h.score);
    // 预期：a 自身（score=1.0000）排首位，b/c 视汉明距离是否 <= 10 决定收录

    auto comb = db.find_combined(a, 0.85);
    std::printf("combined hits=%zu\n", comb.size());

    db.save();                                 // 落盘（不 save 则下次构造读不到）

    // 精确查询：先用 compute_all 拿到 phash，再查
    auto ch = CV::hash::compute_all(b);
    auto ex = db.find_exact(ch.phash, CV::hash::hash_type::perceptual);
    std::printf("exact=%zu\n", ex.size());     // 若 b 的 phash 与库中某条完全一致则 >=1
    return 0;
}
```

### 7.1 错误处理范式

```cpp
#include "CV/hash/hash_database.h"
#include <opencv2/core.hpp>
#include <cstdio>

int main() {
    CV::hash::HashDatabase db("safe");
    cv::Mat img;

    try {
        db.add(img);                      // 空 Mat：compute_all 内部 OpenCV 断言抛异常
    } catch (const cv::Exception& e) {
        std::printf("入库失败（OpenCV 异常）: %.80s\n", e.what());
    } catch (const std::exception& e) {
        std::printf("入库失败: %s\n", e.what());
    }
    std::printf("size=%zu\n", db.size()); // 预期输出：size=0
    return 0;
}
```

> 未运行验证：示例输出依源码分支推导（空 Mat → `resize`/`cvtColor` 断言 → `cv::Exception`）。

<a id="8"></a>
## 8. 常见问题

**为什么新建的库读到了别的程序留下的数据？**
同 name 同可执行目录下 `entries.dat` 会被自动加载。库名就是目录名，请确保 name 唯一。

**`find_similar` 比 `find_exact` 慢很多正常吗？**
正常。`find_exact` 走哈希表 O(1)；`find_similar` 是全表扫描 + 汉明计算，只是按 1024 条分块并行。

**删了条目为什么重启又回来了？**
`remove()` 不自动落盘，需要显式 `save()`。

**能不能用 `find_combined` 做阈值调优？**
可以，默认 0.85（总距离 ≤ 38）。`color_hist_hash` 的打包缺陷（[hash_algorithms.md](./hash_algorithms.md) §4.4）意味着 chash 列区分度低于其他三列，必要时用 `find_similar` 单列检索代替。

**多个 `HashDatabase` 实例同名会怎样？**
它们指向同一个 `entries.dat`。各自的内存视图独立，后 `save()` 的会覆盖前者。

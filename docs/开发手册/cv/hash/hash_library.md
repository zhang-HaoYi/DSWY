# hash_library 模块手册

> 模块文件：声明 `include/CV/hash/hash_library.h`；实现 `src/CV/hash/hash_library.cpp`
> 职责：`HashLibrary` —— 在 `HashDatabase` 之上叠加素材库元数据（JSON）与原图归档（文件复制）。
> 交叉链接：[hash_database.md](./hash_database.md)、[hash_types.md](./hash_types.md)、[../README.md](../README.md) §4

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
| 职责边界 | 元数据 + 图片文件归档 + 检索转发；哈希计算与倒排索引全部委托内部 `HashDatabase db_` |
| 设计要点 1 | 目录布局：`<exe_dir>/res/hash_data/<name>/`，内含 `library_info.json`（元数据）、`entries.dat`（哈希库）、`images/<uuid><ext>`（原图归档，仅 `load_from_folder` 产生） |
| 设计要点 2 | `add_image` 只更新 `image_count` 与 `updated_at`，**不落盘**；`load_from_folder` 结尾调 `save()` 一次性落盘 |
| 设计要点 3 | `category` 参数只写入 `info_.categories` 列表，不与具体图片建立关联（结构上无 per-image category 字段） |
| 设计要点 4 | 元数据读写用 nlohmann/json，字段全部按 `contains` 判定后再取，缺字段则保留默认值（向后兼容旧 json） |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/hash/hash_library.h"    // "CV/cv.h" 已含
```

```text
hash_library.h
├── <vector> / <string> / <filesystem>
├── #include <nlohmann/json.hpp>
├── #include "hash_database.h"
└── #include "hash_types.h"
```

实现文件额外 include：`hash_algorithms.h`、`file/path.hpp`、`message/print.hpp`、`<fstream>`、`<ctime>`、`<algorithm>`、`<numeric>`（`std::gcd`）。

全局别名（本头引入即污染）：`namespace fs = std::filesystem;`、`using json = nlohmann::json;`。

<a id="3"></a>
## 3. 类型定义

### 3.1 `struct LibraryInfo`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | "" | 库名，构造时被实参 `name` 覆盖 |
| `description` | `std::string` | "" | 描述 |
| `version` | `int` | `1` | 元数据版本号，无迁移逻辑 |
| `image_count` | `size_t` | 0 | 图片总数；`load_from_folder`/`add_images_from_folder`/`add_image` 中同步为 `db_.size()` |
| `categories` | `std::vector<std::string>` | 空 | 分类名列表（去重后追加） |
| `category_count` | `size_t` | 0 | `categories.size()` 的缓存 |
| `viewport.aspect_ratio` | `std::string` | "" | 形如 `"16:9"`，由 `set_viewport` 用 `gcd` 化简生成 |
| `viewport.width` / `.height` | `int` | `0` | 视口尺寸 |
| `created_at` | `std::string` | "" | 本地时间字符串 `%Y-%m-%dT%H:%M:%S` |
| `updated_at` | `std::string` | "" | 同上，多数写操作会刷新 |

### 3.2 JSON 互转

```cpp
json to_json(const LibraryInfo& info);
LibraryInfo from_json(const json& j);
```

`from_json` 对每个字段做 `contains` 判定，缺失即保留默认（不抛 `nlohmann::json` 的 type error）。`viewport` 整体判 `contains` 后再逐子字段判定。

> ⚠️ `to_json` 无条件写出全部字段（含空串与 0）；`from_json` 宽容、`to_json` 严格。

### 3.3 `class HashLibrary`

| 成员 | 签名 |
|---|---|
| 构造 | `explicit HashLibrary(const std::string& name, const LibraryInfo& info = {})` |
| 加载 | `bool load_from_folder(const fs::path& folder_path, bool recursive = true)`；`bool load()` |
| 保存 | `bool save() const` |
| 入库 | `uid::UID add_image(const cv::Mat& image, const std::string& category = "")`；`uid::UID add_image(const cv::Mat& image, uid::UID uid, const std::string& category = "")`；`void add_images_from_folder(const fs::path& folder_path, bool recursive = true)` |
| 检索 | `std::vector<SearchResult> search(const cv::Mat& image, double threshold = 0.85) const` |
| 查询/设置 | `const LibraryInfo& info() const`；`void set_viewport(int width, int height)`；`void add_category(const std::string&)`；`void remove_category(const std::string&)`；`const HashDatabase& database() const`；`HashDatabase& database()`；`size_t size() const`；`const std::string& name() const`；`fs::path path() const` |
| private | `load_info` / `save_info` / `import_image_file` / `is_image_file` |

> 💡 `import_image_file(const fs::path&)` 在头文件中声明但 `hash_library.cpp` 未给出定义。当前无调用点，一旦有人使用会链接失败（未定义符号）。已列入待确认清单。

<a id="4"></a>
## 4. API 参考

### 4.1 构造

```cpp
explicit HashLibrary(const std::string& name, const LibraryInfo& info = {});
```

流程（与实现一致）：

1. `db_(name)`：先构造内部数据库（会建 `<exe>/res/hash_data/<name>` 并 `load()` entries.dat）。
2. `lib_path_ = <exe_dir>/res/hash_data/<name>`；不存在则 `create_directories`。
3. `info.name` 非空 → 视为新建：`info_ = info`，`info_.name = name`（强制以实参 name 为准），`created_at = updated_at = now`。
4. `info.name` 为空 → `info_.name = name` 并 `load_info()` 读 json（文件不存在则保持默认值）。

> ⚠️ 新建路径不会立刻落盘。此时磁盘上已有 `entries.dat`（来自 `db_` 构造的 `load()` 缺失时的空文件？不，`load()` 不建文件），实际只在 `save()` 后才有 `library_info.json`。

### 4.2 `load_from_folder`

```cpp
bool load_from_folder(const fs::path& folder_path, bool recursive = true);
```

返回 `true` 成功入库并落盘；`false` 表示目录无效或未找到任何可解码图片。

流程：

1. `!fs::exists(folder_path) || !fs::is_directory(folder_path)` → `_err` "[image_hash] 无效文件夹: ..." + 返回 false。
2. 遍历目录（`recursive_directory_iterator` 或 `directory_iterator`，带 `skip_permission_denied`）：
   - 跳过非普通文件；`is_image_file` 判扩展名；`cv::imread(..., IMREAD_COLOR)` 解码失败（空）跳过。
   - 每张生成 UID，同时记录 `(路径, UID)`。
3. 收集结果为空 → `_err` "[image_hash] 文件夹中未找到图片: ..." + 返回 false。
4. `db_.add_batch(images)` 入库。
5. 建 `lib_path_/images` 目录，逐张 `fs::copy_file(path, images/<uuid><ext>, overwrite_existing)`。
6. `info_.image_count = db_.size()`；**`category_count = 0`、`categories` 被赋值为空集合**（实现里 `std::set<std::string> cats;` 从未插入元素，随后 `info_.category_count = cats.size(); info_.categories.assign(cats.begin(), cats.end());`）。
7. `updated_at = now` → `save()` → `_inf` "[image_hash] 从文件夹加载 N 张图片到素材库 '...'"。

> ⚠️ 第 6 步会**清空已有 `categories`**。若先前手动 `add_category` 过，`load_from_folder` 会将其抹掉。

> ⚠️ 归档文件名用 `uid.get_uuid() + 原扩展名`；`db_` 的条目 UID 与归档文件通过 UID 对应，但**库里不记录"哪个条目对应哪个文件路径"**，只有文件名前缀这一层线索。

### 4.3 `add_images_from_folder`

```cpp
void add_images_from_folder(const fs::path& folder_path, bool recursive = true);
```

与 `load_from_folder` 的差别：

| 项 | `load_from_folder` | `add_images_from_folder` |
|---|---|---|
| 返回值 | `bool` | `void`（目录无效打 `_err` 后 return） |
| 原图归档到 `images/` | 是 | **否** |
| 结尾 `save()` | 是 | **否**（只更新内存 `info_`） |
| 是否重置 `categories` | 是（清空） | 否 |

### 4.4 `add_image`（两个重载）

```cpp
uid::UID add_image(const cv::Mat& image, const std::string& category = "");
uid::UID add_image(const cv::Mat& image, uid::UID uid, const std::string& category = "");
```

流程：`db_.add(...)` → `category` 非空则 `add_category(category)` → 更新 `image_count` 与 `updated_at` → 返回 UID。**不落盘、不归档原图**。

### 4.5 `search`

```cpp
std::vector<SearchResult> search(const cv::Mat& image, double threshold = 0.85) const;
```

转发 `db_.find_combined(image, threshold)`。语义、排序、并发限制同 `HashDatabase::find_combined`（见 [hash_database.md](./hash_database.md) §4.6）。

### 4.6 `set_viewport`

```cpp
void set_viewport(int width, int height);
```

流程：写入 `width/height`；`height > 0` 时用 `std::gcd(width,height)` 化简为 `"W: H"` 形式的 `aspect_ratio`；刷新 `updated_at`。

> ⚠️ `height <= 0` 时仍写入宽高字段，但 `aspect_ratio` 保持旧值；`width` 为 0 且 `height > 0` 时得到 `"0:1"`。不做正数校验。

### 4.7 `add_category` / `remove_category`

- `add_category`：`std::find` 判重后 `push_back`，同步 `category_count`。
- `remove_category`：`erase-remove` 移除**所有**同名项，同步 `category_count`。
- 两者都不刷新 `updated_at`（与 `set_viewport` 不同），也不落盘。

### 4.8 `load` / `save`

```cpp
bool load();       // load_info() + db_.load()，恒返回 true
bool save() const; // 建目录 → const_cast 后 save_info() → db_.save()，恒返回 true
```

- `load()` 无条件返回 `true`，即使 json 解析异常未捕获会向外抛。
- `save()` 用 `const_cast` 把非 const 的 `save_info` 用在 const 成员上（实现事实）。返回 `true` 不代表写盘成功（`save_info` 的 `ofstream` 打不开时静默 return）。

> ⚠️ 元数据与哈希条目分两次写（`library_info.json` + `entries.dat`），无原子性；中途崩溃可能不一致。

### 4.9 `is_image_file`（private static）

支持的扩展名（小写比较）：`.jpg`、`.jpeg`、`.png`、`.bmp`、`.gif`、`.webp`、`.tiff`、`.tif`。

<a id="5"></a>
## 5. 行为详解

| 主题 | 行为 |
|---|---|
| `size()` | 等于 `db_.size()`（条目数），与 `info_.image_count` 可能不同步（后者只在部分路径刷新） |
| `name()` | 返回 `db_.name()`（构造实参 name） |
| `path()` | 返回 `lib_path_` |
| `database()` | 暴露可变引用，可直接绕过本类调 `HashDatabase` 全部方法（含 `remove`），此时 `info_.image_count` 不会同步 |
| UID 与文件对应 | 归档文件名 = `<uid.get_uuid()><ext>`；`entries.dat` 里存的是 `get_uid()` 的 `long long`（见 [hash_database.md](./hash_database.md) §5 UID 往返） |
| 图片读取 | 用 `cv::imread`（依赖 OpenCV highgui/imgcodecs），与 `CV::io::load_image`（stb）无关 |
| 目录遍历 | `skip_permission_denied`，权限不足的子目录静默跳过 |
| 空目录 / 无图片 | `load_from_folder` 返回 false；`add_images_from_folder` 静默 return |
| 解码失败文件 | 跳过（不报错、不计入返回集合），因此"找到 5 张里有 2 张坏"这类情况不会有任何提示 |

<a id="6"></a>
## 6. 旧版兼容接口

无 deprecated 接口。`import_image_file` 声明无定义，见 §3.3 提示。

<a id="7"></a>
## 7. 完整示例

```cpp
#include "CV/hash/hash_library.h"
#include "thread/pool.hpp"
#include <cstdio>

int main() {
    thread::get_pool().initialize(4);

    CV::hash::LibraryInfo meta;
    meta.name = "UI-icons";                 // 非空即走"新建"分支
    meta.description = "界面图标素材库";
    CV::hash::HashLibrary lib("ui_icons", meta);

    lib.set_viewport(1920, 1080);           // aspect_ratio -> "16:9"
    std::printf("ratio=%s\n", lib.info().viewport.aspect_ratio.c_str());
                                              // 预期输出：ratio=16:9

    // ① 从磁盘目录整体导入（含原图归档 + 落盘）
    if (!lib.load_from_folder("E:/assets/icons", true)) {
        std::puts("导入失败：目录无效或无可用图片");
    }

    // ② 单张入库（不落盘）
    cv::Mat img(64, 64, CV_8UC3, cv::Scalar(0, 0, 255));
    auto uid = lib.add_image(img, "buttons");
    std::printf("added=%zu categories=%zu\n",
                lib.size(), lib.info().categories.size());  // 预期输出：categories=1
    lib.save();                              // ③ 显式落盘

    // ④ 检索
    auto hits = lib.search(img, 0.9);
    std::printf("hits=%zu best=%.4f\n", hits.size(),
                hits.empty() ? 0.0 : hits[0].score);  // 自身命中，best 接近 1.0
    return 0;
}
```

> 未运行验证：`aspect_ratio` 化简与"自身命中"结论依据源码推导，本环境未编译执行。

<a id="8"></a>
## 8. 常见问题

**`add_image` 之后程序重启，数据还在吗？**
取决于有没有调 `save()`。`add_image` 只改内存。

**`load_from_folder` 会把我已有的 categories 清掉吗？**
会。见 §4.2 第 6 步，这是当前实现行为。

**为什么导入 100 张只入库 87 张，也没有报错？**
`cv::imread` 解码失败的文件被静默跳过。请检查那 13 个文件是否损坏或扩展名虽在支持列表但内容不符。

**`image_count` 和 `size()` 为什么不一样？**
`image_count` 只在 `load_from_folder` / `add_images_from_folder` / `add_image` 里刷新；通过 `database()` 直接 `db_.add()` 或 `db_.remove()` 不会同步。以 `size()` 为权威。

**能用它替代 `HashDatabase` 吗？**
可以，`HashLibrary` 是 `HashDatabase` 的超集（多 json 元数据 + 图片归档）。只需要检索时，`HashDatabase` 更轻（不引入 nlohmann/json）。

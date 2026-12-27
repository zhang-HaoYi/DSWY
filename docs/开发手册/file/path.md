# path 模块开发手册

> 模块文件：`include/file/path.hpp`（**header-only**，全部实现内联在头文件中，无对应 .cpp）
> 职责：**路径获取、目录创建、目录遍历、文件搜索**。
> 分支总览见 [README.md](./README.md)；文件读写与编码能力见 [file.md](./file.md)。

---

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [where() 匹配规则详解](#5-where-匹配规则详解)
6. [错误处理与日志](#6-错误处理与日志)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

---

## 1. 模块定位

`path` 模块处理"文件在哪、目录长什么样、怎么找到文件"，与 [file.md](./file.md) 的"文件内容"正交：

| 能力 | API |
| --- | --- |
| 取当前工作目录 | `get_current_path()` |
| 取可执行文件所在路径 | `get_executable_path()` |
| 创建目录（可递归） | `mkdir(path, create_parents)` |
| 遍历目录条目 | `dir(dir_path, recursive)` |
| 按条件搜索文件 | `where(name_pattern, search_path, options)` |

特点：

1. **header-only**：所有函数都是 `inline`，不需要额外编译单元（因此不标注 `DSWY_API`）；但仍需链接 `dswy_message`（错误日志依赖）。
2. **平台无关**：`get_executable_path()` 在 Windows/macOS/Linux 三平台分别用 `GetModuleFileNameW` / `_NSGetExecutablePath` / `readlink("/proc/self/exe")`。
3. **错误不外抛**（除 `get_current_path()`）：内部捕获 `std::filesystem_error`，转成 `mkdir_error` / `where_error`，同时用 `print(MES::_err, "<FILE> ...")` 打印日志。

---

## 2. 引入方式与依赖

```cpp
#include "file/path.hpp"
```

头文件内部相对引入（只读源码，供理解依赖）：

```
include/file/path.hpp
  ├── "../message/print.hpp"   → print(MES::_err, ...) 错误日志输出
  ├── "../config.hpp"          → DSWY_API 导出宏、DSWY_PATH_SEPARATOR 等平台宏
  └── "dswy/result.hpp"        → dswy::result<T, E>

平台头（按平台裁剪）：
  Windows:  <windows.h>          （GetModuleFileNameW / MAX_PATH）
  macOS:    <mach-o/dyld.h>      （_NSGetExecutablePath）
  Linux:    <unistd.h>           （readlink /proc/self/exe）
```

标准库依赖：`<filesystem> <regex> <algorithm> <vector> <string>` 等。链接目标：`dswy_file`（会传递带上 `dswy_message`）。

---

## 3. 类型定义

### 3.1 `enum class mkdir_error` —— 建目录错误码

| 枚举值 | `error_message()` 描述 | 触发场景 |
| --- | --- | --- |
| `success` | success | 创建成功 |
| `path_exists` | path already exists | **目标已存在**（无论已存在的是目录还是文件） |
| `permission_denied` | permission denied | 权限不足（Windows `ERROR_ACCESS_DENIED`，POSIX `EACCES`） |
| `invalid_path` | invalid path | 路径为空字符串 |
| `system_error` | system error | 其他文件系统异常 |

### 3.2 `enum class where_error` —— 搜索错误码

| 枚举值 | `error_message()` 描述 | 触发场景 |
| --- | --- | --- |
| `success` | success | 搜索成功（**注意：0 个结果也算成功**） |
| `not_found` | not found | 搜索根目录不存在 |
| `permission_denied` | permission denied | 遍历过程中权限不足 |
| `invalid_path` | invalid path | 搜索路径为空 / 不是目录 |
| `system_error` | system error | 其他文件系统异常 |

旧函数 `mkdir_error_to_string()` / `where_error_to_string()` 等价于各自的 `error_message()`，建议改用 `result.error_string()`。

### 3.3 `struct dir_entry` —— 目录条目

| 字段 | 类型 | 说明 |
| --- | --- | --- |
| `path` | `sf::path` | 条目完整路径 |
| `name` | `std::string` | 文件名（含扩展名，即 `filename().string()`） |
| `is_directory` | `bool` | 是否目录 |
| `size` | `uintmax_t` | 仅常规文件有值；**目录固定为 0** |
| `last_write_time` | `std::filesystem::file_time_type` | 最后写入时间（`file_clock` 时间点，非 `time_t`） |

### 3.4 `struct where_options` —— 搜索选项

| 字段 | 默认值 | 说明 |
| --- | --- | --- |
| `std::string name_pattern` | `""` | **通配符**模式（`*` 任意串、`?` 单字符、`.` 字面点），用于正则匹配 |
| `std::vector<std::string> extensions` | `{}` | 扩展名列表，元素**不带点**（如 `"txt"`，不是 `".txt"`） |
| `uintmax_t min_size` | `0` | 文件大小下限（含） |
| `uintmax_t max_size` | `UINTMAX_MAX` | 文件大小上限（含） |
| `bool recursive` | `true` | 是否递归遍历子目录 |
| `bool case_sensitive` | `true` | 名称/通配/扩展名匹配是否区分大小写 |

构造方式：

```cpp
where_options opts;                       // 全默认
where_options opts("*.txt");              // 仅设 name_pattern（explicit，单参）
auto opts = where_options::make(          // 六参全量构造（静态工厂）
    "*.log", {"log"}, 0, 1 << 20, true, false);
```

---

## 4. API 参考

### 4.1 `get_current_path` —— 当前工作目录

```cpp
inline sf::path get_current_path();
```

直接转发 `std::filesystem::current_path()`。

> ⚠️ 注意：这是**唯一可能向外抛异常**的接口——它没有捕获 `filesystem_error`。工作目录已被删除等极端场景会抛出异常，需要时自行 try/catch。

### 4.2 `get_executable_path` —— 可执行文件路径

```cpp
inline sf::path get_executable_path();
```

返回**当前可执行文件的完整路径**（不是所在目录；需要目录请再 `.parent_path()`）。

| 平台 | 实现 | 失败行为 |
| --- | --- | --- |
| Windows | `GetModuleFileNameW(nullptr, buffer, MAX_PATH)` | 返回空路径或无效路径（实现未检查返回值），**不抛异常** |
| macOS | `_NSGetExecutablePath` | 返回空 `sf::path()` |
| Linux | `readlink("/proc/self/exe", ...)` | 返回空 `sf::path()` |

> Windows 侧受 `MAX_PATH`（260）限制，超长安装路径可能截断。

### 4.3 `mkdir` —— 创建目录

```cpp
inline dswy::result<void, mkdir_error>
mkdir(const sf::path& path, bool create_parents = false);
```

| 项 | 说明 |
| --- | --- |
| `path` | 要创建的目录路径 |
| `create_parents` | `false`：仅创建最后一级（父目录必须存在）；`true`：递归创建全部父目录 |
| 成功 | `result<void>::success()` |
| 失败 | 见下表 |

失败分支（与实现逐条对应）：

| 情形 | 返回 | 附带日志 |
| --- | --- | --- |
| 路径为空串 | `invalid_path` | `mkdir: path is empty` |
| 路径已存在且是目录 | `path_exists` | 无 |
| 路径已存在但是文件 | `path_exists` | `path exists but is not a directory` |
| 权限不足 | `permission_denied` | `permission denied: <path>` |
| 其他异常 | `system_error` | `system error: <what>` |

> ⚠️ **幂等性提醒**：`mkdir` 不是 `std::filesystem::create_directories` 的语义——**目录已存在也算失败**（返回 `path_exists`）。如果"确保目录存在"，请把 `path_exists` 视为可接受结果：

```cpp
auto r = file::mkdir("out/data", true);
if (!r.ok() && r.error() != file::mkdir_error::path_exists) {
    // 真正的失败
}
```

### 4.4 `dir` —— 遍历目录

```cpp
inline std::vector<dir_entry> dir(const sf::path& dir_path, bool recursive = false);
```

| 项 | 说明 |
| --- | --- |
| `dir_path` | 目录路径 |
| `recursive` | `false`：仅一层；`true`：递归全部子目录 |
| 返回值 | `dir_entry` 数组，含目录自身下的**所有类型条目**（文件、目录、符号链接等） |

行为要点：

- 目录**包含在结果中**（`is_directory == true`，`size == 0`）；`size` 只对常规文件取 `file_size()`。
- 遍历顺序由 `std::filesystem` 决定，**无排序保证**；需要排序请自行对结果排序。
- ⚠️ **错误仅通过日志暴露**：目录不存在、不是目录、权限不足、中途异常，都只打印 `<FILE> dir: ...` 并返回**已收集的部分结果或空数组**，无法区分"空目录"和"出错了"。需要错误信息请先用 `sf::exists` / `sf::is_directory` 自查。

### 4.5 `where` —— 搜索文件

```cpp
inline dswy::result<std::vector<sf::path>, where_error>
where(const std::string& name_pattern,
      const sf::path& search_path,
      const where_options& options);
```

| 项 | 说明 |
| --- | --- |
| `name_pattern` | **精确文件名**匹配用的模式（见 §5 的分工说明） |
| `search_path` | 搜索根目录 |
| `options` | 搜索选项（§3.4），其中 `name_pattern` 用于**通配符**匹配 |
| 成功值 | 命中的完整路径数组；0 个命中也返回 `success` |
| 失败值 | `invalid_path`（搜索路径为空 / 不是目录）、`not_found`（根不存在）、`permission_denied`、`system_error` |

---

## 5. where() 匹配规则详解

这是本模块最容易用错的地方，规则如下（与实现逐行对应）。

### 5.1 两个模式参数的分工

| 参数 | 匹配方式 | 示例 |
| --- | --- | --- |
| 第 1 参 `name_pattern` | **精确相等**：`filename == name_pattern` | `"hi.txt"` 只命中文件名恰好是 `hi.txt` 的文件 |
| `options.name_pattern` | **通配符→正则**：`*`→`.*`、`?`→`.`、`.`→`\.`，整体加 `^...$` 锚定 | `"*.txt"` 命中所有 `.txt` 文件 |

两者是**或**关系：任一命中即通过名称关卡。

> 💡 **推荐用法**：两处传同一个模式串，例如 `file::where("*.txt", dir, where_options("*.txt"))`；或第 1 参传精确名、`options.name_pattern` 传通配模式。只填一个而漏另一个时，行为可能与预期不符（见 §8 Q2）。

### 5.2 完整判定流水线（每个常规文件依次过 4 关）

```
遍历 search_path（options.recursive 决定是否递归），只保留 regular_file
   │
   ├─ 关卡 1：精确名称匹配（第 1 参，受 case_sensitive 影响）
   │     命中 → name_matches = true
   │
   ├─ 关卡 2：通配符匹配（options.name_pattern 非空时才执行，受 case_sensitive 影响）
   │     命中 → name_matches = true
   │
   ├─ 关卡 3：扩展名匹配（options.extensions 非空时才执行）
   │     取 entry.extension() 去掉开头 '.'，与列表逐项比较（受 case_sensitive 影响）
   │     命中 → name_matches = true
   │
   └─ 关卡 4：大小过滤（仅当 name_matches == true）
         min_size ≤ file_size ≤ max_size → 收录
         file_size 抛异常（如竞态被删）→ 仍然收录（容错）
```

要点：

1. **关卡 1–3 是"或"**，任一命中即可；关卡 4 是"与"，必须通过才收录。
2. **三个条件全空 = 永远没有结果**：若第 1 参为空串、`options.name_pattern` 为空、`extensions` 为空，则 `name_matches` 恒为 false，返回空数组（`success`）。
3. 只搜索**常规文件**，目录永远不会出现在结果里。
4. `extensions` 的元素**不带点**：源码只对文件扩展名去点，不对列表元素去点。填 `".txt"` 将永远不匹配 `"txt"`。

### 5.3 通配符转义细节

| 通配符 | 正则 | 含义 |
| --- | --- | --- |
| `*` | `.*` | 任意长度任意字符（含点） |
| `?` | `.` | 单个任意字符 |
| `.` | `\.` | 字面点 |
| 其他字符 | 原样 | 字面匹配 |

转换后加 `^` / `$` 锚定，所以是**全名匹配**：`"*.txt"` 不会命中 `a.txt.bak`。正则编译异常时按"不匹配"处理。

---

## 6. 错误处理与日志

### 6.1 三种暴露方式对比

| API | 错误暴露方式 | 能否用 `result.error_string()` |
| --- | --- | --- |
| `mkdir` | `result<void, mkdir_error>` + 日志 | ✅ |
| `where` | `result<vector, where_error>` + 日志 | ✅ |
| `dir` | **仅日志**，返回空/部分数组 | ❌ |
| `get_current_path` | **直接抛 `filesystem_error`** | ❌ |
| `get_executable_path` | 静默返回空路径 | ❌ |

### 6.2 日志格式

所有日志经 `print(MES::_err, "<FILE> <函数>: <详情>")` 输出，前缀固定为 `<FILE>`，函数名为 `mkdir` / `dir` / `where`。示例：

```
[ERR] <FILE> mkdir: path exists but is not a directory: /tmp/foo
[ERR] <FILE> where: search path is not a directory: /tmp/bar.txt
```

---

## 7. 完整示例

### 7.1 建目录 + 遍历 + 搜索（一条龙）

```cpp
#include "file/path.hpp"
#include <algorithm>
#include <iostream>

int main() {
    // ① 递归建目录（把"已存在"视为成功）
    auto mk = file::mkdir("out/project", true);
    if (!mk.ok() && mk.error() != file::mkdir_error::path_exists) {
        std::cerr << "建目录失败: " << mk.error_string() << "\n";   // 带上下文
        return 1;
    }

    // ② 取当前目录 / 可执行文件位置
    std::cout << "cwd:  " << file::get_current_path().string() << "\n";
    std::cout << "exe:  " << file::get_executable_path().string() << "\n";

    // ③ 遍历一层目录，按名称排序
    auto entries = file::dir("out/project", /*recursive = */ false);
    std::sort(entries.begin(), entries.end(),
              [](const file::dir_entry& a, const file::dir_entry& b) {
                  return a.name < b.name;
              });
    for (const auto& e : entries) {
        std::cout << (e.is_directory ? "[D] " : "[F] ")
                  << e.name << "  " << e.size << "B\n";
    }

    // ④ 递归搜索：所有 1KB 以上、不区分大小写的 .txt/.md 文件
    auto opts = file::where_options::make(
        "*.*",                 // options.name_pattern：通配模式
        {"txt", "md"},         // 扩展名（不带点！）
        1024,                  // min_size
        UINTMAX_MAX,           // max_size
        true,                  // recursive
        false);                // case_sensitive = false
    auto found = file::where("*.*", "out/project", opts);
    if (!found.ok()) {
        std::cerr << "搜索失败: " << found.error_string() << "\n";
        return 1;
    }
    for (const auto& p : found.value())
        std::cout << "命中: " << p.string() << "\n";
}
```

### 7.2 只按扩展名搜索（不用名称模式）

```cpp
file::where_options opts;          // name_pattern 保持 ""
opts.extensions = {"log", "txt"};
opts.recursive = true;

// 第 1 参传 "" 即可：关卡 3（扩展名）会负责命中
auto r = file::where("", "var/logs", opts);
if (r.ok())
    std::cout << "共 " << r.value().size() << " 个文件\n";
```

### 7.3 精确找一个配置文件

```cpp
file::where_options opts("app.ini");   // 通配模式写精确名也可以
auto r = file::where("app.ini", ".", opts);
if (!r.ok()) { std::cerr << r.error_string() << "\n"; return 1; }
if (r.value().empty()) { std::cout << "未找到\n"; return 1; }

std::cout << "配置文件在: " << r.value().front().string() << "\n";
```

---

## 8. 常见问题

**Q1：`mkdir` 提示 `path already exists`，是我的用法错了吗？**
不是错误——该 API 的语义是"创建一个新目录"，已存在即返回 `mkdir_error::path_exists`。想要幂等语义，请把 `path_exists` 当作可接受结果（§4.3 示例）。

**Q2：为什么 `file::where("*.txt", dir, file::where_options{})` 什么也搜不到？**
因为第 1 参是**精确文件名**比较，`"*.txt"` 只会命中文件名恰好叫 `*.txt` 的文件；而通配符匹配需要把模式放进 `options.name_pattern`。正确写法：`file::where("*.txt", dir, file::where_options("*.txt"))`。

**Q3：`extensions` 里写 `".txt"` 为什么匹配不到？**
文件扩展名在比较前会去掉开头的点，但列表元素不去点。请填 `"txt"`。

**Q4：`dir()` 返回空数组，是目录为空还是出错了？**
无法区分。该接口不返回错误码，只打日志（`<FILE> dir: ...`）。判断目录是否存在请用 `std::filesystem::exists` / `is_directory`。

**Q5：搜索结果的顺序是确定的吗？**
不确定。`dir()` 与 `where()` 都依赖 `std::filesystem` 的遍历顺序，需要稳定顺序请自行排序（`std::sort` 按 `path` 或 `name`）。

**Q6：`where()` 的大小过滤对目录生效吗？**
不生效。目录根本不进入匹配流程（只保留 `is_regular_file`）。

**Q7：`get_executable_path()` 拿到的是目录还是文件？**
是**可执行文件的完整路径**。要拿所在目录请 `.parent_path()`；要拿文件名请 `.filename()`。

**Q8：`dir_entry::last_write_time` 怎么转成可读时间？**
它是 `std::filesystem::file_time_type`（file_clock 时间点）。C++20 下可 `std::chrono::clock_cast<std::chrono::system_clock>(e.last_write_time)` 后按系统时钟格式化；C++17 下需要按你的标准库实现做 clock 转换（各实现差异较大）。

**Q9：`case_sensitive = false` 影响哪些匹配？**
影响全部三关：精确名称比较（关卡 1）、通配符正则（关卡 2，加 `std::regex::icase`）、扩展名比较（关卡 3）。大小过滤不受影响。

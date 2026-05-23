# File 模块

提供文件读取和路径操作的工具模块。

## 头文件

| 文件 | 说明 |
|------|------|
| `file.h` | 文件读取功能，支持多种编码格式 |
| `path.h` | 路径操作工具函数 |

## file.h

### 枚举类型

#### Encoding

文件编码类型。

| 值 | 说明 |
|---|---|
| `GBK` | GBK 编码（使用代码页 936） |
| `UTF8` | UTF-8 编码（自动跳过 BOM） |
| `UTF16LE` | UTF-16 Little Endian（自动跳过 BOM） |

### 类

#### file

文件读取类。

**构造函数**

```cpp
file() = default;
file(sf::path path, Encoding enc = UTF8);
```

**成员函数**

| 函数 | 返回值 | 说明 |
|------|--------|------|
| `content()` | `std::wstring` | 返回文件内容（UTF-16 宽字符格式） |
| `size()` | `size_t` | 返回文件大小（字节数） |
| `encoding()` | `Encoding` | 返回文件编码类型 |
| `path()` | `sf::path` | 返回文件完整路径 |
| `name()` | `std::string` | 返回文件名（含扩展名） |
| `suffix()` | `std::string` | 返回文件扩展名 |

**使用示例**

```cpp
#include "file/file.h"

file::file myFile("test.txt", file::UTF8);

// 获取文件内容
std::wstring content = myFile.content();

// 获取文件大小
size_t size = myFile.size();

// 获取文件编码
file::Encoding enc = myFile.encoding();

// 获取文件路径
auto path = myFile.path();

// 获取文件名
std::string name = myFile.name();

// 获取文件后缀
std::string suffix = myFile.suffix();
```

**编码处理细节**

| 编码 | BOM 处理 | 代码页 |
|------|----------|--------|
| GBK | 无 BOM | 936（显式指定） |
| UTF8 | 自动跳过 EF BB BF | CP_UTF8 |
| UTF16LE | 自动跳过 FF FE | 直接内存映射 |

**注意事项**

- 文件内容统一以 `std::wstring`（UTF-16）格式返回
- 支持大于 2GB 的文件（使用 `_fseeki64` / `_ftelli64`）
- **跨平台兼容性**：
  - ✅ Windows：完全支持
  - 🟡 Linux：暂不支持（返回空内容）

**Linux 适配计划**（低优先级）：
- 使用 `std::fstream` 替代 `_wfopen`
- 使用 `std::filesystem::file_size()` 获取文件大小
- 使用 `iconv` 库实现 GBK 编码转换
- Linux 默认 UTF-8 编码，通常无需转换

---

## path.h

### 函数

#### get_current_path

获取当前工作目录。

```cpp
sf::path get_current_path();
```

**返回值**: 返回 `std::filesystem::path` 类型的当前工作目录路径。

#### get_executable_path

获取当前可执行文件的完整路径（跨平台）。

```cpp
sf::path get_executable_path();
```

**返回值**: 返回 `std::filesystem::path` 类型的可执行文件路径。

**平台支持**

| 平台 | 实现方式 |
|------|----------|
| Windows | `GetModuleFileNameW` |
| macOS | `_NSGetExecutablePath` |
| Linux | 读取 `/proc/self/exe` 符号链接 |

**使用示例**

```cpp
#include "file/path.h"

// 获取当前工作目录
auto cwd = file::get_current_path();

// 获取可执行文件路径
auto exePath = file::get_executable_path();
```

#### mkdir

创建目录。

```cpp
mkdir_error mkdir(const sf::path& path, bool create_parents = false);
```

**参数**
- `path`: 要创建的目录路径
- `create_parents`: 是否创建父目录（类似 `mkdir -p`），默认为 `false`

**返回值**: 返回 `mkdir_error` 枚举类型。

| 错误码 | 说明 |
|--------|------|
| `success` | 目录创建成功 |
| `path_exists` | 路径已存在 |
| `permission_denied` | 权限不足 |
| `invalid_path` | 无效路径 |
| `system_error` | 系统错误 |

**使用示例**

```cpp
#include "file/path.h"

// 创建单个目录（父目录必须存在）
auto result = file::mkdir("test_dir");
if (result == file::mkdir_error::success) {
    print(MES::_inf, "目录创建成功");
}

// 创建多级嵌套目录
auto result2 = file::mkdir("a/b/c", true);
if (result2 == file::mkdir_error::success) {
    print(MES::_inf, "多级目录创建成功");
}
```

#### dir

列出目录内容。

```cpp
std::vector<dir_entry> dir(const sf::path& dir_path, bool recursive = false);
```

**参数**
- `dir_path`: 要列出的目录路径
- `recursive`: 是否递归列出子目录内容，默认为 `false`

**返回值**: 返回 `std::vector<dir_entry>` 类型的目录条目列表。

**dir_entry 结构体**

| 成员 | 类型 | 说明 |
|------|------|------|
| `path` | `sf::path` | 条目完整路径 |
| `name` | `std::string` | 条目名称 |
| `is_directory` | `bool` | 是否为目录 |
| `size` | `uintmax_t` | 文件大小（目录为0） |
| `last_write_time` | `std::filesystem::file_time_type` | 最后修改时间 |

**使用示例**

```cpp
#include "file/path.h"

// 列出当前目录内容
auto entries = file::dir(".");
for (const auto& entry : entries) {
    print(MES::_inf, entry.name + (entry.is_directory ? " [DIR]" : " [FILE]"));
}

// 递归列出目录内容
auto all_entries = file::dir(".", true);
```

#### where

搜索文件。

```cpp
std::pair<std::vector<sf::path>, where_error> where(
    const std::string& name_pattern,
    const sf::path& search_path = ".",
    bool recursive = true);

std::pair<std::vector<sf::path>, where_error> where(
    const std::string& name_pattern,
    const sf::path& search_path,
    const where_options& options);
```

**参数**
- `name_pattern`: 文件名模式（支持 `*` 和 `?` 通配符）
- `search_path`: 搜索路径，默认为当前目录
- `options`: 高级搜索选项（可选）

**where_options 结构体**

| 成员 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `name_pattern` | `std::string` | | 文件名模式 |
| `extensions` | `std::vector<std::string>` | | 文件扩展名列表 |
| `min_size` | `uintmax_t` | 0 | 最小文件大小 |
| `max_size` | `uintmax_t` | UINTMAX_MAX | 最大文件大小 |
| `recursive` | `bool` | true | 是否递归搜索 |
| `case_sensitive` | `bool` | true | 是否区分大小写 |

**where_error 枚举**

| 错误码 | 说明 |
|--------|------|
| `success` | 搜索成功 |
| `not_found` | 搜索路径不存在 |
| `permission_denied` | 权限不足 |
| `invalid_path` | 无效路径 |
| `system_error` | 系统错误 |

**使用示例**

```cpp
#include "file/path.h"

// 搜索所有 txt 文件
auto [files, error] = file::where("*.txt", ".");
if (error == file::where_error::success) {
    for (const auto& f : files) {
        print(MES::_inf, f.string());
    }
}

// 使用高级选项搜索
file::where_options opts;
opts.name_pattern = "test*";
opts.extensions = {"cpp", "h"};
opts.min_size = 100;
opts.max_size = 1000000;
opts.recursive = true;
opts.case_sensitive = false;

auto [results, err] = file::where("test", ".", opts);
```

---

## 跨平台兼容性

> **审查日期**：2026-05-02

| 文件 | Windows | Linux | 说明 |
|------|---------|-------|------|
| `path.h` | ✅ 完全支持 | ✅ 完全支持 | 使用 `std::filesystem`，跨平台 |
| `file.h` | ✅ 完全支持 | 🟡 暂不支持 | 文件读取依赖 Windows API |

**path.h 跨平台实现**：

| 功能 | Windows API | Linux 实现 |
|------|-------------|------------|
| 获取可执行文件路径 | `GetModuleFileNameW` | 读取 `/proc/self/exe` |
| 创建目录 | `CreateDirectoryW` | `mkdir()` |
| 列出目录 | `FindFirstFileW` | `opendir()`/`readdir()` |

---

## 依赖

- C++17
- `<filesystem>` (标准库)
- `<vector>` (标准库)
- `<algorithm>` (标准库)
- `<regex>` (标准库)
- `<cstdio>` (标准库)
- `<windows.h>` (Windows 平台)
- `message/print.h` (日志输出)

# File 文件操作模块

## 模块概述

file 模块提供跨平台的文件与路径操作功能，包括多编码文件读取、目录创建与遍历、文件搜索、路径工具等。

### 主要功能

- **文件读取**：支持 GBK、UTF-8、UTF-16 LE 编码自动转换（仅 Windows 平台）
- **目录创建**：支持递归创建父目录，返回 `mylib::result` 错误处理
- **目录遍历**：单层/递归遍历，返回 `dir_entry` 结构体列表（含大小、时间戳等元信息）
- **文件搜索**：按文件名模式、扩展名、大小范围等条件搜索，支持通配符与大小写忽略
- **路径工具**：获取当前工作路径、可执行文件路径

### 平台支持

| 功能 | Windows | macOS | Linux |
|------|---------|-------|-------|
| 文件读取（多编码） | ✅ | ❌ | ❌ |
| 目录创建/遍历 | ✅ | ✅ | ✅ |
| 文件搜索 | ✅ | ✅ | ✅ |
| 路径工具 | ✅ | ✅ | ✅ |

---

## 文件结构

```
include/file/
├── file.hpp    # 文件读取类（PIMPL，仅 Windows）
└── path.hpp    # 路径操作、目录管理、文件搜索（全平台，header-only）
```

| 文件 | 功能 |
|------|------|
| `file.hpp` | `file` 类，多编码文件读取，PIMPL 实现 |
| `path.hpp` | `mkdir`、`dir`、`where`、路径工具，全平台 inline 实现 |

---

## 核心 API

### file 类（file.hpp）

文件读取类，采用 PIMPL 模式，仅支持移动语义（不可拷贝）。

| 方法 | 返回类型 | 说明 |
|------|----------|------|
| `file(path, encoding)` | 构造函数 | 打开并读取文件，`encoding` 默认 `UTF8` |
| `content()` | `std::wstring` | 获取文件内容（宽字符串） |
| `size()` | `size_t` | 文件大小（字节数） |
| `encoding()` | `Encoding` | 文件编码类型 |
| `path()` | `sf::path` | 文件完整路径 |
| `name()` | `std::string` | 文件名（含扩展名） |
| `suffix()` | `std::string` | 文件扩展名（含点号） |

**编码枚举 `file::Encoding`：**

| 值 | 说明 |
|----|------|
| `GBK` | 简体中文 GBK 编码（使用 Windows API `MultiByteToWideChar`） |
| `UTF8` | UTF-8 编码（自动检测并跳过 BOM） |
| `UTF16LE` | UTF-16 LE 编码（自动检测并跳过 BOM） |

> ⚠️ 文件读取功能**仅 Windows 平台**可用。macOS/Linux 下构造 `file` 对象会输出错误日志并返回空内容。

### dir_entry 结构体（path.hpp）

目录遍历条目信息。

| 字段 | 类型 | 说明 |
|------|------|------|
| `path` | `sf::path` | 完整路径 |
| `name` | `std::string` | 文件/目录名 |
| `is_directory` | `bool` | 是否为目录 |
| `size` | `uintmax_t` | 文件大小（目录为 0） |
| `last_write_time` | `file_time_type` | 最后修改时间 |

### where_options 结构体（path.hpp）

文件搜索选项。

| 字段 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| `name_pattern` | `std::string` | `""` | 文件名模式，支持 `*` 和 `?` 通配符 |
| `extensions` | `std::vector<std::string>` | `{}` | 按扩展名过滤（不含点号） |
| `min_size` | `uintmax_t` | `0` | 最小文件大小（字节） |
| `max_size` | `uintmax_t` | `UINTMAX_MAX` | 最大文件大小（字节） |
| `recursive` | `bool` | `true` | 是否递归搜索子目录 |
| `case_sensitive` | `bool` | `true` | 文件名是否区分大小写 |

支持以下构造方式：

```cpp
file::where_options opts;                                    // 默认
file::where_options opts("*.cpp");                           // 仅指定模式
file::where_options::make("*", {"h","cpp"}, 0, 10000, true, false);  // 完整参数
```

---

### 路径操作函数（path.hpp）

| 函数 | 返回类型 | 说明 |
|------|----------|------|
| `mkdir(path, create_parents)` | `mylib::result<void, mkdir_error>` | 创建目录，`create_parents` 默认 `false` |
| `dir(dir_path, recursive)` | `std::vector<dir_entry>` | 遍历目录，`recursive` 默认 `false` |
| `where(name_pattern, search_path, options)` | `mylib::result<std::vector<sf::path>, where_error>` | 文件搜索 |
| `get_current_path()` | `sf::path` | 获取当前工作目录 |
| `get_executable_path()` | `sf::path` | 获取可执行文件路径 |

---

## 使用示例

### 文件读取（仅 Windows）

```cpp
#include "file/file.hpp"
#include <iostream>

int main() {
    // 读取 UTF-8 文件（自动跳过 BOM）
    file::file f("data.txt", file::Encoding::UTF8);
    std::wcout << f.content() << std::endl;
    std::cout << "文件大小: " << f.size() << " 字节" << std::endl;
    std::cout << "文件名: " << f.name() << std::endl;
    std::cout << "扩展名: " << f.suffix() << std::endl;

    // 读取 GBK 编码文件
    file::file gbk_file("chinese.txt", file::Encoding::GBK);

    // 读取 UTF-16 LE 文件
    file::file utf16_file("utf16.txt", file::Encoding::UTF16LE);

    return 0;
}
```

### 目录创建

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    // 创建单层目录
    auto result = file::mkdir("output");
    if (result.ok()) {
        std::cout << "目录创建成功" << std::endl;
    } else {
        std::cout << "目录创建失败: " << result.error_string() << std::endl;
    }

    // 递归创建多层目录
    auto result2 = file::mkdir("output/logs/2026", true);
    if (result2.ok()) {
        std::cout << "多层目录创建成功" << std::endl;
    }

    // 检测具体错误类型
    auto result3 = file::mkdir("output");  // 重复创建
    if (result3.error() == file::mkdir_error::path_exists) {
        std::cout << "目录已存在" << std::endl;
    }

    return 0;
}
```

### 目录遍历

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    // 非递归遍历
    auto entries = file::dir("src", false);
    for (const auto& entry : entries) {
        std::cout << entry.name
                  << (entry.is_directory ? "/" : "")
                  << "  " << entry.size << " 字节"
                  << std::endl;
    }

    // 递归遍历
    auto all_entries = file::dir("project", true);
    int files = 0, dirs = 0;
    for (const auto& entry : all_entries) {
        if (entry.is_directory) dirs++;
        else files++;
    }
    std::cout << "共 " << files << " 个文件, " << dirs << " 个目录" << std::endl;

    return 0;
}
```

### 文件搜索

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    // 按文件名模式搜索（支持 * 和 ? 通配符）
    file::where_options opts;
    opts.recursive = true;
    auto result = file::where("*.cpp", "src", opts);

    if (!result.ok()) {
        std::cout << "搜索失败: " << result.error_string() << std::endl;
        return -1;
    }

    for (const auto& p : result.value()) {
        std::cout << p.string() << std::endl;
    }

    // 高级搜索：扩展名 + 大小范围 + 大小写忽略
    file::where_options adv_opts;
    adv_opts.extensions = {"cpp", "h"};
    adv_opts.min_size = 100;
    adv_opts.max_size = 10000;
    adv_opts.recursive = true;
    adv_opts.case_sensitive = false;

    auto files = file::where("*", "project", adv_opts).value();
    for (const auto& p : files) {
        std::cout << p.filename().string() << std::endl;
    }

    return 0;
}
```

### 路径工具

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    auto cwd = file::get_current_path();
    std::cout << "当前目录: " << cwd.string() << std::endl;

    auto exe = file::get_executable_path();
    std::cout << "可执行文件: " << exe.string() << std::endl;

    return 0;
}
```

---

## 依赖关系

```
file 模块
├── config.hpp             # DSWY_API 宏
├── message/print.hpp      # 日志输出（print()）
├── mylib/result.hpp       # mylib::result<T, E> 统一错误处理
└── 标准库
    ├── <filesystem>       # 文件系统操作
    ├── <string>           # 字符串处理
    ├── <vector>           # 容器
    ├── <regex>            # 通配符匹配
    └── <memory>           # PIMPL 智能指针
```

### 平台头文件

| 平台 | 头文件 | 用途 |
|------|--------|------|
| Windows | `<windows.h>` | `GetModuleFileNameW`（路径）、`MultiByteToWideChar`（编码转换） |
| macOS | `<mach-o/dyld.h>` | `_NSGetExecutablePath` |
| Linux | `<unistd.h>` | `readlink("/proc/self/exe")` |

### CMake 链接

```cmake
target_link_libraries(your_target PRIVATE mylib_file)
```

构建目标：`mylib_file`（静态库，规范别名 `dswy_file`），依赖 `mylib_message`；构建脚本引入 `cmake/DSWYDebugConfig.cmake` 统合调试与条件变量。

---

## 错误处理

file 模块使用项目统一错误处理机制 `mylib::result<T, E>`。

| 函数 | 返回类型 | 成功时 | 失败时 |
|------|----------|--------|--------|
| `mkdir(...)` | `result<void, mkdir_error>` | `ok() == true` | `error()` 获取枚举，`error_string()` 获取描述 |
| `where(...)` | `result<vector<path>, where_error>` | `value()` 获取路径列表 | `error()` 获取枚举，`error_string()` 获取描述 |
| `dir(...)` | `vector<dir_entry>` | 非空列表 | 空列表（失败时打印日志） |

### mkdir_error 枚举

| 值 | 说明 | error_string() |
|----|------|----------------|
| `success` | 成功 | `"success"` |
| `path_exists` | 路径已存在 | `"path already exists"` |
| `permission_denied` | 权限不足 | `"permission denied"` |
| `invalid_path` | 无效路径（含空路径） | `"invalid path"` |
| `system_error` | 系统错误 | `"system error"` |

### where_error 枚举

| 值 | 说明 | error_string() |
|----|------|----------------|
| `success` | 成功 | `"success"` |
| `not_found` | 路径不存在 | `"not found"` |
| `permission_denied` | 权限不足 | `"permission denied"` |
| `invalid_path` | 无效路径（含空路径） | `"invalid path"` |
| `system_error` | 系统错误 | `"system error"` |

### ADL 错误描述

`mkdir_error` 和 `where_error` 均提供 `error_message()` 自由函数（通过 ADL 发现），供 `mylib::result::error_string()` 内部调用。同时保留 `mkdir_error_to_string` / `where_error_to_string` 旧函数供兼容，建议新代码统一使用 `result.error_string()`。

---

## 注意事项

1. **平台限制**：`file::file` 类的文件读取功能**仅 Windows 平台**可用；`path.hpp` 中的路径操作函数全平台可用
2. **编码转换**：读取文件时需指定正确的编码类型，否则可能出现乱码；UTF-8 和 UTF-16 LE 会自动检测并跳过 BOM
3. **路径格式**：使用 `std::filesystem::path` 处理路径，自动适配平台路径分隔符
4. **文件搜索**：`name_pattern` 支持 `*`（任意字符）和 `?`（单字符）通配符，内部转换为正则表达式匹配
5. **dir 函数**：失败时返回空列表并打印日志，不会抛出异常；`dir_entry` 中的 `size` 字段对目录返回 `0`
6. **移动语义**：`file` 类禁止拷贝，仅支持移动构造和移动赋值
7. **错误处理**：新代码优先使用 `result.ok()` / `result.error_string()`；旧 `*_error_to_string` 函数保留兼容

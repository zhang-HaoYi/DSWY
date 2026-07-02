# File 文件操作模块

## 模块概述

file 模块提供跨平台的文件与路径操作功能，支持文件读取、编码转换、目录管理、文件搜索等功能。

### 主要功能

- **文件读取**：支持多种编码自动转换（GBK、UTF-8、UTF-16 LE）
- **目录创建**：支持递归创建父目录
- **目录遍历**：单层/递归遍历目录内容
- **文件搜索**：按名称、扩展名、大小等条件搜索
- **路径工具**：获取当前工作路径、可执行文件路径

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `file` | 文件类，提供文件读取和编码转换功能 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `mkdir(path, create_parents)` | 创建目录，支持递归创建 |
| `dir(dir_path, recursive)` | 遍历目录，返回目录项列表 |
| `where(name_pattern, search_path, options)` | 文件搜索，支持多种条件 |
| `get_current_path()` | 获取当前工作目录 |
| `get_executable_path()` | 获取可执行文件路径 |

---

## 文件结构

```
file/
├── file.hpp    # 文件操作类，支持多编码读取
└── path.hpp    # 路径操作，目录创建与文件搜索
```

| 文件 | 功能 |
|------|------|
| `file.hpp` | 文件类，支持多编码读取 |
| `path.hpp` | 路径操作，目录创建与文件搜索 |

---

## 使用示例

### 文件读取

```cpp
#include "file/file.hpp"
#include <iostream>

int main() {
    // 读取 UTF-8 文件
    file::file f("data.txt", file::Encoding::UTF8);
    std::wcout << f.content() << std::endl;
    
    // 读取 GBK 编码文件
    file::file gbk_file("chinese.txt", file::Encoding::GBK);
    std::wstring content = gbk_file.content();
    
    // 获取文件信息
    std::cout << "文件大小: " << f.size() << " 字节" << std::endl;
    std::cout << "文件名: " << f.name() << std::endl;
    std::cout << "扩展名: " << f.suffix() << std::endl;
    
    return 0;
}
```

### 目录操作

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    // 创建目录
    auto result = file::mkdir("output/logs", true);  // 递归创建
    if (result.ok()) {
        std::cout << "目录创建成功" << std::endl;
    } else {
        std::cout << "目录创建失败: " << result.error_string() << std::endl;
    }
    
    // 遍历目录
    auto entries = file::dir("src", false);  // 非递归
    for (const auto& entry : entries) {
        std::cout << entry.name 
                  << (entry.is_directory ? "/" : "") 
                  << std::endl;
    }
    
    // 递归遍历
    auto all_files = file::dir("project", true);
    
    return 0;
}
```

### 文件搜索

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    // 按名称搜索
    file::where_options opts("*.cpp");
    auto result = file::where("*.cpp", "src", opts);
    if (!result.ok()) {
        std::cout << "搜索失败: " << result.error_string() << std::endl;
        return -1;
    }
    
    // 高级搜索：指定扩展名和大小范围
    file::where_options adv_opts;
    adv_opts.extensions = {"cpp", "h"};
    adv_opts.min_size = 100;
    adv_opts.max_size = 10000;
    adv_opts.recursive = true;
    
    auto files = file::where("*", "project", adv_opts).value();
    for (const auto& p : files) {
        std::cout << p.string() << std::endl;
    }
    
    return 0;
}
```

### 路径工具

```cpp
#include "file/path.hpp"
#include <iostream>

int main() {
    // 获取当前工作目录
    auto cwd = file::get_current_path();
    std::cout << "当前目录: " << cwd.string() << std::endl;
    
    // 获取可执行文件路径
    auto exe = file::get_executable_path();
    std::cout << "可执行文件: " << exe.string() << std::endl;
    
    return 0;
}
```

---

## 依赖关系

### 内部依赖

```
file 模块
├── config.hpp        # 库配置（MYLIB_API 宏）
├── message/print.hpp # 日志输出
└── 标准库
    ├── <filesystem>  # 文件系统操作
    ├── <string>      # 字符串处理
    ├── <vector>      # 容器
    ├── <memory>      # 智能指针
    └── <regex>       # 正则表达式
```

### 平台依赖

| 平台 | 依赖 |
|------|------|
| Windows | `windows.h` |
| macOS | `mach-o/dyld.h` |
| Linux | `unistd.h` |

---

## 编码说明

`file::Encoding` 枚举支持的编码类型：

| 编码 | 说明 |
|------|------|
| `GBK` | 简体中文 GBK 编码 |
| `UTF8` | UTF-8 编码 |
| `UTF16LE` | UTF-16 LE 编码（自动跳过 BOM） |

---

## 错误处理

file 模块已接入项目统一错误处理机制 `mylib::result<T, E>`。

| 函数 | 返回类型 | 说明 |
|------|----------|------|
| `mkdir(...)` | `mylib::result<void, mkdir_error>` | 失败时通过 `error_string()` 获取描述 |
| `where(...)` | `mylib::result<std::vector<path>, where_error>` | 成功时通过 `value()` 获取结果列表 |
| `dir(...)` | `std::vector<dir_entry>` | 保持原接口，错误时返回空列表 |

### mkdir_error

| 值 | 说明 |
|----|------|
| `success` | 成功 |
| `path_exists` | 路径已存在 |
| `permission_denied` | 权限不足 |
| `invalid_path` | 无效路径 |
| `system_error` | 系统错误 |

### where_error

| 值 | 说明 |
|----|------|
| `success` | 成功 |
| `not_found` | 路径不存在 |
| `permission_denied` | 权限不足 |
| `invalid_path` | 无效路径 |
| `system_error` | 系统错误 |

---

## 注意事项

1. **编码转换**：读取文件时需指定正确的编码类型，否则可能出现乱码
2. **路径格式**：使用 `std::filesystem::path` 处理路径，自动适配平台分隔符
3. **文件搜索**：支持通配符模式（`*` 和 `?`）和正则表达式
4. **错误处理**：新代码优先使用 `result.ok()` / `result.error_string()`；旧 `*_error_to_string` 函数保留兼容

# file 模块

跨平台文件与路径操作模块，提供文件读取、编码转换、目录管理、文件搜索等功能。

## 文件结构

```
file/
├── file.hpp    # 文件操作类，支持多编码读取
└── path.hpp    # 路径操作，目录创建与文件搜索
```

## 功能概述

### file.hpp - 文件操作

| 功能 | 说明 |
|------|------|
| 文件读取 | 支持多种编码自动转换 |
| 编码支持 | GBK、UTF-8、UTF-16 LE |
| 文件信息 | 获取大小、路径、名称、扩展名 |

### path.hpp - 路径操作

| 功能 | 说明 |
|------|------|
| 目录创建 | 支持递归创建父目录 |
| 目录遍历 | 单层/递归遍历目录内容 |
| 文件搜索 | 按名称、扩展名、大小等条件搜索 |
| 路径获取 | 获取当前工作路径、可执行文件路径 |

## 使用示例

### 文件读取

```cpp
#include "file/file.hpp"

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
```

### 目录操作

```cpp
#include "file/path.hpp"

// 创建目录
auto result = file::mkdir("output/logs", true);  // 递归创建
if (result == file::mkdir_error::success) {
    std::cout << "目录创建成功" << std::endl;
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
```

### 文件搜索

```cpp
#include "file/path.hpp"

// 按名称搜索
file::where_options opts("*.cpp");
auto [results, err] = file::where("*.cpp", "src", opts);

// 高级搜索：指定扩展名和大小范围
file::where_options adv_opts;
adv_opts.extensions = {"cpp", "h"};
adv_opts.min_size = 100;
adv_opts.max_size = 10000;
adv_opts.recursive = true;

auto [files, error] = file::where("*", "project", adv_opts);
for (const auto& p : files) {
    std::cout << p.string() << std::endl;
}
```

### 路径工具

```cpp
#include "file/path.hpp"

// 获取当前工作目录
auto cwd = file::get_current_path();

// 获取可执行文件路径
auto exe = file::get_executable_path();
```

## 依赖关系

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

## 编码说明

`file::Encoding` 枚举支持的编码类型：

| 编码 | 说明 |
|------|------|
| `GBK` | 简体中文 GBK 编码 |
| `UTF8` | UTF-8 编码 |
| `UTF16LE` | UTF-16 LE 编码（自动跳过 BOM） |

## 错误处理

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

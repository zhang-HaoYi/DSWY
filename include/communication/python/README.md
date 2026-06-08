# Python 子模块

> **所属模块**：communication 模块的子功能

## 概述

Python 模块提供 Python 脚本执行和虚拟环境管理功能。该模块封装了 Python 环境检测、脚本执行、虚拟环境生命周期管理等核心能力，并集成了 uv 包管理器以实现高效的依赖管理。

### 核心功能

- **环境管理**：检测和设置 Python 环境，支持系统 Python 和虚拟环境
- **脚本执行**：执行 Python 脚本并获取输出
- **虚拟环境**：创建、检测、删除 Python 虚拟环境
- **包管理**：通过 uv 工具管理 Python 包和依赖
- **脚本扫描**：递归扫描目录，建立脚本索引并提供查找功能

## 文件结构

```
python/
├── python.hpp         # 主接口，Python 环境管理
├── script_manager.hpp # 脚本管理器，扫描和查找脚本
├── types.hpp          # 类型定义（枚举和结构体）
├── uv.hpp             # uv 包管理器封装
└── venv.hpp           # 虚拟环境管理
```

### 文件说明

| 文件 | 功能 |
|------|------|
| `python.hpp` | 环境检测、设置、脚本执行的主接口 |
| `script_manager.hpp` | 递归扫描目录中的 Python 脚本，支持按名称查找 |
| `types.hpp` | 定义服务状态、脚本状态、消息类型等枚举 |
| `uv.hpp` | 封装 uv 包管理器命令行操作 |
| `venv.hpp` | 虚拟环境的创建、检测、删除 |

## 使用示例

### 1. 基本环境设置与脚本执行

```cpp
#include <mylib/python/python.hpp>

// 设置 Python 路径
python::set_python("python3");

// 检测环境
if (python::check_python()) {
    // 执行脚本
    std::string output = python::python_run("script.py");
}
```

### 2. 使用虚拟环境

```cpp
#include <mylib/python/python.hpp>
#include <communication/python/venv.hpp>
#include <communication/python/uv.hpp>

// 设置 uv 路径
python::set_uv_path("uv");

// 创建虚拟环境
python::set_venv(".venv");

// 切换到虚拟环境
python::set_venv_python();

// 安装依赖
python::uv("pip install numpy pandas");

// 执行脚本
std::string output = python::python_run("main.py");
```

### 3. 脚本管理器

```cpp
#include <communication/python/script_manager.hpp>

python::ScriptManager manager;
manager.initialize("scripts");

// 查找脚本
auto paths = manager.find_script("main");
for (const auto& path : paths) {
    std::cout << "找到脚本: " << path << std::endl;
}

// 获取所有脚本
const auto& all_scripts = manager.get_all_scripts();
```

### 4. 虚拟环境生命周期管理

```cpp
#include <communication/python/venv.hpp>
#include <communication/python/uv.hpp>

python::set_uv_path("uv");

// 创建虚拟环境（指定 Python 版本）
python::set_venv(".venv", "python3.11");

// 检测虚拟环境
if (python::venv_exist(".venv")) {
    std::cout << "虚拟环境有效" << std::endl;
}

// 获取虚拟环境中的 Python 路径
auto py_path = python::get_venv_python_path();

// 删除虚拟环境
python::delete_venv();
```

### 5. uv 包管理器操作

```cpp
#include <mylib/python/uv.hpp>

python::set_uv_path("uv");

// 创建虚拟环境
python::uv("venv .venv --python 3.11");

// 安装包
python::uv("pip install numpy pandas");

// 列出已安装包
std::string list = python::uv("pip list");

// 卸载包
python::uv("pip uninstall numpy");
```

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| Python | Python 解释器（需要 Python.h 头文件支持） |
| uv | 极速 Python 包管理器（可选，用于虚拟环境和包管理） |

### 安装 uv

**Windows:**
```bash
pip install uv
```

**Linux:**
```bash
curl --proto '=https' --tlsv1.2 -LsSf https://astral.sh/uv/install.sh | sh
```

### 模块内部依赖

```
python.hpp ──────┬──> config.hpp
                 │
venv.hpp ────────┼──> config.hpp
                 │
uv.hpp ──────────┼──> config.hpp
                 │
script_manager.hpp ─> config.hpp
                 │
types.hpp ───────┘ (无外部依赖)
```

## 类型定义

模块在 `types.hpp` 中定义了以下类型：

### 服务状态

```cpp
enum ServiceStatus {
    STOPPED,      // 已停止
    STARTING,     // 启动中
    RUNNING,      // 运行中
    STOPPING,     // 停止中
    SERVICE_ERROR // 错误状态
};
```

### 脚本状态

```cpp
enum ScriptStatus {
    SCRIPT_STOPPED,  // 已停止
    SCRIPT_STARTING, // 启动中
    SCRIPT_RUNNING,  // 运行中
    SCRIPT_STOPPING, // 停止中
    SCRIPT_ERROR     // 错误状态
};
```

### 资源使用情况

```cpp
struct ResourceUsage {
    float cpu_usage;     // CPU 使用率（0-100）
    float memory_usage;  // 内存使用率（0-100）
    float disk_usage;    // 磁盘使用率（0-100）
    float network_usage; // 网络使用率（0-100）
};
```

## 注意事项

1. **跨平台支持**：虚拟环境路径自动适配 Windows（`Scripts/python.exe`）和 Linux（`bin/python`）
2. **uv 依赖**：虚拟环境管理功能依赖 uv 工具，使用前需确保已安装
3. **脚本管理器**：脚本名称查找忽略大小写和 `.py` 扩展名
4. **异常处理**：`ScriptManager` 使用 `ScriptManagerException` 报告错误

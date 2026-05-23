# module_loader 模块

## 概述

`module_loader` 模块提供了一套完整的动态模块加载与生命周期管理机制。该模块采用单例模式设计，支持模块注册、依赖解析、按需加载、循环依赖检测以及线程安全操作。

### 核心功能

- **模块注册**：将模块元数据注册到加载器中
- **依赖解析**：自动解析模块依赖关系，确定正确的加载顺序
- **生命周期管理**：通过回调函数管理模块的初始化与关闭
- **循环依赖检测**：在加载过程中自动检测并报告循环依赖
- **线程安全**：所有操作均支持多线程并发访问

---

## 文件结构

| 文件 | 说明 |
|------|------|
| `module_state.hpp` | 模块运行时状态枚举定义 |
| `module_meta.hpp` | 模块元数据结构，包含名称、版本、依赖、回调等 |
| `module_exception.hpp` | 模块异常类，用于报告各类错误 |
| `module_loader.hpp` | 模块加载器单例，核心管理类 |

---

## 快速开始

### 1. 注册模块

```cpp
#include <module_loader/module_loader.hpp>

using namespace mylib;

void register_modules() {
    module_loader& loader = module_loader::instance();

    // 注册基础模块（无依赖）
    module_meta base_module{
        "base",                     // 模块名
        "1.0.0",                    // 版本号
        {}                          // 无依赖
    };
    base_module.init = []() {
        // 初始化逻辑
    };
    base_module.shutdown = []() {
        // 清理逻辑
    };
    loader.register_module(base_module);

    // 注册依赖模块
    module_meta app_module{
        "app",
        "1.0.0",
        {"base"}                    // 依赖 base 模块
    };
    app_module.init = []() {
        // 应用模块初始化
    };
    loader.register_module(app_module);
}
```

### 2. 加载模块

```cpp
void load_modules() {
    module_loader& loader = module_loader::instance();

    // 加载单个模块（自动加载依赖）
    loader.load("app");

    // 或加载所有已注册模块
    loader.load_all();
}
```

### 3. 获取模块信息

```cpp
void query_module_info() {
    module_loader& loader = module_loader::instance();

    // 检查模块状态
    if (loader.is_loaded("app")) {
        // 获取模块元数据
        const module_meta& meta = loader.get_meta("app");
        std::cout << "模块名: " << meta.name << std::endl;
        std::cout << "版本: " << meta.version << std::endl;
        std::cout << "状态: " << static_cast<int>(meta.state) << std::endl;
    }

    // 获取加载顺序（含依赖）
    std::vector<std::string> order = loader.get_dependency_order("app");
    std::cout << "加载顺序: ";
    for (const auto& name : order) {
        std::cout << name << " -> ";
    }

    // 获取所有已加载模块
    auto loaded = loader.get_loaded_modules();
}
```

### 4. 卸载模块

```cpp
void unload_modules() {
    module_loader& loader = module_loader::instance();

    // 卸载单个模块（同时卸载依赖它的模块）
    loader.unload("base");

    // 或卸载所有模块
    loader.unload_all();
}
```

### 5. 异常处理

```cpp
void safe_load() {
    module_loader& loader = module_loader::instance();

    try {
        loader.load("unknown_module");
    } catch (const module_exception& e) {
        std::cerr << "错误类型: " << module_exception::type_name(e.get_error_type()) << std::endl;
        std::cerr << "错误信息: " << e.what() << std::endl;

        switch (e.get_error_type()) {
            case module_exception::type::not_registered:
                // 处理未注册错误
                break;
            case module_exception::type::circular_dependency:
                // 处理循环依赖
                break;
            case module_exception::type::init_failed:
                // 处理初始化失败
                break;
            default:
                break;
        }
    }
}
```

---

## 依赖关系

### 模块内部依赖

```
module_loader.hpp
    ├── module_meta.hpp
    │       └── module_state.hpp
    ├── module_exception.hpp
    └── ../config.hpp (MYLIB_API 宏定义)
```

### 外部依赖

| 依赖 | 用途 |
|------|------|
| `<stdexcept>` | 异常基类 |
| `<string>` | 字符串处理 |
| `<vector>` | 动态数组 |
| `<functional>` | 回调函数 |
| `<mutex>` | 线程安全锁 |
| `<unordered_map>` | 模块注册表 |
| `<unordered_set>` | 依赖检测集合 |

---

## 状态流转

```
unregistered ──注册──> registered ──初始化──> initializing ──成功──> initialized
                          │                      │
                          │                      └──失败──> failed
                          │
                          └──关闭──> shutting_down ──> registered
```

---

## 异常类型

| 类型 | 说明 |
|------|------|
| `not_registered` | 模块未注册 |
| `already_loaded` | 模块已加载 |
| `circular_dependency` | 检测到循环依赖 |
| `init_failed` | 模块初始化失败 |
| `dependency_failed` | 依赖模块初始化失败 |
| `shutdown_failed` | 模块关闭失败 |

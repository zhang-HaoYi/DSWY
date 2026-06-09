# Module_Loader 动态模块加载模块

## 模块概述

module_loader 模块提供动态模块加载与生命周期管理机制。采用单例模式设计，支持模块注册、依赖解析、按需加载、循环依赖检测以及线程安全操作。

### 主要功能

- **模块注册**：将模块元数据注册到加载器中
- **依赖解析**：自动解析模块依赖关系，确定正确的加载顺序
- **生命周期管理**：通过回调函数管理模块的初始化与关闭
- **循环依赖检测**：在加载过程中自动检测并报告循环依赖
- **线程安全**：所有操作均支持多线程并发访问

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `module_loader` | 模块加载器（单例），提供模块注册、加载、卸载等功能 |
| `module_meta` | 模块元数据结构，包含名称、版本、依赖、回调等 |
| `module_exception` | 模块异常类，用于报告各类错误 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `instance()` | 获取单例实例 |
| `register_module(meta)` | 注册模块 |
| `load(name)` | 加载单个模块（含依赖解析） |
| `load_all()` | 加载所有已注册模块 |
| `unload(name)` | 卸载单个模块 |
| `unload_all()` | 卸载所有已加载模块 |
| `is_loaded(name)` | 检查模块是否已加载 |
| `get_dependency_order(name)` | 获取模块的加载顺序（含依赖） |

---

## 文件结构

```
module_loader/
├── module_state.hpp      # 模块运行时状态枚举定义
├── module_meta.hpp       # 模块元数据结构
├── module_exception.hpp  # 模块异常类
└── module_loader.hpp     # 模块加载器单例，核心管理类
```

---

## 使用示例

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
#include <module_loader/module_loader.hpp>

void load_modules() {
    mylib::module_loader& loader = mylib::module_loader::instance();

    // 加载单个模块（自动加载依赖）
    loader.load("app");

    // 或加载所有已注册模块
    loader.load_all();
}
```

### 3. 获取模块信息

```cpp
#include <module_loader/module_loader.hpp>
#include <iostream>

void query_module_info() {
    mylib::module_loader& loader = mylib::module_loader::instance();

    // 检查模块状态
    if (loader.is_loaded("app")) {
        // 获取模块元数据
        const mylib::module_meta& meta = loader.get_meta("app");
        std::cout << "模块名: " << meta.name << std::endl;
        std::cout << "版本: " << meta.version << std::endl;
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
#include <module_loader/module_loader.hpp>

void unload_modules() {
    mylib::module_loader& loader = mylib::module_loader::instance();

    // 卸载单个模块（同时卸载依赖它的模块）
    loader.unload("base");

    // 或卸载所有模块
    loader.unload_all();
}
```

### 5. 异常处理

```cpp
#include <module_loader/module_loader.hpp>
#include <iostream>

void safe_load() {
    mylib::module_loader& loader = mylib::module_loader::instance();

    try {
        loader.load("unknown_module");
    } catch (const mylib::module_exception& e) {
        std::cerr << "错误类型: " << mylib::module_exception::type_name(e.get_error_type()) << std::endl;
        std::cerr << "错误信息: " << e.what() << std::endl;
    }
}
```

---

## 依赖关系

### 内部依赖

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

---

## 注意事项

1. **单例模式**：`module_loader` 禁止拷贝和移动，只能通过 `instance()` 访问
2. **线程安全**：所有操作均使用互斥锁保护，支持多线程并发访问
3. **依赖顺序**：加载模块时会自动解析依赖关系，按正确顺序加载
4. **循环依赖**：检测到循环依赖时会抛出异常，需修改模块依赖关系

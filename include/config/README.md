# Config 配置管理模块

## 模块概述

Config 模块提供配置文件的加载、解析和缓存功能。基于 JSON 格式，支持嵌套键名查询，采用单例模式设计，线程安全。另提供统一错误类型（`config_error.hpp`：`config::error` 与 `config_result<T>`）与多语言文本管理（`language.h`：`LanguageManager` 与语言便捷函数，纯头文件全内联）。

### 主要功能

- **JSON 配置支持**：基于 nlohmann/json 库，支持标准 JSON 格式
- **嵌套键名查询**：使用点号分隔的键名访问嵌套配置项（如 `"database.host"`）
- **类型安全访问**：提供多种类型的配置项访问方法，支持默认值
- **线程安全**：使用读写锁保护配置数据，支持多线程环境
- **单例模式**：全局唯一实例，统一管理配置
- **便捷函数**：提供全局函数简化调用

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `ConfigManager` | 配置管理器类（单例模式），提供配置加载、解析、缓存功能（声明于 config.hpp，实现于 src/config/config.cpp） |
| `LanguageManager` | 语言管理器类（单例模式，header-only 全内联），提供语言加载、切换、翻译与占位符格式化 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `get_config()` | 获取 ConfigManager 单例引用 |
| `load_config(path)` | 加载配置文件 |
| `config_has(key)` | 检查配置项是否存在 |
| `config_get_string(key)` | 获取字符串配置（返回 `config_result<std::string>`，缺省值用 `value_or`） |
| `config_get_int(key)` | 获取整数配置 |
| `config_get_double(key)` | 获取浮点数配置 |
| `config_get_bool(key)` | 获取布尔值配置 |
| `to_dswy_error(e)` | 将 `config::error` 映射到项目级 `dswy::error_code`（旧名 `to_mylib_error` 在别名区内联转发） |
| `load_language` / `set_language` / `get_language` | 加载语言文件、切换当前语言、读取当前语言 |
| `lang` / `lang_format` / `has_language` / `has_translation` | 获取翻译文本、格式化 `[中文文本]` 占位符、检查语言与词条是否存在 |

---

## 文件结构

```
config/
├── config.hpp        # ConfigManager 声明与配置便捷函数
├── config_error.hpp  # 统一错误类型（config::error、config_result<T>、error_message、to_dswy_error）
├── language.h        # LanguageManager 与语言便捷函数（header-only 全内联）
└── README.md         # 本文档
```

---

## 构建与测试

| 项目 | 声明 |
|------|------|
| 库目标 | dswy_config（src/config/CMakeLists.txt 创建，依赖 dswy_message） |
| 规范导出宏 | DSWY_API（定义于 include/config.hpp，消费 DSWY_EXPORTS 规范名 / MYLIB_EXPORTS 兼容入口；language.h 全内联不标注 DSWY_API） |
| 规范 CMake 变量 | DSWY_CONFIG_SOURCES、DSWY_CONFIG_PUBLIC_INCLUDE_DIRS、DSWY_CONFIG_COMPILE_DEFS |
| 兼容别名 | mylib_config（ALIAS dswy_config）、MYLIB_API、MYLIB_EXPORTS、MYLIB_CONFIG_*（保留向后兼容） |
| 模块总编译目标 | test_config（tests/config/CMakeLists.txt 以 dswy_add_simple_test(test_config config debug_test) 注册；同时为本模块唯一单测目标） |
| 测试输出 | build/tests/<Release|Debug>/config/test_config.exe |
| CTest 注册名 | test_config |

构建与回归命令：

```bat
cmake --build build --config Release --target dswy_config test_config
ctest --test-dir build -C Release -R "^test_config$" --output-on-failure
```

---

## 使用示例

### 基本用法

```cpp
#include "config/config.hpp"
#include <iostream>

int main() {
    // 加载配置文件（默认路径：res/config.json）
    if (auto result = config::load_config("res/config.json"); !result.ok()) {
        std::cerr << "配置加载失败: " << result.error_string() << std::endl;
        return 1;
    }

    // 读取配置项（失败时使用 value_or 回退到默认值）
    std::string host = config::config_get_string("server.host").value_or("localhost");
    int port = config::config_get_int("server.port").value_or(8080);
    bool debug = config::config_get_bool("debug").value_or(false);
    double timeout = config::config_get_double("server.timeout").value_or(30.0);

    std::cout << "服务器: " << host << ":" << port << std::endl;

    return 0;
}
```

### 使用 ConfigManager 类

```cpp
#include "config/config.hpp"
#include <iostream>

void example() {
    auto& cfg = config::ConfigManager::get_instance();

    // 加载配置
    if (auto load_result = cfg.load("config.json"); !load_result.ok()) {
        std::cerr << "配置加载失败: " << load_result.error_string() << std::endl;
        return;
    }

    // 检查配置项是否存在（失败时表示配置未加载）
    if (auto has_result = cfg.has("database"); has_result.ok() && has_result.value()) {
        // 获取嵌套配置
        std::string db_host = cfg.get_string("database.host").value_or("localhost");
        int db_port = cfg.get_int("database.port").value_or(3306);

        // 获取数组配置
        std::vector<std::string> servers = cfg.get_string_array("servers").value_or(std::vector<std::string>{});
        std::vector<int> ports = cfg.get_int_array("ports").value_or(std::vector<int>{});

        // 获取 JSON 对象
        if (auto db_config = cfg.get_json("database"); db_config.ok()) {
            std::cout << "数据库配置: " << db_config.value().dump(2) << std::endl;
        }
    }

    // 获取全部配置
    if (auto all = cfg.get_all(); all.ok()) {
        std::cout << "完整配置: " << all.value().dump(2) << std::endl;
    }

    // 重新加载配置
    if (auto reload_result = cfg.reload(); !reload_result.ok()) {
        std::cerr << "配置重载失败: " << reload_result.error_string() << std::endl;
    }

    // 清除配置
    cfg.clear();
}
```

### 从字符串加载配置

```cpp
#include "config/config.hpp"
#include <iostream>

void load_from_string() {
    std::string json_str = R"({
        "app": {
            "name": "MyApp",
            "version": "1.0.0"
        },
        "debug": true
    })";

    auto& cfg = config::ConfigManager::get_instance();
    if (auto result = cfg.load_from_string(json_str); result.ok()) {
        std::string name = cfg.get_string("app.name").value_or("");
        bool debug = cfg.get_bool("debug").value_or(false);
        std::cout << "应用名: " << name << std::endl;
    } else {
        std::cerr << "配置加载失败: " << result.error_string() << std::endl;
    }
}
```

### 配置文件示例

```json
{
    "server": {
        "host": "127.0.0.1",
        "port": 8080,
        "timeout": 30.5
    },
    "database": {
        "host": "localhost",
        "port": 3306,
        "name": "mydb"
    },
    "servers": ["server1", "server2", "server3"],
    "ports": [8080, 8081, 8082],
    "debug": false
}
```

---

## 依赖关系

### 外部依赖

| 依赖 | 说明 |
|------|------|
| **nlohmann/json** | JSON 解析库，需提前安装 |

### 内部依赖

```
config.hpp
    ├── nlohmann/json.hpp    # JSON 解析库
    ├── message/print.hpp    # 日志输出模块
    ├── ../config.hpp         # 根目录库配置头文件（DSWY_API 定义点）
    └── config_error.hpp     # config::error 与 config_result<T>（经 dswy/result.hpp 引入 dswy::result）
language.h
    ├── config.hpp / config_error.hpp
    ├── message/print.hpp    # 日志输出模块
    └── file/path.hpp        # 可执行文件路径（默认语言文件定位）
```

---

## 注意事项

1. **键名格式**：嵌套键名使用点号分隔，如 `"database.host"`
2. **线程安全**：ConfigManager 使用读写锁，支持多线程并发读取
3. **返回值**：所有可能失败的操作均返回 `config::config_result<T>`（即 `dswy::result<T, config::error>`），调用方通过 `.ok()` 判断并使用 `.value_or(default)` 提供默认值
4. **错误信息**：`config::error` 提供 ADL 可用的 `error_message` 重载，`result.error_string()` 可输出中文描述；跨模块通用错误码经 `config::to_dswy_error()` 映射（旧名 `to_mylib_error` 保留内联转发）
5. **单例模式**：ConfigManager 禁止拷贝和移动，只能通过 `get_instance()` 访问

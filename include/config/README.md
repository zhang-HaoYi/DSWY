# Config 配置管理模块

## 模块概述

Config 模块提供配置文件的加载、解析和缓存功能。基于 JSON 格式，支持嵌套键名查询，采用单例模式设计，线程安全。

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
| `ConfigManager` | 配置管理器类（单例模式），提供配置加载、解析、缓存功能 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `get_config()` | 获取 ConfigManager 单例引用 |
| `load_config(path)` | 加载配置文件 |
| `config_has(key)` | 检查配置项是否存在 |
| `config_get_string(key, default)` | 获取字符串配置 |
| `config_get_int(key, default)` | 获取整数配置 |
| `config_get_double(key, default)` | 获取浮点数配置 |
| `config_get_bool(key, default)` | 获取布尔值配置 |

---

## 文件结构

```
config/
├── config.hpp    # 配置管理器实现
└── README.md     # 本文档
```

---

## 使用示例

### 基本用法

```cpp
#include "config/config.hpp"
#include <iostream>

int main() {
    // 加载配置文件（默认路径：res/config.json）
    config::load_config("res/config.json");
    
    // 读取配置项
    std::string host = config::config_get_string("server.host", "localhost");
    int port = config::config_get_int("server.port", 8080);
    bool debug = config::config_get_bool("debug", false);
    double timeout = config::config_get_double("server.timeout", 30.0);
    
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
    if (!cfg.load("config.json")) {
        std::cerr << "配置加载失败" << std::endl;
        return;
    }
    
    // 检查配置项是否存在
    if (cfg.has("database")) {
        // 获取嵌套配置
        std::string db_host = cfg.get_string("database.host");
        int db_port = cfg.get_int("database.port", 3306);
        
        // 获取数组配置
        std::vector<std::string> servers = cfg.get_string_array("servers");
        std::vector<int> ports = cfg.get_int_array("ports");
        
        // 获取 JSON 对象
        auto db_config = cfg.get_json("database");
        if (db_config.has_value()) {
            std::cout << "数据库配置: " << db_config.value().dump(2) << std::endl;
        }
    }
    
    // 获取全部配置
    auto all = cfg.get_all();
    if (all.has_value()) {
        std::cout << "完整配置: " << all.value().dump(2) << std::endl;
    }
    
    // 重新加载配置
    cfg.reload();
    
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
    if (cfg.load_from_string(json_str)) {
        std::string name = cfg.get_string("app.name");
        bool debug = cfg.get_bool("debug");
        std::cout << "应用名: " << name << std::endl;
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
    └── config.hpp (根目录)   # 库配置头文件
```

---

## 注意事项

1. **键名格式**：嵌套键名使用点号分隔，如 `"database.host"`
2. **线程安全**：ConfigManager 使用读写锁，支持多线程并发读取
3. **默认值**：所有获取方法都支持默认值参数，避免配置缺失导致的错误
4. **单例模式**：ConfigManager 禁止拷贝和移动，只能通过 `get_instance()` 访问

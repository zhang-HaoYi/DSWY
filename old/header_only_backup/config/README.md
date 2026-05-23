# Config 配置文件管理模块 & Language 语言通配模块

## 概述

Config 模块提供配置文件的加载、解析和缓存功能，支持嵌套键名查询，线程安全。默认扫描并解析项目根目录下 `res/config.json` 文件作为配置数据源。

Language 模块提供多语言支持，允许通过 `[中文文本]` 格式的占位符获取对应语言的翻译文本，支持语言文件加载、缓存、线程安全，与 message 模块原生适配。

## 特性

### Config 模块

- **Header-only 设计**：无需编译，直接包含头文件即可使用
- **单例模式**：全局唯一实例，方便访问
- **线程安全**：使用 `std::shared_mutex` 实现读写锁，支持多线程并发读取
- **嵌套键名查询**：支持使用点号分隔的键名（如 `database.host`）
- **多种数据类型支持**：字符串、整数、64位整数、浮点数、布尔值、数组、JSON对象
- **完善的错误处理**：配置文件不存在、解析失败、键名不存在等异常情况
- **日志集成**：与 message 模块集成，输出不同级别的日志

### Language 模块

- **Header-only 设计**：无需编译，直接包含头文件即可使用
- **单例模式**：全局唯一实例，方便访问
- **线程安全**：使用 `std::shared_mutex` 实现读写锁，支持多线程并发读取
- **占位符支持**：支持使用 `[中文文本]` 格式的占位符
- **默认语言为中文**：无需加载语言文件即可使用
- **完善的错误处理**：语言文件不存在、解析失败、翻译不存在等异常情况
- **日志集成**：与 message 模块集成，输出不同级别的日志

---

## 快速开始

### Config 模块

```cpp
#include "config/config.h"

int main() {
    // 加载配置文件（默认：res/config.json）
    if (!config::load_config("res/config.json")) {
        // 处理加载失败
        return -1;
    }

    // 获取配置项
    std::string host = config::config_get_string("database.host", "localhost");
    int port = config::config_get_int("database.port", 3306);
    bool debug = config::config_get_bool("app.debug", false);

    return 0;
}
```

### Language 模块

```cpp
#include "config/language.h"

int main() {
    // 加载语言文件（默认路径：res/language/{language_name}.json）
    if (!config::load_language("en_US")) {
        return -1;
    }

    // 设置当前语言
    config::set_language("en_US");

    // 获取翻译文本
    std::string greeting = config::lang("你好");  // 返回 "Hello"

    // 格式化包含占位符的文本
    std::string text = config::lang_format("欢迎来到[世界]！");  // 返回 "Welcome to World!"

    return 0;
}
```

---

## 配置文件示例

### Config 配置文件示例 (res/config.json)

```json
{
    "app": {
        "name": "mylib",
        "version": "2.3.0",
        "debug": true
    },
    "database": {
        "host": "localhost",
        "port": 3306,
        "name": "mylib_db",
        "credentials": {
            "username": "admin",
            "password": "secret123"
        }
    },
    "server": {
        "host": "0.0.0.0",
        "port": 8080,
        "max_connections": 100,
        "timeout": 30.5
    },
    "features": {
        "enable_cache": true,
        "supported_formats": ["json", "xml", "yaml"]
    }
}
```

### Language 语言文件示例 (res/language/en_US.json)

```json
{
    "你好": "Hello",
    "世界": "World",
    "欢迎来到[世界]！": "Welcome to [世界]！",
    "你好，世界！": "Hello, World!"
}
```

---

## API 参考

### Config 全局便捷函数

| 函数 | 说明 |
|------|------|
| `load_config(path)` | 加载配置文件 |
| `config_has(key)` | 检查配置项是否存在 |
| `config_get_string(key, default)` | 获取字符串配置项 |
| `config_get_int(key, default)` | 获取整数配置项 |
| `config_get_int64(key, default)` | 获取64位整数配置项 |
| `config_get_double(key, default)` | 获取浮点数配置项 |
| `config_get_bool(key, default)` | 获取布尔值配置项 |

### Language 全局便捷函数

| 函数 | 说明 |
|------|------|
| `load_language(language_name, file_path)` | 加载语言文件 |
| `set_language(language_name)` | 设置当前语言 |
| `get_language()` | 获取当前语言 |
| `lang(chinese_text)` | 获取翻译文本 |
| `lang_format(text)` | 格式化包含占位符的文本 |
| `has_language(language_name)` | 检查语言是否已加载 |
| `has_translation(chinese_text, language_name)` | 检查翻译是否存在 |

---

## ConfigManager 类方法

### 配置加载

```cpp
// 从文件加载
bool load(const std::string& config_path = "res/config.json");

// 从JSON字符串加载
bool load_from_string(const std::string& json_str);

// 重新加载配置文件
bool reload();

// 清空配置
void clear();

// 检查是否已加载
bool is_loaded() const;

// 获取配置文件路径
std::string get_config_path() const;
```

### 配置查询

```cpp
// 基本类型获取
std::string get_string(const std::string& key, const std::string& default_value = "") const;
int get_int(const std::string& key, int default_value = 0) const;
int64_t get_int64(const std::string& key, int64_t default_value = 0) const;
double get_double(const std::string& key, double default_value = 0.0) const;
bool get_bool(const std::string& key, bool default_value = false) const;

// 数组类型获取
std::vector<std::string> get_string_array(const std::string& key) const;
std::vector<int> get_int_array(const std::string& key) const;

// JSON对象获取
std::optional<json> get_json(const std::string& key) const;
std::optional<json> get_all() const;

// 存在性检查
bool has(const std::string& key) const;
```

---

## LanguageManager 类方法

### 语言文件管理

```cpp
// 加载语言文件
bool load_language(const std::string& language_name, const std::string& file_path = "");

// 设置当前语言
bool set_current_language(const std::string& language_name);

// 获取当前语言
std::string get_current_language() const;

// 检查语言是否已加载
bool has_language(const std::string& language_name) const;

// 获取所有已加载的语言列表
std::vector<std::string> get_loaded_languages() const;

// 重新加载语言文件
bool reload_language(const std::string& language_name);

// 清空所有语言数据
void clear();
```

### 文本获取

```cpp
// 获取翻译文本
std::string get_text(const std::string& chinese_text) const;

// 格式化包含占位符的文本
std::string format_text(const std::string& text) const;

// 检查翻译是否存在
bool has_translation(const std::string& chinese_text, const std::string& language_name = "") const;
```

---

## 使用示例

### Config 嵌套键名查询

```cpp
// 配置文件内容：
// {
//   "database": {
//     "host": "localhost",
//     "port": 3306,
//     "credentials": {
//       "username": "admin"
//     }
//   }
// }

// 查询方式：
config::config_get_string("database.host");                    // 返回 "localhost"
config::config_get_int("database.port");                       // 返回 3306
config::config_get_int64("database.big_number");                // 返回 64位整数
config::config_get_string("database.credentials.username");    // 返回 "admin"
```

### Config 获取数组配置

```cpp
// 获取字符串数组
auto formats = config::ConfigManager::get_instance().get_string_array("features.supported_formats");
for (const auto& fmt : formats) {
    std::cout << fmt << std::endl;
}

// 获取整数数组
auto ports = config::ConfigManager::get_instance().get_int_array("server.allowed_ports");
```

### Config 获取JSON对象

```cpp
// 获取整个数据库配置对象
auto db_config = config::ConfigManager::get_instance().get_json("database");
if (db_config.has_value()) {
    // 使用JSON对象
    for (auto& [key, value] : db_config.value().items()) {
        std::cout << key << ": " << value << std::endl;
    }
}

// 获取整个配置
auto all_config = config::ConfigManager::get_instance().get_all();
```

### Config 从字符串加载配置

```cpp
std::string json_str = R"({
    "test_key": "test_value",
    "test_number": 123
})";

if (config::ConfigManager::get_instance().load_from_string(json_str)) {
    std::string value = config::config_get_string("test_key");
}
```

### Config 检查配置项是否存在

```cpp
if (config::config_has("server.timeout")) {
    double timeout = config::config_get_double("server.timeout");
    std::cout << "Timeout: " << timeout << std::endl;
} else {
    std::cout << "Timeout not configured, using default" << std::endl;
}
```

### Config 重新加载配置

```cpp
// 修改配置文件后重新加载
if (config::ConfigManager::get_instance().reload()) {
    std::cout << "配置重新加载成功" << std::endl;
}
```

### Language 基本使用

```cpp
// 加载语言文件
config::load_language("en_US");

// 设置当前语言
config::set_language("en_US");

// 获取当前语言
std::string current_lang = config::get_language();  // 返回 "en_US"

// 获取翻译
std::string hello = config::lang("你好");  // 返回 "Hello"

// 检查翻译是否存在
bool exists = config::has_translation("你好");  // 返回 true
```

### Language 占位符替换

```cpp
// 设置为英文
config::load_language("en_US");
config::set_language("en_US");

// 格式化文本 - [中文文本] 占位符会被替换
std::string text = config::lang_format("欢迎来到[世界]！");
// 输出: "Welcome to World!"

// 多占位符
std::string text2 = config::lang_format("你好，[世界]！");
// 输出: "Hello, World!"
```

### Language 获取已加载语言列表

```cpp
auto languages = config::LanguageManager::get_instance().get_loaded_languages();
for (const auto& lang : languages) {
    std::cout << lang << std::endl;
}
```

---

## 错误处理

### Config 错误处理

模块内置完善的错误处理机制：

- **配置文件不存在**：`load()` 返回 `false`，输出错误日志
- **JSON解析失败**：`load()` 返回 `false`，输出错误日志
- **键名不存在**：返回默认值，输出日志级别为 `_log`
- **类型转换失败**：返回默认值，输出警告日志

```cpp
// 错误处理示例
if (!config::load_config("config.json")) {
    // 配置文件加载失败
    // 使用默认配置或退出程序
    return -1;
}

// 键名不存在时使用默认值
std::string value = config::config_get_string("nonexistent.key", "default_value");
```

### Language 错误处理

- **语言文件不存在**：`load_language()` 返回 `false`，输出错误日志
- **JSON解析失败**：`load_language()` 返回 `false`，输出错误日志
- **翻译不存在**：返回原始中文文本，输出日志级别为 `_log`
- **语言未加载**：设置当前语言返回 `false`，获取翻译返回原始文本

```cpp
// 错误处理示例
if (!config::load_language("ja_JP")) {
    // 语言文件加载失败
    std::cout << "Failed to load Japanese language file" << std::endl;
}

// 翻译不存在时返回原始中文文本
std::string text = config::lang("未定义的文本");  // 返回 "未定义的文本"
```

---

## 线程安全

两个模块都使用 `std::shared_mutex` 实现读写锁：

- **读操作**：多个线程可以同时读取配置/翻译
- **写操作**：加载、重新加载、清空等操作会阻塞所有读写

```cpp
// Config 多线程安全使用示例
std::thread t1([]() {
    std::string host = config::config_get_string("database.host");
});

std::thread t2([]() {
    int port = config::config_get_int("database.port");
});

t1.join();
t2.join();

// Language 多线程安全使用示例
std::thread t3([]() {
    std::string text = config::lang("你好");
});

std::thread t4([]() {
    std::string text = config::lang("世界");
});

t3.join();
t4.join();
```

---

## 日志级别

### Config 日志级别

| 情况 | 日志级别 | 说明 |
|------|----------|------|
| 配置加载成功 | `_inf` | 信息级别 |
| 配置重新加载 | `_inf` | 信息级别 |
| 配置清空 | `_inf` | 信息级别 |
| 键名不存在 | `_log` | 详细日志（可关闭） |
| 配置未加载 | `_war` | 警告级别 |
| 类型转换失败 | `_war` | 警告级别 |
| 文件不存在 | `_err` | 错误级别 |
| 解析失败 | `_err` | 错误级别 |

### Language 日志级别

| 情况 | 日志级别 | 说明 |
|------|----------|------|
| 语言管理器初始化 | `_inf` | 信息级别 |
| 语言文件加载成功 | `_inf` | 信息级别 |
| 当前语言切换 | `_inf` | 信息级别 |
| 语言数据清空 | `_inf` | 信息级别 |
| 翻译不存在 | `_log` | 详细日志（可关闭） |
| 当前语言未加载 | `_log` | 详细日志 |
| 语言未加载 | `_war` | 警告级别 |
| 无法重载 | `_war` | 警告级别 |
| 文件不存在 | `_err` | 错误级别 |
| 无法打开文件 | `_err` | 错误级别 |
| JSON解析失败 | `_err` | 错误级别 |
| 文件格式错误 | `_err` | 错误级别 |

---

## 测试

运行测试：

```bash
# 交互式菜单
mylib.exe

# 命令行直接运行 Config 测试
mylib.exe --test 18

# 命令行直接运行 Language 测试
mylib.exe --test 19

# 批处理模式
mylib.exe --test 18 --batch
mylib.exe --test 19 --batch
```

### Config 测试覆盖

- 基本加载功能
- 字符串/整数/浮点数/布尔值获取
- 64位整数获取
- 数组类型获取
- 配置项存在性检查
- JSON对象获取
- 从字符串加载配置
- 重新加载配置
- 线程安全性测试（10线程×100次迭代）
- 错误处理机制

### Language 测试覆盖

- 语言文件加载和解析
- 语言切换功能
- 文本获取和翻译
- 占位符替换
- 与message模块集成
- 线程安全性测试
- 容错处理
- 语言管理功能

---

## 依赖

- **nlohmann/json**：JSON 解析库（header-only）
- **message 模块**：日志输出
- **file 模块**：路径操作（Language 模块依赖）

---

## 文件结构

```
include/config/
├───config.h          # 配置模块头文件
├───language.h        # 语言通配模块头文件
└───README.md         # 模块文档

src/config/
├───config_test.h     # 配置模块测试文件
└───language_test.h   # 语言模块测试文件
```

---

## 注意事项

### Config 注意事项

1. 配置文件默认路径为 `res/config.json`，建议将配置文件放在项目根目录下的 `res/` 目录
2. 配置文件必须是有效的 JSON 格式
3. 嵌套键名使用点号 `.` 分隔
4. 所有查询方法都有默认值参数，建议始终提供默认值
5. 线程安全仅保证并发读取，写操作应避免在多线程环境中频繁调用

### Language 注意事项

1. 语言文件默认路径为 `res/language/{language_name}.json`
2. 语言文件必须是有效的 JSON 格式，根节点必须是 JSON 对象
3. 占位符格式：`[中文文本]`，中括号内为中文
4. 默认语言为中文（zh_CN），无需加载语言文件即可使用
5. 翻译不存在时返回原始中文文本
6. 线程安全仅保证并发读取，写操作应避免在多线程环境中频繁调用

---

## 更新日志

### v2.0.0 (2026-04-29)

- 新增 Language 语言通配模块
- 支持多语言文件加载和切换
- 支持 `[中文文本]` 占位符格式
- 新增 `config_get_int64` 64位整数获取接口
- 新增 `get_config_path` 获取配置文件路径接口

### v1.0.0 (2026-04-28)

- 初始版本
- 支持配置文件加载和解析
- 支持嵌套键名查询
- 支持多种数据类型
- 线程安全实现
- 完善的错误处理机制
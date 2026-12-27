# json_parser 模块手册

> 模块文件：include/parser/json/json_parser.h（header-only，预留接口，无对应 .cpp）
> 职责：定义 JSON 解析器的抽象接口，供后续实现或适配第三方 JSON 库。
> 交叉链接：[README.md](../README.md)；现有实现见 [json_value.md](json_value.md)；兼容适配见 [nlohmann_compat.md](nlohmann_compat.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | `json_parser` 抽象接口与抽象 `json_value` 接口的声明 |
| 不负责 | 任何解析实现；本模块内没有可实例化的解析器 |

设计要点：

- 纯虚接口，解析返回 `dswy::result<std::shared_ptr<json_value>, parser::error>`，失败以错误码传递。
- 接口注释说明当前实现可委托给 nlohmann-json，后续可替换为自研实现。
- 本头文件与 [json_value.h](json_value.md) 在同一命名空间里定义了同名的 `value_type` 与 `json_value`。

> ⚠️ `json_parser.h` 与 `json_value.h` 不能在同一个编译单元同时包含：两者都定义 `parser::json::value_type` 和 `parser::json::json_value`，重复定义会导致编译错误。一个模块用哪一个，取决于是否需要本接口的错误码风格。

## 2. 引入方式与依赖

```cpp
#include <parser/json/json_parser.h>
```

头文件内部引入：

```text
json_parser.h
├── #include <string>、<string_view>、<memory>
└── #include "../parser_error.hpp"   → include/parser/parser_error.hpp（parser::error）
```

`dswy::result` 由 `parser_error.hpp` 间接引入（`include/dswy/result.hpp`，旧路径 `include/mylib/result.hpp` 为兼容转发头）。

## 3. 类型定义

### 3.1 `enum class value_type`

| 枚举值 | 含义 |
|---|---|
| `null` | 空值 |
| `boolean` | 布尔 |
| `number` | 数字 |
| `string` | 字符串 |
| `array` | 数组 |
| `object` | 对象 |

### 3.2 `class json_value`（抽象接口）

| 接口 | 类型 | 默认实现 |
|---|---|---|
| `virtual ~json_value()` | 析构 | = default |
| `type()` | 纯虚 | 由实现给出 |
| `is_null()` 等六个检查 | 虚 | 基于 `type()` 比较 |
| `as_boolean()` | 虚 | 返回 `false` |
| `as_number()` | 虚 | 返回 `0.0` |
| `as_string()` | 虚 | 返回静态空字符串引用 |

> 💡 默认实现只给出占位值，真正的取值应由派生类覆盖。派生类若不覆盖 `as_*`，调用方拿到的是空串、0.0 或 false，而不是错误。

### 3.3 `class json_parser`（抽象接口）

| 接口 | 类型 |
|---|---|
| `virtual ~json_parser()` | 析构，= default |
| `parse(std::string_view)` | 纯虚 |
| `parse_file(const std::string&)` | 纯虚 |

## 4. API 参考

### 4.1 `json_parser::parse`

```cpp
virtual dswy::result<std::shared_ptr<json_value>, parser::error>
parse(std::string_view json) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `json` | `std::string_view` | JSON 文本 |

返回 `dswy::result`，成功持有 `std::shared_ptr<json_value>`，失败持有 `parser::error`。纯虚函数无实现，具体错误码由派生类决定。

### 4.2 `json_parser::parse_file`

```cpp
virtual dswy::result<std::shared_ptr<json_value>, parser::error>
parse_file(const std::string& file_path) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `file_path` | `const std::string&` | 文件路径，字符编码由实现决定 |

返回值结构同 `parse`。纯虚函数无实现。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 直接实例化 `json_parser` | 编译失败（纯虚类） |
| 派生类未实现两个纯虚函数 | 编译失败 |
| 派生类返回 `dswy::result` 的失败 | 错误码取值由实现定义，接口不约束 |

> ⚠️ 本头文件只定义接口，`include/parser` 与 `src/parser` 内没有实现类。若项目别处有派生实现，需在集成时确认其错误码与本接口约定一致；本次手册只覆盖授权目录内可见的源码。

## 6. 完整示例

```cpp
#include <parser/json/json_parser.h>
#include <memory>

// 派生类自行决定错误码与解析实现
class my_json_parser : public parser::json::json_parser {
public:
    dswy::result<std::shared_ptr<parser::json::json_value>, parser::error>
    parse(std::string_view) override {
        return dswy::result<std::shared_ptr<parser::json::json_value>, parser::error>::failure(
            parser::error::unsupported_operation, "未实现");
    }

    dswy::result<std::shared_ptr<parser::json::json_value>, parser::error>
    parse_file(const std::string&) override {
        return dswy::result<std::shared_ptr<parser::json::json_value>, parser::error>::failure(
            parser::error::unsupported_operation, "未实现");
    }
};
```

> 示例未在本次任务环境中编译运行。`dswy::result` 的构造接口以 `include/dswy/result.hpp` 为准，本模块源码中只出现 `dswy::result<...>` 的返回类型写法。

## 7. 常见问题

**为什么不直接用 `json_value`？** [json_value.md](json_value.md) 是带实现的具体类，解析失败抛异常。本接口面向需要错误码返回、且解析实现可替换的场景。两者同名，不能同文件包含。

**`as_boolean` 返回 false 是解析失败吗？** 不是。这里是接口的默认占位实现，返回值与解析状态无关。派生类应覆盖取值函数，并在自己的数据模型上实现类型检查。

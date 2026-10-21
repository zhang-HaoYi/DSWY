# nlohmann_compat 模块手册

> 模块文件：include/parser/json/nlohmann_compat.h（header-only，无对应 .cpp）
> 职责：在 `MYLIB_USE_NLOHMANN_JSON_COMPAT` 宏启用时提供 `nlohmann::json` 与 `parser::json::json_value` 的双向转换。
> 交叉链接：[README.md](../README.md)；转换源类型见 [json_value.md](json_value.md)。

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
| 负责 | `nlohmann::adl_serializer<parser::json::json_value>` 特化，两个方向的类型转换 |
| 不负责 | JSON 文本解析；类型深拷贝之外的语义映射（如键顺序） |

设计要点：

- 整个文件被 `#ifdef MYLIB_USE_NLOHMANN_JSON_COMPAT` 包裹，宏未定义时引入本头文件等于空操作。
- 依赖 nlohmann-json 与 [json_value.h](json_value.md)，转换递归处理数组与对象。
- 用途是旧代码从 nlohmann::json 迁移到自研 `json_value` 时的过渡层。

## 2. 引入方式与依赖

```cpp
#define MYLIB_USE_NLOHMANN_JSON_COMPAT
#include <parser/json/nlohmann_compat.h>
```

头文件内部引入：

```text
nlohmann_compat.h
└── #ifdef MYLIB_USE_NLOHMANN_JSON_COMPAT
    ├── <parser/json/json_value.h>   → include/parser/json/json_value.h
    └── <nlohmann/json.hpp>          → 第三方 nlohmann-json
```

| 依赖 | 用途 |
|---|---|
| nlohmann-json | `json`、`value_t`、`adl_serializer` |
| `mylib_parser` | `json_value` 的实现（`src/parser/json_value.cpp`） |

## 3. 类型定义

### 3.1 `nlohmann::adl_serializer<parser::json::json_value>`

| 静态成员 | 签名 |
|---|---|
| `to_json` | `static void to_json(json& j, const parser::json::json_value& val)` |
| `from_json` | `static void from_json(const json& j, parser::json::json_value& val)` |

无枚举、无结构体新增。

## 4. API 参考

### 4.1 `to_json`

```cpp
static void to_json(json& j, const parser::json::json_value& val);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `j` | `nlohmann::json&` | 输出，原有内容被覆盖 |
| `val` | `const parser::json::json_value&` | 输入值 |

处理流程（与实现一致）：按 `val.type()` 分支，null 赋 `nullptr`，boolean、number、string 赋对应标量，array 递归 `push_back` 每个元素，object 递归按键写入。无返回值，不抛异常（递归转换中的第三方异常除外）。

### 4.2 `from_json`

```cpp
static void from_json(const json& j, parser::json::json_value& val);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `j` | `const nlohmann::json&` | 输入 |
| `val` | `parser::json::json_value&` | 输出 |

处理流程（与实现一致）：按 `j.type()` 分支，见 [§5](#5-行为详解) 的映射表。数组与对象递归构造后整体赋值；`default` 分支不修改 `val`。

## 5. 行为详解

### 5.1 类型映射

| `nlohmann::json` 类型 | `json_value` 类型 | 说明 |
|---|---|---|
| `null` | `null` | |
| `boolean` | `boolean` | |
| `number_integer` | `number` | 转 `double` |
| `number_unsigned` | `number` | 转 `double` |
| `number_float` | `number` | |
| `string` | `string` | |
| `array` | `array` | 递归转换 |
| `object` | `object` | 递归转换 |
| 其他（binary、discarded 等） | 不修改 | 落入 `default` 分支 |

| `json_value` 类型 | `nlohmann::json` 类型 |
|---|---|
| `null` | `nullptr` |
| `boolean` | `boolean` |
| `number` | `number_float` |
| `string` | `string` |
| `array` | `array` |
| `object` | `object` |

> ⚠️ `number_unsigned` 转 `double` 会丢失大于 `2^53` 的整数精度。模型权重或 ID 建议存原始字节或字符串。

> ⚠️ `from_json` 对 `binary`、`discarded` 等类型不写入 `val`，也不会报错。转换前自行检查 `j.type()`。

对象键顺序：`json_value` 的对象是 `std::unordered_map`（见 [json_value.md §5.2](json_value.md#52-序列化细节)），双向转换都不保留 nlohmann 的插入顺序。

## 6. 完整示例

```cpp
#define MYLIB_USE_NLOHMANN_JSON_COMPAT
#include <parser/json/nlohmann_compat.h>
#include <iostream>

int main() {
    nlohmann::json j = {{"name", "my_lib"}, {"count", 2}};

    // ① nlohmann::json → json_value
    parser::json::json_value v = j;   // 走 from_json

    // ② 读取
    std::cout << v["name"].as_string() << "\n";

    // ③ json_value → nlohmann::json
    nlohmann::json back = v;          // 走 to_json
    std::cout << back["count"].get<int>() << "\n";
}
```

预期输出：

```text
my_lib
2
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。`parser::json::json_value v = j;` 依赖 nlohmann 的隐式转换入口，等价于显式调用 `from_json`。

## 7. 常见问题

**宏没定义会怎样？** 头文件内容整体被条件编译跳过，`adl_serializer` 特化不存在，`json_value` 与 `nlohmann::json` 之间没有隐式转换，直接赋值会编译错误。

**为什么转换后对象键顺序变了？** `json_value` 用 `unordered_map` 存对象，见 [json_value.md §5.2](json_value.md#52-序列化细节)。需要顺序时自行维护键列表。

**能和 [json_parser.md](json_parser.md) 的抽象接口混用吗？** 不能。本文件引用的是具体的 `json_value`（json_value.h），与 json_parser.h 中的同名抽象类冲突，见 [json_parser.md §1](json_parser.md#1-模块定位)。

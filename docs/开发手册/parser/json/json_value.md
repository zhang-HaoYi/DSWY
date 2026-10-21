# json_value 模块手册

> 模块文件：include/parser/json/json_value.h（声明）+ src/parser/json_value.cpp（实现）
> 职责：自研 JSON 值类型，负责 JSON 文本解析、类型查询、取值与序列化。
> 交叉链接：[README.md](../README.md)；接口预留见 [json_parser.md](json_parser.md)；兼容层见 [nlohmann_compat.md](nlohmann_compat.md)。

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
| 负责 | JSON 文本到 `json_value` 树的解析、`json_value` 的取值与序列化 |
| 不负责 | 文件 IO；对象键顺序保留；注释、尾逗号等扩展语法 |

设计要点：

- 六种 JSON 类型存在 `std::variant<nullptr_t, bool, double, std::string, array_type, object_type>` 中，类型由 variant 承载，无虚函数。
- 数字统一存 `double`，无独立整型。
- 对象用 `std::unordered_map`，键顺序不保证与输入一致。

## 2. 引入方式与依赖

```cpp
#include <parser/json/json_value.h>
```

头文件内部引入 `<string>`、`<string_view>`、`<vector>`、`<unordered_map>`、`<variant>`、`<optional>`。实现文件额外使用 `<stdexcept>`、`<sstream>`、`<cmath>`、`<limits>`。实现编译进 `mylib_parser` 目标（见 [README.md §5](../README.md#5-最小开始)）。

## 3. 类型定义

### 3.1 `enum class value_type`

| 枚举值 | 含义 | 对应存储类型 |
|---|---|---|
| `null` | 空值 | `std::nullptr_t` |
| `boolean` | 布尔 | `bool` |
| `number` | 数字 | `double` |
| `string` | 字符串 | `std::string` |
| `array` | 数组 | `std::vector<json_value>` |
| `object` | 对象 | `std::unordered_map<std::string, json_value>` |

### 3.2 `class json_value`

| 类型别名 | 定义 |
|---|---|
| `array_type` | `std::vector<json_value>` |
| `object_type` | `std::unordered_map<std::string, json_value>` |

构造函数一组：默认（null）、`bool`、`double`、`int`（转存 `double`）、`const std::string&`、`const char*`、`array_type`、`object_type`，均为直接构造对应 variant 分支。

## 4. API 参考

### 4.1 `parse`

```cpp
static json_value parse(std::string_view json);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `json` | `std::string_view` | JSON 文本，不复制 |

成功返回解析出的值；失败抛 `std::runtime_error`，描述形如 `JSON 解析错误：...`。

处理流程（与实现一致）：

1. 构造内部 `parser_state`，调用 `parse_value` 解析一个值。
2. 跳过尾部空白后若仍有剩余字符，抛 `std::runtime_error("JSON 解析错误：输入中存在多余的字符")`。
3. `parse_value` 按首字符分派：`n` 走 `parse_null`，`t`/`f` 走 `parse_bool`，`"` 走 `parse_string_value`，`[` 走 `parse_array`，`{` 走 `parse_object`，`-` 或数字走 `parse_number`；其他字符返回默认 null 值，由第 2 步的剩余字符检查兜底报错。

> ⚠️ 头文件注释写“失败返回 nullptr”，实现失败时抛异常。以实现为准：调用方要按抛异常写错误处理，或自行 try/catch 包装。

### 4.2 `serialize`

```cpp
std::string serialize() const;
```

无参数。返回紧凑 JSON 文本（无缩进、无多余空白）。

处理流程（与实现一致）：

1. 按 `type()` 分支输出：null、boolean、number、string、array、object。
2. number：NaN 或正负无穷输出 `null`；值为整数且 `abs(v) < 1e15` 时按 `long long` 输出整数形式；其余用 `std::ostringstream` 输出。
3. string 与对象键经 `escape_json_string` 转义：`"`、`\`、`\b`、`\f`、`\n`、`\r`、`\t`，小于 `0x20` 的字符写成 `\u00xx`。
4. array、object 递归调用 `serialize`，元素间用 `,` 连接，无空格。

### 4.3 类型查询

```cpp
value_type type() const;
bool is_null() const;
bool is_boolean() const;
bool is_number() const;
bool is_string() const;
bool is_array() const;
bool is_object() const;
```

无参数，无异常。`type()` 用 `std::visit` 按 variant 分支返回枚举；六个 `is_*` 比较 `type()` 的结果。

### 4.4 值获取

```cpp
bool as_bool() const;
double as_number() const;
int as_int() const;
const std::string& as_string() const;
const array_type& as_array() const;
const object_type& as_object() const;
```

| 接口 | 成功 | 类型不匹配 |
|---|---|---|
| `as_bool` | bool 值 | 抛 `std::runtime_error("json_value 不是布尔类型")` |
| `as_number` | double 值 | 抛 `std::runtime_error("json_value 不是数字类型")` |
| `as_int` | `static_cast<int>(as_number())` | 同 `as_number` |
| `as_string` | 字符串引用 | 抛 `std::runtime_error("json_value 不是字符串类型")` |
| `as_array` | 数组引用 | 抛 `std::runtime_error("json_value 不是数组类型")` |
| `as_object` | 对象引用 | 抛 `std::runtime_error("json_value 不是对象类型")` |

### 4.5 下标访问

```cpp
const json_value& operator[](const std::string& key) const;
json_value& operator[](const std::string& key);
const json_value& operator[](std::size_t index) const;
json_value& operator[](std::size_t index);
```

| 版本 | 目标类型 | 键不存在或越界 |
|---|---|---|
| const 键 | object | 返回静态 null 值，不抛异常 |
| 非 const 键 | 非 object 时先替换为 object | 插入 null 值并返回引用 |
| const 下标 | array | 抛 `std::out_of_range("json_value 数组越界")` |
| 非 const 下标 | 非 array 时先替换为 array | `resize(index + 1)` 后返回引用，新增元素为 null |

### 4.6 大小与比较

```cpp
std::size_t size() const;
bool operator==(const json_value& other) const;
bool operator!=(const json_value& other) const;
```

`size()`：array、object 返回元素数；null 返回 0；其余类型返回 1。`operator==` 先比 `type()`，类型不同直接 false；同类型逐值比较。

## 5. 行为详解

### 5.1 解析语法

| 语法 | 行为 |
|---|---|
| 空白 | 空格、`\t`、`\n`、`\r` 被跳过 |
| `null` | 必须完整匹配 `null`，否则抛异常 |
| 布尔 | 只认 `true`、`false` |
| 数字 | 可选 `-`、整数部分（0 或非 0 开头的数字串）、可选小数部分（点后必须有数字）、可选指数（e/E、可选符号、必须有数字），最终 `std::stod` 转换 |
| 字符串 | 双引号包裹；转义支持 `\"`、`\\`、`\/`、`\b`、`\f`、`\n`、`\r`、`\t`、`\uXXXX` |
| 数组 | `[` 元素 `,` 元素 `]`，允许空数组 |
| 对象 | `{` 键 `:` 值 `}`，键必须是带引号的字符串，允许空对象 |

| 失败点 | 异常描述 |
|---|---|
| `null` / 布尔字面量不完整 | `JSON 解析错误：期望 null`、`JSON 解析错误：期望布尔值` |
| 数字格式非法 | `JSON 解析错误：无效的数字`、`JSON 解析错误：小数点后需要数字`、`JSON 解析错误：指数部分需要数字` |
| 字符串未闭合或转义不完整 | `JSON 解析错误：意外的字符串结束`、`JSON 解析错误：Unicode 转义不完整`、`JSON 解析错误：字符串未闭合` |
| 数组或对象分隔符错误 | `JSON 解析错误：数组中期望 ',' 或 ']'`、`JSON 解析错误：对象中期望 ':'`、`JSON 解析错误：对象中期望 ',' 或 '}'` |
| 输入尾部多余字符 | `JSON 解析错误：输入中存在多余的字符` |

> ⚠️ `\uXXXX` 按单个码点编码 UTF-8：小于 `0x80` 输出 1 字节，小于 `0x800` 输出 2 字节，其余输出 3 字节。实现没有代理对合并逻辑，超出 BMP 的码点会被截断到 3 字节编码。

### 5.2 序列化细节

| 场景 | 输出 |
|---|---|
| number 为 `NaN` / `Inf` | `null` |
| number 为整数值（`abs < 1e15`） | 无小数点，如 `3` |
| number 其他 | `std::ostringstream` 默认精度 |
| 对象键顺序 | `unordered_map` 迭代顺序，不保证与解析输入一致 |
| 控制字符 | `\u00xx` 形式 |

> ⚠️ 对象用 `std::unordered_map` 存储，`serialize` 的键顺序不稳定。要求保序请用 [yaml_value.md](../yaml/yaml_value.md) 的映射或自行维护顺序。

## 6. 完整示例

```cpp
#include <parser/json/json_value.h>
#include <iostream>

int main() {
    // ① 解析
    auto v = parser::json::json_value::parse(
        R"({"name":"my_lib","count":2,"tags":["a","b"]})");

    // ② 取值
    std::cout << v["name"].as_string() << "\n";
    std::cout << v["count"].as_int() << "\n";
    std::cout << v["tags"].size() << "\n";

    // ③ 构造与序列化
    parser::json::json_value obj;
    obj["ok"] = parser::json::json_value(true);
    std::cout << obj.serialize() << "\n";
}
```

预期输出：

```text
my_lib
2
2
{"ok":true}
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`parse` 为什么不返回错误码？** 该接口用异常报告解析失败，头文件注释的“失败返回 nullptr”与实现不一致，以实现为准。需要错误码风格的入口见 [yaml_parser.md §4.1](../yaml/yaml_parser.md#41-parse) 与 [onnx_parser.md §4.1](../onnx/onnx_parser.md#41-parse_from_buffer)。

**`as_int` 会检查溢出吗？** 不会。它只是 `static_cast<int>(as_number())`，超出 int 范围的值是未定义的窄化结果，调用方自行检查范围。

**非 const 的 `operator[]` 会破坏数据吗？** 会。对非 object 的值取键会把原值整体替换为 object，对非 array 的值取下标会替换为 array。只读场景务必使用 const 对象。

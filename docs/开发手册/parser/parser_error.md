# parser_error 模块手册

> 模块文件：include/parser/parser_error.hpp（header-only，无对应 .cpp）
> 职责：定义 parser 分支统一错误枚举、错误描述与结果包装类型。
> 交叉链接：[README.md](README.md)；下游模块见 [yaml_parser.md](yaml/yaml_parser.md)、[html_parser.md](html/html_parser.md)、[onnx_parser.md](onnx/onnx_parser.md)。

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
| 负责 | parser 分支的错误枚举、错误文字、`dswy::error_code` 映射、`parser_result<T>` 返回值包装 |
| 不负责 | 具体格式的解析逻辑；日志输出；异常类型的定义 |

设计要点：

- 解析类 API 以 `parser_result<T>` 返回失败，不以异常报告解析错误。取值接口（如 `as_number()`）仍可抛异常，见 [json_value.md §5](json/json_value.md#5-行为详解)。
- `parser::error` 与项目级 `dswy::error_code` 分离，跨模块传播时经 `to_dswy_error` 转换（旧名 `to_mylib_error` 内联转发）。
- 头文件自带实现（`error_message`、`to_dswy_error`、`parser_result` 全部 inline 或模板），任何编译单元包含即可用。

## 2. 引入方式与依赖

```cpp
#include <parser/parser_error.hpp>
```

头文件内部引入：

```text
parser_error.hpp
├── #include <string>                → 标准库
├── #include <optional>              → 标准库
├── #include <utility>               → 标准库
└── #include "../dswy/result.hpp"    → include/dswy/result.hpp（dswy::error_code、dswy::result；旧路径 include/mylib/result.hpp 为兼容转发头）
```

| 依赖 | 用途 |
|---|---|
| `include/dswy/result.hpp` | `dswy::error_code` 枚举（映射目标）、`dswy::result` 类型 |

## 3. 类型定义

### 3.1 `enum class error`

| 枚举值 | 底层值 | 含义 | 典型触发场景 |
|---|---|---|---|
| `success` | 0 | 成功 | `parser_result` 成功状态 |
| `syntax_error` | 1 | 语法错误 | YAML 缩进非法、HTML 非宽容模式下标签不匹配 |
| `unexpected_token` | 2 | 意外的标记 | 预留，当前实现未使用 |
| `unexpected_eof` | 3 | 意外的文件结束 | 预留，当前实现未使用 |
| `invalid_argument` | 4 | 无效参数 | ONNX 空缓冲区 |
| `io_error` | 5 | IO错误 | 文件打不开、读写失败、路径不是合法 UTF-8 |
| `not_found` | 6 | 未找到 | 模型 JSON 文件不存在 |
| `type_mismatch` | 7 | 类型不匹配 | 预留，当前实现未使用 |
| `unsupported_operation` | 8 | 不支持的操作 | 预留，当前实现未使用 |
| `parse_error` | 9 | 解析错误 | ONNX wire-format 非法、缺 GraphProto、nlohmann JSON 解析失败 |
| `internal_error` | 10 | 内部错误 | 映射兜底 |

### 3.2 `dswy::error_code` 映射

| `parser::error` | `dswy::error_code` |
|---|---|
| `success` | `success` |
| `syntax_error`、`unexpected_token`、`unexpected_eof`、`parse_error` | `parse_error` |
| `invalid_argument` | `invalid_argument` |
| `io_error` | `io_error` |
| `not_found` | `not_found` |
| `type_mismatch` | `invalid_argument` |
| `unsupported_operation` | `unsupported` |
| `internal_error` 及其他 | `internal_error` |

### 3.3 `template<typename T> class parser_result`

| 成员 | 类型 | 说明 |
|---|---|---|
| `error_` | `::parser::error` | 状态码，默认 `success` |
| `value_` | `std::optional<T>` | 成功时持有的值 |
| `message_` | `std::string` | 失败时的附加描述，可为空 |

## 4. API 参考

### 4.1 `error_message`

```cpp
inline std::string error_message(error e);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `e` | `error` | 错误枚举值 |

返回中文描述字符串；未列入 switch 的值返回 `"未知错误"`。

处理流程（与实现一致）：

1. 按枚举值逐项匹配，返回固定中文串。
2. 落入 `default` 分支返回 `"未知错误"`。

### 4.2 `to_dswy_error`

```cpp
inline dswy::error_code to_dswy_error(error e) noexcept;
inline dswy::error_code to_mylib_error(error e) noexcept;  // 旧名内联转发
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `e` | `error` | 错误枚举值 |

返回值映射见 [§3.2](#32-dswyerror_code-映射)。函数不抛异常。旧名 `to_mylib_error` 保留为同签名内联转发。

### 4.3 `parser_result` 静态构造

```cpp
static parser_result success(T value);
static parser_result failure(error err, std::string msg = "");
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `value` | `T` | 成功值，按值传入后移动存储 |
| `err` | `error` | 失败错误码，调用方应传非 `success` 值 |
| `msg` | `std::string` | 附加描述，默认空字符串 |

处理流程（与实现一致）：

1. `success`：默认构造（状态 `success`），把 `value` 移入 `value_`。
2. `failure`：默认构造后覆盖 `error_` 与 `message_`，`value_` 保持空。

### 4.4 状态查询

```cpp
bool ok() const noexcept;
bool is_success() const noexcept;
explicit operator bool() const noexcept;
```

三个接口等价，均判断 `error_ == error::success`。`operator bool` 为显式转换。

### 4.5 取值

```cpp
const T& value() const&;
T& value() &;
T&& value() &&;
const T& value_or(const T& default_val) const&;
```

| 接口 | 成功时 | 失败或值为空时 |
|---|---|---|
| `value()` | 返回持有的值 | `std::optional::value()` 抛 `std::bad_optional_access` |
| `value_or(d)` | 返回持有的值 | 返回 `d` |

### 4.6 错误信息

```cpp
error error() const noexcept;
const std::string& message() const noexcept;
std::string error_string() const;
```

| 接口 | 返回 |
|---|---|
| `error()` | 状态码 |
| `message()` | 构造时传入的附加描述，可为空 |
| `error_string()` | 成功返回 `"OK"`；`message_` 非空返回 `message_`；否则返回 `error_message(error_)` |

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 默认构造 | `ok()` 为 true，但 `value_` 为空，调用 `value()` 抛 `std::bad_optional_access` |
| `failure` 后调用 `value()` | 抛 `std::bad_optional_access` |
| `failure` 传入 `error::success` | `ok()` 变为 true，实现不校验错误码取值 |
| `message()` 在成功状态 | 返回空字符串 |
| 成员函数 `error()` 与类型名 `error` 同名 | 源码用编译器诊断抑制（MSVC `4068`、GCC `-Wchanges-meaning`）屏蔽名字查找告警 |

> ⚠️ 默认构造的 `parser_result<T>` 状态是成功但没有值。判断取值前先调用 `value_or`，或只对 `success(...)` 构造的结果调用 `value()`。

```cpp
parser::parser_result<int> r;      // ok() == true
int v = r.value_or(0);             // 0，安全
// int v = r.value();              // 抛 std::bad_optional_access
```

并发与内存：`parser_result<T>` 是普通值类型，无内部同步；`value()` 返回引用，生命周期随对象。

## 6. 完整示例

```cpp
#include <parser/parser_error.hpp>
#include <iostream>

parser::parser_result<int> parse_positive(int raw) {
    if (raw <= 0) {
        return parser::parser_result<int>::failure(
            parser::error::invalid_argument, "数值必须为正");
    }
    return parser::parser_result<int>::success(raw);
}

int main() {
    auto bad = parse_positive(-1);
    if (!bad) {
        std::cout << bad.error_string() << "\n";                    // ① 失败描述
        std::cout << parser::error_message(bad.error()) << "\n";     // ② 枚举描述
    }

    auto good = parse_positive(7);
    std::cout << good.value() << "\n";                              // ③ 成功取值
}
```

预期输出：

```text
数值必须为正
无效参数
7
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**为什么 `error_string()` 返回的不是枚举描述？** `error_string()` 优先返回构造时传入的 `message_`，只有描述为空才回落到 `error_message(error_)`。要拿固定枚举文字，直接调用 `error_message(r.error())`。

**`type_mismatch` 为什么映射到 `invalid_argument`？** 实现把类型不匹配视为调用方传参不当，映射表见 [§3.2](#32-dswyerror_code-映射)。跨模块比较错误码时用 `dswy::error_code`，不要假设一一对应。

**能把 `parser_result<void>` 当返回类型吗？** 不行。`success(T value)` 要求 `T` 可构造、可移动入 `std::optional<T>`，`void` 不满足。无返回值的 API 见 [model_json_parser.md §4.1](json/model_json_parser.md#41-save)，它使用 `dswy::result<void>`。

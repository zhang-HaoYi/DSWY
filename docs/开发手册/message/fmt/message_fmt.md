# message_fmt 模块手册

> 模块文件：`include/message/fmt/message_fmt.h`（声明 + 模板实现；`register_placeholder`/`get_placeholders`/`replace_placeholders` 三个非模板函数的实现在 `src/message/format_engine.cpp`，见 [format_engine.md](../format_engine.md)）
> 职责：两阶段格式化引擎——阶段 1 内置/自定义占位符（`{NAME}`）替换，阶段 2 `{}`/`{:spec}` 位置参数格式化。
> 相关：[README.md](../README.md) · [format_engine.md](../format_engine.md)（占位符实现）· [api/message_api.md](../api/message_api.md)（print 模板入口）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：纯字符串格式化，不输出、不落盘；`print` 系列只调用 `format_with_placeholders`。
- 设计要点：
  1. 阶段 1 先跑（`{EXE_PATH}` 等全局替换），阶段 2 再消费 `{}` 参数，两阶段互不干扰。
  2. 参数→字符串：`to_string_single` 覆盖 `string/string_view/const char*/char*/bool/char`/算术类型/任意 `operator<<` 类型。
  3. 安全降级：占位符与参数数量不匹配不崩溃，尾部追加 `[MES::fmt::error]`/`[MES::fmt::warning]` 提示。

## 2. 引入方式与依赖

```cpp
#include "message/fmt/message_fmt.h"
```

内部引入：`<string>/<sstream>/<map>/<functional>/<type_traits>/<string_view>/<iomanip>/<cctype>`。无平台头；三个非模板函数链接 `message` 库（`format_engine.cpp`）。

## 3. 类型定义

| 类型 | 定义 |
|---|---|
| `using PlaceholderResolver = std::function<std::string()>` | 占位符解析函数 |
| `enum class FormatAlign { Default, Left, Right, Center }` | 对齐方式 |
| `struct FormatSpec` | `align`（默认 Default）、`width`（0）、`precision`（-1=未指定）、`type`（`\0`） |

## 4. API 参考

### 4.1 占位符管理（非模板，实现见 [format_engine.md](../format_engine.md)）

```cpp
void register_placeholder(const std::string& name, PlaceholderResolver resolver);
const std::map<std::string, PlaceholderResolver>& get_placeholders();
std::string replace_placeholders(const std::string& input);
```

内置占位符：`{EXE_PATH}` `{SYSTEM_TYPE}` `{DATE}` `{TIME}` `{TIMESTAMP}` `{PID}` `{TID}`（表见 [format_engine.md §3.4](../format_engine.md)）。

### 4.2 值转换

```cpp
template<typename T> std::string to_string_single(const T& value);
```

| 类型类别 | 输出 |
|---|---|
| `std::string` / `std::string_view` / `const char*` / `char*` | 原文 |
| `bool` | `"true"` / `"false"` |
| `char` | 单字符 |
| 其他算术类型 | `std::to_string`（浮点默认 6 位有效） |
| 其他类型 | `std::ostringstream << value` |

### 4.3 格式说明符

```cpp
inline FormatSpec parse_format_spec(const std::string& spec);
template<typename T> std::string format_single(const T& value, const std::string& spec);
```

语法（Python 说明符子集）：`[[align]]width[.precision][type]`，align：`<` 左、`>` 右、`^` 居中。

| 特性 | 行为 |
|---|---|
| 浮点 `.precision` | `std::fixed + setprecision`（如 `"{:.2f}"` → `3.14`） |
| 整数 `.precision` | 也走 `setprecision`（`ostringstream`） |
| `width` | 空格填充到指定宽度 |
| 对齐缺省 | **数字右对齐、其他类型左对齐** |
| `type` 字段 | 解析但不参与格式化（`f`/`x` 等不改变输出进制/格式） |

### 4.4 格式化

```cpp
inline std::string format(const std::string& fmt_str);                       // 无参基线
template<typename T, typename... Args>
std::string format(const std::string& fmt_str, const T& first, const Args&... rest);
template<typename... Args>
std::string format_with_placeholders(const std::string& fmt_str, const Args&... args);
```

`format` 变参流程（与实现一致）：
1. 找最早的 `{:`（带说明符）与 `{}`（裸），取位置更前者。
2. `{:`：找配对 `}`，缺 `}` 返回原串 + `[MES::fmt::error] 格式错误: 缺少 '}'`；否则取 spec 走 `format_single`，递归处理剩余参数。
3. `{}`：`to_string_single` 替换，递归。
4. 无占位符仍有参数：尾部追加 `[MES::fmt::warning] 多余的参数被忽略`。
5. 无参基线：串里仍含 `{}`/`{:` 时追加 `[MES::fmt::error] 格式字符串中占位符数量多于参数数量`，否则原样返回。

`format_with_placeholders` = `replace_placeholders`（阶段 1）→ `format`（阶段 2）。

## 5. 行为详解

| 事项 | 事实 |
|---|---|
| 未识别 `{NAME}` | 阶段 1 原样保留（不会被阶段 2 当 `{}` 处理，因为不是空花括号） |
| `{}` 与 `{:spec}` 混排 | 按出现顺序消费参数，谁先出现谁先用 |
| 嵌套花括号 | 不支持；`{:>` 这类无闭合直接走"缺少 '}'"降级 |
| 对齐宽度计算 | 按 `result.size()` 字节数补空格（UTF-8 中文按字节计宽） |
| 异常 | 全链路不抛异常（除用户自定义类型的 `operator<<` 自己抛） |

## 6. 完整示例

```cpp
#include "message/fmt/message_fmt.h"
#include <iostream>

int main() {
    // ① 两阶段：内置占位符 + {}
    std::cout << MES::fmt::format_with_placeholders("{DATE} value={}", 42) << "\n";
    // ② 格式说明符：宽度/对齐/精度
    std::cout << MES::fmt::format("{:<6}|{:>6}|{:.3f}", "L", "R", 3.14159) << "\n";
    // ③ 安全降级
    std::cout << MES::fmt::format("{} {}", 1) << "\n";
}
```

预期输出（日期随环境变化）：

```text
2026-12-24 value=42
L     |     R|3.142
1 {} [MES::fmt::error] 格式字符串中占位符数量多于参数数量
```

## 7. 常见问题

**为什么 `{:.2f}` 对整数不起作用？**
结论：`type` 字段（`f` 等）只解析不使用；浮点精度只对 `std::is_floating_point` 类型走 `std::fixed + setprecision`，整数分支用 `setprecision`（有效数字语义，不是小数位）。正确写法：需要固定小数位就传 `float/double`。

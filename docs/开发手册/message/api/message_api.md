# message_api 模块手册

> 模块文件：`include/message/api/message_api.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：对外 API 层——`print` 多参模板重载（`{}` + 内置占位符）与 `LOG_*` 便捷宏。
> 相关：[README.md](../README.md) · [fmt/message_fmt.md](../fmt/message_fmt.md)（格式化引擎）· [print.md](../print.md)（底层 `::print`）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [API 参考](#3-api-参考)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：只做"格式化 + 转发"：两阶段格式化（内置占位符 → `{}` 参数）后调用全局 `::print`；控制台/落盘行为以 [print.md](../print.md) 为准。
- 设计要点：
  1. 模板重载用 SFINAE `sizeof...(Args) > 0`，保证单串调用仍命中 `::print(type, std::string, bool)` 基础重载，不产生歧义。
  2. `LOG_*` 宏可被外部预先定义（均有 `#ifndef` 保护）覆盖。

## 2. 引入方式与依赖

```cpp
#include "message/api/message_api.h"
```

内部引入：`../fmt/message_fmt.h`、`../print.hpp`。header-only。

## 3. API 参考

### 3.1 `print` 模板重载（全局命名空间）

```cpp
template<typename... Args, typename = std::enable_if_t<(sizeof...(Args) > 0)>>
unsigned int print(MES::print_type type, const std::string& fmt_str, const Args&... args);

template<typename... Args, typename = std::enable_if_t<(sizeof...(Args) > 0)>>
unsigned int print(MES::print_type type, const char* fmt_str, const Args&... args);
```

| 参数 | 说明 |
|---|---|
| `type` | `MES::_inf / _log / _war / _err` |
| `fmt_str` | 含 `{}`、`{:spec}` 或 `{NAME}` 内置占位符的格式串 |
| `args` | 逐个替换 `{}` 的参数（任意可流式输出类型） |

返回：输出行号（转发 `::print` 的返回值）。

处理流程（与实现一致）：
1. `MES::fmt::format_with_placeholders(fmt_str, args...)`：先内置占位符，再 `{}`/`{:spec}`。
2. `::print(type, result, false)` 输出并按 [print.md §5.1](../print.md) 落盘。

### 3.2 便捷宏

| 宏 | 展开 | 级别 |
|---|---|---|
| `LOG_INFO(...)` | `::print(MES::_inf, __VA_ARGS__)` | 信息 |
| `LOG_LOG(...)` | `::print(MES::_log, __VA_ARGS__)` | 调试（控制台显示需 `set_log_enable(true)`） |
| `LOG_WARN(...)` | `::print(MES::_war, __VA_ARGS__)` | 警告 |
| `LOG_ERROR(...)` | `::print(MES::_err, __VA_ARGS__)` | 错误 |

宏可传"单串"或"格式串 + 参数"（`__VA_ARGS__` 直通对应 `print` 重载）。

## 4. 行为详解

| 事项 | 事实 |
|---|---|
| 占位符顺序 | `{}` 按出现顺序消费参数；参数多于占位符时尾部追加 `[MES::fmt::warning] 多余的参数被忽略`，占位符多于参数追加 `[MES::fmt::error] 格式字符串中占位符数量多于参数数量`（见 [fmt/message_fmt.md §5](../fmt/message_fmt.md)） |
| 宏卫生 | 四个宏都有 `#ifndef` 保护，用户可自定义覆盖 |
| 头注释笔误 | ⚠️ 文件头注释示例的 `MES::_dbg` 不是合法枚举值（合法值只有 `_inf/_log/_war/_err`），以 [README.md §4.2](../README.md) 为准 |
| 与 `print.hpp` 的关系 | `print.hpp` 尾部已引入本头，引 `print.hpp` 即可用宏 |

## 5. 完整示例

```cpp
#include "message/message.h"   // 连带 api 层

int main() {
    LOG_INFO("版本: {TIMESTAMP}, PID: {PID}");     // ① 内置占位符
    LOG_INFO("计算和: a+b={}", 10 + 20);            // ② {} 参数
    print(MES::_war, "{:>8}|", "right");            // ③ 格式说明符（右对齐宽 8）
    LOG_LOG("调试信息 x={}", 3.14);                 // ④ 需 set_log_enable(true) 才显示
}
```

预期输出（时间/PID 随环境变化）：

```text
[140234567890] |INF| 版本: 2026-12-24 10:00:00, PID: 12345
[140234567890] |INF| 计算和: a+b=30
[140234567890] |WAR|    right|
```

## 6. 常见问题

**`LOG_LOG` 什么都不打印？**
结论：`_log` 级别的控制台输出由 `MES::set_log_enable(true)` 门控（默认关），但它总是写日志文件。依据见 [print.md §5.1](../print.md) 落盘矩阵。

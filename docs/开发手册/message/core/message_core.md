# message_core 模块手册

> 模块文件：`include/message/core/message_core.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：core 层聚合头，一行引入 ANSI 转义、控制台管理、日志归档配置与打印/日志基础设施。
> 相关：[README.md](../README.md) · [message.md](../message.md)（上游转发）· [ansi.md](../ansi.md) · [console.md](../console.md) · [log_archive_config.md](../log_archive_config.md) · [print.md](../print.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [暴露的符号](#3-暴露的符号)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：零自有符号的聚合头；"只需要核心功能、不需要 `{}` 格式化"的场景引它即可（注意 `print.hpp` 自身已连带 `fmt`，见 §4）。
- 设计要点：按依赖顺序引入 `../ansi.hpp` → `../console.hpp` → `../log_archive_config.hpp` → `../print.hpp`。

## 2. 引入方式与依赖

```cpp
#include "message/core/message_core.h"
```

内部引入树：

```text
core/message_core.h
├── ../ansi.hpp               → include/message/ansi.hpp
├── ../console.hpp            → include/message/console.hpp
├── ../log_archive_config.hpp → include/message/log_archive_config.hpp
└── ../print.hpp              → include/message/print.hpp
```

## 3. 暴露的符号

| 来源 | 代表符号 | 详见 |
|---|---|---|
| `ansi.hpp` | `ansi::red`、`ansi::color_256()` | [ansi.md](../ansi.md) |
| `console.hpp` | `MES::console_manager`、`MES::get_console()` | [console.md](../console.md) |
| `log_archive_config.hpp` | `MES::log_archive_config`、`archive_trigger` | [log_archive_config.md](../log_archive_config.md) |
| `print.hpp` | `MES::print_type`、`::print`、`::input`、`MES::LogFileManager` | [print.md](../print.md) |

## 4. 行为详解

| 问题 | 答案 |
|---|---|
| 与 `message.h` 的差异 | `message.h` 额外含 `fmt/message_fmt.h` 与 `api/message_api.h`（`LOG_*` 宏、print 模板）；但 `print.hpp` 尾部也引入 `api/message_api.h`，实际符号集几乎相同 |
| 是否含 node 通信 | 否 |

## 5. 完整示例

```cpp
#include "message/core/message_core.h"

int main() {
    print(MES::_inf, "core 层可用");          // ① 基础打印
    MES::init_log_manager();                  // ② 日志落盘
    auto& con = MES::get_console();           // ③ 控制台
    con.set_color(ansi::green);
    std::cout << "green\n";
    con.set_color(ansi::reset);
}
```

## 6. 常见问题

**只想用日志不想引格式化引擎怎么办？**
结论：`print.hpp` 在头文件里已 `#include "fmt/message_fmt.h"` 并连带 `api/message_api.h`，无法再拆；直接引本聚合头即可，编译开销差别可忽略。

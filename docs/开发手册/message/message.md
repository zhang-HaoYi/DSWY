# message 模块手册

> 模块文件：`include/message/message.h`（声明 + 全部实现内联在头文件中，无对应 `.cpp`）
> 职责：兼容转发头，作为消息模块统一入口，一行 `#include` 引入 core / fmt / api 三层全部符号。
> 相关：[README.md](./README.md) · [core/message_core.md](./core/message_core.md) · [fmt/message_fmt.md](./fmt/message_fmt.md) · [api/message_api.md](./api/message_api.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [暴露的符号](#3-暴露的符号)
4. [行为详解](#4-行为详解)
5. [完整示例](#5-完整示例)
6. [常见问题](#6-常见问题)

## 1. 模块定位

- 职责边界：本头**零自有符号**，只做转发；旧代码 `#include "message/message.h"` 保持原有符号全部可见。
- 设计要点：
  1. 转发三个子层头：`core/message_core.h`、`fmt/message_fmt.h`、`api/message_api.h`。
  2. 不引入 `node/` 通信子系统（那是 `node/network_module.h` 的职责）。

## 2. 引入方式与依赖

```cpp
#include "message/message.h"
```

内部引入树：

```text
message.h
├── core/message_core.h → ../ansi.hpp + ../console.hpp + ../log_archive_config.hpp + ../print.hpp
├── fmt/message_fmt.h   → MES::fmt 格式化引擎
└── api/message_api.h   → print 模板重载 + LOG_* 宏（内部又含 ../fmt/message_fmt.h 与 ../print.hpp）
```

## 3. 暴露的符号

| 来源层 | 代表符号 | 详见 |
|---|---|---|
| core | `ansi::*`、`MES::console_manager`、`MES::print_type`、`MES::LogFileManager`、`::print`、`::input` | [core/message_core.md](./core/message_core.md) |
| fmt | `MES::fmt::format`、`MES::fmt::format_with_placeholders`、`MES::fmt::register_placeholder` | [fmt/message_fmt.md](./fmt/message_fmt.md) |
| api | `print` 多参模板重载、`LOG_INFO`/`LOG_LOG`/`LOG_WARN`/`LOG_ERROR` | [api/message_api.md](./api/message_api.md) |

## 4. 行为详解

| 问题 | 答案 |
|---|---|
| 与单独引 `print.hpp` 的差异 | 无：`print.hpp` 尾部已 `#include "api/message_api.h"`，二者最终符号集一致 |
| 是否引入节点通信 | 否；`message::node` 需另引 `message/node/network_module.h` |
| 是否有编译单元 | 否（header-only 转发头），不参与 `src/message/CMakeLists.txt` 的 SOURCES |

## 5. 完整示例

```cpp
#include "message/message.h"   // ① 统一入口

int main() {
    // ② fmt 层：{} 格式化
    std::string s = MES::fmt::format("a={} b={:.2f}", 1, 3.14159);
    // ③ api 层：宏 + 模板 print
    LOG_INFO("{}", s);
    LOG_INFO("exe={EXE_PATH}");
}
```

预期输出（线程 ID 随环境变化）：

```text
[140234567890] |INF| a=1 b=3.14
[140234567890] |INF| exe=<可执行文件所在目录>
```

## 6. 常见问题

**为什么旧代码只需改 include 路径就能编过？**
结论：本头是"兼容转发头"，把原有散落在 `print.hpp` 的符号全部重新暴露，注释明确"旧代码可安全使用 `#include "message/message.h"`，所有原有符号保持可见"。

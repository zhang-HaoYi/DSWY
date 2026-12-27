# message 分支开发手册

> 适用范围：`My_lib/include/message/` 与 `My_lib/src/message/`
> 模块总数：32 个模块（输出/日志/格式化 9 个 + 节点通信 23 个），一句话分工——上半区提供控制台输出、格式化与日志归档，下半区（`node/`、`core/`）提供仿 ROS 的进程内/跨进程消息通信。
> 手册拆分方案：一个源模块一本手册，与源码目录树同构；总览见[文件清单与归属](#2-文件清单与归属)，逐本入口见[模块分工速查](#6-模块分工速查)。

## 目录

1. [这个分支是什么](#1-这个分支是什么)
2. [文件清单与归属](#2-文件清单与归属)
3. [文件引入方式](#3-文件引入方式)
4. [公共约定](#4-公共约定)
5. [最小开始](#5-最小开始)
6. [模块分工速查](#6-模块分工速查)
7. [依赖与平台](#7-依赖与平台)
8. [手册使用建议](#8-手册使用建议)
9. [条件变量与构建迁移](#9-条件变量与构建迁移)

## 1. 这个分支是什么

message 分支承担两件事：

1. **消息输出**：多级别控制台打印（`print` 系列）、`{}`/内置占位符格式化、异步日志文件落盘与归档、进度条、TensorBoard 风格指标日志、桌面通知。
2. **节点通信**（仿 ROS）：同进程订阅式收发（共享路由）、进程内异步队列、跨进程 HTTP 扇出、Master 注册中心、UDP 组播二进制载荷（分片/重组）、RPC 服务、类型化双轨载荷（JSON / 二进制）。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 命名空间 | 输出侧在 `MES`（格式化在 `MES::fmt`，ANSI 常量在 `ansi`）；通信侧规范名为 `MES::core` / `MES::node`（STANDARDS §1.4；旧写法 `message::core` / `message::node` 由 `include/message/message_compat.h` 以 using-directive 再导出，仍可编译）；`print` / `print_at` / `input` 在全局命名空间 |
| 导出宏 | 对外类与函数用 `DSWY_API` 标注（定义于 `include/config.hpp`，本分支外部头） |
| topic / 服务名归一化 | `MES::node::normalize_name()` 去掉全部前导 `/`；`"a/b"` 与 `"/a/b"` 等价（见 [node/message_base.md §3](./node/message_base.md)） |
| 通配符 | topic 通配只在订阅 pattern 显式包含时生效：`+` 匹配单级，`*` 匹配多级（见 [core/message_tree.md §5](./core/message_tree.md)） |
| 错误口径 | 失败默认返回空字符串 / `0` / `false` / `std::nullopt`，不抛异常；**唯一例外** `message_base::deserialize*` 用 `nlohmann::json::parse`，非法 JSON 会抛异常，调用方必须自行捕获 |
| 线程安全 | `console_manager`、`message_queue`、`message_tree`、`fragment_stats`、`LogFileManager` 内部加锁；回调一律在锁外执行 |

## 2. 文件清单与归属

### 2.1 对外头文件

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| `include/message/ansi.hpp` | [ansi.md](./ansi.md) | ANSI 转义码常量、16/256/RGB 颜色、光标控制（header-only） |
| `include/message/console.hpp` | [console.md](./console.md) | `console_manager` 单例：UTF-8、TTY 检测、颜色/光标控制 |
| `include/message/log_archive_config.hpp` | [log_archive_config.md](./log_archive_config.md) | 日志归档配置结构与预设（header-only） |
| `include/message/message.h` | [message.md](./message.md) | 兼容转发头，一行引入 core/fmt/api 三层（header-only） |
| `include/message/message_compat.h` | — | 命名空间兼容再导出头：`message::node` / `message::core` 以 using-directive 再导出 `MES::node` / `MES::core`（header-only） |
| `include/message/notification.hpp` | [notification.md](./notification.md) | 跨平台桌面通知 |
| `include/message/print.hpp` | [print.md](./print.md) | `print`/`print_at`/`input`、`print_type`、`LogFileManager`、输出回调 |
| `include/message/progress_bar.hpp` | [progress_bar.md](./progress_bar.md) | 进度条组件（ETA/速度，header-only） |
| `include/message/tensorboard_logger.hpp` | [tensorboard_logger.md](./tensorboard_logger.md) | TensorBoard 兼容事件文件日志（header-only） |
| `include/message/api/message_api.h` | [api/message_api.md](./api/message_api.md) | `print` 模板重载与 `LOG_*` 宏（header-only） |
| `include/message/core/message_bus.h` | [core/message_bus.md](./core/message_bus.md) | 进程内消息总线（tree 路由 + queue 缓冲） |
| `include/message/core/message_core.h` | [core/message_core.md](./core/message_core.md) | core 层聚合头（header-only） |
| `include/message/core/message_queue.h` | [core/message_queue.md](./core/message_queue.md) | 异步缓冲队列模板（header-only） |
| `include/message/core/message_tree.h` | [core/message_tree.md](./core/message_tree.md) | 层级 topic 路由 Trie（通配符匹配） |
| `include/message/fmt/message_fmt.h` | [fmt/message_fmt.md](./fmt/message_fmt.md) | `{}` 格式化引擎与内置占位符注册（声明；实现见 `src/message/format_engine.cpp`，另成 [format_engine.md](./format_engine.md)） |
| `include/message/node/message_base.h` | [node/message_base.md](./node/message_base.md) | 消息 JSON 封装与序列化（header-only） |
| `include/message/node/network_module.h` | [node/network_module.md](./node/network_module.md) | `MES::node` 统一入口聚合头（header-only） |
| `include/message/node/transport.h` | [node/transport.md](./node/transport.md) | 传输层抽象接口（header-only） |
| `include/message/node/intra_process_transport.h` | [node/intra_process_transport.md](./node/intra_process_transport.md) | 同进程同步传输（实现文件为 `src/message/node/transport.cpp`） |
| `include/message/node/intra_router.h` | [node/intra_router.md](./node/intra_router.md) | 进程级共享路由单例（header-only） |
| `include/message/node/queue_transport.h` | [node/queue_transport.md](./node/queue_transport.md) | 进程内异步队列传输 |
| `include/message/node/publisher.h` | [node/publisher.md](./node/publisher.md) | JSON 发布者模板（header-only） |
| `include/message/node/subscriber.h` | [node/subscriber.md](./node/subscriber.md) | JSON 订阅者模板（header-only） |
| `include/message/node/service_server.h` | [node/service_server.md](./node/service_server.md) | RPC 服务端模板（header-only） |
| `include/message/node/service_client.h` | [node/service_client.md](./node/service_client.md) | RPC 客户端模板（header-only） |
| `include/message/node/typed_payload.h` | [node/typed_payload.md](./node/typed_payload.md) | 双轨载荷 traits 与字节读写器（header-only） |
| `include/message/node/typed_endpoint.h` | [node/typed_endpoint.md](./node/typed_endpoint.md) | 类型化发布/订阅双轨端点（header-only） |
| `include/message/node/fragment_codec.h` | [node/fragment_codec.md](./node/fragment_codec.md) | 分片/重组编解码与统计 |
| `include/message/node/http_transport.h` | [node/http_transport.md](./node/http_transport.md) | 跨进程 HTTP 传输（需 `DSWY_NODE_ENABLED`） |
| `include/message/node/udp_mcast_transport.h` | [node/udp_mcast_transport.md](./node/udp_mcast_transport.md) | UDP 组播载荷传输（需 `DSWY_NODE_ENABLED`） |
| `include/message/node/node_handle.h` | [node/node_handle.md](./node/node_handle.md) | ROS 风格节点句柄核心入口 |
| `include/message/node/node_master.h` | [node/node_master.md](./node/node_master.md) | Master 注册中心（需 `DSWY_NODE_ENABLED`） |

### 2.2 实现与构建

| 相对路径 | 归属模块 | 说明 |
|---|---|---|
| `src/message/console.cpp` | [console.md](./console.md) | `console_manager` 实现 |
| `src/message/format_engine.cpp` | [format_engine.md](./format_engine.md) | 内置占位符注册与替换实现（纯实现文件，声明在 `fmt/message_fmt.h`） |
| `src/message/notification.cpp` | [notification.md](./notification.md) | 三平台通知后端 |
| `src/message/print.cpp` | [print.md](./print.md) | print/input/LogFileManager 实现 |
| `src/message/core/message_bus.cpp` | [core/message_bus.md](./core/message_bus.md) | 总线实现 |
| `src/message/core/message_tree.cpp` | [core/message_tree.md](./core/message_tree.md) | Trie 路由实现 |
| `src/message/node/transport.cpp` | [node/intra_process_transport.md](./node/intra_process_transport.md) | ⚠️ 文件名与内容错位：本文件实现的是 `intra_process_transport`，不是抽象接口 `transport` |
| `src/message/node/queue_transport.cpp` | [node/queue_transport.md](./node/queue_transport.md) | 队列传输实现 |
| `src/message/node/fragment_codec.cpp` | [node/fragment_codec.md](./node/fragment_codec.md) | 分片/重组实现 |
| `src/message/node/http_transport.cpp` | [node/http_transport.md](./node/http_transport.md) | HTTP 传输实现（`#ifdef DSWY_NODE_ENABLED`） |
| `src/message/node/udp_mcast_transport.cpp` | [node/udp_mcast_transport.md](./node/udp_mcast_transport.md) | 组播载荷实现 |
| `src/message/node/node_handle.cpp` | [node/node_handle.md](./node/node_handle.md) | 节点句柄实现 |
| `src/message/node/node_master.cpp` | [node/node_master.md](./node/node_master.md) | Master 实现（`#ifdef DSWY_NODE_ENABLED`） |
| `src/message/CMakeLists.txt` | — | 三段结构（CMake 变量声明区 → 变量别名向后兼容区 → 正文要求合规区）；`dswy_add_library(NAME message …)` 生成 `dswy_message`（`mylib_message` 为别名区兼容 ALIAS），并 `add_subdirectory(node)` |
| `src/message/node/CMakeLists.txt` | — | 三段结构；`dswy_message_node` 静态库（`mylib_message_node` 为别名区兼容 ALIAS，公开定义 `DSWY_NODE_ENABLED`，可选 `DSWY_HAS_HTTPLIB`；链接 `dswy_message`/`dswy_network`/`nlohmann_json`，`httplib` 可选），声明区按 `nlohmann_json_FOUND`/`httplib_FOUND` 重设 `DSWY_NODE_ENABLED`/`DSWY_HAS_HTTPLIB`，别名区回写 `MYLIB_*` 别名 |
| `tests/message/CMakeLists.txt` | — | 三段结构；模块级聚合目标 `test_message` 覆盖本目录全部测试产物，基础单测目标为 `test_message_basic`，`test_robot_dual_rgb` 由 CTest 注册 |
| `include/message/README.md` | — | 源码内历史遗留说明文档，**不生成手册**；其中引用的“开发手册 07/08/09/10”编号为旧文档体系，与本手册无关，内容与实现冲突处以本手册为准 |

### 2.3 本手册文件

| 手册 | 内容 |
|---|---|
| [README.md](./README.md) | 分支总览（本文件） |
| [ansi.md](./ansi.md) | ANSI 转义码 |
| [console.md](./console.md) | 控制台管理 |
| [log_archive_config.md](./log_archive_config.md) | 日志归档配置 |
| [message.md](./message.md) | 兼容转发头 |
| [notification.md](./notification.md) | 桌面通知 |
| [print.md](./print.md) | 打印/输入/日志文件管理 |
| [progress_bar.md](./progress_bar.md) | 进度条 |
| [tensorboard_logger.md](./tensorboard_logger.md) | TensorBoard 日志 |
| [format_engine.md](./format_engine.md) | 内置占位符实现 |
| [api/message_api.md](./api/message_api.md) | print 模板重载与 LOG 宏 |
| [core/message_bus.md](./core/message_bus.md) | 进程内消息总线 |
| [core/message_core.md](./core/message_core.md) | core 聚合头 |
| [core/message_queue.md](./core/message_queue.md) | 异步缓冲队列 |
| [core/message_tree.md](./core/message_tree.md) | Trie 路由 |
| [fmt/message_fmt.md](./fmt/message_fmt.md) | 格式化引擎 |
| [node/message_base.md](./node/message_base.md) | 消息基类 |
| [node/network_module.md](./node/network_module.md) | node 聚合头 |
| [node/transport.md](./node/transport.md) | 传输抽象接口 |
| [node/intra_process_transport.md](./node/intra_process_transport.md) | 同进程传输 |
| [node/intra_router.md](./node/intra_router.md) | 进程级共享路由 |
| [node/queue_transport.md](./node/queue_transport.md) | 队列传输 |
| [node/publisher.md](./node/publisher.md) | 发布者 |
| [node/subscriber.md](./node/subscriber.md) | 订阅者 |
| [node/service_server.md](./node/service_server.md) | 服务端 |
| [node/service_client.md](./node/service_client.md) | 服务客户端 |
| [node/typed_payload.md](./node/typed_payload.md) | 类型化载荷 traits |
| [node/typed_endpoint.md](./node/typed_endpoint.md) | 类型化端点 |
| [node/fragment_codec.md](./node/fragment_codec.md) | 分片/重组 |
| [node/http_transport.md](./node/http_transport.md) | HTTP 传输 |
| [node/udp_mcast_transport.md](./node/udp_mcast_transport.md) | UDP 组播传输 |
| [node/node_handle.md](./node/node_handle.md) | 节点句柄 |
| [node/node_master.md](./node/node_master.md) | Master 注册中心 |

## 3. 文件引入方式

### 3.1 源码内部相对引入树

```text
message.h
├── #include "core/message_core.h" → include/message/core/message_core.h（核心层聚合）
│   ├── #include "../ansi.hpp"            → include/message/ansi.hpp（ANSI 常量）
│   ├── #include "../console.hpp"         → include/message/console.hpp（控制台）
│   ├── #include "../log_archive_config.hpp" → include/message/log_archive_config.hpp
│   └── #include "../print.hpp"           → include/message/print.hpp（print/日志）
├── #include "fmt/message_fmt.h"  → include/message/fmt/message_fmt.h（格式化引擎）
└── #include "api/message_api.h"  → include/message/api/message_api.h（模板重载/宏）

print.hpp
├── #include "console.hpp"        → include/message/console.hpp
├── #include "log_archive_config.hpp" → include/message/log_archive_config.hpp
├── #include "../config.hpp"      → include/config.hpp（DSWY_API，本分支外部头）
└── #include "fmt/message_fmt.h"  → include/message/fmt/message_fmt.h
    └──（实现）src/message/format_engine.cpp

node/network_module.h
├── #include <debug/debug_config.hpp> → 条件变量统合入口（声明 DSWY_*，兼容 MYLIB_*）
├── #include "message_base.h" / "transport.h" / "intra_process_transport.h"
├── #include "queue_transport.h" / "publisher.h" / "subscriber.h"
├── #include "service_server.h" / "service_client.h" / "node_handle.h"
└── #ifdef DSWY_NODE_ENABLED → "http_transport.h" / "node_master.h"

node/node_handle.h
├── #include <debug/debug_config.hpp> → 条件变量统合入口
├── #include "message_base.h" / "transport.h" / "publisher.h" / "subscriber.h"
├── #include "typed_payload.h" / "typed_endpoint.h"
├── #include "service_server.h" / "service_client.h"
└── #ifdef DSWY_NODE_ENABLED → "network/core/multicast_discovery.hpp"（网络模块，须在 windows.h 前引入）
```

### 3.2 用户侧引入

```cpp
// 输出/日志全功能（推荐入口）
#include "message/message.h"

// 或只引需要的层
#include "message/print.hpp"          // print / input / LogFileManager
#include "message/api/message_api.h"  // LOG_INFO 等宏

// 节点通信全功能
#include "message/node/network_module.h"
```

## 4. 公共约定

### 4.1 命名空间与函数归属

| 符号类别 | 位置 | 示例 |
|---|---|---|
| ANSI 常量/函数 | 全局 `ansi` | `ansi::red`、`ansi::color_256(196)` |
| 输出/日志/通知 | `MES` | `MES::print_type`、`MES::LogFileManager`、`MES::notification_manager` |
| 格式化引擎 | `MES::fmt` | `MES::fmt::format`、`MES::fmt::register_placeholder` |
| 打印/输入自由函数 | **全局**（非 `MES`） | `::print`、`::print_at`、`::input` |
| 通信核心 | `MES::core` | `MES::core::message_bus`、`message_queue` |
| 节点通信 | `MES::node` | `MES::node::node_handle`、`transport`（`payload_traits` 等由 `typed_payload.h` 的 `message::node` 定义再导出到 `MES::node`） |

### 4.2 print_type 枚举（定义：`include/message/print.hpp`）

| 取值 | 字符串映射（`get_type_string`） | 控制台前缀 | 默认落盘 |
|---|---|---|---|
| `_inf` | `"inf"` | `\|INF\|`（绿色） | 否（`set_log_enable(true)` 后是） |
| `_log` | `"log"` | `\|LOG\|`（黄色） | 是（且控制台输出需 `set_log_enable(true)`） |
| `_war` | `"war"` | `\|WAR\|`（黄色） | 同 `_inf` |
| `_err` | `"err"` | `\|ERR\|`（红色） | 同 `_inf` |

`MES::string_to_type(str)` 的映射：`"inf"/"log"/"war"/"err"` → 对应枚举，**其余任意字符串均返回 `_inf`**。

> ⚠️ `include/message/api/message_api.h` 的注释示例里出现 `MES::_dbg`，该枚举值不存在（实际只有上表 4 个值），示例以本表为准。

### 4.3 名称归一化与通配符

| 约定 | 规则 | 定义位置 |
|---|---|---|
| 名称归一化 | 去掉全部前导 `/`，`"/a/b"` ≡ `"a/b"` | `include/message/node/message_base.h` 的 `normalize_name` |
| 路径分割 | 按 `/` 分段，**空段忽略**（首尾 `/`、连续 `/` 均无影响） | `include/message/core/message_tree.cpp` 的 `split_path` |
| `+` 通配 | 匹配恰好一级 | [core/message_tree.md §5](./core/message_tree.md) |
| `*` 通配 | 匹配任意剩余多级（实现为：命中该节点即收集其全部回调） | [core/message_tree.md §5](./core/message_tree.md) |
| 分片统计键 | `fragment_topic_key`：同样去前导 `/` | [node/fragment_codec.md §3](./node/fragment_codec.md) |

### 4.4 消息封装（`message_base`）

| 序列化接口 | JSON 文档结构 | 反序列化入口 |
|---|---|---|
| `serialize()` | `{"topic","type","payload"}` | `deserialize`（缺省 `type="json"`，`payload={}`） |
| `serialize_request()` | `{"service","type","request"}` | `deserialize_request` |
| `serialize_response()` | `{"response","ok":true}` | `deserialize_response` |

## 5. 最小开始

### 5.1 构建与链接

输出/日志（基础库，无第三方依赖；目标 `dswy_message`）：

```cmake
# 库目标由 src/message/CMakeLists.txt 的 dswy_add_library(NAME message …) 生成
target_link_libraries(your_target PRIVATE dswy_message)
```

节点通信（需要 `nlohmann_json`；`DSWY_NODE_ENABLED` 由 `dswy_message_node` 公开定义）：

```cmake
target_link_libraries(your_target PRIVATE dswy_message_node)
# 依赖链：dswy_message_node → dswy_message + dswy_network + nlohmann_json::nlohmann_json
```

回归构建与测试：

```powershell
cmake --build build --config Release --target test_message
ctest --test-dir build -C Release -R "^(test_message_basic|test_message_fmt|test_message_node|test_message_bus|test_message_comprehensive|test_message_fragment|test_udp_mcast_transport|test_udp_mcast_concurrency|test_robot_image_codec|test_robot_dynamic_binding|test_robot_dual_rgb)$" --output-on-failure
```

编译标准：node 子库启用 MSVC `/W4` 或 GCC/Clang `-Wall -Wextra -Wpedantic`；头文件使用 `std::optional`、`if constexpr`、折叠表达式，需 **C++17 及以上**。

### 5.2 最小示例

```cpp
#include "message/message.h"          // ① 输出/格式化入口
#include "message/node/network_module.h" // ② 节点通信入口

int main() {
    // ③ 格式化打印：{} 位置参数 + {DATE} 内置占位符
    print(MES::_inf, "hello {}，今天 {DATE}", "world");

    // ④ 同进程发布/订阅
    auto node = MES::node::node_handle::create("demo");
    auto sub = node->subscribe("/echo",
        [](const nlohmann::json& msg) {
            print(MES::_inf, "recv: {}", msg.dump());
        });
    auto pub = node->advertise("/echo", 10);
    pub.publish({{"n", 1}});
}
```

预期输出（线程 ID 与日期随环境变化）：

```text
[140234567890] |INF| hello world，今天 2026-12-24
[140234567890] |INF| recv: {"n":1}
```

### 5.3 易错点

> ⚠️ `input` / `print` 是**全局**函数，`MES::print` 不存在；宏 `LOG_*` 展开为 `::print(...)`。
> ⚠️ `_log` 级别默认不打印到控制台（只落盘），必须 `MES::set_log_enable(true)` 才显示；`_inf/_war/_err` 的落盘则由该开关控制。
> ⚠️ `message_base::deserialize*` 对非法 JSON **抛 `nlohmann::json::parse` 异常**，库内订阅回调已捕获，直接调用时需自行 try/catch。

## 6. 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| ANSI 颜色/光标 | ansi | `ansi::color_256()` | [ansi.md](./ansi.md) |
| 控制台/TTY/锁 | console | `get_console()` | [console.md](./console.md) |
| 日志归档配置 | log_archive_config | `log_archive_config::default_config()` | [log_archive_config.md](./log_archive_config.md) |
| 打印/输入/日志落盘 | print | `print()`、`input()`、`init_log_manager()` | [print.md](./print.md) |
| `{}` 格式化 | fmt + format_engine | `MES::fmt::format()` | [fmt/message_fmt.md](./fmt/message_fmt.md)、[format_engine.md](./format_engine.md) |
| print 模板/宏 | api | `LOG_INFO` | [api/message_api.md](./api/message_api.md) |
| 进度条 | progress_bar | `MES::ProgressBar` | [progress_bar.md](./progress_bar.md) |
| TensorBoard 日志 | tensorboard_logger | `MES::log_scalar()` | [tensorboard_logger.md](./tensorboard_logger.md) |
| 桌面通知 | notification | `MES::notify()` | [notification.md](./notification.md) |
| 兼容总入口 | message | `#include "message/message.h"` | [message.md](./message.md) |
| topic 通配路由 | core | `message_tree::subscribe()` | [core/message_tree.md](./core/message_tree.md) |
| 异步缓冲队列 | core | `message_queue<>::push()` | [core/message_queue.md](./core/message_queue.md) |
| 进程内总线 | core | `message_bus::publish()` | [core/message_bus.md](./core/message_bus.md) |
| 消息 JSON 封装 | node | `message_base::serialize()` | [node/message_base.md](./node/message_base.md) |
| 传输抽象 | node | `transport` | [node/transport.md](./node/transport.md) |
| 同进程收发 | node | `intra_process_transport` | [node/intra_process_transport.md](./node/intra_process_transport.md) |
| 进程内共享路由 | node | `intra_router::instance()` | [node/intra_router.md](./node/intra_router.md) |
| 异步队列收发 | node | `queue_transport::spin_once()` | [node/queue_transport.md](./node/queue_transport.md) |
| JSON 发布/订阅 | node | `publisher<>/subscriber<>` | [node/publisher.md](./node/publisher.md)、[node/subscriber.md](./node/subscriber.md) |
| RPC | node | `service_server<>/service_client<>` | [node/service_server.md](./node/service_server.md)、[node/service_client.md](./node/service_client.md) |
| 双轨类型化载荷 | node | `payload_traits<T>` | [node/typed_payload.md](./node/typed_payload.md) |
| 类型化收发端点 | node | `typed_publisher<>` | [node/typed_endpoint.md](./node/typed_endpoint.md) |
| 分片/重组 | node | `fragment_message()`、`reassembler` | [node/fragment_codec.md](./node/fragment_codec.md) |
| 跨进程 HTTP | node | `http_transport` | [node/http_transport.md](./node/http_transport.md) |
| UDP 组播载荷 | node | `udp_mcast_transport` | [node/udp_mcast_transport.md](./node/udp_mcast_transport.md) |
| 节点句柄 | node | `node_handle::create()` | [node/node_handle.md](./node/node_handle.md) |
| Master 注册中心 | node | `node_master::create()` | [node/node_master.md](./node/node_master.md) |

## 7. 依赖与平台

### 7.1 依赖树

```text
message（基础库，src/message/CMakeLists.txt）
├── include/config.hpp          — DSWY_API 导出宏（本分支外部头）
└── 标准库（filesystem/thread/atomic/condition_variable …）

dswy_message_node（src/message/node/CMakeLists.txt，nlohmann_json 存在时才生成；mylib_message_node 为兼容别名）
├── dswy_message                — 上面的基础库
├── dswy_network                — http_server/http_client、multicast_discovery、platform socket
├── nlohmann_json::nlohmann_json — 消息封装/REST 报文
└── httplib::httplib（可选，定义 DSWY_HAS_HTTPLIB）— 兜底，非必需

条件变量统合入口：`src/message/CMakeLists.txt`、`src/message/node/CMakeLists.txt`、`tests/message/CMakeLists.txt` 顶部 include `cmake/DSWYDebugConfig.cmake`；C++ 侧 include `<debug/debug_config.hpp>`。旧名 `MYLIB_NODE_ENABLED` / `MYLIB_HAS_HTTPLIB` 由统合层双向兼容，见 [§9](#9-条件变量与构建迁移)。

tensorboard_logger.hpp / print.hpp — 头文件内实现，无额外第三方依赖
message_base.h / typed_payload.h   — nlohmann/json.hpp
```

### 7.2 平台差异

| 平台 | 实现方式 | 后端/限制 |
|---|---|---|
| Windows | `console_manager::set_console_utf8` 设 `SetConsoleCP(CP_UTF8)` + `ENABLE_VIRTUAL_TERMINAL_PROCESSING` | TTY 判定恒为 `true`（`check_TTY`） |
| Linux/macOS | `isatty(STDOUT_FILENO)` 判 TTY | 无 VT 兼容处理 |
| Windows 通知 | `Shell_NotifyIconW` 托盘气泡，后台线程消息循环 | `notify()` 恒返回 `true`（触发即忘，实际成败异步） |
| Linux 通知 | `notify-send` 子进程 | `is_available()` 探测 `which notify-send`；`icon_path` 仅 Linux 生效 |
| macOS 通知 | `osascript` 子进程 | `icon_path`/`urgency` 不参与命令拼装 |
| 其他平台 | 无实现 | `notify()` 返回 `false`，`backend_name()=="unsupported"` |
| 可执行文件路径 | Windows `GetModuleFileNameW` / macOS `_NSGetExecutablePath` / Linux `readlink("/proc/self/exe")` | 决定日志目录与 `{EXE_PATH}` |
| 线程 ID 占位符 `{TID}` | Windows `GetCurrentThreadId` / macOS `pthread_threadid_np` / Linux `syscall(SYS_gettid)` | — |
| UDP 组播 | Windows winsock2（经 `network/platform.hpp` 引入）/ POSIX 同名 API | 平台差异封装在 `udp_mcast_transport.cpp` |

## 8. 手册使用建议

1. **快速上手**：看本文件 [§5 最小开始](#5-最小开始) → [fmt/message_fmt.md §4](./fmt/message_fmt.md)（格式化语法）→ [node/node_handle.md §4](./node/node_handle.md)（收发入口）。
2. **查 API**：先在 [§6 模块分工速查](#6-模块分工速查) 定位模块，再到对应手册的 §4 API 参考；错误分支看各手册 §5 行为详解。
3. **排错**：日志/归档问题看 [print.md §5](./print.md) 与 [log_archive_config.md](./log_archive_config.md)；收发丢消息看 [core/message_tree.md §5](./core/message_tree.md)（通配匹配）与 [node/fragment_codec.md §5](./node/fragment_codec.md)（丢弃计数）；跨进程不通看 [node/http_transport.md §5](./node/http_transport.md) 与 [node/node_master.md §5](./node/node_master.md)。
## 9. 条件变量与构建迁移

本分支的调试与条件变量统一收编至 debug 模块的统合入口：CMake 侧为 [cmake/DSWYDebugConfig.cmake](../../../cmake/DSWYDebugConfig.cmake)，C++ 侧为 [include/debug/debug_config.hpp](../../../include/debug/debug_config.hpp)。规范名使用 DSWY_*；MYLIB_* 与 DEBUG_BUILD_TESTING 仅作为变量别名向后兼容区保留，双向同步，外部 -D 旧名与旧脚本不破。

### 9.1 CMake 变量与条件变量对照

| 规范名 | 兼容别名 | 本分支落点 |
|---|---|---|
| DSWY_NODE_ENABLED | MYLIB_NODE_ENABLED | [src/message/node/CMakeLists.txt](../../../src/message/node/CMakeLists.txt) 声明区按 nlohmann_json_FOUND 重设 ON/OFF，别名区回写 MYLIB_NODE_ENABLED（TARGET dswy_message_node）；[tests/message/CMakeLists.txt](../../../tests/message/CMakeLists.txt) 以该变量控制 node 相关测试 |
| DSWY_HAS_HTTPLIB | MYLIB_HAS_HTTPLIB | src/message/node/CMakeLists.txt 依据 httplib_FOUND 重设 ON/OFF 并回写别名，正文区以 DSWY_HAS_HTTPLIB 控制 httplib 链接与编译定义 |
| DSWY_BUILD_TESTS / DSWY_BUILD_TESTING | MYLIB_BUILD_TESTS / DEBUG_BUILD_TESTING / MYLIB_BUILD_TESTING | 统合入口统一声明；tests/message/CMakeLists.txt 顶部 include |
| DSWY_ENABLE_ASAN / DSWY_ASAN_ACTIVE / DSWY_DEBUG_LAYER / DSWY_V3_PROFILE / DSWY_DEBUG_PROFILE / DSWY_PERF_FENCE_STATS / DSWY_V3_E2E_PROFILE | 同名 MYLIB_* | 统合入口统一声明与派生，本分支 CMake 不重复定义 |
| DSWY_DEBUG_LOG_LEVEL 等运行期诊断键 | 同名 MYLIB_* | 运行期由 include/debug/debug_config.hpp 与 dswy::debug::env_on（旧名 mylib::debug::env_on 兼容）优先取 DSWY_ 键并回退 MYLIB_ 键；本分支源码无环境变量直读，CTest 未设置环境变量 |

### 9.2 C++ 侧条件变量落点

以下文件均在正文区 #include <debug/debug_config.hpp> 后使用 DSWY_* 宏；旧宏 MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB 由统合头按存在性语义双向派生：

| 文件 | 规范宏 |
|---|---|
| [include/message/node/http_transport.h](../../../include/message/node/http_transport.h)、[src/message/node/http_transport.cpp](../../../src/message/node/http_transport.cpp) | DSWY_NODE_ENABLED、DSWY_HAS_HTTPLIB |
| [include/message/node/node_master.h](../../../include/message/node/node_master.h)、[src/message/node/node_master.cpp](../../../src/message/node/node_master.cpp) | DSWY_NODE_ENABLED |
| [include/message/node/node_handle.h](../../../include/message/node/node_handle.h)、[src/message/node/node_handle.cpp](../../../src/message/node/node_handle.cpp) | DSWY_NODE_ENABLED |
| [include/message/node/network_module.h](../../../include/message/node/network_module.h) | DSWY_NODE_ENABLED |
| [tests/message/test_message_node.cpp](../../../tests/message/test_message_node.cpp)、[tests/message/test_message_comprehensive.cpp](../../../tests/message/test_message_comprehensive.cpp) | DSWY_NODE_ENABLED |

### 9.3 三区 CMake 与测试目标

| 文件 | 三区落点 |
|---|---|
| src/message/CMakeLists.txt | 声明区 include 统合入口并定义 DSWY_MESSAGE_SOURCES；别名区回写 MYLIB_MESSAGE_SOURCES（dswy_message 由 dswy_add_library 创建，mylib_message ALIAS 由该函数在别名区建立）；正文区 add_subdirectory(node) |
| src/message/node/CMakeLists.txt | 声明区 include 统合入口、find_package、定义 DSWY_MESSAGE_NODE_SOURCES 并按 nlohmann_json_FOUND / httplib_FOUND 重设 DSWY_NODE_ENABLED / DSWY_HAS_HTTPLIB；别名区回写 MYLIB_MESSAGE_NODE_SOURCES / MYLIB_NODE_ENABLED / MYLIB_HAS_HTTPLIB，并创建 dswy_message_node 与 mylib_message_node ALIAS；正文区以 DSWY_* 控制 target_compile_definitions 与链接 |
| tests/message/CMakeLists.txt | 声明区 include 统合入口；别名区保留 CTest 环境变量兼容说明；正文区注册全部测试与聚合目标 test_message |

测试目标口径：模块级总编译目标为 test_message（STANDARDS §4.6），原基础单测目标已更名为 test_message_basic（源仍为 [tests/message/test_message.cpp](../../../tests/message/test_message.cpp)），其余 C++ 目标保持 test_message_fmt、test_message_node、test_message_bus、test_message_comprehensive、test_message_fragment、test_udp_mcast_transport、test_udp_mcast_concurrency、test_robot_image_codec、test_robot_dynamic_binding；Python 用例 [tests/message/test_robot_dual_rgb.py](../../../tests/message/test_robot_dual_rgb.py) 仅经 CTest 注册为 test_robot_dual_rgb，无构建产物。

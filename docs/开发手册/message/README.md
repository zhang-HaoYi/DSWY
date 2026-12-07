# Message 模块开发手册

## 概述

**Message** 模块是 My_lib 的终端输出与进程间通信工具库，提供两大类功能：

| 子系统 | 功能 | 典型用途 |
|--------|------|----------|
| **Core** | ANSI 终端控制、控制台管理、格式化打印、日志归档、进度条、桌面通知 | CLI 工具、调试输出、训练日志、系统提示 |
| **Node** | 进程内/进程间消息通信、发布-订阅、RPC 服务；**§4.4 二进制载荷分片/重组 + UDP 组播载荷传输 + 模板类型化双轨载荷** | 多线程协作、分布式计算、HTTP 桥接、点云/深度图等大数据跨进程 |

### 核心特性

- **{} 格式化输出**：类似 fmt/format 的 `{}` 占位符，支持任意类型参数
- **{} 格式化输入**：`input()` 函数支持 `{}` 占位符和内置系统占位符
- **内置系统占位符**：`{EXE_PATH}`、`{SYSTEM_TYPE}`、`{DATE}`、`{TIME}`、`{TIMESTAMP}`、`{PID}`、`{TID}`
- **便捷日志宏**：`LOG_INFO`、`LOG_LOG`、`LOG_WARN`、`LOG_ERROR`
- **自定义占位符**：运行时注册自定义关键字占位符
- **向后兼容**：原有 `print(type, str)` 和 `input(prompt)` 接口完全不变

## 分层架构

```
┌─────────────────────────────────────────────────────────┐
│  compat 层（兼容层）                                      │
│  print.hpp / message.h — 保持原有头文件路径不变             │
├─────────────────────────────────────────────────────────┤
│  api 层（对外接口）                                        │
│  api/message_api.h                                       │
│  ├── print 模板重载（{} 占位符 + 内置占位符）               │
│  └── 便捷宏：LOG_INFO / LOG_LOG / LOG_WARN / LOG_ERROR   │
├─────────────────────────────────────────────────────────┤
│  fmt 层（格式化引擎）                                      │
│  fmt/message_fmt.h + format_engine.cpp                   │
│  ├── {} 位置参数格式化引擎                                 │
│  ├── 内置占位符注册表                                      │
│  └── 两阶段替换：先内置占位符，再 {} 参数                   │
├─────────────────────────────────────────────────────────┤
│  core 层（核心基础设施）                                   │
│  ansi.hpp / console.hpp / log_archive_config.hpp         │
│  print.hpp (print_type, LogFileManager, 基础 print)       │
└─────────────────────────────────────────────────────────┘
```

## 目录结构

```
include/message/
├── ansi.hpp                 # ANSI 转义序列常量与辅助函数
├── console.hpp              # 控制台管理器（Windows/Unix）
├── notification.hpp         # 桌面通知管理类（跨平台）
├── print.hpp                # 核心日志 + 兼容转发入口
├── log_archive_config.hpp   # 日志文件归档配置
├── progress_bar.hpp         # 终端进度条渲染
├── tensorboard_logger.hpp   # TensorBoard 事件文件日志
├── message.h                # 全模块兼容转发头文件
├── core/
│   └── message_core.h       # 核心层聚合头文件
├── fmt/
│   └── message_fmt.h        # 格式化引擎、占位符注册
├── api/
│   └── message_api.h        # print 模板重载、便捷宏
└── node/                    # Node 子系统
    ├── node_handle.h        # 节点句柄（ROS 风格核心入口）
    ├── transport.h          # 传输层抽象（含二进制通道，T5 additive）
    ├── publisher.h / subscriber.h      # JSON 轨 pub/sub（既有，语义未变）
    ├── typed_payload.h      # 模板类型化载荷 traits（T5 反哺）
    ├── typed_endpoint.h     # 类型化 pub/sub（JSON/二进制自动选路，T5 反哺）
    ├── fragment_codec.h     # §4.4 分片头/分片/重组/统计（T5 反哺）
    ├── udp_mcast_transport.h# UDP 组播载荷传输（承载 §4.4 分片，T5 反哺）
    ├── http_transport.h     # 跨进程 HTTP 传输（既有，未改动）
    ├── intra_process_transport.h / intra_router.h  # 同进程共享路由
    ├── queue_transport.h    # 异步队列传输
    └── node_master.h        # Master 注册中心
src/message/
├── console.cpp              # 控制台实现
├── format_engine.cpp        # 格式化引擎实现（内置占位符）
├── notification.cpp         # 桌面通知实现
├── print.cpp                # 打印实现（含内置占位符自动展开）
└── node/                    # Node 子系统实现
    ├── transport.cpp        # intra_process 实现
    ├── http_transport.cpp   # HTTP 传输实现
    ├── queue_transport.cpp  # 队列传输实现
    ├── node_handle.cpp      # 节点句柄（含 enable_udp_mcast 集成）
    ├── node_master.cpp      # Master 实现
    ├── fragment_codec.cpp   # 分片/重组实现（T5 反哺）
    └── udp_mcast_transport.cpp  # 组播载荷收发实现（T5 反哺）
tests/message/
├── test_message_node.cpp         # Node 子系统测试
├── test_message_bus.cpp          # 消息总线测试
└── test_message_fragment.cpp     # §4.4 分片/重组 + 类型化载荷 + 定时器（T5 新增，92 项）
```

## 快速开始

### 基本日志输出

```cpp
#include "message/print.hpp"

int main() {
    // 基本日志（内置占位符自动替换）
    print(MES::_inf, "程序启动, PID={PID}");
    print(MES::_war, "系统: {SYSTEM_TYPE}");
    print(MES::_err, "路径: {EXE_PATH}/data.txt");

    // {} 格式化
    int x = 42;
    print(MES::_inf, "变量 x = {}, 系统 = {SYSTEM_TYPE}", x);

    // 便捷宏
    LOG_INFO("值: {}", 100);
    LOG_ERROR("错误: {EXE_PATH}/config.json");

    return 0;
}
```

### 用户输入

```cpp
#include "message/print.hpp"

int main() {
    // 基本输入
    std::string name = input("请输入名称: ");

    // {} 格式化输入提示
    std::string path = input("请输入{}路径:", "配置文件");
    std::string value = input("值: {EXE_PATH}/data");

    // 内置占位符
    std::string pid = input("PID: {PID}, 请输入: ");

    // scanf 风格输入（类型限定占位符）
    int age;
    input("请输入年龄{int}", age);

    float score;
    input("请输入分数{float}", score);

    int x; float y; std::string z;
    input("请输入: {int} {float} {string}", x, y, z);

    bool flag;
    input("是否确认{bool}", flag);

    return 0;
}
```

### 进度条

```cpp
#include "message/progress_bar.hpp"
#include <thread>
#include <chrono>

int main() {
    MES::ProgressBar bar("处理任务", 100);
    for (int i = 0; i <= 100; ++i) {
        bar.update(i);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return 0;
}
```

### 桌面通知

```cpp
#include "message/notification.hpp"

int main() {
    MES::notify("下载完成", "文件已保存到 D:/output/");
    return 0;
}
```

## 设计原则

1. **分层解耦** — Core/Fmt/API/Compat 四层分离，各层职责单一
2. **向后兼容** — 原有 `print(type, str)` 接口完全不变，旧代码无需修改
3. **类型安全** — 模板重载支持任意可流式输出的类型
4. **安全降级** — 占位符数量不匹配时输出错误提示，不崩溃不抛异常
5. **可扩展** — 运行时注册自定义占位符，无需修改源码

## 构建配置

**CMake 目标**：`mylib_message`（STATIC 库，Core 输出面）+ `mylib_message_node`（STATIC 库，Node 子系统）

```cmake
# Core 输出（格式化/日志/进度条）
target_link_libraries(your_target PRIVATE mylib_message)

# Node 子系统（pub/sub + RPC + 组播发现 + §4.4 分片/组播载荷）
# 源码清单见 src/message/node/CMakeLists.txt（含 fragment_codec.cpp / udp_mcast_transport.cpp）
target_link_libraries(your_target PRIVATE mylib_message_node)
target_compile_definitions(your_target PRIVATE MYLIB_NODE_ENABLED)
```

**编译要求**：C++20（模板使用 `if constexpr`）

**T5 新增依赖**：`udp_mcast_transport.cpp` 通过 `include/network/platform.hpp` 使用
winsock2/POSIX socket（已在 `mylib_message_node` 的 `mylib_network` 公共依赖内）。
包含 `node_handle.h` / `udp_mcast_transport.h` 的 TU 必须让它们**先于** `windows.h` 引入
（头内已保证 winsock2 顺序，自建工程请勿提前 `#include <windows.h>`）。

## 版本历史

| 版本 | 日期 | 变更 |
|------|------|------|
| 1.4 | 2026-11 | **§4.4 二进制传输**：`fragment_codec`（32 B 分片头/分片/乱序重组/500 ms 超时/16 MB 缓冲淘汰/按 topic 统计）、`udp_mcast_transport`（组播载荷收发 + 故障注入）、`typed_payload`/`typed_endpoint`（模板类型化双轨：JSON vs 二进制，`advertise_typed`/`subscribe_typed`）、`transport` 增量二进制通道（默认空实现，三既有 transport 零改动）、`node_handle::enable_udp_mcast`；新增手册 08/09/10 + 单测 `test_message_fragment`（92 项） |
| 1.3 | 2026-11 | Node 订阅式收发（同进程共享路由、跨进程 Master 订阅注册/发布扇出）、命名空间隔离、定向组播 `publish_to`、组播公告附带订阅表；新增 07 Python 侧载接入手册 + `examples/Robot Control Python Node/python_sidecar/` 脚本（12-06 T1 迁移，原 `examples/python_sidecar/`） |
| 1.2 | 2026-06 | 新增 {} 格式化引擎、内置占位符、分层架构重构、便捷宏 |
| 1.1 | 2026-06 | 新增桌面通知模块 |
| 1.0 | 2026-06 | 初始设计：Core 输出 + Node 通信框架 |

## 专题手册索引

| 文档 | 内容 |
|------|------|
| `docs/开发手册/message/README.md` | 模块概述、目录结构、构建配置、快速开始（本页） |
| `docs/开发手册/message/01_architecture_and_design.md` | 模块全景图、设计哲学、设计模式、数据流 |
| `docs/开发手册/message/02_lifecycle_and_state.md` | Core/Node 子系统生命周期、状态机、线程安全 |
| `docs/开发手册/message/03_api_core_abstractions.md` | ansi/print/console/log_archive_config API 参考 |
| `docs/开发手册/message/04_api_progress_and_tensorboard.md` | progress_bar/tensorboard_logger API 与集成 |
| `docs/开发手册/message/05_api_node_subsystem.md` | Node 子系统（transport/pub/sub/RPC/node_handle、§7.1 订阅式收发） |
| `docs/开发手册/message/06_integration_and_best_practices.md` | 集成模式、最佳实践、反模式、已知问题 |
| `docs/开发手册/message/07_sidecar_python.md` | Python 侧载接入（组播/订阅网络收发消息） |
| `docs/开发手册/message/08_api_fragment_codec.md` | **分片/重组编解码**（§4.4 分片头 32 B、乱序归位、超时/缓冲淘汰、丢弃率统计） |
| `docs/开发手册/message/09_api_udp_mcast_transport.md` | **UDP 组播载荷传输**（组播收片→重组→回调、与 http_transport 分工、故障注入） |
| `docs/开发手册/message/10_api_typed_payload.md` | **模板类型化载荷双轨**（payload_traits、advertise_typed/subscribe_typed、JSON vs 二进制选用口径） |

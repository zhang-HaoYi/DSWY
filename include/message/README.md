# Message 消息输出模块

## 模块概述

message 模块提供完整的消息输出解决方案，包含日志管理、控制台操作、进度条显示和格式化输出四大核心功能。模块设计遵循线程安全原则，支持异步日志写入和灵活的归档策略。

### 主要功能

- **日志系统**：支持多级别日志输出（INFO/LOG/WARN/ERROR），异步文件写入，自动归档和压缩
- **格式化输出**：支持 `{}` 占位符格式化（类似 fmt/format）+ 7 个内置系统占位符
- **控制台管理**：UTF-8 编码支持，ANSI 颜色输出，光标位置控制，TTY 检测
- **进度条组件**：线程安全的进度显示，支持 ETA、速度显示、自定义刷新频率
- **桌面通知**：跨平台系统桌面通知，Windows Shell_NotifyIconW / Linux notify-send / macOS osascript
- **ANSI 颜色**：支持 16 色、256 色、RGB True Color 模式
- **Node 子系统**：仿 ROS 订阅式收发（同进程共享路由 + 跨进程 Master 订阅注册/发布扇出）、RPC 服务、UDP 组播发现（公告带订阅表）、命名空间隔离、定向组播 `publish_to`；支持 Python 等外部语言侧载接入（见开发手册 07）
- **二进制/类型化载荷（T5 反哺）**：模板 `publish<T>/subscribe<T>`（`advertise_typed`/`subscribe_typed` 双轨 traits，手册 10）、§4.4 分片/重组传输层（`fragment_codec`，手册 08）与 UDP 组播载荷通道（`udp_mcast_transport`，手册 09）

---

## 分层架构

模块采用清晰的四层分离架构：

```
┌─────────────────────────────────────────────────────┐
│  compat 层（兼容层）                                  │
│  print.hpp / message.h — 保持原有头文件路径不变         │
│  内部通过 include 子层头文件实现，旧代码无需修改          │
├─────────────────────────────────────────────────────┤
│  api 层（对外接口）                                    │
│  api/message_api.h                                   │
│  ├── print 模板重载：支持 {} 占位符 + 内置占位符        │
│  ├── 便捷宏：LOG_INFO / LOG_LOG / LOG_WARN / LOG_ERROR │
│  └── 依赖 fmt 层                                      │
├─────────────────────────────────────────────────────┤
│  fmt 层（格式化引擎）                                  │
│  fmt/message_fmt.h + format_engine.cpp               │
│  ├── {} 位置参数格式化引擎（递归变参模板）              │
│  ├── 内置占位符注册表（{EXE_PATH} 等）                 │
│  ├── 自定义占位符注册 API                              │
│  └── 两阶段替换：先内置占位符，再 {} 参数               │
├─────────────────────────────────────────────────────┤
│  core 层（核心基础设施）                               │
│  ansi.hpp / console.hpp / log_archive_config.hpp     │
│  print.hpp (print_type, LogFileManager, make_print)  │
│  ├── 消息级别定义（_inf / _log / _war / _err）        │
│  ├── 控制台管理（单例模式，线程安全）                   │
│  ├── 日志文件管理器（异步写入、归档、压缩）             │
│  └── 基础 print 原语（内置占位符自动展开）              │
└─────────────────────────────────────────────────────┘
```

### 层间依赖关系

```
config.hpp (外部依赖)
    │
    ├──→ core 层
    │     ansi.hpp → console.hpp → log_archive_config.hpp
    │                    │
    │                    └──→ print.hpp (核心输出)
    │
    ├──→ fmt 层（依赖 core）
    │     message_fmt.h → format_engine.cpp
    │
    ├──→ api 层（依赖 core + fmt）
    │     message_api.h (模板 print 重载 + 便捷宏)
    │
    └──→ compat 层（聚合所有层）
          print.hpp → message.h
```

---

## {} 格式化输出

### 基本用法

```cpp
#include <message/print.hpp>

int main() {
    int a = 10, b = 20;

    // {} 占位符 — 按顺序替换为参数值
    print(MES::_inf, "计算和: a+b={}", a + b);

    // 多个 {} 占位符
    print(MES::_inf, "a={}, b={}, c={}", 1, 2.5, "hello");

    // 内置占位符（自动替换）
    print(MES::_inf, "程序路径: {EXE_PATH}");
    print(MES::_inf, "系统: {SYSTEM_TYPE}");
    print(MES::_inf, "PID: {PID}, TID: {TID}");
    print(MES::_inf, "时间: {TIMESTAMP}");

    // 内置占位符 + {} 混合使用
    print(MES::_inf, "系统:{SYSTEM_TYPE}, 值:{}", 42);

    return 0;
}
```

### 便捷宏

```cpp
LOG_INFO("值: {}", 42);
LOG_LOG("变量 x = {}", x);
LOG_WARN("阈值超过: {}", threshold);
LOG_ERROR("文件不存在: {EXE_PATH}/data.txt");
```

### 内置占位符完整列表

| 占位符 | 说明 | 示例输出 |
|--------|------|----------|
| `{EXE_PATH}` | 当前可执行文件所在目录（绝对路径） | `C:/project/build/bin` |
| `{SYSTEM_TYPE}` | 操作系统类型和版本 | `Windows 10.0.19045`、`Linux 5.15.0` |
| `{DATE}` | 当前系统日期（YYYY-MM-DD） | `2026-06-24` |
| `{TIME}` | 当前系统时间（HH:MM:SS） | `10:30:00` |
| `{TIMESTAMP}` | 日期+时间（YYYY-MM-DD HH:MM:SS） | `2026-06-24 10:30:00` |
| `{PID}` | 当前进程ID | `12345` |
| `{TID}` | 当前线程ID | `67890` |

### 两阶段处理机制

格式化分两个阶段执行：

1. **阶段1 — 内置占位符替换**：扫描字符串，将 `{EXE_PATH}`、`{SYSTEM_TYPE}` 等关键字替换为实际值
2. **阶段2 — {} 位置参数替换**：按顺序将 `{}` 替换为后续参数的字符串表示

这确保了用户参数中的内容不会被误替换为内置占位符。

### 格式说明符 {:spec}

`{}` 之外，还支持 Python 风格的格式说明符 `{:spec}`，用于控制对齐、宽度和精度：

```cpp
// 整数右对齐，宽度 3
print(MES::_inf, "Batch [{:>3}]", 1);
// → "Batch [  1]"

// 浮点 4 位小数
print(MES::_inf, "Loss {:.4f}", 3.1415926);
// → "Loss 3.1416"

// 宽度 + 精度
print(MES::_inf, "Fwd {:5.2f}s  Bwd {:5.2f}s", 0.1234, 0.5678);
// → "Fwd  0.12s  Bwd  0.57s"

// 混合 {} 和 {:spec}
print(MES::_inf, "Batch [{:>3}/{}]  Loss {:.4f}", 1, 100, 0.5678);
// → "Batch [  1/100]  Loss 0.5678"

// 左对齐 {:<5}
print(MES::_inf, "x={:<5}x", 123);
// → "x=123  x"
```

**支持的说明符语法**：`[[align]][width][.precision][type]`

| 部分     | 说明                | 值                  |
|---------|---------------------|--------------------|
| align   | 对齐方式（默认数字右对齐，字符串左对齐） | `<` 左 / `>` 右 / `^` 居中 |
| width   | 最小宽度（空格填充）   | 正整数              |
| .precision | 浮点小数位数       | `.` + 正整数        |
| type    | 格式类型（保留扩展）   | `f` (fixed)        |

### 安全降级

- **占位符多于参数**：附加 `[MES::fmt::error]` 提示，不崩溃不抛异常
- **参数多于占位符**：附加 `[MES::fmt::warning]` 提示，多余参数被忽略

### 扩展自定义占位符

```cpp
#include <message/print.hpp>

int main() {
    // 注册自定义占位符
    MES::fmt::register_placeholder("BUILD", []() { return "v1.2.3"; });
    MES::fmt::register_placeholder("MY_NAME", []() { return "Alice"; });

    // 使用自定义占位符
    print(MES::_inf, "版本:{BUILD}, 用户:{MY_NAME}");

    // 自定义占位符可与内置占位符混合使用
    print(MES::_inf, "版本:{BUILD}, PID:{PID}, 日期:{DATE}");

    return 0;
}
```

### 支持的参数类型

模板 print 重载支持以下类型（通过 `std::ostringstream` 或特化）：

| 类型 | 示例 |
|------|------|
| `int`, `long`, `float`, `double` 等算术类型 | `print(type, "x={}", 42)` |
| `bool` | `print(type, "flag={}", true)` → `"flag=true"` |
| `char` | `print(type, "ch={}", 'A')` → `"ch=A"` |
| `std::string` | `print(type, "name={}", std::string("Bob"))` |
| `const char*` | `print(type, "msg={}", "hello")` |
| 任何支持 `operator<<` 的类型 | `print(type, "obj={}", my_obj)` |

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `console_manager` | 控制台管理类（单例模式），提供 UTF-8 设置、光标控制、TTY 检测 |
| `LogFileManager` | 日志文件管理器，支持异步写入、自动归档、压缩 |
| `ProgressBar` | 进度条组件，支持 ETA、速度显示、多线程环境 |
| `notification_manager` | 桌面通知管理类（单例模式），跨平台系统通知 |
| `message_tree` | 层级路由 Trie 树，支持 + 和 * 通配符匹配 |
| `message_queue` | 异步缓冲队列，支持单消费者/多消费者竞争/广播模式 |
| `message_bus` | 进程内消息总线，串联 tree（路由）+ queue（缓冲） |
| `queue_transport` | 队列传输层，node 层异步模式实现 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `print(type, str)` | 输出日志（自动替换内置占位符） |
| `print(type, fmt, args...)` | 格式化输出（{} 占位符 + 内置占位符） |
| `print_at(row, type, str)` | 指定行号输出 |
| `input(prompt)` | 获取用户输入（支持 {} 格式化） |
| `input(fmt, args...)` | 格式化输入提示（{} 占位符 + 内置占位符） |
| `input<T>(prompt)` | 类型转换输入（类似 scanf） |
| `input(prompt, var1, var2, ...)` | 多变量输入（类似 scanf 多参数模式） |
| `input(fmt, var1, var2, ...)` | 格式化提示 + 多变量输入（支持 {int}, {float}, {string} 等类型限定符） |
| `init_log_manager(config)` | 初始化日志管理器 |
| `get_console()` | 获取控制台管理器实例 |
| `MES::fmt::register_placeholder(name, fn)` | 注册自定义占位符 |

---

## 文件结构

| 文件 | 层 | 功能说明 |
|------|-----|----------|
| `ansi.hpp` | core | ANSI 转义码定义，16 色/256 色/RGB True Color |
| `console.hpp` | core | 控制台管理（UTF-8、光标、TTY 检测） |
| `log_archive_config.hpp` | core | 日志归档配置 |
| `print.hpp` | compat | 核心日志功能 + 兼容转发入口 |
| `fmt/message_fmt.h` | fmt | 格式化引擎、内置占位符注册、`to_string_single` |
| `api/message_api.h` | api | print 模板重载、LOG_INFO 等便捷宏 |
| `core/message_core.h` | core | 核心层聚合头文件 |
| `core/message_tree.h` | core | 层级路由 Trie 树，支持 + 和 * 通配符 |
| `core/message_queue.h` | core | 异步缓冲队列（模板），可配置溢出策略和消费者模式 |
| `core/message_bus.h` | core | 进程内消息总线，串联 tree + queue |
| `message.h` | compat | 全模块兼容转发头文件 |
| `notification.hpp` | — | 桌面通知管理 |
| `progress_bar.hpp` | — | 进度条组件 |
| `tensorboard_logger.hpp` | — | TensorBoard 风格日志记录器 |

---

## 使用示例

### 1. 日志输出

```cpp
#include <message/print.hpp>

int main() {
    // 初始化日志管理器（可选，使用默认配置）
    MES::init_log_manager();

    // 基本日志输出（内置占位符自动替换）
    print(MES::_inf, "这是一条信息日志, PID={PID}");
    print(MES::_log, "这是一条普通日志");
    print(MES::_war, "这是一条警告日志");
    print(MES::_err, "这是一条错误日志");

    // {} 格式化
    int x = 42;
    print(MES::_inf, "变量 x = {}, 系统 = {SYSTEM_TYPE}", x);

    // 便捷宏
    LOG_INFO("值: {}", 100);
    LOG_ERROR("错误路径: {EXE_PATH}/data.txt");

    // 指定行号输出
    print_at(5, MES::_inf, "输出到第 5 行");

    // 获取用户输入
    std::string name = input("请输入名称: ");

    // {} 格式化输入提示
    std::string path = input("请输入{}路径:", "配置文件");
    std::string value = input("值: {EXE_PATH}/data");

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

### 2. 进度条使用

```cpp
#include <message/progress_bar.hpp>
#include <thread>
#include <chrono>

int main() {
    const int total = 100;
    MES::ProgressBar bar("处理任务", total);

    for (int i = 0; i <= total; ++i) {
        bar.update(i, "正在处理...");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    // 析构时自动调用 finish()
    return 0;
}
```

### 3. ANSI 颜色输出

```cpp
#include <message/ansi.hpp>
#include <iostream>

int main() {
    // 基础颜色
    std::cout << ansi::red << "红色文本" << ansi::reset << std::endl;
    std::cout << ansi::green << "绿色文本" << ansi::reset << std::endl;

    // 背景色
    std::cout << ansi::bg_blue << ansi::white << "蓝底白字" << ansi::reset << std::endl;

    // 文本样式
    std::cout << ansi::bold << "粗体文本" << ansi::reset << std::endl;
    std::cout << ansi::underline << "下划线文本" << ansi::reset << std::endl;

    // 256 色模式
    std::cout << ansi::color_256(196) << "256 色红色" << ansi::reset << std::endl;

    // RGB True Color
    std::cout << ansi::true_color(255, 128, 0) << "橙色文本" << ansi::reset << std::endl;

    return 0;
}
```

### 4. 桌面通知

```cpp
#include <message/notification.hpp>

int main() {
    // 便捷接口
    MES::notify("下载完成", "文件已保存到 D:/output/");

    // 完整配置
    MES::notification_config cfg;
    cfg.title      = "训练进度";
    cfg.body       = "Epoch 50/100 完成，loss=0.023";
    cfg.level      = MES::notification_config::urgency::normal;
    cfg.timeout_ms = 8000;
    MES::notification_manager::instance().notify(cfg);

    // 静默模式
    MES::notification_manager::instance().set_silent(true);

    return 0;
}
```

### 5. 控制台操作

```cpp
#include <message/console.hpp>
#include <iostream>

int main() {
    auto& console = MES::get_console();

    // 设置 UTF-8 编码
    console.set_console_utf8();

    // 检查 TTY 可用性
    if (console.is_TTY_available()) {
        console.set_color(ansi::cyan);
        std::cout << "支持 ANSI 颜色" << std::endl;
        console.set_color(ansi::reset);
    }

    // 光标控制
    console.save_cursor_pos();
    console.set_cursor_pos(10, 0);
    std::cout << "第 10 行输出" << std::endl;
    console.restore_cursor_pos();

    return 0;
}
```

---

## 兼容性说明

- **原有接口完全不变**：`print(type, str)`、`print_at()`、`input()` 等函数签名和行为保持不变
- **原有头文件路径不变**：`#include "message/print.hpp"` 仍可正常工作
- **新增功能向后兼容**：内置占位符替换已集成到基础 `print()` 中，旧代码中的普通字符串不受影响（仅 `{EXE_PATH}` 等已注册占位符会被替换）
- **新头文件可选**：`message.h`（兼容转发）和 `api/message_api.h`（仅格式化）可按需使用
- **命名空间**：规范名为 `MES::node` / `MES::core`（STANDARDS §1.4）；旧写法 `message::node` / `message::core` 由 `include/message/message_compat.h` 以 using-directive 再导出，继续可编译。`typed_payload.h` 暂以 `message::node` 定义并把 `payload_traits` 等符号再导出到 `MES::node`（示例侧 `topic_msgs.h` 在该命名空间显式特化 `payload_traits`，待示例迁移后收口）

---

## 构建影响与注意事项

1. **新增源文件**：`format_engine.cpp` 已注册到 `src/message/CMakeLists.txt`
2. **新增头文件**：`fmt/message_fmt.h`、`api/message_api.h`、`core/message_core.h`、`message.h`
3. **线程安全**：占位符注册表和替换操作均使用互斥锁保护
4. **平台支持**：内置占位符在 Windows/Linux/macOS 均可用
5. **C++20 要求**：模板使用 `if constexpr` 和折叠表达式，需 C++17 以上
6. **条件变量统合**：node 侧源码统一引入 <debug/debug_config.hpp> 并使用 DSWY_NODE_ENABLED / DSWY_HAS_HTTPLIB（MYLIB_* 别名双向兼容）；CMake 侧三段结构统一引入 cmake/DSWYDebugConfig.cmake，目标规范名 dswy_message / dswy_message_node（mylib_message / mylib_message_node 为兼容别名），构建函数 dswy_add_library / dswy_add_executable / dswy_add_simple_test（mylib_* 旧名在别名区转发），测试聚合目标 test_message（基础单测目标为 test_message_basic），详见 docs/开发手册/message/README.md §9

---

## 注意事项

1. **线程安全**：所有输出操作均通过互斥锁保护，可在多线程环境使用
2. **TTY 检测**：模块自动检测终端是否支持 ANSI 转义码，不支持时自动禁用颜色
3. **异步写入**：日志默认采用异步写入，避免阻塞主线程
4. **自动归档**：支持按启动次数、文件大小、时间周期触发归档
5. **内置占位符仅替换注册名**：`{EXE_PATH}` 会被替换，但 `{unknown}` 不会（原样保留）

---

## 开发文档

详细架构设计、API 规范、生命周期、集成模式请参阅：

| 文档 | 内容 |
|------|------|
| `docs/开发手册/message/README.md` | 模块概述、目录结构、构建配置、快速开始 |
| `docs/开发手册/message/01_architecture_and_design.md` | 模块全景图、设计哲学、设计模式、数据流 |
| `docs/开发手册/message/02_lifecycle_and_state.md` | Core/Node 子系统生命周期、状态机、线程安全 |
| `docs/开发手册/message/03_api_core_abstractions.md` | ansi/print/console/log_archive_config API 参考 |
| `docs/开发手册/message/04_api_progress_and_tensorboard.md` | progress_bar/tensorboard_logger API 与集成 |
| `docs/开发手册/message/05_api_node_subsystem.md` | Node 子系统（transport/pub/sub/RPC/node_handle、§7.1 订阅式收发） |
| `docs/开发手册/message/06_integration_and_best_practices.md` | 集成模式、最佳实践、反模式、已知问题 |
| `docs/开发手册/message/07_sidecar_python.md` | Python 侧载接入（组播/订阅网络收发消息） |
| `docs/开发手册/message/08_api_fragment_codec.md` | §4.4 分片/重组编解码（32 B 分片头、乱序归位、500 ms 超时、16 MB 缓冲、丢弃率统计） |
| `docs/开发手册/message/09_api_udp_mcast_transport.md` | UDP 组播载荷传输（组播收片→重组→回调、与 http_transport 分工、故障注入、node_handle 集成） |
| `docs/开发手册/message/10_api_typed_payload.md` | 模板类型化载荷双轨（payload_traits、advertise_typed/subscribe_typed、JSON vs 二进制选用口径） |
| `notification.hpp`（自文档） | 桌面通知 API 参考 |

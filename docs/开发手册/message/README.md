# Message 模块开发手册

## 概述

**Message** 模块是 My_lib 的终端输出与进程间通信工具库，提供两大类功能：

| 子系统 | 功能 | 典型用途 |
|--------|------|----------|
| **Core** | ANSI 终端控制、控制台管理、格式化打印、日志归档、进度条、桌面通知 | CLI 工具、调试输出、训练日志、系统提示 |
| **Node** | 进程内/进程间消息通信、发布-订阅、RPC 服务 | 多线程协作、分布式计算、HTTP 桥接 |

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
src/message/
├── console.cpp              # 控制台实现
├── format_engine.cpp        # 格式化引擎实现（内置占位符）
├── notification.cpp         # 桌面通知实现
├── print.cpp                # 打印实现（含内置占位符自动展开）
└── node/                    # Node 子系统实现
examples/
├── test_message.cpp         # Core 基本功能测试
├── test_message_fmt.cpp     # {} 格式化与分层架构测试（27项）
└── test_message_node.cpp    # Node 子系统测试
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

**CMake 目标**：`mylib_message`（STATIC 库）

```cmake
# 默认构建（包含格式化引擎）
target_link_libraries(your_target PRIVATE mylib_message)
```

**编译要求**：C++20（模板使用 `if constexpr`）

## 版本历史

| 版本 | 日期 | 变更 |
|------|------|------|
| 1.2 | 2026-06 | 新增 {} 格式化引擎、内置占位符、分层架构重构、便捷宏 |
| 1.1 | 2026-06 | 新增桌面通知模块 |
| 1.0 | 2026-06 | 初始设计：Core 输出 + Node 通信框架 |

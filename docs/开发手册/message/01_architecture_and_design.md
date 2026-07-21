# 架构与设计

## 模块全景图

```
┌──────────────────────────────────────────────────────────────┐
│                       message 模块                            │
├─────────────────┬────────────────────────────────────────────┤
│                  │                                            │
│   Core 子系统    │              Node 子系统                   │
│   (零外部依赖)   │         (可选依赖 httplib/nlohmann_json)    │
│                  │                                            │
│  ┌────────────┐  │  ┌────────────────────────────────────┐   │
│  │ ansi.hpp   │  │  │ node_handle    (用户入口)          │   │
│  │ 转义序列   │  │  │    ├─ advertise<T>(topic) → pub    │   │
│  │ 颜色/样式  │  │  │    ├─ subscribe<T>(topic, cb)      │   │
│  ├────────────┤  │  │    ├─ advertise_service<T>(svc)    │   │
│  │ fmt/       │  │  │    └─ service_client<T>(svc)       │   │
│  │ message_   │  │  │                                    │   │
│  │ fmt.h      │  │  │  ┌┴─────────────────────────────┐   │   │
│  │ 格式化引擎 │  │  │  │   node_master (全局路由)      │   │   │
│  ├────────────┤  │  │  │    ├─ topic_registry          │   │   │
│  │ api/       │  │  │  │    ├─ service_registry         │   │   │
│  │ message_   │  │  │  │    └─ singleton               │   │   │
│  │ api.h      │  │  │  └──────────────────────────────┘   │   │
│  │ 模板print  │  │  │                                      │   │
│  │ +宏        │  │  │  ┌──────────────────────────────┐   │   │
│  ├────────────┤  │  │  │  Transport 层                 │   │   │
│  │ print.hpp  │  │  │  │  ├─ intra_process_transport   │   │   │
│  │ 核心print  │  │  │  │  └─ http_transport            │   │   │
│  ├────────────┤  │  │  └──────────────────────────────┘   │   │
│  │ console.hpp│  │  │                                      │   │
│  │ 窗口管理  │  │  │  ┌──────────────────────────────┐   │   │
│  ├────────────┤  │  │  │  RPC 层                      │   │   │
│  │ progress_  │  │  │  │  ├─ service_server / _client  │   │   │
│  │ bar.hpp    │  │  │  │  └─ request / response 匹配   │   │   │
│  ├────────────┤  │  │  └──────────────────────────────┘   │   │
│  │ log_       │  │  │                                      │   │
│  │ archive_   │  │  │                                      │   │
│  │ config.hpp │  │  │                                      │   │
│  ├────────────┤  │  │                                      │   │
│  │ tensorboard│  │  │                                      │   │
│  │ _logger    │  │  │                                      │   │
│  ├────────────┤  │  │                                      │   │
│  │ notifica-  │  │  │                                      │   │
│  │ tion.hpp   │  │  │                                      │   │
│  └────────────┘  │  │                                      │   │
└─────────────────┴───────────────────────────────────────────┘
```

## 分层架构详解

### Core 层 — 核心基础设施

提供消息模块的底层能力，无外部依赖：

- **ansi.hpp** — ANSI 转义序列常量（16色/256色/RGB/光标控制）
- **console.hpp** — 控制台管理器（UTF-8、TTY检测、光标控制）
- **log_archive_config.hpp** — 日志归档配置（触发条件、压缩、保留策略）
- **print.hpp** — 消息级别定义、LogFileManager、基础 print 原语

### Fmt 层 — 格式化引擎

基于 C++20 变参模板实现的类型安全格式化：

- **递归变参模板**：按顺序替换 `{}` 为参数值
- **内置占位符注册表**：`{EXE_PATH}`、`{SYSTEM_TYPE}` 等系统信息
- **自定义占位符 API**：运行时注册任意关键字占位符
- **两阶段处理**：先内置占位符替换，再 `{}` 参数替换

### API 层 — 对外接口

基于 Fmt 层构建的用户接口：

- **print 模板重载**：`print(type, "fmt", args...)` 支持任意数量和类型
- **便捷宏**：`LOG_INFO(...)` / `LOG_LOG(...)` / `LOG_WARN(...)` / `LOG_ERROR(...)`

### Compat 层 — 向后兼容

保持原有头文件路径和接口不变：

- **print.hpp** 尾部 include fmt/api 层头文件
- **message.h** 全模块兼容转发入口
- 原有 `print(type, str)` 调用自动获得内置占位符替换能力

## 设计哲学

### 1. 零侵入兼容

新增的 `{}` 格式化和内置占位符完全向后兼容：

```cpp
// 旧代码 — 无需任何修改
print(MES::_inf, "hello world");
print(MES::_war, "something happened");

// 新代码 — 可选使用新特性
print(MES::_inf, "值: {}, 系统: {SYSTEM_TYPE}", 42);
LOG_INFO("路径: {EXE_PATH}");
```

### 2. 两阶段安全替换

内置占位符和 `{}` 参数分两个阶段处理，避免误替换：

```
阶段1: "路径:{EXE_PATH}, 值:{}"
       → "路径:C:/project/build, 值:{}"    (内置占位符替换)

阶段2: "路径:C:/project/build, 值:{}"
       → "路径:C:/project/build, 值:42"    ({} 参数替换)
```

用户参数中的内容不会被当作内置占位符处理。

### 3. 格式说明符 {:spec}（v1.9.0 新增）

支持 Python 风格的格式说明符，用于控制对齐、宽度和精度：

```
[[align]][width][.precision][type]
```

- `align`: `<` 左 / `>` 右 / `^` 居中（数字默认右对齐，字符串默认左对齐）
- `width`: 最小宽度（空格填充）
- `.precision`: 浮点小数位数
- `type`: `f` (fixed-point，保留扩展)

```cpp
print(MES::_inf, "Batch [{:>3}/{}]  Loss {:.4f}  Fwd {:5.2f}s", 1, 100, 0.5678, 0.12);
// → "Batch [  1/100]  Loss 0.5678  Fwd  0.12s"
```

### 4. 安全降级

占位符数量不匹配时，输出错误/警告提示而非崩溃：

```cpp
print(MES::_inf, "a={}, b={}", 1);
// 输出: "a=1, b={} [MES::fmt::error] 格式字符串中占位符数量多于参数数量"

print(MES::_inf, "a={}", 1, 2, 3);
// 输出: "a=1 [MES::fmt::warning] 多余的参数被忽略"
```

### 5. 可扩展占位符系统

运行时注册自定义占位符，无需修改模块源码：

```cpp
MES::fmt::register_placeholder("BUILD", []() { return "v1.2.3"; });
MES::fmt::register_placeholder("GIT_HASH", []() { return "abc123"; });

print(MES::_inf, "版本:{BUILD}, 提交:{GIT_HASH}, PID:{PID}");
// → "版本:v1.2.3, 提交:abc123, PID:12345"
```

### 6. 渐进式复杂性

```
入门:  print(MES::_inf, "hello")
进阶:  print(MES::_inf, "x={}", 42)
高级:  print(MES::_inf, "Loss {:.4f}, Batch [{:>3}]", loss, idx)
专家:  LOG_INFO("系统:{SYSTEM_TYPE}, 路径:{EXE_PATH}")
大师:  MES::fmt::register_placeholder("CUSTOM", fn);
```

## 设计模式

| 模式 | 使用位置 | 说明 |
|------|----------|------|
| **Singleton** | `console_manager`, `node_master` | 全局控制台/路由管理 |
| **Template Method** | `print` 模板重载 | 基础 print + 格式化扩展 |
| **Registry** | `fmt::register_placeholder` | 运行时占位符注册表 |
| **Forwarding** | `print.hpp` → `api/message_api.h` | 兼容层转发 |
| **Observer** | 发布-订阅 | publisher 维护 subscriber 列表 |
| **RAII** | `publisher_handle`, `ProgressBar` | 析构时自动清理 |

## 数据流

### 格式化输出流

```
用户调用: print(type, "文本:{EXE_PATH}, 值:{}", 42)
    ↓
api/message_api.h 模板重载
    ↓
阶段1: MES::fmt::replace_placeholders()
    → "文本:C:/project, 值:{}"
    ↓
阶段2: MES::fmt::format()
    → "文本:C:/project, 值:42"
    ↓
::print(type, result, false)  // 调用基础 print
    ↓
MES::make_print_string()  // 添加级别标签 + ANSI 颜色
    ↓
std::cout << formatted_string  // 输出到控制台
    ↓
LogFileManager::add_log()  // 异步写入日志文件（可选）
```

### Node 通信流

```
publisher::publish(msg)
    ↓
message_base::serialize(msg)
    ↓
transport::send(topic, bytes)
    ↓
node_master::route(topic, bytes)
    ↓
subscriber::callback(T)
```

## 模块间依赖

```
mylib_message
├── C++20 STL
│   ├── <mutex>            (线程安全)
│   ├── <thread>           (异步日志)
│   ├── <filesystem>       (日志归档、EXE_PATH)
│   ├── <chrono>           (时间占位符)
│   └── <sstream>          (格式化)
├── [可选] httplib         (Node HTTP 传输)
└── [可选] nlohmann_json   (Node 序列化)
```

## 关键设计决策

### 1. 为什么在基础 print() 中集成占位符替换而非仅在模板重载中？

**无缝兼容**：所有现有 `print(type, str)` 调用自动获得内置占位符替换能力，无需用户修改任何代码。性能开销仅为一次字符串扫描，对日志输出场景可忽略。

### 2. 为什么选择两阶段替换而非一次性替换？

**安全性**：内置占位符（`{EXE_PATH}` 等）和 `{}` 参数使用不同的替换规则。分阶段处理确保用户参数中的 `{EXE_PATH}` 不会被误替换，内置占位符的值也不会被当作 `{}` 参数处理。

### 3. 为什么使用自定义格式化引擎而非 std::format？

**兼容性**：`std::format` 在 MSVC 19.34+ 才完整支持，且部分编译器实现不完善。自定义引擎基于 `<sstream>` 实现，零外部依赖，跨编译器兼容。内置占位符替换是 `std::format` 不提供的功能。

### 4. 为什么桌面通知不采用统一库？

**零外部依赖**：Windows 用 `Shell_NotifyIconW`（Win32 自带），Linux 用 `notify-send` 子进程，macOS 用 `osascript` 子进程。三平台均无需新增编译时依赖。

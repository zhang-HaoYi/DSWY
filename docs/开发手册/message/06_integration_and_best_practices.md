# 集成模式与最佳实践

## 集成模式

### 模式 1: 训练日志管道

将 Core 输出 + progress_bar + TensorBoard + log_archive 组合为完整训练监控方案：

```cpp
#include "message/print.hpp"
#include "message/progress_bar.hpp"
#include "message/tensorboard_logger.hpp"

struct training_pipeline {
    MES::ProgressBar bar;
    MES::tensorboard_logger tb{"runs/exp1"};

    void on_epoch(int epoch, int total, float loss, float acc) {
        bar.update(epoch + 1);

        tb.add_scalar("loss/train", epoch, loss);
        tb.add_scalar("accuracy/train", epoch, acc);

        // 使用 {} 格式化 + 内置占位符
        LOG_INFO("[{}/{}] loss={:.4f} acc={:.4f} @ {TIMESTAMP}",
                 epoch + 1, total, loss, acc);
    }

    void on_finish(bool success) {
        if (success) {
            MES::notify("训练完成", "所有 epoch 已完成");
        } else {
            MES::notification_config cfg;
            cfg.title  = "训练失败";
            cfg.body   = "训练过程中出现错误，请查看日志";
            cfg.level  = MES::notification_config::urgency::critical;
            MES::notification_manager::instance().notify(cfg);
        }
    }
};
```

### 模式 2: 带系统信息的调试日志

利用内置占位符自动记录系统上下文：

```cpp
#include "message/print.hpp"

void debug_context() {
    // 自动包含时间戳、进程信息
    LOG_INFO("程序启动: {EXE_PATH}, 系统: {SYSTEM_TYPE}");
    LOG_INFO("PID: {PID}, TID: {TID}, 时间: {TIMESTAMP}");

    // 业务日志中嵌入系统信息
    int config_count = load_configs();
    LOG_INFO("加载配置: {} 个, 路径: {EXE_PATH}/config/", config_count);
}
```

### 模式 3: 自定义占位符实现动态上下文

注册业务相关的占位符，在所有日志中自动显示：

```cpp
#include "message/print.hpp"

void setup_logging() {
    // 注册版本信息占位符
    MES::fmt::register_placeholder("VERSION", []() { return "2.1.0"; });
    MES::fmt::register_placeholder("GIT_HASH", []() { return "abc123def"; });

    // 注册运行时上下文
    static std::string session_id = generate_session_id();
    MES::fmt::register_placeholder("SESSION", [&]() { return session_id; });
}

// 之后所有日志自动包含这些信息
void train() {
    LOG_INFO("[{SESSION}] 开始训练 v{VERSION} ({GIT_HASH})");
    // → "[sess_abc123] 开始训练 v2.1.0 (abc123def)"
}
```

### 模式 4: CLI 工具 + 桌面通知

```cpp
#include "message/print.hpp"
#include "message/notification.hpp"

int main(int argc, char* argv[]) {
    LOG_INFO("工具启动: {EXE_PATH}");
    LOG_INFO("系统: {SYSTEM_TYPE}, PID: {PID}");

    // 执行任务...
    bool success = run_task();

    // 任务完成通知
    if (success) {
        MES::notify("任务完成", "所有处理已完成");
    } else {
        MES::notification_config cfg;
        cfg.title = "任务失败";
        cfg.body  = "处理过程中出现错误";
        cfg.level = MES::notification_config::urgency::critical;
        MES::notification_manager::instance().notify(cfg);
    }

    return success ? 0 : 1;
}
```

### 模式 5: 分布式训练通信（Node 子系统）

```cpp
#include "message/node/node_handle.h"

// master 节点
message::node::node_handle master("master");
std::vector<float> all_grads;

for (int i = 0; i < num_workers; ++i) {
    auto topic = "gradients/worker_" + std::to_string(i);
    master.subscribe<std::vector<float>>(topic,
        [&all_grads, i](const std::vector<float>& g) {
            all_grads[i] = /* aggregate */;
        });
}
```

---

## 最佳实践

### 1. 日志级别使用规范

```cpp
// _inf: 程序生命周期关键事件
LOG_INFO("程序启动: {EXE_PATH}");
LOG_INFO("配置加载完成: {} 个文件", count);

// _log: 调试信息（默认关闭，需 set_log_enable(true)）
LOG_LOG("处理数据: batch={}, size={}", batch_id, data.size());

// _war: 非致命警告
LOG_WARN("配置文件缺失，使用默认值: {EXE_PATH}/default.json");
LOG_WARN("磁盘空间不足: 剩余 {} MB", free_mb);

// _err: 致命错误
LOG_ERROR("文件打开失败: {EXE_PATH}/data.csv");
LOG_ERROR("网络连接超时: {}", endpoint);
```

### 2. 内置占位符使用建议

```cpp
// ✅ 推荐：在程序启动时记录上下文
LOG_INFO("启动: {EXE_PATH}, 系统: {SYSTEM_TYPE}, PID: {PID}");

// ✅ 推荐：在错误日志中包含时间戳
LOG_ERROR("错误发生在 {TIMESTAMP}: {}", error_msg);

// ✅ 推荐：在调试日志中包含线程ID
LOG_LOG("线程 {TID} 处理任务 {}", TID, task_id);

// ❌ 避免：在高频日志中使用（每次调用都获取系统信息）
for (int i = 0; i < 10000; ++i) {
    LOG_LOG("处理 {}: {TIMESTAMP}", i);  // 每次都调用 time()
}
```

### 3. 自定义占位符最佳实践

```cpp
// ✅ 推荐：使用 lambda 捕获引用（延迟求值）
static int processed_count = 0;
MES::fmt::register_placeholder("PROCESSED", [&]() {
    return std::to_string(processed_count);
});

// ✅ 推荐：在程序初始化时注册一次
void init() {
    MES::fmt::register_placeholder("VERSION", []() { return MY_VERSION; });
    MES::fmt::register_placeholder("BUILD", []() { return MY_BUILD_TYPE; });
}

// ❌ 避免：重复注册同名占位符（后注册的覆盖前者）
```

### 4. 性能考虑

| 场景 | 建议 |
|------|------|
| 高频日志 (>1000/s) | 使用 `LOG_LOG`（默认关闭），避免不必要的格式化 |
| 内置占位符 | 仅在需要时使用，每次调用获取系统信息有开销 |
| 自定义占位符 | 使用引用捕获避免不必要的字符串拷贝 |
| 多线程输出 | print 内部已加锁，无需额外同步 |

### 5. 错误处理策略

```cpp
// 安全的格式化调用
try {
    LOG_INFO("处理: {}", risky_operation());
} catch (const std::exception& e) {
    // 格式化本身不会抛异常（安全降级）
    // 但参数求值可能抛异常
    LOG_ERROR("处理失败: {}", e.what());
}

// 占位符数量不匹配时的降级行为
LOG_INFO("a={}, b={}", only_one_arg);
// 输出: "a=1, b={} [MES::fmt::error] 格式字符串中'{}'数量多于参数数量"
// 程序继续运行，不崩溃
```

---

## 反模式 (Anti-patterns)

### ❌ 在高频循环中使用内置占位符

```cpp
// 错误：每次迭代都获取系统时间/路径
for (int i = 0; i < 100000; ++i) {
    LOG_LOG("处理 {}: {TIMESTAMP}, {PID}", i);  // 每次都调用 time() 和 GetProcessId()
}

// 正确：缓存系统信息或仅在关键点使用
LOG_INFO("开始批处理: {PID}");  // 仅记录一次
for (int i = 0; i < 100000; ++i) {
    LOG_LOG("处理 {}", i);  // 不使用内置占位符
}
```

### ❌ 忘记占位符数量匹配

```cpp
// 错误：格式字符串和参数数量不匹配
LOG_INFO("值: {}, 范围: [{}, {}]", value);  // 缺少 2 个参数

// 正确：确保数量匹配
LOG_INFO("值: {}, 范围: [{}, {}]", value, min_val, max_val);
```

### ❌ 在格式化字符串中使用花括号

```cpp
// 错误：JSON 格式中的花括号会被当作占位符
LOG_INFO("配置: {{\"key\": \"{}\"}}", value);  // 可能被误解析

// 正确：使用原始字符串或转义
std::string json = "{\"key\": \"" + value + "\"}";
LOG_INFO("配置: {}", json);
```

---

## 已知问题

### Core 子系统

| 问题 | 说明 | 状态 |
|------|------|------|
| `progress_bar` 在非 TTY 终端退化 | stdout 重定向到文件时 ANSI 序列原样输出 | 已实现 isTTY 检测 |
| `{SYSTEM_TYPE}` 在 Windows 版本有限 | 使用 IsWindows10OrGreater，无精确版本号 | 设计如此，未来可扩展 |
| `notification` macOS 无 urgency | `osascript` 不支持 urgency 参数 | 设计如此 |

### 路线图

```
短期
  ├── 自定义格式说明符支持（如 {:.2f}）
  ├── 占位符嵌套支持
  └── 编译期格式字符串校验

中期
  ├── std::format 后端可选
  ├── 占位符别名（如 {ts} → {TIMESTAMP}）
  └── 结构化日志输出（JSON 格式）

长期
  ├── 分布式日志聚合
  ├── 日志采样与过滤
  └── 性能分析集成
```

# Message 模块

## 模块概述

`message` 模块提供完整的消息输出解决方案，包含日志管理、控制台操作和进度条显示三大核心功能。模块设计遵循线程安全原则，支持异步日志写入和灵活的归档策略。

### 核心功能

- **日志系统**：支持多级别日志输出（INFO/LOG/WARN/ERROR），异步文件写入，自动归档和压缩
- **控制台管理**：UTF-8 编码支持，ANSI 颜色输出，光标位置控制，TTY 检测
- **进度条组件**：线程安全的进度显示，支持自定义刷新频率和自动完成

---

## 文件结构

| 文件 | 功能说明 |
|------|----------|
| `ansi.hpp` | ANSI 转义码定义，支持 16 色、256 色、RGB True Color 模式及光标控制 |
| `console.hpp` | 控制台管理类（单例模式），提供 UTF-8 设置、光标控制、TTY 检测等底层功能 |
| `log_archive_config.hpp` | 日志归档配置，定义归档触发条件、压缩方式、保留策略等 |
| `print.hpp` | 核心日志功能，提供格式化输出、异步日志文件管理、全局回调机制 |
| `progress_bar.hpp` | 进度条组件，支持多线程环境，可自定义刷新频率 |

---

## 依赖关系

```
config.hpp (外部依赖)
    │
    ├──→ console.hpp ──→ print.hpp ──→ progress_bar.hpp
    │        │              │
    │        ↓              ↓
    │    ansi.hpp    log_archive_config.hpp
    │
    └─────────────────────────────────────────
```

### 依赖说明

- `ansi.hpp`：无依赖，独立模块
- `console.hpp`：依赖 `ansi.hpp`、`config.hpp`
- `log_archive_config.hpp`：无依赖，独立配置模块
- `print.hpp`：依赖 `console.hpp`、`log_archive_config.hpp`、`config.hpp`
- `progress_bar.hpp`：依赖 `print.hpp`

---

## 使用示例

### 1. 日志输出

```cpp
#include <message/print.hpp>

int main() {
    // 初始化日志管理器（可选，使用默认配置）
    MES::init_log_manager();
    
    // 基本日志输出
    print(MES::_inf, "这是一条信息日志");
    print(MES::_log, "这是一条普通日志");
    print(MES::_war, "这是一条警告日志");
    print(MES::_err, "这是一条错误日志");
    
    // 指定行号输出
    print_at(5, MES::_inf, "输出到第 5 行");
    
    // 获取用户输入
    std::string name = input("请输入名称: ");
    
    return 0;
}
```

### 2. 自定义日志配置

```cpp
#include <message/print.hpp>

int main() {
    // 创建高性能配置
    MES::log_archive_config config = MES::log_archive_config::high_performance();
    
    // 自定义配置
    config.log_dir = "logs";
    config.max_file_size = 20 * 1024 * 1024;  // 20MB
    config.retention_days = 14;
    config.compression = MES::compression_type::gzip;
    
    // 使用自定义配置初始化
    MES::init_log_manager(config);
    
    print(MES::_inf, "日志将写入 logs 目录");
    
    return 0;
}
```

### 3. 进度条使用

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

### 4. ANSI 颜色输出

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

### 5. 控制台操作

```cpp
#include <message/console.hpp>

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

## 配置预设

`log_archive_config` 提供四种预设配置：

| 预设方法 | 说明 | 适用场景 |
|----------|------|----------|
| `default_config()` | 默认配置，10MB 文件大小，保留 30 天 | 一般应用 |
| `high_performance()` | 高性能配置，50MB 文件，减少刷新频率 | 高吞吐量场景 |
| `minimal()` | 最小配置，5MB 文件，保留 7 天 | 资源受限环境 |
| `debug_mode()` | 调试配置，100MB 文件，不自动删除 | 开发调试 |

---

## 注意事项

1. **线程安全**：所有输出操作均通过互斥锁保护，可在多线程环境使用
2. **TTY 检测**：模块自动检测终端是否支持 ANSI 转义码，不支持时自动禁用颜色
3. **异步写入**：日志默认采用异步写入，避免阻塞主线程
4. **自动归档**：支持按启动次数、文件大小、时间周期触发归档

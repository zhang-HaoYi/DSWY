# mylib message 模块

这是一个轻量级的C++消息处理库，提供了控制台输出、ANSI颜色编码、进度条显示、异步日志写入、日志归档等功能。

## 功能特性

- **ANSI颜色编码支持** - 使用ANSI转义码实现彩色控制台输出
- **控制台消息输出** - 统一的消息输出接口
- **打印工具** - 格式化输出工具，支持全局回调机制
- **进度条显示** - 控制台进度条组件，支持多线程环境
- **输出回调机制** - 可选的全局回调，在输出前监听内容
- **异步日志写入** - 后台线程处理日志文件写入，不阻塞主程序
- **日志归档机制** - 支持按次数和按大小两种归档触发方式
- **归档文件压缩** - 支持 gzip/zlib 压缩归档文件
- **自动清理策略** - 按数量或保留期限自动清理过期归档
- **分级日志** - 不同级别的日志写入对应文件
- **线程安全** - 支持多线程环境下的并发日志写入
- **可配置选项** - 支持自定义日志大小阈值、归档周期、压缩方式、保留期限等

## 文件说明

- `ASNI_Escape_code.h` - ANSI转义码定义和颜色支持（基础颜色代码定义）
- `console.h` - 控制台管理类（提供ANSI转义码支持、UTF-8设置、光标控制等底层功能）
- `log_archive_config.h` - 日志归档配置（归档触发方式、压缩类型、配置结构体）
- `message.h` - 消息处理类（**待废弃** - 功能已由console.h和print.h替代）
- `print.h` - 打印工具（提供格式化输出、行号指定输出，支持全局回调机制，包含日志文件管理功能）  
- `progress_bar.h` - 进度条组件（基于print.h实现的进度条显示，支持多线程环境）

## 废弃说明

`message.h` 文件已标记为待废弃，主要原因包括：

1. **功能重叠**：message类的功能与console.h和print.h存在大量重复
2. **设计冗余**：单例模式与其他类的实现方式不一致
3. **命名冲突**：print函数与print.h中的函数命名冲突
4. **维护复杂**：多个相似的类增加了代码维护成本

**推荐使用方式**：
- 直接使用 `console.h` 和 `print.h` 替代 `message.h`
- 保留 `message.h` 以确保向后兼容，但不再推荐新代码使用

## 使用示例

### 基本使用

```cpp
#include "message/console.h"
#include "message/print.h"
#include "message/progress_bar.h"

int main() {
    // 设置控制台颜色
    console.set_color(MES::ansi::green);
    std::cout << "Hello, World!" << std::endl;
    
    // 使用打印工具
    print(MES::_inf, "这是一条信息");
    print(MES::_log, "这是一条日志");
    print(MES::_war, "这是一个警告");
    print(MES::_err, "这是一个错误");
    
    // 显示进度条
    MES::ProgressBar bar("任务进度", 100);
    for (int i = 0; i <= 100; i++) {
        bar.update(i);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    
    return 0;
}
```

### 日志归档配置

```cpp
#include "message/print.h"
#include "message/log_archive_config.h"

int main() {
    // 创建自定义配置
    MES::log_archive_config config;
    config.log_dir = "log";                    // 日志目录（相对于程序所在目录）
    config.max_file_size = 10 * 1024 * 1024;   // 单文件最大10MB
    config.max_archive_count = 10;             // 每种类型保留10个归档
    config.retention_days = 30;                // 保留30天
    config.trigger = MES::archive_trigger::on_startup | MES::archive_trigger::on_size;
    config.compression = MES::compression_type::none;
    config.enable_timestamp_in_filename = true;
    config.enable_startup_count = true;
    
    // 初始化日志管理器
    MES::init_log_manager(config);
    
    // 正常使用日志
    print(MES::_inf, "程序启动");
    
    return 0;
}
```

### 预设配置

```cpp
// 默认配置（平衡性能和存储）
auto config = MES::log_archive_config::default_config();

// 高性能配置（大文件、少归档）
auto config = MES::log_archive_config::high_performance();

// 最小配置（小文件、短保留期）
auto config = MES::log_archive_config::minimal();

// 调试模式（大文件、多归档、永久保留）
auto config = MES::log_archive_config::debug_mode();
```

### 多线程进度条

```cpp
#include "message/print.h"
#include "message/progress_bar.h"
#include <thread>
#include <vector>

int main() {
    print(MES::_inf, "测试多个进度条并行");
    std::vector<std::thread> threads;
    
    for (int i = 0; i < 5; i++) {
        threads.emplace_back([i]() {
            MES::ProgressBar bar("进度条 " + std::to_string(i), 500);
            for (int j = 0; j <= 500; j++) {
                bar.update(j);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
    }
    
    for (auto& t : threads) {
        t.join();
    }
    
    print(MES::_inf, "多线程进度条测试完成");
    return 0;
}
```

### 回调功能使用示例

```cpp
#include "message/print.h"

void log_to_file(MES::print_type type, const std::string& message) {
    // 将输出内容记录到日志文件
    std::ofstream log_file("output.log", std::ios::app);
    log_file << message << std::endl;
}

int main() {
    // 设置全局输出回调
    MES::set_output_callback(log_to_file);
    
    // 所有输出都会自动调用回调
    print(MES::_inf, "这是一条信息");
    print(MES::_war, "这是一个警告");
    
    // 清除回调
    MES::set_output_callback(nullptr);
    
    return 0;
}
```

## 日志文件管理

### 日志目录结构

日志文件保存在程序所在目录的 `log` 文件夹内：

```
程序目录/
├── 程序.exe
└── log/
    ├── inf_2026-05-12.txt                 # 当日信息日志
    ├── log_2026-05-12.txt                 # 当日常规日志
    ├── war_2026-05-12.txt                 # 当日警告日志
    ├── err_2026-05-12.txt                 # 当日错误日志
    ├── inf_2026-05-11_14-30-45_0001.log   # 归档文件（含时间戳和启动次数）
    ├── log_manager.txt                    # 日志管理器内部日志
    └── startup_count.txt                  # 启动计数
```

### 文件命名格式

#### 日志文件命名
```
{类型}_{日期}.txt
```
- **类型**：`inf`、`log`、`war`、`err`
- **日期**：`YYYY-MM-DD` 格式

**示例**：`inf_2026-05-12.txt`

每天一个日志文件，达到 `max_file_size` 阈值后归档。

#### 归档文件命名
```
{类型}_{日期}_{时间}_{启动次数}.log
```
- **类型**：`inf`、`log`、`war`、`err`
- **日期**：`YYYY-MM-DD` 格式
- **时间**：`HH-MM-SS` 格式
- **启动次数**：4位数字，从0001开始

**示例**：`inf_2026-05-03_14-30-45_0001.log`

### 归档触发方式

1. **按次数归档** (`archive_trigger::on_startup`)
   - 每次程序启动时自动归档现有日志文件
   - 归档文件名包含时间戳和启动次数：`inf_2026-05-03_14-30-45_0001.log`

2. **按大小归档** (`archive_trigger::on_size`)
   - 当日志文件达到 `max_file_size` 阈值时自动归档
   - 后台线程定期检查文件大小

### 归档清理策略

- **按数量清理**：每种类型日志保留 `max_archive_count` 个归档
- **按时间清理**：删除超过 `retention_days` 天的归档文件
- 两种策略可同时启用，满足任一条件即删除

### 日志控制

- `MES::log_enable` - 控制 `_log` 级别的日志输出到控制台
- 其他级别的日志不受 `log_enable` 影响，始终输出到控制台
- 所有级别的日志都会写入对应文件，不受 `log_enable` 影响

## 配置选项说明

| 配置项 | 类型 | 默认值 | 说明 |
|--------|------|--------|------|
| `log_dir` | string | "log" | 日志目录名（相对于程序所在目录） |
| `max_file_size` | size_t | 10MB | 单个日志文件最大大小（字节） |
| `max_archive_count` | size_t | 10 | 每种类型日志保留的最大归档数量 |
| `retention_days` | int | 30 | 归档文件保留天数，0表示永久保留 |
| `trigger` | archive_trigger | on_startup \| on_size | 归档触发方式 |
| `compression` | compression_type | none | 压缩方式（none/gzip/zlib） |
| `enable_async_write` | bool | true | 是否启用异步写入 |
| `enable_timestamp_in_filename` | bool | true | 文件名是否包含日期（精确到天，每天一个日志文件） |
| `enable_startup_count` | bool | true | 归档文件名是否包含启动次数 |
| `check_interval_ms` | size_t | 5000 | 检查文件大小的间隔（毫秒） |
| `flush_interval_ms` | size_t | 1000 | 刷新日志到文件的间隔（毫秒） |
| `max_queue_size` | size_t | 10000 | 日志队列最大大小 |

## 迁移指南

### 从 message.h 迁移到新API

#### 原代码（使用message.h）：
```cpp
#include "message/message.h"

int main() {
    mes.EnableUTF8AndANSI();
    mes.print(_out, "Hello World");
    mes.set_log(true);
    return 0;
}
```

#### 新代码（推荐）：
```cpp
#include "message/console.h"
#include "message/print.h"

int main() {
    // 替代 EnableUTF8AndANSI()
    console.set_console_utf8();
    
    // 替代 mes.print(_out, "Hello World")
    print(MES::_inf, "Hello World");
    
    // 替代 mes.set_log(true)
    MES::log_enable = true;
    
    return 0;
}
```

## 编译要求

- C++20 或更高版本（使用了C++20的特性，如原子变量、filesystem库等）
- 支持ANSI转义码的终端（大多数现代终端都支持）

## API参考

### 回调机制

#### 全局变量
```cpp
inline std::function<void(MES::print_type, const std::string&)> output_callback = nullptr;
```
- 全局唯一的输出回调函数指针
- 初始值为 `nullptr`（禁用状态）

#### 回调注册函数
```cpp
inline void set_output_callback(std::function<void(MES::print_type, const std::string&)> callback);
```
- 设置/覆盖全局输出回调函数
- 传入 `nullptr` 可禁用回调
- 回调函数在持有 console 互斥锁期间调用，保证线程安全

#### 回调函数签名
```cpp
void callback(MES::print_type type, const std::string& message);
```
- `MES::print_type type`：当前输出的等级（_inf, _log, _war, _err）
- `const std::string& message`：已格式化完成的完整输出字符串

### 日志管理器 API

```cpp
// 初始化日志管理器
void MES::init_log_manager(const log_archive_config& config = log_archive_config::default_config());

// 强制归档
void MES::logFileManager.force_archive();

// 刷新日志队列
void MES::logFileManager.flush();

// 获取日志目录
std::string MES::logFileManager.get_log_dir();

// 获取启动次数
size_t MES::logFileManager.get_startup_count();
```

## 许可证

MIT License

## 贡献

欢迎提交Issue和Pull Request来改进这个库。

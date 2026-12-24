# print 模块手册

> 模块文件：`include/message/print.hpp`（声明，含 `input` 模板）+ `src/message/print.cpp`（实现）
> 职责：多级别格式化打印（`print`/`print_at`）、交互输入（`input`）、输出回调、异步日志文件管理与归档（`LogFileManager`）。
> 相关：[README.md](./README.md) · [console.md](./console.md)（输出锁/光标）· [log_archive_config.md](./log_archive_config.md)（配置）· [fmt/message_fmt.md](./fmt/message_fmt.md)（格式化引擎）· [api/message_api.md](./api/message_api.md)（模板重载/宏）

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

- 职责边界：格式化语法（`{}`/`{:spec}`）在 [fmt/message_fmt.md](./fmt/message_fmt.md)；本模块负责"打印到哪里、要不要落盘、按什么级别"。`api/message_api.h` 的 `print` 模板最终也落到本模块的全局 `::print`。
- 设计要点：
  1. 控制台输出与文件落盘解耦：控制台走 `std::cout`（TTY 时着色），落盘走 `LogFileManager` 异步队列。
  2. 全局输出回调（`set_output_callback`）可镜像所有打印，供 `/api/logs` 之类外部接口消费。
  3. 日志写入有多层"丢行防御"：单条写失败只跳过该条；`flush_queue` 先写成功才出队。

## 2. 引入方式与依赖

```cpp
#include "message/print.hpp"
```

内部引入：`console.hpp`、`log_archive_config.hpp`、`fmt/message_fmt.h`、`../config.hpp` 及标准库（`<mutex>/<sstream>/<thread>/<queue>/<fstream>/<filesystem>/<chrono>/<atomic>/<condition_variable>/…`）。实现文件 `src/message/print.cpp` 平台引入 Windows `<windows.h>`、macOS `<mach-o/dyld.h>`、Linux `<unistd.h>`。链接目标：`message` 基础库。

## 3. 类型定义

### 3.1 `enum MES::print_type`（无枚举名限定的普通枚举）

| 取值 | 说明 |
|---|---|
| `_inf` | 信息 |
| `_log` | 调试日志（默认只落盘不显示） |
| `_war` | 警告 |
| `_err` | 错误 |

字符串映射（`get_type_string`）：`"inf"/"log"/"war"/"err"`，其他返回 `"unknown"`；`string_to_type` 反向映射，**无法识别的字符串返回 `_inf`**。

### 3.2 `class MES::LogFileManager`（`MYLIB_API`）内部结构（私有）

| 结构 | 字段 | 说明 |
|---|---|---|
| `LogEntry` | `type`、`content`、`timestamp` | 队列中的一条日志 |
| `ArchiveInfo` | `path`、`type_str`、`creation_time`、`startup_number` | 归档清理时的描述 |

## 4. API 参考

### 4.1 全局开关与状态

```cpp
MYLIB_API bool get_log_enable();
MYLIB_API void set_log_enable(bool enable);
MYLIB_API bool& get_thread_id_enable();   // 默认 true：打印前缀带 [thread_id]
MYLIB_API bool& get_is_TTY();
MYLIB_API uint64_t& get_count();          // 已输出行计数
MYLIB_API uint64_t& get_cursor_pos();     // 当前光标行
```

| 事实 | 说明 |
|---|---|
| `_log` 的控制台显示 | 只有 `get_log_enable()==true` 才显示（否则 `make_print_string` 返回空串） |
| `_inf/_war/_err` 的落盘 | 只有 `get_log_enable()==true` 才落盘（见 §5 落盘矩阵） |
| 内存序 | `set/get_log_enable` 用 `relaxed` 原子操作 |

### 4.2 输出回调

```cpp
MYLIB_API void set_output_callback(std::function<void(MES::print_type, const std::string&)> callback);
MYLIB_API std::function<void(MES::print_type, const std::string&)>& get_output_callback();
```

回调在控制台写出前被调用，参数为 `(type, 已格式化且含 ANSI 的整行)`。⚠️ 回调**在持有 `get_console().get_mutex()` 期间执行**（`print` 的锁范围内），回调里不要再调 `print`（会死锁），也不要长时间阻塞。

### 4.3 `LogFileManager`

```cpp
explicit LogFileManager(const log_archive_config& config = log_archive_config::default_config());
~LogFileManager();                       // 调 stop()
void initialize();
void stop();
void add_log(print_type type, const std::string& log_str);
void set_config(const log_archive_config& config);
const log_archive_config& get_config() const;
std::string get_log_dir() const;
size_t get_startup_count() const;
void force_archive();
void flush();
void close_all_files();
```

`initialize()` 流程（与实现一致）：
1. `determine_log_directory()`：日志目录 = 可执行文件所在目录 + `config.log_dir`；取不到可执行路径则用当前工作目录。
2. 创建目录；截断清空内部管理日志 `log_manager.txt`。
3. 读 `startup_count.txt`，自增并保存；若 `trigger` 含 `on_startup` 则归档 4 个类型（`inf/log/war/err`）的上一会话文件。
4. `clean_old_archives()`（按数量/天数清理 `.log`/`.log.gz` 归档）。
5. `enable_async_write` → 启动写线程；`trigger` 含 `on_size` → 启动大小监控线程。

`add_log(type, str)`：首次调用自动 `initialize()`；队列满（≥ `max_queue_size`）先丢最旧一条再入队。

| 方法 | 行为要点 |
|---|---|
| `stop()` | `running_` 置 false → 唤醒两个线程并 join → `flush_queue()` 剩余日志 → 关闭全部文件句柄；幂等（`running_.exchange` 已 false 时直接返回） |
| `force_archive()` | 立即 `archive_all_logs_on_startup()` + `clean_old_archives()` |
| `flush()` | `flush_queue()` 后逐个 `flush` 持久句柄 |

日志行格式：`[YYYY-MM-DD HH:MM:SS] <content>\r\n`（时间取入队时刻；单次 `write` 写入整行）。
文件名：`enable_timestamp_in_filename` 时 `<type>_YYYY-MM-DD.txt`，否则 `<type>.txt`；按类型各一个持久句柄（`get_or_create_file`）。

### 4.4 全局日志管理器

```cpp
MYLIB_API LogFileManager& get_log_file_manager();   // 进程级单例
MYLIB_API void init_log_manager(const log_archive_config& config = log_archive_config::default_config());
```

### 4.5 行格式化

```cpp
MYLIB_API void make_print_string(print_type type, std::string& out_str, std::ostringstream& oss);
```

处理流程（与实现一致）：
1. 按 `get_thread_id_enable()` 加 `[thread_id] ` 前缀。
2. TTY 时着色拼接：`_inf` 绿色、`_log` 黄色、`_war` 黄色（后缀复位）、`_err` 红色；非 TTY 只拼 `|INF|` 等前缀。
3. `_log` 且 `!get_log_enable()` → `oss.str("")`（什么都不输出）。
4. 不支持的 `type` → `throw std::runtime_error("不支持的输出类型！")`。

### 4.6 打印（全局函数，非 `MES` 成员）

```cpp
MYLIB_API unsigned int print(MES::print_type type, std::string str, bool is_internal = false);
MYLIB_API unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal = false);
MYLIB_API std::string input(std::string prompt = "");
```

`print(type, str, is_internal)` 流程（与实现一致）：
1. `is_internal==false` 时锁 `get_console().get_mutex()`。
2. 阶段 1：`MES::fmt::replace_placeholders(str)` 展开内置占位符。
3. `make_print_string` 生成控制台行；捕获 `std::runtime_error` 时改打 `|ERR|` 错误行并返回。
4. 控制台行非空时：先触发输出回调，再 `std::cout.write` + flush。
5. 落盘：`type == _log || get_log_enable()` 时剥离 ANSI 序列，按 `[thread_id] |TAG|内容` 交给 `add_log`。
6. 更新 `count/cursor_pos`（仅 `get_log_enable()` 为真时推进），返回 `cursor_pos`（`unsigned int` 截断）。
7. 行计数接近 `UINT64_MAX` 时打一次黄色警告；溢出归零时打一次警告。

`print_at(row, type, str, is_internal)` 流程（与实现一致）：
1. 占位符展开后，若 `row > get_count()`：移动光标到当前行、打 `|ERR| MES::print_at() 行号超出范围！`，再按普通 `print` 输出内容，返回当前 `cursor_pos`。
2. 否则 `save_cursor_pos` → `set_cursor_pos(row, 0)` → 输出（含回调与落盘）→ `restore_cursor_pos`，返回 `row`。

`input(prompt)`：prompt 非空时持控制台锁写 `prompt` + `>`，然后 `std::getline(std::cin, …)` 返回整行。

### 4.7 `input` 模板重载（头文件内）

| 签名 | 行为 |
|---|---|
| `template<typename... Args> std::string input(const std::string& fmt_str, const Args&... args)` | 先 `MES::fmt::format_with_placeholders` 生成提示，再读一行（SFINAE：至少 1 个参数） |
| `template<typename... Args> std::string input(const char* fmt_str, const Args&... args)` | 同上，`const char*` 版 |
| `template<typename T> T input(const std::string& prompt = "")` | 读一行后 `istringstream >> T` 转换返回（默认构造 `T value{}`；转换失败返回默认值） |
| `template<typename T> T input(const char* prompt)` | 同上 |
| `template<typename... Args> void input(const std::string& prompt, Args&... args)` | 读一行，按空格分隔折叠 `iss >> ... >> args` 依次填充 |
| `template<typename... Args> void input(const char* prompt, Args&... args)` | 同上 |
| `template<typename T, typename... Args> T input(const std::string& fmt_str, const Args&... args)` | 格式化提示 + 转换为 `T` |

## 5. 行为详解

### 5.1 控制台 / 落盘矩阵

| `type` | 控制台显示条件 | 落盘条件 |
|---|---|---|
| `_inf` / `_war` / `_err` | 总是（TTY 时着色） | `get_log_enable()==true` |
| `_log` | `get_log_enable()==true` | 总是 |

### 5.2 归档链路

| 失败点 | 处理 | 附带日志 |
|---|---|---|
| `initialize` 任意异常 | 中止本次初始化 | `log_manager.txt`："初始化失败: …" |
| 单条 `write_log_to_file` 抛异常 | 跳过该条，写线程继续 | "写日志失败(跳过该条): …" |
| `flush_queue` 写队首失败 | 该条**保留在队列**，break 等下次重试 | "flush 写日志失败(保留该条): …" |
| `get_or_create_file` 打不开文件 | 返回 `nullptr`，该条不落盘 | "无法打开日志文件: …" |
| size 监控检查异常 | 监控线程不退出 | "size 监控检查异常: …" |
| 归档 rename/压缩失败 | 跳过该文件 | "归档失败: …" |

其他要点：
- **锁序**：`queue_mutex_ → file_mutex_` 单向，不可反向；`check_and_archive_by_size` 自身不持 `file_mutex_`（修复过递归死锁）。
- **行序**：`flush_queue` 整段持 `queue_mutex_`，与写线程批量出队互斥，不会行序倒置。
- 归档候选严格匹配 `type.txt` 或 `type_YYYY-MM-DD.txt`，`log_manager.txt` 不会被误归档；空文件直接删除。
- `compress_file` ⚠️ 名为压缩，实为 `output << input.rdbuf()` 流复制，`gzip/zlib` 只改归档后缀为 `.log.gz`，**内容未压缩**。
- `archive_trigger::on_time` 位无实现（见 [log_archive_config.md §5](./log_archive_config.md)）。

### 5.3 并发与内存

| 事项 | 事实 |
|---|---|
| `print` 互斥 | 非 internal 时独占控制台锁；输出回调也在锁内执行 |
| `add_log` 并发 | `queue_mutex_` 保护；写线程 `flush_interval_ms` 批量刷 |
| `get_count/get_cursor_pos` | 返回静态引用，外部可直接改写；⚠️ 无原子保护 |
| `detail::get_executable_path()` | 平台 API 获取可执行文件路径；失败返回空 path |

## 6. 完整示例

```cpp
#include "message/print.hpp"
#include "message/api/message_api.h"

int main() {
    // ① 配置并启动日志管理器（异步写 + 启动/大小归档）
    MES::init_log_manager(MES::log_archive_config::default_config());

    // ② 级别打印与格式化（{} 位置参数 + 内置占位符）
    print(MES::_inf, "启动于 {TIMESTAMP}，PID={PID}");
    LOG_INFO("sum={}", 42);

    // ③ 输出回调镜像
    MES::set_output_callback([](MES::print_type t, const std::string& line) {
        // ⚠️ 回调内不要再调 print（持锁期间回调）
        (void)t; (void)line;
    });
    print(MES::_war, "这行会被回调镜像");

    // ④ 交互输入（类型转换）
    int age = input<int>("请输入年龄: ");
    print(MES::_inf, "age={}", age);

    MES::get_log_file_manager().stop();   // ⑤ 确保队列落盘
}
```

预期输出（示意）：

```text
[140234567890] |INF| 启动于 2026-12-24 10:00:00，PID=12345
[140234567890] |INF| sum=42
[140234567890] |WAR| 这行会被回调镜像
请输入年龄: >30
[140234567890] |INF| age=30
```

## 7. 常见问题

**为什么 `_log` 打不出来？**
结论：`_log` 的控制台输出被 `get_log_enable()` 门控（默认 `false`），但它**总是落盘**。要显示就 `MES::set_log_enable(true)`；反过来 `_inf/_war/_err` 想落盘也靠同一个开关。依据：`make_print_string` 的 `_log` 分支与 `print` 的落盘条件（见 §5.1 矩阵）。

**`print_at` 传了行号为什么输出在别处？**
结论：`row` 必须 ≤ 已输出行数 `get_count()`；超范围会先打一行 `MES::print_at() 行号超出范围！` 再退化为普通追加输出。正确写法：

```cpp
unsigned int row = print(MES::_inf, "第一行");  // 记录行号
print_at(row, MES::_inf, "覆盖第一行");        // row 有效
```

**日志文件为什么没按天滚动？**
结论：文件名带日期只是命名约定；真正滚动靠 `on_startup`/`on_size` 触发的归档。跨天后写线程持有旧句柄，`close_expired_handles` 检测到"当前名"文件不存在时才关闭旧句柄并按新日期重建（`enable_timestamp_in_filename=true` 时）。

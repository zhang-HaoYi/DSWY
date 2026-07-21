# Core 抽象 API

## 概述

Core 子系统提供终端输出、控制台管理、格式化打印和日志归档功能。所有组件无需外部依赖即可编译使用（仅 STL + C++20）。

---

## 1. ansi — ANSI 转义序列

**文件**: `include/message/ansi.hpp`
**命名空间**: `ansi`
**类型**: 仅头文件 (header-only)，constexpr 常量

### 颜色常量

```cpp
namespace ansi {
    // 前景色
    inline constexpr auto black   = "\033[30m";
    inline constexpr auto red     = "\033[31m";
    inline constexpr auto green   = "\033[32m";
    inline constexpr auto yellow  = "\033[33m";
    inline constexpr auto blue    = "\033[34m";
    inline constexpr auto magenta = "\033[35m";
    inline constexpr auto cyan    = "\033[36m";
    inline constexpr auto white   = "\033[37m";

    // 亮色前景
    inline constexpr auto bright_red     = "\033[91m";
    inline constexpr auto bright_green   = "\033[92m";
    // ...

    // 背景色
    inline constexpr auto bg_black  = "\033[40m";
    inline constexpr auto bg_red    = "\033[41m";
    // ...
}
```

### 样式常量

```cpp
namespace ansi {
    inline std::string reset      = "\033[0m";
    inline constexpr auto bold       = "\033[1m";
    inline constexpr auto dim        = "\033[2m";
    inline constexpr auto italic     = "\033[3m";
    inline constexpr auto underline  = "\033[4m";
    inline constexpr auto blink      = "\033[5m";
    inline constexpr auto reverse    = "\033[7m";
    inline constexpr auto hidden     = "\033[8m";
    inline constexpr auto strikethrough = "\033[9m";
}
```

### 256色与RGB

```cpp
namespace ansi {
    [[nodiscard]] inline std::string color_256(unsigned int index);
    [[nodiscard]] inline std::string bg_color_256(unsigned int index);
    [[nodiscard]] inline std::string true_color(unsigned char r, unsigned char g, unsigned char b);
    [[nodiscard]] inline std::string bg_true_color(unsigned char r, unsigned char g, unsigned char b);
}
```

### 使用示例

```cpp
std::cout << ansi::bold << ansi::red << "ERROR: " << ansi::reset << "something failed\n";
std::cout << ansi::color_256(196) << "256色红色" << ansi::reset << "\n";
std::cout << ansi::true_color(255, 128, 0) << "橙色文字" << ansi::reset << "\n";
```

---

## 2. print — 格式化打印

**文件**: `include/message/print.hpp` + `src/message/print.cpp`
**命名空间**: 全局（自由函数）+ `MES`（内部）
**类型**: 头文件 + 源文件

### 基础函数

```cpp
// 基本输出（自动替换内置占位符）
unsigned int print(MES::print_type type, std::string str, bool is_internal = false);

// 指定行号输出
unsigned int print_at(unsigned int row, MES::print_type type, std::string str, bool is_internal = false);

// 获取用户输入
std::string input(std::string prompt = "");

// 格式化输入提示（{} 占位符 + 内置占位符）
template<typename... Args>
std::string input(const std::string& fmt_str, const Args&... args);

template<typename... Args>
std::string input(const char* fmt_str, const Args&... args);
```

### 日志级别

```cpp
namespace MES {
    enum print_type {
        _inf,   // 信息
        _log,   // 调试（需 set_log_enable(true)）
        _war,   // 警告
        _err    // 错误
    };
}
```

### 格式化 print 重载（{} 占位符）

**文件**: `include/message/api/message_api.h`

```cpp
// 多参数版本（{} 占位符 + 内置占位符）
template<typename... Args>
unsigned int print(MES::print_type type, const std::string& fmt_str, const Args&... args);

template<typename... Args>
unsigned int print(MES::print_type type, const char* fmt_str, const Args&... args);
```

### 格式化 input 重载（{} 占位符）

**文件**: `include/message/print.hpp`

```cpp
// 多参数版本（{} 占位符 + 内置占位符）
template<typename... Args>
std::string input(const std::string& fmt_str, const Args&... args);

template<typename... Args>
std::string input(const char* fmt_str, const Args&... args);
```

### scanf 风格 input（类型限定占位符）

**文件**: `include/message/print.hpp` + `src/message/print.cpp`

```cpp
// scanf 风格输入（支持 {int}, {float}, {string} 等类型限定符）
template<typename... Args>
void input(const std::string& fmt_str, Args&... args);

template<typename... Args>
void input(const char* fmt_str, Args&... args);
```

支持的类型限定符：

| 占位符 | 说明 | 对应类型 |
|--------|------|----------|
| `{int}` 或 `{d}` | 整数 | `int` |
| `{float}` 或 `{f}` | 单精度浮点数 | `float` |
| `{double}` 或 `{lf}` | 双精度浮点数 | `double` |
| `{string}` 或 `{s}` | 字符串 | `std::string` |
| `{char}` 或 `{c}` | 字符 | `char` |
| `{bool}` | 布尔值（0/1） | `bool` |
| `{hex}` 或 `{x}` | 十六进制整数 | `int`（以十六进制读取） |
| `{oct}` 或 `{o}` | 八进制整数 | `int`（以八进制读取） |

### 内置占位符

所有 `print()` 调用（包括基础版本）自动替换以下内置占位符：

| 占位符 | 说明 | 示例输出 |
|--------|------|----------|
| `{EXE_PATH}` | 可执行文件所在目录 | `C:/project/build/bin` |
| `{SYSTEM_TYPE}` | 操作系统类型和版本 | `Windows 10.0.19045` |
| `{DATE}` | 当前日期（YYYY-MM-DD） | `2026-06-24` |
| `{TIME}` | 当前时间（HH:MM:SS） | `10:30:00` |
| `{TIMESTAMP}` | 日期+时间 | `2026-06-24 10:30:00` |
| `{PID}` | 进程ID | `12345` |
| `{TID}` | 线程ID | `67890` |

### 便捷宏

```cpp
LOG_INFO(...)    // 等价于 ::print(MES::_inf, __VA_ARGS__)
LOG_LOG(...)     // 等价于 ::print(MES::_log, __VA_ARGS__)
LOG_WARN(...)    // 等价于 ::print(MES::_war, __VA_ARGS__)
LOG_ERROR(...)   // 等价于 ::print(MES::_err, __VA_ARGS__)
```

### 使用示例

```cpp
// 基本输出（内置占位符自动替换）
print(MES::_inf, "程序启动, PID={PID}");
print(MES::_war, "系统: {SYSTEM_TYPE}");

// {} 格式化
int a = 10, b = 20;
print(MES::_inf, "a+b={}", a + b);
print(MES::_inf, "a={}, b={}, c={}", 1, 2.5, "hello");

// 混合使用
print(MES::_inf, "系统:{SYSTEM_TYPE}, 值:{}", 42);

// 便捷宏
LOG_INFO("值: {}", 100);
LOG_ERROR("文件不存在: {EXE_PATH}/data.txt");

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
```

### 安全降级

```cpp
// {} 多于参数 → 附加错误提示
print(MES::_inf, "a={}, b={}", 1);
// 输出: "a=1, b={} [MES::fmt::error] 格式字符串中占位符数量多于参数数量"

// 参数多于 {} → 附加警告提示
print(MES::_inf, "a={}", 1, 2, 3);
// 输出: "a=1 [MES::fmt::warning] 多余的参数被忽略"
```

### 线程安全

内部使用 `std::mutex` 保护 stdout 写入，多线程并发调用不会交错输出。

---

## 3. fmt — 格式化引擎

**文件**: `include/message/fmt/message_fmt.h` + `src/message/format_engine.cpp`
**命名空间**: `MES::fmt`

### 核心函数

```cpp
namespace MES::fmt {

    // 替换字符串中的所有已注册内置占位符
    std::string replace_placeholders(const std::string& input);

    // 两阶段格式化：先内置占位符，再 {} 参数
    template<typename... Args>
    std::string format_with_placeholders(const std::string& fmt_str, const Args&... args);

    // {} 和 {:spec} 位置参数格式化（递归变参模板）
    template<typename... Args>
    std::string format(const std::string& fmt_str, const Args&... args);

    // 将单个参数转换为字符串
    template<typename T>
    std::string to_string_single(const T& value);

    // 🔹 新增：按格式说明符格式化单个值
    template<typename T>
    std::string format_single(const T& value, const std::string& spec);

    // 🔹 新增：解析格式说明符字符串
    FormatSpec parse_format_spec(const std::string& spec);

}
```

### 格式说明符 {:spec} 支持（v1.9.0 新增）

`{:spec}` 格式说明符语法（Python 子集）：

```
{[[align]][width][.precision][type]}
```

| 部分        | 说明                | 值                     |
|------------|---------------------|------------------------|
| `align`    | 对齐方式             | `<` 左 / `>` 右 / `^` 居中 |
| `width`    | 最小宽度（空格填充）  | 正整数                 |
| `.precision` | 浮点小数位数       | `.` + 正整数           |
| `type`     | 格式类型（保留扩展）  | `f` (fixed-point)      |

**默认对齐**：数字右对齐，字符串左对齐。

**使用示例**：

```cpp
// 整数右对齐
print(MES::_inf, "Batch [{:>3}]", 1);
// → "Batch [  1]"

// 浮点精度
print(MES::_inf, "Loss {:.4f}", 3.1415926);
// → "Loss 3.1416"

// 宽度 + 精度
print(MES::_inf, "Fwd {:5.2f}s  Bwd {:5.2f}s", 0.1234, 0.5678);

// 混合 {} 和 {:spec}
print(MES::_inf, "Batch [{:>3}/{}]  Loss {:.4f}", 1, 100, 0.5678);

// 左对齐
print(MES::_inf, "x={:<5}x", 123);
// → "x=123  x"

// 空说明符 {:} 退化 {}
print(MES::_inf, "val={:}", 42);
// → "val=42"
```

### 自定义占位符注册

```cpp
namespace MES::fmt {
    // 注册自定义占位符
    void register_placeholder(const std::string& name, PlaceholderResolver resolver);

    // 获取所有已注册占位符
    const std::map<std::string, PlaceholderResolver>& get_placeholders();
}
```

### 使用示例

```cpp
// 注册自定义占位符
MES::fmt::register_placeholder("BUILD", []() { return "v1.2.3"; });
MES::fmt::register_placeholder("GIT_HASH", []() { return "abc123"; });

// 使用
print(MES::_inf, "版本:{BUILD}, 提交:{GIT_HASH}, PID:{PID}");
// → "版本:v1.2.3, 提交:abc123, PID:12345"

// 直接使用格式化函数
std::string result = MES::fmt::format("值={}", 42);  // "值=42"
std::string result2 = MES::fmt::replace_placeholders("路径:{EXE_PATH}");  // "路径:C:/..."
```

### 支持的参数类型

| 类型 | 示例 |
|------|------|
| `int`, `long`, `float`, `double` | `format("x={}", 42)` |
| `bool` | `format("flag={}", true)` → `"flag=true"` |
| `char` | `format("ch={}", 'A')` → `"ch=A"` |
| `std::string` | `format("name={}", std::string("Bob"))` |
| `const char*` | `format("msg={}", "hello")` |
| 任何 `operator<<` 类型 | `format("obj={}", my_obj)` |

---

## 4. console — 控制台管理

**文件**: `include/message/console.hpp` + `src/message/console.cpp`
**命名空间**: `MES`
**类型**: 单例类

### API

```cpp
class console_manager {
public:
    static console_manager& get_instance();

    std::mutex& get_mutex();
    void set_console_utf8();
    void check_TTY();
    bool is_TTY_available() const;

    void set_color(std::string_view color = ansi::reset, bool is_internal = false);
    void set_bg_color(std::string_view color = ansi::reset, bool is_internal = false);
    void clear_screen(bool is_internal = false);

    void set_cursor_pos(int x, int y = 0, bool is_internal = false);
    void move_cursor(int x, int y = 0, bool is_internal = false);
    void cursor_back_to_line_head(bool is_internal = false);
    void save_cursor_pos(bool is_internal = false);
    void restore_cursor_pos(bool is_internal = false);
};

// 便捷函数
console_manager& get_console();
```

### 使用示例

```cpp
auto& console = MES::get_console();
console.set_console_utf8();

if (console.is_TTY_available()) {
    console.set_color(ansi::cyan);
    std::cout << "支持 ANSI 颜色" << std::endl;
    console.set_color(ansi::reset);
}

console.save_cursor_pos();
console.set_cursor_pos(10, 0);
std::cout << "第 10 行输出" << std::endl;
console.restore_cursor_pos();
```

---

## 5. log_archive_config — 日志归档

**文件**: `include/message/log_archive_config.hpp`
**命名空间**: `MES`
**类型**: 结构体

### API

```cpp
struct log_archive_config {
    std::string log_dir = "log";
    size_t max_file_size = 10 * 1024 * 1024;
    size_t max_archive_count = 10;
    int retention_days = 30;

    archive_trigger trigger = archive_trigger::on_startup | archive_trigger::on_size;
    compression_type compression = compression_type::none;

    bool enable_async_write = true;
    bool enable_timestamp_in_filename = true;
    bool enable_startup_count = true;

    // 预设配置
    static log_archive_config default_config();
    static log_archive_config high_performance();
    static log_archive_config minimal();
    static log_archive_config debug_mode();
};
```

---

## 6. notification — 桌面通知

**文件**: `include/message/notification.hpp` + `src/message/notification.cpp`
**命名空间**: `MES`
**类型**: 单例类

### API

```cpp
struct notification_config {
    std::string title;
    std::string body;
    std::string app_name = "My_lib";
    std::string icon_path;
    enum class urgency { low, normal, critical } level = urgency::normal;
    unsigned timeout_ms = 5000;
};

class notification_manager {
public:
    static notification_manager& instance();
    bool notify(const notification_config& config);
    bool notify(std::string_view title, std::string_view body,
                notification_config::urgency = notification_config::urgency::normal);
    static bool is_available() noexcept;
    static std::string_view backend_name() noexcept;
    void set_silent(bool silent) noexcept;
    bool is_silent() const noexcept;
};

// 便捷函数
bool notify(std::string_view title, std::string_view body);
```

### 使用示例

```cpp
// 便捷接口
MES::notify("下载完成", "文件已保存到 D:/output/");

// 完整配置
MES::notification_config cfg;
cfg.title      = "训练进度";
cfg.body       = "Epoch 50/100 完成";
cfg.level      = MES::notification_config::urgency::critical;
cfg.timeout_ms = 10000;
MES::notification_manager::instance().notify(cfg);
```

---

## 7. 错误处理

| 场景 | 处理方式 |
|------|----------|
| {} 数量多于参数 | 附加 `[MES::fmt::error]` 提示 |
| 参数多于 {} 数量 | 附加 `[MES::fmt::warning]` 提示 |
| 桌面通知不可用 | `notify()` 返回 `false` |
| 控制台不可用 | 操作静默忽略 |
| 输出失败 | 静默忽略（不终止程序） |

所有格式化错误均采用安全降级，不崩溃不抛异常。

---

## 8. 测试

### test_message.cpp — 基本功能

```bash
./build/examples/Debug/example_message.exe
```

### test_message_fmt.cpp — 格式化与分层架构（27项测试）

覆盖：
1. 内置占位符替换（7个占位符）
2. {} 位置参数格式化（多种类型）
3. 两阶段处理（内置占位符 + {} 参数）
4. 安全降级（数量不匹配）
5. 自定义占位符注册
6. 便捷宏
7. 旧接口兼容
8. print 模板重载

```bash
./build/examples/Debug/test_message_fmt.exe
```

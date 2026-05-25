# mylib message 模块

这是一个轻量级的C++消息处理库，提供了控制台输出、ANSI颜色编码、进度条显示等功能。

## 功能特性

- **ANSI颜色编码支持** - 使用ANSI转义码实现彩色控制台输出
- **控制台消息输出** - 统一的消息输出接口
- **打印工具** - 格式化输出工具，支持全局回调机制
- **进度条显示** - 控制台进度条组件
- **输出回调机制** - 可选的全局回调，在输出前监听内容

## 文件说明

- `ASNI_Escape_code.h` - ANSI转义码定义和颜色支持（基础颜色代码定义）
- `console.h` - 控制台管理类（提供ANSI转义码支持、UTF-8设置、光标控制等底层功能）
- `message.h` - 消息处理类（**待废弃** - 功能已由console.h和print.h替代）
- `print.h` - 打印工具（提供格式化输出、行号指定输出，支持全局回调机制）  
- `progress_bar.h` - 进度条组件（基于print.h实现的进度条显示）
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

```cpp
#include "message/console.h"
#include "message/print.h"
#include "message/progress_bar.h"

int main() {
    // 设置控制台颜色
    Console::setColor(ConsoleColor::GREEN);
    Console::println("Hello, World!");
    
    // 使用打印工具
    Print::printf("Number: %d, String: %s\n", 42, "test");
    
    // 显示进度条
    ProgressBar bar(100);
    for (int i = 0; i <= 100; i++) {
        bar.update(i);
        Sleep(50); // 模拟工作
    }
    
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
    print(_inf, "Hello World");
    
    // 替代 mes.set_log(true)
    log_enable = true;
    
    return 0;
}
```

## 编译要求

- C++11 或更高版本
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

## 许可证

MIT License

## 贡献

欢迎提交Issue和Pull Request来改进这个库。
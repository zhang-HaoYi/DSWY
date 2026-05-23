# argparse 模块

## 概述

argparse 是一个 header-only 的命令行参数解析库，功能接近 Python 标准库中的 argparse 模块。它提供了一种简洁、灵活的方式来解析命令行参数，支持位置参数、可选参数、布尔开关等功能。

## 特性

- **header-only**：所有代码包含在一个头文件中，无需编译
- **支持位置参数**：如 `./program input.txt`
- **支持可选参数**：
  - 长选项（`--input file.txt`）
  - 短选项（`-i file.txt`）
  - 布尔开关（`--verbose`）
- **支持参数类型**：至少支持 `std::string` 和 `int`
- **支持默认值**：为参数设置默认值
- **支持必填参数**：标记参数为必填
- **自动生成帮助信息**：响应 `-h` 或 `--help`
- **错误处理**：当用户提供无效参数时，打印错误信息并退出

## 安装

将 `argparse.hpp` 文件复制到你的项目中，然后在代码中包含它：

```cpp
#include "argparse/argparse.hpp"
```

## 使用示例

```cpp
#include "argparse/argparse.hpp"

int main(int argc, char* argv[]) {
    argparse::ArgumentParser parser("MyProgram");
    parser.set_description("A sample program.");
    
    // 添加位置参数
    parser.add_argument("filename", "Input file path").set_required(true);
    
    // 添加带类型和默认值的选项
    parser.add_argument("--count", "-c").set_type<int>().set_default(1);
    
    // 添加布尔开关
    parser.add_argument("--verbose", "-v").set_help("Enable verbose output").set_boolean();
    
    try {
        auto args = parser.parse_args(argc, argv);
        std::string file = args.get<std::string>("filename");
        int count = args.get<int>("count");
        bool verbose = args.has("verbose");
        
        // 使用解析的参数
        // ...
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}
```

## API 参考

### ArgumentParser 类

- **ArgumentParser(const std::string& prog_name)**：创建一个参数解析器，指定程序名称
- **void set_description(const std::string& description)**：设置程序描述
- **Argument& add_argument(const std::string& name, const std::string& short_name = "")**：添加参数
- **Args parse_args(int argc, char* argv[])**：解析命令行参数
- **Args parse_args(const std::vector<std::string>& args)**：解析字符串向量形式的参数
- **void print_help()**：打印帮助信息

### Argument 类

- **Argument& set_required(bool required)**：设置参数是否必填
- **Argument& set_help(const std::string& help)**：设置参数帮助信息
- **template <typename T> Argument& set_type()**：设置参数类型
- **template <typename T> Argument& set_default(const T& default_value)**：设置参数默认值
- **Argument& set_boolean()**：将参数设置为布尔开关

### Args 类

- **template <typename T> T get(const std::string& name)**：获取参数值
- **bool has(const std::string& name)**：检查参数是否存在（用于布尔开关）

## 注意事项

- 位置参数必须在选项之前指定
- 长选项以 `--` 开头，短选项以 `-` 开头
- 布尔开关不需要值，存在即为 true
- 当参数解析失败时，会抛出异常
- 支持通过 `-h` 或 `--help` 查看帮助信息

# argparse 模块

## 模块概述

argparse 是一个轻量级的命令行参数解析库，提供类似 Python argparse 的 API 风格。支持位置参数、选项参数（长选项/短选项）、默认值设置、必选参数检查、布尔标志以及自动生成帮助信息等功能。

## 文件结构

```
argparse/
├── argparse.hpp    # 命令行参数解析器头文件
└── README.md       # 本文档
```

## 使用示例

### 基本用法

```cpp
#include "argparse.hpp"

int main(int argc, char* argv[]) {
    argparse::ArgumentParser parser("MyProgram");
    parser.set_description("一个示例程序。");
    
    parser.add_argument("filename").set_required(true).set_help("输入文件路径");
    parser.add_argument("--count", "-c").set_type<int>().set_default(1).set_help("计数器");
    parser.add_argument("--verbose", "-v").set_boolean().set_help("启用详细输出");
    
    try {
        auto args = parser.parse_args(argc, argv);
        
        std::string file = args.get<std::string>("filename");
        int count = args.get<int>("count");
        bool verbose = args.has("verbose");
        
        std::cout << "文件: " << file << std::endl;
        std::cout << "计数: " << count << std::endl;
        std::cout << "详细模式: " << (verbose ? "是" : "否") << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "错误: " << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}
```

### 定义参数

```cpp
argparse::ArgumentParser parser("app");

parser.add_argument("input")                        // 位置参数
    .set_required(true)
    .set_help("输入文件");

parser.add_argument("--output", "-o")               // 长选项 + 短选项
    .set_default(std::string("out.txt"))
    .set_help("输出文件路径");

parser.add_argument("--threads", "-t")              // 整数类型
    .set_type<int>()
    .set_default(4);

parser.add_argument("--ratio")                      // 浮点类型
    .set_type<double>()
    .set_default(0.5);

parser.add_argument("--verbose", "-v")              // 布尔标志
    .set_boolean();
```

### 解析命令行

```cpp
auto args = parser.parse_args(argc, argv);
```

### 获取参数值

```cpp
std::string input = args.get<std::string>("input");
std::string output = args.get<std::string>("output");
int threads = args.get<int>("threads");
double ratio = args.get<double>("ratio");
bool verbose = args.has("verbose");
```

### 命令行调用示例

```bash
./app input.txt --output result.txt --threads 8 --verbose
./app input.txt -o result.txt -t 8 -v
./app --help
```

## API 参考

### ArgumentParser 类

| 方法 | 说明 |
|------|------|
| `ArgumentParser(prog_name)` | 构造函数，指定程序名称 |
| `add_argument(name, short_name)` | 添加参数，返回 Argument 引用 |
| `set_description(desc)` | 设置程序描述 |
| `parse_args(argc, argv)` | 解析命令行参数，返回 Args 对象 |
| `print_help()` | 打印帮助信息 |

### Argument 类

| 方法 | 说明 |
|------|------|
| `set_required(bool)` | 设置是否必选 |
| `set_help(text)` | 设置帮助文本 |
| `set_type<T>()` | 设置参数类型（int/double/bool/string） |
| `set_default<T>(value)` | 设置默认值 |
| `set_boolean()` | 标记为布尔标志（无需参数值） |

### Args 类

| 方法 | 说明 |
|------|------|
| `get<T>(name)` | 获取参数值 |
| `has(name)` | 检查参数是否存在（用于布尔标志） |

## 依赖关系

- **C++ 标准**: C++17 或更高版本
- **标准库依赖**:
  - `<iostream>` - 输入输出流
  - `<string>` / `<string_view>` - 字符串处理
  - `<vector>` - 动态数组
  - `<map>` - 映射容器
  - `<any>` - 类型擦除容器
  - `<optional>` - 可选值
  - `<type_traits>` - 类型特征
  - `<stdexcept>` - 异常类
  - `<algorithm>` - 算法

## 特性

- 支持位置参数和命名选项
- 支持长选项（`--option`）和短选项（`-o`）
- 支持长选项缩写匹配
- 自动类型转换（int、double、bool、string）
- 必选参数检查
- 默认值支持
- 布尔标志支持
- 自动生成 `-h/--help` 帮助信息

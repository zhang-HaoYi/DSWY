# Argparse 命令行参数解析模块

> **已迁移至 `parser::argparse` 命名空间**  
> 本模块已完整迁移至 `include/parser/argparse/argparse.hpp`。推荐新代码使用：
> ```cpp
> #include "parser/argparse/argparse.hpp"
> parser::argparse::ArgumentParser parser("my_program");
> ```
>
> 旧代码可继续使用 `#include "argparse/argparse.hpp"`（转发头文件）。

## 模块概述

argparse 是一个轻量级的命令行参数解析库，提供类似 Python argparse 的 API 风格。支持位置参数、选项参数（长选项/短选项）、默认值设置、必选参数检查、布尔标志以及自动生成帮助信息等功能。

### 主要功能

- **位置参数**：支持必选的位置参数
- **命名选项**：支持长选项（`--option`）和短选项（`-o`）
- **类型转换**：自动类型转换（int、double、bool、string）
- **默认值**：支持设置参数默认值
- **必选检查**：自动检查必选参数是否存在
- **布尔标志**：支持无参数值的布尔标志
- **帮助信息**：自动生成 `-h/--help` 帮助信息
- **长选项缩写**：支持长选项的缩写匹配

---

## 核心类/函数

### 核心类

| 类名 | 说明 |
|------|------|
| `ArgumentParser` | 参数解析器类，提供参数定义和解析功能 |
| `Argument` | 参数类，支持链式调用设置参数属性 |
| `Args` | 解析结果类，提供参数值获取功能 |

### 核心函数

| 函数 | 说明 |
|------|------|
| `add_argument(name, short_name)` | 添加参数定义 |
| `parse_args(argc, argv)` | 解析命令行参数 |
| `print_help()` | 打印帮助信息 |

---

## 文件结构

```
argparse/
├── argparse.hpp    # 命令行参数解析器头文件
└── README.md       # 本文档
```

---

## 使用示例

### 基本用法

```cpp
#include "argparse/argparse.hpp"
#include <iostream>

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
#include "argparse/argparse.hpp"

void define_arguments() {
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
}
```

### 命令行调用示例

```bash
./app input.txt --output result.txt --threads 8 --verbose
./app input.txt -o result.txt -t 8 -v
./app --help
```

---

## 依赖关系

### 外部依赖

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

---

## 注意事项

1. **参数类型**：支持 int、double、bool、string 四种类型
2. **布尔标志**：布尔标志不需要参数值，出现即为 true
3. **长选项缩写**：支持长选项的前缀匹配，如 `--count` 可缩写为 `--cou`
4. **异常处理**：参数解析失败时会抛出 `std::runtime_error` 异常

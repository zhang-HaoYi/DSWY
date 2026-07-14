# Parser 文本解析模块开发手册

parser 模块是项目的统一文本解析层，将命令行参数、HTML、JSON 等格式的解析功能收拢于此。

## 架构概览

```
parser/
├── core/
│   └── text_stream.h        # 通用文本流 / 词法分析辅助工具
├── argparse/
│   └── argparse.hpp         # 命令行参数解析器（完整实现）
├── html/
│   ├── dom_node.h           # DOM 节点抽象（树形结构）
│   ├── html_parser.h        # HTML 宽容模式解析器
│   ├── js_bridge.h          # JS 接口抽象层（纯虚，不依赖引擎）
│   └── serializer.h         # DOM 树序列化为 HTML 字符串
├── json/
│   ├── json_value.h         # JSON 值类型（预留，未来替换 nlohmann-json）
│   └── json_parser.h        # JSON 解析器（预留接口）
└── parser_error.hpp         # 统一错误类型 + parser_result<T>
```

## argparse 子模块

### 功能特性

`parser::argparse` 提供类似 Python argparse 的 API 风格，支持：

- **位置参数**：按顺序解析必选参数
- **命名选项**：长选项（`--option`）和短选项（`-o`）
- **类型转换**：自动类型转换（int、double、bool、string）
- **默认值**：支持设置参数默认值
- **必选检查**：自动检查必选参数是否存在
- **布尔标志**：支持无参数值的布尔标志
- **帮助信息**：自动生成 `-h/--help` 帮助信息
- **长选项缩写**：支持长选项的前缀匹配
- **分隔符支持**：`--` 后的参数强制作为位置参数

### 使用示例

```cpp
#include "parser/argparse/argparse.hpp"

int main(int argc, char* argv[]) {
    parser::argparse::ArgumentParser parser("my_program");
    parser.set_description("一个示例程序");
    
    // 添加位置参数
    parser.add_argument("input")
        .set_required(true)
        .set_help("输入文件路径");
    
    // 添加命名选项
    parser.add_argument("--output", "-o")
        .set_default(std::string("out.txt"))
        .set_help("输出文件路径");
    
    parser.add_argument("--threads", "-t")
        .set_type<int>()
        .set_default(4)
        .set_help("线程数");
    
    parser.add_argument("--verbose", "-v")
        .set_boolean()
        .set_help("启用详细输出");
    
    try {
        auto args = parser.parse_args(argc, argv);
        
        std::string input = args.get<std::string>("input");
        std::string output = args.get<std::string>("--output");
        int threads = args.get<int>("--threads");
        bool verbose = args.has("--verbose") && args.get<bool>("--verbose");
        
        // 使用参数...
    } catch (const std::runtime_error& e) {
        std::cerr << "错误: " << e.what() << std::endl;
        return 1;
    }
    
    return 0;
}
```

### 向后兼容

旧代码可以继续使用 `argparse::` 命名空间：

```cpp
#include "argparse/argparse.hpp"  // 转发头文件

argparse::ArgumentParser parser("program");  // 等同于 parser::argparse::ArgumentParser
```

## 文件职责

| 文件 | 职责 | 修改频率 |
|------|------|---------|
| `parser_error.hpp` | 错误枚举、结果类型别名 | 极少 |
| `core/text_stream.h` | 词法分析基础操作 | 极少 |
| `html/dom_node.h` | DOM 树节点模型 | 偶尔 |
| `html/html_parser.h` | HTML → DOM 树解析 | 偶尔 |
| `html/js_bridge.h` | JS 引擎抽象接口 | 极少 |
| `html/serializer.h` | DOM 树 → HTML 字符串 | 偶尔 |
| `json/json_value.h` | JSON 值存储 | 预留 |

## 核心特性

1. **统一错误处理**：所有解析器返回 `parser_result<T>`，基于 `mylib::result`，支持 ADL 错误描述
2. **宽容模式**：HTML 解析器遇到格式错误时尝试恢复，而非直接失败
3. **JS 引擎隔离**：通过 CMake 选项 `MYLIB_PARSER_ENABLE_JS` 控制是否链接 JS 引擎，公有头文件无第三方依赖
4. **零外部依赖**：parser 模块本身不依赖 nlohmann-json 等外部库

## 使用示例

### HTML 解析

```cpp
#include "parser/html/html_parser.h"
#include "parser/html/serializer.h"

parser::html::html_parser parser;
auto result = parser.parse(R"(
    <html>
        <body>
            <div id="app">
                <span>hello</span>
            </div>
        </body>
    </html>
)");

if (result.is_success()) {
    auto doc = result.value();
    auto span = doc->find_by_tag("span");
    // span->text_content() == "hello"

    auto app = doc->find_by_id("app");
    // app->get_attribute("id") == "app"
}
```

### DOM 序列化

```cpp
#include "parser/html/serializer.h"

parser::html::serializer ser;
std::string html = ser.serialize(doc);
```

### JS 桥接（需启用 MYLIB_PARSER_ENABLE_JS）

```cpp
#include "parser/html/js_bridge.h"

auto ctx = parser::html::create_js_context();
ctx->evaluate_script("var x = 42;");
auto val = ctx->get_global_string("x");
```

## 相关文档

- [新增解析器类型](adding-parser.md) — 如何添加新的解析器
- [最佳实践](best-practices.md) — 使用规范与常见场景

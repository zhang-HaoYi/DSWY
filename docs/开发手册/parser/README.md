# Parser 文本解析模块开发手册

parser 模块是项目的统一文本解析层，将命令行参数、HTML、JSON、YAML、标准 ONNX 等格式的解析功能收拢于此。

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
├── yaml/
│   ├── yaml_value.h         # 通用 YAML 值类型（保序映射）
│   └── yaml_parser.h        # 通用 YAML 解析器
├── onnx/                    # 标准 ONNX（protobuf wire-format，自研零依赖）
│   ├── onnx_proto.h         # 与官方 onnx.proto 字段编号一致的 C++ 数据结构
│   ├── onnx_parser.h        # parse_from_buffer / parse_from_file / is_onnx_buffer
│   └── onnx_writer.h        # to_buffer / to_file 标准导出
└── parser_error.hpp         # 统一错误类型 + parser_result<T>
```

### 依赖

- onnx 子模块的 `parse_from_file` 经 **`mylib_file`** 模块读文件（`read_bytes(sf::u8path)` 宽路径），保证 UTF-8 中文路径在 MSVC 窄字符 ANSI 页（如 ACP=936）下也能正确打开——CMake `DEPENDS file`（file→message，无依赖环）。注意：`to_file` 仍为窄字符 `ofstream`，写中文绝对路径存在同样的 ANSI 页问题（当前调用方均为相对路径，未触发；如需写中文路径需对称改造）。
- 其余子模块纯头/自包含，无跨模块依赖。

### 相关文件

| 文件 | 职责 |
|------|------|
| `onnx_proto.h` | ModelProto/GraphProto/NodeProto/TensorProto 等中间表示 |
| `onnx_parser.cpp` | wire-format 读取（varint/tag/length-delimited，越界保护） |
| `onnx_writer.cpp` | 标准 ONNX 写出 |

## yaml 子模块

自研、纯 C++ 的**通用 YAML 解析器**（`parser::yaml`），Zero 第三方依赖。

- `yaml_value`：与 `json_value` 风格一致，`std::variant` 存储 `null/boolean/number/string/sequence/mapping`；映射用保序容器保留源文件键顺序。
- `yaml_parser`：`parse(text)` / `parse_file(path)` 返回 `parser_result<yaml_value>`，失败返回 `parser::error` 与行号提示，不抛异常。
- 支持：标量自动类型识别、映射、序列、缩进嵌套块、内联 `[...]`/`{...}`、注释/空行/文档标记（`---`/`...`）跳过、引号字符串与行内注释剥离。

### 使用示例

```cpp
#include <parser/yaml/yaml_parser.h>

auto r = parser::yaml::parse_file("res/model.yaml");
if (r.is_success()) {
    const auto& root = r.value();
    auto name = root["name"].as_string();      // 标量
    auto layers = root["head"];                // 序列
    auto nc = root["model"]["nc"].as_int();    // 嵌套映射
}
```

### 相关文件

| 文件 | 职责 |
|------|------|
| `yaml_value.h` | YAML 值类型：类型查询/访问器/运算符 |
| `yaml_parser.cpp` | 行级缩进解析 + 内联流解析实现 |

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

---

## JSON 子模块

### 功能特性

`parser::json` 提供完整的 JSON 解析与序列化功能，替代 nlohmann-json：

- **json_value**：完整的 JSON 值类型，支持 null/boolean/number/string/array/object
- **json_parser**：递归下降解析器，支持 UTF-8、转义字符、宽容模式
- **序列化**：`json_value::serialize()` 输出标准 JSON 字符串
- **便捷访问**：`operator[]`、`get<T>()`、`is_*()` 等接口

### 使用示例

```cpp
#include <parser/json/json_value.h>

// 解析 JSON
auto value = parser::json::json_value::parse(R"({"name": "test", "count": 42})");

// 访问数据
std::string name = value["name"].as_string();
int count = value["count"].as_int();

// 序列化
std::string json = value.serialize();

// 创建 JSON 对象
parser::json::json_value obj;
obj["key"] = parser::json::json_value("value");
```

---

## JS 引擎集成（QuickJS-ng）

### 启用条件

通过 CMake 选项启用：

```bash
cmake -DMYLIB_PARSER_ENABLE_JS=ON ..
```

### 架构

```
js_bridge.h (纯虚接口)
    └── quickjs_ng_context (QuickJS-ng 实现)
            ├── evaluate_script()   执行 JS 脚本
            ├── bind_function()     绑定 C++ 函数到 JS
            ├── get_global_string() 获取全局变量
            └── execute_pending_jobs() 执行微任务
```

### 使用示例

```cpp
#include <parser/html/js_bridge.h>

// 创建 JS 上下文
auto ctx = parser::html::create_js_context();

// 执行脚本
ctx->evaluate_script("var x = 42;");

// 绑定 C++ 函数
ctx->bind_function("log", []() {
    std::cout << "Hello from C++!" << std::endl;
});

// 获取全局变量
auto val = ctx->get_global_string("x");

// 执行微任务（每帧调用）
ctx->execute_pending_jobs();
```

### 注意事项

- QuickJS-ng 包名在 vcpkg 中为 `qjs`（非 `quickjs-ng`）
- Debug 库路径：`debug/lib/qjs.lib`
- CMake 需显式链接：`target_link_libraries(... qjs)`
- `JS_NewClassID` 参数顺序：`(JSRuntime*, JSClassID*)`

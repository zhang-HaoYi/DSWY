# Parser 文本解析模块开发手册

parser 模块是项目的统一文本解析层，将命令行参数、HTML、JSON 等格式的解析功能收拢于此。

## 架构概览

```
parser/
├── core/
│   └── text_stream.h        # 通用文本流 / 词法分析辅助工具
├── argparse/
│   └── argparse.h           # 命令行参数解析（转发到 include/argparse/）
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

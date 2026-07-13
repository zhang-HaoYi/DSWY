# Parser 最佳实践

## 常见使用场景

### 场景 1：解析 HTML 模板

**需求**：从 HTML 字符串中提取特定元素

**步骤**：

```cpp
#include "parser/html/html_parser.h"

parser::html::html_parser parser;
auto result = parser.parse(html_string);

if (!result.is_success()) {
    // 处理解析错误
    auto err = result.error();
    auto msg = result.message();
    return;
}

auto doc = result.value();

// 按标签查找
auto div = doc->find_by_tag("div");

// 按 id 查找
auto header = doc->find_by_id("header");

// 按 class 查找
auto items = doc->find_by_class("item");
```

### 场景 2：修改 DOM 树后序列化

**需求**：动态修改 DOM 结构并导出 HTML

**步骤**：

```cpp
#include "parser/html/html_parser.h"
#include "parser/html/serializer.h"

// 解析
parser::html::html_parser parser;
auto result = parser.parse(html_string);
auto doc = result.value();

// 修改 DOM
auto node = doc->find_by_id("target");
node->set_attribute("class", "updated");
node->append_child(parser::html::dom_node::create_text("new content"));

// 序列化
parser::html::serializer ser;
std::string output = ser.serialize(doc);
```

### 场景 3：使用文本流进行词法分析

**需求**：实现自定义格式的词法分析器

**步骤**：

```cpp
#include "parser/core/text_stream.h"

parser::core::text_stream stream(input);

while (!stream.eof()) {
    stream.skip_whitespace();
    if (stream.eof()) break;

    if (stream.match('{')) {
        // 读取块内容
        auto content = stream.read_until('}');
        stream.advance(); // 跳过 '}'
    } else if (stream.peek() == '"') {
        // 读取引号字符串
        stream.advance(); // 跳过开引号
        auto str = stream.read_until('"');
        stream.advance(); // 跳过闭引号
    } else {
        // 读取标识符
        auto ident = stream.read_while([](char c) {
            return std::isalnum(c) || c == '_';
        });
    }
}
```

### 场景 4：自定义错误类型

**需求**：为新解析器定义专属错误类型

**步骤**：

```cpp
// include/parser/myformat/myformat_error.hpp
#pragma once

#include <string>
#include "../parser_error.hpp"

namespace parser::myformat {

enum class error {
    success = 0,
    invalid_syntax,
    missing_delimiter,
    unknown_type
};

template<typename T>
using myformat_result = parser::parser_result<T>; // 复用 parser_result

inline std::string error_message(error e) {
    switch (e) {
        case error::success:           return "成功";
        case error::invalid_syntax:    return "语法无效";
        case error::missing_delimiter: return "缺少分隔符";
        case error::unknown_type:      return "未知类型";
        default:                       return "未知错误";
    }
}

} // namespace parser::myformat
```

## 编码规范

### 1. 错误处理

使用 `parser_result<T>` 返回值，不要抛异常：

```cpp
// 正确
parser_result<dom_ptr> parse(std::string_view input);

// 错误
dom_ptr parse(std::string_view input); // 可能抛异常
```

### 2. 文本流操作

优先使用 `text_stream` 的匹配方法，避免手动管理位置：

```cpp
// 正确：使用 match
if (stream.match('<')) { ... }

// 错误：手动比较
if (!stream.eof() && stream.peek() == '<') {
    stream.advance();
    ...
}
```

### 3. DOM 节点创建

使用工厂方法创建节点，确保类型正确：

```cpp
// 正确
auto node = dom_node::create_element("div");

// 错误
auto node = std::make_shared<dom_node>(node_type::element);
node->set_tag_name("div"); // 容易遗漏
```

### 4. 命名空间

所有 parser 代码放在 `parser::` 命名空间下，子模块用嵌套命名空间：

```cpp
namespace parser::html { ... }
namespace parser::json { ... }
namespace parser::core { ... }
```

## 常见问题

### Q1: 编译报错 "error_message 找不到标识符"

**原因**：`parser_result` 类内调用了 `error_message`，但该函数在类之后定义。

**解决**：将 `error_message` 函数定义移到 `parser_result` 类之前。

### Q2: HTML 属性值解析为空

**原因**：属性值未加引号或引号不匹配。

**解决**：确保属性值使用双引号或单引号包裹：`id="value"`。

### Q3: JS 桥接编译报错

**原因**：启用了 `MYLIB_PARSER_ENABLE_JS` 但未安装 QuickJS。

**解决**：关闭 JS 引擎或通过 vcpkg 安装 quickjs：
```bash
vcpkg install quickjs
```

### Q4: 如何扩展 parser 模块支持新格式

**解决**：参考 [新增解析器类型](adding-parser.md)。

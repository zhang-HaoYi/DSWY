# html_parser 模块手册

> 模块文件：include/parser/html/html_parser.h（声明）+ src/parser/html_parser.cpp（实现）
> 职责：把 HTML 文本解析为 DOM 树，支持宽容模式、注释剥离、标签名小写化与文件解析。
> 交叉链接：[README.md](../README.md)；节点结构见 [dom_node.md](dom_node.md)；输出见 [serializer.md](serializer.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | HTML 文本与文件到 DOM 树的解析，标签、属性、注释、DOCTYPE 处理 |
| 不负责 | CSS 选择器；脚本执行；HTML 规范的全套纠错规则 |

设计要点：

- 宽容模式（默认）下标签不匹配只记录警告，仍返回成功；严格模式把警告升级为失败。
- 解析游标是类内成员 `pos_`，输入以 `std::string_view` 保存，不复制。
- 输出为 `parser_result<dom_ptr>`，文件与语法错误用错误码返回。

## 2. 引入方式与依赖

```cpp
#include <parser/html/html_parser.h>
```

头文件内部引入：

```text
html_parser.h
├── <string>、<string_view>、<memory>、<map>、<functional>
├── "dom_node.h"             → include/parser/html/dom_node.h
└── "../parser_error.hpp"    → include/parser/parser_error.hpp
```

实现文件额外引入 `message/print.hpp`、`<algorithm>`、`<fstream>`、`<sstream>`。实现编译进 `mylib_parser` 目标。

## 3. 类型定义

### 3.1 `struct html_parse_options`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `tolerant` | `bool` | `true` | 宽容模式，标签不匹配只记警告 |
| `strip_comments` | `bool` | `false` | 是否丢弃注释节点 |
| `lower_tag_names` | `bool` | `true` | 标签名与属性名转小写 |

### 3.2 `class html_parser`

| 类型别名 | 定义 |
|---|---|
| `dom_ptr` | `std::shared_ptr<dom_node>` |

| 成员 | 类型 | 说明 |
|---|---|---|
| `options_` | `html_parse_options` | 解析选项 |
| `input_` | `std::string_view` | 当前输入 |
| `pos_` | `std::size_t` | 解析游标 |
| `document_` | `dom_ptr` | 文档根节点 |
| `last_error_` | `std::string` | 最近一次警告或错误 |
| `custom_handlers_` | `std::map<std::string, std::function<void(const char*&, dom_ptr)>>` | 自定义标签处理器表 |

## 4. API 参考

### 4.1 构造与设置

```cpp
html_parser();
explicit html_parser(const html_parse_options& options);
void set_custom_tag_handler(const std::string& tag,
    std::function<void(const char*&, dom_ptr)> handler);
const std::string& last_error() const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `options` | `const html_parse_options&` | 解析选项 |
| `tag` | `const std::string&` | 目标标签名 |
| `handler` | `std::function<void(const char*&, dom_ptr)>` | 回调 |

`set_custom_tag_handler` 把回调写入 `custom_handlers_`，同名标签覆盖旧回调。

> ⚠️ 当前实现里 `custom_handlers_` 只写不读，解析流程不会调用注册的处理器。注册接口保留但无效果，改动解析行为请直接操作返回的 DOM 树。

### 4.2 `parse`

```cpp
parser_result<dom_ptr> parse(std::string_view html);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `html` | `std::string_view` | HTML 文本，不复制 |

成功返回 `document` 根节点；严格模式下存在警告时返回 `error::syntax_error`。

处理流程（与实现一致）：

1. 记录输入、复位游标与 `last_error_`，新建 `node_type::document` 根节点。
2. 跳过前导空白；若当前位置起 9 个字符是 `<!DOCTYPE`（大小写敏感），调用 `parseDOCTYPE` 跳到 `>` 之后。
3. `parse_document` 循环：空白跳过；`</` 开头则停止解析；`<!--` 开头按选项保留或跳过注释；`<` 开头解析元素；其余解析文本。
4. `last_error_` 非空且 `options_.tolerant` 为 false 时返回 `syntax_error`；否则返回成功，警告只进日志。

### 4.3 `parse_file`

```cpp
parser_result<dom_ptr> parse_file(const std::string& file_path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `file_path` | `const std::string&` | 文件路径，窄字符 |

处理流程（与实现一致）：

1. `std::ifstream(file_path)` 打开，失败返回 `error::io_error`，描述 `无法打开文件: <path>`。
2. 读取全部文本后调用 `parse`，返回其结果。

## 5. 行为详解

### 5.1 元素解析

| 阶段 | 行为 |
|---|---|
| 标签名 | 读到空白、`>`、`/`、换行为止；`lower_tag_names` 为 true 时转小写 |
| 属性名 | 读到 `=`、空白、`>` 为止；`lower_tag_names` 为 true 时转小写 |
| 属性值 | 引号包裹读到配对引号；无引号读到空白或 `>`；无值属性写入空字符串 |
| 自闭合 | `/>` 或标签在 void 表内，元素不解析子节点 |
| 闭合标签 | 读到 `>` 前的标签名，与期望标签比较（可选转小写），不匹配写入 `last_error_` |
| 文本 | 读到下一个 `<` 为止，保留内部空白 |

### 5.2 误差与告警

| 场景 | 宽容模式 | 严格模式 |
|---|---|---|
| 闭合标签不匹配 | 返回成功，`last_error_` 记录 `不匹配的闭合标签: ... (期望: ...)` | 返回 `syntax_error` |
| 标签未闭合就到输入末尾 | 返回成功，不记录错误 | 返回成功，不记录错误 |
| 标签名后直接到输入末尾 | `last_error_` 记录 `意外的文件结束`，返回成功 | 返回 `syntax_error` |
| 顶层遇到 `</` | 停止解析，剩余输入丢弃，返回成功 | 同左 |

> ⚠️ 未闭合标签在两种模式下都不算错误。要校验文档完整性，解析后自行检查 `last_error()` 与 DOM 结构。

### 5.3 其他细节

| 场景 | 行为 |
|---|---|
| 注释剥离 | `strip_comments = true` 时跳过 `<!--` 到 `-->`，不生成节点 |
| 未闭合注释 | 注释内容取到输入末尾，仍生成注释节点 |
| 标签间空白 | 被 `skip_whitespace` 吃掉，不生成文本节点 |
| 文件编码 | 窄字符读取，含中文路径在 Windows 下取决于运行时代码页 |
| 日志 | 解析开始、完成、失败各有一条日志，走 `message/print` |

## 6. 完整示例

```cpp
#include <parser/html/html_parser.h>
#include <iostream>

int main() {
    using namespace parser::html;

    // ① 默认宽容模式
    html_parser p;
    auto r = p.parse("<!DOCTYPE html><div id=\"x\">hi</div>");
    if (!r.is_success()) {
        std::cout << r.error_string() << "\n";
        return 1;
    }
    auto doc = r.value();
    std::cout << doc->child_count() << "\n";
    std::cout << doc->find_by_id("x")->inner_html() << "\n";

    // ② 严格模式处理标签不匹配
    html_parse_options strict;
    strict.tolerant = false;
    html_parser q(strict);
    auto bad = q.parse("<p>text</div>");
    std::cout << (bad.is_success() ? "ok" : "syntax_error") << "\n";
    std::cout << q.last_error() << "\n";
}
```

预期输出：

```text
1
hi
syntax_error
不匹配的闭合标签: div (期望: p)
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`last_error()` 在成功时有内容吗？** 宽容模式下可能有。标签不匹配仍返回成功，但 `last_error()` 保留警告文本，见 [§5.2](#52-误差与告警)。

**为什么解析结果里没有换行文本？** 标签之间的纯空白被 `skip_whitespace` 跳过。文本节点内部的换行保留，见 [§5.3](#53-其他细节)。

**自定义标签处理器什么时候生效？** 当前不生效，见 [§4.1](#41-构造与设置)。等解析流程接入 `custom_handlers_` 后该接口才会有实际作用。

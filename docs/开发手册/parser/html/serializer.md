# serializer 模块手册

> 模块文件：include/parser/html/serializer.h（声明）+ src/parser/serializer.cpp（实现）
> 职责：把 DOM 树序列化为 HTML 字符串，支持缩进格式化与空元素写法控制。
> 交叉链接：[README.md](../README.md)；节点结构见 [dom_node.md](dom_node.md)；解析入口见 [html_parser.md](html_parser.md)。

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
| 负责 | DOM 树到 HTML 文本的输出，缩进、换行、空元素与属性写法 |
| 不负责 | HTML 解析；DOM 树构建；转义规则定义（与 dom_node 共用同一套） |

设计要点：

- 输出行为由 `serialize_options` 三个开关控制：格式化、缩进宽度、空元素自闭合。
- 文本与属性值统一走 `escape_html`，转义表与 [dom_node.md §4.6](dom_node.md#46-html-输出) 一致。
- `serializer` 无状态，构造后可反复调用。

## 2. 引入方式与依赖

```cpp
#include <parser/html/serializer.h>
```

头文件内部引入 `<string>` 与 `dom_node.h`。实现文件额外引入 `message/print.hpp`（`serialize` 写两条日志）。实现编译进 `mylib_parser` 目标。

## 3. 类型定义

### 3.1 `struct serialize_options`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `format` | `bool` | `true` | 是否加缩进与换行 |
| `indent_size` | `int` | `2` | 每层缩进空格数 |
| `self_closing` | `bool` | `false` | 空元素是否写成 `<tag />` 形式 |

### 3.2 `class serializer`

| 成员 | 说明 |
|---|---|
| `options_` | 构造时确定，之后只读 |

## 4. API 参考

### 4.1 构造

```cpp
serializer();
explicit serializer(const serialize_options& options);
```

无参数版本使用默认选项。选项构造版本复制传入的结构体。

### 4.2 `serialize`

```cpp
std::string serialize(const dom_ptr& root) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `root` | `const dom_ptr&` | DOM 根节点，可为 document 或 element |

空指针返回空字符串。非空时写一条开始日志、一条完成日志，返回序列化文本。

处理流程（与实现一致）：

1. 空指针直接返回 `""`。
2. `serialize_node_impl(root, output, 0)` 从深度 0 开始递归。
3. 返回累积的 `output`。

### 4.3 `serialize_node`

```cpp
std::string serialize_node(const dom_ptr& node) const;
```

与 `serialize` 的差别只有一处：不写日志。空指针同样返回空字符串。

## 5. 行为详解

### 5.1 节点输出规则

| 节点类型 | `format = true` | `format = false` |
|---|---|---|
| document | 逐个子节点递归，不输出自身 | 同左 |
| text | 缩进 + 转义文本 + 换行 | 转义文本 |
| comment | 缩进 + 注释 + 换行 | 注释原样拼接 |
| element | 见下 | 同结构但无缩进与换行 |

元素输出流程（与实现一致）：

1. 输出 `<tag` 与属性。
2. 子节点为空且（标签是 void 元素或 `options_.self_closing` 为 true）时，按 [§5.2](#52-空元素写法) 收尾并返回。
3. 输出 `>`，判断子节点中是否有 element 子节点。
4. 有 element 子节点且 `format` 为 true：换行，子节点以 `depth + 1` 递归，之后补一层缩进。
5. 否则：子节点以深度 0 递归。
6. 输出 `</tag>`，`format` 为 true 时补换行。

### 5.2 空元素写法

| 条件 | 输出 |
|---|---|
| 无子节点，void 标签，`self_closing = false` | `<tag>` 与属性后直接结束，无闭合标签 |
| 无子节点，void 标签，`self_closing = true` | `<tag />` |
| 无子节点，非 void 标签，`self_closing = true` | `<tag />` |
| 无子节点，非 void 标签，`self_closing = false` | `<tag></tag>` |

void 元素表与 [dom_node.md §4.6](dom_node.md#46-html-输出) 相同。

> ⚠️ `serialize` 的空元素写法与 `dom_node::outer_html` 不同：后者对无子节点的 void 标签输出 `<tag />`，前者默认输出 `<tag>`。同一棵树两条输出路径的文本不保证逐字节一致。

### 5.3 属性与格式化细节

| 场景 | 行为 |
|---|---|
| 属性值为空 | 输出裸属性名，如 `disabled` |
| 属性值非空 | 输出 `name="值"`，值走 `escape_html` |
| 属性顺序 | `std::map` 迭代顺序，即属性名字典序 |
| 纯文本子元素 | `format = true` 时文本独占一行，缩进为 0 |
| 含 element 子元素 | 子节点整体缩进一层 |
| `indent_size` 为 0 或负数 | 缩进字符串为空，换行仍保留 |

并发与内存：`serialize` 是 const 方法，无内部状态修改，多线程可同时序列化不同树；同一棵树的并行读写由调用方保证。

## 6. 完整示例

```cpp
#include <parser/html/dom_node.h>
#include <parser/html/serializer.h>
#include <iostream>

int main() {
    using namespace parser::html;

    // ① 构建 DOM
    auto root = dom_node::create_element("div");
    root->set_attribute("id", "main");
    auto child = dom_node::create_element("p");
    child->append_child(dom_node::create_text("hello"));
    root->append_child(child);

    // ② 格式化输出
    serialize_options opt;          // format = true, indent_size = 2
    serializer s(opt);
    std::cout << s.serialize(root);

    // ③ 紧凑输出
    serialize_options flat;
    flat.format = false;
    serializer f(flat);
    std::cout << f.serialize(root) << "\n";
}
```

预期输出：

```text
<div id="main">
  <p>
hello
</p>
</div>
<div id="main"><p>hello</p></div>
```

说明：`p` 的子节点是 text，不算 element 子节点，所以 `format = true` 时 text 以深度 0 输出并自带换行，见 [§5.3](#53-属性与格式化细节)。

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**为什么不生成 `<p>hello</p>` 单行？** `format = true` 时 text 节点也走“缩进 + 文本 + 换行”输出。要单行紧凑输出，用 `format = false`，但文本节点末尾仍可能带换行（解析时保留的文本里如果有换行）。要完全控制输出，序列化后自行处理空白。

**`serialize` 和 `serialize_node` 选哪个？** 需要日志记录用 `serialize`，只需要字符串用 `serialize_node`。两者输出内容一致。

**`self_closing = true` 会不会影响有子节点的元素？** 不会。该选项只作用于无子节点的元素，见 [§5.2](#52-空元素写法)。

# dom_node 模块手册

> 模块文件：include/parser/html/dom_node.h（声明）+ src/parser/dom_node.cpp（实现）
> 职责：HTML DOM 节点的树形表示，提供节点创建、属性与子树操作、查找与 HTML 输出。
> 交叉链接：[README.md](../README.md)；解析入口见 [html_parser.md](html_parser.md)；序列化见 [serializer.md](serializer.md)。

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
| 负责 | DOM 节点对象、父子关系、属性表、按标签/id/class 查找、内层与外层 HTML 输出 |
| 不负责 | HTML 文本解析；格式化缩进输出（由 serializer 负责） |

设计要点：

- 节点用 `std::shared_ptr<dom_node>` 共享所有权，父指针用 `std::weak_ptr` 避免循环引用。
- 属性表用 `std::map<std::string, std::string>`，按键排序。
- `dom_node` 继承 `std::enable_shared_from_this`，挂接子节点要求当前节点已被 shared_ptr 管理。

## 2. 引入方式与依赖

```cpp
#include <parser/html/dom_node.h>
```

头文件内部引入 `<string>`、`<vector>`、`<map>`、`<memory>`、`<optional>`。实现文件额外引入 `message/print.hpp`（`append_child` 写日志）与 `<sstream>`。实现编译进 `mylib_parser` 目标。

## 3. 类型定义

### 3.1 `enum class node_type`

| 枚举值 | 含义 | 典型触发场景 |
|---|---|---|
| `element` | 元素节点，有标签名与属性 | `create_element` |
| `text` | 文本节点 | `create_text` |
| `comment` | 注释节点 | `create_comment` |
| `document` | 文档根节点 | `create_document` |

### 3.2 `class dom_node`

| 类型别名 | 定义 |
|---|---|
| `ptr` | `std::shared_ptr<dom_node>` |
| `weak_ptr` | `std::weak_ptr<dom_node>` |
| `child_list` | `std::vector<ptr>` |
| `attr_map` | `std::map<std::string, std::string>` |

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type_` | `node_type` | `element` | 节点类型 |
| `tag_name_` | `std::string` | 空 | 元素标签名 |
| `text_content_` | `std::string` | 空 | 文本或注释内容 |
| `attributes_` | `attr_map` | 空 | 属性表 |
| `children_` | `child_list` | 空 | 子节点 |
| `parent_` | `weak_ptr` | 空 | 父节点弱引用 |

命名空间级别名 `dom_ptr = std::shared_ptr<dom_node>`，与类内 `ptr` 等价。

## 4. API 参考

### 4.1 构造与工厂

```cpp
dom_node();
explicit dom_node(node_type t);
static ptr create_element(const std::string& tag_name);
static ptr create_text(const std::string& text);
static ptr create_comment(const std::string& comment);
static ptr create_document();
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `t` | `node_type` | 节点类型 |
| `tag_name` | `const std::string&` | 元素标签名 |
| `text` | `const std::string&` | 文本内容 |
| `comment` | `const std::string&` | 注释内容 |

四个工厂返回 `ptr`，直接用 `make_shared` 创建对应类型并填入内容。

### 4.2 访问器

```cpp
node_type type() const;
const std::string& tag_name() const;
const std::string& text_content() const;
const attr_map& attributes() const;
const child_list& children() const;
weak_ptr parent() const;
size_t child_count() const;
ptr first_child() const;
```

无参数、无异常。`first_child` 在无子节点时返回 `nullptr`。

### 4.3 内容设置

```cpp
void set_tag_name(const std::string& name);
void set_text_content(const std::string& text);
void set_attribute(const std::string& name, const std::string& value);
std::optional<std::string> get_attribute(const std::string& name) const;
bool has_attribute(const std::string& name) const;
void remove_attribute(const std::string& name);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | 标签名或属性名 |
| `text` | `const std::string&` | 文本内容 |
| `value` | `const std::string&` | 属性值 |

`set_attribute` 对同名属性覆盖；`get_attribute` 不存在返回 `std::nullopt`；`remove_attribute` 对不存在的属性是无操作。

### 4.4 子节点操作

```cpp
void append_child(ptr child);
void insert_child(size_t index, ptr child);
void remove_child(ptr child);
void clear_children();
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `child` | `ptr` | 子节点，空指针被忽略 |
| `index` | `size_t` | 插入位置，超过 `children_.size()` 时忽略 |

| 接口 | 行为 |
|---|---|
| `append_child` | 设置 `child->parent_` 为 `shared_from_this()`，追加到末尾，写一条日志 |
| `insert_child` | 同上，在 `index` 处插入；`index > size` 时不插入 |
| `remove_child` | 找到第一个相等指针，清空其父引用并删除；找不到是无操作 |
| `clear_children` | 清空所有子节点的父引用后清空列表 |

> ⚠️ `append_child` 与 `insert_child` 调用 `shared_from_this()`。若当前节点不是由 `shared_ptr` 管理（例如栈上对象或 `new dom_node` 未接管），会抛 `std::bad_weak_ptr`。用 [§4.1](#41-构造与工厂) 的工厂创建节点。

### 4.5 查找

```cpp
ptr find_by_tag(const std::string& tag) const;
std::vector<ptr> find_all_by_tag(const std::string& tag) const;
ptr find_by_id(const std::string& id) const;
std::vector<ptr> find_by_class(const std::string& cls) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `tag` | `const std::string&` | 标签名，精确比较 |
| `id` | `const std::string&` | id 属性值 |
| `cls` | `const std::string&` | class 属性中的单个类名 |

| 接口 | 搜索范围 | 结果 |
|---|---|---|
| `find_by_tag` | 子树（不含自身） | 首个匹配元素，否则 nullptr |
| `find_all_by_tag` | 子树（不含自身） | 所有匹配元素，深度优先顺序 |
| `find_by_id` | 元素子树（不含自身） | 首个 id 匹配元素，否则 nullptr |
| `find_all_by_class` | 元素子树（不含自身） | 所有 class 属性包含该类名的元素 |

> ⚠️ class 拆分按单个空格 `' '` 逐段比较。属性值含制表符或连续空格时，可能出现空片段，类名匹配不上。写 class 属性时用单空格分隔。

### 4.6 HTML 输出

```cpp
std::string inner_html() const;
std::string outer_html() const;
static bool is_self_closing(const std::string& tag);
static bool is_void_element(const std::string& tag);
```

| 接口 | 行为 |
|---|---|
| `inner_html` | 拼接所有子节点的外层 HTML；文本子节点原样输出，不转义 |
| `outer_html` | 文本节点转义输出；注释输出 `<!--...-->`；文档节点等价 `inner_html`；元素输出标签、属性、子树、闭合标签 |
| `is_self_closing` | 标签在 void 元素表内返回 true |
| `is_void_element` | 与 `is_self_closing` 完全一致 |

void 元素表：`area`、`base`、`br`、`col`、`embed`、`hr`、`img`、`input`、`link`、`meta`、`param`、`source`、`track`、`wbr`。

转义规则（`outer_html` 的文本与属性值）：

| 字符 | 输出 |
|---|---|
| `&` | `&amp;` |
| `<` | `&lt;` |
| `>` | `&gt;` |
| `"` | `&quot;` |
| `'` | `&#39;` |

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 属性输出顺序 | `std::map` 迭代顺序，即属性名按字典序 |
| 空元素输出 | 无子节点且标签在 void 表内时输出 `<tag />`；其他空元素输出 `<tag></tag>` |
| 文本转义位置 | `outer_html` 转义文本节点与属性值；`inner_html` 的文本子节点不转义 |
| 查找是否包含自身 | 不包含。从子节点开始递归 |
| `insert_child` 越界 | 静默忽略，不抛异常 |
| `remove_child` 不存在 | 静默忽略 |
| 日志 | `append_child` 每次成功追加写一条 `[parser::dom] 追加子节点: <tag>` |

并发与内存：节点间 shared_ptr 共享所有权，`parent()` 返回弱引用需自行 `lock()`；多线程同时修改同一子树没有内部锁。

## 6. 完整示例

```cpp
#include <parser/html/dom_node.h>
#include <iostream>

int main() {
    using namespace parser::html;

    // ① 工厂创建节点
    auto doc  = dom_node::create_document();
    auto div  = dom_node::create_element("div");
    auto text = dom_node::create_text("a < b");

    div->set_attribute("id", "main");       // ② 属性
    div->append_child(text);                // ③ 挂接子节点
    doc->append_child(div);

    std::cout << doc->outer_html() << "\n";
    std::cout << doc->find_by_id("main")->tag_name() << "\n";
    std::cout << doc->find_by_tag("div")->child_count() << "\n";
}
```

预期输出：

```text
<div id="main">a < b</div>
div
1
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`parent()` 怎么用？** 返回 `weak_ptr`，先 `lock()` 成 `shared_ptr` 再使用：

```cpp
if (auto p = node->parent().lock()) {
    std::cout << p->tag_name() << "\n";
}
```

**`inner_html` 里的文本为什么不转义？** 实现把文本子节点直接拼进输出，只有 `outer_html` 对文本节点调用转义。要统一转义，输出前自行处理或用 [serializer.md](serializer.md)。

**`is_self_closing` 和 `is_void_element` 有什么区别？** 没有区别，后者直接调用前者。保留两个名字是为了兼容不同调用习惯。

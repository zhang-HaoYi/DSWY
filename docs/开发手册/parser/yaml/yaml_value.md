# yaml_value 模块手册

> 模块文件：include/parser/yaml/yaml_value.h（声明）+ src/parser/yaml_parser.cpp（实现）
> 职责：YAML 值类型，存储标量与保序容器，提供类型查询、取值与键访问。
> 交叉链接：[README.md](../README.md)；解析入口见 [yaml_parser.md](yaml_parser.md)；风格对照见 [json_value.md](../json/json_value.md)。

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
| 负责 | YAML 数据树的节点表示、类型查询、标量与容器取值、映射键访问 |
| 不负责 | YAML 文本解析（见 yaml_parser）；文件 IO |

设计要点：

- 存储用 `std::variant<nullptr_t, bool, double, std::string, sequence_type, mapping_type>`，与 [json_value.md](../json/json_value.md) 的风格一致。
- 映射用 `std::vector<std::pair<std::string, yaml_value>>`，保留 YAML 源文件的键顺序。
- 与 `json_value` 的差异：序列与映射提供非 const 取引用接口；序列下标非 const 版本也不自动扩展。

## 2. 引入方式与依赖

```cpp
#include <parser/yaml/yaml_value.h>
```

头文件内部引入 `<string>`、`<string_view>`、`<vector>`、`<variant>`、`<utility>`。部分方法（`type`、`as_*`、运算符、`size`、`has`、`keys`、`operator==`）的实现在 `src/parser/yaml_parser.cpp`，编译进 `mylib_parser` 目标。

## 3. 类型定义

### 3.1 `enum class value_type`

| 枚举值 | 含义 | 对应存储类型 |
|---|---|---|
| `null` | 空值 | `std::nullptr_t` |
| `boolean` | 布尔 | `bool` |
| `number` | 数字 | `double` |
| `string` | 字符串 | `std::string` |
| `sequence` | 序列 | `std::vector<yaml_value>` |
| `mapping` | 映射 | `std::vector<std::pair<std::string, yaml_value>>` |

### 3.2 `class yaml_value`

| 类型别名 | 定义 | 说明 |
|---|---|---|
| `sequence_type` | `std::vector<yaml_value>` | 序列 |
| `pair_type` | `std::pair<std::string, yaml_value>` | 映射项 |
| `mapping_type` | `std::vector<pair_type>` | 保序映射 |

构造函数一组：默认（null）、`bool`、`double`、`int`（转存 `double`）、`const std::string&`、`const char*`、`sequence_type`、`mapping_type`。

## 4. API 参考

### 4.1 类型查询

```cpp
value_type type() const;
bool is_null() const;
bool is_boolean() const;
bool is_number() const;
bool is_string() const;
bool is_sequence() const;
bool is_mapping() const;
```

无参数、无异常。`type()` 用 `std::visit` 返回枚举，六个 `is_*` 比较 `type()`。

### 4.2 标量取值

```cpp
bool as_boolean() const;
double as_number() const;
int as_int() const;
double as_float() const;
const std::string& as_string() const;
```

| 接口 | 成功 | 类型不匹配 |
|---|---|---|
| `as_boolean` | bool 值 | 抛 `std::runtime_error("yaml_value 不是布尔类型")` |
| `as_number` | double 值 | 抛 `std::runtime_error("yaml_value 不是数字类型")` |
| `as_int` | `static_cast<int>(as_number())` | 同 `as_number` |
| `as_float` | 同 `as_number` | 同 `as_number` |
| `as_string` | 字符串引用 | 抛 `std::runtime_error("yaml_value 不是字符串类型")` |

### 4.3 容器取值

```cpp
const sequence_type& as_sequence() const;
sequence_type& as_sequence();
const mapping_type& as_mapping() const;
mapping_type& as_mapping();
```

| 接口 | 成功 | 类型不匹配 |
|---|---|---|
| `as_sequence`（const / 非 const） | 序列引用 | 抛 `std::runtime_error("yaml_value 不是序列类型")` |
| `as_mapping`（const / 非 const） | 映射引用 | 抛 `std::runtime_error("yaml_value 不是映射类型")` |

非 const 版本返回可变引用，调用方可直接增删元素。

### 4.4 下标访问

```cpp
const yaml_value& operator[](const std::string& key) const;
yaml_value& operator[](const std::string& key);
const yaml_value& operator[](std::size_t index) const;
yaml_value& operator[](std::size_t index);
```

| 版本 | 目标类型 | 键不存在或越界 |
|---|---|---|
| const 键 | mapping；非 mapping 直接返回静态 null | 返回静态 null 值 |
| 非 const 键 | 非 mapping 时替换为 mapping | 追加 null 项并返回引用 |
| const 下标 | sequence | 抛 `std::out_of_range("yaml_value 序列越界")` |
| 非 const 下标 | sequence | 越界抛 `std::out_of_range`，不扩展 |

> ⚠️ 非 const 序列下标不会像 [json_value.md §4.5](../json/json_value.md#45-下标访问) 那样自动扩容，越界直接抛异常。需要追加元素用 `as_sequence().push_back(...)`。

### 4.5 大小、键与比较

```cpp
std::size_t size() const;
bool has(const std::string& key) const;
std::vector<std::string> keys() const;
bool operator==(const yaml_value& other) const;
bool operator!=(const yaml_value& other) const;
```

| 接口 | 行为 |
|---|---|
| `size()` | sequence、mapping 返回元素数；null 返回 0；其他返回 1 |
| `has(key)` | 仅 mapping 有效，逐项比较键；其他类型返回 false |
| `keys()` | 按存储顺序返回所有键；非 mapping 返回空 vector |
| `operator==` | 先比类型，同类型逐值比较；mapping 按顺序比较键值对 |

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 键重复 | 保序容器允许重复键，`operator[]` 返回第一项，`has` 对重复键返回 true |
| 空 mapping | `size()` 为 0，`keys()` 为空 |
| null 值取键 | const 版本返回静态 null；非 const 版本把值替换为 mapping |
| 数字精度 | 全部存 `double`，超出 2^53 的整数有精度损失 |

并发与内存：值类型，无内部同步；`as_string`、`as_sequence`、`as_mapping` 返回引用，生命周期随对象。重复键与键顺序是本类型的显式语义，映射比较按顺序进行。

## 6. 完整示例

```cpp
#include <parser/yaml/yaml_parser.h>
#include <iostream>

int main() {
    auto r = parser::yaml::parse("name: my_lib\nitems:\n  - a\n  - b\n");
    if (!r.is_success()) {
        std::cout << r.error_string() << "\n";
        return 1;
    }

    const auto& root = r.value();      // ① 取根节点
    std::cout << root["name"].as_string() << "\n";
    std::cout << root["items"].size() << "\n";
    std::cout << root["items"][1].as_string() << "\n";  // ② 序列下标

    for (const auto& k : root.keys())  // ③ 保序键
        std::cout << k << "\n";
}
```

预期输出：

```text
my_lib
2
b
name
items
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`as_float` 和 `as_number` 有什么区别？** 没有。`as_float()` 直接调用 `as_number()`，两者都返回 `double`。

**为什么映射不用 `std::map`？** `std::map` 按键排序，会丢掉 YAML 源文件的书写顺序。`mapping_type` 用 vector 保序，代价是按键查找为线性复杂度。

**`operator[]` 非 const 键会新建键吗？** 会。键不存在时追加一个 null 值项，这是构建 YAML 树的常用写法，见 [yaml_parser.md §6](yaml_parser.md#6-完整示例) 的对照。

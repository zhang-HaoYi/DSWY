# yaml_parser 模块手册

> 模块文件：include/parser/yaml/yaml_parser.h（声明）+ src/parser/yaml_parser.cpp（实现）
> 职责：自研 YAML 文本与文件解析器，产出 `yaml_value` 树，失败以错误码返回。
> 交叉链接：[README.md](../README.md)；值类型见 [yaml_value.md](yaml_value.md)；错误类型见 [parser_error.md](../parser_error.md)。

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
| 负责 | YAML 文本与文件解析、标量类型识别、块结构与内联流结构解析 |
| 不负责 | YAML 序列化输出；锚点与别名（`&`、`*`）；多文档流；标签（`!!`） |

设计要点：

- 解析器无状态，`yaml_parser` 可重复使用；便捷函数 `parse` / `parse_file` 内部各建一个实例。
- 错误经 `parser_result<yaml_value>`（别名 `yaml_result`）返回，不抛异常，错误信息带行号。
- 支持标量、序列、映射、嵌套缩进块、内联 `[...]` / `{...}`、注释、引号与文档标记跳过。

## 2. 引入方式与依赖

```cpp
#include <parser/yaml/yaml_parser.h>
```

头文件内部引入：

```text
yaml_parser.h
├── <string>、<string_view>
├── "../parser_error.hpp"   → include/parser/parser_error.hpp（parser_result、parser::error）
└── "yaml_value.h"          → include/parser/yaml/yaml_value.h
```

实现文件使用 `<cctype>`、`<cmath>`、`<cstdlib>`、`<fstream>`、`<sstream>`、`<stdexcept>`，无第三方依赖。实现编译进 `mylib_parser` 目标。

## 3. 类型定义

### 3.1 `yaml_result`

```cpp
using yaml_result = parser_result<yaml_value>;
```

失败时 `error()` 为 `syntax_error` 或 `io_error`，`message()` 带描述与行号，详见 [§5.3](#53-错误对照)。

### 3.2 `class yaml_parser`

| 接口 | 类型 | 状态 |
|---|---|---|
| `parse(std::string_view)` | `yaml_result` | 无状态 |
| `parse_file(const std::string&)` | `yaml_result` | 无状态 |

## 4. API 参考

### 4.1 `parse`

```cpp
yaml_result parse(std::string_view text);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `text` | `std::string_view` | YAML 文本，不复制 |

成功返回根节点；失败返回 `error::syntax_error`，描述形如 `非法的缩进：... (第 N 行)`。

处理流程（与实现一致）：

1. 预处理逐行：去掉行尾 `\r`，记录行号、缩进列数与去空白后内容；空行、以 `#` 开头的行、`---` 与 `...` 标记行标记为可跳过。
2. 跳过可跳过行后确定基准缩进，首行以 `-` 开头走序列块解析，否则走映射块解析。
3. 块解析按缩进嵌套：更深缩进作为子块，更浅缩进回退上层，同缩进的序列项与映射键交替判定。
4. 任一步失败记录首个错误与行号，返回 `syntax_error`；全部成功返回根 `yaml_value`。

### 4.2 `parse_file`

```cpp
yaml_result parse_file(const std::string& path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `path` | `const std::string&` | 文件路径，窄字符 |

处理流程（与实现一致）：

1. `std::ifstream(path, std::ios::binary)` 打开文件，失败返回 `io_error`，描述 `无法打开 YAML 文件: <path>`。
2. 用 `ostringstream` 读入全部内容，`file.bad()` 为 true 返回 `io_error`，描述 `读取 YAML 文件失败: <path>`。
3. 调用 `parse` 解析文本，返回其结果。

### 4.3 便捷函数

```cpp
yaml_result parse(std::string_view text);
yaml_result parse_file(const std::string& path);
```

命名空间级函数，内部构造临时 `yaml_parser` 调用同名成员函数，行为一致。

## 5. 行为详解

### 5.1 标量类型识别

标量解析前先剥离行内注释（`#` 位于行首或前一字符为空白、`\t` 时生效），再按顺序判定：

| 识别顺序 | 输入 | 结果 |
|---|---|---|
| 1 | 空串、`~`、`null`、`Null`、`NULL` | `null` |
| 2 | `true`、`True`、`TRUE`、`yes`、`Yes` | `true` |
| 2 | `false`、`False`、`FALSE`、`no`、`No` | `false` |
| 3 | 首尾同为 `"` 或 `'` 的字符串 | 字符串，双引号内处理 `\n` `\t` `\r` `\\` `\"`，单引号原样 |
| 4 | `std::strtod` 能完整转换的字符串 | `number` |
| 5 | 其余 | `string` |

> ⚠️ 布尔只认表中十种写法：`YES`、`NO`、`on`、`off`、`y`、`n` 都会被当字符串或数字处理。引号可以强制字符串，如 `key: "yes"`。

> ⚠️ 引号判定要求首尾成对。首字符是引号但结尾不是同引号的值（如 `"abc`）会落到数字或字符串分支，引号成为字符串内容。

### 5.2 结构与注释

| 结构 | 行为 |
|---|---|
| 映射 | `key: value`，键首尾同引号时去掉引号 |
| 序列 | 以 `- ` 开头的行；`- key: value` 形成序列项映射，可跨行延续更深缩进的键 |
| 嵌套 | 缩进更深的行构成子块，块首缩进必须一致 |
| 内联流 | 行首内容以 `[` 或 `{` 开头时按单行流解析，支持嵌套、引号键、逗号分隔 |
| 注释 | 整行注释（`#` 开头）与行内注释（`#` 前有空白）被剥离 |
| 文档标记 | 单独成行的 `---` 与 `...` 跳过 |
| 空白 | 空行跳过；制表符在缩进计算中按 1 列计 |
| 重复键 | 保序容器允许，`operator[]` 取第一项，见 [yaml_value.md §5](yaml_value.md#5-行为详解) |

内联流的引号读取有个别细节：双引号串内的 `''` 转义不支持，双引号串内出现单引号会提前结束读取。复杂内联结构建议拆成块结构书写。

### 5.3 错误对照

| 失败点 | 返回 | 附带描述 |
|---|---|---|
| 块首缩进不一致 | `syntax_error` | `非法的缩进：块首缩进不一致 (第 N 行)` |
| 序列项缩进不一致 | `syntax_error` | `非法的缩进：序列项缩进不一致 (第 N 行)` |
| 映射键缩进不一致 | `syntax_error` | `非法的缩进：映射键缩进不一致 (第 N 行)` |
| 映射行缺少 `:` | `syntax_error` | `非法的缩进：映射行缺少 ':' (第 N 行)` |
| 映射项缺少 `:` | `syntax_error` | `映射项缺少 ':' (第 N 行)` |
| 内联流解析失败 | `syntax_error` | `内联流解析失败 (第 N 行)` |
| 文件打不开 | `io_error` | `无法打开 YAML 文件: <path>` |
| 文件读取失败 | `io_error` | `读取 YAML 文件失败: <path>` |

错误描述只保留第一个失败点，行号为预处理后的原始行号。空输入返回成功，根节点为 `null`。

### 5.4 并发与内存

`yaml_parser` 无成员状态，可多线程各建实例解析。`yaml_result` 持有整棵值树，`value()` 返回引用，生命周期随结果对象。

## 6. 完整示例

```cpp
#include <parser/yaml/yaml_parser.h>
#include <iostream>

int main() {
    const char* text =
        "# 模型配置\n"
        "name: my_lib        # 行内注释\n"
        "count: 2\n"
        "enabled: true\n"
        "items:\n"
        "  - a\n"
        "  - b\n"
        "nested:\n"
        "  key: value\n";

    // ① 解析文本
    auto r = parser::yaml::parse(text);
    if (!r.is_success()) {
        std::cout << r.error_string() << "\n";   // ② 失败信息带行号
        return 1;
    }

    const auto& root = r.value();
    std::cout << root["name"].as_string() << "\n";
    std::cout << root["count"].as_int() << "\n";
    std::cout << root["enabled"].as_boolean() << "\n";
    std::cout << root["items"].size() << "\n";
    std::cout << root["nested"]["key"].as_string() << "\n";

    // ③ 错误示例
    auto bad = parser::yaml::parse("a: 1\n  b: 2\n");
    std::cout << (bad.is_success() ? "ok" : "syntax_error") << "\n";
}
```

预期输出：

```text
my_lib
2
1
2
value
syntax_error
```

说明：`boolalpha` 未开启时 `true` 输出为 `1`。

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`parse_file` 读不了中文路径怎么办？** 该接口用窄字符 `ifstream`，Windows 下建议传运行时代码页能表示的路径，或先用系统 API 读出内容再调用 `parse`。ONNX 模块的宽路径方案见 [onnx_parser.md §4.2](../onnx/onnx_parser.md#42-parse_from_file)。

**为什么 `a: 1` 后接 `  b: 2` 报错？** `b` 的缩进与块首不一致，映射块要求同级键缩进相同。更深缩进表示子块，必须出现在值为空的键下面。

**支持锚点 `&a` 和别名 `*a` 吗？** 不支持。解析器不认识 `&`、`*`、`!` 标签语义，这些字符会留在字符串内容里。锚点展开请用其他 YAML 库。

**空文档返回什么？** 成功，根节点是 `yaml_value()`（null）。这也是区分“空文件”和“解析失败”的依据。

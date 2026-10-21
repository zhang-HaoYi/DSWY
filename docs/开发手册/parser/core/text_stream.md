# text_stream 模块手册

> 模块文件：include/parser/core/text_stream.h（header-only，无对应 .cpp）
> 职责：对 `std::string_view` 的游标封装，提供逐字符读取、跳空白、匹配与回退等词法辅助操作。
> 交叉链接：[README.md](../README.md)；同级错误类型见 [parser_error.md](../parser_error.md)。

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
| 负责 | 文本游标推进、空白跳过、字符或字符串匹配、片段读取、位置保存与恢复 |
| 不负责 | 具体格式的语法解析；错误报告；文件 IO |

设计要点：

- 构造时持有 `std::string_view`，不拷贝、不拥有底层字符串，调用方保证被引用字符串存活。
- 越界访问统一返回 `'\0'` 或空视图，不抛异常。
- 保存与恢复接口（`save` / `restore`）支持解析器做前瞻回溯。

## 2. 引入方式与依赖

```cpp
#include <parser/core/text_stream.h>
```

头文件内部引入 `<string>`、`<string_view>`、`<cstddef>`、`<functional>`，全部为标准库，无第三方依赖。整个类定义在头文件中，无需链接目标。

## 3. 类型定义

### 3.1 `class text_stream`

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `data_` | `std::string_view` | 构造参数 | 被引用的文本 |
| `pos_` | `std::size_t` | `0` | 当前游标位置 |

私有静态函数 `is_whitespace` 的判定字符：空格、`\t`、`\r`、`\n`。其他空白字符（如 `\v`、`\f`）不算空白。

## 4. API 参考

### 4.1 构造与游标

```cpp
explicit text_stream(std::string_view input);
bool eof() const;
char peek() const;
char advance();
char peek_next() const;
std::size_t position() const;
void seek(std::size_t pos);
std::size_t save() const;
void restore(std::size_t saved);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `input` | `std::string_view` | 被解析文本，不复制 |
| `pos` | `std::size_t` | 目标位置，超过长度时截断到 `data_.size()` |
| `saved` | `std::size_t` | 之前用 `save()` 记录的位置 |

| 接口 | 返回或行为 |
|---|---|
| `eof()` | `pos_ >= data_.size()` |
| `peek()` | 当前字符；已到末尾返回 `'\0'`，游标不动 |
| `advance()` | 返回当前字符并后移一位；已到末尾返回 `'\0'`，游标不动 |
| `peek_next()` | 下一字符；不存在返回 `'\0'` |
| `position()` | 当前游标 |
| `seek(pos)` | 设置游标，`pos > size` 时取 `size` |
| `save()` / `restore()` | 记录与恢复游标，`restore` 不校验记录值是否越界 |

处理流程（与实现一致）：

1. `peek` / `advance` / `peek_next` 先做边界判断，越界直接返回 `'\0'`。
2. `seek` 用三目表达式截断，等价于 `min(pos, size)`。

### 4.2 空白与匹配

```cpp
void skip_whitespace();
bool match(char expected);
bool match(std::string_view str);
bool skip(char c);
bool consume(std::string_view str);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `expected` | `char` | 单字符期望值 |
| `str` | `std::string_view` | 期望字符串 |
| `c` | `char` | 跳过目标字符 |

| 接口 | 成功 | 失败 |
|---|---|---|
| `skip_whitespace()` | 连续消耗空白字符直到非空白或末尾 | 无失败态 |
| `match(char)` | 消费该字符，返回 true | 游标不动，返回 false |
| `match(string_view)` | 消费整个字符串，返回 true | 游标不动，返回 false |
| `skip(char)` | 与 `match(char)` 完全一致 | 同左 |
| `consume(string_view)` | 与 `match(string_view)` 完全一致 | 同左 |

> 💡 `skip` 与 `consume` 是 `match` 的别名，语义相同。选一个在项目内统一用即可。

### 4.3 片段读取

```cpp
std::string read_until(char delimiter);
std::string_view read_while(auto predicate);
std::string read_alnum();
std::string_view read(std::size_t count);
std::string_view remaining() const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `delimiter` | `char` | 结束字符，不被消费 |
| `predicate` | 可调用对象 | `bool(char)`，返回 true 时继续读取 |
| `count` | `std::size_t` | 期望读取长度，超出剩余长度时截断 |

| 接口 | 返回 | 游标 |
|---|---|---|
| `read_until(d)` | 从当前位置到 `d` 之间的字符（不含 `d`） | 停在 `d` 处或末尾 |
| `read_while(p)` | 连续满足谓词的字符 | 停在首个不满足的字符处 |
| `read_alnum()` | 连续的字母、数字、`_`、`-`、`.` | 停在首个不匹配字符处 |
| `read(n)` | 至多 `n` 个字符 | 前进实际读取长度 |
| `remaining()` | 当前位置到末尾的视图 | 不动 |

处理流程（与实现一致）：

1. `read_until` 逐字符 `advance` 到分隔符，用 `substr` 取区间并构造 `std::string`。
2. `read_while` 是简写函数模板（参数 `auto predicate`），要求 C++20 或等价支持。
3. `read` 先计算 `available = data_.size() - pos_`，取 `min(count, available)`。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 空输入 | `eof()` 为 true，`peek()`、`advance()` 返回 `'\0'` |
| `read_until` 未找到分隔符 | 返回到末尾的全部剩余字符，不报错 |
| `read_while` 谓词立即不满足 | 返回空视图，游标不动 |
| `read(0)` | 返回空视图 |
| `restore` 到超过长度的位置 | 不截断，之后 `peek()` 等按越界返回 `'\0'`，`remaining()` 为空视图 |

> ⚠️ `restore` 与 `seek` 的边界处理不同：`seek` 截断到末尾，`restore` 原样写入。恢复到非法位置后，`position()` 会大于 `data_.size()`，此时 `remaining()` 计算 `substr` 前先做 `pos_` 检查的接口仍安全，但 `read` 的 `available = data_.size() - pos_` 在无符号减法下会下溢。保存的位置应当来自 `save()`。

并发与内存：对象本身可复制，无内部同步；返回的 `std::string_view` 与 `data_` 引用同一段内存，底层字符串销毁后视图失效。

## 6. 完整示例

```cpp
#include <parser/core/text_stream.h>
#include <iostream>
#include <string>

int main() {
    std::string text = "name: parser";
    parser::core::text_stream ts(text);

    auto key = ts.read_until(':');   // ① 读取键
    ts.match(':');                   // ② 消费分隔符
    ts.skip_whitespace();            // ③ 跳过空格
    auto value = ts.read_alnum();    // ④ 读取值

    std::cout << key << "|" << value << "\n";
    std::cout << (ts.eof() ? "eof" : "left") << "\n";
}
```

预期输出：

```text
name|parser
eof
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`match` 失败后位置会变吗？** 不会。单字符版本先比较再 `advance`；字符串版本先做长度检查和子串比较，只有全匹配才推进 `pos_`。

**`read_alnum` 能读中文吗？** 不能。判定条件是 ASCII 字母、数字、`_`、`-`、`.`，非 ASCII 字节立即终止读取。要读 UTF-8 文本，用 `read_while` 传入自己的谓词。

**`skip_whitespace` 和 `read_while` 谁更快？** 两者都是线性扫描。`skip_whitespace` 无返回值构造，略省一次 `substr`；差异只在热点解析路径上才有意义。

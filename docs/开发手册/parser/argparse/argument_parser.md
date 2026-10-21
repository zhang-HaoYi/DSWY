# argument_parser 模块手册

> 模块文件：include/parser/argparse/argument_parser.hpp（header-only，无对应 .cpp）
> 职责：命令行参数解析器，支持位置参数、长短选项、组合短选项、类型转换与帮助信息。
> 交叉链接：[README.md](../README.md)；另一套实现见 [argparse.md](argparse.md)。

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
| 负责 | 命令行参数定义、解析、类型转换、帮助信息输出 |
| 不负责 | 子命令；参数互斥；配置文件 |

设计要点：

- 错误用异常类型区分：`argument_error` 表示参数问题，`conversion_error` 表示取值转换失败。
- 参数值以字符串存储，取值时按模板参数转换（`detail::type_converter`）。
- 支持短选项组合（`-abc`）与 `-oVALUE` 写法。

> ⚠️ 本头文件与 [argparse.md](argparse.md) 对应的 `argparse.hpp` 在同一命名空间定义同名类，不能在同一编译单元同时包含。两套实现的行为差别见 [§7](#7-常见问题)。

## 2. 引入方式与依赖

```cpp
#include <parser/argparse/argument_parser.hpp>
```

头文件内部引入 `<string>`、`<vector>`、`<map>`、`<unordered_map>`、`<unordered_set>`、`<sstream>`、`<stdexcept>`、`<type_traits>`、`<algorithm>`、`<iostream>`、`<iomanip>`、`<optional>` 与 `../parser_error.hpp`。header-only，无需链接。

## 3. 类型定义

### 3.1 异常

| 类型 | 基类 | 触发 |
|---|---|---|
| `argument_error` | `std::runtime_error` | 未知选项、缺值、必选缺失、帮助退出 |
| `conversion_error` | `argument_error` | `get<T>` 类型转换失败 |

`conversion_error` 的消息格式：`参数 '<name>' 的值 '<value>' 无法转换为 <type>`。

### 3.2 `enum class argument_type`

| 枚举值 | 含义 |
|---|---|
| `POSITIONAL` | 位置参数 |
| `OPTION` | 命名选项（`--option` / `-o`） |

### 3.3 `detail::type_converter<T>`

| 特化 | 转换规则 | 失败 |
|---|---|---|
| 通用 | `std::istringstream >>` 且必须读到末尾 | 抛 `std::invalid_argument("转换失败")` |
| `bool` | `true/1/yes/on` 为 true，`false/0/no/off` 为 false | 抛 `std::invalid_argument("无效的布尔值")` |
| `std::string` | 原样返回 | 无 |

### 3.4 `class Argument`

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name_` | `std::string` | 构造参数 | 参数名（长选项去掉 `--`） |
| `short_name_` | `std::string` | 空 | 短选项名（去掉 `-`） |
| `type_` | `argument_type` | 由构造函数决定 | 位置参数或命名选项 |
| `required_` | `bool` | `false` | 是否必选 |
| `is_boolean_` | `bool` | `false` | 是否布尔标志 |
| `has_default_` | `bool` | `false` | 是否有默认值 |
| `default_value_` | `std::string` | 空 | 默认值文本 |
| `help_` | `std::string` | 空 | 帮助文本 |
| `type_name_` | `std::string` | 空 | 类型名 |
| `position_` | `int` | `-1` | 位置参数顺序 |

### 3.5 `class Args`

| 成员 | 类型 | 说明 |
|---|---|---|
| `values_` | `std::unordered_map<std::string, std::string>` | 参数值 |
| `present_` | `std::unordered_set<std::string>` | 出现过的参数名 |
| `positional_` | `std::vector<std::string>` | 额外位置参数 |

## 4. API 参考

### 4.1 `Argument` 配置

```cpp
explicit Argument(const std::string& name);
Argument(const std::string& name, const std::string& short_name);
template<typename T> Argument& set_type();
template<typename T> Argument& set_default(const T& value);
Argument& set_required(bool required = true);
Argument& set_boolean();
Argument& set_help(const std::string& help);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | 参数名 |
| `short_name` | `const std::string&` | 短选项名 |
| `value` | `const T&` | 默认值 |
| `required` | `bool` | 是否必选 |
| `help` | `const std::string&` | 帮助文本 |

`set_type<T>` 只记录类型名（`int`、`double`、`float`、`bool`、`string`，其他为 `unknown`），实际转换推迟到 `get<T>`。`set_boolean` 同时设置默认值 `"false"`。

> ⚠️ `set_default<T>` 的实现是无条件调用 `std::to_string(value)` 再覆盖字符串分支，`std::to_string` 没有 `std::string` 重载。因此 `set_default(std::string("x"))` 或 `set_default("x")` 无法通过编译，字符串默认值只能用 [argparse.md](argparse.md) 那套实现，或改为必选参数。

访问器：`name()`、`short_name()`、`arg_type()`、`is_required()`、`is_boolean()`、`has_default()`、`default_value()`、`help()`、`type_name()`、`position()`、`set_position(int)`。

### 4.2 `Args` 取值

```cpp
bool has(const std::string& name) const;
template<typename T> T get(const std::string& name) const;
template<typename T> T get(const std::string& name, const T& default_val) const;
std::vector<std::string> positional() const;
std::optional<std::string> get_raw(const std::string& name) const;
bool is_present(const std::string& name) const;
```

| 接口 | 行为 |
|---|---|
| `has(name)` | `values_` 中是否存在 |
| `get<T>(name)` | 不存在抛 `argument_error("未找到参数: " + name)`；转换失败抛 `conversion_error` |
| `get<T>(name, d)` | 不存在返回 `d`；转换失败也返回 `d` |
| `positional()` | 额外位置参数副本 |
| `get_raw(name)` | 原始字符串，不存在返回 `nullopt` |
| `is_present(name)` | 命令行中是否出现过（含默认值补齐的项，见 [§5.1](#51-解析流程)） |

### 4.3 `ArgumentParser`

```cpp
explicit ArgumentParser(const std::string& program_name);
ArgumentParser& set_description(const std::string& desc);
Argument& add_argument(const std::string& name);
Argument& add_argument(const std::string& name, const std::string& short_name);
Args parse_args(int argc, char* argv[]);
Args parse_args(const std::vector<std::string>& args);
void print_help() const;
```

处理流程（`parse_args`，与实现一致）：

1. 遍历参数：`--help` 或 `-h` 先 `print_help()` 再抛 `argument_error("显示帮助信息")`。
2. `--xxx` 走 `handle_option`，`-x` 走短选项映射，未命中映射的按组合短选项逐字符处理。
3. 其余按位置参数绑定：找到 `position()` 等于当前索引的定义则写入 `values_` 并 `mark_present`，找不到进 `positional_`。
4. 遍历完校验必选参数，缺失且无默认值抛 `argument_error("必选参数缺失: " + name)`。

`print_help()` 固定输出到 `std::cout`：用法、描述、位置参数段、选项段、`-h, --help` 行。

## 5. 行为详解

### 5.1 解析流程

| 场景 | 行为 |
|---|---|
| `--help` / `-h` | 打印帮助后抛 `argument_error("显示帮助信息")` |
| 未知长选项 | 抛 `argument_error("未知选项: --<name>")` |
| 未知短选项 | 抛 `argument_error("未知短选项: -<c>")` |
| 选项缺值 | 抛 `argument_error("选项 --<name> 需要参数值")`（短选项版本为 `-<c>`） |
| 长选项缩写 | 前缀唯一时匹配；多个匹配抛 `argument_error("选项缩写 '--<name>' 匹配到多个选项")` |
| 组合短选项 | `-abc` 逐字符处理，布尔直接置 true，非布尔把剩余字符当值（`-oVALUE`），末字符则取下一参数 |
| 必选缺失 | 有默认值则跳过，无默认值抛 `argument_error("必选参数缺失: ...")` |

> ⚠️ `is_present` 只反映 `mark_present` 的调用。有默认值但未出现在命令行的参数不会 `mark_present`，`is_present` 返回 false，而 `has` 与 `get` 能取到默认值。

### 5.2 类型转换

| 需求 | 写法 | 失败异常 |
|---|---|---|
| 整数 | `get<int>("n")` | `conversion_error` |
| 浮点 | `get<double>("x")` | `conversion_error` |
| 布尔 | `get<bool>("flag")`，认 `true/1/yes/on` 与 `false/0/no/off` | `conversion_error` |
| 字符串 | `get<std::string>("s")` | 无 |

`get<T>(name, default)` 的失败路径返回默认值，不抛异常。

### 5.3 与 argparse.hpp 的差异

| 方面 | 本模块 | [argparse.md](argparse.md) |
|---|---|---|
| 错误报告 | 异常类型细分 | `std::runtime_error` |
| `-h` / `--help` | 打印帮助并抛异常 | 不识别 |
| 未知选项 | 抛异常 | 进 `remaining()` |
| 组合短选项 | 支持 | 不支持 |
| 位置参数取值 | `get<T>(name)` | 同左 |
| 帮助输出流 | 固定 `std::cout` | 可传 `std::ostream` |

## 6. 完整示例

```cpp
#include <parser/argparse/argument_parser.hpp>
#include <iostream>

int main(int argc, char* argv[]) {
    using namespace parser::argparse;

    // ① 定义参数
    ArgumentParser p("demo");
    p.set_description("解析示例");
    p.add_argument("input").set_required(true).set_help("输入文件");
    p.add_argument("--count", "-c").set_type<int>().set_default(1).set_help("次数");
    p.add_argument("--verbose", "-v").set_boolean();

    try {
        // ② 解析
        Args a = p.parse_args(argc, argv);

        // ③ 取值
        std::cout << a.get<std::string>("input") << "\n";
        std::cout << a.get<int>("count") << "\n";
        std::cout << (a.is_present("verbose") ? "verbose" : "quiet") << "\n";
    } catch (const conversion_error& e) {
        std::cout << e.what() << "\n";
    } catch (const argument_error& e) {
        std::cout << e.what() << "\n";
    }
}
```

运行 `demo data.txt -c 3` 的预期输出：

```text
data.txt
3
quiet
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`get<T>` 和 `get<T>(name, default)` 该用哪个？** 参数必选且类型确定用前者，异常即错误；参数可选或类型可能不符用后者，失败回退默认值。

**`-abc` 是三个布尔吗？** 看定义。三个都注册为布尔则逐个置 true；只要有一个是非布尔，就把剩余字符当它的值，见 [§5.1](#51-解析流程)。

**为什么要 catch `conversion_error`？** 它继承 `argument_error`，先写子类再写基类才能区分转换失败与参数缺失，见 [§6](#6-完整示例) 的顺序。

**`set_default` 传字符串为什么编译不过？** 实现无条件调用 `std::to_string`，见 [§4.1](#41-argument-配置)。数值默认值没问题，字符串默认值换 [argparse.md](argparse.md) 那套实现。

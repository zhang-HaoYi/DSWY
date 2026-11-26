# argparse 模块手册

> 模块文件：include/parser/argparse/argparse.hpp（header-only，无对应 .cpp）
> 职责：命令行参数解析器（完整实现），支持位置参数、长短选项、类型转换、默认值、必选检查与帮助信息。
> 交叉链接：[README.md](../README.md)；另一套实现见 [argument_parser.md](argument_parser.md)。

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
| 负责 | 命令行参数定义、解析、类型转换、帮助文本生成 |
| 不负责 | 子命令；配置文件；参数互斥与依赖校验 |

设计要点：

- API 风格接近 Python argparse，链式配置参数。
- 参数值用 `std::any` 包装，取值时按模板参数转换。
- 解析错误抛 `std::runtime_error`，不返回错误码。
- 结尾把 `ArgumentParser`、`Argument`、`Args` 导出到 `argparse` 命名空间，兼容旧代码。

> ⚠️ `argparse.hpp` 与 [argument_parser.hpp](argument_parser.md) 在 `parser::argparse` 命名空间里定义了同名的 `ArgumentParser`、`Argument`、`Args`。两个头文件不能在同一编译单元包含，只能选一套。

## 2. 引入方式与依赖

```cpp
#include <parser/argparse/argparse.hpp>
```

头文件内部引入 `<string>`、`<string_view>`、`<vector>`、`<map>`、`<any>`、`<optional>`、`<stdexcept>`、`<algorithm>`、`<sstream>`、`<iomanip>`、`<type_traits>`、`<functional>`、`<iostream>`，全部为标准库。header-only，无需链接。

## 3. 类型定义

### 3.1 `enum class arg_type`

| 枚举值 | 含义 | 产生方式 |
|---|---|---|
| `string` | 字符串 | `set_type<std::string>()` 或默认 |
| `integer` | 整数 | `set_type<int>()` |
| `real` | 浮点数 | `set_type<double>()` |
| `boolean` | 布尔标志 | `set_type<bool>()` 或 `set_boolean()` |
| `flag` | 布尔标志别名 | 未被内部产生，保留取值 |

### 3.2 `class argument_value`

| 成员 | 类型 | 说明 |
|---|---|---|
| `value_` | `std::any` | 保存的值 |
| `has_value_` | `bool` | 是否有值 |

### 3.3 `class Argument`

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name_` | `std::string` | 构造参数 | 长选项名或位置参数名 |
| `short_name_` | `std::string` | 空 | 短选项名 |
| `help_text_` | `std::string` | 空 | 帮助文本 |
| `type_` | `arg_type` | `string` | 参数类型 |
| `required_` | `bool` | `false` | 是否必选 |
| `is_positional_` | `bool` | 由构造函数决定 | 是否位置参数 |
| `default_value_` | `argument_value` | 无值 | 默认值 |

### 3.4 `class Args`

| 成员 | 类型 | 说明 |
|---|---|---|
| `values_` | `std::map<std::string, argument_value>` | 参数值 |
| `positional_args_` | `std::vector<std::string>` | 未定义的额外位置参数 |
| `remaining_args_` | `std::vector<std::string>` | 未知选项 |

## 4. API 参考

### 4.1 `argument_value`

```cpp
argument_value();
template<typename T> argument_value(const T& val);
bool has_value() const;
template<typename T> T as() const;
template<typename T> T as_or(const T& default_val) const;
```

| 接口 | 行为 |
|---|---|
| `has_value()` | 是否有值 |
| `as<T>()` | 无值抛 `std::runtime_error("参数值不存在")`；`std::any_cast` 失败抛 `std::runtime_error("参数类型转换失败")` |
| `as_or<T>(d)` | 无值或转换失败返回 `d`，不抛异常 |

### 4.2 `Argument` 配置

```cpp
Argument(const std::string& name);
Argument(const std::string& name, const std::string& short_name);
template<typename T> Argument& set_type();
template<typename T> Argument& set_default(const T& val);
Argument& set_required(bool req = true);
Argument& set_help(const std::string& help);
Argument& set_boolean();
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | 参数名，单参数构造产生位置参数 |
| `short_name` | `const std::string&` | 短选项名，双参数构造产生命名选项 |
| `val` | `const T&` | 默认值 |
| `req` | `bool` | 是否必选 |
| `help` | `const std::string&` | 帮助文本 |

`set_type<T>` 的映射：`int` → `integer`，`double` → `real`，`bool` → `boolean`，其他 → `string`。

访问器：`name()`、`short_name()`、`help()`、`type()`、`required()`、`is_positional()`、`default_value()`。

### 4.3 `Args` 取值

```cpp
bool has(const std::string& name) const;
template<typename T> T get(const std::string& name) const;
template<typename T> T get_or(const std::string& name, const T& default_val) const;
const std::vector<std::string>& positional() const;
const std::vector<std::string>& remaining() const;
```

| 接口 | 行为 |
|---|---|
| `has(name)` | 参数是否存在 |
| `get<T>(name)` | 不存在抛 `std::runtime_error("参数不存在: " + name)`，类型不符抛 `std::runtime_error("参数类型转换失败")` |
| `get_or<T>(name, d)` | 不存在或类型不符返回 `d` |
| `positional()` | 未定义的额外位置参数 |
| `remaining()` | 未知选项 |

内部接口（`set_value`、`add_positional`、`add_remaining`、`set_remaining`）由解析器调用，业务代码一般不用。

### 4.4 `ArgumentParser`

```cpp
ArgumentParser(const std::string& program_name);
ArgumentParser& set_description(const std::string& desc);
Argument& add_argument(const std::string& name);
Argument& add_argument(const std::string& name, const std::string& short_name);
Args parse_args(int argc, char* argv[]);
Args parse_args(const std::vector<std::string>& args);
void print_help(std::ostream& os = std::cout) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `program_name` | `const std::string&` | 程序名，出现在帮助首行 |
| `desc` | `const std::string&` | 程序描述 |
| `name` / `short_name` | `const std::string&` | 参数名 |
| `args` | `std::vector<std::string>` | 命令行参数，不含程序名 |

处理流程（`parse_args`，与实现一致）：

1. 建立长选项与短选项到 `Argument*` 的映射。
2. 逐个遍历参数：`--` 之后的全部进 `add_positional`；以 `-` 开头且长度大于 1 的是选项；其余按顺序绑定位置参数。
3. 选项匹配：先精确匹配，失败后对 `--` 开头的选项做前缀匹配（缩写）。
4. 布尔选项直接写入 `true`；其他选项取下一个参数做类型转换，缺值抛异常。
5. 未知选项进 `add_remaining`。
6. 遍历完应用默认值，再校验必选项，缺失抛 `std::runtime_error("缺少必选参数: " + name)`。

## 5. 行为详解

### 5.1 参数解析规则

| 场景 | 行为 |
|---|---|
| `--` 分隔符 | 之后的所有参数按位置参数处理 |
| 位置参数顺序 | 按 `add_argument(name)` 的定义顺序绑定 |
| 额外位置参数 | 超出定义数量的进 `Args::positional()`，不进 `values_` |
| 未知选项 | 进 `remaining()`，不报错 |
| 缩写匹配 | `--ver` 匹配 `--verbose`，取首个前缀匹配 |
| 缩写歧义 | 仍取 std::map 迭代序的首个匹配，不报错 |
| 缺少选项值 | 抛 `std::runtime_error("选项 '<opt>' 缺少参数值")` |
| 类型转换失败 | 抛 `std::runtime_error("参数值解析失败: " + str)` |
| 布尔选项带值 | 不支持，布尔选项直接置 true，值会被当成下一个参数 |

### 5.2 类型转换

| `arg_type` | 转换函数 | 失败 |
|---|---|---|
| `integer` | `std::stoi` | 抛 `参数值解析失败` |
| `real` | `std::stod` | 抛 `参数值解析失败` |
| `boolean` | 小写后比较 `true`、`1`、`yes` | 其余一律 false，不报错 |
| `string` | 原样 | 无 |

> ⚠️ 布尔解析把任何非 `true/1/yes` 的字符串当 false，`"false"`、`"0"`、`"maybe"` 结果相同。需要严格校验用 `get<std::string>` 后自行判断。

**已知编译告警（/W3 下两条 C4101）**：argparse.hpp 内两处 catch 的形参未在 catch 体内引用，
MSVC `/W3` 编译会报 C4101「未引用的局部变量」：

- argparse.hpp:54 —— `catch (const std::bad_any_cast& e)`（`argument_value::as<T>()` 内），
  触发条件：编译且实例化 `as<T>()` 模板（如 `as<std::string>`）。
- argparse.hpp:471 —— `catch (const std::exception& e)`（非模板成员函数 `parse_value` 内），
  触发条件：/W3 编译且走整数/浮点选项解析路径（`parse_value` 内 `std::stoi`/`std::stod` 转换）时。

属库头遗留问题，不影响运行行为；需库侧修复（删除形参名 `e` 或在 catch 内使用该异常对象）。
宿主侧可暂时用 `/wd4101` 压制对应告警。

### 5.3 帮助输出

`print_help` 输出四段：用法行（`用法: <程序名> [选项] <位置参数...>`）、描述、参数详情（类型、默认值、必选标记、帮助文本）、固定选项 `-h, --help`。

> ⚠️ 帮助文本里列出的 `-h, --help` 是打印出来的固定内容，`parse_args` 并不识别 `-h` 或 `--help`。需要帮助退出行为时自行添加 `-h` 参数并在拿到结果后调用 `print_help`。

并发与内存：`ArgumentParser` 与 `Args` 均可复制，无内部同步；解析过程只读参数定义。

## 6. 完整示例

```cpp
#include <parser/argparse/argparse.hpp>
#include <iostream>

int main(int argc, char* argv[]) {
    using namespace parser::argparse;

    // ① 定义参数
    ArgumentParser p("demo");
    p.set_description("解析示例");
    p.add_argument("input").set_required(true).set_help("输入文件");
    p.add_argument("--count", "-c").set_type<int>().set_default(1).set_help("次数");
    p.add_argument("--verbose", "-v").set_boolean();

    // ② 解析
    Args a = p.parse_args(argc, argv);

    // ③ 取值
    std::cout << a.get<std::string>("input") << "\n";
    std::cout << a.get<int>("count") << "\n";
    std::cout << (a.has("verbose") ? "verbose" : "quiet") << "\n";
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

**`positional()` 为什么不包含第一个位置参数？** 定义过的位置参数进 `values_`，用 `get<T>(name)` 取；`positional()` 只收超出定义数量的额外参数，见 [§5.1](#51-参数解析规则)。

**缩写匹配多个选项会报错吗？** 不会。当前实现取 `std::map` 迭代序的首个前缀匹配。要避免歧义，选项名之间不要互为前缀。

**怎么打印帮助？** 调用 `p.print_help()`，可传 `std::ostream`。注意 `-h` 不会被自动识别，见 [§5.3](#53-帮助输出)。

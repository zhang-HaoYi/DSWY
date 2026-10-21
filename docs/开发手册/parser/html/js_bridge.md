# js_bridge 模块手册

> 模块文件：include/parser/html/js_bridge.h（声明）+ src/parser/js_bridge.cpp（实现）
> 职责：定义 JS 执行上下文抽象接口，并按编译开关创建 QuickJS-ng 实现或空实现。
> 交叉链接：[README.md](../README.md)；QuickJS-ng 实现见 [quickjs_ng_context.md](quickjs_ng_context.md)。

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
| 负责 | `js_context` 纯虚接口、`create_js_context` 工厂、编译开关下的实现选择 |
| 不负责 | 具体 JS 引擎调用（QuickJS-ng 由 quickjs_ng_context 负责）；DOM 与脚本对象绑定 |

设计要点：

- 接口头文件不含任何 JS 引擎头文件，业务代码只依赖抽象。
- CMake 选项 `MYLIB_PARSER_ENABLE_JS` 决定是否编译 QuickJS-ng 后端，对应宏 `MYLIB_PARSER_JS_ENABLED`。
- 未启用时工厂返回 null 实现，接口调用全部失败但不崩溃。

## 2. 引入方式与依赖

```cpp
#include <parser/html/js_bridge.h>
```

头文件内部引入 `<string>`、`<functional>`、`<memory>`、`<optional>`。实现文件 `src/parser/js_bridge.cpp` 依据 `MYLIB_PARSER_JS_ENABLED` 选择：

```text
js_bridge.cpp
├── 启用时：#include <parser/html/quickjs_ng_context.h>，返回 quickjs_ng_context
└── 未启用时：定义 null_js_context，所有接口失败
```

| 依赖 | 用途 |
|---|---|
| `message/print.hpp` | 创建上下文时写日志 |
| QuickJS-ng | 仅启用时链接，目标名 `qjs`，由 `mylib_find_quickjs_ng()` 探测 |

## 3. 类型定义

### 3.1 `class js_context`

| 接口 | 类型 | 默认实现 |
|---|---|---|
| `virtual ~js_context()` | 析构 | = default |
| `evaluate_script(const std::string&)` | `bool` | 纯虚 |
| `bind_function(const std::string&, std::function<void()>)` | `bool` | 纯虚 |
| `bind_function_str(const std::string&, std::function<std::string()>)` | `bool` | 纯虚 |
| `get_global_string(const std::string&)` | `std::optional<std::string>` | 纯虚 |
| `execute_pending_jobs()` | `void` | 空实现，可覆盖 |

## 4. API 参考

### 4.1 `evaluate_script`

```cpp
virtual bool evaluate_script(const std::string& code) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `code` | `const std::string&` | JS 源码 |

返回执行是否成功。null 实现返回 false。

### 4.2 `bind_function` 与 `bind_function_str`

```cpp
virtual bool bind_function(const std::string& name, std::function<void()> callback) = 0;
virtual bool bind_function_str(const std::string& name, std::function<std::string()> callback) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | JS 全局函数名 |
| `callback` | `std::function` | C++ 回调，后者返回字符串 |

返回绑定是否成功。null 实现返回 false。

### 4.3 `get_global_string`

```cpp
virtual std::optional<std::string> get_global_string(const std::string& name) = 0;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | JS 全局变量名 |

存在返回变量的字符串值，不存在返回 `std::nullopt`。null 实现返回 `std::nullopt`。

### 4.4 `execute_pending_jobs`

```cpp
virtual void execute_pending_jobs() {}
```

默认空实现。覆盖后用于执行 Promise 微任务，建议每帧调用一次，无任务时开销可忽略。

### 4.5 `create_js_context`

```cpp
std::unique_ptr<js_context> create_js_context();
```

无参数。启用 JS 时返回 `quickjs_ng_context`，否则返回 `null_js_context`。永不返回空指针。

## 5. 行为详解

| 编译状态 | `create_js_context` 返回 | 接口行为 |
|---|---|---|
| `MYLIB_PARSER_JS_ENABLED` 已定义 | `quickjs_ng_context` | 真实执行 JS |
| 未定义 | `null_js_context` | `evaluate_script`、`bind_function`、`bind_function_str` 返回 false；`get_global_string` 返回 `nullopt` |

> ⚠️ 未启用 JS 时不要把返回 false 当成脚本逻辑错误。先判断编译开关或检查 `create_js_context` 的日志行 `[parser::js] JS 引擎未启用`。

构建开关对应关系：

| CMake 选项 | 编译宏 | 依赖探测 |
|---|---|---|
| `MYLIB_PARSER_ENABLE_JS=ON` | `MYLIB_PARSER_JS_ENABLED=1` | `mylib_find_quickjs_ng()`，找不到则告警并退回空实现 |
| `MYLIB_PARSER_ENABLE_JS=OFF` | 无 | 无 |

## 6. 完整示例

```cpp
#include <parser/html/js_bridge.h>
#include <iostream>

int main() {
    // ① 创建上下文（编译开关决定后端）
    auto js = parser::html::create_js_context();

    // ② 绑定 C++ 函数
    bool bound = js->bind_function("greet", [] { std::cout << "hi\n"; });

    // ③ 执行脚本并读取全局变量
    bool ok = js->evaluate_script("var version = '1.0';");
    if (ok) {
        if (auto v = js->get_global_string("version"))
            std::cout << *v << "\n";
    }
    js->execute_pending_jobs();
    std::cout << (bound ? "bound" : "no engine") << "\n";
}
```

启用 QuickJS-ng 时预期输出：

```text
1.0
bound
```

未启用时预期输出：

```text
no engine
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**为什么绑定函数返回 false？** 未启用 JS 引擎时 null 实现一律返回 false。启用后返回 false 只在上下文为空时发生（构造失败后被释放）。

**`bind_function_str` 和 `bind_function` 能用同名吗？** 能，但后绑定的覆盖先前的同名回调，见 [quickjs_ng_context.md §5](quickjs_ng_context.md#5-行为详解)。

**接口里的 `execute_pending_jobs` 为什么有默认实现？** 不用异步脚本的实现可以不覆盖。默认什么都不做。

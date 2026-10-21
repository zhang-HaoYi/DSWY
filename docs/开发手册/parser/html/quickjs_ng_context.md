# quickjs_ng_context 模块手册

> 模块文件：include/parser/html/quickjs_ng_context.h（声明，仅 `MYLIB_PARSER_JS_ENABLED` 时有效）+ src/parser/quickjs_ng_context.cpp（实现）
> 职责：QuickJS-ng 引擎的 JS 上下文实现，承接脚本执行、函数绑定与全局变量读取。
> 交叉链接：[README.md](../README.md)；抽象接口见 [js_bridge.md](js_bridge.md)。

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
| 负责 | QuickJS-ng runtime 与 context 的生命周期、脚本求值、C++ 回调绑定、全局字符串读取 |
| 不负责 | DOM 对象注入；模块加载；异常对象的结构化返回 |

设计要点：

- 头文件整体被 `#ifdef MYLIB_PARSER_JS_ENABLED` 包裹，未启用时引入本头文件等于空操作。
- 构造即创建 `JSRuntime` 与 `JSContext`，析构时释放，无拷贝语义（继承 `js_context` 且含裸指针成员）。
- 绑定回调存在全局映射表，跨上下文共享，见 [§5](#5-行为详解)。

## 2. 引入方式与依赖

```cpp
#ifdef MYLIB_PARSER_JS_ENABLED
#include <parser/html/quickjs_ng_context.h>
#endif
```

头文件内部引入 `js_bridge.h` 与 `<quickjs.h>`。实现文件额外引入 `<iostream>`、`<stdexcept>`、`<unordered_map>`、`<unordered_set>`。

| 依赖 | 用途 |
|---|---|
| QuickJS-ng | `JSRuntime`、`JSContext`、`JS_Eval` 等 API |
| `js_bridge.h` | 基类 `js_context` |

构建配置见 [README.md §7](../README.md#7-依赖与平台)。

## 3. 类型定义

### 3.1 `class quickjs_ng_context`

| 成员 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `runtime_` | `JSRuntime*` | `nullptr` | QuickJS 运行时 |
| `context_` | `JSContext*` | `nullptr` | QuickJS 上下文 |

## 4. API 参考

### 4.1 构造与析构

```cpp
quickjs_ng_context();
~quickjs_ng_context() override;
```

处理流程（与实现一致）：

1. 构造：`JS_NewRuntime()` 失败抛 `std::runtime_error("Failed to create QuickJS runtime")`。
2. `JS_NewContext(runtime_)` 失败则释放 runtime 后抛 `std::runtime_error("Failed to create QuickJS context")`。
3. 析构：先 `JS_FreeContext` 再 `JS_FreeRuntime`，指针置空。

### 4.2 `evaluate_script`

```cpp
bool evaluate_script(const std::string& code) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `code` | `const std::string&` | JS 源码 |

返回是否执行成功。处理流程（与实现一致）：

1. `context_` 为空返回 false。
2. `JS_Eval(context_, code.c_str(), code.size(), "<input>", JS_EVAL_TYPE_GLOBAL)`。
3. 结果是异常时取出异常消息写到 `std::cerr`（前缀 `JS Error: `），返回 false；否则返回 true。
4. 两种情况都释放结果值。

### 4.3 `bind_function` 与 `bind_function_str`

```cpp
bool bind_function(const std::string& name, std::function<void()> callback) override;
bool bind_function_str(const std::string& name, std::function<std::string()> callback) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | JS 全局函数名 |
| `callback` | `std::function` | C++ 回调 |

处理流程（与实现一致）：

1. `context_` 为空返回 false。
2. 把回调写入全局映射 `g_void_cbs` 或 `g_str_cbs`，键为 `name`。
3. `create_bound_function` 创建带 `funcName` 属性的可调用对象，挂到全局对象的 `name` 属性上。
4. 返回 true。

### 4.4 `get_global_string`

```cpp
std::optional<std::string> get_global_string(const std::string& name) override;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | JS 全局变量名 |

处理流程（与实现一致）：

1. 从全局对象取属性。
2. 值为 undefined 或 null 返回 `std::nullopt`。
3. 否则 `JS_ToCString` 转成字符串返回；转换失败也返回 `std::nullopt`。

### 4.5 `execute_pending_jobs`

```cpp
void execute_pending_jobs();
```

循环调用 `JS_ExecutePendingJob` 直到返回值不大于 0。`context_` 为空时直接返回。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| 构造失败 | 抛 `std::runtime_error`，调用方需 try/catch |
| 脚本运行时异常 | `evaluate_script` 返回 false，错误文本写 `std::cerr` |
| 同名函数重复绑定 | 全局映射表覆盖旧回调，JS 侧对象也重新挂载 |
| 回调生命周期 | `g_void_cbs` / `g_str_cbs` 是全局 static，上下文析构后回调仍留存 |
| 多上下文 | 回调映射表跨上下文共享，不同上下文绑定同名函数会互相覆盖 |
| class 注册 | 每个 runtime 记录一次 `JSClassID`，多 runtime 共享同一个 class id |

> ⚠️ 回调存放在全局映射表里，名字是全局命名空间。多个 `quickjs_ng_context` 同时使用时，为回调名加前缀，例如 `ctx1_onEvent`、`ctx2_onEvent`。

> ⚠️ 构造抛异常的接口。用 `create_js_context()` 工厂时也要能处理 `std::runtime_error`，或在 try 块里创建。

并发与内存：`JSRuntime` 与 `JSContext` 非线程安全，同一实例只在一个线程使用；`evaluate_script` 期间触发的 C++ 回调会重入到绑定的 `std::function`。

## 6. 完整示例

```cpp
#ifdef MYLIB_PARSER_JS_ENABLED
#include <parser/html/quickjs_ng_context.h>
#include <iostream>

int main() {
    try {
        // ① 创建上下文
        parser::html::quickjs_ng_context ctx;

        // ② 绑定带返回值的回调
        ctx.bind_function_str("get_name", [] { return std::string("my_lib"); });

        // ③ 执行脚本并读取结果
        if (ctx.evaluate_script("var result = get_name();")) {
            if (auto v = ctx.get_global_string("result"))
                std::cout << *v << "\n";
        }
        ctx.execute_pending_jobs();
    } catch (const std::exception& e) {
        std::cout << e.what() << "\n";
    }
}
#endif
```

启用 QuickJS-ng 时预期输出：

```text
my_lib
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`evaluate_script` 的错误详情在哪？** 只写到 `std::cerr`，返回值仅 true/false。需要异常文本时自己包装一层脚本用 `get_global_string` 取错误变量。

**绑定的函数能在多个 context 里调用吗？** 能，但共享同一份回调映射，同名绑定会互相覆盖，见 [§5](#5-行为详解)。

**为什么要每帧调用 `execute_pending_jobs`？** Promise 微任务在 QuickJS 里排队执行，不主动跑就不会推进。没有异步脚本时调用它只是空转。

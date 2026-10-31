# embedded_tools 开发手册

> 模块文件：`include/AI/agent/embedded_tools.hpp`（声明）+ `src/AI/agent/embedded_tools.cpp`（实现）
> 职责：框架内置的五个内嵌工具（`user_profile` / `task_list` / `focus_window` / `screen_capture` / `sleep`），注册进 AI::tool 的内嵌通道，参数与结果均为 JSON 字符串，结果形状与脚本工具一致；画像与任务列表是进程内内存态，屏幕与焦点窗口经 `perception.hpp` 的抽象接口取数。
> 交叉链接：[03_embedded_tools.md](../tool/03_embedded_tools.md)、[perception.md](./perception.md)、[context_builder.md](./context_builder.md)、[agent.md](./agent.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [03_embedded_tools.md](../tool/03_embedded_tools.md) | AI::tool 的内嵌工具通道：注册、分发、结果契约 | 本模块的五个工具注册进该通道，入参与结果沿用其 JSON 契约，执行分发由 `ToolExecutor` 完成 |
| [perception.md](./perception.md) | 屏幕与焦点窗口的抽象接口与默认适配器 | `focus_window` / `screen_capture` 只经 `foreground_prober` / `screen_grabber` 指针取数，本模块不引用任何 CV 头 |
| [context_builder.md](./context_builder.md) | 上下文装配与【可用工具】渲染 | 五个工具的 name / description / 参数描述转成 `ToolDoc` 后即出现在【可用工具】文本中 |
| [agent.md](./agent.md) | 自流转轮转引擎 | 执行工具块；`screen_capture` 返回的 `image` 字段由它转成多模态图像 part，`note` 进 [屏幕内容] 文本 |

设计要点：

1. 协议一致：参数与结果都是 JSON 字符串，结果形状与脚本工具 stdout 完全相同（成功 `{"status":"success","data":{...}}`，失败 `{"status":"error","error":"..."}`），上层一条分支即可处理两条通道。
2. 内存态托管：画像与任务列表挂在 `AgentToolState` 上，工具回调以 `shared_ptr` 持有同一实例，写入后宿主读字段即得最新值，读回值可直接作为上下文字段。
3. 依赖注入与回落：焦点、截图适配器由 `EmbeddedToolOptions` 注入，留空即回落 `perception.hpp` 的默认工厂；`sleep` 上限同样可注入。
4. 失败全路径收敛：参数非法、语义不合法、感知失败、内部异常一律变成 `status:error` 结果文本，不向调用方抛异常。
5. 图像与文本分字段：`screen_capture` 把单行说明与图像数据放在两个字段，说明文本不含图像数据本体。

## 2. 引入方式与依赖

```cpp
#include "AI/agent/embedded_tools.hpp"
```

```text
embedded_tools.hpp
├── perception.hpp（screen_grabber / foreground_prober 抽象与默认工厂）
├── <memory>（std::shared_ptr）
├── <string>、<vector>
```

实现文件另加 `AI/tool/tool_executor.hpp`（`ToolExecutor` 与内嵌通道类型）、`<nlohmann/json.hpp>`、`<algorithm> <array> <chrono> <cstddef> <cstdint> <exception> <stdexcept> <string_view> <thread> <utility> <vector>`。头文件零 CV / OpenCV 头、零平台头，宿主 include 它不会带进 OpenCV 或 Win32；只有实际走默认屏幕适配器的可执行程序才需要 `mylib_CV` 与 OpenCV 库（实测链接组合见 §7 备注）。

## 3. 类型定义

### 3.1 TaskEntry

| 字段 | 类型 | 说明 |
|---|---|---|
| `id` | `int` | 任务 id：`add` 时取当前最大 id + 1（空表从 1 开始），删除后不复用 |
| `text` | `std::string` | 任务文本，`add` / `update` 均不允许写入空串 |
| `done` | `bool` | 是否已完成，`add` 缺省 `false`，`update` 缺省不改 |

### 3.2 AgentToolState

| 字段 | 类型 | 说明 |
|---|---|---|
| `user_profile` | `std::string` | `user_profile` 工具的画像全文；`action=set` 整体覆盖，宿主读该字段即得当前画像 |
| `tasks` | `std::vector<TaskEntry>` | `task_list` 维护的任务项，保持 `add` 顺序 |

### 3.3 EmbeddedToolOptions

| 字段 | 类型 | 默认 | 说明 |
|---|---|---|---|
| `state` | `std::shared_ptr<AgentToolState>` | 空 → 内部新建 | 内存态宿主；实际使用的实例随 `register_embedded_tools` 返回值交回 |
| `prober` | `std::shared_ptr<foreground_prober>` | 空 → `make_default_foreground_prober()` | 焦点窗口适配器 |
| `grabber` | `std::shared_ptr<screen_grabber>` | 空 → `make_default_screen_grabber()` | 屏幕抓取适配器 |
| `sleep_cap_ms` | `long long` | `k_default_sleep_cap_ms`（60000） | `sleep` 上限；`<=0` 视为默认值 |

### 3.4 五个内置工具

| 工具名 | 一句话描述 | 参数 | `parallel_safe` |
|---|---|---|---|
| `user_profile` | 读写内存态用户画像 | `action`、`value` | `false` |
| `task_list` | 任务增删改查 | `action`、`id`、`text`、`done` | `false` |
| `focus_window` | 查询前台窗口 | 无 | `true` |
| `screen_capture` | 截取整屏并返回说明 + 图像 | 无 | `false` |
| `sleep` | 按毫秒休眠，自带上限钳制 | `ms` | `true` |

## 4. API 参考

### 4.1 register_embedded_tools

```cpp
inline constexpr long long k_default_sleep_cap_ms = 60000;

std::shared_ptr<AgentToolState> register_embedded_tools(
    AI::tool::ToolExecutor& executor,
    const EmbeddedToolOptions& options = {});
```

| 调用情形 | 行为 |
|---|---|
| `options.state` 为空 | 内部新建内存态并随返回值交回宿主 |
| `options.prober` / `options.grabber` 为空 | 分别调用 `make_default_foreground_prober()` / `make_default_screen_grabber()` |
| `options.sleep_cap_ms <= 0` | 上限回落 `k_default_sleep_cap_ms`（60000） |
| 同名工具已注册过 | 内嵌表内同名覆盖（后注册者生效），执行器打一条 `_war`，条目数不变 |
| `executor` 用空脚本清单构造 | 只走内嵌通道，不扫描 `res/tools/`，不启动任何子进程 |

返回值就是画像与任务列表的读写入口：宿主把它持有的字段读回上下文即可，无需额外同步调用。

### 4.2 user_profile

参数表：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `action` | string | 是 | `get` 读取画像；`set` 写入画像（整体覆盖） |
| `value` | string | `action=set` 时必填 | 写入的画像全文 |

返回 JSON 样张（键顺序由序列化容器决定，不固定；`length` 为 UTF-8 字节数）：

```json
{"data":{"action":"set","length":21,"value":"30 岁，喜欢下棋"},"status":"success"}
{"data":{"action":"get","length":21,"value":"30 岁，喜欢下棋"},"status":"success"}
{"error":"action=set 需要字符串参数 value（写入的画像全文）","status":"error"}
{"error":"action 必须是 get 或 set，收到: erase","status":"error"}
```

失败语义：

| 条件 | 返回 |
|---|---|
| 参数不是可解析的 JSON 对象 | `{"status":"error","error":"参数 JSON 非法，无法解析: …"}` 或 `"参数必须是 JSON 对象: …"` |
| 缺 `action` 或类型不是字符串 | `"缺少字符串参数 action（get 读取 / set 写入）"` |
| `action` 既非 `get` 也非 `set` | `"action 必须是 get 或 set，收到: …"` |
| `set` 缺 `value` 或类型不是字符串 | `"action=set 需要字符串参数 value（写入的画像全文）"` |
| 回调内任何异常 | `"user_profile 执行异常: …"` |

调用示例（模型输出的 [工具] 块单行 JSON）：

```text
[工具] {"name":"user_profile","args":{"action":"set","value":"30 岁，喜欢下棋"}}
[工具] {"name":"user_profile","args":{"action":"get"}}
```

宿主读回：`state->user_profile` 即最近一次写入的全文，可直接填进 `AgentInput::user_profile`。

### 4.3 task_list

参数表：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `action` | string | 是 | `add` 新增、`list` 列出、`update` 改写、`remove` 删除 |
| `id` | integer | `update` / `remove` 必填 | 任务 id |
| `text` | string | `add` 必填、`update` 可选 | 任务文本，不允许空串 |
| `done` | boolean | `update` 可选 | 是否完成；缺省表示不改动该字段 |

返回 JSON 样张（键顺序不固定）：

```json
{"data":{"action":"add","count":1,"done":false,"id":1,"text":"写手册"},"status":"success"}
{"data":{"action":"list","count":2,"tasks":[{"done":true,"id":1,"text":"写手册"},{"done":false,"id":2,"text":"跑回归"}]},"status":"success"}
{"data":{"action":"update","done":true,"id":1,"text":"写手册"},"status":"success"}
{"data":{"action":"remove","count":1,"id":1},"status":"success"}
{"error":"action 必须是 add / list / update / remove，收到: delete","status":"error"}
```

失败语义：

| 条件 | 返回 |
|---|---|
| 参数不是 JSON 对象 | 同 §4.2 的参数门文案 |
| 缺 `action` 或类型不是字符串 | `"缺少字符串参数 action（add / list / update / remove）"` |
| `add` 缺 `text` / `text` 为空 | `"action=add 需要字符串参数 text（任务文本）"` / `"action=add 的 text 不能为空"` |
| `update` / `remove` 缺整数 `id` | `"action=… 需要整数参数 id（任务 id）"` |
| `id` 不存在 | `"任务 id=… 不存在"` |
| `update` 既没给 `text` 也没给 `done` | `"action=update 至少给出 text 或 done 之一"` |
| `update` 的 `text` 为空串 | `"action=update 的 text 不能为空"` |
| 未知 `action` | `"action 必须是 add / list / update / remove，收到: …"` |
| 回调内任何异常 | `"task_list 执行异常: …"` |

调用示例：

```text
[工具] {"name":"task_list","args":{"action":"add","text":"写手册"}}
[工具] {"name":"task_list","args":{"action":"list"}}
[工具] {"name":"task_list","args":{"action":"update","id":1,"done":true}}
[工具] {"name":"task_list","args":{"action":"remove","id":1}}
```

宿主读回：`state->tasks`，按 `id` / `text` / `done` 拼成一行文本即可填进 `AgentInput::task_list`。

### 4.4 focus_window

参数表：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| （无参数） | — | — | 不读取任何参数；只要求传入的是 JSON 对象（`"{}"` 即可） |

返回 JSON 样张（键顺序不固定）：

```json
{"data":{"class_name":"","error":"前台窗口查询未实现：仓库内没有前台窗口 API","found":false,"pid":0,"rect":{"bottom":0,"left":0,"right":0,"top":0},"title":""},"status":"success"}
{"data":{"class_name":"Notepad","error":"","found":true,"pid":4321,"rect":{"bottom":600,"left":0,"right":800,"top":0},"title":"记事本"},"status":"success"}
```

失败语义：

| 条件 | 返回 |
|---|---|
| 参数不是 JSON 对象 | 同 §4.2 的参数门文案 |
| 默认适配器（仓库内没有前台窗口 API） | **`status=success`**，`found=false`、`title` 空、`rect` 与 `pid` 全 0、`error` 为不支持说明文本 |
| 注入的适配器查到窗口 | `status=success`、`found=true` 并回填四个字段，`error` 为空串 |
| 适配器指针为空（只有绕过注册函数手工构造才会出现） | `"foreground_prober 为空，无法查询焦点窗口"` |
| 回调内任何异常 | `"focus_window 执行异常: …"` |

调用示例：

```text
[工具] {"name":"focus_window","args":{}}
```

### 4.5 screen_capture

参数表：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| （无参数） | — | — | 不读取任何参数；只要求传入的是 JSON 对象 |

返回 JSON 样张（键顺序不固定，`image.data` 此处截断展示）：

```json
{"data":{"height":1080,"image":{"bytes":6220800,"data":"iVBORw0KGgoAAAANSUhEUgAA...","encoding":"base64","height":1080,"mime":"image/png","width":1920},"mime":"image/png","note":"已截取屏幕 1920x1080（PNG），图像数据在 image 字段；[屏幕内容] 只写本行说明，不带图像数据","width":1920},"status":"success"}
{"error":"屏幕抓取失败: 屏幕抓取仅支持 Windows（默认适配器依赖 CV::capture::ScreenCapture）","status":"error"}
```

字段分工：`data.note` 是给文本回灌用的**一行**说明；`data.image` 是给多模态消息用的图像对象（`mime` / `encoding` / `width` / `height` / `bytes`（原始字节数）/ `data`（base64 文本））。

失败语义：

| 条件 | 返回 |
|---|---|
| 参数不是 JSON 对象 | 同 §4.2 的参数门文案 |
| `grab()` 返回 `ok=false` | `"屏幕抓取失败: " + perception 侧的 error 文本` |
| 抓取器指针为空（只有绕过注册函数手工构造才会出现） | `"screen_grabber 为空，无法截取屏幕"` |
| 帧尺寸与字节数不匹配、编码或内存异常 | `"screen_capture 执行异常: …"` |

调用示例：

```text
[工具] {"name":"screen_capture","args":{}}
```

### 4.6 sleep

参数表：

| 参数 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `ms` | integer | 是 | 休眠毫秒数；必须是 JSON 整数（`50.5`、`"500"` 都落到同一条缺参文案） |

返回 JSON 样张（键顺序不固定）：

```json
{"data":{"action":"sleep","cap_ms":60000,"clamped":false,"requested_ms":100,"slept_ms":100},"status":"success"}
{"data":{"action":"sleep","cap_ms":60000,"clamped":true,"requested_ms":60500,"slept_ms":60000},"status":"success"}
{"error":"缺少整数参数 ms（休眠毫秒数）","status":"error"}
```

失败语义：

| 条件 | 返回 |
|---|---|
| 缺 `ms` 或不是整数 | `"缺少整数参数 ms（休眠毫秒数）"` |
| 参数不是 JSON 对象 | 同 §4.2 的参数门文案 |
| 回调内任何异常 | `"sleep 执行异常: …"` |

调用示例：

```text
[工具] {"name":"sleep","args":{"ms":500}}
```

## 5. 行为详解

五个工具共用同一条执行流水（`ToolExecutor` 先查内嵌表、命中后调用本模块回调）：

| 步 | 动作 | 失败处理 |
|---|---|---|
| 1 | 非抛解析参数文本 | 解析失败 → `{"status":"error","error":"参数 JSON 非法，无法解析: …"}`（原文截断 160 字节） |
| 2 | 顶层必须是 `object` | 否则 → `"参数必须是 JSON 对象: …"` |
| 3 | 各工具做语义校验（`action` / `id` / `ms` 等） | 缺参、取值非法 → 该工具的错误文案，见 §4 各表 |
| 4 | 执行：读写内存态 / 调感知适配器 / PNG 编码 / 休眠 | 感知失败与内部异常各自折叠成 `status:error` 文本 |
| 5 | 组装 `{"status":…}` JSON 文本 | 序列化异常回落硬编码的 `{"status":"error","error":"结果序列化失败"}` |

`parallel_safe` 声明与理由：

| 工具 | `parallel_safe` | 理由 |
|---|---|---|
| `user_profile` | `false` | 共享内存态写入，无内置锁 |
| `task_list` | `false` | 同上 |
| `focus_window` | `true` | 只读感知，默认实现无共享可变状态；注入实现的线程安全由宿主保证 |
| `screen_capture` | `false` | 同步阻塞截屏，桌面捕获会话本身是独占资源 |
| `sleep` | `true` | 纯等待，不访问任何共享状态 |

> ⚠️ `sleep` 的上限钳制是硬行为。现象：`ms=60500` 不会真的睡 60.5 秒，而是被夹取成 `60000` 并在结果里回报 `requested_ms=60500 / slept_ms=60000 / clamped=true`；负值夹取成 0，同样 `clamped=true`；上限默认 60000ms，可用 `EmbeddedToolOptions::sleep_cap_ms` 改（`<=0` 回落默认值）。规避：模型可以放心自控节奏，宿主不会被一条超大 `ms` 挂死；需要判断是否被夹取就看 `clamped` 字段，不要拿 `requested_ms` 当实际耗时。

> ⚠️ 图像与文本的分工在本模块就已切开。现象：`data.note` 是单行说明，实测 1920x1080 时长 122 字节（UTF-8），既不含图像数据本体、也不出现编码字样；`data.image.data` 才是 8296560 字符的 base64 文本。分工边界：本工具负责**返回可分离的形状**，把 `image.data` 转成多模态图像 part、把 `note` 写进 [屏幕内容] 文本字段，由 `AI::agent` 的轮转引擎与工具桥接模块（`agent.cpp` / `tool_bridge.cpp`）完成——本模块不接触消息结构。规避：任何把 `data.image` 整体拼进上下文的做法都会把图像数据带进文本，上层只应取 `note`。

> ⚠️ `focus_window` 的默认语义是「查不到」而不是「执行失败」。现象：默认适配器下 `status` 恒为 `success`、`found` 恒为 `false`、`error` 恒为「前台窗口查询未实现：仓库内没有前台窗口 API」，进程内首调打一条 `_war`。判定能力缺口看 `data.found` 与 `data.error`，不要按 `status` 判断；增强前台窗口能力的入口见 [perception.md](./perception.md) 的替换指引。规避：[用户意图] 中的焦点部分在能力补齐前恒为空，属已知缺口。

其他行为约定：

- 结果键顺序：模块自身按键名字典序输出（JSON 库默认行为，同输入逐字节可重现）；经 `ToolExecutor::execute` 返回时会再经工具通道的 JSON 容器序列化一次，键顺序可能改变——样张只保证字段与取值，不保证顺序。
- 内存态无锁：`AgentToolState` 自身不加锁，串行性由上表的 `parallel_safe` 与上层调度决定；同一线程内写后读回无需同步。
- 重复注册是覆盖不是追加：同一 `ToolExecutor` 上再次调用 `register_embedded_tools` 仍是 5 条，执行器侧每条打一条 `_war`。
- 五个名字与脚本工具同名时内嵌优先命中（执行器打 `_war`），脚本入口不会被启动。
- `screen_capture` 的 PNG 走「存储块」deflate（不压缩、零第三方依赖），产物是标准 PNG：块 CRC 与 GDI+ 解码均校验通过，体积与原始帧同量级（1920x1080 → 6222418 字节）。

## 6. 旧版兼容接口

无。

## 7. 完整示例

含全部所需 include，可直接编译（链接组合见备注）：

```cpp
#include "AI/agent/context_builder.hpp"
#include "AI/agent/embedded_tools.hpp"
#include "AI/agent/perception.hpp"
#include "AI/tool/tool_executor.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

using json = nlohmann::json;
using namespace AI::agent;

namespace {

    // 直接调用已注册工具的回调，返回结果 JSON 文本。
    // 生产路径是 ToolExecutor::execute：分发先查内嵌表，命中后调的就是同一个回调，
    // 返回同一段 JSON 文本（执行器会再序列化一次，键顺序可能与这里不同）。
    std::string call(const AI::tool::ToolExecutor& executor, const std::string& name,
                     const std::string& args_json) {
        for (const auto& tool : executor.list_embedded_tools()) {
            if (tool.name == name && tool.handler) return tool.handler(args_json);
        }
        return R"({"status":"error","error":"工具未注册"})";
    }

    // 参数描述 → ToolDoc::parameters_text（生产侧由工具桥接模块完成，此处内联演示）
    std::string params_text_of(const AI::tool::EmbeddedTool& tool) {
        if (!tool.parameters || !tool.parameters->is_object()) return std::string();
        const auto& object = tool.parameters->as_object();
        std::vector<std::string> keys;
        for (const auto& entry : object) keys.push_back(entry.first);
        std::sort(keys.begin(), keys.end());
        std::string text;
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const auto& value = object.at(keys[i]);
            if (i != 0) text += "；";
            text += keys[i] + " (" +
                    (value.is_object() && value["type"].is_string() ? value["type"].as_string() : "?") + ") " +
                    (value.is_object() && value["description"].is_string() ? value["description"].as_string() : "");
        }
        return text;
    }

}

int main() {
    // 1. 注册五个内置内嵌工具（空脚本清单：只用内嵌通道，不扫描 res/tools/）
    AI::tool::ToolExecutor executor{std::vector<AI::tool::ToolList>{}};
    const auto state = register_embedded_tools(executor);
    std::cout << "已注册 " << executor.list_embedded_tools().size() << " 个内嵌工具\n\n";

    // 先取结果再整行输出：日志行与输出行互不穿插，便于逐行阅读
    const auto show = [&executor](const std::string& label, const std::string& name,
                                  const std::string& args_json) {
        const std::string result = call(executor, name, args_json);
        std::cout << label << result << '\n';
    };

    // 2. user_profile：写画像 → 读回（写后立即可读）
    show("user_profile set: ", "user_profile", R"({"action":"set","value":"30 岁，喜欢下棋"})");
    std::cout << "宿主读回: " << state->user_profile << '\n';
    show("user_profile get: ", "user_profile", R"({"action":"get"})");
    std::cout << '\n';

    // 3. task_list：增 → 改 → 查
    show("task add:    ", "task_list", R"({"action":"add","text":"写手册"})");
    show("task add:    ", "task_list", R"({"action":"add","text":"跑回归"})");
    show("task update: ", "task_list", R"({"action":"update","id":1,"done":true})");
    show("task list:   ", "task_list", R"({"action":"list"})");
    show("task 非法动作: ", "task_list", R"({"action":"delete","id":1})");
    std::cout << '\n';

    // 4. focus_window：默认适配器恒空（仓库内没有前台窗口 API）
    show("focus_window: ", "focus_window", "{}");
    std::cout << '\n';

    // 5. sleep：正常休眠；超限请求被夹取并如实回报（默认上限 60000ms，
    //    这里用 1000ms 上限的第二个执行器演示，避免示例等满 60 秒）
    show("sleep: ", "sleep", R"({"ms":100})");
    AI::tool::ToolExecutor short_cap{std::vector<AI::tool::ToolList>{}};
    EmbeddedToolOptions capped_options;
    capped_options.sleep_cap_ms = 1000;
    register_embedded_tools(short_cap, capped_options);
    {
        const std::string result = call(short_cap, "sleep", R"({"ms":90000})");
        std::cout << "sleep 超限(cap=1000): " << result << '\n';
    }
    std::cout << '\n';

    // 6. screen_capture：一行说明与图像数据分两个字段（这里只打印长度，不打印图像本体）
    {
        const json shot = json::parse(call(executor, "screen_capture", "{}"));
        const json image = shot["data"]["image"];
        std::cout << "screen_capture note: " << shot["data"]["note"] << '\n';
        std::cout << "screen_capture image: mime=" << image["mime"]
                  << " width=" << image["width"] << " height=" << image["height"]
                  << " data=" << image["data"].get<std::string>().size() << " 字符（不进文本）\n\n";
    }

    // 7. 参数描述转 ToolDoc 后渲染【可用工具】（模型看到的工具清单）
    std::vector<ToolDoc> docs;
    for (const auto& tool : executor.list_embedded_tools()) {
        docs.push_back(ToolDoc{tool.name, tool.description, params_text_of(tool)});
    }
    std::cout << "【可用工具】\n" << render_tools(docs) << '\n';

    // 8. 读回的画像直接作为 [用户画像] 字段进入上下文
    AgentInput input;
    input.user_profile = state->user_profile;
    input.user_message = "你好";
    const std::string context = render_context(Preset{}, input, docs);
    const std::size_t begin = context.find("[用户画像]");
    const std::size_t end = context.find('\n', begin);
    std::cout << "\n上下文片段: " << context.substr(begin, end - begin) << '\n';
    return 0;
}
```

**实测输出**（方括号 ANSI 颜色码已剥除，`[12804]` / `[9324]` 为日志线程号，随运行变化）：

```text
已注册 5 个内嵌工具

user_profile set: {"data":{"action":"set","length":21,"value":"30 岁，喜欢下棋"},"status":"success"}
宿主读回: 30 岁，喜欢下棋
user_profile get: {"data":{"action":"get","length":21,"value":"30 岁，喜欢下棋"},"status":"success"}

task add:    {"data":{"action":"add","count":1,"done":false,"id":1,"text":"写手册"},"status":"success"}
task add:    {"data":{"action":"add","count":2,"done":false,"id":2,"text":"跑回归"},"status":"success"}
task update: {"data":{"action":"update","done":true,"id":1,"text":"写手册"},"status":"success"}
task list:   {"data":{"action":"list","count":2,"tasks":[{"done":true,"id":1,"text":"写手册"},{"done":false,"id":2,"text":"跑回归"}]},"status":"success"}
task 非法动作: {"error":"action 必须是 add / list / update / remove，收到: delete","status":"error"}

[12804] |WAR|<AI_Agent_Perception>前台窗口查询未实现：仓库内没有前台窗口 API，焦点窗口恒为空；增强 CV 后替换 src/AI/agent/perception_cv.cpp 即可启用
focus_window: {"data":{"class_name":"","error":"前台窗口查询未实现：仓库内没有前台窗口 API","found":false,"pid":0,"rect":{"bottom":0,"left":0,"right":0,"top":0},"title":""},"status":"success"}

sleep: {"data":{"action":"sleep","cap_ms":60000,"clamped":false,"requested_ms":100,"slept_ms":100},"status":"success"}
sleep 超限(cap=1000): {"data":{"action":"sleep","cap_ms":1000,"clamped":true,"requested_ms":90000,"slept_ms":1000},"status":"success"}

[12804] |INF|<CV_ScreenCapture> 初始化成功
[9324] |INF|<CV_ScreenCapture> 捕获线程启动
[9324] |INF|<CV_ScreenCapture> 捕获线程收到退出信息
[9324] |INF|<CV_ScreenCapture> 捕获线程退出
[12804] |INF|<CV_ScreenCapture> 捕获线程已停止
[12804] |INF|<CV_ScreenCapture> 未运行，不需要停止
screen_capture note: "已截取屏幕 1920x1080（PNG），图像数据在 image 字段；[屏幕内容] 只写本行说明，不带图像数据"
screen_capture image: mime="image/png" width=1920 height=1080 data=8296560 字符（不进文本）

【可用工具】
工具名: focus_window
描述: 查询当前前台（焦点）窗口的标题、类名、进程与矩形；默认适配器尚未实现查询时返回 found=false 与说明文本
参数: （无参数）

工具名: screen_capture
描述: 截取当前整屏画面，返回一行 note 说明与 image 字段（PNG + base64）；note 供文本回灌，image 供多模态图像附件
参数: （无参数）

工具名: sleep
描述: 按毫秒休眠，用于自行控制轮转节奏；超过上限的请求被夹取并在结果中如实回报
参数: ms (integer) 休眠毫秒数；负值按 0 处理，超过上限（默认 60000）夹取为上限值，结果中如实回报

工具名: task_list
描述: 维护任务清单（内存态）：add 新增、list 列出、update 改写、remove 删除
参数: action (string) 操作：add 新增、list 列出、update 改写、remove 删除；done (boolean) update 可选：是否已完成，缺省不改动；id (integer) update 与 remove 必填：任务 id；text (string) add 必填、update 可选：任务文本

工具名: user_profile
描述: 读取或写入当前会话的用户画像（内存态，action=set 整体覆盖）
参数: action (string) 操作：get 读取画像，set 写入画像（整体覆盖）；value (string) action=set 时必填：写入的画像全文

上下文片段: [用户画像] 30 岁，喜欢下棋
```

> 示例已实测：本程序在 MSVC x64（`/std:c++20` `/EHsc` `/MD` `/utf-8`）下编译，链接 `mylib_ai_agent.lib`、`mylib_ai_tool.lib`、`mylib_ai_client.lib`、`mylib_parser.lib`、`mylib_file.lib`、`mylib_message.lib`、`mylib_communication.lib`、`mylib_python.lib`、`mylib_debug.lib`、`mylib_CV.lib` 与 `opencv_core4` / `opencv_imgproc4` / `opencv_highgui4` 后运行，输出与上方文本逐字节一致（日志线程号随运行变化）。示例里的 `call()` 直接取已注册工具的回调，是为了省去构造请求对象的样板：生产路径是 `ToolExecutor::execute`，分发先查内嵌表、命中后调的就是同一个回调，返回同一段 JSON 文本（执行器会再序列化一次，键顺序可能不同）。同批另跑了一份针对本模块的自动断言，87 项全部通过：五个工具注册与描述可见、参数描述转 `ToolDoc` 后五个工具全部出现在【可用工具】与 `render_context` 输出中、画像与任务写后立即读回且读回值可直接进上下文字段、五工具对四类非法参数（不可解析 / 空串 / 非对象 / 截断对象）一律返回 `status:error`、`sleep` 上限两档实测（注入 80ms 上限时请求 100000 → 实睡 80ms；默认上限请求 60500 → 实睡 60000，约 60 秒，`clamped=true`）、`focus_window` 默认恒空且不抛异常、`screen_capture` 说明与图像可分离且说明不含图像数据（产物经块 CRC 校验与 GDI+ 解码双重验证，1920x1080 与 64x48 各一份）。

## 8. 常见问题

**画像与任务列表会存盘吗？** 不会。两者是 `AgentToolState` 的内存字段，进程退出即消失；需要持久化由宿主在轮次回调里自己落盘，框架不代管。

**`focus_window` 一直返回 `found=false` 是故障吗？** 不是。仓库内没有前台窗口 API，`probe()` 恒返回空并只打一次 `_war`，结果 `status` 仍是 `success`、`error` 里写着原因。补齐能力只需改 `perception_cv.cpp`，工具侧一行不动，详见 [perception.md](./perception.md)。

**`screen_capture` 的图像数据会混进上下文文本吗？** 不会，只要上层按分工取字段：`note` 是一行说明且不含图像数据本体，`image.data` 只应被轮转引擎取去做多模态图像 part。把 `data` 整段拼进文本才是错误用法。

**`sleep` 会不会让宿主卡死？** 不会。超限请求按上限夹取（默认 60000ms，可注入修改），负值按 0，结果里 `requested_ms` / `slept_ms` / `clamped` 三项如实回报实际睡了多久。

**参数写错会崩吗？** 不会。参数不是合法 JSON 对象时在入口就被挡下，返回 `{"status":"error","error":"参数 JSON 非法，无法解析: …"}`；语义错误同样走 `status:error`；回调全路径捕获异常，即便有序列化异常穿透也会被执行器兜住。

**内嵌工具会盖住同名脚本工具吗？** 会。执行分发先查内嵌表再查脚本表，同名时内嵌优先并打一条 `_war`——这正是用 C++ 实现顶掉慢脚本的手段，出现告警即说明需要清理其中一方。

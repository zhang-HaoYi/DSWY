# AI Tool — C++ 内嵌工具通道

> 适用版本：`AI/tool` 内嵌通道（`embedded_tool.hpp` + `ToolExecutor` 扩展）
> 适用读者：需要在宿主进程内直接提供工具、不想发布脚本目录的开发者
> 关联文档：[架构与设计](./01_architecture.md) · [工具编写规则](./02_tool_writing_rules.md)

## 为什么需要内嵌通道

脚本通道（`res/tools/<name>/main.*`）把工具能力外置成文件，优点是「改脚本不用重编宿主」，代价是每次调用都要起子进程、走 venv、解析 stdout。对于**纯 C++ 就能算完的轻量能力**（例如时间戳、字符串处理、内存里的注册表查询），这套开销明显偏重，而且工具分发还要求宿主旁边必须躺着一个 `res/tools/` 目录。

内嵌通道提供了第二条并列的路：工具以 C++ 回调的形式注册进 `ToolExecutor`，调用时就在当前进程内执行，协议形状与脚本工具**完全一致**，因此上层（LLM 编排、MCP 服务端）不需要为自己注册的工具写特例分支。

## 两条通道的定位对比

| 维度 | 脚本通道（res/tools/） | 内嵌通道（EmbeddedTool） |
|------|------------------------|--------------------------|
| 入口形态 | `main.py` / `main.bat` / `main.ps1` / `main.exe` | C++ `std::function` 回调 |
| 执行方式 | 子进程（py 走 venv argv，其余走临时文件） | 宿主进程内直接调用 |
| 运行依赖 | Python 解释器 / venv / uv / 系统 shell | 无（随宿主一起链接） |
| 启动成本 | 每次调用数毫秒到数百毫秒（解释器 + 依赖） | 一次函数调用 |
| 部署形态 | 必须随包分发 `res/tools/` 目录 | 编进二进制，无外部文件 |
| 崩溃隔离 | 子进程崩溃不影响宿主 | 回调崩溃即宿主崩溃（⚠️ 见下） |
| 并发资格 | 无（`resident` 常驻模式尚未支持） | 由 `parallel_safe` 声明，可参与工具块并行 |
| 热更新 | 改脚本即生效，无需重编 | 需重编宿主 |
| 适用场景 | 需要 Python 生态、需要独立演进、第三方贡献 | 轻量计算、宿主内部状态查询、性能敏感路径 |

⚠️ **崩溃不是异常**：`ToolExecutor` 能兜住回调抛出的 C++ 异常（转成 `error::fail`），但兜不住段错误、`std::abort`、栈溢出。内嵌回调里不要做未校验的裸指针解引用、不要在无保护的情况下调用第三方 C 库。

## `EmbeddedTool` 结构

定义在 `include/AI/tool/embedded_tool.hpp`：

```cpp
using embedded_tool_handler = std::function<std::string(std::string_view args_json)>;

struct EmbeddedTool {
    std::string name;
    std::string description;
    std::shared_ptr<parser::json::json_value> parameters;
    embedded_tool_handler handler;
    bool parallel_safe = true;
};
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `name` | `std::string` | 工具名。与脚本表共用同一命名空间，同名时内嵌优先（见下）；不能为空 |
| `description` | `std::string` | 功能描述，供上层拼装给模型的工具清单 |
| `parameters` | `std::shared_ptr<parser::json::json_value>` | 参数描述，形状对齐脚本工具 `call_word.parameters`；可为 `nullptr`（无参工具） |
| `handler` | `embedded_tool_handler` | 执行回调。入参为 `args` 字段序列化后的 JSON 字符串（非对象时为 `"{}"`），返回结果 JSON 字符串 |
| `parallel_safe` | `bool` | 是否允许在工具块内被并行调度。默认 `true`；回调若访问非线程安全的共享状态应显式置 `false` |

`handler` 的签名用 `std::string_view` 接参而不是 `const std::string&`，是为了让调用方与实现方都不必为每次调用拷一份参数字符串；但**回调不得把该 `string_view` 存起来**——它指向的缓冲区只在本次调用期间有效。

## 结果 JSON 契约

内嵌工具的返回值**必须**与脚本工具 stdout 同形状，否则上层无法用同一套逻辑处理两条通道。

成功：

```json
{"status": "success", "data": {"sum": 3}}
```

失败（业务层失败，例如参数语义不合法）：

```json
{"status": "error", "error": "参数 b 必须为正数"}
```

⚠️ **两种失败要分清**：

- **契约层失败**（回调返回空串、返回非 JSON、抛异常）由 `ToolExecutor` 拦截，直接变成 `ToolResult::failure(error::fail, "内嵌工具…")`，调用方拿到的是 `result` 失败，**看不到** JSON；
- **业务层失败**（回调返回合法的 `{"status":"error"}`）是**成功返回的 JSON**，`result.ok()` 为 `true`，失败信息在 JSON 的 `status` 字段里。

这与脚本工具的行为完全一致（脚本打印 `{"status":"error"}` 时也是 `result.ok() == true`），上层据此统一判断。

## 四种失败路径的确定行为

`execute()` 命中内嵌表后，按以下顺序做检查，任一步失败即返回，**不会调用后续步骤**：

| # | 失败路径 | 判定条件 | 返回 error 码 | 中文消息 |
|---|----------|----------|---------------|----------|
| 1 | 参数 JSON 非法 | `args` 序列化后再解析失败，或解析结果为 `null` | `error::fail` | `内嵌工具参数JSON非法: <解析异常描述>` |
| 2 | handler 抛异常 | 回调抛出 `std::exception` | `error::fail` | `内嵌工具执行异常: <e.what()>` |
| 2' | handler 抛非标准异常 | 回调抛出非 `std::exception` | `error::fail` | `内嵌工具执行异常: 未知异常` |
| 2'' | handler 未设置 | 注册时 `handler` 为空（`std::function` 无目标） | `error::fail` | `内嵌工具执行异常: 回调未设置` |
| 3 | 返回空串 | 返回值为 `""` | `error::fail` | `内嵌工具无输出` |
| 4 | 结果不是合法 JSON | `json_value::parse` 抛出，或解析结果为 `null` | `error::fail` | `内嵌工具结果不是有效JSON: <原始返回串>` |

补充说明：

- 路径 1 的「不调用 handler」是硬保证——参数非法时回调根本不会被执行；
- 路径 1 经由公开 API（`execute` 接收已解析的 `json_value`）**不会触发**：`args` 字段是 `object` 时序列化结果必然是合法 JSON，非 `object` 时回落 `"{}"` 同样合法。它是一道**防御性守卫**，用于在未来放宽入参来源（例如复用外部手写字符串）时保持失败模式确定，不要依赖它做业务校验；
- 四类失败都是 `error::fail`，不是 `error::not_found`（工具确实找到了）也不是 `error::unknown`（原因明确）；
- 四条路径都**不向调用方抛出任何异常**：`execute()` 对 handler 调用与 JSON 解析全部包在 `try/catch` 内，`catch (...)` 兜底。
- 成功路径会打 `print(MES::_inf, "<ToolExecutor>内嵌工具 {} 执行成功", name)`；注意这条日志**不会**打印工具输出内容（脚本通道会打印），避免内嵌工具的敏感数据落进日志。

## 同名冲突规则

若某个 `name` 同时存在于内嵌表与脚本表：

1. **内嵌优先**——执行的是内嵌回调，脚本入口不会被启动；
2. 命中内嵌后立即打一条告警：

```
<ToolExecutor>工具名 <name> 同时存在于内嵌表与脚本表，已优先使用内嵌工具
```

日志级别 `MES::_war`。设计意图是「让内嵌覆盖脚本」成为可控的替换手段（例如用 C++ 版本顶掉一个慢脚本），同时不静默——出现告警说明存在配置冲突，通常应清理其中一方。

内嵌表**内部**同名重复注册时，后注册者覆盖先注册者，并打 `MES::_war`：

```
<ToolExecutor>内嵌工具 <name> 重复注册，后者覆盖前者
```

## `ToolExecutor` 新增接口

```cpp
// 接受调用方已扫描好的脚本工具列表，不再扫描
explicit ToolExecutor(std::vector<ToolList> tools);

// 注册一个内嵌工具（线程安全）
void register_embedded_tool(EmbeddedTool tool);

// 列举已注册的内嵌工具
const std::vector<EmbeddedTool>& list_embedded_tools() const;

// 列举脚本工具清单
const std::vector<ToolList>& list_tools() const;
```

### 构造重载：「清单只扫一次」

默认构造 `ToolExecutor()` 内部调用 `init_tool_list()`，会遍历 `res/tools/` 并对每个工具执行 `--requirements` / `--help`，属于**重操作**。需要多个执行器实例（例如 UI 线程一个、MCP 服务端一个），或需要先拿到清单再决定构造参数时，应改为：

```cpp
std::vector<AI::tool::ToolList> tools;
AI::tool::init_tool_list(tools);              // 只扫描这一次
AI::tool::ToolExecutor a(tools);              // 共享同一份清单
AI::tool::ToolExecutor b(std::move(tools));   // 移动进去，零拷贝
```

该构造只做 `std::move` 赋值，**既不扫描也不重装依赖**，因此不能替代默认构造来完成首次环境准备。

### 访问器

- `list_embedded_tools()` / `list_tools()` 都返回**内部表的 const 引用**，不产生拷贝；
- `list_tools()` 无需加锁：脚本清单在构造完成后即只读；
- `list_embedded_tools()` 在返回前加锁建立一次同步，但因返回的是引用，**锁的生存期不覆盖调用方的遍历**。因此遍历期间不得并发调用 `register_embedded_tool`——这是有意的取舍：接口保持轻量，代价是注册须在启动期完成。

## 并发与线程安全

本实现选择的策略是：**注册集中在启动期 + 读路径加锁拷贝**。

| 操作 | 加锁情况 | 说明 |
|------|----------|------|
| `register_embedded_tool` | 全程持 `m_mutex` | 写入侧独占，保证表状态一致 |
| `execute()` 内嵌查找 | 持 `m_mutex` 完成线性查找，**拷贝出 handler 后立刻释放锁**再调用 | 长耗时回调不占锁；回调内再次访问执行器（注册/列举）不会死锁 |
| `execute()` 脚本遍历 | 无锁 | `tool_list_info` 构造后只读 |
| `list_embedded_tools` | 返回前持锁一次 | 见上节限制 |
| `list_tools` | 无锁 | 只读 |

两条由此推出的使用约定：

1. **锁内不执行业务**：`execute()` 的临界区只有一次 `std::function` 拷贝，因此多个线程可以并发执行内嵌工具（是否真的并行由 `parallel_safe` 与上层调度决定，执行器本身不串行化）；
2. **`ToolExecutor` 不可拷贝/移动**：持有 `std::mutex`。请以引用、指针或 `std::unique_ptr` 传递，不要按值放进容器。

⚠️ `register_embedded_tool` 与 `execute` 并发是安全的；但 `list_embedded_tools()` 返回的引用与并发注册之间存在窗口。若确实需要「边注册边遍历」，请自行在外层加锁，或把注册全部前置到启动期。

## 完整示例

```cpp
#include <AI/tool/tool_executor.hpp>
#include <parser/json/json_value.h>
#include <string>

using namespace parser::json;

// 步骤 1：写回调——入参是参数 JSON 字符串，返回结果 JSON 字符串
static std::string add_handler(std::string_view args_json) {
    auto args = json_value::parse(args_json);      // 参数已由执行器校验过，此处可放心解析
    const double a = args["a"].is_number() ? args["a"].as_number() : 0.0;
    const double b = args["b"].is_number() ? args["b"].as_number() : 0.0;

    json_value::object_type data;
    data["sum"] = json_value(a + b);

    json_value::object_type out;
    out["status"] = json_value(std::string("success"));
    out["data"]   = json_value(std::move(data));
    return json_value(std::move(out)).serialize();
}

int main() {
    // 步骤 2：构造执行器（默认构造会扫描 res/tools/；纯内嵌场景可传空清单）
    AI::tool::ToolExecutor executor{std::vector<AI::tool::ToolList>{}};

    // 步骤 3：描述并注册
    AI::tool::EmbeddedTool tool;
    tool.name = "math_add";
    tool.description = "两个数相加";
    tool.parameters = std::make_shared<parser::json::json_value>(
        parser::json::json_value::object_type{
            {"a", parser::json::json_value("number")},
            {"b", parser::json::json_value("number")}
        });
    tool.handler = add_handler;
    tool.parallel_safe = true;
    executor.register_embedded_tool(std::move(tool));

    // 步骤 4：按模型输出规范构造调用
    json_value::object_type call;
    call["name"] = json_value(std::string("math_add"));
    json_value::object_type call_args;
    call_args["a"] = json_value(1.0);
    call_args["b"] = json_value(2.0);
    call["args"] = json_value(std::move(call_args));

    auto result = executor.execute(
        std::make_shared<json_value>(std::move(call)));

    // 步骤 5：取结果——ok() 为真表示回调按契约返回了合法 JSON
    if (result.ok()) {
        const auto& data = (*result.value())["data"];
        // data["sum"] == 3
        print(MES::_inf, "<math_add>结果: {}", (*result.value()).serialize());
    } else {
        print(MES::_err, "<math_add>失败: {}", result.error_string());
    }
    return 0;
}
```

典型输出（`MES::_inf`）：

```
<ToolExecutor>注册内嵌工具 math_add
<ToolExecutor>内嵌工具 math_add 执行成功
<math_add>结果: {"data":{"sum":3},"status":"success"}
```

（`json_value::serialize()` 按 `unordered_map` 迭代序输出键，因此 `data` / `status` 的先后不固定。）

## 检查清单

新写一个内嵌工具时逐条确认：

- [ ] `name` 全局唯一，且不与既有脚本工具重名（否则每次调用都会打 `_war`）
- [ ] 回调返回**合法 JSON**，成功时带 `status`/`data`，失败时带 `status`/`error`
- [ ] 回调内部自行校验参数语义；不要靠抛异常传递业务错误（用 `{"status":"error"}`）
- [ ] 回调不捕获、不存储 `string_view` 入参
- [ ] 访问共享可变状态时把 `parallel_safe` 置 `false`
- [ ] 不在回调里做段错误级操作，异常与崩溃上界清楚
- [ ] 有副作用或长耗时的回调自己打日志，执行器的成功日志不含输出内容

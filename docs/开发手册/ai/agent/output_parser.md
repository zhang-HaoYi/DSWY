# output_parser 开发手册

> 模块文件：`include/AI/agent/output_parser.hpp`（声明）+ `src/AI/agent/output_parser.cpp`（实现）
> 职责：把模型的原始回复解析成结构化的 `AgentOutput`——标记协议为主、整体 JSON 封底，两套协议皆失败返回 `ok=false`，全程不抛异常。
> 交叉链接：[context_builder.md](./context_builder.md)、[agent.md](./agent.md)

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
| [context_builder.md](./context_builder.md) | 渲染送模型的上下文 | 其【输出字段】段落展示的四个标签就是本模块的标记语法，两侧标签口径一致 |
| [agent.md](./agent.md) | 自流转轮转引擎 | 每轮把模型回复交给本模块；按 `ok` 与 `summary` 是否为空决定继续轮转或走摘要重试 |
| `tool_bridge.cpp` | JSON 与 `json_value` 的桥接 | 消费 `tool_calls[].args_json` 文本，按 JSON 解析后转入工具通道 |

设计要点：

1. 判定顺序写死：先扫标记、未命中再过整体 JSON 封底门、两者皆不成立 `ok=false`；同一输入两次解析逐字段一致。
2. 不抛异常：`parse_output` 声明 `noexcept`，实现全路径 catch；不打日志、不读写文件、不做长度截断。
3. 头文件零 JSON 类型：参数以 JSON 文本（`args_json`）交接，`nlohmann::json` 只出现在实现文件。

## 2. 引入方式与依赖

```cpp
#include "AI/agent/output_parser.hpp"
```

```text
output_parser.hpp
├── <string>（std::string）
├── <vector>（std::vector<ToolCall>）
```

实现文件另加 `<nlohmann/json.hpp>`（非抛解析、紧凑 dump）、`<cstddef>`、`<utility>`。`nlohmann_json` 经 `mylib_ai_agent` 的 PUBLIC 链接传递给消费方，头文件依赖只到标准库；本模块自身不依赖任何其他库目标。

## 3. 类型定义

### 3.1 ToolCall

| 字段 | 类型 | 说明 |
|---|---|---|
| `name` | `std::string` | 工具名；文本兜底路径取行首第一个空白前的词 |
| `args_json` | `std::string` | 参数文本。JSON 路径是紧凑 JSON（无参数时为 `"{}"`）；文本兜底路径是行内剩余原文，可能不是 JSON |

### 3.2 AgentOutput

| 字段 | 类型 | 说明 |
|---|---|---|
| `ok` | `bool` | 标记协议命中或 JSON 封底门通过为 `true`；两套协议皆失败为 `false` |
| `tool_calls` | `std::vector<ToolCall>` | 依出现顺序排列，0 条表示本轮没有工具调用 |
| `helper_request` | `std::string` | [外援] 内容，格式 `当前状态\|所需帮助` |
| `answer` | `std::string` | [回答] 内容 |
| `summary` | `std::string` | [摘要] 内容；`ok == true` 且本字段为空即「有输出但缺摘要」，上层据此走重试 |
| `raw` | `std::string` | 原始输入逐字节回存（含 BOM 与首尾空白），供上层回灌错误文本 |

## 4. API 参考

### 4.1 parse_output

```cpp
AgentOutput parse_output(const std::string& raw) noexcept;
```

| 输入类别 | `ok` | 结果 |
|---|---|---|
| 含任一标记行 | `true` | 标记协议产出：出现的段各归其位，未出现的段为空值 |
| 无标记，且整体 JSON 为 object 并含四个已知键之一 | `true` | JSON 产出：`tool`/`helper`/`answer`/`summary` 映射到同名字段 |
| 无标记，JSON 被封底门拒绝（`{}`、纯数组、纯字符串、纯数字、散文、空串） | `false` | 四字段与 `tool_calls` 全空，`raw` 保留原文 |
| 任何内部异常 | `false` | 同上；`noexcept` 保证异常不向外传 |

同一 `raw` 两次调用返回逐字段相等的结果；函数无副作用，不依赖任何容器的遍历顺序。

## 5. 行为详解

标记语法的形式规格（按行匹配：行以 `\n` 分隔、行尾 `\r` 剥除、串首 UTF-8 BOM 剥离）：

| 规则 | 内容 |
|---|---|
| 标签 | 行首（允许前导空白）以 `[工具]` / `[外援]` / `[回答]` / `[摘要]` 之一开头；四个标签均以 `]` 收尾 |
| 同行内容 | 标签之后到行尾的余文（去首尾空白）作为该段内容的开头 |
| 段落延伸 | 其后的行归入当前段，直到下一条标记行；末段一直收集到输入结尾 |
| 缺省 | 未出现的标签即空值；首条标记之前的散文行直接丢弃 |
| 重复 | 首次内容在前，其余各次的内容以 `\n` 追加在后（以首次为准） |
| 串味 | 标签只在行首生效，行中出现的 `[摘要]` 一律算内容；`[工具结果]`、`[外援回复]` 第 4 个字符不是 `]`，不会被误认成 `[工具]`、`[外援]` |

整体 JSON 封底的形式规格（非抛解析，三个条件缺一不接受）：

```text
接受条件：① 能整体解析为 JSON  ② 顶层是 object  ③ 至少含 tool / helper / answer / summary 之一
tool    : string（一个工具名，参数取 "{}"）
        | object 含字符串 "name"（可带 "args"；缺失或 null 取 "{}"，其余取紧凑 JSON）
        | array  （元素为上述两形态，不可识别的元素确定性跳过）
helper / answer / summary : string 原样；null 为空串；其余类型取该值的紧凑 JSON 文本
```

判定顺序（固定，不随输入变化）：

```text
raw
 ├─ ① 扫描标记 ─── 命中任一 ────────────→ 标记协议产出（ok=true）
 └─ ② 未命中 → 整体 JSON 封底门
              ├─ object + 已知键 ────────→ JSON 产出（ok=true）
              └─ {} 数组 字符串 数字 散文 空串 → ok=false（两协议皆失败）
```

`[工具]` 段自身的解析顺序：空段 → 0 条调用；整段能被 JSON 解析 → 按 JSON 形态提取后结束（形态不产调用即 0 条）；否则逐行处理——每行先试 JSON，不是 JSON 才按「名称 参数」文本兜底（第一个空白前为名称，剩余原文为 `args_json`，无剩余为 `"{}"`）。

脏输出矩阵（每行都有确定行为，不崩溃不抛异常）：

| 输入 | 判定路径 | 结果 |
|---|---|---|
| 缺摘要 `[回答] hi` | 标记命中 | `ok=true`，`summary` 空 → 上层走重试 |
| 空段 `[摘要]`（标记后无内容） | 标记命中 | `ok=true`，`summary` 空 → 上层走重试 |
| 混散文（首条标记前有散文） | 标记命中 | 标记前散文丢弃，四个字段照常 |
| 纯空串 / 纯空白 | 皆失败 | `ok=false`，四字段与 `tool_calls` 全空 |
| 纯散文、带代码围栏的 JSON | 皆失败 | `ok=false` |
| 超长（1MB 无标记散文） | 皆失败 | `ok=false`，原文回存不截断、不卡死 |
| 标记乱序 / 重复 / 交叉重复 | 标记命中 | 各归其位，重复段按「首次在前、其余追加」 |
| 行内嵌标记、`[工具结果]` 混入 | 标记语法表 | 行首才算标签，其余按内容处理 |
| `{}`、`[1,2,3]`、`"hi"`、`42` | 封底门拒绝 | 回退标记协议判定（无标记）→ `ok=false` |

> ⚠️ 标签必须出现在行首（允许缩进）。现象：模型写成一行 `[回答] 正文 [摘要] 摘要`，后半截不会被切开，整行余文归 `[回答]`，`summary` 为空而触发上层重试。规避：在人设与规则里写明四个标签各占一行，不要指望解析侧做行内切分——本模块只做行首匹配。

> ⚠️ 回答正文里不要另起一行以标签开头。现象：正文换行后出现 `[摘要] …`，该行被当成新标记，前面的正文被截断归入摘要段。规避：同上，输出格式约束写进规则段；正文里需要字面标签时改写成全角【摘要】或在行中引用。

> ⚠️ 封底门只接受整体裸 JSON，不认代码围栏与前后缀散文。现象：` ```json … ``` ` 或「结果如下：{…}」两种都 `ok=false`，模型本轮按空输出处理。规避：示例段展示裸 JSON 输出；确需宽容时由调用方先剥围栏再传入，本模块不做预处理。

> ⚠️ `args_json` 在文本兜底路径下可能不是 JSON。现象：`[工具] sleep 500` 解析出 `args_json == "500"`，直接反序列化会失败。规避：调用方先尝试按 JSON 解析，失败时按「无有效参数」处理并把原文回灌给模型。

## 6. 旧版兼容接口

无。

## 7. 完整示例

含全部所需 include，可直接编译（工程侧链接 `mylib_ai_agent`）：

```cpp
#include "AI/agent/output_parser.hpp"

#include <iostream>

using AI::agent::parse_output;

int main() {
    // 1. 标记协议：四段齐全，[工具] 段是单行 JSON
    const auto a = parse_output(
        "[工具] {\"name\":\"sleep\",\"args\":{\"ms\":500}}\n"
        "[外援] 我卡住了|要不要结束进程\n"
        "[回答] 我先歇 0.5 秒\n"
        "[摘要] 请求 sleep 并给出回答");
    std::cout << std::boolalpha
              << "ok=" << a.ok << " tools=" << a.tool_calls.size()
              << " name=" << a.tool_calls[0].name
              << " args=" << a.tool_calls[0].args_json << '\n';
    std::cout << "answer=" << a.answer << '\n';
    std::cout << "summary=" << a.summary << "\n\n";

    // 2. [工具] 段不是 JSON → 按“名称 参数”文本兜底
    const auto b = parse_output("[工具] sleep 500\n[摘要] 文本兜底");
    std::cout << "ok=" << b.ok << " name=" << b.tool_calls[0].name
              << " args=" << b.tool_calls[0].args_json << "\n\n";

    // 3. 整体 JSON 封底：无标记，但为 object 且含已知键
    const auto c = parse_output("{\"answer\":\"好的\",\"summary\":\"用 JSON 兜底的一轮\"}");
    std::cout << "ok=" << c.ok << " answer=" << c.answer
              << " summary=" << c.summary << "\n\n";

    // 4. {} 被封底门拒绝 → 两协议皆失败，调用方按空输出继续轮转
    const auto d = parse_output("{}");
    std::cout << "ok=" << d.ok << " summary_empty=" << d.summary.empty() << "\n\n";

    // 5. 有输出但缺摘要：ok=true 且 summary 为空，上层据此走重试
    const auto e = parse_output("[回答] 只有回答没写摘要");
    std::cout << "ok=" << e.ok << " summary_empty=" << e.summary.empty() << '\n';
    return 0;
}
```

**实测输出**：

```text
ok=true tools=1 name=sleep args={"ms":500}
answer=我先歇 0.5 秒
summary=请求 sleep 并给出回答

ok=true name=sleep args=500

ok=true answer=好的 summary=用 JSON 兜底的一轮

ok=false summary_empty=true

ok=true summary_empty=true
```

> 示例已实测：本程序在 MSVC x64（`/std:c++20` `/EHsc` `/MD` `/utf-8`）下编译并链接 `mylib_ai_agent` 后运行，实测输出与上方文本逐字节一致。同批另跑了一份针对本模块的自动断言（标记切分含空段/乱序/重复、`[工具]` 多调用与文本兜底、封底门收紧、失败回退、脏输出矩阵、摘要空判定、两次解析确定性），48 项全部通过。

## 8. 常见问题

**返回 `ok=false` 是解析器出错了吗？** 不是。`ok=false` 只表示两套协议都没识别出输出：纯散文、纯空、被封底门拒绝的 JSON 都走这一路，调用方按空输出继续轮转即可；真正的内部异常被 `noexcept` + 全路径 catch 收敛，不会传出去。

**模型输出被 ``` 包住为什么没解析出来？** 封底门只接受整体裸 JSON，代码围栏与前后缀散文都会被拒。让示例段展示裸输出，或由调用方先剥围栏。

**`ok=true` 但 `summary` 一直为空？** 说明模型有输出却没写摘要（或 `[摘要]` 是空段），这正是上层摘要重试路径的输入条件；连续多次为空属于模型侧问题，按上层的错误分级处理。

**为什么全角的【摘要】不认？** 标签严格按半角 `[摘要]` 匹配，全角【】一律按内容或散文处理。统一标签形态是模型侧格式纪律的一部分。

**标记前后有散文还能解析吗？** 首条标记之前的散文被丢弃、之后的都算当前段内容；只要四个标签顶格成行，字段就能各归其位。

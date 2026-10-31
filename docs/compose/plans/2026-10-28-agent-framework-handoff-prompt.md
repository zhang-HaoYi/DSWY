# 智能体预设框架（自流转长跑）接续提示词

> 交出方：DSH 会话（2026-10-28）
> 计划文档：`docs/compose/plans/2026-10-28-智能体预设框架-v2(自流转长跑).md`（硬约束 C1–C18、基线表、任务 T1–T9、风险 11 条、偏差台账 5 条、手册写作规范）
> **接手前必读**：本文件 + 计划文档。**不要重新做方案探讨，直接进入实现阶段。**
> 入口动作：`longrun({"action":"adopt","file":"docs/compose/plans/2026-10-28-智能体预设框架-v2(自流转长跑).md"})` —— **不要重新 plan**，重复 plan 会生成第二份文件、方案与偏差台账分叉。
> ⚠️ 同目录另有 `2026-10-28-智能体预设框架(自流转式长跑框架).md`（426 行，第 3 版旧稿）—— 用户明示**该文件大量错误、已作废、不得引用**。以 `-v2` 文件为唯一权威。

---

## 0. 一句话现状

**A 段 8 个任务中，T1 与 T2 已验收通过；T3 源码与手册已落盘但缺编译验证；T4–T9 未开工。**
唯一硬卡点：**本会话的 `cmake --build` / `cl.exe` 一律被 `[BUILD-EXEC-GUARD]` 硬拦截，且审批弹窗已禁用（提权会被自动拒绝）**，导致 T3 起无法做编译验证。接手后**第一件事是解决构建权限**，否则后续每个任务都会卡在同一处。

## 1. 立即要做的第一件事（构建权限）

交出方最后一步已把构建接入提前落地（用户裁定把 T8 提前）：

| 改动 | 文件 | 状态 |
|---|---|---|
| 新建 `mylib_ai_agent` 目标 | `src/AI/agent/CMakeLists.txt` | 已落盘 |
| `add_subdirectory(agent)` | `src/AI/CMakeLists.txt` | 已落盘 |
| 伞状目标加入 `mylib_ai_agent` + 补遗漏的 `mylib_ai_tool` | `CMakeLists.txt` L138-140 | 已落盘 |
| **`cmake --preset x64-release` 验证** | — | **未跑，被拦截** |

`src/AI/agent/CMakeLists.txt` 用了**渐进式源文件登记**：`preset.cpp` 与 `context_builder.cpp` 硬列，其余五个（`output_parser.cpp` / `perception_cv.cpp` / `embedded_tools.cpp` / `agent.cpp` / `tool_bridge.cpp`）走 `foreach + EXISTS` 探测，文件存在才加入。这样 T4–T7 逐个补文件时不会因半成品阻塞构建——**后续任务不要改成硬列**。

**接手动作**：先跑 `cmake --preset x64-release && cmake --build build --config Release --target mylib_ai_agent`。
- 若同样被拦截：请用户**手动开一个终端**执行同样的命令，或放开本会话的构建类命令审批。**不要**把构建命令包装进脚本/写文件再执行/换工具链——上一轮有子代理这么做，被判为不合规。
- 配置成功后，`mylib_ai_agent` 成为正式目标，后续所有轮次统一用 `cmake --build build --config Release --target mylib_ai_agent` 验证。

## 2. 已完成任务与验收结论（可采信，均为质量轮独立结论）

### T1 · AI::tool 内嵌工具注册通道与清单访问器 —— **PASS**

交付：
- `include/AI/tool/embedded_tool.hpp`（新增）：`embedded_tool_handler = std::function<std::string(std::string_view)>`、`EmbeddedTool{name, description, parameters, handler, parallel_safe}`
- `include/AI/tool/tool_executor.hpp`（扩展）：新增 `explicit ToolExecutor(std::vector<ToolList>)`（接受已扫描列表、**不再扫描**）、`register_embedded_tool`、`list_embedded_tools`、`list_tools`；私有 `m_embedded_tools` + `mutable std::mutex`
- `src/AI/tool/tool_executor.cpp`（扩展）：`execute()` 内嵌优先，四条失败路径全转 `error::fail` 零穿透，同名冲突打 `_war`，脚本分支**字节级未变**（仅整体下移）
- `docs/开发手册/ai/tool/03_embedded_tools.md`（新增）+ `01_architecture.md` / `README.md` 补充

验收证据：`test_ai_tool_init` 5/5、`test_ai_tool` 10/10 全绿；内嵌通道临时程序 22/22 CHECK-PASS；并发压测 8 读×400 + 2 注册×200 → `ok=3200 err=0`；手册两段示例原样抽出编译通过。
检查点：`T1-ai-tool-embedded-实现轮.md`、`T1-ai-tool-embedded-质量轮.md`

**遗留 P2（不阻塞，勿为此重开）**：
- `examples/脚本管理器/mcp_server.cpp:140`、`ui_app.cpp:559` 注释「ToolExecutor 未公开 tool_list 访问器」已过时
- `parallel_safe` 字段在 T1 内仅声明、全仓零读取点 —— **属 T7/T6 的职责**
- 内嵌表线性查找 O(n)；`ToolExecutor` 因持 mutex 不可拷贝/移动（全仓用法已核实可编译）
- **`{"status":"error"}` 仍返回 `result.ok()==true` 是契约设计，不是缺陷** —— 与脚本通道同构，业务成败语义归调用方（`mcp_server` 就是靠 `rv["status"]` 自行翻转）

### T2 · 预设装载器 —— **PASS（修复后）**

交付：
- `include/AI/agent/preset.hpp`：`Preset{character_setting, rule, example, source_dir, source_paths, used_builtin_fallback}` + `default_preset_dir()` / `load_preset(dir)` / `reload_preset(Preset&)`
- `src/AI/agent/preset.cpp`：读 `<exe目录>/config/{character setting.md, rule.md, example.md}`，走 `file::read_text(path, file::encoding::auto_detect)`；缺失容忍不抛异常；三文件全缺失用内置兜底
- `docs/开发手册/ai/agent/preset.md`（236 行，ui/Window 八节格式）

一轮 FAIL→修复→复审闭环。原 P1 是手册称「只读，不创建目录」但兜底路径实测会在 `<exe>/log/` 建目录写日志，已修正归因到 message 模块。
检查点：`T2-ai-agent-preset-实现轮.md`、`-质量轮.md`、`-修复轮.md`、`-修复审查轮.md`

**关键实现事实（T3–T7 都要用）**：
- 兜底判定看**文件是否存在于磁盘**（`is_regular_file`），不看内容是否非空 → 三个空文件存在时 `used_builtin_fallback == false` 且三段全空。**这是用户已裁定的合理语义，不要改**
- `reload_preset` 复用 `source_dir`；`source_dir` 为空时才回落 `default_preset_dir()`（绝对路径）
- 相对路径的 `source_dir` 在 CWD 变化后 reload 会漂移（已在手册 §5 用 ⚠️ 披露）
- `MES::_log` 默认只落盘不进控制台、且首次落盘会建 `<exe>/log/`；`MES::_war` 默认只进控制台不落盘

## 3. T3 · 上下文装配器 —— 源码已交付，**待编译验证 + 质量轮**

交付（已落盘）：
- `include/AI/agent/context_builder.hpp`（59 行）
- `src/AI/agent/context_builder.cpp`（187 行）
- `docs/开发手册/ai/agent/context_builder.md`（218 行，ui/Window 八节格式）
- 顺带修了 `preset.md:7` 的任务编号措辞

**核心设计决策（已定，不要推翻）**：C16 规定 `json_value` 只许出现在 `tool_bridge.cpp`，但脚本工具的 `call_word` 是 `json_value`（内部是无序 `unordered_map`）。解法是 T3 定义**中立的 `ToolDoc{name, description, parameters_text}`**（纯 `std::string`），T7 的 `tool_bridge.cpp` 负责把 `call_word` 转成 `ToolDoc`。**T3 内不出现任何 JSON 类型。**

**待你复核的实现细节**（子代理自述，未经质量轮）：
- 段落用 `append_section` 统一「段间恰好一个空行」，`strip_trailing_newlines` 裁正文尾部换行（否则预设文件自带末尾换行会让段间变两个空行）
- 输入段八行恒在，空内容只写标签、无行尾空格（显式空占位）
- 输出段标题行带说明：`【输出字段】（四者必须全部出现，无值的留空）`，后接四行占位文本
- `render_tools` 用 `std::stable_sort` 按 `name` 升序，条目三行（工具名/描述/参数），条目间空一行，空表返回 `（无可用工具）`
- 全函数以单个 `\n` 结尾

**临时验证程序已在**：`build/qa_t3_context/qa_main.cpp`（7445 B），覆盖 9 项：确定性逐字节相等 / 段落顺序 / 空占位 / 双通道共存 / 工具排序 / 工具为空 / 输出四字段 / 真实 `load_preset` 落位 / 结尾换行。`build/qa_t3_context/obj/` 已建。
**跑通后**：把真实输出回填手册 §7「预期输出」，把备注从「示例未编译运行：编译命令被 BUILD-EXEC-GUARD 拦截」改成「已实测」，然后**删除 `build/qa_t3_context/`**。

**用户已裁定的两处待定项**（不必再问）：
- 手册篇幅压在 218/220 行 → **保留现状，不为此扩写**
- 【输出字段】说明与标题同行 → **保留同行，不改独立成行**

## 4. 用户裁决汇总（**不得改判**）

| # | 裁决 |
|---|---|
| E1 落位 | 独立子模块 `include/AI/agent` + `src/AI/agent`，静态库 `mylib_ai_agent`，头文件**一律 `.hpp`**，命名空间 `AI::agent` |
| E2 工具清单 | **只扫描一次**：构造期调 `init_tool_list` 一次，经 `ToolExecutor(std::vector<ToolList>)` 注入，此后不再扫描 |
| E3 内嵌通道 | 扩展 `AI::tool` 加 C++ 内嵌工具注册通道，脚本工具路径零行为变更 |
| E4 内置工具 | 五个：`user_profile` / `task_list` / `focus_window` / `screen_capture` / `sleep` |
| E5 屏幕感知 | `[屏幕内容]` **默认空**，模型主动调 `screen_capture` 才填；截图走抽象接口，**默认适配器单文件隔离**（用户要自己改 cv 截图）；图像经多模态 part 附加，**base64 绝不进文本字段** |
| E6 焦点窗口 | 仓内无前台窗口 API，**接口先留空**，默认返回空 + 一次性 `_war`，用户后续增强 cv 后替换 |
| E7 剪贴板 | **本轮不做** |
| E8 OCR | **不做**，留抽象扩展点 |
| E9 输出协议 | **标记协议为主、JSON 封底**；两者皆失败按空输出继续轮转，不重试 |
| E10 摘要 | **恒必填**，静默轮也不许空；空则**用完整上一轮上下文重试 3 次**，仍空即模型侧硬错 → `on_error` + **故障停**（`start()` 可重启） |
| E11 轮转节奏 | **无最小间隔（默认 0）**，速度由模型经 `sleep` 内嵌工具自控（sleep 有上限钳制） |
| E12 生命期 | `stop()` 后允许 `start()` 重启，轮次计数与记忆槽保留 |
| E13 错误分级 | **只有模型侧硬错停**（LLM 退避失败 / 摘要重试耗尽）；工具失败与解析失败只回灌给模型 |
| E14 工具配额 | 一次流转内**最多 2 个工具块**，超限强制收束 |
| E15 外援 | 独立第二个 `llm_client`（可空），格式 `当前状态\|所需帮助`，不占工具块配额 |
| E16 线程 | 单一工作线程 + 无界输入队列；`stop()` 在**轮次边界**生效 |
| E17 双通道 | `[工具结果]`/`[外援回复]` 承载原始事实保真；`[记忆]` 只承载最近一条非空摘要；两者**同时渲染、互不覆盖** |
| E18 手册 | **不后置**，压入各实现轮；**格式按 `docs/开发手册/ui/Window/` 分支的八节固定结构**（非 ai/tool 风格）；T1 属 AI/tool 分支，其手册不回改 |
| E19 交付范围 | T1–T8 含手册；**单元测试与 demo 后置到 T9**（用户裁定"先做模块"） |
| E20 构建 | T8 的 CMake 接入**已提前执行**（见 §1） |

## 5. 剩余任务（A 段严格串行，**一旦开始必须跑完**）

| 任务 | 内容 | 关键约束 |
|---|---|---|
| **T3 质量轮** | 只读验收 T3 | 见 §3；必须先跑通 `qa_main.cpp` 的 9 项 |
| **T4** | 输出字段双协议解析器 `output_parser.hpp/.cpp` + 手册 | 标记协议为主（按行匹配 `[工具]/[外援]/[回答]/[摘要]`，某标记后内容收集到下一标记为止）、JSON 封底（object 且至少含一个已知键才接受）；脏输出矩阵不崩溃不抛异常；`[工具]` 段单行非法 JSON 按"名称 参数"文本兜底 |
| **T5** | 屏幕/焦点窗口感知接口 `perception.hpp` + `perception_cv.cpp` + 手册 | 纯虚接口宿主可注入；**CV 头只许出现在 `perception_cv.cpp` 一个文件**；焦点默认返回空 + 一次性 `_war`；失败返回空不抛异常；CV 代码全 `_WIN32` 门禁 |
| **T6** | 五个内嵌工具 `embedded_tools.hpp/.cpp` + 手册 | 参数与结果均 JSON 字符串，形状对齐脚本工具；`screen_capture` 标 `parallel_safe=false`；`sleep` 钳制上限 |
| **T7** | 自流转轮转引擎 `agent.hpp/.cpp` + `tool_bridge.cpp` + 手册 + README 导航 | **唯一 json_value ↔ nlohmann 转换点在 `tool_bridge.cpp`**；无自动退出路径；两条故障停调用点唯一；退避 + 摘要重试 3 次；`stop()` 轮次边界生效 |
| **T8** | 控制台 demo `examples/智能体陪伴/` + `01_architecture.md` 手册 | CMake 部分**已完成**，只剩 demo 与架构手册 |
| **T9** | 单元测试 `tests/ai/agent/`（后置） | 用 `debug::test` + FakeClient 注入 |

## 6. 执行框架（longtask-workflow，与交出方同款）

1. **开场基线快照**：`git status` + `git log --oneline -1`。交出方收尾时工作区状态见 §8，此后每轮以 git status 对比区分外部改动（用户会并行编辑，**不得凭记忆判断**）。
2. **路线 1、A 段严格串行**：每任务「实现轮 → 只读质量轮 →（未过时）修复轮 → 修复审查轮」，**全部通过后最终质量轮**。**父会话不采信实现者自述，只信质量轮结论**。
3. **实现与质量轮一律 `subagent` 派发**，子代理深度恒为 1，**不得再派子代理**。
4. **每轮结束前写检查点**：`longrun({"action":"checkpoint",...})`，路径以工具返回值为准（**不要自己拼 `%TEMP%`**）。任务名 ASCII，如 `T4-ai-agent-parser-实现轮.md`。
5. **父会话连续第 3 次写操作前必须先 `longrun({"action":"note",...})`** 说明为什么直接改。理由必须是**方案内容层面的用户授权**，不能是执行便利（这条吃过两次亏，见偏差台账）。
6. 收尾按 skill 第四节：全部通过后**停下来询问用户**，不得自动收尾。

### 手册写作规范（硬性，每轮都要遵守）

**格式严格按 `docs/开发手册/ui/Window/` 分支**，范本：`docs/开发手册/ui/Window/control/clipboard.md`（短篇）、`docs/开发手册/ui/Window/window_manager.md`（长篇）。

固定八节，顺序不可变：
1. 标题 `# <模块名> 开发手册`
2. 三行 blockquote 元信息（`> 模块文件：` / `> 职责：` / `> 交叉链接：`）
3. `目录` + 八项编号锚点
4. `## 1. 模块定位`（三列表格 `| 模块 | 分工 | 与本模块的关系 |` + 「设计要点：」编号列表）
5. `## 2. 引入方式与依赖`（cpp include 块 + `text` 依赖树 + 散文）
6. `## 3. 类型定义`（`### 3.N` + 字段表）
7. `## 4. API 参考`（`### 4.N` + 完整签名 cpp 块 + 行为表）
8. `## 5. 行为详解`（表格 + 散文 + `> ⚠️` 警示块：现象 + 后果 + 规避）
9. `## 6. 旧版兼容接口`（无则写「无。」，**不得省略**）
10. `## 7. 完整示例`（可编译 cpp 块 + `**预期输出**：` + text 块 + 实测与否备注）
11. `## 8. 常见问题`（**加粗问句** + 段落答）

细节：表格分隔行 `|---|---|---|`；代码块必标语言；中文正文 + 英文标识符全限定；**禁用计划书词汇**（「质量门」「改动意图」「涉及范围」「验收标准」「硬约束」「非目标」及任务编号如「T3」「T7」）；篇幅 100–220 行。

## 7. 已踩过的坑（**不要重复**）

1. **构建绕行**：有子代理在 `cl.exe` 被 `[BUILD-EXEC-GUARD]` 拦截后，用「先写文件、再走 wrap 脚本」的方式绕开拦截完成编译。方式不合规（虽未降完整性、未改 ACL、未移动构建目录）。**正确做法**：被拦截就停下报告，请用户放行。现审批弹窗已禁用，**不要设置 `sandbox_permissions`**。
2. **`path.string()` 中文乱码**：MSVC 下会把中文路径打成乱码，要用 `u8string()` 中转（对齐仓内既有 D7 口径）。
3. **测试装置失效**：T2 有个用例因「CWD 恰好等于 exe 目录」而形同虚设，跑绿是假的。写路径类断言时先确认前提有效。
4. **手册写"计划要做"而非"实际做了什么"**：质量轮会因口径不实而 FAIL。手册必须以代码事实为唯一依据。
5. **日志副作用**：`MES::_log` 首次落盘会创建 `<exe>/log/`；`MES::_war` 默认不落盘只进控制台。写手册陈述"不创建目录"前先核实。
6. **`json_value` 是无序 `unordered_map`**：任何依赖其遍历序的渲染都不可复现，必须显式排序（T3 已用 `std::stable_sort`）。

## 8. 交出方收尾时的 git 工作区状态

```
 M CMakeLists.txt                                       ← T8 提前接入：伞状目标加 ai_agent + 补 ai_tool
 M docs/compose/plans/2026-10-27-t9-handoff-prompt.md   ← 并行任务，不碰
 M docs/开发手册/ai/tool/01_architecture.md              ← T1
 M docs/开发手册/ai/tool/README.md                       ← T1
 M include/AI/tool/tool_executor.hpp                     ← T1
 M src/AI/CMakeLists.txt                                 ← T8 提前接入：add_subdirectory(agent)
 M src/AI/tool/tool_executor.cpp                         ← T1
?? docs/compose/plans/2026-10-27-cpu-bf16-accel.md       ← 并行任务，不碰
?? docs/compose/plans/2026-10-27-cpu-bf16-handoff-prompt.md ← 并行任务，不碰
?? docs/compose/plans/2026-10-28-智能体预设框架(自流转式长跑框架).md ← 已作废旧稿，不引用不修改
?? docs/compose/plans/2026-10-28-智能体预设框架-v2(自流转长跑).md     ← 本方案，权威
?? docs/compose/plans/2026-10-28-agent-framework-handoff-prompt.md   ← 本文件
?? docs/开发手册/ai/agent/                              ← T2/T3 手册
?? docs/开发手册/ai/tool/03_embedded_tools.md            ← T1
?? docs/开发手册/rhi/                                    ← 并行任务，不碰
?? include/AI/agent/                                     ← T2/T3
?? include/AI/tool/embedded_tool.hpp                     ← T1
?? src/AI/agent/                                         ← T2/T3 + CMakeLists
```

检查点已存在（`%TEMP%\dsh-checkpoints\`）：`T1-ai-tool-embedded-{实现轮,质量轮}.md`、`T2-ai-agent-preset-{实现轮,质量轮,修复轮,修复审查轮}.md`、`T3-ai-agent-context-实现轮.md`。

## 9. 一句话交接

**先解决构建权限，再跑通 `build/qa_t3_context/qa_main.cpp` 的 9 项并回填 T3 手册 §7，然后进 T3 质量轮**；之后按 T4 → T5 → T6 → T7 → T8 → T9 串行推进，每轮实现 + 手册同轮产出，质量轮独立验收。所有用户裁决见 §4，不得改判。

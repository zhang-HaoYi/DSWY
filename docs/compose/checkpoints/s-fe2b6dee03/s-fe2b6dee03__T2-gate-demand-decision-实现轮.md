# T2-gate-demand-decision-实现轮

生成时间：2026-12-10T15:08:36.805Z
> 会话：s-fe2b6dee03

## 本轮目标
需求与判定口径修复：ctx 与 --ctx-size 同源、目录选 gguf 排除 mmproj、evaluate 三级判定（权重硬拒/KV 告警放行/超提交上限拒）、消费 T1 probe_failed 走 probe_error 退 3、文案带口径

## 变更文件
- examples/灵枢/src/resource/resource_gate.h — ResourceSnapshot 新增 probe_failed/probe_error/ram_commit_bytes 三字段（C5 失败来源 + C4 提交上限，外部注入快照默认值兼容）；ResourceRequirement 尾部新增 weights_ram_bytes/weights_vram_bytes/ram_footnote_bytes 三个事实字段（三级判定硬基线来源）；头部设计口径与 predict 文档注释改写为 T2 口径（probe_failed 分流、三级判定、ctx 同源）。
- examples/灵枢/src/resource/resource_gate.cpp — ① evaluate 重写为三级判定：probe_failed=true 一律 GateStatus::probe_error 退 3（fail-closed 文案点明 GPU 探测失败、不并入 RAM，C5 第一分支）→ 确认无 GPU 才走既有 CPU 回退合并+degraded（C5 第二分支）→ 权重本体+最小驻留硬拒（RAM/显存两口径，文案含「硬拒」与口径名，C3/C4-权重）→ 总需求超 ram_commit_bytes 提交上限拒（文案含「离谱」「物理内存+页面文件」，C4）→ KV 等动态估算项超出可用 allowed=true 且 reason/detail 含「告警（放行）」与口径（C3）；② predict_requirement 的 ctx 改走 run_plan::explicit_context_tokens（显式含 4096 原样采用、缺键回落 4096），不再经 effective_context_tokens 的 4096 哨兵回落 gguf 上限（C2；该函数本体与 history 用途不动）；③ 目录选 gguf 改复用 find_weight_gguf（排序+排除 mmproj，只有 mmproj 时 input_valid=false 且 note 点明，C 验收②）；④ 填充三个权重拆分事实字段；⑤ probe_resources_once 带出 probe_failed/probe_error/commit_limit_bytes。
- examples/灵枢/src/v1/v1_runtime.cpp — ensure_model 的空 params 改为显式 {context_length=4096}（内置缺省同值），使 build_run_launch_plan 下发 --ctx-size 4096、闸门估算同源（C2）；补 include commands/runtime_params.h。
- examples/灵枢/src/commands/run_plan.h/.cpp — 新增 lingshu::explicit_context_tokens(params, out)（区间 [1,1048576] 与 --ctx-size 下发逐字对齐），build_server_extra_args 的 ctx 分支改调它：闸门与 argv 共用同一取值实现（C2 同源的唯一实现）。
- include/runtime/device/memory_info.hpp + src/runtime/device/memory_info.cpp — 【获准的清单外最小扩展】memory_usage 新增 commit_limit_bytes，Windows 取 GlobalMemoryStatusEx 的 ullTotalPageFile（即物理内存+页面文件提交上限），非 Windows 为 0；仅此一项，供 C4 拒绝线取值。
- tests/ling_shu/CMakeLists.txt — 【必要最小扩展，非清单文件】resource_gate.cpp 复用 run_plan 后需带 LINGSHU_RUN_PLAN_SRC（test_lingshu_resource_gate/resource_api/external_memory/external_unload 四个目标追加该源列表，resource_gate/resource_api/external_memory 补链 ws2_32），否则链接失败。
- 未改（本轮未动）：tests/ling_shu/test_lingshu_resource_gate.cpp 与 test_lingshu_memory_budget.cpp 的用例（新单测与 C9 断言改写未完成）、手册 docs/开发手册/examples/灵枢/（v1_api/config/external_memory 未同步）——见未完成项。

## 关键决策
（无）

## 验证方式与结果
【构建】cmake --build build --config Release --target examples test_ling_shu（build 工具，120s 超时被截断但关键产物已出）：ling_shu.exe 构建成功（resource_gate.cpp/run_plan.cpp/v1_runtime.cpp/resource_api.cpp 等全部重编译通过，memory_info.cpp 进 mylib_runtime_device.lib）；仅 docker-helper 与 my-cloud-server LNK1181 mylib_thread.lib——HEAD 既有损坏（与 T1 实录一致），非回归；test_ling_shu 聚合因超时未跑完（未完成项）。【本机端到端（关键证据）】build\bin\Release\灵枢\ling_shu.exe，输入 hi→exit：① --run lmstudio-community/gemma-4-E2B-it-GGUF：后端就绪后首轮真实回复「>>> Hi! How can I help you today? 😊」，无任何 87488/139370 量级「内存不足」拒绝，EXIT=0；② --run lmstudio-community/Qwen3-4B-Thinking-2507-GGUF：首轮真实回复「>>> Hello! 👋 How can I assist you today?」，同样无拒绝，EXIT=0。两轮均为本会话自拉起后端（8765 当时无监听，首轮前 Get-NetTCPConnection 显示 PORT8765 free），会话正常收尾停机。真机 llama 缺 DLL 桩口径未触发（本轮 llama-server 正常应答）。【单测】未完成（新 C2/C3/C4/C5 用例与既有断言改写未写、未编、未跑）。【STANDARDS §3】新增/改写注释已自查无 **、反引号、围栏、emoji（全量扫描与 §7 逐项复核留给质量轮）。

## 未完成项
- 单测未写未跑：C2（显式 ctx=4096 不回落 gguf 上限）、C3（权重放不下拒/权重放得下 KV 超出仅告警两分支）、C4（极小可用+超提交上限拒）、C5（probe_failed→probe_error 退 3；真无 GPU→CPU 回退 degraded）四个钉住用例尚未添加；test_lingshu_memory_budget.cpp 的 predict_uses_effective_context（:279-310，断言哨兵 4096 回落 gguf 32768）按新 C2 口径的改写未做——该用例当前与新实现冲突，test_lingshu_memory_budget 必红，须改写并在检查点列理由（C9）。
- test_ling_shu 聚合构建与 CTest 回归未跑完（build 120s 超时截断），既有测试是否全绿未验证；tests/ling_shu/CMakeLists.txt 的四处源列表追加未经实际链接验证。
- 手册未同步：docs/开发手册/examples/灵枢/ 的 v1_api.md（ensure_model 闸门口径）、config.md（三步串行第 1 步仍写 effective_context_tokens、ctx 来源描述过期）、external_memory.md、commands.md（build_server_extra_args ctx 行）未按新口径改。
- STANDARDS §7 自查与 §3 注释全量扫描（仅扫本轮改动行的承诺）未执行；改动文件 git diff 未复核。

## 遗留风险
- test_lingshu_memory_budget::predict_uses_effective_context 按旧哨兵口径断言，与新实现冲突（预期红），必须改写——这是 C9 允许的按新口径改写，理由：C2 明确禁止闸门估算走 4096 哨兵回落 gguf 上限，而该用例正是钉住旧行为。
- tests/ling_shu/CMakeLists.txt 属清单外改动（为链接必要）：若质量轮认定越界，可回退方案是把 find_weight_gguf/explicit_context_tokens 调用改回 resource_gate 内部实现（会偏离任务②的复用要求）。
- evaluate 新增 ram_footnote_bytes=64MiB 常驻硬基线：基础需求为 0 时硬线为 64MiB，若可用内存极小会直接硬拒（预期行为），但外部注入旧格式快照（无新字段）时硬基线退化为 0+extra，硬拒分支可能偏松。
- 端到端两轮中 llama-server 真实应答成功（与「缺 ggml/llama DLL」既有桩口径不同，可能 DLL 已补或环境差异），未验证失败发生在闸门放行之后的路径；需求量级数字（~5GiB/~3GiB）未从日志取到原文，仅以「无拒绝+对话成功」证明过闸。
- 并发会话共享 build/：本轮构建期间未检测到活跃 cmake/ninja（构建前 Get-Process 无输出），但 T1 曾遇 LNK1104/1181 文件锁假象。

## 下一步建议
T2 修复轮/续轮：① 补写 C2/C3/C4/C5 四组单测并改写 test_lingshu_memory_budget 的哨兵断言（列理由），跑 test_ling_shu 聚合 + CTest 全绿；② 手册 v1_api.md/config.md/external_memory.md/commands.md 同步新口径与文案；③ STANDARDS §3/§7 自查；④ 取两模型需求量级日志原文补证据。之后 T3 最终质量轮独立复跑。

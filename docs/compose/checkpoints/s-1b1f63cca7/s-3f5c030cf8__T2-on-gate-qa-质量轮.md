# T2-on-gate-qa-质量轮

生成时间：2026-11-22T02:39:07.499Z
> 会话：s-3f5c030cf8

## 本轮目标
只读独立复核 T2 ON 侧硬门：宏已复原、build/ 无 ON 残留、OFF 指纹可复现、ON 日志与 exit-smoke 产物自洽、口径（仅改一个宏字符、ON 断言真实执行、裁定 B 指纹比对）成立、kernel_nodes=1 vs plan_nodes=2 口径差异无缺陷、OFF 侧无回归。

## 变更文件
- 无代码改动（只读审查）。未改任何源文件、CMake、cmake/；未 git add/commit/stash/checkout/clean；未传 sandbox_permissions。
- git status --porcelain 复核前/后均为 91 行；窗口内（09:50–10:20）仓库内唯一被写的源文件是 include/AI/neural_network/v3/run/profile_switch.h（10:05:00），且该文件未被 git 跟踪（ls-files 报 pathspec 不匹配），故工作区无本轮源码差异。
- build/ 侧副作用（非源码）：因与另一并行 cmake --build（PID 39492，target 含 test_op_parity_operators/bench_inference_v1v2 等）撞车，两次 LNK1104 让 build\src\AI\neural_network\Release\mylib_ai_neural_network.lib 一度缺失，已用定向 target mylib_ai_neural_network（--config Release）重建恢复（10:31:47，648740340B）；同时定向重建 test_executor_delivery_stats / test_executor_parity 两个 exe（原本是 11-21 22:10 的旧二进制），并重建 executor 库（10:31:52）。
- 仓库外新增证据目录：%TEMP%\t2qa_exit_smoke_off（OFF 态 --exit-smoke 复跑，无产物、exit=0）。

## 关键决策
- 宏复原判定用三重证据：读文件第 18 行、全文无 `define MYLIB_V3_PROFILE 1`、文件 mtime=10:05:00 落在回滚步；不采信检查点自述。
- build/ 无 ON 残留采用 strings 检索 + 灵敏度对照：ON 专属串（v3-executor-profile/1、peak_concurrency、task_ms_p90、v3_profile.csv、prof_frame_ms、__prof、prof_scope、g_v3_profile、begin_node_pool、node_probe）在 executor.obj / gpu_executor.obj / profile_layer.obj / 三个 lib / test_v3_profile_layer.exe 全部 0 命中；同批文件内 `V3R1003`=22（executor 库）、8（executor.obj）、`intraop_subtask_scope`=9 证明检索有效（此前粗查 `task_scope`=9 是 intraop_subtask_scope 的子串误报，已排除）。profile_layer.obj 仅 6161B（空 TU）自证关闭态整段被剔除。
- ON 日志只认关键行存在性与自洽，不采信检查点转述：`关闭态只做位级门` 命中 0 次 ⇒ 确实进 ON 分支；`[gate]`1 行、`[row]`2 行、`cross-check`1 行、`[frame]`1 行、`PASSED`1 行。注：`MYLIB_V3_PROFILE` 的一次命中是 Select-String 大小写不敏感匹配到输出目录名 `mylib_v3_profile_on`，非日志文本，已排除。
- ON 产物自洽性额外做机械复核（不只看日志）：用 ON 的 v3_profile.json 与 v3_profile.csv 逐字段按冻结口径规范化后比对，得 mismatches=0、13 字段、rows=2、frames=1；frames.csv 6 字段，行值 1|4.490200|2|9|0|0，与 JSON frames 一致。tasks 9 == conv 8 + scale 1（自洽）；peak=8==tasks=8（conv 全块并发）、scale peak=1；json 顶层键序 schema,row_fields,frame_fields,rows,frames,timeline 与 k_json_top_keys 完全一致，行内 13 键序与 k_row_fields 一致。
- kernel_nodes=1 与 plan_nodes=2 判为口径差异而非缺陷：block_kernel_nodes_ 由 pick_block_kernel() 只在 nodes 构建期按 plan.block_kernel_kind 自增（`if (kind.empty() || !opts_.use_block_kernels) return false;` 提前返回 ⇒ scale1 的 kind 为空，既不进 kernel 也不进 fallback），故=1；profile 的 rows/plan_nodes 统计 plan.nodes.size()=2。两处口径在 executor.h 注释与 profile_layer.h 字段口径表里各自写明，数值正确。
- 回归验证前先定向重建两个旧 exe，避免用 11-21 的旧二进制冒充本轮无回归的证据。

## 验证方式与结果
逐条结论（全部通过，两条非阻断观察）：
1) 宏已复原：profile_switch.h:18 = `#  define MYLIB_V3_PROFILE 0`，全文无 ON 痕迹（#error 自检段完好）；git status 91 行、与基线一致；`git diff -- include/AI src/AI tests/ai/neural_network/v3/test_v3_profile_layer.cpp` 中 profile_switch.h 无差异（未跟踪），v3/run 仅执行器与 GPU 执行器的 T2 既有改动（属本轮专项前序实现，非本轮新增）。
2) build/ 无 ON 残留：见上 strings 矩阵；全 build 目录扫 *.lib/*.obj/*.exe/*.dll，含 `v3-executor-profile/1` 的文件数=0（mylib_ai_neural_network.lib 648MB 用分块扫描，命中 0）。
3) OFF 可复现：`.\build\tests\Release\neural_network\test_v3_profile_layer.exe`（cwd=仓库根）→ `[v3-profile] MYLIB_V3_PROFILE=0：关闭态只做位级门` / `[v3-profile][gate] diff=0 outputs=1 fnv1a64=116892407060c9e3` / `[ PASSED ] 1` / exit=0，两条与日志逐字符一致。
4) ON 证据真实且自洽：`[gate] diff=0 outputs=1 fnv1a64=116892407060c9e3` 与 OFF 逐字符相等；`rows=2 plan_nodes=2` 与 make_profile_plan() 的 conv0/scale1 两节点一致；`node=0 op=conv2d path=pool peak=8 tasks=8`、`node=1 op=t2_profile_scale_op path=inline peak=1 tasks=1` 与用例断言 `peak_by_node[0]>1`、`peak_by_node[1]==1`、`dispatched_tasks==kConvBlocks(8)` / `1` 完全对应；`cross-check rows=2 fields=13 mismatches=0`；`[frame] frame_ms=4.4902 nodes=2 tasks=9`，9=8+1 自洽。
5) exit-smoke：%TEMP%\\v3_exit_smoke_100456 三份文件 1053B/281B/85B 非零；json 顶层与行内键序=冻结表，13/6 字段，schema=v3-executor-profile/1；CSV 与 JSON 数值逐字符一致；无 0xC0000409/0xC00005（Application 日志 10:00–10:12 无相关崩溃事件，仅 .NET/AMD 安装器无关条目）。注：exit-smoke 与 ON 主跑的墙钟数值不同（conv 1.8019 vs 3.8825）属正常测量差异，结构性字段完全一致。
6) 口径：窗口内只有 profile_switch.h 被写（mtime 10:05:00），测试文件 mtime 11-21 20:53、executor 11-21 22:06、gpu_executor 11-21 22:42 均早于本轮 ⇒ 未为了让断言变绿改测试或库；ON 构建里 `关闭态只做位级门` 0 命中且 row/cross-check/frame 全齐 ⇒ diff=0 在 ON 分支真实执行；满足裁定 B（手工指纹比对，两侧逐字符相等）。
7) 口径差异：见 decisions 第 5 条，无真缺陷。
8) 回归（OFF）：test_executor_parity exit=0，9 条臂全部 diff=0、blocks 320/320、inline_waits=0，`[TOTAL] diff=0`、`[repeat] diff=0`；test_executor_delivery_stats exit=0，3/3 PASS（ordered blocks=14/14 hash=4110542b10d35d2d、backpressure V3R1008、alias-safe/unsafe V3R1014、kernel_nodes/fallback 四态如预期）。
非阻断观察：① parity 的 `[latest_i3]` 臂偶发 delivered=3 dropped=1（[TOTAL] elems 在 979776/952560 间波动，diff 恒 0）——是该用例 latest 策略自身的丢帧行为，与 T2 无关，未影响判定。② 裁定 C 口径限制在检查点已写明：peak=8 只代表该节点 8 块并发，不能推断池被用满，T5 不得据此下结论。
<parameter name="unfinished">[]

## 未完成项
（无）

## 遗留风险
- ON 构建产物已被 OFF 重建覆盖，本轮无法再复跑 ON 侧；其真实性由仓库外日志 + 仅 ON 构型才可能产出的 json/csv（schema=v3-executor-profile/1、13 字段表头）共同支撑，无法做「重跑同一 exe」式复核。
- 构建期与另一并行 cmake --build 撞车：两次 LNK1104 造成 mylib_ai_neural_network.lib 短暂缺失，我已定向重建恢复。若该并行会话也在同一时刻观察 build/，可能看到库缺失的中间态；仓库源码未受影响。
- parity 用例 latest 臂的丢帧使 [TOTAL] elems 非定值，将来若有人把 elems 当基线比对会误判，建议在台账里只登记 diff。
- 我的两次定向重建把 executor.lib 与两个测试 exe 的时间戳推进到 10:31–10:32；检查点里「10:05:42 的 OFF 二进制」这一时间锚点只对 test_v3_profile_layer.exe 仍成立。

## 下一步建议
T2 ON 侧硬门判 PASS，可进 T5。建议父会话：(a) 在数值/位级台账登记 OFF=ON=fnv1a64 116892407060c9e3、diff=0、rows=2、plan_nodes=2、frames=1、mismatches=0、exit-smoke exit=0，并注明「ON 无 exe 可复跑，只能重走 改1→重建→改0→重建」；(b) T5 引用 peak_concurrency 时按裁定 C 只写「节点内块是否全部并发」；(c) 若需 ON 长期证据，T5 前先把 ON 构建的 exe 复制到仓库外留档；(d) 需要完整 ON 侧逐算子读数时按新流程重取，不复用本轮单次采样。

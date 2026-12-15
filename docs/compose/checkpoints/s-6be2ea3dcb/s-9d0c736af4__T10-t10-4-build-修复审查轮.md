# T10-t10-4-build-修复审查轮

生成时间：2026-11-21T05:10:56.413Z
> 会话：s-9d0c736af4

## 本轮目标
窄口径复核修复轮 4 项修复（postprocess.md 4 锚点 / §1 G1+§1.2 措辞 / 「13 个未构建 target」/ 批次与来源标注）+ 三份文档锚点 + 范围，判定闭环与否。

## 变更文件
- 只读轮，未改任何文件（唯一写入=本检查点）

## 关键决策
- postprocess.md:439 四锚点用 CMakeLists 实测行独立反查通过（2574/2593/2612/2636 = 四 target 的 NAME 行），非脚本 defsym 巧合
- §1.2 的「既有证据 / 首现证据」双列 + :64 证据边界段使两 GL 例口径为「首现/未定性」，质量轮「既有」判断已撤销
- 「13 个未构建 target + 1 孤儿 target」与 17→31 exe / 30→31 target 自洽，质量轮矛盾项解除
- 判定闭环：修复轮 4 项修复全部落地且无回归；2 条措辞建议（:35/:37「§1.2 既有失败豁免」修饰语、:35「由过转败」前提未确立）不阻塞本轮判通过

## 验证方式与结果
1) postprocess.md:439 现为 tests/ai/neural_network/CMakeLists.txt:2574 / :2593 / :2612 / :2636；独立反查（Get-Content 取行 + Select-String NAME）确认四行恰为 NAME test_postprocess_{decode,safety,veto,temporal}。重跑 check_anchors.ps1 -Md postprocess.md ⇒ SCALE=172 OK=164 MISMATCH=8 NOTFOUND=0 EMPTY=0 VERDICT=FAIL；8 条逐条列全 = registry.h 204/208/210/200/205/203（md:90–95）6 条 + src/AI/neural_network/CMakeLists.txt:235（md:5、md:439）2 条，与质量轮记录逐条同名同值，无第 9 条；原 4 条 tests 锚点均转 OK（注意：命中来源是 window±3 命中同行 DEPENDS 库名，非 defsym 回证，行号正确性靠人读反查保证）。2) 方案:35 G1 已无「GL 侧既有失败」，写「GL 侧失败、2026-11-21 全量 ctest 首现（Release）、根因未定性」+ GL renderer=AMD Radeon(TM) 610M + 9/9 台账未区分 Release/Debug + 不能排除并行会话 GL/rhi 改动或设备差异，豁免依据 §1 G5 + T10 不含 GL 训练（T10.5 三期）；§1.2 标题 :55「失败豁免证据…后两行为 2026-11-21 首现的 GL 侧失败（未定性，豁免不计门）」、表头 :57「既有证据 / 首现证据」、:61「候选解释（未定性）」、:64 新增「首现与未定性（证据边界）」段（含无 -C Release、若 11-20 Release 曾通过须另立定性任务）；§10 挂账 :403 第 9 条「GL fp16 fixture 与 GL 训练发散的定性」（max_ratio=1.39491、500/8192、bound 8.7e-5、loss 28.879→245.57、test_gpu_cpu_benchmark.cpp:283/:286 实测对应 rel<0.5f 与 gpu.last<gpu.first-1.0f）；gpu_backend:297-299 同口径「2026-11-21 首现、未定性」。grep 「既有」：方案 15 条、gpu_backend 5 条，逐条判断——仅方案:35/:37「§1.2 既有失败豁免」修饰语已过时（§1.2 现含 2 条首现项），其余（裁定 c 既有豁免、表头、:64 明确否定、既有字段/既有 vk 用例等）语境成立，无「GL 侧既有失败」式断言。3) 方案:215 / gpu_backend:291 均为「补齐 13 个未构建 target 的 Release 构建（HEAD 已定义、缺 exe；17 exe→31 exe）+ 1 个新增孤儿 target（30→31 target）」，与同段「30→31 target」不矛盾（17+13+1=31）。4) 批次：方案:220 与 gpu_backend:295/301 均标 12:13（920.12/509/367.44）与 12:45 复核（908.61/494.75/369.92）两批次，并注「批次相关、属环境波动，只作诊断，不作 §8 性能门证据」；来源：方案:418 / gpu_backend:307 均补 140 GFLOPS=用户提供的 R9 9955HX fp32 理论值（仓内无源码出处）、0.42 s/帧=demo GPU 臂观测（D1-v3 ui-camera 质量轮临时检查点，非 bench 口径）；与 build/qa_perf_budget32/summary.md:32（3082.22 ms）、:54（4.47 s/帧含 111 次对拍开销）、:55（无 0.42 s 记录）一致，来源说明属实。5) 锚点三份重跑：方案 SCALE=289 OK=289 MISMATCH=0 VERDICT=PASS；gpu_backend SCALE=81 OK=81 PASS；demo SCALE=56 OK=56 PASS。6) 语义抽查 ≥5：:35 G1、:55/57/61/64 §1.2（两处改写段）、:215/:220 §6 T10.4、gpu_backend:291-301 §9.1、postprocess:439↔CMake 2574/2593/2612/2636、:403 §10-9 + test_gpu_cpu_benchmark.cpp:283/:286。7) 范围：HEAD=d9425474；全树 mtime>12:45:30（排除 build/.git/docs/compose/checkpoints）仅 3 个文件：postprocess.md 13:05:22、gpu_backend.md 13:06:37、方案 13:07:11；git status 该三者为 postprocess.md(M)、gpu_backend.md(??)、方案(??)；源码/CMake/头文件/并行会话 rhi·vk·C8 文件均无窗口内 mtime 变化；未跑构建。结论：7 项全 PASS ⇒ 闭环（另有 2 条非阻塞措辞建议 + 1 条脚本口径注记）。

## 未完成项
- T10.4 第 2/3 部分（13 键逐算子对拍、两干净窗 bench、无 DISABLED/容差泄漏）未做，质量门未勾选
- （建议项，非阻塞）方案:35/:37 的「§1.2 既有失败豁免」建议改为「除 §1.2 豁免外」；:35「由过转败」建议改条件句或限定为 fp16 例

## 遗留风险
- postprocess.md 仍余 8 条 MISMATCH（registry.h 6 + src/AI/neural_network/CMakeLists.txt 2），属并行会话未提交改动位移，提交后自愈；本轮不碰（非本轮范围）
- check_anchors 对 439 那 4 条的 OK 来自 window±3 命中同行 DEPENDS 库名，脚本本身不约束行号正确性；后续改动若再位移，需靠人读反查而非脚本
- 方案:35「同一 exe/GL 源码未变却由过转败」为前提未确立的推断（9/9 台账未区分 Release/Debug；test_gpu_cpu_benchmark 属 13 个新建 target、此前从未跑过），与 :64 证据边界存在张力，建议改条件句或限定为 fp16 例
- 0.42 s/帧与 140 GFLOPS 仍无仓内可复算出处（已标注来源，只作诊断不进性能门）
- postprocess.md 未提交 diff 含 :393/:496 两处 D1-v3 内容，属更早轮次；mtime 单一时间戳无法按行区分归属，仅能凭修复轮检查点清单与内容判断

## 下一步建议
lead 可判 T10.4 第 1 部分通过并开第 2 部分；如顺手，建议两处一行措辞微调（§1.2 既有失败豁免 → §1.2 豁免；由过转败改条件句）。

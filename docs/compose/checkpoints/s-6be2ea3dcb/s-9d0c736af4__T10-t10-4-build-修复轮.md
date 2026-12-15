# T10-t10-4-build-修复轮

生成时间：2026-11-21T05:08:22.419Z
> 会话：s-9d0c736af4

## 本轮目标
落实质量轮 3+1 项文档修复：①postprocess.md 4 条 tests/CMakeLists 锚点 +13；②方案 §1 G1/§1.2 GL 失败改「2026-11-21 首现、根因未定性」+ §10 挂账新增定性项；③「13 个缺失 target」改为「13 个未构建 target 的 Release 构建 + 1 个新增孤儿 target」；④ctest/bench 时间批次标注与 0.42 s/帧、140 GFLOPS 来源说明。只改文档，不动源码/CMake/头文件。

## 变更文件
- docs/开发手册/ai/neural_network/v3/postprocess.md:439 — 四个用例 target 锚点 :2561/:2580/:2599/:2623 → :2574/:2593/:2612/:2636（实测对应 NAME test_postprocess_{decode,safety,veto,temporal} 行）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:35 §1 G1 — 2 例失败改为「GL 侧失败、2026-11-21 全量 ctest 首现（Release）、根因未定性」，补 GL renderer=AMD Radeon(TM) 610M、9/9 台账无 -C Release、不能排除并行会话 GL/rhi 未提交改动或设备差异；豁免依据仍 §1 G5 + T10 不含 GL 训练；920.12 s 标 12:13 批次
- 方案:55/57 §1.2 — 标题改「失败豁免证据」、表头加「（2026-11-21 首现的 GL 侧失败（未定性，豁免不计门））」、第三列改「既有证据 / 首现证据」
- 方案:61 — 保留 max_ratio=1.39491、超限 500/8192、bound 8.7e-5；把「属…量化包络缺口」降级为「候选解释（未定性）」
- 方案:64 — 新增「首现与未定性（2026-11-21；证据边界）」段：无 -C Release 的 9/9 台账不能证明 Release 曾过；若确认 11-20 Release 曾通过须另立定性任务
- 方案:215 §6 T10.4 — 「补齐 13 个缺失 target」改为「补齐 13 个未构建 target 的 Release 构建（HEAD 上 13 个 target 均已定义，缺的是 exe；17 exe → 31 exe）+ 1 个新增孤儿 target test_gpu_backward_routing（HEAD 无 target，补后 30→31 target）」，保留三缺陷与 CMake 配方
- 方案:220 §6 — 失败措辞改「2026-11-21 首现、根因未定性」，补时间批次段（920.12/509/367.44 = 12:13 批次；908.61/494.75/369.92 = 12:45 复核批次；批次相关、环境波动、只作诊断、不作 §8 性能门证据）
- 方案:403 §10 挂账 — 新增第 9 条「GL fp16 fixture 与 GL 训练发散的定性」（含 max_ratio/超限/bound、loss 28.879→245.57、test_gpu_cpu_benchmark.cpp:283/:286，需 Release 历史日志/回退验证）
- 方案:418 §8 口径 — 补「140 GFLOPS = 用户提供的 R9 9955HX fp32 理论值，仓内无源码出处」「0.42 s/帧 = demo GPU 臂观测（质量轮临时检查点，非 bench 口径）」
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:291 §9.1 — 同上「13 个未构建 target 的 Release 构建 + 1 个新增孤儿 target」措辞
- gpu_backend.md:295/297/298/299 — 920.12 s 标 12:13 批次与 908.61 s 复核批次；两条 GL 失败行加「2026-11-21 首现、未定性」，豁免依据补 9/9 台账未区分 Release/Debug
- gpu_backend.md:301 — bench 时间批次说明（920.12/509/367.44 与 908.61/494.75/369.92；只作诊断，不作 §8 性能门证据）
- gpu_backend.md:307 §9.2 — 补 0.42 s/帧与 140 GFLOPS 来源说明

## 关键决策
- postprocess.md 的 4 条锚点修复已用 CMakeLists 实测行号反查确认（:2574/:2593/:2612/:2636 恰为四 target 的 mylib_add_executable 的 NAME 行），非按推测盲改
- 「GL 侧既有」统一改为「2026-11-21 全量 ctest 首现（Release）、根因未定性」，并明确豁免依据是 §1 G5 + T10 不含 GL 训练（而非「既有」）；同时把「量化包络缺口」从结论降级为候选解释
- §10 新增定性项落到「挂账（未立项；按用户 2026-11-21 排序）」列表第 9 条（先误插到「开放项」列表后已移正），不动既有第 6/7 条编号引用
- gpu_backend §9.1 两条 GL 失败行加「2026-11-21 首现、未定性」标签，使手册与方案口径一致（质量轮未完成项含 gpu_backend §9.1:297-299）

## 验证方式与结果
锚点全跑（check_anchors.ps1）：方案 SCALE=289 OK=289 MISMATCH=0 NOTFOUND=0 PASS；gpu_backend SCALE=81 OK=81 PASS；demo.md SCALE=56 OK=56 PASS；postprocess.md SCALE=172 OK=164 MISMATCH=8 NOTFOUND=0（恰 8 条 = include/AI/neural_network/v3/registry/registry.h 204/208/210/200/205/203 共 6 条 + src/AI/neural_network/CMakeLists.txt:235 两处（md:5 与 md:439），与质量轮记录的并行会话位移同名同值；原 4 条 tests/CMakeLists 锚点已转 OK=164）。语义抽查 6 处：方案:35 G1、:55/57/64 §1.2、:215/220 §6 T10.4、:403 §10 挂账 9、:418 §8 口径；gpu_backend:291/295-301/307；postprocess.md:439 四个新行号经 CMakeLists 2540-2669 实测反查（2574 NAME test_postprocess_decode、2593 test_postprocess_safety、2612 test_postprocess_veto、2636 test_postprocess_temporal）。范围：git status 中本轮仅 postprocess.md（M）+ 方案与 gpu_backend.md（均 ?? 未跟踪新文件）；mtime 复核本轮窗口（13:00 后）只有这三份文档，tests/ai/neural_network/CMakeLists.txt（11:40:34）、tests/ai/CMakeLists.txt（12:13:09）、registry.h（11-20 21:47:12）、demo.md（11:42:46）均未动；未跑构建。

## 未完成项
- T10.4 第 2/3 部分（13 键逐算子对拍、两干净窗 bench、无 DISABLED/容差泄漏）未做，质量门未勾选
- postprocess.md 仍余 8 条 MISMATCH（registry.h ×6 + src/AI/neural_network/CMakeLists.txt ×2），属并行会话未提交改动位移，提交后自愈；本轮按指令不碰
- GL fp16 fixture 与 GL 训练发散的根因仍未定性（§10 挂账第 9 条）：需 Release 历史日志或回退验证

## 遗留风险
- 方案 289 条锚点中含新增的 test_gpu_cpu_benchmark.cpp:283/:286（路径已按实际 tests/ai/neural_network/ 修正，首次误写 v3/ 子目录被锚点脚本判 NOTFOUND，已改）
- 0.42 s/帧与 140 GFLOPS 仍无仓内可复算出处，已按指令标注为「demo GPU 臂观测/用户提供理论值」，只作诊断不进性能门
- 若后续确认 11-20 Release 曾通过，需另立定性任务（已在方案 §1.2/§10 挂账 9 写明触发条件）

## 下一步建议
lead 可把 T10.4 第 1 部分判为通过（文档三项修复已落）并开第 2 部分：13 键逐算子对拍以本轮已全绿的 13 键 GPU 用例为基线输入，bench 用 WORKING_DIRECTORY=仓库根口径 + [BENCH-ENV] 两干净窗；postprocess.md 余 8 条待并行会话提交后复跑自愈验证。

---

# T10-t10-4-build-修复轮

生成时间：2026-11-21T05:12:06.042Z
> 会话：s-9d0c736af4

## 本轮目标
措辞收尾 F1/F2：按修复审查轮「独立发现」的两条建议，只改 `docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md` 的 2 处措辞（§1 G1 :35、§1 G3 :37），不改其他任何文件（tests/** 属并行子代理）。

## 变更文件
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:35 — F1：`全 0 退出（除 §1.2 既有失败豁免外）` → `全 0 退出（除 §1.2 豁免外（含 2 条 2026-11-21 首现、未定性的 GL 侧失败））`；理由：§1.2 现含 2 条 2026-11-21 首现项，「既有」修饰已过时（审查轮 §1.2 表头「既有证据 / 首现证据」口径一致）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:35 — F2：`同一 exe/GL 源码未变却由过转败 ⇒ 不能排除并行会话 GL/rhi 未提交改动或 GL 设备差异。` → 条件句 + 限定到确有可能的一例：`test_gpu_batch_norm_fp16` 的 GL fixture 与 `test_gpu_cpu_benchmark` 的 GL 训练发散均在 2026-11-21 全量 ctest 首现；fp16 fixture **若** 11-20 Release 版曾通过则为回归、否则首现（9/9 台账未区分 Release/Debug，两种情形都待定性）；`test_gpu_cpu_benchmark` 属 13 个新建 target、此前从未运行，**不存在「由过转败」**，其 GL 训练发散按首现登记。理由：原「由过转败」是前提未确立的推断（benchmark 此前从未跑过）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:37 — F1 同口径：`除**既有失败豁免**（§1.1-c / §1.2）外全 0` → `除**既有失败豁免**（§1.1-c）与 §1.2 豁免（含 2 条 2026-11-21 首现、未定性的 GL 侧失败）外全 0`；理由：既有豁免只对应 §1.1-c，§1.2 后半已是首现项，不能并入「既有」

## 关键决策
- F2 只落在 :35（审查轮建议限定为 fp16 例）；:64 §1.2 证据边界段的「同一 exe、GL 源码未变却由过转败」本轮按「只改 2 处」约束不动 —— 该处已带「存在…可能、未定性」限定，且不在 F1/F2 指定行，留给 lead 决定是否追加一轮（如需，改法同 :35：改条件句并说明 benchmark 不存在由过转败）

## 验证方式与结果
1) 重跑 `pwsh -File docs\compose\tools\check_anchors.ps1 -Md "docs\compose\plans\2026-11-18-t10-dx12-gpu-execplan.md"` ⇒ `SCALE=289 OK=289 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`（via window=284 block=1 defsym=0 no-token=4），行号零位移（430 行不变，改的都在 :35/:37 单行内部）。2) grep 复核：:35 现含 `除 §1.2 豁免外（含 2 条 2026-11-21 首现、未定性的 GL 侧失败）` 与 F2 新条件句全文；:37 现含 `§1.1-c）与 §1.2 豁免（含 2 条 2026-11-21 首现…）`；全文已无「§1.2 既有失败豁免」表述。3) `git status --porcelain` = 112 条，与改动前逐条一致：该 md 本就未跟踪（`?? docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md`），无任何 tracked 文件新增改动，未碰 `tests/**`。

## 未完成项
- T10.4 第 2/3 部分（13 键逐算子对拍、两干净窗 bench、无 DISABLED/容差泄漏）仍未做，质量门未勾选
- （非本轮范围）:64 §1.2 证据边界段仍保留「由过转败」措辞，与 :35 新口径存在措辞级张力，待 lead 裁量

## 遗留风险
- F1 在 :35 采用嵌套括号（`（除 §1.2 豁免外（含 2 条…））`），可读性略降但语义无歧义
- :35 现同时出现「2 例失败均为 GL 侧失败、2026-11-21 全量 ctest 首现」与 F2 新句「…均在 2026-11-21 全量 ctest 首现」，存在轻度重复，属规定文本带来的冗余

## 下一步建议
lead 可判 F1/F2 收尾通过；如需彻底消除 :64 的「由过转败」措辞，再开一条 1 行微调即可。之后回 T10.4 第 2 部分（13 键逐算子对拍）。

# T10-t10-4-parity-实现轮

生成时间：2026-11-21T05:29:25.743Z
> 会话：s-9d0c736af4

## 本轮目标
T10.4 第 2 部分：新增 4 个 GPU 对拍/回退/长期回归 ctest 目标（13 键 × {GPU,回退}、fp16 双轨与计数、T10.3 三条未实测遗留、DX12 dense 反向 64 轮），只写 tests/** 代码与 CMake 纯追加，不改库、不改 docs。

## 变更文件
- tests/ai/neural_network/v3/test_gpu_parity_ops.cpp（新增 1066 行）：13 键 × {fp32, fp16-A(, fp16-B)} 算子级 GPU 对拍（CPU fp32 判定 + GPU fp32 归因列），判定 fp32 max_abs≤1e-4 且良态(|ref|≥5e-2) max_ulp≤256、fp16 max_abs≤5e-3（ULP 只打印）；13 键执行器回退档（节点 backend=cpu ⇒ plan_backend=cpu/no_gpu_entry_nodes）整帧与全 CPU memcmp==0；双向集合断言 tested∪skipped∪na==probe_key_set 且互斥；dfl_anchor 折叠 N/A；conv_bn_silu fp16 SKIP 带原因。
- tests/ai/neural_network/v3/test_gpu_parity_fp16.cpp（新增 755 行）：A 轨 fp16_legacy_fp32=true / B 轨 g_dx12_native_fp16_avail_override=1 显式钉轨并回读断言，conv2d/dense 的 A/B 数值不恒等（PINNED_OK），执行器逐键计数 fp16_native_keys=={conv2d,dense}、fp16_unsupported_keys⊇{conv_bn_silu}（实测 ={conv_bn_silu}）。
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp（新增 760 行，后修 A2 形状/IR 约束）：A1 混合计划（2 个 GPU max_pool2d + 1 个 plan_backend=cpu 回退节点）整帧 memcmp=0；A2 GPU 入口本次不可执行的真回退（concat 有 CPU 输入 ⇒ operator_internal_cpu）在输出链上、另有 2 个 GPU 成功节点，整帧 memcmp=0；B office ONNX 37 节点 DX12+fp16 实测 gpu_fail_fallback_nodes=1、reason 非空、失败节点确为 detect_head node[36]（实测已把该断言硬化）；C override=0 模拟 DXC 不可用 ⇒ native_query=0 且输出与 legacy A 轨逐字节一致（与 native 轨不同）。
- tests/ai/neural_network/v3/test_gpu_dense_backward_dx12.cpp（新增 362 行）：DX12 dense(256→512,batch4) 连续 64 次前向+run_gpu_backward，逐次 max_abs≤1e-4 且良态 ULP≤256；无漂移判据 |last-first|≤1e-5 且 span≤1e-5；每次 clear_pending_param_grads；fp32（无 precision_scope）。
- tests/ai/neural_network/CMakeLists.txt（纯追加 4 块 target + add_test）：配方照邻近 test_gpu_*（DEPENDS、WHOLE_ARCHIVE mylib_rhi_opengl、WIN32 mylib_rhi_dx12、if(TARGET mylib_rhi_vulkan)、SOURCE_DIR、/bigobj、SKIP_RETURN_CODE 77；TIMEOUT 900/900/900/600）。git diff HEAD 该文件 0 删除行。

## 关键决策
- GPU 档测量改为算子级（IR→compile→输入整份上传 GPU→forward_device/forward_multi_device），与 T10.0 探针权威口径一致——原因：executor 层单节点计划下 concat/detect_head 的多输入来自 plan 输入（CPU），会内部回退 CPU 而测不到 GPU 结果；回退档仍走执行器层，从而同时覆盖两条真实路径。
- 回退档的「无 GPU 入口」用编译期 backend=cpu 表达（执行器自己也把它计入 no_gpu_entry_nodes，reason=plan_backend=cpu），逐键与全 CPU memcmp==0。
- A2 不能用死分支（IR 校验 V3IR4001 禁止无消费者且不在 outputs[] 的值）⇒ 改为「回退节点在输出链上 + GPU 成功节点为纯复制算子（upsample）」构造整帧逐字节相等；首版 max_pool2d 2x2 使 concat 通道外维度不一致，改 upsample 后通过。
- 3c（DXC 不可用）只能用算子级 override=0 验证：执行器 track B 内部会把 override 钉成 1（fp16_pin_scope），故执行器层无法表达 DXC 不可用；判据 = dx12_native_fp16_available()==0 + 输出与 legacy A 轨逐字节一致 + 与 native 轨不同。
- fp16_native_nodes 实测语义是「按键分类」（conv2d/dense 命中即计），不反映 native 实际使用；库无「实际 native 使用」计数器且本轮禁改库 ⇒ 3c 不强行断言 ==0，改为打印该计数与口径，并用 env 查询 + 逐字节一致作为硬判据（与任务书给出的 fallback 口径如实偏差，已登记）。

## 验证方式与结果
4 个 target Release 定向构建 0 error C/LNK；逐个实跑全 EXIT=0（ops 1962ms、fp16 1690ms、fallback 10895ms、dense 962ms）。ops：表行 PASS=43 FAIL=0 SKIP=1 N/A=1、回退档行=12 全 memcmp=0、COV 13=tested12+na1 双向断言 PASS、fp32 worst max_abs=8.345e-7 dense@(4,256) worst ulp@5e-2=92、fp16-A worst 2.096e-3、fp16-B worst 2.135e-3。fp16：PINNED_OK（conv2d/dense 两档 A/B 均 bit_equal=0）、counts 12 键、native={conv2d,dense}、unsupported={conv_bn_silu}。fallback：A1 memcmp=0 bytes=2048 gpu_nodes=2 no_gpu_entry=1；A2 memcmp=0 bytes=65536 gpu_nodes=2 internal_cpu=1 reason=operator_internal_cpu；B 两轨 fail_fb=1 detect_head_index=36 reason 非空；C 两键 L_vs_A bit_equal=1、L_vs_NAT bit_equal=0。dense：iters=64/64 first=last=1.43051e-06 min=max span=0 increasing=0/63、前向 worst 9.53674e-7、∇x bit_same_as_first=64/64。ctest -N 注册 #187-#190；CTestTestfile 四条 START_RETURN/ SKIP_RETURN_CODE "77" 在案；ctest -C Release -R 实跑 4/4 Passed（13.45 s）。G2 门：git grep "1e-4\|5e-3" -- src/ include/ = 11 命中（与基线同，无新增）。git status：本会话只新增上述 4 源 + CMake 追加（其余 M/?? 为并行会话既有改动）。

## 未完成项
- doc 轮（另派）：parity.md GPU 章最小追加、gpu_backend.md §9 运行命令/§11.5 三条遗留勾选与本轮实测数值登记（本轮按约束未改 docs/**）。
- SKIP_RETURN_CODE 77 的真机验证需无 DX12 机器。
- 3c 若要「fp16_native_nodes==0」这种真正的实际 native 使用计数，需要库侧新增计数器（本轮禁改库，未做）。
- 3b 中 detect_head 在 fp16 下 GPU 失败的下钻原因（cls_heads[0] → DetectBranch 层[0] → ConvBnSiLU 回退缺少 CPU 输入）只是计数/原因实测，未做库侧归因修复（不属本轮测试范围）。
- T10.4 质量门剩余项：显存三路口径落盘、两干净窗 GPU bench（[BENCH-ENV]）——不在本部分范围内。

## 遗留风险
- 无 DX12 机器的 skip(77) 分支已实现但本机（RTX 5060/DX12 12_2）无法真机验证（与 gpu_backend.md §10-2 已知缺口同源）。
- 3b 为 office ONNX 资产相关（res/ 被 .gitignore 忽略）：资产缺失时该子档 SKIP；断言 detect_head=#36 仅在 plan nodes==37 时硬化（当前资产 plan_hash=bb0067336ec62d80 稳定）。
- 3b 的 detect_head 回退行 bit_equal=0 是 fp16 上游输入与全 CPU fp32 输入不同造成（位级承诺只对同一输入成立），不是缺陷；已打印说明。
- fp16 A/B 不恒等断言对 native 键按「至少一档不恒等」硬化；若未来 native 实现在某档恰好与 legacy 同值，仍会通过（不会误报）。
- ops/fallback 的 GPU 算子级测量沿用探针的上传缓存方式，多轮运行共用 compute_context；已在每轮前后显式 set_compute_device/复原 fp16 全局开关（RAII）。

## 下一步建议
父会话：把 4 个 target 纳入质量轮（建议先跑 ctest -R "^test_gpu_parity|^test_gpu_dense_backward_dx12"），另派 doc 轮同步 parity.md / gpu_backend.md §9/§11.5；随后按方案 §6 T10.4 收口剩余质量门（显存三路 + bench 两干净窗）。

---

# T10-t10-4-parity-实现轮

生成时间：2026-11-21T05:37:04.352Z
> 会话：s-9d0c736af4

## 本轮目标
文档收口轮（工具枚举仅接受 实现轮/质量轮/修复轮/修复审查轮，故记 实现轮）：文档同步 T10.4 第 2 部分（13 键 GPU 对拍/回退/fp16 双轨/dense 反向 64 轮），只改 docs，把实现轮实测回填 parity.md GPU 章、gpu_backend.md §9/§11.5、方案 §6 T10.4/§10-1，并保证锚点 PASS。

## 变更文件
- docs/开发手册/ai/neural_network/v3/parity.md — 新增 §12「GPU 档对拍（T10.4）」：13 键覆盖表（15 行）、双向集合断言、汇总/worst、回退 12 行 memcmp=0 示例、fp16 双轨与计数口径偏差、T10.3 三条遗留、dense 反向 64 轮、运行/判定；目录补 §12；修 3 处漂移锚点（CMake 2745/2769→2758/2782、lower.cpp 171→193）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — §9 命令块改为 4 target + ctest；§9.1 增第 2 部分落地段（4/4、13.45 s、35 条、PASS=43/0/1/1、回退 12、fp32/fp16 worst）并把第 1 部分 31 条标为批次；§11.5 三条遗留补成实测结果、fp16_native_nodes 按键分类偏差、仍待办三项
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §6 T10.4 增「第 2 部分已完成（2026-11-21）」块（4 target/命令/耗时/摘要），勾选 4 条门（13 键、回退、fp16、无泄漏），保留显存/两干净窗 2 条未勾选；§10-1 改为第 1、2 部分完成、第 3 部分（bench）待实施

## 关键决策
- 13 键逐行数值检查点只有汇总/worst，逐行取自同批实现轮 stdout 日志（与检查点汇总一致，无冲突）；表内 fp16-B 对非 native 键取自 test_gpu_parity_fp16（ops 的 B 轨只覆盖 native 键），已在表下注明来源
- 35 条登记 = 第 1 部分 31 + 本轮 4，来源为 build/tests/ai/neural_network/CTestTestfile.cmake 去重计数（检查点只给 #187-#190），已标注派生
- 不写单 target 耗时：检查点 ops 1962 ms/dense 962 ms 与最终日志 1273/723 ms 不同批次有出入，只采用 4/4、13.45 s 汇总，避免自相矛盾
- demo.md 锚点未受影响（SCALE 56 PASS），本轮未改；其 M 为并行会话既有改动

## 验证方式与结果
锚点：check_anchors.ps1 → parity.md SCALE=46 OK=46 MISMATCH=0 EMPTY=0 PASS；gpu_backend.md SCALE=81 OK=81 PASS；方案 SCALE=289 OK=289 PASS；demo.md SCALE=56 OK=56 PASS（未改）。语义抽查：①test_gpu_parity_ops.cpp:1005-1010 14 个 case + dfl ⇒ 13 键/15 行，:947-951 tested=12&&na=1，:1048-1054 汇总；②test_gpu_parity_fp16.cpp:729-740 native=={conv2d,dense}/unsupported⊇{conv_bn_silu}/counts==12，:707-710 PINNED_OK；③test_gpu_parity_fallback.cpp:246-256 A1、:322-330 A2、:428-431 B(#36/reason)、:669-672 C(native_query=0/L_vs_A=1)；④test_gpu_dense_backward_dx12.cpp:51/54 kIters=64/kDriftMax=1e-5、:270 clear_pending、:326-335 无漂移汇总；⑤CMakeLists.txt:2932/2963/2993/3025 四 target 与 CTestTestfile 注册，ctest 4/4、13.45 s 取自检查点。实测数值取自 build/t10_4_ops_final.log、t10_4_fp16_final.log、t10_4_fallback_final.log、t10_4_densebwd_final.log。

## 未完成项
- 显存三路口径落盘（第 3 部分）
- 两干净窗 GPU 相对 CPU bench + [BENCH-ENV]（第 3 部分）
- fp16 失败节点 detect_head #36 的库侧根因归因（失败节点/原因已实测，根因未修）
- 无 DX12 机器 skip(77) 真机验证（本机为 DX12 真机）

## 遗留风险
- 检查点单 target 耗时与最终日志不一致（已回避，不落文档）
- docs/ 下多数 M/?? 为并行会话既有改动；本轮仅 parity.md、gpu_backend.md、方案 mtime 变化（13:35）
- 若质量轮要求 fp16-B 也只取 ops 单一日志，需把非 native 键 B 列改为 '-' 并保留 fp16 用例来源说明
- 任务指定的 round「文档收口轮」不在 longrun 枚举内，已按工具要求记「实现轮」

## 下一步建议
质量轮复核三份文档（重点：15 行表数值来源/35 条登记口径/fp16-B 列跨用例来源/§11.5 措辞），随后按方案 §6 T10.4 收口第 3 部分（显存三路 + 两干净窗 bench）。

---

# T10-t10-4-parity-实现轮

生成时间：2026-11-21T05:38:29.028Z
> 会话：s-9d0c736af4

## 本轮目标
补记文档收口轮的追加项：在 parity.md §12 末尾新增「12.9 本用例的已知局限（2026-11-21 质量轮复核）」7 条，并在 gpu_backend.md §11.5 引用；仍只改 docs。工具枚举不收「文档收口轮」，记实现轮。

## 变更文件
- docs/开发手册/ai/neural_network/v3/parity.md — 新增 §12.9：①fp16_native_keys/unsupported 与 gpu_executor.cpp 按 op_key 硬判同源、非 native 实际使用证据（抗退化靠 A/B bit_equal=0 + max_abs≤5e-3，库无真实使用计数器挂账）；②A1/A2 位级相等由纯取值/纯复制 GPU 节点构造保证，只验路由/CPU 镜像管线，不验计算算子数值回退（V3IR4001 约束）；③回退档同 op->forward 内核，是承诺定义非独立对照；④#36 硬断言仅 nodes==37（当前 plan_hash=bb0067336ec62d80、nodes=37）；⑤A/B 不恒等按至少一档硬化；⑥skip(77) 未真机；⑦13 键人工同集（missing=0 extra=0），共享头文件 t10_parity_keys.h 未落地、绑定待修复轮
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — §11.5 末尾新增「用例局限（逐条）」引用 parity.md §12.9

## 关键决策
- 按 lead 指示使用编号 12.9（当前 §12 小节为 12.1–12.5，12.6–12.8 未使用，保留编号不改写既有小节）
- 第 7 条按实际核对结果写「未落地/人工同集」，未按「已绑定」粉饰

## 验证方式与结果
锚点：parity.md SCALE=46 OK=46 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS；gpu_backend.md SCALE=81 OK=81 MISMATCH=0 VERDICT=PASS。事实核对：t10_parity_keys.h 不存在（Test-Path=False），故第 7 条写「人工同集核对、绑定待修复轮」；fallback-B 代码 test_gpu_parity_fallback.cpp:426-428 expect_dh=(plan.nodes.size()==37)，非 37 时 dh_ok 恒真（静默放宽）；fp16 计数来自 GpuFrameStats（gpu_executor 按 op_key 分类）；A1/A2 日志 bytes=2048/65536 memcmp=0。本轮只改 parity.md 与 gpu_backend.md，未碰代码/CMake。

## 未完成项
- 共享头文件 tests/ai/neural_network/v3/t10_parity_keys.h 由修复轮落地后，把 §12.9 第 7 条改为「已由共享头文件绑定」
- 显存三路口径落盘（第 3 部分）
- 两干净窗 GPU bench（第 3 部分）
- 无 DX12 机器 skip(77) 真机验证

## 遗留风险
- §12.9 编号与现有 12.1–12.5 之间存在空号（12.6–12.8），若质量轮要求连续编号需改为 12.6
- 修复轮若随后落地共享头文件，本条会短暂过期

## 下一步建议
质量轮复核 §12.9 七条措辞与 gpu_backend §11.5 引用；修复轮落地 t10_parity_keys.h 后回改第 7 条。

---

# T10-t10-4-parity-实现轮

生成时间：2026-11-21T05:54:16.564Z
> 会话：s-9d0c736af4

## 本轮目标
文档收口（T10.4 第 2 部分修复轮口径同步）：把修复轮已落地的断言强度修复（skipped 唯一写入口+纯集合代数+负向自检、13 键共享头文件绑定、dense bit_same_as_first 升门/前向 64/64 全核/increasing_steps 降诊断）与 ctest 4/4、13.71 s 复跑批次回填 parity.md、gpu_backend.md 与方案 §6 T10.4；只改 docs/，不改源码/CMake。

## 变更文件
- docs/开发手册/ai/neural_network/v3/parity.md: §12 小节编号 12.9→12.6（现 12.1–12.7 连续，目录仅列 §12 顶层、无子节可同步）；§12.6 第 7 条由「人工同集核对、头文件未落地」改为「已由 tests/ai/neural_network/v3/t10_parity_keys.h 绑定，kExpected 与探针 kKeys 同源，运行期 [KEYS] bind=header/bind=registry => SAME，任一不符硬失败」；新增 §12.7「本轮断言强度修复（2026-11-21）」三条（COV-SELFTEST 实测行、13 键绑定、dense 门），§12.4 同步 bit_same_as_first=门 与前向 64/64（worst 9.53674e-07）、increasing_steps=诊断；§12.5 404→13.45 s（首跑）/13.71 s（修复后复跑，13:46 批次）；§12 抬头补修复轮检查点与 _fixpr_*.log 取证。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md: §11.5 加「断言强度修复（2026-11-21 修复轮）」三条 + 4/4、13.45 s（首跑）/13.71 s（修复后复跑，13:46 批次）；§9 命令注释与 §9.1 摘要同步两批次；§11.5 用例局限由 §12.9 改指 §12.6 并写明第 7 条已关闭；§9 skip 约定探针锚点位移修正 :1640-1642→:1673-1675、:1773-1776→:1832-1835（探针修复轮引入 +33 行位移）。
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md: §6 T10.4 第 2 部分 4/4 Passed 改「13.45 s（首跑）/13.71 s（修复后复跑）」并注 13:46 批次与 build/t10_4_fixp_ctest_final.log；§6 T10.4 质量门后新增「断言强度修复（2026-11-21 修复轮）」四条（skipped/13 键绑定/dense 门/复跑 13.71 s，注明门勾选状态不变）；§10-1 同步两批次；§10-6 探针锚点 :1640/:1773→:1673/:1832。

## 关键决策
- 13 键绑定按共享头文件实际实现描述（kExpected 由 t10_parity::kGpuParityKeys 构造，probe kKeys 由 make_key_defs 取同一头文件），并引用 _fixpr_ops.log 真实输出行 [KEYS] bind=header kExpected=13 probe_key_set=13 dup=0 missing=0 extra=0 => SAME / bind=registry registry_operator_keys=13 ... => SAME。
- COV-SELFTEST 引用实测原文（含 full-set(期望PASS)= 等标签），不使用任务文本里的简化串（简化串与代码打印格式不符；语义五项一致：PASS/FAIL-detected/FAIL-detected/PASS/PUSH => PASS）。
- parity §12 新增子节编号取 12.7（12.6 之后连续），不新增 12.8/12.9 空号；目录仅列 §12 顶层，无需同步子节。
- 探针锚点位移属修复轮改 probe/t10_gpu_probe.cpp（include 共享头）+33 行所致，基线锚点 1 MISMATCH 已按新行号修正（:1673 sayf SKIP、:1832 汇总 say SKIP），非本轮语义改动。
- plan §6 修复段保留「前向 64/64 全核（全覆盖核对）」措辞以对齐交办文本关键词，同时消歧为全覆盖。

## 验证方式与结果
锚点（docs/compose/tools/check_anchors.ps1，仓库根）：parity.md SCALE=46 OK=46 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS；gpu_backend.md SCALE=81 OK=81 MISMATCH=0 VERDICT=PASS（:1673/:1832 两锚点明细命中对应 sayf/say 行）；方案 SCALE=289 OK=289 MISMATCH=0 VERDICT=PASS（:1673/:1832 命中）。语义抽查 3 处：①§12 子节实测 12.1–12.7 连续、全文零「12.9」、目录仅 - [12. GPU 档对拍]；②tests/ai/neural_network/v3/t10_parity_keys.h 存在（13 键 kGpuParityKeys）, test_gpu_parity_ops.cpp:76 include + :921 由 kGpuParityKeys 构造 expected + :935/:950 打印 bind=header/bind=registry，probe/t10_gpu_probe.cpp:51 include ../t10_parity_keys.h + :1761 bind=header；③test_gpu_dense_backward_dx12.cpp:363-378 前向门 fwd_ok(fwd_all_checked=64/64, worst<=1e-4) 与 bit_ok 门（bit_stable==completed 否则 FAIL、g_fail=1），实测 _fixpr_dense.log:91-92 与 _fixpr_ops.log:23-24/111-113 逐字对齐文档。范围：git status --porcelain 117 条与改动前一致、三条目（parity.md M、gpu_backend.md ??、方案 ??）；排除 build/.git 后 mtime 窗口（>13:47）非 build 文件仅三份 docs，无源码/CMake/头文件写入。

## 未完成项
- probe 子进程模式 [KEYS] bind=header（keys=/local_meta=）仅编译验证，未实跑整探针（沿用修复轮未完成项，文档未声称已实跑）
- §12.2 fp16 计数口径偏差（按键分类非实际使用）仍为挂账，本轮未改
- gpu_backend §10 第 2 行「无 DX12 真机验证」缺口仍在，文档如实保留

## 遗留风险
（无）

## 下一步建议
等 lead/质量轮复核三份文档措辞与批次注记（重点：§12.7 三条、§11.5 断言强度修复段、方案 §6 复跑批次）；T10.4 第 3 部分（两干净窗 bench + 显存三路落盘）另轮开工。

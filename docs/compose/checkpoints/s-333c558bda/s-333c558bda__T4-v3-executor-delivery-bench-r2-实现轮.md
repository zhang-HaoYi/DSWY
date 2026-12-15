# T4-v3-executor-delivery-bench-r2-实现轮

生成时间：2026-11-15T02:58:33.459Z
> 会话：s-333c558bda

## 本轮目标
T4 实现轮 r2：修复 bench V3 段编译错误并按实测完成全部运行时门禁——3 个执行器测试复跑、11 个既有回归 exe/64 用例、t9 位级、9 页锚点、bench 三臂正式两次跑 + 预算扫描；如实记录 latency 档未达标（~5~7%），补手册与证据并写 r2 检查点。

## 变更文件
- tests/ai/neural_network/bench_inference_v1v2.cpp — 修复 V3 段 4 处编译错误（V3Bundle::plan 改 v3ns::ExecPlan、补 include v3/compile/lower.h、Session(plan,opts) 类型级联、[BENCH-V3-PLAN-EQ] printf 级联）；V3 编译预算缺省 2 + MYLIB_V3_BUDGET 诊断覆盖
- src/AI/neural_network/v3/run/executor.cpp — 整节点前向单输入零拷贝：直接借用帧内槽 Tensor 指针（槽生命周期由 plan 别名规则+依赖边保证），多输入仍 forward_multi 拷贝；重跑三测位级/语义不变
- docs/开发手册/ai/neural_network/v3/executor.md §10 — 补实测表（parity/stress/delivery/11 exe 回归/bench 两次正式跑）、budget 32/4/2 扫描表、结论与单帧差距初步归因、零拷贝说明；§3/§8 行号锚点回核；§4 补单输入借用口径
- docs/开发手册/ai/neural_network/v3/exec_plan.md §10 — 回调锚点行号 958→990
- t4_v3_logs/ — test_executor_*.out（r2 复跑）、ctest_direct_*.out + summary（11 exe/64 用例）、bench_v3_office.out / bench_v3_office_r2.out（正式两次）、bench_v3_office_b{32,4,2,2_r2}.out（预算扫描）、t4_anchor_check.out、evidence_summary.txt（r2 最终版）

## 关键决策
- 子轮 r2 性质：承接原 T4 实现轮（executor/测试已由父会话编译验证），本轮只修 bench V3 段编译错误、按实测调 bench 的 V3 编译预算、做单输入零拷贝优化，并完成全部运行时门禁实测。
- bench V3 编译预算缺省裁定为 2：预算扫描（32/4/2）显示预算越大、串行链图单帧越慢（大 conv 被切成 M=4~8 碎块、gemm 微核效率下降；无块内核节点完成令牌任务随预算增多）。预算 2 下 real 档稳定 ≥2.4×；latency 两次正式跑仍 1.049~1.072（FAIL）。MYLIB_V3_BUDGET 仅保留诊断。
- 零拷贝裁定：整节点前向的单输入节点借用帧内槽 Tensor（不深拷贝），多输入仍构造 vector<Tensor> 调 forward_multi。安全性依据：plan 内存计划的别名复用要求 occupied_until < first_step，且执行遵守依赖边 ⇒ 本节点完成前该槽不会被改写；三测（parity 7 档 diff=0、stress ratio 0.67~0.72、delivery 语义）复核通过。
- T4 门「V3 单帧延迟不劣于 V1」未达成：两次正式 bench 的 latency e2e_p50 比 manual 1.049/1.059、onnx 1.063/1.072（约慢 5~7%）。按指示不改阈值、不删断言、不把未达标写成完成，交父会话裁定修复轮。
- 既有 [BENCH-VERDICT] 的 2.5× 在 frames=30/rounds=1 口径下 FAIL（2.018/2.446），属既有 V2 断言读数，与本轮改动无关（V3 段在 V1/V2 之后跑）；阈值未动。
- 环境裁定：本子会话 pwsh 为 workspace-write 沙箱，写 %TEMP% 被拒 ⇒ 所有测试用 TEMP/TMP 重定向到 t4_v3_logs/tmp；未重定向的写盘类失败是沙箱产物。ctest 因 build/Testing/Temporary 写权限拒绝（EXIT=8），改用直接运行 ctest 注册的 exe 等价取证。
- 未触碰 rhi/、ai_network 等共享面；thread_pool.* 零 diff；v1/v2 零改动；既有 bench 断言行未改。

## 验证方式与结果
构建（父会话代建，5 target 成功，仅既有 rhi C4240/parser C4244 警告）：executor 库 + test_executor_parity/stress/delivery_stats + bench_inference_v1v2（exe 10:47~10:49 刷新，bench 3,657,216B）。三测 PASS：parity 7 档 diff=0、TOTAL elems=762048 + repeat 27216 diff=0、blocks=320/320、inline_waits=0、delivered=4；stress ratio=0.721/0.670（≤1.20）、diff=0、repeat_diff=0、blocks 384/384；delivery ordered 14/14、latest seq2/dropped1、V3R1008、inline_waits 0→1、V3R1006。定向回归 11 exe/64 用例全绿（含 t9 15/15、memcmp_fail=0 elems=204800；test_plan_repro cross-proc 17f387ea6a97dfd0；@96/@160/@640 memcmp=0）。bench 正式两次（office@160，frames30/rounds1/latency_frames200）：plan nodes=37 hash=37f6f18d44b7ba4d bitmap=1d023c569bc19417 budget=2；real manual/onnx 吞吐比 2.641/2.698 与 2.478/2.654 → PASS；latency e2e_p50 比 1.049/1.063 与 1.059/1.072 → FAIL（吞吐 0.935/0.908、0.924/0.901）。预算扫描 32/4/2 均落盘。锚点 9 页 SCALE=400 OK=400 MISMATCH=0 NOTFOUND=0 PASS。git status 50 行。未触碰 rhi/ai_network/thread_pool/v1/v2。

## 未完成项
- T4 门「V3 单帧延迟不劣于 V1」未达成：正式两次 1.049/1.063 与 1.059/1.072，如实 FAIL，待父会话裁定修复轮。
- bench 三臂退出码 2：既有 [BENCH-VERDICT] 2.5× 在 frames=30/rounds=1 口径下 FAIL（2.018/2.446），既有 V2 断言问题，阈值未动。
- 单帧差距未逐项 profile（初步归因：37 节点池任务往返 + conv prep/gemm 两阶段派发 + 多输入节点 Tensor 拷贝，约 10~12ms/帧）。

## 遗留风险
- 【中·性能门禁】T4 单帧延迟门未达成：V3 latency e2e_p50 比 V1 慢 5~7%（两次正式跑一致），归因未逐项 profile；bench 退出码 2（含既有 V2 2.5× FAIL 与 V3 latency FAIL）。
- 【中·测量口径】V3 latency 受 ±5% 噪声影响（b2 首跑 0.918 曾 PASS、复跑 1.049 FAIL）；正式两次取 1.049/1.059，结论按 FAIL 记录。
- 【中·既有门禁】[BENCH-VERDICT] 2.5× 在 frames=30/rounds=1 口径下为 2.018~2.446，FAIL；属既有 V2 断言在该口径的读数，非本轮改动，但会令 bench EXIT=2。
- 【低·内存】640 输入下 conv 块内核每帧 im2col 列缓冲可达数百 MB（3 帧在途）；本轮证据用 --input-hw 160。
- 【低·环境】ctest 日志写 build/Testing/Temporary 被沙箱拒；质量轮/收口若用 ctest，需父会话全权环境。

## 下一步建议
父会话裁定 T4 是否以「real 档 PASS、latency 档 FAIL（单帧慢 5~7%）」收口或开修复轮。若开修复轮，优先方向：①降低每节点池任务往返（不违反 C18 的前提下减少 conv prep/gemm 两阶段派发）；②多输入节点（concat/detect_head）避免 vector<Tensor> 深拷贝（需共享视图或按端口借用）；③在编译期位图规则中按算子输出通道下限约束块数（而不是靠 bench 预算）。不得改既有断言/阈值。

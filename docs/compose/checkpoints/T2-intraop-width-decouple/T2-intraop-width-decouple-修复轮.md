# T2-intraop-width-decouple-修复轮

生成时间：2026-11-08T12:18:48.731Z

## 本轮目标
只修 T2 质量轮指出的 4 条实现缺陷（P1-1 g_inflight_blocks 负向漂移、P1-2 C6 指示器结构性恒 0、P2-1 跨档污染、P2-4 手册/注释锚点与陈旧数字）；严格不动闸门设计（不删 intraop_scheduler.cpp:735 的 budget /= inflight_div）、不动公平性策略、不放宽任何断言阈值（C2）、不碰 T3/T4/T5/T7。

## 变更文件
- src/AI/neural_network/core/intraop_scheduler.cpp:936-944 — P1-1 修复主体：回收量由无条件 sub(dispatched) 改为 keep=min(pending,dispatched) + surplus=pending−keep；sub(surplus) 在派发前(:940)、sub(keep) 在派发后(:944)，净回收 ≡ pending。把原 :876-878 的 pending>dispatched 收缩逻辑并入同一处（不再两处各算一遍）
- src/AI/neural_network/core/intraop_scheduler.cpp:302-342 — P1-1 第二道防线：sub_inflight_blocks 改 CAS 循环，next=cur−n 钳位到 max(0,...)（绝不产生负值）；debug(非 NDEBUG) 对真失衡 assert 暴露，Release 只剩钳位
- src/AI/neural_network/core/intraop_scheduler.cpp:898-935 — 更新 run_intraop_decided 前的记账注释：明确 'pending==0 且 dispatched>0'（nominal_width_context 的 env_off/pool_uninit 回退）这类路径绝不回收 dispatched，并指明这正是 P1-1 根因
- src/AI/neural_network/core/intraop_scheduler.cpp:22 — 新增 #include <cassert>（下溢断言用）
- include/AI/neural_network/core/intraop_scheduler.h:257-266 — peak_inflight_blocks 的文档口径由 '<= pool_threads()' 改为 '<= cap(= 池线程数−1)'，并明确警告用 32 作分母会结构性恒 0（P1-2 同源）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1289 — P2-1：run_intraop_tier 开头新增 core::reset_intraop_sched_stats()，并写清选「复位」而非「改标签」的三条理由（含 reset 会清三滑窗但对后续档无功能损害）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1441-1460 — P1-2：打印 cap_inflight=pool_threads−1；oversubscribed 判据改 peak > cap_inflight；旧判据保留为 oversubscribed_vs_threads（对照/恒0）；新增 selftest_new_at_cap_plus1 / selftest_old_at_cap_plus1 用同一条表达式代入 cap+1 形态做自证
- tests/ai/neural_network/bench_inference_v1v2.cpp:1461-1493 — P1-2 非结构性证据：peak_concurrent_frames（两臂各轮取 max）、demand_frames_x_blocks=帧并发峰值×块数峰值、demand_vs_pool 比值；明确不参与判定（C2 不动）
- examples/yolov8_demo/run_yolov8.cpp:959-978 — P2-4③：函数头注释由「intraop_sched_stats 没有 load_effective 聚合字段 / 复算一份快照」改为「T2 起有该字段、照实打印」，并注明与 :1052-1054 实际打印一致；锚点 intraop_scheduler.h:233-265 → :244-294
- examples/yolov8_demo/run_yolov8.cpp:1014 — 锚点 intraop_reject_name 由 :369-382 校正为 :515-529
- examples/yolov8_demo/run_yolov8.cpp:1031-1044 — 锚点 kWindowSize 由 :43 校正为 :44、load push 由 :299 校正为 :429、结构体字段由 :271-277 校正为 :272-278
- examples/yolov8_demo/run_yolov8.cpp:1057-1077 — 与 P1-2 同步：demo 侧超订指示器分母由 pool_threads 改为 cap(池线程数−1)，并补一条非结构性证据「帧级并发峰值×块数峰值」
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md:228-234 — P2-4②：把 fetch_add 时标为「T2 之前的形态，现已不存在」并给出当前累加点（reserve_inflight_blocks :281-300、调用点 ⑦ :813-854、run 侧只回收不累加 :936-944）
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md:250-266 — §5.2.1② 表格按修复后改写（含 P1-1 的 keep/surplus 语义与下溢保护行），并新增 P1-1 根因说明块
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md:344 — P2-4④ 数字统一：原「0/1/3/7」改为实测 0.00/1.00/0.00(n=0)/0.00(n=0)，并写明旧值系 P2-1 跨档污染产物已作废
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md:410-424 — 6.1 节「连跑多次已绿」改口为「仍偶发」；末注改为「已被质量轮 14 连跑 3 次红(≈21%)证伪」，登记待 T6 复核
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md:528-549 — 新增 §6.6（P1-1 实跑前后对照表 + 正常路径不回归证据 + 危害链）与 §6.7（P1-2/P2-1 缺陷与改法表 + P2-1 选复位的理由）
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md:328-331 — P2-4①④：§9 锚点整行重写（reserve :281-300、⑦ :813-854、cap :839、⓪ :636-640、早退回收 :884、P1-1 回收点 :936-944、下溢保护 :302-342）；peak_inflight 判据改 ≤cap_inflight；分档数字与 load_effective_peak 按 P2-1 后实测更新并标注旧值作废
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md:381-420 — 新增 §7.4.4：4 条缺陷对照表（编号/处理/位置）、P1-1 实跑对照、P1-2 自检证据、P2-4 四处清单

## 关键决策
- P1-1 回收量：质量轮给的是 keep=min(pending,dispatched) 并只 sub(keep)。实测推演发现只写 sub(keep) 会漏掉另一半——pending>dispatched 的 surplus 会在计数器里永久泄漏（current_load() 被永久抬高、budget 被永久压低，与 t_reserved_blocks 要防的症状完全相同，且原有 :876-878 逻辑本就负责退回它）。故合并为一次算清：keep=min(pending,dispatched)、surplus=pending−keep，sub(surplus) 派发前、sub(keep) 派发后，净回收 ≡ pending，两种偏差在同一处闭合，符合质量轮「把两处逻辑合并到同一处」的要求
- P1-1 下溢保护：选择「CAS 钳位到 0 + debug assert」而不是改无符号类型。理由：改无符号会把下溢变成巨大正数，硬门会永久拒绝一切并行（更坏的静默错误）；有符号 + 显式断言才是可诊断形态。Release 剩钳位（宁可少记，不可变成负值），debug 期 assert 让失衡响亮暴露
- P1-2 判据：新判据 peak > cap_inflight(pool_threads−1)，与决策器硬门 cap 逐字同源；同时保留旧判据 oversubscribed_vs_threads 作对照，使「新旧分母差 1」这个修复点无需翻代码即可自证
- P1-2 验收方式：不满足于「读代码证明会触发」，而是把判据抽成 lambda 并用**同一条表达式**在「刚好溢出 1 块」(peak=cap+1=pool_threads) 这个唯一被旧判据漏掉的形态上代入，打印 selftest_new_at_cap_plus1=1 / selftest_old_at_cap_plus1=0 —— 这是运行期可复现的非结构性证据，且若有人把分母改回 pool_threads 会立刻退化为 0
- P1-2 补非结构性证据：并列打印 peak_concurrent_frames（实测帧并发峰值）+ demand_frames_x_blocks（帧并发峰值×块数峰值，即无闸门时的乘性需求）+ demand_vs_pool 比值。判据本身只证明闸门接线正确，这三列才回答真实负载需求有多大、被硬门吸收了多少。明确标注不参与判定（C2 不动）
- P2-1 选择「复位」而非「改标签」：bench_inference_v1v2.cpp:1289 调 core::reset_intraop_sched_stats()。理由：① 累计值连 speedup_mean[kind]/unit_cost_ns[kind] 都被污染，判读价值近零，改标签只是把坏数据标注得更诚实；② reset 只清三个性能滑窗+统计计数，而 intraop 是 tiers 循环语义上的最后一档、两臂均已跑完，不损害后续档；即便用户把 intraop 放中间，代价也只是后续档重新冷启动学习（探针 1 次/算子+滑窗重填，由预热帧吸收），不会功能错误；③ 不改任何断言阈值
- P2-1 调用时机：必须在 run_intraop_tier 开头、任何引擎构造/帧提交之前（reset 会清 g_inflight_blocks 与本线程 t_reserved_blocks，此时上一档已排干）
- P2-4④ 数字统一：两处原写「0/1/3/7」与「0/1/2/8」，实跑证明**两处都不对**。以实跑为准统一为 0.00 / 1.00 / 0.00(n=0) / 0.00(n=0)。关键判断：intraop 成对档两臂都在途 1（--tiers intraop），2/3+ 档在本档**结构性无样本**，因此那两列必须是 0.00；修复前出现的 2档3.00 / 3+档7.00~8.00 是 P2-1 跨档污染的产物（混入了 real 档的在途 3 决策）。要观测多帧档必须跑 --tiers real 或 demo
- P2-4③ 锚点：不动代码语义，只校正注释。intraop_scheduler.h:233-265 → 实际结构体在 :244-294；load_effective 聚合字段实际在 :272-278（非质量轮估的 :254-283）
- demo 侧同步：run_yolov8.cpp 的超订指示器也有与 P1-2 完全相同的 pool_threads 分母缺陷，属「动了库层与手册后其余过时段落一并更新」范围（C4），故同步改为 cap 判据并补非结构性证据行
- 未做而与「不删除法」一致：确认 intraop_scheduler.cpp:735 的 budget /= inflight_div 原样保留（只在累积 T2 diff 中显示为 + 行，本轮零改动）；未改闸门公平性策略；未碰 T3/T4/T5/T7

## 验证方式与结果
编译（全部只用既有 build 目录，C7 未触发任何权限/完整性拒绝）：cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target bench_inference_v1v2 / test_intraop_scheduler / run_yolov8 全部成功 → build\tests\Release\neural_network\bench_inference_v1v2.exe、test_intraop_scheduler.exe、build\bin\Release\yolov8_demo\run_yolov8.exe。零 error；告警仅既有 C4244(onnx_proto.h:169,178) 与 C4240(compute_shader.h:1656,1747)，均与本轮改动无关。

【P1-1 实跑前后对比】命令：MYLIB_INTRAOP=0 + --graphs synthetic --tiers intraop --frames 30 --latency-frames 30 --rounds 1 --warmup 12 --round-warmup 6 --input-hw 320
· 修复前：[BENCH-INTRAOP-SCHED] ... load_mean=0.00 load_instant=-24304 load_samples=992；[BENCH-INTRAOP-FLIGHT] peak_inflight_blocks=0 pool_threads=32
· 修复后：[BENCH-INTRAOP-SCHED] ... load_mean=1.00 load_instant=0 load_samples=576；[BENCH-INTRAOP-FLIGHT] peak_inflight_blocks=0 pool_threads=32 cap_inflight=31 oversubscribed=0
⇒ load_instant 由 -24304（质量轮记录为 -10192，同缺陷不同帧数）变为 0 ✅ 验收达标。

【P1-1 正常路径不回归】不设 MYLIB_INTRAOP=0，--graphs office --tiers intraop --input-hw 320 与 @640 各一次：[BENCH-INTRAOP-FLIGHT] peak_inflight_blocks=30 pool_threads=32 cap_inflight=31 oversubscribed=0 ⇒ 与修复前（30~31）一致，正常模式行为未变 ✅

【P1-2 指示器真能报警的证据】[BENCH-INTRAOP-FLIGHT] 新增两列自检，用同一条判据表达式代入「刚好溢出 1 块」形态（peak=cap+1=pool_threads=32）：
  selftest_new_at_cap_plus1=1（新判据 peak>cap_inflight 报警）、selftest_old_at_cap_plus1=0（旧判据 peak>pool_threads 漏报）
正常运行：peak_inflight_blocks=30/31 ≤ cap_inflight=31 ⇒ oversubscribed=0，数值自洽 ✅
（另用 --max-inflight 8 加重在途复跑，仍 oversubscribed=0、peak=30，自检两列不变）

【P2-1 跨档污染验证】修复前同命令 --graphs synthetic --tiers real,zero,latency,intraop 得 load_peak_inflight2=16.00（本档物理上只在途 1，不可能有该档样本）；修复后同命令得 inflight1=1.00(n=576) / inflight2=0.00(n=0) / inflight3plus=0.00(n=0) ⇒ FLIGHT 行不再包含其它图/档的决策 ✅

【单元测试（Release 实跑）】test_intraop_scheduler 9/9 PASSED；test_parallel_inference 9/9；test_intra_op_parallel 5/5。

【约束核查】
· 未删除法：Select-String "budget /= inflight_div" → intraop_scheduler.cpp:735 命中，本轮零改动 ✅
· C1：git diff --name-only -- src/AI/neural_network/inference/inference_engine.cpp src/AI/neural_network/inference/async_inference_engine.cpp 为空；test_parallel_inference.t9_v1_v2_outputs_memcmp_identical 绿 ✅
· C2：git diff -U0 -- tests/.../bench_inference_v1v2.cpp | Select-String "tp_ratio >= 2.5|>= 2.5|lat_ratio <= 1.0" 为空（:1825 的 tp_ratio >= 2.5 与 :1831 的 lat_ratio <= 1.0 原样）✅
· C3：diff 无新增 pool.init( 调用（唯一命中是一行注释文本）；CMakeLists.txt / vcpkg.json 零改动 ✅
· C7：仅用既有 build 目录，无任何权限/完整性拒绝 ✅

【git diff --name-only】与基线完全一致（10 个文件，无新增/删除）：docs/compose/plans/2026-10-27-t9-handoff-prompt.md（基线既有 M，未碰）、docs/开发手册/ai/neural_network/core/intraop_scheduler.md、docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md、examples/yolov8_demo/run_yolov8.cpp、include/AI/neural_network/core/intraop_scheduler.h、include/AI/neural_network/inference/parallel_inference_engine.h、src/AI/neural_network/core/intraop_scheduler.cpp、src/AI/neural_network/inference/parallel_inference_engine.cpp、tests/ai/neural_network/bench_inference_v1v2.cpp、tests/ai/neural_network/test_intraop_scheduler.cpp

## 未完成项
- §7 偏差台账的两条待父会话落纸（我按指示只记不修）：① 需补记「CAS 硬门」偏差——实现者首版按方案字面 fetch_add 导致 peak=37>32，改为 CAS 预留后 31，属必要且合理的偏离；② 删除除法后 reject=load_saturated 会有语义错位（把「额度被别人占了」记成「负载把预算到 1」）
- 待父会话落纸的既有结论：d.inflight_frames 必须保留（note_locked:414 的按在途分档依赖它），即使将来删掉 inflight_div
- 待父会话落纸：M-2 的「CPU 不持续 95%+」半条判据无任何数据 ⇒ 应标「未测/待 T6」
- 待父会话落纸的两个 flaky 用例：test_intraop_scheduler.three_ops_bit_exact_through_decision_path（质量轮 14 连跑 3 次红 ≈21%，本轮单跑 9/9 不构成稳定性证据）、test_parallel_inference.t4_async_parallel_keeps_v2_concurrent（质量轮 4 连跑未复现）——均标「待 T6 复核」。前者已写进 intraop_scheduler.md §6.1 末注，后者尚未在任何手册落纸
- 手册 §6.1 的「连跑多次已绿」已按指示改口（已改），但 parallel_inference_engine.md 侧若还有同类「连跑已绿」表述我未逐一排查（本轮只处理了质量轮点名的 intraop_scheduler.md 那处）

## 遗留风险
- P2-1 的 reset 使 intraop 档的 unit_cost/overhead/speedup 三滑窗从本档零点开始重建，故本档前若干帧处于冷启动学习期（探针 1 次/算子 + 加速比滑窗重填）。对本档「两臂交替比值」影响有限（两臂同等对待、且经 warmup 12 + round_warmup 6），但**本档绝对读数**不能与修复前（含跨档继承样本）直接比较
- P2-1 之后 load_peak_by_inflight 的 2/3+ 档在 intraop 档恒为 n=0，使「负载是否随在途帧数上升」这条判据在 bench 的 intraop 档**失去证据力**。要看该证据必须跑 --tiers real（在途 3）或读 demo 输出；已写进两份手册的判读纪律，但 T6 若只跑 intraop 档会看不到这条证据
- P1-2 的 selftest 是「同一表达式代入构造值」的自证，证明的是判据接线正确（分母为 cap），**不证明**运行期真的出现过超订。真实超订只能由 peak_inflight_blocks 实测值 > cap 直接体现，而当前 CAS 硬门使其结构性不可能发生 ⇒ 该指示器现在是「证明结构性保证成立」而非「检测故障」
- demand_vs_pool 用「帧并发峰值 × 块数峰值」两个独立极值之积，是**上界式**的粗估（两者未必同时刻达到峰值）。本轮实测 0.97x / 1.00x / 0.22x 都在 1 附近，随 T3 让 inter-op 真投池后该乘积会显著上升，届时需重新定义该列口径（已在手册注明 T3 后倍率变为 帧数×批内节点数×块数）
- 本轮实测均在机器不空闲状态下取得（用户已告知），性能数字（如 office intraop p50 比值 1.013）只作旁证；P1-1/P1-2/P2-1 的验收均为功能性判据（load_instant 是否为 0、指示器能否报警、跨档是否污染），不依赖性能
- test_intraop_scheduler 本轮单跑 9/9，但该用例已被质量轮证明是 14 连跑 3 次红（≈21%）的既有 flaky，单次绿不构成稳定性证据 —— 已登记待 T6 复核
- sub_inflight_blocks 的 debug assert 在 Release(NDEBUG) 下不生效，只剩钳位。若将来出现真实记账失衡，Release 构建会静默少记（观察面偏乐观）而非崩溃 —— 这是有意取舍（避免把观测缺陷升级为可用性缺陷），但意味着生产构建不会主动报告该类失衡

## 下一步建议
（未填写）

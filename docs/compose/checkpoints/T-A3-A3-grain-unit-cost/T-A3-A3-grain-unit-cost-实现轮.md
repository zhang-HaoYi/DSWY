# T-A3-A3-grain-unit-cost-实现轮

生成时间：2026-11-10T12:30:48.302Z

## 本轮目标
只读定位并定量判定「grain 拒绝占比 53.8%（252/468）」的真实成因：unit_cost 是否真的学低、overhead=258µs 是否导致大面积误杀，并据此决定是否最小修复。硬约束：不调标定常数、不做全量构建、不改 V1 路径、不采计时数字。

## 变更文件
- 本轮零代码改动：未改 intraop_scheduler.cpp / conv2d_operator.cpp / intraop_parallel.cpp / 任何测试或 bench（git diff --name-only 仍为基线 15 个文件，无增删）
- 仅产出诊断结论，落盘于 docs/compose/checkpoints/ 下本任务文件夹

## 关键决策
- **推翻用户初步分析的因果链**：0.0264 ns/MAC 不是「物理不可能」。本机走 AVX-512 分派（运行期日志『CPU GEMM实现: AVX-512』+ 本机 ISA 探针 Avx512F/BW/VL 全 True），AVX-512 fp32 FMA 峰值 = 16 MAC/FMA × 2 FMA/cycle = 32 MAC/cycle；2.5~3.5GHz ⇒ 80~112 GMAC/s。38 GMAC/s ≙ 峰值 34~47%，对 8×16 微核 + im2col 读带宽受限形态完全可达。:56 注释的『AVX2 实测 0.2~0.6ns/MAC』是 AVX2 时代数字（AVX2 峰值 16 MAC/cycle ⇒ 5 GMAC/s，即注释值 ≙ AVX2 峰值 10%），对本机已过时。
- **决定性反证**：speedup_mean[conv2d]=2.252 证明 unit_cost[conv2d] 不可能低 10~20×。加速比 = work_units×unit_cost / total_ns（:991-993），total_ns 是真实墙钟；若 unit_cost 低 19×，speedup 会落到 ≈0.1，远低于 kMinSpeedup=1.25，闸门 ⑤b 立刻焊死，绝不可能读出 2.252 ⇒ conv2d 的 unit_cost 自洽可信。
- **grain=252 与 conv2d 无关**：按 decisions=1404/78 帧 = 18 次/帧 ≈ 7 顶层 conv + 4 concat + 3 sppf pooling + 少量其它，而 c2f/sppf 内部 conv 未找到 intraop_subtask_scope（不单独进决策器）。4 个 concat 每帧各 1 次决策 ⇒ 78 帧上界 312 次，grain=252 落在该区间内 ⇒ grain 的绝大部分只能是 concat。
- **算术证明 concat 的 grain 与 unit_cost 取值无关（不变式）**：grain_blocks≥2 需 serial_ns ≥ 300000 ns。本图最大 concat = stage-20 的 192ch@80×80 = 1228800 元素（次之 384ch@40×40=614400、192ch@40×40=307200、384ch@20×20=153600）。要求 unit_cost ≥ 300000/1228800 = 0.2442 ns/元素，而 :58 注释与手册给 concat 的实测区间是 0.1~0.2 ns/元素 —— **上限 0.2 < 0.2442** ⇒ 即使把 unit_cost[concat] 修正到文档上界，最大 concat 仍判 grain。改 unit_cost 不可能降低 concat 的 grain 占比。
- **结论：grain 高是正确行为，不改**。串行 30~250µs 的 concat 切不出 2 个 150µs 块；强行并行要拿 1.8×overhead(258µs)=465µs 的闸门去换 ≤125µs 的节省，净亏。kMinBlockWorkNs=150000（:51-53：≫ 空闲池 8~20µs 的 5~10 倍）在此形态下是对的。不调 kMinBlockWorkNs / kMinSpeedup / kSafetyFactor。
- **另发现两条真实缺陷，但都不属「grain 过多」，本轮按纪律不改**：(1) unit_samples≡rejected_calls≡468 严格相等 ⇒ unit_cost 滑窗**只由被拒节点喂养**（feed_work_sample 的唯一生产调用点是 intraop_serial_timer 析构 :623，而该 timer 只在 blocks<2 的拒绝分支构造），形成「只有小节点能被学习」的结构性选择偏置；方向偏保守（小节点 ns/单位更高 ⇒ 高估大节点 serial），对 grain 只会减少不会增加。(2) overhead 量测区间含排队等待：total_ns 覆盖 run_intraop_blocks（提交 blocks-1 个池任务后阻塞在 tokens[i].get()），而 block_ns 只取单块执行时长，故 overhead = total − block_ns = 派发 + **池排队等待** + 收割。peak_blocks=31 / peak_width_budget=31 说明池顶到 cap，258µs（vs 空闲 8~20µs）由排队主导。它污染的是闸门 ⑥（not_worthwhile=215），不是 grain。

## 验证方式与结果
【定向编译】cmake --build build --config Release --target test_intraop_scheduler test_parallel_inference ⇒ 两目标均成功，零 error（告警仅既有 C4244 onnx_proto.h / C4240 compute_shader.h，与本轮无关）；未全量构建、未 --clean-first、未新建/更换 build 目录、未触发任何权限或完整性拒绝。
【二进制新于源】test_intraop_scheduler.exe 2026-11-10 20:08:48；test_parallel_inference.exe 2026-11-10 20:10:24。相关源最大 mtime：conv2d_operator.cpp 17:19:28、test_parallel_inference.cpp 17:16:32、intraop_scheduler.cpp 15:02:41、intraop_parallel.cpp 2026-11-02 22:43:24 ⇒ 两 exe 均新于全部相关源。
【test_parallel_inference】14/14 PASSED，exit=0（含 t9_v1_v2_outputs_memcmp_identical、t11~t14）。日志佐证：T13 continuation_nodes 增量=6 blocks=108 fallbacks=0 no_quota=0 peak_granted=24、位级对拍 memcmp_fail=0 elems=27216；T14 quota_released=62 quota_leaked_on_destroy=0、换配置 no_quota 增量=0 peak_granted=31。
【test_intraop_scheduler】**8/9，非全绿，但失败项先于本轮改动即存在**：three_ops_bit_exact_through_decision_path 断言 ops.parallel_calls>0 / ops.peak_blocks>=2 在 pooling 段得 0（test_intraop_scheduler.cpp:770-771）。本轮零代码改动，且首跑基线（改动前）即同点失败；3 连跑结果 9/9 绿 / 8/9 红 / 8/9 红 ⇒ 属 intraop_scheduler.md §6.1 已登记的既有 flaky（质量轮记录 14 连跑 3 次红 ≈21%），非本轮引入，也未回退。
【C1】git diff --name-only -- inference_engine.cpp async_inference_engine.cpp ⇒ 空（零 diff）。V1 零开销面复核：inference_engine.cpp:517 的 intraop_subtask_scope 只在 predict 内生效，V1 worker 从不注入帧上下文 ⇒ frame_context_inflight()==0 ⇒ :727 的 inflight_div 恒 1。
【C2】bench_inference_v1v2.cpp:1825 的 tp_ratio >= 2.5 与 :1831 的 lat_ratio <= 1.0 逐字未动（本轮未编辑该文件）。
【C6】cap = threads−1 未动（:852）。
【git diff 规模】--name-only 仍为 15 行（基线 15 文件，无新增/删除）。

## 未完成项
- overhead 量测区间含排队等待的缺陷**未修**：修它必须改动 run_intraop_decided 的计时口径，会实质改变 not_worthwhile 分布，进而可能移动 bench 的 tp_ratio/lat_ratio；本轮机器不空闲且禁止采计时数字 ⇒ 无法验证 C2 两臂，故不在本轮动手。建议单独开单并配 idle 机复验。
- unit_cost 滑窗只由被拒节点喂养（unit_samples≡rejected_calls）的选择偏置**未修**：需重新定义单线程成本样本来源，属口径变更，需方案裁定 + 标定。
- 未取得 per-kind 的 unit_cost_ns[] 实测值：用户给的日志片段只有 speedup_mean[0]，没有 unit_cost_ns[0..2]。故『unit_cost[concat] 究竟多少』只能由 last_serial_ns/last_work_units 反推（=0.0264），无法直接读该字段，已如实标注为推断而非实测。
- 未验证 last_work_units=1638400 对应真实图里哪个算子：1638400=256×6400(80×80) 是唯一干净分解，指向「256 通道 @80×80 的 concat」，但按 config 推算本图 4 个 concat 元素数为 614400/1228800/307200/153600，均不等 ⇒ 该值更可能来自 ONNX 融合后的差异图。此项存疑，不影响主结论。

## 遗留风险
- 主结论依赖「18 次决策/帧 ≈ 7 顶层 conv + 4 concat + 3 sppf pooling」的算子计数推断。c2f/sppf 内我没找到 intraop_subtask_scope，故它们继承线程局部 hint=32 理应进决策器；若真进了，decisions/帧 应远大于 18，观测值反证没进。该反证是间接的，没能直接打印 per-kind 决策计数钉死。
- test_intraop_scheduler 的既有 flaky（three_ops_bit_exact_through_decision_path，本轮实测 3 连跑仅 1 次通过）会持续污染后续轮次验收信号；若被当成本轮回归会误判。其失败机理未查（pooling 段 parallel_calls=0 而 conv2d 段正常）。
- 本轮**零代码改动**。若上游预期 A3 必须产出补丁，存在「交付形态不符预期」风险；但任务书明确许可『若 grain 高是正确行为、不该改，如实说，不要硬改』，我据此选择零改动 + 完整定量论证。
- 未采任何计时/性能数字（遵守机器不空闲约束）；全部数字来自用户日志 + 代码推导 + 本机静态查询（AMD Ryzen 9 9955HX，16 核/32 逻辑核，MaxClockSpeed=2500MHz）。

## 下一步建议
1) **不要**改 kMinBlockWorkNs / kMinSpeedup / kSafetyFactor / kDefaultUnitCostNs —— 已用算术证明它们对降低 grain 无效。
2) 若确实想提升并行覆盖率，着力点是 **not_worthwhile（215，占 46%）而非 grain**：根因是 overhead 量测区间含池排队等待（258µs vs 空闲 8~20µs），闸门 ⑥ 因此要求 save > 465µs 才放行。建议单独开单：把 overhead 拆成「派发+收割」与「排队等待」两项分别采样，只把前者喂给闸门 ⑥（或按「本次 inflight 是否饱和」对 overhead 样本分档），并在 idle 机上复验 bench 的 tp_ratio ≥ 2.5 / lat_ratio ≤ 1.0 两臂。
3) 单独开单修 unit_cost 的选择偏置（unit_samples≡rejected_calls）：让并行成功路径也能贡献一条由「最慢块耗时 / 该块工作量」反推的单线程成本估计，并保留现有「不把并行争用污染值直接入窗」的约束（即用 block_ns 而非 total_ns 反推）。
4) 若要坐实「grain≈concat」，最小代价是在 demo 的 print_exit_observability 补一行 per-kind 的 decisions/reject 分布（intraop_sched_stats 现只有全局 reject_reason[]，无按 kind 分档）。不改决策语义，但需要用户的 demo 才能采到数据。
5) 接手人请先看本检查点再决定要不要动手，避免重复本轮已排除的三条错误假设（unit_cost 口径错 / 采样点污染 / 常数过时）。

# T4-conv-col-align-fix-修复轮

生成时间：2026-11-22T04:39:48.994Z
> 会话：s-3f5c030cf8

## 本轮目标
只修质量轮指出的 5 条待修项，不做顺手优化：① 为 tail≠0 尾部路径补常驻位级用例并证明真并行；② 改 intraop_scheduler.h:98 的 conv2d 口径注释；③ 改 conv2d_operator.md:348 的易误读表述；④ 按最小化方案收敛 continuation 链路的 3 字段 × 4 处透传（行为逐位不变）；⑤ 在本轮检查点更正实现轮两处不实记录。第 3 条与第 6 条（inline_intraop 缺省值、executor.h ULP 描述）按用户明示不属于本轮，未触碰。

## 变更文件
- tests/ai/neural_network/test_intra_op_parallel.cpp（纯追加 16 行，0 删除）：在 conv2d 形状表末尾追加 3 个 tail≠0 形状 —— {3,8,6,1,0,26,1,tail=9：26→21（out_spatial=441）}、{3,8,3,1,1,5,1,tail=9 小图：5→5（out_spatial=25）}、{4,8,3,1,1,9,1,tail=1：9→9（out_spatial=81，单列尾单元）}，各带口径注释。既有 6 个形状、既有断言、既有汇总计数一字未改；未新增任何强制并行机制，沿用既有 feed_work_sample+reset_intraop_sched_stats 手法。对应待修项①。
- include/AI/neural_network/core/intraop_scheduler.h（1 行）：:98 注释 conv2d=行单元 N*Hout → conv2d=列单元 N·(ntiles+tail)；pooling/concat 两行原样保留。零代码逻辑、零结构体字段改动。对应待修项②。
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md（1 行）：:348 由「决策器与块体共用同一份（两处各算一次）」改为准确表述 —— 决策期在 forward()/begin_forward_async() 算一次供决策器算 total_units，块体只按 ctx 已有的 out_spatial 调一次 conv_col_layout 得列映射，ctx 不再透传那 3 个字段。对应待修项③，且与④的收敛结果一致。
- src/AI/neural_network/operators/conv2d_operator.cpp（④ 收敛）：删 ConvColBlockCtx 的 ntiles/nvec/units_per_sample 三字段；conv_col_block 开头改调 conv_col_layout(c.out_spatial,…) 现算 ups=ntiles+tail 并以 conv_col_unit_start(us0,ntiles,nvec) 新签名取列界；conv_col_unit_start 签名由 (const ConvColBlockCtx&,int) 改为 (int u,int ntiles,int nvec)。连带删掉 4 处透传赋值：forward() 的 ctx.ntiles/nvec/units_per_sample（3 行）、Conv2dAsyncForward 的 3 个成员、conv2d_make_block_ctx 的 c->ntiles/nvec/units_per_sample（3 行）、Conv2dAsyncBlockCtx 的 3 个成员与 conv2d_async_block_entry 的 c.ntiles/nvec/units_per_sample（3 行）。决策期仍算一次 layout（保留 units 及 total_units 口径），块体不再接收。对应待修项④。

## 关键决策
- ④ 收敛：**做**。判据是「行为完全不变」，实测满足 —— 收敛前后 test_intra_op_parallel 的归一化输出去 PID 后 SHA256 完全相同（D0F75D01A85C063032EAC97E88A62F9A8B0D4E24545F217D9C553B58065E0E59，收敛前 probe_run1/2 与收敛后 after_conv_before_newcases 三者一致）；逐行比对既有 6 个形状的 37 行日志 + pooling/concat/T4/T5 全部 Same。性能上无退化理由：conv_col_layout 是两次除法一次取模、全在编译期可内联的纯函数，且调用点在 conv_col_block 的块循环**之外**（每块调用一次，而非每单元/每列），相对块内 K*out_spatial 次 im2col+gemm 完全不可测。
- 「行为完全不变」的复核方式：先只做④收敛、不加新形状，重跑并用 SHA256 对比；确认与落实④之前的基线逐字相同后，才追加①的形状。两次独立证据（SHA 相同 + Compare-Object 无差异）都通过，故未走「停下来报告」的分支。
- ① 如何确保 tail≠0 形状真的走了块执行器并行路径：**没有引入任何新机制**，照抄该文件 conv2d 用例里既有的成熟手法 —— 每个形状进 hint 循环前先 reset_intraop_sched_stats() 再 feed_work_sample(conv2d, 1000, 100000)（单位成本 100ns/work-unit），把 grain 闸推开。实测三个新形状都拿到 blocks≥2：441 见 blocks∈{2,4,8,16}、25 见 {2,3}、81 见 {2,4,6}（依据见下条探针）。没有出现「被 grain/收益闸拒绝退化成单线程」的情况，因此**未动用 MYLIB_INTRAOP_TUNE**（不需要）。
- tail 区真的被执行到的取证：临时插桩（MYLIB_T4_PROBE 门控的 printf，采集后**已完全删除**，最终代码 grep T4PROBE/getenv/printf/fflush/cstdio/cstdlib 全零命中）实测 217 条块界日志。out_spatial=441（tail=9,nvec=432,ntiles=27,ups=36,units=36）在 blocks=16 下尾部四段分别落在块 12/13/14/15：j=[432,434) ncols=2、[434,436)、[436,438)、[438,441) ncols=3，均满足 j0>=nvec ⇒ 尾部单列单元路径被真实跑到；blocks=8/4 时也各有尾部段。out_spatial=25（tail=9,nvec=16,ntiles=1,ups=10,units=10）7 条尾部行、blocks=2/3；out_spatial=81（tail=1,nvec=80,ntiles=5,ups=6,units=6）1 条尾部行 j=[80,81) ncols=1，即实现轮遗留风险点名的「1 列块」形态。
- 对拍计数与并行计数的口径变化解释：对拍 36 → 54（+18 = 3 个新形状 × 6 个 hint 档），parallel_calls 20 → 32（+12 = 3 个新形状 × hint{2,4,8,16} 四档真并行；hint 0/1 走原单线程路径照常参与对拍）。peak_blocks 仍为 16 —— 因为 441 在 hint=16 时也达到 16，与既有 1024/2304/576 三个形状同高，全局峰值不变。
- ⑤ 记录更正（写入本检查点，**未改写历史检查点文件**）：(a) 实现轮把 test_executor_parity 的 `[TOTAL] elems=952560` 当定值记录，属不实 —— 本轮三跑实测 925344 / 979776 / 979776，质量轮三跑实测 979776 / 952560 / 979776，说明 elems 随 latest_i2 的 delivered 3↔4 抖动而非确定；交付门**只认 diff=0**，本轮三跑 diff 恒 0，elems 不是判据。(b) 实现轮写入的窗口质量数字（CPU 负载 avg 11.8% / min 3% / max 26%）在全部可用日志里零命中，**不可复核**，本轮不复用、不背书该组数字。

## 验证方式与结果
构建（全部串行、单条、带 --config Release、未用 ALL_BUILD/--clean-first/-D、未传 sandbox_permissions；每次动手前 Get-Process msbuild,cl,link,cmake 确认无并发）：test_intra_op_parallel / test_plan_repro / bench_inference_v1v2 / test_gpu_parity_ops / test_gpu_parity_fp16 / test_gpu_parity_fallback / test_op_parity_operators / test_op_parity_fusion / test_interpreter_vs_v1 / test_executor_parity / test_intraop_scheduler / test_parallel_inference，全部 success、无 LNK1104/LNK1181。①test_intra_op_parallel 连跑 3 次：每次 exit=0、5 用例全 PASSED，conv2d 汇总恒为「对拍 54 次，最大绝对差=0.000，非逐位一致的档数=0」，统计恒为 parallel_calls=32 fallback_calls=0 fallback_in_pool=0 peak_blocks=16；三次日志去 PID 后 SHA256 逐字相同 = 64ABF55B9BFFDFD57EE959157DE68BBF4E2222DC1B680F51C328A1D0463F432C。②收敛前后等价：收敛后（未加新形状时）SHA=D0F75D01…，与收敛前基线 SHA=D0F75D01… 完全相同；既有 37 行形状日志 Compare-Object 无差异；pooling 汇总46/统计27、concat 汇总36/统计20、T4 池内、T5 并发 六项全部 Same。③台账逐项：test_plan_repro plan_hash=dc1972e3b1876bbb（cross-proc parent/child1/child2 三者同值）4/4 PASS；bench office MYLIB_V3_BUDGET=4 → plan_hash=bb0067336ec62d80 bitmap=00d2fec441a14819 nodes=37（manual 与 onnx 两臂同值、EQ equal=1）；office 缺省 budget=2 → plan_hash=5952f002b21f1ab6 bitmap=1d023c569bc19417 nodes=37；test_gpu_parity_ops → 表行 PASS=43 FAIL=0 SKIP=1 N/A=1 回退档行=12（12 个键 activation/batch_norm/c2f/concat/conv_bn_silu/conv2d/dense/detect_head/max_pool2d/silu/sppf/upsample 全部 memcmp=0，24 条 FALLBACK 行无一非零），fp32 worst max_abs=8.345e-07 (dense@(4,256)) worst ulp@5e-2=92、conv2d@(1,3,160,160) 4.768e-07/ulp@5e-2=52、conv2d@(1,16,160,160) 4.768e-07/40、detect_head 2.98e-07/40；test_gpu_parity_fp16 → fp16_native_keys={conv2d,dense} 期望={conv2d,dense} PASS、两轨钉住 conv2d=DISTINCT dense=DISTINCT => PINNED_OK、ALL PASSED hard_failures=0；test_gpu_parity_fallback → ALL PASSED hard_failures=0；test_op_parity_operators → rows=14 cases=87 failed=0；test_op_parity_fusion → rows=9 cases=15 failed=0；test_interpreter_vs_v1 → @96 memcmp_fail=0 elems=27216、@160 elems=75600、@640 elems=1209600、[office] TOTAL memcmp_fail=0 elems=1312416、@160 双跑位级一致；test_executor_parity → 三跑均 [TOTAL] diff=0，elems 实测 925344/979776/979776（非定值）；test_intraop_scheduler → 9 tests ran / PASSED 9 exit=0；test_parallel_inference → 15 tests ran / PASSED 15 exit=0。④改动面自证：git status --porcelain 与 git diff --numstat 对 4 个文件为 docs/…/conv2d_operator.md(59+/10-)、include/…/intraop_scheduler.h(82+/3-)、src/…/conv2d_operator.cpp(503+/…)、tests/…/test_intra_op_parallel.cpp(16+/0-)，其中 test 文件 git diff 检出 `^-` 行数为 0（纯追加）。注：这 4 个文件相对 HEAD 的 diff 同时包含 T4 实现轮既有未提交改动，本轮新增仅上述 changes 所列。

## 未完成项
- 无。5 条待修项全部处理完毕（① ② ③ ④ 已修，⑤ 已在关键决策里更正）。
- 按用户明示不属于本轮、未触碰的两项：inline_intraop 的缺省值、include/AI/neural_network/v3/run/executor.h:90-95 的 ULP 描述 —— 均需另立裁定。

## 遗留风险
- 尾部余数区的块仍显著小于 tile 区块（441 在 blocks=16 时尾部四段各 2~3 列、81 的 blocks=6 时末块只有 1 列）。位级门已证等价，但「1 列块」的派发开销在小图上占比可能偏高 —— 本轮只补了覆盖、不改负载均衡（属顺手优化，明确禁止）。
- 新增的 25（units=10）与 81（units=6）两个极小形状在 feed_work_sample 造出的单位成本下 grain 闸给出 3 与 15 块，均被 total_units 封顶。这依赖测试钩子的注入值；若将来调整 feed_work_sample 的参数或决策器缺省常量，这两个形状可能退回单线程而被 grain 拒绝 —— 届时 parallel_calls 增量会说话，不会静默失效。
- 441/25/81 三个形状的 decision 仍走「探针 + 加速比闸门」：由于每个形状进 hint 循环前都 reset 滑窗并重喂样本，shape 间互不污染；但同一次运行内若时序抖动导致某档 speedup 均值低于 1.25，理论上可能少并行一档。本轮三次连跑 SHA 完全一致，未观测到该抖动。
- 本轮 test 文件只追加了形状数据，没有为 tail 区额外加「逐档打印」的常驻断言；证明「真并行」目前靠 parallel_calls 增量（+12，可复算）与一次性的探针取证。若质量轮要求常驻可复核，需另立轮次加只读计数输出。

## 下一步建议
建议质量轮复核：①复跑 test_intra_op_parallel 确认 54 次对拍/parallel_calls=32/三次 SHA 一致；②重点审 441 在 blocks=16 下尾部四段落点（块 12~15）与 81 的「1 列块」是否有派发开销隐患；③确认④收敛后 Conv2dAsyncBlockCtx 只剩 units，块体现算 layout 的语义等价性；④回归台账逐项比对；⑤裁定剩余两项（inline_intraop 缺省值、executor.h ULP 描述）另立轮次。

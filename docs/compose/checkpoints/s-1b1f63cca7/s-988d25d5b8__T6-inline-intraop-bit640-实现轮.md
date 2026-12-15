# T6-inline-intraop-bit640-实现轮

生成时间：2026-11-22T08:29:53.168Z
> 会话：s-988d25d5b8

## 本轮目标
给 inline_intraop 诊断档补 office@640 位级门：输入高度由 env T9_INLINE_INTRAOP_HW 参数化（缺省 160）、每臂打印决策器 stats delta（证明真走了算子内并行）；只改测试文件，不改生产代码/缺省/CMake。

## 变更文件
- tests/ai/neural_network/v3/test_op_parity_operators.cpp — 新增 #include core/intraop_scheduler.h；新增 inline_intraop_hw()（env T9_INLINE_INTRAOP_HW，缺省 160，非法值回退 160 并打印一行）、InlineIntraopStatsDelta + inline_intraop_stats_delta()（按字段相减，含 reject_reason_by_kind 矩阵）、print_inline_intraop_stats()（父要求的那一行 delta）与 print_inline_intraop_stats_by_kind()（按 conv2d/pooling/concat 拆 par_from_rej）；diagnostic 档内 make_input 改 {1,3,hw,hw}/seed=hw、case_name=office37@<hw>、每臂 Session 前/run_frame 后快照 get_intraop_sched_stats() 并在设了 HW env 时打印两行 stats。改动 +131/−2，全部位于 T9_MEASURE_INLINE_INTRAOP 早退之后。
- old/t6_bit640/ — 新增三档独立 cwd 与运行日志（hw160/hw320/hw640 的 run_hw*.log、repeats、run_default_no_env.log、run_hw160_measure_default.log、run_hw_badvalue.log）与 bit640_report.md 取证报告。

## 关键决策
- stats 只在设了 T9_INLINE_INTRAOP_HW 时打印，保证 measure 模式不设 HW 的 160 输出与改前逐字一致（已用 SHA256 证）
- 额外增加 [inline-intraop][stats-kind] 行做 conv2d/pooling/concat 归因，避免「并行全由 concat 搬运贡献」的误读；仍是纯诊断输出
- 把 640 复跑纳入证据（7 次），因为单次 parallel_calls 抖动大；判定按「两臂 bit_equal=YES 且 parallel_calls>0」

## 验证方式与结果
构建：cmake --build build --config Release --target test_op_parity_operators（MSBuild 18.7.8，成功，无 LNK 失败）。串行跑 build\tests\Release\neural_network\test_op_parity_operators.exe，三档各自 cwd=old/t6_bit640/hw<hw>，env T9_MEASURE_INLINE_INTRAOP=1 + T9_INLINE_INTRAOP_HW=<hw>：160 → 两臂 bit_equal=YES diff=0 max_abs=0 max_ulp=0 elems=75600 nodes_inlined=30，stats(true) decisions=63 parallel_calls=17 rejected=46 by_kind=56/3/4 top=grain:33；320 → 两臂 YES，elems=302400，parallel_calls=32 rejected=31 top=not_worthwhile:17；640（主判据）→ 两臂 bit_equal=YES diff=0 max_abs=0 max_ulp=0 elems=1209600 nodes_inlined=30 inline_waits=0，stats(true) decisions=63 parallel_calls=3 rejected=60 rejected_degraded=0 top=not_worthwhile:53，按种类 par_from_rej=conv2d:3/pooling:0/concat:0；三档 exit=0，均 rows=15 cases=89 failed=0，报告行 case_name=office37@<hw>。640 累计 7 次复跑 parallel_calls=24,1,30,38,3,8,46（全 >0），每次两臂 bit_equal=YES 且 diff/max_abs/max_ulp=0。C1：默认 env 全不设 stdout SHA256=6125CA62FA1138A3… == 改前 old/t4_fix_logs/fix_op_parity_ops.log（byte-identical 118 行）；T9_MEASURE_INLINE_INTRAOP=1 但不设 HW 的 160 stdout SHA256=E2D27F9585D7CB4F… == old/t6_ab2_logs/bit160/console.log（byte-identical 129 行）。非法值 T9_INLINE_INTRAOP_HW=abc → 打印回退行并跑 160，exit=0。判定：640 两臂位级 YES 且 parallel_calls>0（由 conv2d 贡献）⇒ 640 位级门通过（可作翻缺省决策输入，仍需用户裁定）。工作树：git status 123→125 行，新增行恰为 M 测试文件 + ?? old/t6_bit640/。

## 未完成项
- 多帧稳态版 640 位级门（单帧冷启动下 parallel_calls 抖 1~46，证据强度=至少 1 次 conv2d 并行，而非稳态计数）
- 块内核开/关 × 多 in-flight × 多随机种子的 640 位级矩阵
- 翻缺省本身（未改任何缺省；需 --assert 长跑/灰度，需用户裁定）
- 把 640 数字同步进 docs/开发手册/ai/neural_network/v3/parity.md（本轮未改文档）

## 遗留风险
- parallel_calls 对实测耗时窗与本机负载敏感：同一 exe/输入 640 单帧实测 1~46 次，bench 的 680~735/帧组是稳态口径，二者不可直接比
- 只做单帧、单随机种子（seed=hw）；未验多帧/多 in-flight/块内核矩阵
- 按种类拆分是由拒绝矩阵反推（decisions_by_kind − Σreject_reason_by_kind），依赖 rejected_degraded==0（本次全 0）；将来出现退化计数会低估并行数
- 该档仍不参与缺省 PASS/FAIL（verdict=记录（本轮位级）），翻缺省前还缺长跑/灰度
- 160/320 也有并行（160 par=17、320 par=32），说明「160 空过」不是每次成立——引用旧 bench 的 parallel_calls=0 时需标注图/档不同

## 下一步建议
父会话裁定是否把「640 两臂位级 YES + conv2d 并行 >0」作为翻缺省的前置门之一；若需要更硬的门，另立任务做多帧稳态（例如 5 帧连续 run_frame）版本，并同步 parity.md。

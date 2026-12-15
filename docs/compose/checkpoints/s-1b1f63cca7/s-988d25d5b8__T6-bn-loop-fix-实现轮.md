# T6-bn-loop-fix-实现轮

生成时间：2026-11-22T08:00:20.831Z
> 会话：s-988d25d5b8

## 本轮目标
修 BatchNormOperator::forward 推理归一化循环的 O(N·C²·H·W) 冗余扫描与每元素整数除模，并用 env 门控哈希探针证明位级不变、复测性能与 c2f 构成、跑回归与 plan_hash。

## 变更文件
- src/AI/neural_network/operators/batch_norm_operator.cpp — 归一化+仿射循环重写为「通道→样本→空间」连续遍历（每元素算式与顺序逐字不变，未预计算 scale/shift）；循环体隔离为文件级 static bn_normalize_affine_loop 并用 #pragma float_control(push/precise,on/pop) 包住函数定义（MSVC 该 pragma 只在文件作用域生效，函数体内/命名空间内均 C4177 被忽略，已实测）；新增 MYLIB_BN_HASH=1 门控的 FNV-1a64 输出哈希打印（未设时静态 false，零输出零遍历）。training_ 分支的均值/方差归约未改。
- old/t6_bn_logs/ — 新增日志目录：hash_before/{640,160}、hash_after/{640,160,160_det}、perf/{run1,run2,budget4,noenv160,c2f_640}、regression/<5 tests>、分析脚本 analyze_bn.py、结构修复脚本 fix_structure.py、REPORT.md。

## 关键决策
- 位级比对改用「排序多重集逐行比对」：同一改后二进制连跑两次行序差 307/2115，标注行序由多线程交错决定，逐行位置 diff 不可行；排序后两档均 0 差异。
- FMA 防护改为文件作用域包围函数定义（push/precise,on ... pop），因 MSVC float_control 在函数体内与命名空间内都报 C4177 并被忽略；循环体因此隔离为文件级 static 函数，保证训练态归约编译模式不变。
- 性能旧值取同参数最近的旧跑（t6_c2f_logs/c2f_640，含 c2f 探针开销）+ 干净参考（t5_stats_logs/r2、t5_logs/on_cpu_1），并注明口径差异。

## 验证方式与结果
位级：640/160 各 2115 条 [bn-hash] 行，改前 vs 改后排序多重集 0 差异（FNV-1a64 碰撞可忽略）。性能（office@640 latency 5 帧，无 hash env，typeperf 1s×60 样 mean 5.7~5.9%）：V3-manual frame_p50 2499.887/2257.860 旧 → 276.224（run1）/274.262（run2）ms；V3-ONNX 2471.082/2183.320 → 288.696/285.413；V1(v3cmp) 2388.543/2444.295 → 298.589/293.306；整跑墙钟 ~130s → 17.5/16.8s。c2f 构成（MYLIB_C2F_PROFILE=1, 640, 3 帧）：BN 每帧 1771.729→17.746ms（占 c2f 墙钟 91.77%→13.01%，单次 49.215→0.493ms，有效带宽 0.054→2.5966 GB/s），conv 占比 5.96%→56.96%。回归 5 个 target 全 exit 0：test_op_parity_operators（rows=14 cases=87 failed=0）、test_executor_parity、test_intra_op_parallel、test_op_parity_fusion（rows=9 cases=15 failed=0）、test_plan_repro（plan_hash=dc1972e3b1876bbb）。plan_hash 两档逐字不变：缺省 5952f002b21f1ab6 / bitmap 1d023c569bc19417（四跑一致），MYLIB_V3_BUDGET=4 bb0067336ec62d80 / 00d2fec441a14819。[BENCH-V3-PLAN-EQ] equal=1 四跑均成立；[BENCH-V3-INLINE] nodes_inlined=210 inline_waits=0。未设 env 时 [bn-hash] 行数 0（2115→0）。收尾 git status 122 行 = 开工 120 + M batch_norm_operator.cpp + ?? old/t6_bn_logs/，未回滚/暂存/清理用户改动。

## 未完成项
- 训练态 BN 位级基线（本轮到推理为止，未跑）
- 开发手册（docs/开发手册/ai/neural_network/operators/batch_norm_operator.md）同步本轮循环重写与 FMA 防护约束

## 遗留风险
- float_control 只在文件作用域生效：若将来把 bn_normalize_affine_loop 内联回成员函数，FMA 防护会静默失效（仅剩 C4177 告警）。
- 位级证明基于排序多重集（行序本身不确定），强度依赖每个前向都进哈希、2115 行覆盖 V1/V2/V3 全臂、FNV 无碰撞。
- 训练态未做位级比对（本轮范围仅推理路径；训练归约代码与编译作用域均未变）。
- 旧性能值来自带 MYLIB_C2F_PROFILE=1 的跑或更早 t5 跑，与新一轮存在口径/机器状态差异，故给区间与来源。

## 下一步建议
交质量轮独立验收：复核 hash 多重集比对脚本与日志一致性、独立复跑 640 性能与 plan_hash 两档、检查训练态是否受影响（如跑 test_bn_op / test_gpu_batch_norm），并同步开发手册中 batch_norm 算子文档（遍历方式 + float_control 作用域约束）。

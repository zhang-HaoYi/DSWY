# T4b-intraop-kernels-实现轮

生成时间：2026-11-02T15:11:25.153Z

## 本轮目标
在 T4a 接线基础上为 conv2d / pooling / concat 新写算子内多线程内核（num_subtasks 驱动、块切分、固定累加顺序、池任务内退化），加对拍测试与「intraop=1 vs N」同进程成对延迟档，同步手册，度量算子内并行对单帧延迟的净收益。

## 变更文件
- include/AI/neural_network/core/intraop_parallel.h（新增 97 行）：公共块执行器——intraop_op_kind / intraop_fallback / intraop_run_report / choose_intraop_blocks / run_intraop_blocks / intraop_op_stats / intraop_env_enabled；头注释写清三条硬约束（池内绝不提交+等待、块间不重叠不归约、子线程重新置位线程局部提示）
- src/AI/neural_network/core/intraop_parallel.cpp（新增 180 行）：块派发（调用线程跑块 0 + 其余投池并收割）、in_pool_task/env/池未初始化退化、submit 失败的收割兜底、每块入口 intraop_subtask_scope(block_hint)、三类算子分桶原子计数与 peak_blocks CAS
- src/AI/neural_network/CMakeLists.txt：AI_NN_CORE_SOURCES 增 core/intraop_parallel.cpp
- src/AI/neural_network/operators/conv2d_operator.cpp（改）：新增 T4b 段（:83-205 论证 + ConvColBlockCtx/conv_col_slice/conv_col_block）+ forward 接线（:332-377）；按 N*Hout 行单元切块、块内 im2col→GEMM→+bias 只写自己的列区间；块内 block_hint=0 关掉 gemm_mt 二次并行；切不出 ≥2 块时整段走原单线程路径把提示留给 gemm_mt 的 M 行块
- src/AI/neural_network/operators/pooling_operator.cpp（改）：新增 T4b 段（:626-737 PoolRowBlockCtx/maxpool_row/avgpool_row/pooling_row_block）+ MaxPool 接线（:802-861）+ AvgPool 接线（:1431-1491）；按 N*C*out_h 行切分，逐行复用与单线程完全相同的扫描/累加循环（argmax 索引同样逐位相同）
- src/AI/neural_network/operators/concat_operator.cpp（改）：新增 T4b 段（:35-95 ConcatRowBlockCtx/concat_row/concat_row_block）+ forward_multi 接线（:228-266）；按 prefix*total_dim 输出行切分，行内一次 memcpy（无一归约），维度校验与反向缓存仍在派发前完成
- tests/ai/neural_network/test_intra_op_parallel.cpp（新增 516 行，5 用例）：T1 conv2d 6 形状×hint{0,1,2,4,8,16}、T2 pooling max/avg 7 形状（含 MaxPool 反向 argmax 对拍）、T3 concat dim1/2/3 多输入 6 形状、T4 池任务内退化+90s 看门狗、T5 并发调用；全部 memcmp 逐位断言与统计自证
- tests/ai/neural_network/CMakeLists.txt：注册 test_intra_op_parallel（含 rhi opengl/dx12 补链 + src include）
- tests/ai/neural_network/bench_inference_v1v2.cpp（改）：新增 intraop 成对档——run_intraop_tier（同进程逐轮交替测 intraop=1 与 intraop=N，在途 1）+ sampling_stamp + [BENCH-INTRAOP]/[BENCH-INTRAOP-MED]/[BENCH-INTRAOP-RATIO] 三类输出（p50/p95/p99 + 吞吐 + 比值）；run_round 增 print_tier 参数；缺省 tiers 加 intraop；real 档 2.5× 与 latency 档单帧断言阈值一行未动
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md：新增 §5.7 算子内多线程内核（切分/累加顺序/与 gemm_mt 二选一/池内退化/线程局部提示/实测表 7 行/判读）
- docs/开发手册/ai/neural_network/operators/pooling_operator.md：新增 §5.7（按输出行切分、argmax 逐位、退化与提示、实测表）
- docs/开发手册/ai/neural_network/operators/concat_operator.md：新增 §5.5（按输出行 memcpy 切分、无归约逐位一致、退化与提示）
- docs/开发手册/ai/neural_network/core/intraop_parallel.md（新增 50 行）：块执行器手册（API/执行语义/与 num_subtasks 关系/观测排障/验证）
- docs/开发手册/ai/neural_network/README.md：表 1 core 行 11/3/11→12/4/12、合计 104/66/101→105/67/102；表 2 新增 intraop_parallel 行

## 关键决策
- 公共块执行器放 core/intraop_parallel.{h,cpp}（新文件）而不是三份复制：切分策略仍留在各算子（conv2d 按列、pooling/concat 按行），公共层只做派发+死锁防护+提示重置+计数，避免判据漂移
- 块体用裸函数指针 + void* ctx（不用 std::function），避免每次 forward 一次堆分配
- conv2d 选「按输出空间列（GEMM 的 N 维）」切：M=out_channels 常常只有 16~64，M 维切不出块；并且与 gemm_mt 的 M 行块**二选一**（块内 block_hint=0 关掉 gemm 侧并行；切不出块时整段走原路径把提示留给 gemm_mt），彻底避免双层并行造成的超额订阅
- 池任务上下文一律退化单线程（不用「投池不等待」）：调用方返回后立刻要读全部块结果，不等待会读到未写完的缓冲；退化与 gemm_mt 的嵌套防过载同源同口径，并计 fallback_in_pool
- pooling 复用与单线程逐字相同的扫描/累加循环（而不是重写成 SIMD 变体）：保证输出与 argmax 索引逐位一致，反向因此也一致
- concat 并行路径改为「每输出行一次 memcpy」（原单线程路径保留逐元素赋值不变）：字节完全相同 ⇒ 逐位一致，且更快
- 基准单独成 intraop 档（不进 results/TABLE）并只报比值：R12 禁止跨窗口比较，故必须同进程逐轮交替；该档不参与 real 2.5× 与 latency 单帧断言，阈值一行未动
- 手册把实测表放在 conv2d §5.7 并让 pooling/concat 交叉引用：成对档测的是整帧，无法在整帧口径下把收益拆开归因到单个算子

## 验证方式与结果
构建（build 工具，Release）：cmake --build build --config Release --target mylib_ai_neural_network / test_intra_op_parallel / bench_inference_v1v2 全部成功；产物时间戳 test_intra_op_parallel.exe 22:47:57、mylib_ai_neural_network.lib 22:49:18、bench_inference_v1v2.exe 22:49:36（均晚于开工 22:39）。一致性（test_intra_op_parallel 直跑 5/5 PASSED exit=0）：conv2d「对拍 36 次，最大绝对差=0.000，非逐位一致的档数=0」、统计 parallel_calls=20 peak_blocks=9；pooling「对拍 46 次，最大绝对差=0.000，非逐位一致=0」（含 MaxPool 反向 argmax 逐位）、统计 parallel_calls=23 peak_blocks=16；concat「对拍 36 次，最大绝对差=0.000，非逐位一致=0」、统计 parallel_calls=16 peak_blocks=8。in_pool_task 处理：T4「conv_diff=0.000 pool_diff=0.000 concat_diff=0.000；退化计数 conv=1/pooling=1/concat=1（0 次并行 ⇒ 无嵌套提交）」，90s 看门狗未触发（能走到断言即未死锁）。T5 并发 4 线程×3 轮 失败=0 最大差=0.000。ctest 精确锚定 7 目标全绿（100% tests passed，0 failed，总 11.83s，CTEST_EXIT=0）：test_inference 0.12s、test_async_inference 0.16s、test_async_parallel 0.32s、test_parallel_inference 0.25s、test_intra_op_parallel 0.20s、bench smoke 5.45s、bench real_smoke 5.31s。单帧延迟成对实测（CPU=AMD Ryzen 9 9955HX 16C/32T、AVX-512、池 32 线程；官方直出 yolov8n（T3 识别，R8 主档）、V2 引擎、在途 1、同进程逐轮交替、机器负载 8~11%）：@160 intraop=4（60 帧×3 轮，22:51:20）139.52→147.72ms=1.059；@160 intraop=8（60×2，22:52:23）143.56→147.44=1.027；@160 intraop=16（60×3，22:49:50）139.95→146.09=1.044；@320 intraop=8（20×2，22:53:12）541.15→534.96=0.989；@320 intraop=16（20×2，22:54:19）540.10→534.88=0.990；@640 intraop=8（6 帧×1 验证档，23:08:50）2216.79→2105.13ms=0.950（省 5.0%）；合成对照（4 帧×1，23:10:45）11.14→6.29ms=0.565（省 43.5%）。C1 自证：git status/diff 对 src/AI/neural_network/inference/inference_engine.cpp 为空（V1 零改动）；num_subtasks 缺省仍 0（dag_builder 只在 BuildOptions.declare_intraop_subtasks 时写）。C6：零新增第三方依赖（只加自家头/源 + 既有 runtime 线程池）。

## 未完成项
（无）

## 遗留风险
- CPU @160（R8 主档）上 intra-op 是**净退步 2.7~5.9%**：每节点仅 ~3.8ms、每块 1600 列 × M≤128，块投池+收割的临界路径开销（约 10~27µs×块数）盖过计算节省；质量门「单帧延迟相对 T4a 有可测下降」在 160 档**不成立**，但在 320(0.989)/640(0.950)/合成(0.565) 档成立 —— 需父会话/用户裁定判读口径（按输入分辨率分档判，还是要求 @160 也必须下降）
- 640 档只跑了 6 帧×1 轮（时间压力下的验证档，父会话明确同意），p50 单样本噪声不可忽略；结论方向与 320 档一致，但数值不应作为正式验收数字
- 「每块至少 256 列 / 2048 元素 / 16384 元素」三个阈值是经验值，没有按实测做过扫描；若要榨 @160 的收益，下一步应改成「按每块 MAC 数」判据并重测（本轮未做）
- run_intraop_blocks 在非池线程里会阻塞等待自己派出的块：若某个调用方在持有其它锁的临界区内调用算子 forward，而池任务又要用同一把锁，理论上存在死锁面（当前全仓无此用法，V2 帧执行器的算子守卫不与池任务共享）
- T4 的池任务用例只覆盖「单个算子在池任务内调用」，未覆盖「池任务内调用 + 同时多帧在飞」的组合；真实模型档 interop=0（线性链），该组合在推理链上目前不可达
- 手册 §5.7 的实测表引用了 5 次采样（22:49~23:10），其中 640/合成两档帧数很少；跨档比较受机器状态影响，已在表里标注采样时刻但仍应按同进程比值判读
- test_intra_op_parallel 的 T4 依赖 90s 看门狗 _Exit(3)：若真死锁，ctest 会记 Failed(exit 3) 而不是 TIMEOUT，需要在 CMakeLists 里留意没有设 TIMEOUT（沿用既有 test_parallel_inference 口径）

## 下一步建议
交质量轮只读复核：①逐节核对三篇算子手册 §5.7/§5.5 与 core/intraop_parallel.md 的 file:line 是否与代码一致（尤其 conv2d :332-377、pooling :802-861/:1431-1491、concat :228-266、intraop_parallel.cpp:116-127）；②复核「块内 block_hint=0 关掉 gemm_mt」这条二选一策略在代码里是否真的没有双层并行路径；③复核 in_pool_task 退化分支无「提交+等待」；④由父会话裁定 @160 退步 3~6% 与 @640 收益 5.0% 的判读口径（是否按分辨率分档判、是否要求重跑 640 更大帧数）；⑤确认 V1 inference_engine.cpp 零 diff 与 num_subtasks 缺省 0 未被改动。git 提交按用户裁定留给父会话，本次未 add/commit。

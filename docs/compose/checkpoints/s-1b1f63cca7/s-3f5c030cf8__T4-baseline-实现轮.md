# T4-baseline-实现轮

生成时间：2026-11-22T02:37:30.802Z
> 会话：s-3f5c030cf8

## 本轮目标
T4 改前数值基线取证：在零代码改动前提下，同源重录四类台账（13 键逐算子对拍 / 回退档位级 / plan_hash / 良态 ULP）的旧值快照 + 精确命令 + 二进制 mtime，作为 conv_col_slice 块界口径改动后「旧值→新值」比对的基准。

## 变更文件
- 零源码改动：git status 前后均为 91 项未提交改动（含并行 rhi/vk/C8 工作），HEAD=82e522c1；复查「dirty 文件中 mtime>10:15 者」结果为空 ⇒ 本轮未触碰任何被跟踪文件
- 唯一写入：%TEMP%\t4-baseline\（12 份 .log）
- 构建（必要，因既有 exe 早于 10:04 重链的库）：并发 pass 先建出 test_gpu_parity_ops/fp16/fallback（10:16:08/10:16:34/10:17:01）；串行 pass 建出 test_op_parity_operators(10:17:50)/fusion(10:18:20)/interpreter_vs_v1(10:18:46)/executor_parity(10:19:13)/plan_repro(10:19:36)；单独 test_gemm(10:20:19)。全部 --config Release、定向 target、无 -D/无 --clean-first/无 ALL_BUILD
- test_conv2d_op 编译失败（既有破损，非本轮引入），未产出 exe；test_intra_op_parallel 链接被并行 build 抢走 .lib 失败，未产出 exe
- bench_inference_v1v2 / test_gpu_cpu_benchmark_dx12 因并行 build 删走 mylib_ai_neural_network.lib 无法重链，沿用 2026-11-21 22:26:32 / 11:29:24 的既有 exe（功能等价，未涉及本轮改动面）

## 关键决策
- 手册基线以 parity.md §12.1 表 + §12.2/§12.3、gpu_backend.md §11、acceptance.md §3 为准；13 键表的 fp16-A/B 取「双轨跑出的最坏档」
- 13 键逐条与手册 §12.1 核对，结论 15 行全部逐值一致（activation/batch_norm/c2f/concat/conv2d×2/dense×2/detect_head/max_pool2d/silu/sppf/upsample + conv_bn_silu fp32 + dfl_anchor N/A）
- plan_hash 两套 budget 口径分别取证：bench 缺省 budget=2 ⇒ 5952f002b21f1ab6（≠手册）；MYLIB_V3_BUDGET=4 ⇒ bb0067336ec62d80/bitmap 00d2fec441a14819/nodes=37（=手册）。判定：手册基线绑定 budget=4，budget 是 plan_hash 的确定输入，非回归
- conv2d_op / intra_op_parallel 记「未取到 + 原因」，不自行改代码或绕过

## 验证方式与结果
全部 12 条命令退出码均已记录（test_gpu_parity_ops/…/test_plan_repro/test_gemm/bench/benchmark_dx12 均 EXIT=0）；日志位于 %TEMP%\\t4-baseline\；git status 项数 91 前后一致且无 mtime>10:15 的 dirty 文件 ⇒ 只读约束成立。

## 未完成项
（无）

## 遗留风险
- 并行 agent 的 MSBuild 与本轮共用同一 build 目录，致 LNK1181 与 .lib 反复重写；test_intra_op_parallel 需在其空闲后串行重建方可取证
- fp16-B 的 worst ulp@5e-2（206064）与 fp16-A（134002）数量级远超 256，但 fp16 门只判 max_abs≤5e-3、ULP 只打印不设门（parity.md §12.1）——登记时勿误当门
- 朴素 max_ulp（非良态）存在 1.86e9 级读数（batch_norm fp16-A/conv2d fp16-A/detect_head fp16-A），属近 0 元素放大，历来只作归因，不得入台账当门
- bench_inference_v1v2 未重链（早于 10:04 库），其 plan_hash 读数仍是 2026-11-21 二进制产出；若后续库改动触及编译管线口径需重链复核

## 下一步建议
在 build 目录空闲后串行重建 test_intra_op_parallel 并补录；test_conv2d_op 的编译错误（第 70/71/115/116 行 aligned_allocator 赋值 + 第 204-206 行 protected 成员访问）留待 T4 的既有破损处置，不在本轮修。

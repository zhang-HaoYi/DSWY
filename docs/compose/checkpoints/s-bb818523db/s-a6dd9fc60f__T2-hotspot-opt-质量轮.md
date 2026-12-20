# T2-hotspot-opt-质量轮

生成时间：2026-12-19T13:14:10.771Z
> 会话：s-a6dd9fc60f

## 本轮目标
独立核验 T2-hotspot-opt 与 C1-C6/T2 质量门

## 变更文件
- 不修改源码；仅新增 build/profile_on/evidence_t2_qa/ 下的独立证据（如适用）

## 关键决策
（无）

## 验证方式与结果
总体判定：PASS（独立复核，未采信实现者自述；只读源码/文档/evidence_t2，仅新增 build/profile_on/evidence_t2_qa/ 证据；未 commit/stage/revert、未读图、只用 zhizhiworkroom）。

【构型/二进制】build/CMakeCache MYLIB_DEBUG_LAYER=OFF、Release；bench_train_perf.exe mtime 18:24:56，所有 src/include/tests 源文件 ≤18:23:23（仅 5 个手册 md 更晚），关键 obj 晚于源；18:56-18:57 并行重建 libs/model 但源未变，bench 内容等价；本 QA 未重编、未改 build 产物；每次测量/测试前无活跃 cmake/ninja/msbuild/cl/link/bench 进程。

【C1 PASS】Turbo 稳定窗口 2026-12-19 21:04:37–21:06:12（GUID 6fecc5ae-f350-48a5-b669-b472cb895ccf；结束恢复 Silent 64a64f24-…；预热 1 次丢弃）：batch8 [bench-summary] median_ms_per_img = 119.692 / 120.112 / 117.052 → 三次中位 119.692 ≤ 125。命令为方案 canonical（--arms batch --dataset examples/model/res/datasets/zhizhiworkroom --take 8 --batch 8 --img 640 --epochs 5）；6 次有效 run 全部 exit=0、arm=batch、fwd_gpu=37、fwd_batch_cpu=0、bwd_gpu=32+bwd_gpu_multi=5、bwd_batch_cpu=0、bwd_gpu_failed=0、bwd_sync_failed=0、batch_rejected=0。日志 build/profile_on/evidence_t2_qa/qa2_batch8_try1-3.log、qa2_measure_summary.txt、trace（scheme 全程 Turbo、CPU load 21–29%、AC 供电、RTX 5060 Laptop GPU/驱动 32.0.16.2140/feature_level 12_2；GPU 利用率计数器无效未编造）。首窗 20:58:34–21:03:13 切 Turbo 后电源被外部切回 Silent、CPU 39–42% 且一次 42.6s wall，batch8 179.408/213.558/721.916、batch10 163.740/158.166/162.836，已如实落盘（qa_measure_summary.txt/qa_batch*.log）并排除为主判定；随后用方案守护脚本重测得上述窗口。

【C2 PASS】batch10 三次 115.831 / 119.103 / 117.578 → 中位 117.578 ≤ T1 权威基线 186.726×1.05=196.062（T1 修复审查轮 OFF 复测；T1 质量轮 183.085 仅备查）；batch8 119.692 ≤ T1 同协议 182.191×1.05=191.301。默认 n=8：examples/model/app_config.h:98 batch_size=8；bench_train_perf.cpp 默认 batch=8、文件头/无参协议输出“batch 8”（qa2_noarg_protocol.log）；train.md §13.19 注记+§13.20；库层 include/AI/neural_network/v3/train/train_plan.h TrainOptions.batch_size=16 未改、epochs/lr/momentum 未改（app_config.h 仅 batch_size 一行）。

【测试】独立复跑：v3 训练 13 项 13/13 Passed exit=0（qa_tests_v3_train.log）；GPU/对拍 6 项 6/6 exit=0（qa_tests_gpu_parity.log）；RHI 池 3 项 3/3 exit=0（qa_tests_rhi_pool.log）；另直跑 10 个 exe 全 exit=0（qa_raw_*.log）：v3_batch_parity 3/3（CPU 位级 max_abs=0；RHI 批 vs 逐样本 max_abs=1.86e-4 容差 3.3137；RHI 批 vs CPU 批 1.86e-4）；v3_train_gpu 4/4；v3_train_batch 7/7；v3_train_cmd_epilogue 2/2；gpu_conv2d 4/4；gpu_conv2d_gemm 7/7；gpu_backward_tensor 18/18（含陈旧驻留缓存重传后）；op_parity_operators 全 bit_equal；gpu_parity_ops 全 PASS；v3_train_profile_off 1/1。test_gl_command_batch：FAIL（exit=8，8 例 7 过），失败 batch_release_reacquire（out1b.buffer.get()==out1_raw、expect_close；actual=0.000000 expected=0.313153）。归属=既有失败、非 T2：T10-rhi-generic-修复轮（2026-11-20）与 T10-final-review-修复审查轮检查点记录同一用例/同两条断言/同 actual-expected 并追溯到 2026-10-09 build/_p1_cmb_base.log（该原始日志现已不在 build/，仅据检查点记录）；T2 对 compute_shader.h 的 GL 语义未改（retired>0 清空的 keep_on_retire 仅 DX12；k_descriptor_cache_max 32→256 为全局常量，仅容量、不改变批尾清空）；gl_command.h 并行改动为纯注释 2 行。测试 exe mtime 18:25–18:38 晚于源最大 mtime 18:23:23，未重编。

【diff 范围/归属 PASS】T2 窗口 17:19:21–18:39:31 mtime 全部命中在允许清单（conv2d_operator.cpp、conv2d_shader.h、train_session.cpp、compute_context.h/vram、compute_shader.h、app_config.h、bench_train_perf.cpp、conv2d_operator.md、conv2d_shader.md、compute_shader.md、buffer_pool.md、train.md）+ 4 个曾改后恢复文件（conv2d_gemm_shader.h、conv_bn_silu_operator.cpp、detect_head_operator.cpp、dx12_staging_buffer.h：当前 git diff 为空/status 干净；conv2d_gemm_shader.h 的 status M 为 stat/CRLF 假象）+ tests/ai/neural_network/v3/probe/CMakeLists.txt（T2 开工前已 M，当前 diff 为 t10_pose_prof 目标级 COMPILE_DEFS 移除+T2 起注释，属并行既有）；train_session.cpp/compute_shader.h 开工前已 M（T1 窄例外/并行注释），已按 hunk 区分。T2 的 t2_gpu_probe 源文件与 CMake 目标已从源移除，计时块/arena 日志在 diff 中无残留；但 build/ 下残留 t2_gpu_probe.exe/.vcxproj/.obj（非源码/非 git 跟踪，非阻塞）。C5：v1 训练零改动，无 fp16/autocast、CPU 臂优化、小批量 SGD 语义、epochs/lr 默认、数据集/模型/优化器引入；并行会话既有改动未计入 T2、未触碰。

【内核/回退/缓存/池/描述符 PASS】MYLIB_V3_CONV_BWD_GEMM 缺省开、仅 "0" 关闭，fp32+DX12 限定；dX 门槛 IC>=32、dW 门槛 OC*IC*K*K>=1024（代码 OC*KK，KK=IC*K*K；db 仍旧核）与文档一致；dX col+32x32 GEMM（权重转置索引、NCHW 写回、边界/dispatch ceil/屏障核对）、dW 32x32 GEMM+空间 split-K（partial [split][OC][KK]）+升序 reduce；K 方向 oc→ky→kx / b→oh→ow 与旧核同序，仅跨 split/分块结合序变化。前向两路不再预填 cached_input_/cached_col_，GPU backward 用 gpu_input_cache_，CPU 回退点 train_session.cpp:2827/:3114 调 sync_cpu_backward_cache_from_gpu，交错 CPU/GPU 由 reuse_resident 守卫；无 stale cache 证据。池预算：route_device 确认 DX12 后设 512MB（MYLIB_V3_TRAIN_POOL_BUDGET_MB，缺省 512；<=0/非法值不调用→后端 64MB）；小正值会设小预算而非回落 64MB（文档“0 或很小值保持 64MB”不准确，非阻塞）。compute_shader：DX12+池联动批尾退役保留、GL 仍 retired>0 清空；延迟提交路径同规则；GL 仅共享容量上限变化（非阻塞备注）。

【T1 插桩 PASS】train_session.cpp:1984-1985 V3TPROF_NODE_DECL/GRAD_BYTES_DECL 在 GPU 反向块前；:2038 GRAD_BYTES_ADD_GPU_TENSORS；NODE_END 覆盖 15+ 提前 return；OFF 宏 ((void)0)、Release MYLIB_V3_PROFILE 缺省 0；test_v3_train_profile_off 通过，未回退。

【loss/数值 PASS】默认 5 epoch loss 47.2747/42.3025/41.3352/38.5183/34.4005；同二进制 MYLIB_V3_CONV_BWD_GEMM=0 复现旧轨迹 47.2747/42.3025/41.335/37.963/35.6792（dispatch_total 4655，qa_bwdgemm_off_bench_batch8.log），证明偏移由新 conv 反向内核浮点结合序引起、非缓存/会话层；单步对拍与交叉容差原始日志见上；未改 loss/BN/优化器/调度语义。边缘非阻塞：新 dW 对越界 x 置 0 后乘 g（旧核跳过），非有限 g 行为不同。

【手册/证据核对】§13.20 主 A/B 表与最终读数全部能在 evidence_t2 找到对应日志（176.463/179.528、141.041、129.879/129.77、115.794、151.957、132.468、150.226/159.388/160.919、131.271/124.373/125.199、123.582/125.160/121.5/121.496）；17:52 窗口已注明未落盘；探针 31.59→6.79、32.95→3.61、24.74→5.67、8.31→1.04、cbs 6.44→3.48、n00 89.66→25.43、ON n00 39.2→22.7 均可对应日志。非阻塞问题：buffer_pool.md “64MB 约 158.8 ms/图”无 evidence_t2 日志（最接近落盘为 151.957，descriptor-keep 口径）；§13.20 “n00 forward 85.4” 的 85.4 未在 evidence_t2（T1 ON 为 89.43）；§13.20 “16 位 benchmark” 表述不明（疑笔误）；train.md:1844/:1893 历史段仍写“生产缺省 batch=10”、gpu_backend.md:715 T5 历史语境、examples/yolov8_demo/train_yolov8.cpp:79 v1 示例 batch_size=10（C5 冻结，不在 examples/model 范围）。默认 n=8 已落地，docs（train.md/conv2d_operator.md/conv2d_shader.md/rhi compute_shader.md/buffer_pool.md）已同步。

## 未完成项
- 无阻塞未完成项。T3 正式质量轮/收尾未做（按指令不进入）。
- 建议后续（非阻塞）清理 build/ 下残留 t2_gpu_probe.exe/.vcxproj/.obj 构建产物并重配；补历史段 batch=10 注记与示例 v1 默认口径说明；修正 buffer_pool.md “很小值”表述。

## 遗留风险
- 性能对整机热/背景负载敏感：首窗 Turbo 被外部切回 Silent 且 CPU 39–42%，已以方案守护窗口（全程 Turbo）重测，主判定 119.692；T3 仍需独立稳定窗口复测。
- 既有红 test_gl_command_batch::batch_release_reacquire：历史检查点记录 2026-10-09 既有失败，但原始旧日志已不在 build/，当前归属证据为既往检查点记录 + 当前 GL 路径 diff 审查。
- 新 conv 反向内核改变浮点结合序（多 epoch loss 确定性偏移，单步在既有跨设备容差内）；dW 新核对非有限 g 的越界处理与旧核不同（现有测试未覆盖）。
- 非阻塞文档偏差：buffer_pool.md 158.8 无日志、0/很小值语义、§13.20 85.4 无日志与“16 位”措辞、历史段/示例残留 batch=10。
- 审查结束后（21:13）观察到电源方案又被外部切到 Turbo；本 QA 已在 21:06:12 恢复 Silent 并验证，此后非本会话操作，未再改动以免干扰并行测量。

## 下一步建议
T3：在独立稳定窗口复跑 C1/C2（参照本次 Turbo 窗口 batch8 中位 119.692、batch10 中位 117.578），核对 T1/T2 检查点与手册；非阻塞文档项与残留探针构建产物可随 T3/收尾处理；完成停问用户，不自动提交/收尾。

# T3-final-qa-质量轮

生成时间：2026-12-19T13:42:31.665Z
> 会话：s-a6dd9fc60f

## 本轮目标
T2 通过后的 T3 最终质量轮：独立复跑 C1/C2、v3 回归、默认 n=8、手册同步与最终 diff 审查

## 变更文件
- 不修改源码/文档；仅新增 build/profile_on/evidence_t3_qa/ 下的独立证据（119 个文件：T3_QA_README.md、测量脚本、日志/trace、CTest/raw 测试日志、diff 快照、git status 快照）

## 关键决策
（无）

## 验证方式与结果
总体判定：PASS（T3 独立读数，不复用 T2 读数；只读审查；HEAD b6a43f20；git status 136 行与 T2 QA 21:12:31 基线逐行一致；未 commit/stage/revert；未派子代理/未 read_image/只用 zhizhiworkroom；证据见 build/profile_on/evidence_t3_qa/T3_QA_README.md）。

【构型/二进制】build/CMakeCache：Release、MYLIB_DEBUG_LAYER=OFF；profile_on：ON。bench exe 18:24:56.787，SHA256 F3D5A649…92B2E1；源文件最大 mtime 18:23:23；关键 obj 18:24:09–18:24:45；测试 exe 18:28–18:37。测量/测试前无 cmake/ninja/msbuild/cl/link/bench 进程；未重编。

【C1 PASS（主要判定窗口）】命令=canonical（--arms batch --dataset examples/model/res/datasets/zhizhiworkroom --take 8 --batch 8 --img 640 --epochs 5）。窗口 2026-12-19 21:35:37.458–21:36:54.865；电源 Turbo GUID 6fecc5ae-f350-48a5-b669-b472cb895ccf 全程，结束后按测量前方案恢复 Silent 64a64f24-…；AC PowerOnline=True/86%；RTX 5060 Laptop GPU/DX12 feature_level 12_2/驱动 32.0.16.2140(nvidia-smi 621.40)；Ryzen 9 9955HX；Win11 26300；CPU load 5–13%；GPU 采样利用 28–29%、SM 1260–1650MHz、30–33W、64.6–66.6°C；trace cpuPerf 中位 165.7–176.7%（确认硬件 Turbo）。预热（median 114.743）已丢弃；batch8 三次 [bench-summary] median_ms_per_img=**122.012 / 117.447 / 118.235 → 中位 118.235 ≤125**。6 次 run 均 arm=batch、fwd_gpu=37、fwd_batch_cpu=0、bwd_gpu=32、bwd_gpu_multi=5、bwd_batch_cpu=0、bwd_gpu_failed=0、bwd_sync_failed=0、batch_rejected=0、dispatch_total=5405、exit=0、无 val/预览行；6 次 loss 均 47.2747/42.3025/41.3352/38.5183/34.4005。无参协议打印 batch 8。日志 t3c_w1_batch8_run{1,2,3}.log；摘要 t3_measure_summary_v3_20261219_213537.txt。

【第一窗口与全部干扰数据保留】窗口 A（21:17:18–21:23:11）：切 Turbo 后外部把方案切回 Silent（warmup 结束 scheme=Silent、median 385.382），batch8 599.608/893.279/391.232，batch10 234.724/220.871/232.697；硬件 CPU perf 85–95% → 判无效窗口，日志保留。另探测（硬件 Silent）187.903/201.198/165.431/188.457。窗口 B（21:31:52–21:35:17）：batch8 try7 120.837、try8 115.437（硬件 Turbo 有效），try1–6 因外部在 run 中切方案/硬件 Silent 判无效（116.909/195.343/185.306/332.252/231.328/278.089）；batch10 121.218/115.171/117.034。原因：ASUS Armoury Crate 硬件性能模式不随 Windows 电源方案切换，Silent 硬件时 CPU 仅 2.1–2.3GHz（perf 85–95%），Turbo 硬件 4.1–4.4GHz（perf 165–177%）；主窗口脚本等待硬件 Turbo 后开测。全部失败/干扰窗口未覆盖、未挑选。

【C2/T5 PASS】batch10 三次 115.655 / 117.222 / 115.564 → 中位 115.655 ≤ T1 权威 186.7255×1.05=196.062；batch8 118.235 ≤ T1 权威 182.1905×1.05=191.301。

【默认 n=8】examples/model/app_config.h:98 batch_size=8（diff 仅该行+注释）；bench_train_perf.cpp:88 默认 8、:8/:26/:171 文件头/无参协议—batch 8；train.md §13.19 注记+§13.20；库 train_plan.h batch_size=16/:57、epochs=100/:56、lr=0.01/:47、momentum=0.937/:48 未改（无 diff）。

【diff 审查 PASS】T2 窗口 17:19:21–18:39:31 内当前有净 diff 的跟踪文件仅：compute_context.h/vram、conv2d_shader.h、conv2d_operator.cpp、train_session.cpp、probe/CMakeLists.txt、app_config.h、bench_train_perf.cpp、compute_shader.h + 5 个手册 md（均在允许路径）。曾改后还原的 4 个文件（conv2d_gemm_shader.h/conv_bn_silu_operator.cpp/detect_head_operator.cpp/dx12_staging_buffer.h）numstat 为空。并行既有（不计 T2）：README 16:23、CHANGELOG 20:24、tests/rhi/test_rhi_dx12.cpp 11:48、detect_dataset.cpp 16:03、tests/ai/neural_network/CMakeLists 15:13、gl_command.h 17:42（仅 2 行注释）、dx12_context.h 11:47、src/debug/CMakeLists 17:40、examples/云杼 12:19、docs/debug/* 等。v1 训练/示例 diff 为空；无 fp16/autocast、无 CPU 臂优化、无小批量 SGD 语义、无 epochs/lr 等默认改动、无新数据集/模型/优化器。git diff --check 干净。conv_bwd 开关缺省开仅 "0" 关（conv2d_operator.cpp:64）；fp32+DX12（:1651）；dX IC>=32（:1657）；dW OC*IC*K*K>=1024（:1658）；db 未改；4 个新内核（conv2d_shader.h:1554/:1680/:1721/:1795）索引/布局/屏障/ceil 复核正确，K 序 dX=oc→ky→kx、dW=b→oh→ow 与旧核一致。前向两路不再预填 CPU 缓存（:1169/:1403），CPU 回退点 train_session.cpp:2827/:3114 调 sync_cpu_backward_cache_from_gpu，reuse_resident(:1575) 守卫；test_gpu_backward_tensor 18/18 含陈旧缓存重传用例。池预算 train_session.cpp:360–372 在 DX12 确认后设 512MB，env MYLIB_V3_TRAIN_POOL_BUDGET_MB 缺省 512，0/负/非法→不调用→后端 64MB；compute_context::set_buffer_pool_bucket_budget（h:216/vram:129）DX12 转发、GL no-op。描述符缓存 k_descriptor_cache_max=256（compute_shader.h:999）；keep_on_retire 仅 DX12（:1249/:1328），GL 仍 retired>0 清空。T1 插桩未回退：train_session.cpp:1984/:1985（GPU 反向块前）、:2038 grad_bytes、18 处 NODE_END；OFF 宏 ((void)0)；test_v3_train_profile_off 1/1 通过。无 t2_gpu_probe 源码/计时块/arena 日志残留；build/ 残留 t2_gpu_probe.exe/.vcxproj/.obj（非源码/非跟踪，非阻塞）。

【回归 PASS】ctest -C Release：v3 训练 13/13 exit=0（25.25s）；GPU/对拍 6/6 exit=0（6.87s）；RHI 池 3/3 exit=0（3.41s）；直跑 10 exe 全 exit=0：v3_batch_parity 3/3（CPU max_abs=0；RHI vs persample 1.85668e-4 容差 3.3137；vs CPU 1.86406e-4）、gpu_conv2d 4/4、gpu_conv2d_gemm 7/7、gpu_backward_tensor 18/18、op_parity_operators 93 cases failed=0、gpu_parity_ops ALL PASSED、gpu_dense_backward_dx12 64/64、v3_train_gpu 4/4、v3_train_batch 7/7（batch8 on/off 位级相同 26.0438）、v3_train_profile_off 1/1。既有红 test_gl_command_batch：FAIL exit=8、batch_release_reacquire 同两断言/同 actual=0.000000 expected=0.313153；登记既有红非 T2：test 源未改、GL 路径语义未变（keep_on_retire 仅 DX12）、T10-rhi-generic-修复轮 2026-11-20 检查点 :30 与 T10-final-review-修复审查轮 :20 同签名记录（原始 10-09 日志已不在 build/）。

【loss/语义 PASS】默认轨迹 47.2747/42.3025/41.3352/38.5183/34.4005；同二进制 MYLIB_V3_CONV_BWD_GEMM=0 复现旧轨迹 47.2747/42.3025/41.335/37.963/35.6792（dispatch_total=4655），证明偏移来自新 conv 反向浮点结合序；单步/交叉对拍在既有容差内；未改 loss/BN/优化器/调度语义。边缘：新 dW 对越界 x 置 0 后乘 g，旧核跳过，非有限 g 行为不同（非阻塞，测试未覆盖）。

【手册/非阻塞】5 个手册已同步；§13.20 主 A/B 与最终读数逐条可在 evidence_t2 日志核对（176.463/179.528、141.041、129.879/129.770、115.794/151.957、132.468、150.226/159.388/160.919、131.271/124.373/125.199、123.582/125.160/121.500/121.496；17:52 已注明未落盘）；探针数值与 probe 日志对应。非阻塞（均不影响 C1/C2/语义）：① buffer_pool.md:134 “64MB 约 158.8ms/图”无日志；② “0（或很小值）保持 64MB”对小正值不成立（代码小正值设小预算）；③ §13.20 L2072 “16 位 benchmark”表述不明；④ §13.20 “n00 forward 85.4→39.2”中 85.4 实为 on_agg_opt1 的 n36 detect_head 85.473，n00 同窗 39.221、T1 ON n00 89.43；⑤ §13.20 结论 “T1 batch=10 基线 179.528×1.05=188.504” 数字归属错：179.528 是 T2 17:20 开工基线，T1 权威 186.7255→196.062；⑥ conv2d 手册“K 方向同为 b→oh→ow”未区分 dX(oc→ky→kx)/dW(b→oh→ow)；⑦ 历史 batch=10（train.md:1844/:1893、gpu_backend.md:715、v1 示例）与 build 残留探针产物。均已判非阻塞并在 README §7 给出修正建议。

【收尾】未自动 commit/收尾（HEAD 未变、staged=0）；未改根 README/CHANGELOG/CONTEXT（并行既有除外）；默认 build 无 C3 调试层污染；审查后 git status 与基线逐行一致。停在 T3 最终质量轮，等待父会话/用户。

## 未完成项
- 未 commit/未收尾（按指令停在 T3 最终质量轮，等待父会话/用户决定）
- 手册 5 处非阻塞勘误未修（T3 只读，未改文档）：buffer_pool.md 158.8/很小值、§13.20 85.4 归属、§13.20 179.528 误标 T1、K 序表述、16 位措辞
- 既有红 test_gl_command_batch::batch_release_reacquire 仅登记未修（非 T2）；build/ 下 t2_gpu_probe 残留产物未清理（非源码/非跟踪）
- 未进入用户询问/收尾流程（不自动 finalize/commit）

## 遗留风险
- 性能读数对硬件性能模式与整机负载敏感：ASUS 硬件 Silent 即使 Windows 方案=Turbo 也只得 185–333ms；本次主窗口已以 trace cpuPerf 165.7–176.7% 证明硬件 Turbo；后续复测需同口径确认
- 既有红 test_gl_command_batch 原始 2026-10-09 日志已不在 build/，归属依据为既往检查点记录与当前 GL 路径 diff 审查
- 新 conv 反向内核改变浮点结合序（多 epoch loss 确定性偏移）；非有限 g 的越界处理与旧核不同（现有测试未覆盖）
- 手册存在非阻塞数字/措辞错误（见 verification），若进入交付文档可能造成误读，建议收尾前修正
- 512MB/桶使显存驻留上升，低显存机器需回落；并行会话工作树 136 行改动仍在，后续操作需避免覆盖

## 下一步建议
父会话复核本检查点与 build/profile_on/evidence_t3_qa/T3_QA_README.md，向用户汇报总体 PASS 与 5 处非阻塞文档勘误建议；是否修正文档/清理 build 残留/进入收尾由用户决定，T3 未自动 commit/finalize。

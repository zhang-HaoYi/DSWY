# T8-c2f-bwd-opt-修复审查轮

生成时间：2026-12-20T08:27:53.560Z
> 会话：s-74b49e076e

## 本轮目标
只读独立复核 T8 修复轮：逐条核对质量轮问题是否闭合、审查 bench --ab-env batch 实现、独立复跑 clean batch8×3 与同窗 A/B、核对 SANITIZE 缺省 OFF/手册/diff/回归，给出 PASS/FAIL。

## 变更文件
- 未修改任何生产源码/测试/文档/方案；只读复核 + 写 %TEMP%\t8_fix_review_20261220\ 证据日志（clean_batch8_run1..3.log、exact_default_run.log、pair_ab_*.log、env_sanitize_on/bad.log、env_slice_off.log、reg_*.log、env.txt）与本检查点。

## 关键决策
- 结论：PASS（含残留风险）。
- 干净 batch8 默认构型在本轮独立窗口 3 次 121.789/114.216/116.790、中位 116.790 ms/图，≤125 且 <T7 124.518，质量轮主 FAIL 项已不成立；D1 ≤115 未达。
- 缺省极性：SANITIZE 缺省 OFF 落实（源码只认精确 "1"；实测 =1 up_bytes 392,998,356 vs 缺省 515,878,356）；其余三开关缺省 ON。
- 整组 A/B ON 快 2.2%（与修复轮 2.5% 同向）；逐开关 A/B（n=6）RESIDENT/ADD_INPLACE 独立复跑 ON 略慢 1.4–1.6%（噪声内），未复现修复轮逐项 ON≤OFF；以整组 + 逐样本 bwd A/B（n=11，均 ON≤OFF）支撑保留默认 ON，证据强度列风险。
- ④ 降级（cv1 逆序链尾 conv2d backward，无链尾 add）、① 降级（子链梯度已由 buffer_pool 池化，alloc 中位 0.002ms）论据成立。
- test_dag_trainer 既有红已核实同值同测试，按既有红登记，非 T8 引入。

## 验证方式与结果
【审查范围/源码】T8 当前 8 个已跟踪文件（c2f_operator.cpp/.h、elementwise_add_operator.cpp/.h、channel_slice_shader.h、bench_train_perf.cpp、c2f_operator.md、train.md）+ 未跟踪 fill_zero_shader.h；无 v1/data/loss/BN/优化器/缺省超参改动；方案文件 mtime 15:11:33（section 10 为父会话更早加入，修复轮 15:52 后未改）。T8 范围 git diff --check exit=0；全仓 diff --check 有并行 tests/rhi/test_rhi_dx12.cpp 尾随空白（非 T8）。【编译】bench exe 16:06:32 新于源码（c2f cpp 16:02:58、h 16:03:01、add cpp 15:52:20、bench 15:52:37、shader 12:34）；16 个测试 exe 16:06:59–16:13:37 新于源码；未重建（已新）。复核前后无 cmake/MSBuild/cl/link/bench 活跃；电源 Turbo 6fecc5ae；RTX 5060 Laptop 驱动 621.40、GPU 0%/74MiB、CPU load 6–9%；LM Studio 进程 GPU memo [N/A] 空闲。【clean batch8（默认=前三开关 ON、SANITIZE OFF；--arms batch --epochs 5；MYLIB_V3_TRAIN_BATCH=<unset>，DirectX12，take=8）】run1 121.789 / run2 114.216 / run3 116.790 ms/图（每进程 epoch1–4 中位）→ 三次中位 116.790 ms/图，全部 ≤125、< T7 124.518；仍 >115（D1 必达线未达，如实）。用户原命令（batch+persample 默认臂）一次：batch median 116.894、persample 530.395。loss 轨迹 47.2747/42.3025/41.3352/38.5183/34.4005 与既有证据一致；dispatch_total=5275，up_bytes=515,878,356。【同窗 A/B（--arms batch --epochs 13 --ab-env，n_each=6，epoch0 丢弃）】整组 off 122.288 / on 119.615（−2.2%）；RESIDENT 122.046/124.043（+1.6%，ON 略慢）；ADD_INPLACE 118.456/120.109（+1.4%）；SLICE_FIXED 124.606/122.298（−1.9%）；SANITIZE 117.058/118.769（+1.5%；epoch0 后两臂同路径）。与修复轮窗口（整组 119.736/116.699；RESIDENT 115.881/114.285；ADD_INPLACE 117.532/113.668；SLICE_FIXED 118.880/115.700；SANITIZE 115.323/116.414）方向：整组与 SLICE_FIXED 复现，RESIDENT/ADD_INPLACE 未复现（差 1–2%，噪声内）。所有 13 epoch loss 逐 epoch 一致（47.2747…/14.6764），无 NaN/数值语义变化迹象。【开关落地】源码 c2f_operator.cpp:142-145 SANITIZE 仅精确 "1" 开（缺省关）；121-138 其余三开关仅精确 "0" 关（缺省开）；1442-1444 每调用读取。实测：默认 up_bytes=515,878,356/dispatch=5275；SANITIZE=1 up_bytes=392,998,356/dispatch=5283；SANITIZE=2（非法值）等同默认=515,878,356；SLICE_FIXED=0 dispatch=5405（与全关一致）。【bench 实现】bench_train_perf.cpp:380-384 batch 臂清 MYLIB_V3_TRAIN_BATCH（走批化）；417-429 按 ep 奇偶 set_env_csv("0"/"1") 并 train_epoch(ep)（等价 fit() 循环：trainer.cpp:1332-1338 仅循环调用 train_epoch，history_/completed_epochs_ 在 train_epoch 内更新）；443-453 丢 epoch0 后按 es.epoch%2 归 off/on 并取中位；466-472 [bench-ab] 输出对应；breakdown 路径 266 强制 TARIN_BATCH=0、305-308 按迭代配对（逐样本归因）；set_env_csv 167-175 逗号分隔。实现有效，未发现逻辑错误。【①/④降级核实】cv1 构建顺序 conv→bn→silu（c2f_operator.cpp:219-252），反向循环 1658-1686 链尾为 conv2d backward，无链尾 elementwise add，sanitize 自身是单次 add_gpu(g,zero)（1199/1701）→ ④融合降级论据成立；子链中间梯度走子算子 allocate_gpu_tensor（conv2d 等）→ compute_context_vram.cpp:169 buffer_pool_->acquire；trace_add*.log alloc 中位 0.002ms（1764 点，p75 0.003，max 2.347 冷启）→ ①降级论据成立。两降级项已写入 c2f_operator.md §5.5 与 train.md §13.19。【add_gpu 计时】elementwise_add_operator.cpp:156-167、214-220/248/256/263 均 tr3 守卫，steady_clock 仅 TRACE=3；getenv 仍每调用读取（纪律保留）。【手册】已删除 test_dag_trainer 作位级证据，改为 bench ON/OFF loss 逐位（47.2747…）；breakdown 标注逐样本（MYLIB_V3_TRAIN_BATCH=0，n_each=11）与 batch8 epoch 配对口径；SANITIZE 缺省 0、=1 显式；④/①降级理由、TRACE 计时口径均写入。与源码/实测一致。【回归（exe 直跑，16 项）】15 项 exit=0：test_gpu_c2f 28/28、test_gpu_elementwise_add 10/10、test_gpu_channel_slice 10/10、test_gpu_parity_ops PASS=44 FAIL=0、test_op_parity_operators 93 用例 failed=0、test_op_parity_fusion 15 用例 failed=0、test_v3_batch_parity 3/3、test_v3_train_gpu 4/4、test_v3_train_batch 7/7、test_v3_trainer 18/18、test_train_session 5/5、test_gpu_training_e2e 1/1、test_gpu_backward_tensor 18/18、test_v3_train_cmd_epilogue 2/2、test_yolov8_batch_train 1/1。test_dag_trainer exit=1、10/11：run_injects_assigner_only_when_explicit，X=26.038437/Z=26.728767/Y=25.986013，期望 Y==Z；与 T7 QA 基线 build/profile_on/evidence_t7_qa/ctest_v3_train_validation_t7.log 同测试同值（该日志 test_dag_trainer 亦 Failed），且 test_dag_trainer.cpp/dag_trainer.cpp/assigner/bridge 无工作区改动 → 既有红，非 T8 引入；已在手册与检查点登记。ctest 未运行（写 build/Testing 受限），exe 直跑替代。

## 未完成项
- D1 ≤115 ms/图未达（本轮 116.790；修复轮 116.173），归 T9/T10/T12。
- ④ sanitize 与链尾 add 融合未实现（降级）；① 子链中间梯度不由 c2f 驻留（已由子算子内部池化，降级）；需父会话确认范围缩减。
- SANITIZE=1 路径未被 batch8 门协议覆盖（仅 epoch0 首建生效），缺省关；若要重评极性需含 epoch0 的协议。
- ctest 未运行（exe 直跑替代 16 项）。
- test_dag_trainer 既有红未修（非 T8 范围）。

## 遗留风险
- D1 ≤115 未达。
- batch8 逐开关 A/B n=6 噪声大；RESIDENT/ADD_INPLACE 独立复跑方向与修复轮相反（1.4–1.6%，噪声内），缺省 ON 的逐项证据强度有限；建议 T12 以更大 n/整组协议复核。
- bench exe 编入并行未提交 RHI/debug/data 改动，跨窗口与 T7 124.518 不可作纯 T8 归因；T8 归因以同窗整组 A/B（及逐样本 bwd A/B）为准。
- SANITIZE 缺省关意味着真实训练 epoch0 仍有一次关批上传（约 122.88MB 上传/8 实例）；=1 可显式启用但未被门协议证明不劣。
- 驻留槽长期持有缓冲可能挤占池空闲（实现轮既有）；融合仅 fp32 且 n+2≤8。
- 并行构建/GPU 争用风险；本轮检查时无活跃构建、GPU 0%/74MiB。
- 全仓 git diff --check 非干净（并行 tests/rhi/test_rhi_dx12.cpp 尾随空白），T8 范围 diff --check exit=0；勿归因 T8。
- 本审查证据目录 %TEMP%\t8_fix_review_20261220\ 可能被回收；关键读数已入本检查点。

## 下一步建议
T9/T10 继续；T12 需同窗复测 ≤115/≤125、batch10 连续性对照，并增大 A/B n 或以整组协议复核缺省极性。提交时须把未跟踪的 include/AI/neural_network/gpu/shaders/fill_zero_shader.h 一并纳入，勿遗漏；并行会话的 tests/rhi/test_rhi_dx12.cpp 等改动不属 T8，勿混入。

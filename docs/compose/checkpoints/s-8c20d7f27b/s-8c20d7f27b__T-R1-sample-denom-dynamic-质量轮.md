# T-R1-sample-denom-dynamic-质量轮

生成时间：2026-12-12T06:03:55.031Z
> 会话：s-8c20d7f27b

## 本轮目标
R1 质量轮 B：独立重建并直跑三目标、复跑锚定回归与 lr 标定探针、核 BN 共享算子回归面与 test_dag_trainer 红集、按基线快照逐条核范围冻结。判定：未通过（2 个阻塞问题，均为文档/注释读数类；代码行为与计数读数全绿）。

## 变更文件
- （只读轮，未改源码/测试/CMake/手册）仅新增 build/ 产物：build/tests/Release/neural_network/{test_train_loss_bridge,test_v3_trainer,test_train_session,test_bn_op,test_conv_bn_silu_fusion,test_gpu_batch_norm_inference,test_gpu_batch_norm_fp16,test_gpu_bn_batch_crosssample,test_dag_trainer,t17_lr_sweep}.exe（13:47-14:01）
- build/t17_lr_sweep_B.log —— lr 探针复跑原始输出落盘（取证用，位于 build 侧、被 .gitignore 排除）

## 关键决策
- bridge 计数读数逐条复现：synth nb=3 loss/dPred/param_grad bit-diff=0、assign=3/3（每样本增量 1）、params=4 pg_accum=3/3；nb=1/2/4 的 assign 增量=1/2/4 且 forward 次数=1/2/4；denom_scope 读回 sample；写 batch 时打两条 conflict note（assigner_type→cqglw_taa、denom_scope→sample）且 step_sample 成功 assign=1；real det loss=33.7867
- trainer 计数读数逐条复现：F4 臂A（4 样本/batch4）forward=4、两 BN running_update_count 增量=4,4、steps=1；臂B（4 样本/batch1）forward=4、增量=4,4、steps=4 ⇒ 前向次数==样本数、BN 每批更新==批样本数（非 2N）；真实数据 3 epoch 24.3028/22.0782 → 20.6136/19.6231 → 18.4932/18.7192，48 批、第 1 批 26.8809→末批 18.8197；同 seed max_abs=0/params_bit_equal=1；F5 nb=1 关裁剪 diff=472/3758 max_abs=5.96046e-08、nb=1 开裁剪 diff=0、nb=4（v1 等效 lr=0.2）diff=0 max_abs=0 位级相同=1
- lr 探针（t17_lr_sweep，EXCLUDE_FROM_ALL）可构建可跑：40.5s，18 臂 × 96 样本 × 6 epoch 真实数据集，两次独立运行数值逐字相同；端点值与实现者表完全一致（0.2/batch16 e0=204.373、0.1/batch1 e4=18.15 回升、0.05 三档各有回升点、0.01 三档全单调但更慢、0.005 过小）
- 阻塞问题 1（lr 判据不实）：0.02 在 batch=4 上 e3=12.4166 → e4=12.5372（+0.97%）非单调，两次运行一致；而 trainer.h:130-131 与 train.md:667/672 写「lr=0.02 三档逐 epoch 单调下降」并称「唯一单调的一档」。同表 0.01 三档（22.357→…→11.869 / 24.008→…→15.769 / 25.837→…→21.716）实测全单调 ⇒ 「唯一」自相矛盾；且 0.05 被判「有回升点」的 batch16 e4→e5 仅 +0.18%，按同一尺度 0.02 的 +0.97% 也不能算单调
- 阻塞问题 2（手册读数陈旧）：train.md §13.8 两格 R1 改口径后未同步 —— synthetic_epoch_and_lr_schedule 手册 27.0156/24.1983/22.8661/22.4939 vs 实测 26.6447/24.9642/23.3899/22.3116（两次运行一致）；checkpoint_restore 手册 max_abs=0.217094 vs 实测 0.283854（直跑末批 23.2336 / 续跑末批 23.1956 与手册一致）
- 共享算子回归面判绿：BN 相关 6 个目标全部 Passed（test_bn_op 0.20s / test_conv_bn_silu_fusion 0.16s / test_gpu_batch_norm 3.71s / test_gpu_batch_norm_inference 0.68s / test_gpu_batch_norm_fp16 3.04s / test_gpu_bn_batch_crosssample 1.25s），其中 5 个此前 exe 未构建（首轮 ctest 全 Not Run），本轮逐个补建后才真正跑成，不是「已配置即通过」
- dag_trainer 红集未变：用当前代码重链后跑，11 用例 8 通过、3 红且恰为谱系开工时已登记的 tail_parameterless_op_updates_upstream_params / export_onnx_embeds_config_and_parent_edges / run_injects_assigner_only_when_explicit（失败点 test_dag_trainer.cpp:806、:907、尾部用例），无一例新增 ⇒ 不判阻塞，也未改测试期望
- 范围冻结：git status 568 行 vs 基线 556，+12 条零消失，12 条全部属本谱系（R1：batch_norm_operator.h、t17_lr_sweep.cpp、test_train_loss_bridge.cpp、test_v3_trainer.cpp 重写；T1：train_session.h/.cpp、test_train_session.cpp；T2：loss_bridge.h/.cpp；T3：trainer.h/.cpp、train_plan.cpp 28/0）
- 特别核对结论：include/.../batch_norm_operator.h 在基线快照中未脏 ⇒ 是本轮新增；src/.../batch_norm_operator.cpp 基线快照已为 M ⇒ 其 88/11 累计 diff 里 86 行是 T6（2026-11-22 归一化循环重写 + MYLIB_BN_HASH 探针，手册 batch_norm_operator.md §5.7 有载、基线已脏），R1 本轮只加 2 行 ++running_update_count_（forward 训练态 EMA 后、apply_running_ema 末）
- training/ 双侧分别核：src 侧仅 29 22 dag_trainer.cpp、include 侧 7 1 dag_trainer.h —— 实现者「只看到一条 29 22」确系只查了 src 侧；两条都在基线快照中已存在、本轮零改动
- v3/compile/ 与改前一致：38/1 compile.cpp、11/0 exec_plan.cpp、199/5 lower.cpp

## 验证方式与结果
构建（build 工具直跑、开工前 Get-Process msbuild,cl,link,cmake 无活跃构建）：test_train_loss_bridge / test_v3_trainer / test_train_session 串行成功，另补建 test_bn_op / test_conv_bn_silu_fusion / test_gpu_batch_norm_inference / test_gpu_batch_norm_fp16 / test_gpu_bn_batch_crosssample / test_dag_trainer / t17_lr_sweep，全部无 error（仅既有 C4530/LNK4075 警告）。直跑：test_train_loss_bridge 7/7、test_v3_trainer 12/12（3.03s）、test_train_session 6/6，exit=0。锚定回归 ctest -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$" ⇒ 5/5 Passed、0 failed、3.07s。BN 回归 ctest -R "^(test_bn_op|test_conv_bn_silu_fusion|test_gpu_batch_norm|test_gpu_batch_norm_inference|test_gpu_batch_norm_fp16|test_gpu_bn_batch_crosssample)$" ⇒ 6/6 Passed、9.10s。test_dag_trainer 直跑 ⇒ 11 ran / 8 passed / 3 failed（红集与开工时完全一致）。t17_lr_sweep 直跑 6 epoch ⇒ exit=0、40.5s、18 臂全 finite=1 收敛=1，两次运行数值逐字相同（日志 build/t17_lr_sweep_B.log）。冻结：git diff --numstat 双侧 + v3/compile 三文件与基线值逐条一致；git status 568/556 逐条比对（HashSet 差集）零消失、+12 全归属本谱系；batch_norm diff 逐行看过，.h 仅 +<cstdint> + running_update_count() 访问器 + 成员，.cpp 除 T6 既有块外仅 2 行自增。

## 未完成项
- 未单独跑 TrainExecMode::pool 与 GradPolicy::accumulate 的组合用例（实现轮已登记的未覆盖项，不在本轮 brief 范围）
- 未复核手册 §目录 未含 §11-§13 的既有缺陷（实现轮已登记，属 T3-doc-closeout 视线的未完成项）
- 未把 §13.3 表逐格（18 臂 × 6 epoch 全部中间值）与手册对照，只核了手册写出的端点与括号内的判据读数

## 遗留风险
- 阻塞 1 的性质是「判据措辞与实测不符」而非默认值取错：0.02 仍是三档里收敛更快、无大回升的最优折中，修复只需改注释与手册的判据表述，不必改 kSampleScopeLr
- 阻塞 2 说明 R1 的手册同步只换了 §13.8 里 F4/F5/真实数据三格，synthetic_epoch 与 checkpoint_restore 两格仍是 T3 口径的值；凡「口径改了但读数表只部分刷新」都会漏格，收尾轮建议对 §13.8 一次全格重跑核对
- 0.02/batch4 的 e4 微升只有 0.12（0.97%），单次运行若抖动到同一量级可能被误读成噪声；本次两次独立运行逐字相同可作确定性证据，但探针未钉 seed 断言，将来改数据划分该判据还会漂
- t17_lr_sweep 的默认 argv[3]=3 epoch 与手册表的 6 epoch 不一致（静态轮已登记的遗留项），本次用 argv[3]=6 复跑才复现同一张表，文档未写明时下一位验收者会按默认跑出不同表
- BN 四个 GPU 目标与 test_bn_op/test_conv_bn_silu_fusion 首次跑时 exe 根本不存在（Not Run），说明 build/ 里长期只构建锚定目标；若关键回归只挑锚定 5 个，BN 这类共享算子改动会被漏掉

## 下一步建议
修复轮（仅文档/注释，预计 4 行改动，不动代码逻辑）：1) trainer.h:130-131 与 train.md:667/672 把「lr=0.02 三档逐 epoch 单调」改为实测事实（batch=4 在 e3→e4 微升 0.97%，batch=1/16 单调），删掉「唯一单调的一档」（0.01 三档同样单调、只是更慢），把判据写成「无 2% 以上回升 + 末值优于 0.01」；2) train.md:771 的 train_loss 序列换成 26.6447 → 24.9642 → 23.3899 → 22.3116、:773 的 max_abs 换成 0.283854，并顺带核 §13.8 其他格。修完只需重跑锚定 5 目标 + 直跑 test_v3_trainer 核两处新读数，无需再动 t17。

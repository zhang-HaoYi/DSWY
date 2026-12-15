# T8-2-A1-cpu-batchify-实现轮

生成时间：2026-12-13T13:59:50.746Z
> 会话：s-a23aabef5c

## 本轮目标
A1：把 v3 训练从逐样本前向/反向改成批维栈化（batch=N 一次前向、一次反向），BN 仍逐样本统计、loss 仍逐样本、梯度按批归约（sum 不除 nb）；支持集按「N=n 一次调用 ≡ N=1 连续 n 次调用（逐元素位级相同）」参数化证明，未进支持集的节点走通用切片回退；新增 MYLIB_V3_TRAIN_BATCH 做同进程 A/B；R1 门改登记为 forward_calls × batch_size == 样本数。

## 变更文件
- include/AI/neural_network/v3/run/train_session.h（+约 90 行）：新增 TrainBatchStats（batched/batch_size/batch_calls/batch_native_nodes/batch_fallback_nodes/逐节点 batch_native|batch_n|batch_reason/summary()）、TrainBatchSupport（算子键→n 支持集，supports()/supported_n()/summary()）、公开入口 forward_batch(samples)/batch_stats()/batch_support()/batch_support_summary()/batch_enabled()；私有新增 set_batch_grad_capacity/decide_batch_nodes/forward_batch_driver/run_forward_node_batched/backward_batched/collect_bns/snapshot_bns/restore_bns/slice_dim0/stack_dim0 与成员 batch_n_/grad_capacity_n_/batch_stats_/batch_support_/node_batch_native_/node_batch_reason_/node_sample_out_/node_bns_/bn_*_snap_；include operators/batch_norm_operator.h（为 BN 快照/还原，因为回放前向会重复 EMA）
- src/AI/neural_network/v3/run/train_session.cpp（+约 560 行）：实现支持集（conv2d/silu/upsample/maxpool/concat 支持 {1,2,3,4,8}；batch_norm/c2f/sppf/detect_head 与未登记键恒回退）、batch_enabled()（每次读 env，不做 static 缓存，否则同进程 A/B 切不动）、slice_dim0/stack_dim0（NCHW 通用；[n,C,H,W]→[1,C,H,W] 保批维、一维扁平输出按元素切）、set_batch_grad_capacity（梯度槽容量按 n 放大/缩回，重排前先抄旧偏移再回填）、forward_batch（栈化输入→批前向→逐样本输出切片；env=0 或 n<=1 退化为逐样本）、forward_batch_driver、run_forward_node_batched（native 一次整批 / fallback 逐样本切片+栈回）、backward_batched（native 一次整批 / fallback 逐样本回放前向再反向，回放窗口前后 BN 统计+计数快照还原使 EMA 净增 0；图输入端口跳过梯度槽）、backward() 增加批化分派、forward_slots 在逐样本路径复位容量与批化状态、grad_slot_capacity 与 inject_dpred 尺寸门按容量倍数
- src/AI/neural_network/v3/train/trainer.cpp（+约 130/-70）：train_epoch 改为整段 A/B 分支——env=0 走逐样本节拍（代码与改动前逐字相同），env=1 走批节拍（一次取材整批→一次批前向→逐样本在批输出切片上算 loss→dPred 沿 dim0 栈回一次注入→一次批反向）；V3TPROF_STAGE 口径修正为 calls/samples 语义（data=nb/nb、forward=1/nb、loss=nb/nb、backward=1/nb）
- tests/ai/neural_network/v3/test_v3_train_batch.cpp（新增，752 行）：7 例——前向矩阵（键×n∈{1,2,3,4,8}，含 n=3 非 2 的幂与 n=8 大于生产 batch）、反向矩阵（Parameter::grad 归约等价性）、支持集与矩阵一致性（防假白名单；断言 n>8 不支持）、批化 vs 逐样本位级、回退计数可证、R1 门多档 batch(1/2/3/4/6)、batch=3/6/8 正确回退且 loss 正确
- tests/ai/neural_network/v3/test_v3_train_profile.cpp（+约 20/-15）：R1 门改登记（forward/backward 阶段 calls×kBatch==kSamples；data/loss 阶段 calls==kSamples），节点行数与 forward_rows_per_step 的基数由 kSamples 改为 steps=kSamples/kBatch
- tests/ai/neural_network/v3/test_v3_trainer.cpp（F4 用例 +6/-5）：forward_calls 断言由「==4」改为乘积口径（a.forward_calls*4==4、b.forward_calls*1==4），BN running 更新次数断言保持 ==4 不变
- tests/ai/neural_network/CMakeLists.txt（末尾纯追加 24 行）：注册 test_v3_train_batch（配方照 test_v3_train_gpu：WHOLE_ARCHIVE rhi + vulkan 补链 + TIMEOUT 600）
- tests/ai/neural_network/v3/bench_train_baseline.cpp（定点 edit，未用 Set-Content）：新增 [v3-batch-evidence] 与 [v3-batch-support] 两行证据输出 + v3run 别名 + train_session.h 包含；协议常量与七臂逻辑未动
- docs/开发手册/ai/neural_network/v3/train.md（+约 180 行，新增 §13.14 十小节）：执行形态、支持集与通用切片回退（表）、与方案 §6 T8-2 的 BN 差异与理由、R1 门改登记与阶段打点口径表、判定矩阵（键×n 实测数字，前向+反向两张表）、BN running 次数重新取证、同窗口 A/B 读数表、回归、未做与未覆盖、命令
- docs/开发手册/ai/neural_network/operators/batch_norm_operator.md（+约 40 行，新增 §6）：A1 下 BN 的口径（算子零改动、统计仍按批维、v3 训练靠调用侧回退达成逐样本统计）、为什么不加模式分支（三条理由）、强行原生批执行的数值误差表（512/768/1024/2048 元素、max_abs 0.0287~0.1191）、restore_running_update_count 的用途与净增 0 EMA 说明

## 关键决策
- 支持集只由对拍证明，且参数化为「算子键 → 允许的 n 集合」而非二值开关：conv2d/silu/upsample/maxpool/concat = {1,2,3,4,8}；batch_norm/c2f/sppf/detect_head 与未登记键 = 空集（恒回退）。N=4 只是 batch=4 协议下的一个点，n>8 登记为未覆盖
- BN 不加「按样本统计」算子模式分支（用户 2026-12-13 裁决），一律走通用切片回退（n 次 N=1 调用）。与方案 §6 T8-2 字面的「batch_norm 新增按样本统计模式分支」有差异，差异与三条理由已写入 train.md §13.14.3 与 batch_norm_operator.md §6，供父会话记入偏差台账
- 回退节点的反向必须逐样本「回放该节点前向 → 反向」：算子反向缓存只保最近一次前向。回放会重复 BN 的 EMA，故对节点子树 BN 做统计+计数快照/还原，净增 0 次 EMA（为此给 BN 加了只写观测字段的 restore_running_update_count，v1 与推理从不调用）
- env 门 MYLIB_V3_TRAIN_BATCH 每次读取（不做 static 缓存）：A/B 归因要求同一进程内切档；缓存一次会让第一次调用之后再也切不动，A/B 变假绿
- A/B 是整段节拍分支而不是只换前向：逐样本节拍里每次 forward 都重建值槽并清梯度，注入的 dPred 只对应最近一次前向，故必须在 Trainer::train_epoch 里整段分岔
- 图输入端口跳过梯度槽：图输入的梯度无人消费且其计划梯度槽按 N=1 定容，批化时栈化梯度是 n 倍会越界；跳过不改变任何被消费的梯度
- 阶段打点采用 calls/samples 语义：data=nb/nb、forward=1/nb、loss=nb/nb、backward=1/nb。于是 R1 门在 data/loss 上是恒等式、在 forward/backward 上正是「一次前向吃整批」的新口径
- 批化在本机 CPU 上净亏 1.34×、内存峰值 ×1.93，如实登记、不宣称加速：37 个前向节点里 20 native + 17 fallback，回退节点的反向重放把该节点工作量从 1 次变成 N 次前向+N 次反向（净多一轮前向），而 conv2d 原生批执行只省每调用固定开销、小通道网上 GEMM 的 N 维摊不开

## 验证方式与结果
构建（build 工具，每次前查 msbuild/cl/link/cmake 为 0）：mylib_ai_neural_network_v3_train、test_v3_train_profile、test_v3_train_profile_off、test_v3_train_batch、10 锚定 + v1 回归 + bench 全部目标均链接成功（仅既有 C4530/C4240 告警）。

【硬门 loss】真实数据集协议（examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8，train 前 128 张，img_size=640，batch=4，seed=42，1 epoch，yolov8n 预设，operator_fusion=false，detect_head nc=2）：
逐字摘录 OFF 臂 build\a1_batch\off_run2.log：[baseline][run] arm=v3cpu run=1 samples=128 epoch_s=180.403 ms_per_image=1409.39 loss=36.2248
逐字摘录 ON 臂 build\a1_batch\on_run2.log：[baseline][run] arm=v3cpu run=1 samples=128 epoch_s=243.568 ms_per_image=1902.88 loss=36.2248
⇒ 两档 loss 均 36.2248（历史恒等值），硬门通过。

【A/B 读数（同窗口、同一二进制、只切 env，各 2 次）】
OFF（=0）：run1 184.466 s / 1441.14 ms·图 / loss 36.2248 / 峰值 WS 1021.8 MB；run2 180.403 s / 1409.39 ms·图 / loss 36.2248 / 峰值 WS 1015.9 MB
ON（=1）：run1 242.822 s / 1897.05 ms·图 / loss 36.2248 / 峰值 WS 1982.3 MB；run2 243.568 s / 1902.88 ms·图 / loss 36.2248 / 峰值 WS 1962.0 MB
⇒ 批化 1.34× 慢于逐样本、内存峰值 ×1.93（非 ×4）。绝对值跨窗口不可相减，比值同窗可用；背景负载未做 2 s 采样。

【回退计数可证（逐字摘录 on_run2.log）】[v3-batch-evidence] batched=1 n=4 batch_calls=32 batch_native_nodes=20 batch_fallback_nodes=17 env_MYLIB_V3_TRAIN_BATCH=1；[v3-batch-support] batch-support: concat={1,2,3,4,8} conv2d={1,2,3,4,8} maxpool={1,2,3,4,8} silu={1,2,3,4,8} upsample={1,2,3,4,8} fallback-always={batch_norm,c2f,sppf,detect_head,<unregistered>} covered_n={1,2,3,4,8} uncovered_n=>8。32 批 × 37 节点 = 20 native + 17 fallback（一致）。
OFF 臂逐字：batched=0 n=1 batch_calls=0 batch_native_nodes=0 batch_fallback_nodes=0 env_MYLIB_V3_TRAIN_BATCH=0。

【判定矩阵（前向，N=n 一次 vs N=1 n 次，逐元素 memcmp 不同个数）】conv2d/silu/upsample/maxpool 在 n=1,2,3,4,8 全部 0（位级相同，max_abs 0）；batch_norm（回退键，仅记录）0/512/768/1024/2048，max_abs 0/0.0287/0.0467/0.0781/0.1191。
【判定矩阵（反向，Parameter::grad 归约等价性）】conv2d/silu/upsample/maxpool 在 n=1,2,3,4,8 全部 0；batch_norm（回退键，仅记录）0/8/7/7/7。
【批化 vs 逐样本（同一小网同 seed）逐字】[a1-batch] batch_vs_sample: params_bitdiff=0 max_abs=0 batch_loss_bitdiff=0 on_loss=25.9957 off_loss=25.9957 on_fwd=2 off_fwd=8
【batch=3/6/8 逐字】[a1-batch-n] batch=3 on_loss=27.4608 off_loss=27.4608 params_bitdiff=0 max_abs=0 native=4 fallback=1；[a1-batch-n] batch=8 on_loss=26.0438 off_loss=26.0438 params_bitdiff=0 max_abs=0 native=4 fallback=1
【R1 门逐字】[a1-batch-r1] batch=1 fwd=12；batch=2 fwd=6；batch=3 fwd=4；batch=4 fwd=3；batch=6 fwd=2（samples=12，均满足 fwd×batch==12）
【回退计数可证（用例）逐字】[a1-batch-fallback] native=4 fallback=1（小网 4 个 conv2d native、detect_head fallback）

【BN running 更新次数口径重新取证】MYLIB_BN_HASH=1 下 test_v3_train_batch 在 env=1 与 env=0 两档都打印 46 条 [bn-hash] 行（同一小网同一次 8 样本训练）⇒ BN 前向/EMA 次数批化后不变。更强的口径由 test_v3_trainer F4 断言：4 样本/batch4 与 4 样本/batch1 两档 bn_updates 均 ==4，批化后仍成立。

【锚定 10 + 新增】ctest -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_onnx_roundtrip|test_onnx_export_multitask|test_op_parity_fusion|test_trainer_onnx_export|test_v3_train_profile|test_v3_train_profile_off|test_v3_train_batch)$" ⇒ 100% tests passed, 0 tests failed out of 11（4.04 s）。test_v3_train_batch 7/7 Passed。
【两指纹】逐字：test_v3_train_profile → [v3-train-profile][gate] outputs fnv1a64=13099571715898345582 train_loss=23.6758 forward_rows=15 backward_rows=15；test_v3_train_profile_off → [v3-train-profile][gate] outputs fnv1a64=13099571715898345582 train_loss=23.6758 (off state: no artifacts) ⇒ 两态同值、与历史恒等值一致。
【v1 回归】test_checkpoint / test_yolov8_e2e / test_model_manager 全 Passed；test_dag_trainer 逐字：[==========] 11 tests ran / [  PASSED  ] 10 / [  FAILED  ] 1，红例仍为既有的 dag_trainer_fixture.run_injects_assigner_only_when_explicit（无新增红）；test_bn_op Passed。
【注释纪律】新增/改动文件的注释行 grep '^\s*//.*(\*\*|`)' 命中 0（train_session.cpp 与 trainer.cpp 均为 0）；test_v3_train_batch.cpp 的 `**` 命中仅为 main 的 char** argv（代码非注释）；batch_norm_operator.h 的 `**`/反引号命中均为 T8 一期既有注释（有 git 基线，非本轮新增）。

## 未完成项
- 批化在本机 CPU 上净亏 1.34×（242.8/243.6 s vs 180.4/184.5 s），未达成任何加速。根因判断：37 个前向节点里 17 个回退，回退节点的反向要逐样本重放前向+反向（净多一轮前向）；conv2d 原生批执行只省每调用固定开销、小通道网上 GEMM 的 N 维从 1 提到 4 摊不开。本轮按用户要求如实登记，不宣称加速。
- n>8 未取证：支持集只到 8，n>8 一律回退。已登记为未覆盖项，未写成「任意 n 都成立」。
- 复合算子（c2f/sppf/detect_head）与 BN 未进支持集，故真网 37 节点里 17 个回退。要让批化变收益，需给这些算子做真正的批维实现并逐个对拍（属 A2 或后续轮次）。
- 内存峰值 ×1.93 未做优化：批化把激活按 N 倍放大（[4,C,H,W]），且回退节点的逐样本输出要留存（node_sample_out_）供反向重放，两份叠加。惰性/按需留存未做。
- GPU 侧未动（本轮是 A1）。A2（GPU 在批化后正确化 + 读数）与 T8 一期主阻塞（GPU 前向 + CPU 边界反向缓存不可用 ⇒ c2f NaN）都未做。
- bench 只加了两行证据输出，未加新的臂；v3dx12 臂未在批化下重跑（属 A2）。

## 遗留风险
- 批化净亏 1.34× 是负面结论：若上游据此判定 A1「不值得」，需注意 A1 的交付价值是「语义等价的批化骨架 + 支持集取证方法 + 回退计数可证」，而不是本轮读数。真正的收益依赖 A2 与复合算子的批维实现。
- 回退节点的反向重放是当前主要成本项，且它依赖「算子缓存只保最近一次前向」这一隐式契约：若将来某算子改成缓存多轮，重放逻辑会读到错的前向态（当前 test_v3_train_batch 的批化 vs 逐样本位级断言可捕获这类回归）。
- BN 的 restore_running_update_count 是为回放窗口新增的观测字段写入口；它不改任何数值路径，但若被误用到训练主路径会篡改 running 计数口径（当前只在 backward_batched 的回放窗口内成对使用）。
- 梯度槽容量按 n 放大是「计划按 N=1 编译」的权宜：arena 在批化/逐样本之间来回重排（每次分配+拷贝）。若将来 batch_size 频繁变化会有额外开销；当前每 epoch 固定一个 n，只在第一次切档时重排。
- 图输入端口跳过梯度槽依赖「图输入的梯度无人消费」这一事实；若将来引入输入梯度需求（如对抗样本/可微预处理），这里会静默不产生输入梯度。
- 窗口纪律：本轮 A/B 是同窗口成对读数，但背景负载未做 2 s 采样，两档各只有 2 次；绝对值不可跨窗口相减。
- bench_train_baseline.cpp 仍是未跟踪文件，本轮只做定点 edit（未用 Set-Content），但无 git 基线可比对逐字节一致性；兜底校验是「同一协议重跑读数一致」（loss 36.2248 已复现）。
- test_v3_train_profile 的 R1 断言与阶段打点口径已改，若质量轮按「用例不许改」审，需以本检查点与 train.md §13.14.4 为准：该断言编码的正是批化要改变的节拍。

## 下一步建议
1) A2 第一动作仍是 T8 一期主阻塞：GPU 前向 + CPU 边界反向缓存不可用 ⇒ c2f NaN；批化后这条链更复杂（回退节点的反向要重放前向，GPU 路径上重放会带来额外 D2H/H2D），建议 A2 先定「复合算子整节点退回 CPU 前向」还是「按 v1 批前向/批反向缓存生命周期重建边界缓存」。2) 若要让批化真正收益，先扩支持集：给 c2f/sppf/detect_head 做批维原生实现（内部 BN 也必须逐样本，可考虑在这些算子内部对子链做 per-sample 循环而不是让外部回退），每扩一个键就用 test_v3_train_batch 的参数化矩阵证明其 {1,2,3,4,8} 全绿。3) 降低回退节点反向重放的成本：候选是把逐样本前向的中间态缓存下来（当前只留了输出），或对回退节点整批走一次「逐样本前向 + 逐样本反向」而不再重放。4) 内存峰值 ×1.93 可优化：node_sample_out_ 改成惰性/按需。5) 质量轮请独立复跑：ctest 11 项、两指纹、test_v3_train_batch 的完整矩阵、bench 两档各 ≥1 次（同窗口），并核对 build\a1_batch\ 的四份 log 与 err。

# T8-2-A1-cpu-batchify-质量轮

生成时间：2026-12-13T15:21:23.156Z
> 会话：s-a23aabef5c

## 本轮目标
独立验收 A1（CPU 批维栈化）：自建 11 锚定目标 + v1 回归 + bench，自跑 loss 硬门两档 A/B、位级矩阵、BN 口径、回退计数、R1 门、v1 冻结与禁区、注释纪律、性能与内存。禁止复用实现轮证据。

## 变更文件
- 未改仓库任何源码/测试/CMake/手册/生产配置
- 仅新增 build\a1_qa\ 取证：qa_ab.ps1、qa_ab2.ps1、qa_ab_summary.txt、qa_{off,on}_run{1,2,3}.log/err、qa_test_v3_train_batch.log、qa_ctest_11.log、qa_ctest_v1.log、qa_f4.log、qa_test_dag_trainer.log、qa_exe_mtime.txt

## 关键决策
- A 语义等价：通过。loss 硬门自跑 6 次（3 对同窗 A/B）两档全部 36.2248；test_v3_train_batch 7/7 绿，前向矩阵 conv2d/silu/upsample/maxpool 在 n=1,2,3,4,8 全 0、反向 Parameter::grad 同 0；params_bitdiff=0、batch_loss_bitdiff=0、on_loss=off_loss=25.9957；batch=3 27.4608、batch=8 26.0438 两档 on/off 相等。用例代码审查：两臂各自 make_op(同 seed 20261213u) 是独立实例但同权重、确实跑了 N=n 一次 vs N=1 连续 n 次两种节拍；env 每次 getenv 无 static 缓存（train_session.cpp:89-95），同进程 _putenv_s 可切档，A/B 不是假绿。
- A 矩阵覆盖面：通过。前向/反向均覆盖 n∈{1,2,3,4,8}（含非 2 的幂 3、大于生产 batch 的 8）；反向确实比 Parameter::grad（run_bwd_row 取 pa[i]->grad() 展平），不是只看输出。实现轮检查点的矩阵数字与我自跑逐字一致。
- B 支持集『真白名单』：部分不成立（非阻塞）。①支持集常量与用例断言同源：support_set_matches_matrix 直接读生产 TrainBatchSupport 再断言 supports()，属自证循环，其证明力为零。②maxpool 键名错：table_["maxpool"]（train_session.cpp:126）与生产 op_key max_pool2d（builtin_registry.cpp:73、exec_plan.cpp:105、lower.cpp:60）不一致，全仓 grep 显示 "maxpool" 只出现在 train_session.cpp 与该用例里 ⇒ 该条目在生产永不命中（安全侧：恒回退），但『已被对拍证明』的说法对它不成立。③concat 在真网 4 个节点上原生批执行，但前向/反向矩阵的 keys 列表（test:541/586）不含 concat，无对拍行。④未发现按 n 写死的分支：grep == 4 / kBatch / batch_size==4 在生产路径 0 命中，生产按实际 batch_size 查支持集。
- B 回退计数非静默：通过。native+fallback 恒等于前向节点数；真网自跑 [v3-batch-evidence] batched=1 n=4 batch_calls=32 batch_native_nodes=20 batch_fallback_nodes=17（20+17=37），逐节点 batch_reason 非空（not_in_support_set:<key> / n_not_in_support_set）。注意：batch_reason 目前只有写、无任何读者（bench 只打印汇总行），『可读原因』是潜在能力而非已接线。
- C BN 口径：通过。批化路径下 BN 一律走通用切片回退，每次只吃 [1,C,H,W]，统计天然逐样本（batch_norm_operator.cpp 训练态 per_chan=N*spatial，N=1 即逐样本）。自跑 test_v3_trainer F4：batch4/4 样本 ⇒ forward 次数=1、BN running 更新=4,4；batch1/4 样本 ⇒ forward 次数=4、BN=4,4 —— 两档 EMA 次数都是 4，与逐样本一致。
- C 偏离裁定：接受（附一处需订正的证据归属）。理由：①语义同一（逐样本统计、EMA 次数不变，F4 已断言）；②比给共享算子加模式分支更安全：BN 是 v1 训练与 v1/v2/v3 推理共用算子，加第二条数值路径要重取 v1 整批语义，对数值零收益；③train.md §13.14.3 与 batch_norm_operator.md §6 都写清了差异与三条理由。但 train.md §13.14.6 把『46 条 bn-hash』说成『同一个小网同一次 8 样本训练』是错的：我按用例边界归因，46 条全部来自 forward_matrix(23)+backward_matrix(23) 两个算子级矩阵用例，trainer_batch_equals_per_sample 贡献 0 条 ⇒ 该段引用的证据与结论无关（结论本身由 F4 支撑，成立）。
- C restore_running_update_count：可接受。纯观测字段写入口，不改任何数值路径；grep 全仓只有 train_session.cpp:1186 一处在用（backward_batched 回放窗口内成对 snapshot/restore），v1 与推理零调用。
- D 回放等价性：CPU 路径成立。回退节点（batch_norm/c2f/sppf/detect_head）的前向在同一权重同一输入下确定性：c2f/sppf/detect_head 的 forward 无 RNG（c2f 仅 init_params 用 <random>）、仓库无 dropout 算子、conv2d/BN 纯确定性；回放输入取 slots_ 里的原激活切片（slice_dim0 复现 [1,C,H,W]，与逐样本前向同形），故回放态与原前向逐位相同。补偿完备性：快照覆盖 running_mean/running_var/running_update_count，未覆盖 pending_running_stats_/running_stats_host_ready_/gpu_* 缓冲——但这些只在 GPU 路径被置位，而批化路径完全不调 run_forward_node_gpu（forward_batch_driver 无 GPU 分派），CPU 下不可能被触碰。『净增 0』是真结论，但仅限 CPU 路径成立。
- D 风险登记（A2 前必须处理）：forward_batch/forward_batch_driver 完全绕过 GPU 路由，gpu_active_ 只用于失效 gpu_slots_；且 forward_batch 不像 forward_slots 那样重置 gpu_stats_ 的 fwd 计数。若 A2 直接开 device=RHI 跑批化，会静默全 CPU 计算而 gpu 计数陈旧 ⇒ 必须先把批化接进 GPU 分派或显式拒绝。
- E 门与回归：通过。R1 改登记落实：test_v3_train_profile 断言 forward/backward 的 calls*kBatch==kSamples、data/loss 的 calls==kSamples、step==kSamples/kBatch；test_v3_trainer F4 改为 a.forward_calls*4==4 / b.forward_calls*1==4。旧口径残留检索：tests 下 forward_calls 仅 test_train_loss_bridge:614/624 仍按『==nb』（逐样本 forward，未走批化，口径自洽不算残留）。
- E 自建自跑：ctest 11 项 100% passed（8.16 s），全部 exe 由我本轮重建（mtime 22:14-22:31，见 build\a1_qa\qa_exe_mtime.txt）。两 profile 指纹自跑同为 13099571715898345582、train_loss=23.6758、forward_rows=15；15=60/4 与 R1 口径改动自洽（12 样本/4 = 3 批 × 5 节点 = 15）。
- E v1 回归：test_checkpoint/test_yolov8_e2e/test_model_manager/test_bn_op 全 Passed；test_dag_trainer 11 例 10 过 1 红，红例唯一为 dag_trainer_fixture.run_injects_assigner_only_when_explicit（既有基线，无新增红）。
- E v1 冻结：本轮 0 改动。dag_trainer.h 7/1、dag_trainer.cpp 29/22 有脏项，但 mtime 均为 2026-12-11 21:05（早于本轮窗口 12-13 20:55~22:31），属 C11 per_sample_dump 历史脏项；loss/versioning/data 三处 numstat 全 0。
- E 禁区：本轮 0 改动。顶层 CMakeLists.txt 有 33/2 脏项但 mtime 2026-11-28 10:26（Vulkan T3 历史），cmake/ 最新 12-11 16:10、src/runtime 最新 12-10 22:56，均早于本轮窗口。
- E 注释纪律：通过。train_session.h/.cpp、trainer.cpp、test_v3_train_batch.cpp、bench_train_baseline.cpp 的注释内 ** 与反引号/围栏/emoji 命中 0；batch_norm_operator.h 有 4 行含 ** 但全部是 T8 一期既有注释（git diff 的 + 行中无 **），不属本轮。新 test_ 用 debug::test 且已注册 CTest（add_test + TIMEOUT 600）。
- F 性能与内存：方向与量级复现。我自跑 3 对同窗 A/B（同二进制、只切 env、每对 off 先 on 后）：off 596.4/177.3/164.3 s，on 497.5/217.5/210.8 s。第 1 对 off 被背景负载污染（java/Starward/多个 DSH 进程，off run1 wall 596 s 明显异常）故不采用；采用第 2、3 对：on/off = 217.5/177.3 = 1.23×、210.8/164.3 = 1.28×。内存峰值 WS：off 1024.6/1000.1/1021.3 MB，on 1888.2/1961.3/1956.6 MB ⇒ ×1.84~1.96。与实现轮 1.34×/×1.93 同向同量级（我略低），『批化净亏』结论成立。
- F 根因代码级依据：成立。conv2d 的 CPU 批执行是显式 for(n) 逐样本 im2col+gemm（conv2d_operator.cpp:486-517），批化只省每调用固定开销，GEMM 的 N 维仍是 out_spatial 而非 batch ⇒ 『小通道网摊不开』有代码依据；回退节点反向确实每批多做 N 次前向+N 次反向（train_session.cpp:1506-1557）⇒ 『净多一轮前向』有代码依据。
- F 窗口纪律：每次取数前查 msbuild/cl/link/cmake 均为 0；背景负载采样记录在 qa_ab_summary.txt（load 9%/15%/12%，但存在常驻高 CPU 进程 java/Starward/DSH 若干，第 1 对 off 被污染已作废）。
- 非阻塞缺陷①：node_sample_out_ 是死数据——只在 665/1277 清空、1411 写入，全仓无任何读取；而注释（train_session.h:370-372、train_session.cpp:1409-1410）声称它是『反向回放要用的逐样本前向缓存』，与实现不符（回放是从 slots_ 的输入切片重跑 forward）。它白占内存（是 ×1.93 峰值的一部分）且注释误导。
- 非阻塞缺陷②：batch_norm_operator.md 新增节编号撞车——文件里已有『## 6. 完整示例』（374 行）与『## 7. 常见问题』（438 行），新增节又叫『## 6. 批维栈化下的口径』（470 行），且目录未更新。
- 非阻塞缺陷③：test_v3_trainer 的 F4 不钉 env。我用 MYLIB_V3_TRAIN_BATCH=0 跑同一 exe，F4 立刻变红（forward 次数=4 而断言要求 *4==4），说明该用例的绿依赖环境未设该变量；CTest 下不设故为绿，但用例不 env-hermetic。

## 验证方式与结果
构建（build 工具，--config Release，每次前查 msbuild/cl/link/cmake=0）：mylib_ai_neural_network_v3_train + test_v3_train_batch + test_v3_train_profile(_off) + test_v3_trainer + test_train_loss_bridge + test_train_session + test_train_plan + test_onnx_roundtrip + test_onnx_export_multitask + test_op_parity_fusion + test_trainer_onnx_export + test_checkpoint/test_yolov8_e2e/test_model_manager/test_dag_trainer/test_bn_op + bench_train_baseline，全部链接成功（仅既有 C4530/LNK4075 告警）。

【loss 硬门】自跑 6 次（3 对）逐字：
  off run1 epoch_s=593.644 ms_per_image=4637.84 loss=36.2248
  on  run1 epoch_s=496.575 ms_per_image=3879.49 loss=36.2248
  off run2 epoch_s=176.668 ms_per_image=1380.22 loss=36.2248
  on  run2 epoch_s=216.912 ms_per_image=1694.63 loss=36.2248
  off run3 epoch_s=164.316 ms_per_image=1283.72 loss=36.2248
  on  run3 epoch_s=210.836 ms_per_image=1647.15 loss=36.2248
  ⇒ 两档恒等 36.2248，与历史恒等值一致。

【ctest 11】100% tests passed, 0 tests failed out of 11（8.16 s）。
【两指纹】test_v3_train_profile → [v3-train-profile][gate] outputs fnv1a64=13099571715898345582 train_loss=23.6758 forward_rows=15 backward_rows=15；_off → 同 13099571715898345582 / 23.6758。
【test_v3_train_batch 7/7】逐字：forward checked=25 supported_green=20；conv2d/silu/upsample/maxpool 全 0；batch_norm 0/512/768/1024/2048（max_abs 0/0.0287/0.0467/0.0781/0.1191）；反向 conv2d/silu/upsample/maxpool 全 0、batch_norm 0/8/7/7/7；[a1-batch] params_bitdiff=0 max_abs=0 batch_loss_bitdiff=0 on_loss=25.9957 off_loss=25.9957 on_fwd=2 off_fwd=8；[a1-batch-n] batch=3 27.4608/27.4608 native=4 fallback=1，batch=8 26.0438/26.0438 native=4 fallback=1；[a1-batch-r1] fwd=12/6/4/3/2；[a1-batch-fallback] native=4 fallback=1。
【BN 口径】F4 逐字：[trainer][F4] 样本=4 forward 次数=1 BN running 更新次数=4,4 steps=1；[trainer][F4] 样本=4 forward 次数=4 BN running 更新次数=4,4 steps=4。
【bn-hash 归因】default/env0/env1 三档都是 46 条；按用例边界归因：forward_matrix 23 + backward_matrix 23 = 46，trainer_batch_equals_per_sample 0 条。
【回退计数】真网自跑逐字：[v3-batch-evidence] batched=1 n=4 batch_calls=32 batch_native_nodes=20 batch_fallback_nodes=17 env_MYLIB_V3_TRAIN_BATCH=1；OFF 臂 batched=0 n=1 batch_calls=0 native=0 fallback=0。
【v1 回归】test_checkpoint/test_yolov8_e2e/test_model_manager/test_bn_op Passed；test_dag_trainer 11 ran / 10 passed / 1 failed = run_injects_assigner_only_when_explicit。
【内存峰值】off 1024.6/1000.1/1021.3 MB；on 1888.2/1961.3/1956.6 MB（×1.84~1.96）。
【key 名核对】grep -r "maxpool" 全仓命中仅 train_session.cpp:126 与 test_v3_train_batch.cpp 三处；生产 op_key 为 max_pool2d（builtin_registry.cpp:73、exec_plan.cpp:105、lower.cpp:60）。

## 未完成项
- 因看门狗到点（23:20）中断：未做『为 concat 补一行对拍』与『maxpool 键名订正后重跑矩阵』——这两项属实现侧整改，非本轮取证义务，但结论因此只能停在『concat 靠端到端 loss 恒等间接覆盖』。
- 未对回退节点回放做一次『强制非确定性注入』的反例实验（如人为让 forward 带随机）来验证快照/还原的兜底强度；只做了代码级确定性论证。
- 未在真网 batch=8/非 4 档跑端到端 loss 硬门（只在合成小网 batch=3/8 上验过位级相等）。
- 未核 GPU 路径（A2 范围，本轮本就未动）；但已登记『批化绕过 GPU 分派』这一 A2 前置风险。

## 遗留风险
（无）

## 下一步建议
1) 实现侧订正三处：train_session.cpp:126 的 table_[\"maxpool\"] 改 max_pool2d（并同步 test 的 key），或在 summary 里明确登记该条目为未接线；test_v3_train_batch 给 concat 补前向+反向矩阵行（否则『白名单只由对拍证明』对 concat 不成立）；train.md §13.14.6 把 46 条 bn-hash 的证据归属改为算子级矩阵、并改以 F4 为主证据。2) 删除或真正使用 node_sample_out_（当前是死数据 + 误导注释 + 内存白占）。3) batch_norm_operator.md 新增节改编号（现与既有 §6 撞车）并更新目录。4) test_v3_trainer F4 显式钉 env=1（或在用例开头 _putenv_s 设 1 再恢复），使其 env-hermetic。5) A2 开工前必须先决定：批化路径接 GPU 分派，或显式拒绝 device=RHI 下的批化（当前静默全 CPU + gpu 计数不重置）。

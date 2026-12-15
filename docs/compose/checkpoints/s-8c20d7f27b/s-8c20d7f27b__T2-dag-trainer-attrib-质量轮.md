# T2-dag-trainer-attrib-质量轮

生成时间：2026-12-12T03:39:31.876Z
> 会话：s-8c20d7f27b

## 本轮目标
动态复跑 T2 新用例 test_train_loss_bridge（自跑读数，不复用实现者数字）、回归三套、并对 test_dag_trainer 的 run_injects_assigner_only_when_explicit 做独立归因（三选一：T2 引入 / 基线既有 / 环境性）

## 变更文件
- （本轮不改源码/测试/CMake/手册，仅写入本 checkpoint）

## 关键决策
- test_train_loss_bridge 独立复跑 5/5 通过，读数与实现者自述逐项一致（loss/dPred/param_grad bit-diff 全 0、max_abs=0、max_rel=0、assign=3/3 与 1、batch_wsum_sum/batch_num_pos_sum 6/3、V3TR1014 超欠尺寸两分支命中），无分歧
- 回归改用锚定正则 ^(test_train_session|test_train_plan|test_yolov8_loss)$ 取 3/3；brief 字面正则会误配 2 个从未构建的已配置目标（#68/#144），若照抄会伪红
- test_dag_trainer 判为 (b) 基线既有：不链 v3 train 库 + 测试文件零 diff + 失败输入全在 HEAD 内容 + Y==Z 是配置等价断言（operators 脏改动无法解释）
- 621/907 两例判为 (c) 环境性：TMP/TEMP 重定向后消失且三数值不变
- C1「冻结路径零 diff」字面在基线即已不成立（dag_trainer.cpp/.h 为开工前既有 M），不能作为 T2 的违规项，但需上级裁定是否接受该口径

## 验证方式与结果
独立复跑（本机 2026-12-12 11:36-11:58，先 Get-Process msbuild,cl,link,cmake 确认无活跃构建，单目标串行；构建经 build 工具执行）：
1) cmake --build build --config Release --target test_train_loss_bridge → 成功，mylib_ai_neural_network_v3_train.lib + build/tests/Release/neural_network/test_train_loss_bridge.exe（LNK4075 为既有 LTCG 告警）。
2) 直接跑 exe：5 tests ran / [ PASSED ] 5 / exit 0。原始打印真值：config_keys nc=4 reg_max=16 block_order=cls_first scale_sizes=4x4,2x2,1x1 denom_scope=batch assigner_type=cqglw_taa pred_size=1428 weights=7.5/0.5/1.5；synthetic_batch loss bit-diff=0 dPred bit-diff=0 batch_wsum_sum=6(bit-diff=0) batch_num_pos_sum=6(bit-diff=0) assign=3/3 param_grad bit-diff=0 params=4 total_loss=115.261；real_det gt_boxes=3 loss=33.7867 loss bit-diff=0 dPred bit-diff=0 max_abs=0 max_rel=0 batch_wsum_sum=3 batch_num_pos_sum=3 assign=1 param_grad bit-diff=0；inject_dpred_size_guard 欠尺寸⇒V3TR1014 期望1428 实际1427 / 超尺寸⇒V3TR1014 期望1428 实际1429 / 正确尺寸接受；protocol_state 未开批提交、pass1 未收尾取梯度、重复取同一样本梯度、样本梯度未取完关批⇒V3TR1017；pred 1407≠1428、target 非[N,5]⇒V3TR1018；loss.type 空 / mse⇒V3TR1015；det value 名空⇒V3TR1016。
3) ctest --test-dir build -C Release -R "test_train_loss_bridge" --output-on-failure → 1/1 Passed（#197，0.62s，0 failed）。
4) 回归 ctest -R "^(test_train_session|test_train_plan|test_yolov8_loss)$" --output-on-failure → 3/3 Passed（#67 2.72s、#179 0.20s、#196 0.40s，0 failed）。注意：brief 字面正则 "test_train_session|test_train_plan|test_yolov8_loss" 会额外命中 #68 test_yolov8_loss_targeted 与 #144 test_yolov8_loss_multigt_dose（ctest -N 已配置但 exe 从未构建），故用锚定正则。
5) ctest -R "^test_dag_trainer$" 连跑 2 次 + 直接跑 exe 1 次 = 3 次读数完全一致：11 tests ran / 8 passed / 3 failed（确定性，非偶发）。失败明细：① tail_parameterless_op_updates_upstream_params @test_dag_trainer.cpp:621 ckpt_guard.ok()=false；② export_onnx_embeds_config_and_parent_edges @:907 out_guard.ok()=false；③ run_injects_assigner_only_when_explicit @:806 loss_y==loss_z=false，打印 [R2-C] X(task_aligned)=26.0384 Z(cqglw)=26.7288 Y(显式覆盖→cqglw)=25.986。
6) TMP/TEMP 重定向到 build\tmp_probe 后重跑同一 exe → 10 passed / 1 failed，只剩 run_injects_assigner_only_when_explicit，且三数值一字不变 ⇒ 621/907 两例为环境性（%TEMP% 下 create_directories 失败），806 例与环境无关。
7) 归因证据链：(a) test_dag_trainer.md 目标 DEPENDS 仅 ai_neural_network/debug_test/parser（tests/ai/neural_network/CMakeLists.txt 已 grep 确认），不链 mylib_ai_neural_network_v3_train ⇒ 结构上取不到 T2 的 loss_bridge 代码；(b) test_dag_trainer.cpp git diff 0 行、mtime 2026-10-18 22:13:17；(c) Y==Z 断言引入于提交 0ac2f025，其后 cqglw_taa_assigner.cpp 被 4 条已提交改动动过（含 4c47b445「配置键表归位」、e44c3204「configure 同容器边界」）；(d) src/AI/neural_network/training/cqglw_taa_assigner.{cpp,h} git diff 为空（CLEAN），injection 代码在 dag_trainer.cpp:594-615，不落在任何脏 hunk（脏 hunk 仅 2705/2916/3265/3555 的 per_sample_dump 可视化）；(e) 失败是配置等价断言而非数值断言，Y/Z 同 seed 同算子 ⇒ operators/ 脏改动（conv2d/c2f/sppf/batch_norm/conv_bn_silu/detect_head/intraop_scheduler 共 7 个 M）不能解释 Y≠Z。结论：基线既有（committed-HEAD 的二次 setup 累积语义与测试期望不符），非 T2 引入，未能归因到具体脏文件。
8) 范围核对：git status --porcelain = 562 条（baseline 556），逐条集合比对后基线之外仅 6 条且全部为新增未跟踪文件：T1 三件（include/AI/neural_network/v3/run/train_session.h、src/AI/neural_network/v3/run/train_session.cpp、tests/ai/neural_network/v3/test_train_session.cpp）+ T2 三件（include/AI/neural_network/v3/train/loss_bridge.h、src/AI/neural_network/v3/train/loss_bridge.cpp、tests/ai/neural_network/v3/test_train_loss_bridge.cpp）；无「不该出现」的条目，build/ 产物 0 条泄漏（git status -- build = 0）。
9) numstat：src/AI/neural_network/CMakeLists.txt 15/0（0 删除；其中 T5 pose_head 3 行 + 他谱系 T2 profile_layer 4 行 + 本谱系 T1 train_session 4 行 + 本 T2 loss_bridge 4 行）；tests/ai/neural_network/CMakeLists.txt 367/129，125 条非空删除行 100% 在同 diff 内重新加回（missing_in_add=0），且该文件在 baseline 快照中已为 " M" ⇒ 属基线既有块重排；T2 实际只在文件末尾追加 28 行 test_train_loss_bridge 块。
10) 冻结路径（C1）：yolov8_loss.h/.cpp、checkpoint_io.cpp/.h、detect_dataset.cpp/.h 全部 CLEAN；但 dag_trainer.cpp = 29/22、include/.../training/dag_trainer.h = 7/1 不为空，两者在 baseline 快照中均已是 " M" ⇒ C1 字面「零 diff」在开工前即已不成立，非 T2 所为；且其 diff 内容仅为 C11 per_sample_dump 可视化开关，不触 assigner/loss。train_session.cpp/.h 是本谱系未跟踪新文件（git ls-files 报 not known to git），无法给 git diff；已定向核验 T2 所称补充在位：src/AI/neural_network/v3/run/train_session.cpp:496-509 静态槽尺寸校验（!dynamic 时 grad.size() != count ⇒ V3TR1014「dPred 尺寸与梯度槽容量不符」），动态轴槽口径不变，文件 mtime 2026-12-12 10:54:41（晚于 T1 checkpoint 10:49）。

## 未完成项
（无）

## 遗留风险
- test_dag_trainer 在本工作区仍为红（1 项确定性失败），C1「v1 回归全绿」字面未达标；若上级不接受「基线既有」豁免，则该目标必须先修 v1（training/cqglw_taa_assigner 的二次 setup 累积语义或测试期望），而 C1 同时禁止 T2 动 v1 ⇒ 死锁需上级裁定
- 未能用构建 HEAD 版本的方式实证该失败在开工前即为红（需 stash/checkout，属禁止的源码变更），归因为结构性推断而非实验复现
- dag_trainer.cpp/.h 的 29/22 与 7/1 脏改动使「冻结路径零 diff」无法自证清白，只能靠 baseline 快照证明其在开工前已脏
- train_session.cpp 未纳入 git，T2 对其的改动不可审计为 diff，仅能靠注释与代码在位核验，无法排除同轮其它改动
- test_yolov8_loss_targeted / test_yolov8_loss_multigt_dose 已注册但 exe 从未构建，任何宽正则 ctest 回归都会把它们记成失败，后续验收须用锚定正则或先补构建

## 下一步建议
上级裁定 test_dag_trainer 归属：① 接受「基线既有、非 T2」结论并豁免 C1 该套件，或 ② 另开 v1 修复轮（cqglw_taa_assigner 二次 setup 累积语义 / 该用例期望），或 ③ 以 HEAD 基线构建实证红状态（需用户批准 stash）。T3 可直接用 test_train_loss_bridge 的 A/B/C 段节拍，但须注意 nc 不能取 auto。

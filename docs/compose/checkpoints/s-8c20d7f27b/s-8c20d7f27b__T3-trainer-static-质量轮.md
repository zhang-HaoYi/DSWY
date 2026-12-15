# T3-trainer-static-质量轮

生成时间：2026-12-12T04:11:50.351Z
> 会话：s-8c20d7f27b

## 本轮目标
T3 质量轮 A（静态验收）：只读复核 trainer.h/trainer.cpp/test_v3_trainer.cpp 与 v1 dag_trainer.cpp、loss_bridge.h、compile/train_plan、手册 §13，对 10 条判定项逐条给 路径:行号 结论，不构建不跑测试

## 变更文件
- 只读验收，未修改任何文件；新增记录在本检查点

## 关键决策
- 判定项的阻塞条件（写死网络 / 改共享 IR 影响 infer plan_hash）均未命中：nc/reg_max 必取配置、strides 与 branch_depth 缺省镜像算子契约默认、形状补声明只作用于 trainer 局部 Ir
- 把「与 v1 单步参数梯度非位级相同」判为结构性事实而非豁免借口：v1 det 一次整批反向 vs v3 逐样本顺序累加，分组不同 ⇒ 位级不可达；建议改登记 nb=1 位级 + nb>1 容差读数
- 新增阻塞项归因于 T7 的 train_plan/compile（前向复用 infer 变体），但 T3 是生产入口且未拒绝未披露，故在 T3 质量轮判阻塞并给出两条可落地修法

## 验证方式与结果
只读静态核对（无构建、无测试）。关键证据：trainer.cpp:270-306 nc/reg_max/in_channels_list 必取 detect_head 参数、strides/branch_depth 缺省与 detect_head_operator.cpp:263,277 契约默认一致且手册 train.md:571 已写明（非写死网络）；trainer.cpp:87-119/315-328 nc=auto 优先 class_names、DetectDataset 兜底、nc<=0 与 0/负整数一律 V3TR1020；形状补声明在 local Ir（trainer.cpp:347,408-420），未改共享 IR/未动 compile infer 分支；load_checkpoint 的 exact_resume 拒绝在 staged 全量校验后、应用参数前（trainer.cpp:1113-1118 vs 1120-1124），有状态优化器拒绝更早（1063-1074）；裁剪在 optimizer.cpp:70 step 首部、LR 在 epoch 起点（trainer.cpp:681 对 dag_trainer.cpp:2106）、zero_grad 在 step 后（788-794 对 2580-2586）、1/nb 由 LossBridge 承担（loss_bridge.cpp:266,385 对 dag_trainer.cpp:2352-2353,2474-2477）；A/B/C 与 loss_bridge.h:7-11 契约逐段对应，finish_pass1 校验提交数（337-342）、pass2 校验顺序与重复（356-367），两次 forward 未合并（710/745）；参数梯度累加顺序：v1 det 是整批一次反向（dag_trainer.cpp:2474-2477），v3 是逐样本顺序累加（trainer.cpp:744-780），分组不同故位级相同不可达；错误码常量 trainer.h:102-109 与手册 649-656 逐字一致，三文件 throw=0；注释 token 反引号/围栏/emoji 全 0，** 仅 test:805 char** argv。阻塞项（1 个）：训练前向在算子 eval 态——train_plan.cpp:68-71 以 infer 变体编译前向 ⇒ compile.cpp:941-943 对全部算子 set_training(false)，train_plan.cpp:78 只改 variant，src/AI/neural_network/v3 全域再无 set_training(true)，TrainSession 直接跑 plan.operators（train_session.cpp:267-292），BN 的 training_ 只读不写（batch_norm_operator.cpp:254/297/459/1276）、dropout 依赖 training_（attention_operator.cpp:474）；v1 训练为训练态（dag_trainer.cpp:2133「整批一次前向（标准 BN 语义）」），Trainer（trainer.cpp:212-341）不拒绝含 BN 配置、§13 与头注未登记。

## 未完成项
- 阻塞项 B1 未修：含 batch_norm / conv_bn_silu / attention 的网络在 v3 训练里按 eval 态前向（BN running 统计冻结且永不更新、dropout 关闭），需二选一：A) train 变体恢复 set_training(true) 并补含 BN 小网对拍用例；B) Trainer::init 确定性拒绝该类配置并把能力边界写进头注与 §13.6
- 缺陷 D1 未修：手册 train.md:649 把「画布不能被 stride 整除」归到 V3TR1019，代码为 V3TR1020（trainer.cpp:300-305）；1019 行还应剔除该条，1020 行补「strides 必须全正 / 画布不被 stride 整除」
- 缺陷 D4 未修：手册 13.4 写「样本序 memcmp 一致」，实际用例比较的是 stub 编码下标（test_v3_trainer.cpp:342-353），措辞强于证据
- 缺口 D5：C 段重新前向后无「同输入两次前向输出位级相同」断言（文档声称确定性复算，无断言保护）
- 缺口 D6/同根因：evaluate_val 只切 Yolov8Loss 的 eval_mode（trainer.cpp:901-906），v1 还置 inference_mode_ 与算子 eval 守卫（dag_trainer.cpp:3119-3123）；v3 算子侧无 eval 态可切

## 遗留风险
- B1 若按方案 B（拒绝）处理，则「配置驱动真实 YOLOv8 配置训练」在 T3 阶段仍不可用，需用户明确接受范围收窄
- B1 若按方案 A（恢复训练态）处理，逐样本前向下的 BN 批统计只有 1 个样本（与 v1 整批 BN 语义仍不同），需连同「逐样本前向」这条已登记设计一起重新裁定 BN 口径
- 真实数据取证（24.8092→20.7193 / 26.8809→21.7083）用的是 conv2d-only 小网（test_v3_trainer.cpp:58-68），不含 BN，因此该读数不能证明生产形状配置可训练

## 下一步建议
1) 先裁定 B1（恢复训练态或确定性拒绝+登记），它是含 BN 真实配置能否训练的分水岭；2) 修复轮顺手改 D1（手册错误码归属）、D4（措辞）、D3（检查点行数：trainer.cpp 实 1146 行、trainer.h 280 行，检查点写「约 900 / 279」）；3) 参数梯度不做位级门，改补 nb=1 位级对拍 + nb>1 登记 max_abs 读数；4) 等 B 的动态复跑读数后与静态结论合并出 verdict

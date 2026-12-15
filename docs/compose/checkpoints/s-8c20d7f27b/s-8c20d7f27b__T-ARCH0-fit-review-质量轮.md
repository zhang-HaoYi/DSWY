# T-ARCH0-fit-review-质量轮

生成时间：2026-12-12T04:41:01.770Z
> 会话：s-8c20d7f27b

## 本轮目标
架构贴合度质量轮（只读）：审查 T1 TrainSession / T2 LossBridge / T3 Trainer 三处接线，逐项判定「v1 形制且在 v3 下成立」还是「v1 形制但与 v3 架构不贴（给出 v3 原生接法与代价）」，产出六问判定 + 整改清单，不写代码。约束前提：用户裁定「v3 不需完全对齐 v1，要训练效果对齐，允许贴合自身设计，否则结构臃肿」，故不得提议批量栈化/网络级 batch 维。任务号按工具守卫从 ARCH 归一为 T-ARCH0。

## 变更文件
- 无代码/测试/手册改动（只读轮）。读取清单：include/AI/neural_network/v3/run/train_session.h、src/.../run/train_session.cpp（240-369、415-474、520-663）、include/.../train/loss_bridge.h、include/.../train/train_plan.h、include/.../train/trainer.h、src/.../train/trainer.cpp（160-204、505-574、655-704、700-849、962-1026）、src/.../train/train_plan.cpp（grep 命中）、include/AI/neural_network/training/dag_trainer.h（20-94 TrainConfig 字段面）、src/AI/neural_network/loss/yolov8_loss.cpp（batch 分母消费点 1107-1145、1325-1326、1388-1415）、src/AI/neural_network/operators/batch_norm_operator.cpp（254/297-300）、conv_bn_silu_operator.cpp（286-295）、docs/compose/plans/2026-12-12-v3执行器train变体生产化.md、STANDARDS.md、%TEMP%/dsh-checkpoints/s-8c20d7f27b 的 T3 四份检查点（避免与既有 F1-F5/B1 重复计数）

## 关键决策
- Q1 每样本两遍前向 = 保留。不是 v1 形制残留：卡点是 (a) 算子前向缓存单样本私有（conv2d cached_input_/cached_col_ 与 conv_bn_silu 训练态子链，train_session.h:31-37），一次前向只配一次反向；(b) 激活保活需 nb 份 plan 槽 = 用户明令禁止的批量栈化，且 forward 每次重置 slots_（train_session.cpp:251）。唯一能砍掉一次前向的路径是改动批分母口径（见 X3），不是保活激活。
- Q1 新发现（本轮最重要，此前各轮未登记）：A 段前向与 C 段前向都在训练态，BN running 统计每批被更新 2nb 次而非设计的 nb 次（batch_norm_operator.cpp:297-300 在 forward 内做 EMA；train_plan.cpp:105 全域 set_training(true)）。BN momentum=0.1 时 running 统计的 EMA 窗口从约 10 个样本缩到约 5 个，直接污染 val_loss 与后续导出模型的统计口径，属两遍前向的隐性语义代价。
- Q2 四段式 = 保留（在 denom_scope=batch 前提下是批分母协议的最小形态）；可选的单遍改造（denom_scope=sample）降为待用户裁定项 X3，因为它改的是 loss 归一化语义，不是 v3 架构贴合问题。
- Q3 前提需要纠正：Parameter::grad 与 plan 的 grad/<value> 槽不是冗余双轨——前者是参数梯度（优化器唯一消费端，共享算子契约），后者是值梯度 dL/dvalue（反向链中间量），两者是不同的量。真正的冗余是 Trainer 的 param_grad_acc_ 全参数梯度副本 + 每样本 acc[k]+=g[k] 搬运 + 批末写回（trainer.cpp:519-525 / 794-806 / 810-813），建议改造为在 Parameter::grad 原地累加（TrainSession 增加梯度保留策略，默认保持现有清零语义以护住 T1 位级对拍）。
- Q4 = 改造。trainer.h:107 为 13 个字段语义引入 v1 training/dag_trainer.h（TrainConfig 含 NMSConfig/autocast/assigner_params/可视化等约 40 字段），并把 loss_registry.h 必须先包含的隐式包含序契约带进 v3 公共头（trainer.h:104-106）。v3 侧已有同名 TrainOptions（train_plan.h:37-45）且其 optimizer/lr/momentum/weight_decay 与 TrainBinding（train_plan.h:64-71）三重重复，合并成一处是净结构减少。建议与 T5 合并执行。
- Q5 = 保留为调试态，零代码改动，只改文档口径。理由：已在 epoch 循环内接线（trainer.cpp:887-892 按 save_every 落盘）、约 200 行自包含、且 exact_resume=false + note 正是 T3 质量门「明确写出不支持位精确续训的有状态部分」的交付证据；ONNX 不含 steps/lr/优化器元数据，与检查点不是重复通道。
- Q6 = 待取证（倾向删除）。真实 yolov8 图是近线性链且算子已融合（conv_bn_silu/c2f/sppf/detect_head），池内又必须 intraop_subtask_scope(0)，节点级并行几乎无独立节点可跑且每层多一次 submit+等待；建议 T6 顺带打一条 pool 读数（成本约 0，exec_mode 已可切），不快于 driver 即删。
- read-only 核验：本轮只执行 read/grep/Select-String，未做任何写操作，未派子代理（深度已到 1 的上限），未构建未跑测试。

## 验证方式与结果
未构建、未跑测试（本轮职责为只读架构审查，复跑由另一代理负责）。已完成的核验：T1/T2/T3 的接线事实逐条回到源码行核对（slots_ 每次 forward 重置 train_session.cpp:251；clear_grads 同时清参数梯度 421-427；backward 结束置 forward_done_=false 642；A/B/C 三段 trainer.cpp:736-807；参数梯度累加与写回 794-806/810-813；batch 分母在 gradient 侧只作标量除数 yolov8_loss.cpp:1394/1405；BN 训练态在 forward 内 EMA batch_norm_operator.cpp:297-300）；与 T3 既有四份检查点比对后确认 BN 双倍更新、param_grad_acc_ 冗余、v1 头依赖三项在本谱系内均未被登记过。

## 未完成项
- X3 单遍形态未取证：需要 (1) 用户对 denom_scope=sample 的裁定，(2) 3 epoch loss 曲线 A/B 读数（batch 分母 vs sample 分母），(3) sample 口径下 assign 调用次数与 loss 读数口径的重新登记（现 T2 质量门以 batch_wsum_sum/batch_num_pos_sum 与 v1 同值为门，sample 口径下该门失效）。
- X4 pool 形态未取证：缺真实 conv 网络 driver vs pool 的同口径读数（现只有合成小图的位级对拍 test_train_session.cpp:338/464）。
- X1 的可行修法未定：Operator 基类加统计更新开关 vs 裁定接受并登记，两条路的代价未做工时估计。
- Q1 的「一次前向保活」定量上限未给实测数：需 T6 先出 forward/backward/loss/optimizer 四段 ms 占比，才能把 -22%~-25% 的口径换成读数。

## 遗留风险
- X1（BN running 双倍更新）若按「加统计更新开关」修，会触碰共享算子基类与 v1 冻结红线（C1）：开关默认必须为开，且 v1 训练回归须全绿；替代方案是裁定接受并登记，但那样 val_loss 口径与导出模型的统计时间常数仍是设计值的 2 倍。
- X3（单遍/denom_scope=sample）会改变 v1 Yolov8Loss 的批归一化语义，与原 C2 位级门冲突；需用户裁定 + 不少于 3 epoch 的 loss 曲线 A/B 取证，不能凭理论省 25% 就改。
- 两遍前向的正确性前提是「C 段重算与 A 段位级相同」（现由 test_v3_trainer 的 c_segment_reforward_bitwise 护住）。该前提只在图内无随机算子时成立：若将来训练图接入 attention/dropout（attention_operator.cpp:474 依赖 training_ 决定 dropout），A/C 两段会取不同 RNG，pass1 的 dPred 与 C 段激活静默错配，梯度错但无任何断言能发现。
- 本轮的量化收益全部是按 T6 待测读数折算的口径（forward/backward/loss/optimizer 四阶段 ms 占比），不是实测值；T6 未出读数前不得当成已证实的加速。
- 工作树有 500+ 项未提交并行改动，基线判断只能靠 git status 逐路径核对；本轮只读，未引入新改动。

## 下一步建议
1) 父会话把 X1（BN running 双倍更新）与 X3（单遍口径）提交用户裁决——前者是训练效果门的正确性问题，后者是语义变更，两者都不能由子代理自行定。2) T6 开工时在原有四阶段计时之外补三件事：pool 形态一条读数、A 段/C 段前向耗时分别打点、参数梯度搬运（794-806/810-813）单独计时，这三条直接决定 X2/X4/X6 的收益能否落地。3) X5（v3 自有 TrainOptions + 切断 dag_trainer.h）建议并入 T5 一并做，因为 T5 本来就要写 v1 TrainConfig 到 v3 配置的字段映射，分开做等于写两遍。4) 手册 train.md §13.2（两次前向的由来）需补两句：为什么不允许改成激活保活（算子缓存单样本私有）、以及 BN running 每批更新次数的实际口径，否则后来者会按 v1 形制去栈化。

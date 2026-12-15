# T5-decouple-v1-header-修复轮

生成时间：2026-12-12T08:22:30.859Z
> 会话：s-8c20d7f27b

## 本轮目标
X5 架构轮：v3 公共头不再依赖 v1 训练头（dag_trainer.h），TrainOptions 内聚训练循环字段并与 TrainBinding 合并成一份，结构净减少；构建绿且 test_v3_trainer 读数不退化。

## 变更文件
- include/AI/neural_network/v3/train/train_plan.h：TrainOptions 补 13 个训练循环字段（epochs/batch_size/seed/device/max_grad_norm/lr_scheduler_type/warmup_epochs/warmup_lr/final_lr/log_every/save_every/checkpoint_dir/log/evaluate_val）+ 派生位 stateful；删除多余结构 TrainBinding 与其未用字段 param_owners；TrainPlan 由 binding 改为 options（92→103 行）
- src/AI/neural_network/v3/train/train_plan.cpp：优化器绑定段由「逐字段抄到 TrainBinding + param_owners 收集」压成 options 整体赋值 + stateful 派生（327→319 行）
- src/AI/neural_network/v3/train/train_runner.cpp：plan_.binding.* → plan_.options.*（6 处），无逻辑变化
- include/AI/neural_network/v3/train/trainer.h：删除 dag_trainer.h 的 include 与 3 行包含序契约注释；TrainerOptions.train 改持 TrainOptions；删掉与 TrainOptions 重复的 log / evaluate_val；sample_scope_train_config() 返回 TrainOptions；create() 参数改 const TrainOptions&；cfg_ 成员改 TrainOptions（317→311 行）
- src/AI/neural_network/v3/train/trainer.cpp：cfg_ 字段改名（learning_rate→lr）与 opts_.train.*→cfg_.*、opts_.log/opts_.evaluate_val→cfg_.log/cfg_.evaluate_val；删除 5 行 topts 逐字段拷贝，compile_train 直接吃 cfg_；v1 Optimizer/LRScheduler 仍是 float 接口，进组件前显式 static_cast（1115→1113 行）
- tests/ai/neural_network/v3/test_v3_trainer.cpp：make_train_cfg 改产 v3 TrainOptions（learning_rate→lr，字面量去 f 后缀）；make_opts 的 log/evaluate_val 迁到 opts.train；新增 make_v1_cfg 供 F5 对照臂驱动 v1 DAGTrainer；hist[1].lr 断言加 static_cast<float>；包含序注释改指本测试自身（1448 行）
- tests/ai/neural_network/v3/probe/t17_lr_sweep.cpp：base_cfg 改产 TrainOptions，opts.log/opts.evaluate_val→opts.train.*，删去不再使用的 v1train 命名空间别名
- docs/开发手册/ai/neural_network/v3/train.md：写明 v3 自带 TrainOptions、不依赖 v1 训练头；13.1 表与 13.3/13.7 的 learning_rate 字段名同步为 lr

## 关键决策
- 合并方向选「TrainOptions 吸收 TrainBinding」而不是反过来：TrainOptions 是既有公共入参，TrainPlan 直接持一份，调用侧零新增结构
- param_owners 只有写没有读（全仓 grep 仅 train_plan.cpp:319 一处 push_back），随 TrainBinding 一起删除，不留死字段
- TrainOptions 数值字段用 double（沿用既有 lr 类型），进 v1 Optimizer/LRScheduler 的 float 配置处显式收窄，避免静默隐式转换
- exec_mode 保留在 TrainerOptions：train_plan.h 不能包含 run/train_session.h（后者反向包含它），且执行形态不是 v1 TrainConfig 的字段语义
- 缺省值一律对齐 v1 TrainConfig（momentum 0.937 / weight_decay 0.0005 / max_grad_norm 10 / cosine / warmup 3 等），保证调用方不显式配置时行为不变
- 测试侧仍需 v1：F5 对拍要驱动 v1 DAGTrainer，故 make_v1_cfg 留在测试里，v3 生产头不再引该头

## 验证方式与结果
grep dag_trainer.h 于 include/AI/neural_network/v3 命中 0；cmake --build build --config Release 对 test_v3_trainer / test_train_plan / test_train_session / test_train_loss_bridge / t17_lr_sweep 全绿（含三次分步编译：合并结构后 → 改 trainer.h/cpp 后编生产库 → 测试/探针）；ctest -R 锚定四测试 100% passed 4/4；test_v3_trainer 直接跑 12/12 PASSED，读数与改前逐字相同：真实数据 3 epoch 24.3028/20.6136/18.4932（val 22.0782/19.6231/18.7192）、首末批 26.8809→18.8197；同 seed max_abs=0 params_bit_equal=1 首末值 28.3273→22.9764；F4 forward_calls=4==样本 4、BN running 更新 4,4==样本 4；合成 4 epoch 26.6447→22.3116；git diff --numstat -- src/AI/neural_network/training/ include/AI/neural_network/training/ 仍为 7/1 与 29/22（与改前一致，v1 冻结路径零改动）。

## 未完成项
- trainer.h 对 v1 组件头（optimizer.h / lr_scheduler.h）的依赖仍在，若要连组件接口也前置声明化，需把 ~Trainer 外置定义，属独立小任务
- t17_lr_sweep 已改并定向编译通过，但它 EXCLUDE_FROM_ALL 不进 ctest，未做运行取证（与改动无关，纯配置构造迁移）

## 遗留风险
- TrainOptions 现在同时承担编译期输入与计划随存配置，TrainPlan 内会带上 epochs 等执行期不读的字段（仅值，无额外堆分配）；若后续要做计划序列化需明确哪些字段进 hash
- trainer.h 仍包含 v1 组件接口 training/optimizer.h 与 training/lr_scheduler.h（unique_ptr 成员需完整类型）；彻底摘除要外置析构 + 前置声明，净行数基本持平，本轮未做

## 下一步建议
质量轮独立复跑锚定四测试 + grep 验收，并核对 train.md 与 train_plan.h 的字段表是否一致。

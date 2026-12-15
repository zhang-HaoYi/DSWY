# T3-trainer-fix-修复轮

生成时间：2026-12-12T04:37:31.707Z
> 会话：s-8c20d7f27b

## 本轮目标
只闭环质量轮 A/B 指出的 5 项（F1 训练态、F2 验证 eval 复原、F3 错误码归属、F4 措辞+缺失断言、F5 参数梯度口径证据），按用户裁定「v3 不做批量栈化、允许贴合自身设计」执行；不碰 v3/compile/** 与 v1 冻结路径。

## 变更文件
- src/AI/neural_network/v3/train/train_plan.cpp（+28/-0）：F1。compile_train 派生完 plan（variant=train）后对全部前向算子 set_training(true)，位置选在计划的归属处（与 compile.cpp:941-943 的「infer plan ⇒ eval」对称，变体语义编进计划，执行体不再依赖调用方切模式；算子实例按计划私有 ⇒ 不污染 infer 计划；幂等）。头注释同时写明「v3 逐样本前向 ⇒ BN batch 统计来自单样本，与 v1 整批统计是设计差异不是缺陷」。
- src/AI/neural_network/v3/train/trainer.cpp（F2）：EvalModeGuard 扩为 enter_eval/restore——进入时 Yolov8Loss::set_eval_mode(true) + 计划前向算子整表 set_training(false)，析构（含任何早退）时先恢复算子训练态再关损失 eval 门；evaluate_val 改用该守卫。
- include/AI/neural_network/v3/train/trainer.h：头注释新增「训练态口径（F1/F2）」段（训练态归属、BN 单样本设计差异、用户裁定、参数梯度 nb 分档对拍口径）；V3TR1020 错误码描述补 reg_max/in_channels_list/strides 非正与画布不能被 stride 整除。
- tests/ai/neural_network/v3/test_v3_trainer.cpp（8 → 12 个用例，+4 用例 + 取证辅助）：新增 make_bn_net/collect_bn_probes/snapshot_bns/compare_flat 等辅助，以及 bn_training_mode_updates_running_stats（F1）、val_switches_eval_and_restores_training（F2）、c_segment_reforward_bitwise（F4）、param_grad_parity_vs_v1_by_batch_size（F5，v1 侧经 DAGTrainer 检查点 + CheckpointIO::load_into 回填读数）。
- docs/开发手册/ai/neural_network/v3/train.md（+383/-4，含 T3 实现轮既有未提交段落）：§13.1 补训练态口径与 strides/画布校验归属；§13.2 补 C 段重新前向的位级断言读数；§13.3 用 F5 三档读数表替换「批内累加顺序不同、非位级对拍项」的含糊表述；§13.4 把「样本序 memcmp 一致」改为「stub 编码样本下标逐项相同、mismatches=0」；§13.5 补 val 切 eval 并复原的取值口径；§13.7 错误码全表核对修正（1019 剔除「画布不能被 stride 整除」、1020 补「strides 必须全正 / 画布不能被 stride 整除 / in_channels_list 含非正值」、1022/1023/1025 补实际分支）；§13.8 补 4 条新用例的实测读数。
- docs/开发手册/ai/neural_network/v3/compile.md（+1 句）：P8 变体语义段补注「compile_train 先按 infer 编译再派生，故派生后显式反置训练态；本段只描述 compile() 自身行为」。

## 关键决策
- F1 置训练态的位置选 compile_train（计划的归属处）而非 TrainSession 构造期：变体语义与 P8 的 variant/backward_order 同层；构造函数会因「一个 plan 建两个 session」的先后顺序影响算子态。
- F1 的验收网用独立 batch_norm（stem 后 + p5 后各一个），不用 conv_bn_silu：后者推理态走融合单 pass、不产出子链反向缓存（conv_bn_silu_operator.cpp:612-620 明确拒绝），eval 态跑训练步的对照臂不可达；train.md §13.8 已写明该取舍。
- F5 不设 nb=1 位级门：实测 472/3758 元素差 1~2 ULP（max_abs=5.96e-08），「nb=1 即位级相同」被实测否证（v1 DAG 路由整批一次反向 vs v3 plan 槽逐样本反向）。按「登记读数」交付，并把该结论写进手册 §13.3 与检查点，不用「非位级」含糊表述。
- F5 的 v1 侧不改 v1：用 v1 自己的检查点产物（save_every=1 的 epoch_1.json）+ CheckpointIO::load_into 回填到同构 DAGBuilder 读数，权重来源仍是 v1 训练器；初始化对拍 memcmp 相同（3758 元素 diff=0）证明两侧权重/顺序对齐，比较有意义。
- 错误码全表逐字核对代码字符串（trainer.cpp 内 kErr 使用点），按代码改文档，不按文档改代码。

## 验证方式与结果
构建：cmake --build build --config Release --target test_v3_trainer 成功（构建前 Get-Process msbuild,cl,link,cmake 为空；单目标串行；无新增告警，既有 C4530/LNK4075 属基线）。\
ctest -R "^test_v3_trainer$" 1/1 Passed 1.27~1.31s；直跑 exe 12/12 PASSED、exit=0（原 8 用例读数未变：真实数据 24.8092/21.7409/20.7193、首批 26.8809→末批 21.7083、同 seed max_abs=0）。\
F1：n01 mean 0→0.593716（8/8 变化，max_abs=1.01725）、var 1→0.213322（max_abs=0.938296）；n05 mean 0→0.0741151（max_abs=0.306352）、var 1→1.15961（max_abs=0.679399）；训练态臂 train_loss 29.9774→24.25、steps=9、两个 BN training() 恒 true；eval 反证臂统计变化元素=0/max_abs=0（train_loss 仍 25.7155→22.7138）。\
F2：带 val（val_loss=25.3194、val_samples=2）与不带 val 两臂 2 epoch 后 BN 统计逐位相同（diff=0/max_abs=0）、跑完 training()=true。\
F4：同输入两次 forward outputs=1、det 22176 元素 memcmp mismatch=0、max_abs=0（首值 -3.51057、末值 1.30941）。\
F5：初始化 20 参数/3758 元素 diff=0；nb=1 关裁剪 diff=472、max_abs=5.96e-08（v3 位移 0.214038）；nb=1 开裁剪 diff=0 但位移 0.058887（分辨率不足）；nb=4 关裁剪 diff=2606、max_abs=0.13045。差异分布：conv0 104/216、conv1 248/576、conv2 15、conv3 3、detect_head 4 个参数（1~44 元素）。\
锚定回归：ctest -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$" = 5/5 Passed 3.55s。\
v1 冻结：git diff --numstat -- src/AI/neural_network/training/ include/AI/neural_network/training/ = 7 1（dag_trainer.h）与 29 22（dag_trainer.cpp），与基线一致。\
v3/compile 未碰：本轮没有写该目录（compile.cpp mtime 2026-12-05 16:09、exec_plan.cpp 12-02、lower.cpp 12-02，均早于本轮 12-12）；该目录的 numstat（compile.cpp 38/1、exec_plan.cpp 11/0、lower.cpp 199/5）全是此前轮次的既有未提交改动。\
注释 token：train_plan.cpp/trainer.cpp/trainer.h/test_v3_trainer.cpp 的注释行 `**`、反引号、围栏、emoji 命中均为 0。\
无残留：v3_trainer_f5_v1 等临时目录用例结束即删，仓库根与 build 下无 v3_trainer* 目录。

## 未完成项
- F5 的字面要求「nb=1 位级对拍 memcmp=0」未达成：实测 472/3758 元素差 1~2 ULP（max_abs=5.96e-08）。已按实测登记并把结论写进手册（nb=1 不做位级门、nb>1 登记 max_abs=0.13045），但若上级坚持 nb=1 必须 memcmp=0，需要另立任务定位 v1/v3 两条反向驱动链的舍入源（已排除：算子内并行 MYLIB_INTRAOP=0、gemm_mt 关闭 MYLIB_GEMM_MT=0 均不改变读数；初始化逐位相同已证明权重与顺序对齐）。
- F2 的「val 期间算子确实处于 eval 态」是间接证明（带 val 与不带 val 的 BN 统计逐位相同 + 跑完 training()=true），没有在 val 内部插桩直接读算子态（不引入生产代码的调试开关）。

## 遗留风险
- F1 改变了含 BN 网络的训练数值路径：此前 BN 在训练里走 eval 语义（统计冻结），现在走训练态（单样本批统计）。既有 8 个用例读数未变（那些网不含 BN），但真实 YOLOv8 配置（含 BN）的训线与 v1 的差异从「BN 冻结」变成「单样本批统计」，属用户已裁定的设计差异；若后续有人按 v1 的 BN 统计数值对拍会看到系统性差异。
- F2 的守卫在 val 期间把整个计划算子置 eval：若将来训练循环在 val 期间并发跑训练（当前无此路径），会让训练前向读到 eval 态。当前 evaluate_val 与训练同线程串行，无并发。
- F5 的 v1 侧依赖 DAGTrainer 的 save_every + CheckpointIO 回填，若 v1 检查点格式或 v1 算子顺序将来变化，该用例会以「load_into 失败/初始化 diff≠0」响亮失败（不会静默通过）。

## 下一步建议
1) 若上级要求 F5 字面达标：单独立任务定位 v1/v3 反向链的 ULP 舍入源（候选：detect_head backward_multi 的端口聚合顺序、conv2d backward 的 col 缓存路径、v1 router 张量 vs plan 槽张量的布局/对齐），不要在 T3 修复轮里顺手改算子。2) 质量轮 B 复核时除 12 用例全绿外，重点复跑 F1/F2 的 BN 统计「变/不变」对照与 F5 的逐参数明细，确认读数可复现。3) 手册 §13.3 的 F5 三档表已落盘，若后续口径变化须同步 train.md 与 trainer.h 头注释两处。

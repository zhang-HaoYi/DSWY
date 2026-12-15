# T3-trainer-实现轮

生成时间：2026-12-12T04:08:22.393Z
> 会话：s-8c20d7f27b

## 本轮目标
新增 v3::train::Trainer，把 T1（run::TrainSession）+ T2（train::LossBridge）编排成生产训练循环：NetworkConfig → lower_json_config → IR（补 det 任务 head spec + 图输入形状声明）→ compile_train → TrainSession + LossBridge；epoch × A/B/C 段批循环（逐样本 pass1、收批分母、逐样本重新前向 + pass2 + inject + backward + 参数梯度累加）→ 批均值梯度写回 → Optimizer::step（含裁剪）→ 每 epoch LRScheduler 推进 → val_loss（v1 evaluate_loss 同口径）→ 检查点（参数/步数/学习率，如实登记位精确续训不支持的边界）→ 每 epoch 日志；错误码 V3TR1019-1026 全部 mylib::result；同轮补 test_v3_trainer（CTest #198）与手册 §13。

## 变更文件
- include/AI/neural_network/v3/train/trainer.h（新增，279 行）：TrainerOptions（含 v1 training::TrainConfig 字段语义复用）/ EpochStats（train_loss/val_loss/lr/batch_losses/seconds）/ CheckpointInfo（含 exact_resume 与 note）/ Trainer 类（构造 + create + train_epoch + fit + save_checkpoint + load_checkpoint(path, exact_resume) + 参数快照与批次计划读视图）；头注写清装配管线、A/B/C 节拍与两次前向的由来、参数梯度累加归属、与 v1 的 epoch/LR/clip/批次序口径对照、检查点能力边界、V3TR1019-1026 错误码表
- src/AI/neural_network/v3/train/trainer.cpp（新增，约 900 行）：装配 11 步（配置校验 → detect_head 布局键 → nc=auto 解析 class_names().size()/DetectDataset::num_classes() → lower_json_config → det 任务 HeadSpec + apply_task_head_specs → 图输入形状 {1,3,img,img} 补声明 → compile_train → TrainSession + LossBridge → 权重 mt19937(seed) 逐算子 init_params → Optimizer/LRScheduler → v1 同法洗牌切批）；train_epoch 实现 A/B/C 三段 + 批末写回参数梯度 → step（含裁剪）→ zero_grad → end_batch + 逐批/逐 epoch 日志 + save_every 定期检查点；evaluate_val 用 set_eval_mode RAII 守卫复用 v1 同口径；检查点二进制格式（魔数/版本/标志位/优化器键/参数名长度数值/尾标）+ 全量校验后应用 + exact_resume=true 的确定性拒绝
- tests/ai/neural_network/v3/test_v3_trainer.cpp（新增，约 750 行）：8 个 debug::test 用例（批次序与 v1 DataLoader 对拍 / 合成多 epoch loss 下降与 LR 推进与步数 / 同 seed 位级可复现 / 参数级恢复位精确 + 位精确续训拒绝 / 有状态优化器拒绝 / 8 类错误路径错误码 / nc=auto 解析 / 真实 det 数据集（真实 jpg + 真实标注）3 epoch 取证 + 真实图反占位噪声探针）；stub_dataset 在本文件内实现，不依赖 v1 DAGTrainer 代码路径
- src/AI/neural_network/CMakeLists.txt（末尾纯追加 14 行，numstat 29/0 相对基线 15/0 属本谱系新增）：AI_NN_V3_TRAIN_SOURCES 追加 v3/train/trainer.cpp；另在文件末尾追加 mylib_ai_neural_network_v3_train 对 mylib_ai_neural_network_v3_frontend 的 PUBLIC target_link_libraries（trainer 消费 frontend::lower_json_config，不改既有 mylib_add_library 块）
- tests/ai/neural_network/CMakeLists.txt（末尾纯追加 37 行）：test_v3_trainer 目标 + SOURCE_DIR 定义 + WHOLE_ARCHIVE rhi 链接 + add_test + TIMEOUT 600 + SKIP_RETURN_CODE 77（真实数据集缺失统一跳过语义）
- docs/开发手册/ai/neural_network/v3/train.md（末尾追加 §13，约 135 行）：13.1 装配管线与配置来源 / 13.2 A/B/C 三段与两次前向的由来 / 13.3 参数梯度累加为何在训练器做 / 13.4 epoch-LR-裁剪-批次序与 v1 的口径对照表 / 13.5 验证集口径 / 13.6 检查点能力边界 / 13.7 V3TR1019-1026 错误码表 / 13.8 取证含真实数据集实测读数

## 关键决策
- Trainer 自己声明 det 任务 head spec（HeadSpec + apply_task_head_specs）而不引入 task 配置 JSON：T3 的输入是 NetworkConfig 一个来源，任务声明必须由训练器按 det 语义派生（每类一个作物型占位物种、class_species 逐类指向自己），否则调用方还要额外维护一份 task JSON
- 图输入形状由训练器补声明 {1,3,img,img}：v3 JSON 前端不携带 Value::shape（lower_network_config 只建 value 名/类型），而 TrainSession 的输入校验与 plan.memory 静态槽规划需要它；这是本类唯一改写 IR 的地方，属训练前提而非图变换，已在头注与手册写明
- 参数梯度由训练器按样本累加：TrainSession::forward 每次调用清空参数梯度（一次 forward 配一次 backward 的确定性口径），批均值梯度必须由调用方在样本之间累加后于批末写回 Parameter::grad；dPred 侧已含 1/nb，故累加结果等于 v1 的批均值梯度
- 批次序与 v1 DataLoader 同法（mt19937(seed)+std::shuffle 一次 + 顺序切块 + 末批保留），但逐批流式 dataset.get() 而非一次性物化全部批次：v1 物化等价于把整库图放进内存（2721 张 640 画布约 13GB，生产不可用），顺序与 v1 逐位一致（用例对拍 mismatches=0）
- nc=auto 必须先解析：字符串 auto / -1 / 缺键都按 auto 处理，优先 dataset.class_names().size()，其次 dynamic_cast<DetectDataset>::num_classes()，解析不出即 V3TR1020（不猜）；解析结果写回配置副本，不改调用方 NetworkConfig
- 检查点不假装支持位精确续训：参数/轮次/步数/学习率可位精确恢复（实测 memcmp=0），但 v1 Yolov8Loss 的 CQGLW-TAA 状态机（ema/last_neg_max/q_ema/q_align）与有状态优化器的动量/矩/时间步都没有序列化接口；load_checkpoint(path, exact_resume=true) 在全量校验后、应用参数前以 V3TR1025 拒绝并点名缺失项，从参数继续训练（finetune）仍允许但不保证逐位一致
- 训练器自行幂等注册两套注册表（v1 ensure_built_in_registered + v3 compile::ensure_builtin_registered）：生产调用方无需先做注册准备；v3 侧不注册融合规则 ⇒ 训练计划保持未融合形态，与 v1 训练配置 operator_fusion=false 同口径
- 训练一期只接受 CPU 设备（device 非 CPU ⇒ V3TR1019）：GPU 训练属后续阶段，不做静默降级

## 验证方式与结果
真实命令与真实读数（本机 2026-12-12 11:50-12:20，每步构建前 Get-Process msbuild,cl,link,cmake 确认清空；全部单目标串行）：
1) 构建：cmake --build build --config Release --target mylib_ai_neural_network_v3_train → 成功（trainer.cpp 编入 lib）；--target test_v3_trainer → 成功（build/tests/Release/neural_network/test_v3_trainer.exe）；--target test_train_session test_train_plan test_train_loss_bridge → 均成功（确认新增 PUBLIC frontend 依赖不破坏既有目标链接）。迭代中修正的编译/链接问题：v3 IR 类型在 v3 命名空间而非 v3::ir；PlanVariant 在 v3 而非 v3::compile；forward_node_count 在 TrainPlan 而非 ExecPlan；ensure_built_in_registered 在 AI::neural_network 而非 ::registry；lower_json_config 需追加 train 库对 v3 前端库的 PUBLIC 依赖。
2) 新用例：直接跑 test_v3_trainer.exe → [==========] 8 tests ran / [ PASSED ] 8 / exit 0。
   真实读数：
   - batch_order_matches_v1_dataloader：batches=3 batch_size=4 seed=11 mismatches=0 首批下标=3,6,5,4（与 v1 DataLoader::load_batches 逐样本相同）
   - synthetic_epoch_and_lr_schedule（12 样本/4 epoch，warmup 1 + cosine）：train_loss 27.0156 → 24.1983 → 22.8661 → 22.4939；lr 0.01 → 0.05 → 0.0428241 → 0.0255；steps=12（3 批 × 4 轮）；val_samples=2
   - same_seed_bitwise_reproducible：loss 元素=9 first_diff=-1 max_abs=0 params_bit_equal=1 首值=28.3273 末值=22.5433 首值位模式=41e29e5c（memcmp 相同，逐值相等）
   - checkpoint_restore_and_refuse_exact_resume：参数级恢复 epoch=1 steps=3 params=20 元素=3758 params_bit_equal=1 exact_resume=0；exact_resume=true ⇒ V3TR1025「位精确续训不支持」点名 CQGLW-TAA 状态机与优化器状态，且拒绝后参数快照不变；已登记边界：从参数继续 vs 直跑 epoch1 的批损失 max_abs=0.217094、loss_bit_equal=0
   - checkpoint_stateful_refused：SGD momentum=0.937 保存成功，载入 ⇒ V3TR1025「有状态优化器拒绝续训（optimizer=sgd，momentum>0）」点名动量/矩/时间步
   - error_paths_are_deterministic：batch_size=0 / epochs=-1 / device=RHI ⇒ V3TR1019；无 detect_head、auto 且数据集无类别名 ⇒ V3TR1020；画布不符（样本 64x64 vs 画布 32）⇒ V3TR1026；epoch 越界 ⇒ V3TR1019；优化器键不一致（检查点 sgd / 当前 adamw）与检查点不存在 ⇒ V3TR1025（每例均打印命中码）
   - nc_auto_resolved_from_dataset：nc=2 reg_max=16 img=64 strides=4/8/16 pred_size=22176 det_value=v_n04 params=20 param_elements=3758
   - real_dataset_train_epochs（真实 det 数据集：annotations/instances.json + images/ 下 2721 张真实 jpg，2 类 crop/weed）：size=2721 class_names=2；真实图取证：探针 8 个样本，非占位噪声 8 个（输入不等于 generate_placeholder 公式，证明是真实 jpg）；train 前 32 样本 / val 前 8 样本 / batch 2 / 画布 64 / 3 epoch（每轮 16 批）：epoch0 train_loss=24.8092 val_loss=21.9733 耗时=0.0919s；epoch1 train_loss=21.7409 val_loss=21.2144 耗时=0.0912s；epoch2 train_loss=20.7193 val_loss=20.6712 耗时=0.0911s；逐批 loss 序列 48 个，第 1 批=26.8809 → 末批=21.7083，首 epoch 均值 24.8092 → 末 epoch 均值 20.7193（loss 总体下降）
3) CTest 注册与回归：ctest --test-dir build -C Release -R "^(test_v3_trainer|test_train_session|test_train_plan|test_yolov8_loss|test_train_loss_bridge)$" → 5/5 Passed，0 failed，2.47s（#67 test_yolov8_loss 1.16s、#179 test_train_plan 0.13s、#196 test_train_session 0.14s、#197 test_train_loss_bridge 0.23s、#198 test_v3_trainer 0.79s）。test_v3_trainer 由 ctest -V 确认 #198 已注册且真实数据集用例在 CTest 环境内执行（images_dir 经 ../../../../ 解析到仓内真实目录）。
4) v1 冻结取证：git diff --numstat -- src/AI/neural_network/training/ include/AI/neural_network/training/ → 7/1 dag_trainer.h、29/22 dag_trainer.cpp，与本轮开工前逐字相同（与 T2 检查点基线一致，属既有并行改动 per_sample_dump，本谱系零新增改动）；loss/yolov8_loss.*、data/detect_dataset.*、versioning/checkpoint_io.* 未触碰。
5) 追加口径：src/AI/neural_network/CMakeLists.txt numstat 29/0（删除行 0；相对 T1/T2 基线 15/0 新增 14 行纯追加）；tests/ai/neural_network/CMakeLists.txt 仅在文件末尾追加 37 行（该文件是他轮累计脏文件，我的追加区内无删除行）；顶层 CMakeLists.txt 与 cmake/ 未改动（现有 33/2 与多处 CMakeLists 改动是他人并行 Vulkan 后端工作，mtime 2026-11-28）。
6) 注释 token 自查：trainer.h / trainer.cpp / test_v3_trainer.cpp 反引号 0、代码围栏 0、emoji 0、注释内 ** 0（唯一 ** 是 main 的 char** argv 代码）。注释内保留 → / ⇒ 箭头，属文字符号非 STANDARDS §3.2 禁项（仓内既有注释同款）。
7) 手册同步：docs/开发手册/ai/neural_network/v3/train.md 末尾追加 §13（13.1-13.8，含真实数据集实测读数表），git diff 为纯追加（4 条 deleted 行是他轮 T7/T1 既存内容行，非本谱系删除）。

## 未完成项
- 位精确续训未实现（结构性不支持）：缺 v1 Yolov8Loss 的 CQGLW-TAA 状态机（ema/last_neg_max/q_ema/q_align）与 Optimizer 动量/矩/时间步的序列化接口；本轮按质量门要求如实拒绝（V3TR1025）并登记量化差异 max_abs=0.217094，未实现状态序列化
- 每样本前向两次未优化（T7 批量栈化范围）；本轮只在 A 段缓存输入张量复用，不减少前向次数
- 真实数据集只跑了 train 前 32 样本 × 3 epoch（CTest 时长控制）；全量 1914 张的 epoch 耗时、loss 曲线与 ms/图 读数未取（属性能/长跑轮）
- 多输入图、GPU/RHI 设备、pose/kpt 任务均确定性拒绝（V3TR1020 / V3TR1019），属方案明确不做的范围，不是遗漏
- 未与 v1 DAGTrainer 做单步参数梯度位级对拍（批内累加顺序不同，语义相同；v1 语义对拍由 T2 的 test_train_loss_bridge 承担）

## 遗留风险
- 每样本前向两次（A/C 段）的成本在真实网络上约等于 2 倍前向开销，本轮未优化（批量栈化/前向复用属 T7）；本机小网实测 32 样本/轮 0.09s 量级，真实大网读数需在 T7/T6 性能轮补
- 参数梯度批内累加顺序与 v1 的批内求和顺序不同，故与 v1 DAGTrainer 的单步参数梯度不是位级相同（语义相同；位级对拍在 T2 已按 v1 两遍协议单独取证过）
- 检查点（参数级恢复 + 位精确续训拒绝）是新增能力，未与 v1 checkpoint_io 互通；v1 的 _config.json 三件套与 v3 检查点格式彼此独立，T4 的 ONNX 出口才是 v3 的正式产物通道
- 真实数据集用例固定取 train 划分前 32 样本 / val 前 8 样本（max_train_samples/max_val_samples）以控制 CTest 时长；全量 1914 张真实 jpg 的 epoch 耗时与收敛读数尚未取（属性能/长跑轮）
- 批次计划在构造期一次算定（v1 同款，epoch 间不重排）：若后续要求每 epoch 重新洗牌，需要改批次计划语义并重跑同 seed 对拍
- 工作区存在他人并行改动（顶层 CMakeLists.txt 与多处 CMakeLists 的 Vulkan 后端改动、examples/* 等），本轮未触碰；git diff -- CMakeLists.txt 的 33/2 与本轮无关（mtime 2026-11-28，内容为 MYLIB_RHI_WITH_VULKAN）
- test_dag_trainer 的已知基线红（run_injects_assigner_only_when_explicit 等 3 例）保持原样未动，本轮锚定回归只跑 ^(test_train_session|test_train_plan|test_yolov8_loss|test_train_loss_bridge)$
- trainer.h 为了复用 v1 TrainConfig 字段语义而 include training/dag_trainer.h（把 v1 训练头带进 v3 训练器的公共依赖面）；C1 只要求该头零改动（已验证 7/1 与 29/22 不变），但后续若想彻底解耦需另立 v3 侧配置结构

## 下一步建议
T4（ONNX 原生化）：训练产物导出需要从 TrainPlan/算子表按拓扑序导出结构+权重，Trainer 已提供 parameter_snapshot() 与 plan() 只读视图（含 plan_hash、losses[].pred_value、grad_buffers），可直接作为权重来源；产物不要写 _config.json。质量轮建议：① 独立复跑 test_v3_trainer 并核对真实数据集读数（第 1 批 26.8809 / 末批 21.7083 / 首末 epoch 均值 24.8092 → 20.7193）；② 复核「同 seed 位级可复现」在 CPU 线程数变化下是否仍成立（当前 intraop 并行度取 hardware_concurrency，跨机器会变）；③ 复核检查点能力边界表述与 v1 checkpoint_io 的 §7 描述是否一致；④ 裁定 src/AI/neural_network/CMakeLists.txt 末尾的 PUBLIC frontend 依赖是否应改成改既有 mylib_add_library 的 DEPENDS（我选了纯追加以免动既有块）。

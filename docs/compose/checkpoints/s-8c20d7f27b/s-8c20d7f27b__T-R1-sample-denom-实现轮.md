# T-R1-sample-denom-实现轮

生成时间：2026-12-12T05:45:33.498Z
> 会话：s-8c20d7f27b

## 本轮目标
按用户裁定「这不是代价，是库bug或性能热点，走方案1」把 v3 训练的归一化口径从 batch 改为 sample，消灭每样本两遍前向：LossBridge 退化为单段 step_sample（compute 内 assign + gradient 命中 R2a 单槽缓存），Trainer 折叠成每样本一次 forward，并用 GradPolicy::accumulate 删掉 param_grad_acc_ 第三份副本；同时完成 sample 口径的学习率重标定。

## 变更文件
- include/AI/neural_network/v3/train/loss_bridge.h — 全量重写：删两遍协议接口与全部状态机/样本缓冲字段，主 API 改 mylib::result<SampleStep> step_sample(pred,target)，LossBridgeConfig 删 batch_size，kBridgeDenomScope 改 sample，错误码表标注 V3TR1017 作废
- src/AI/neural_network/v3/train/loss_bridge.cpp — 全量重写：step_sample = compute(pred,target) → gradient(同一对张量对象) → 非有限值归零清洗（不乘 1/nb）；不再深拷贝 pred/target（拷贝会改指针使 R2a 缓存失效）
- include/AI/neural_network/v3/train/trainer.h — 文件头改单次前向节拍说明；修掉「nb=1 要求 memcmp 为 0」的旧表述（实测 1~2 ULP）；新增 kSampleScopeLr=2.0e-2f 与 sample_scope_train_config()；删除 param_grad_acc_ 成员
- src/AI/neural_network/v3/train/trainer.cpp — 删除 A/B/C 三段：批循环改为每样本 forward→step_sample→inject_dpred→backward，批末只 step+zero_grad；删除 param_grad_acc_ 的 assign/累加/写回/清零四处代码；构造期给 session 设 GradPolicy::accumulate
- include/AI/neural_network/v3/run/train_session.h — 新增 GradPolicy{clear,accumulate}（缺省 clear）+ set_grad_policy/grad_policy、forward_calls()、grad_policy_name()；头注释新增「梯度保留策略」段
- src/AI/neural_network/v3/run/train_session.cpp — clear_grads() 按策略决定是否给参数 zero_grad（值梯度槽恒清）；forward_slots 成功时 ++forward_calls_；实现 grad_policy_name()
- include/AI/neural_network/operators/batch_norm_operator.h — 新增只读 running_update_count()（纯观测计数成员，不影响数值）
- src/AI/neural_network/operators/batch_norm_operator.cpp — CPU 训练态 running EMA 与 apply_running_ema 各 ++running_update_count_，用于「每批更新次数==批样本数」取证
- tests/ai/neural_network/v3/test_train_loss_bridge.cpp — 全量重写为单段口径 7 用例：手写 compute→gradient 参照对拍（loss/dPred/参数梯度 memcmp）、每样本 assign 增量、前向次数、冲突诊断（配置 batch 仍按 sample 生效）、错误码（1017 不再出现）
- tests/ai/neural_network/v3/test_v3_trainer.cpp — F4 用例 c_segment_reforward_bitwise 替换为 single_forward_per_sample（前向次数==样本数 + BN running 每批更新==批样本数，两臂 batch4/batch1）；F5 nb=4 臂改为 v1 等效 lr=0.05×nb 对齐意图并登记读数
- tests/ai/neural_network/v3/probe/t17_lr_sweep.cpp（新增）+ tests/ai/neural_network/v3/probe/CMakeLists.txt — lr 标定探针（真实数据集 ×6 epoch ×3 个 batch ×6 个 lr），EXCLUDE_FROM_ALL 不进 ctest
- docs/开发手册/ai/neural_network/v3/train.md — §11.3/新增 11.4 GradPolicy/11.5 错误码/11.7 取证重编号；§12 全节改写（12.2 标两遍协议为历史形态并说明取代理由、12.3 删除 1/nb、12.6 表把 V3TR1017 标为已移除、12.8 换新用例读数）；§13.2 改单次前向节拍、§13.3 改 GradPolicy+位级表+新增 lr 试错表、§13.4 增学习率行、§13.5 分母门措辞、§13.7 改 1023/1026、§13.8 换 F4/F5/真实数据读数

## 关键决策
- 分母口径强制 sample（kBridgeDenomScope=sample），配置写 batch 只记诊断不报错；V3TR1017 随两遍协议作废并在手册标注不得复用
- step_sample 内部不拷贝 pred/target：R2a 单槽缓存按数据指针匹配，拷贝会让每样本变成两次 assign（实测 assign 增量恰 1 证明该约束成立）
- GradPolicy 缺省 clear 保持 T1 既有单步语义与位级对拍不变，只有 Trainer 显式用 accumulate；值梯度槽在两种策略下都每步清零
- 删除 param_grad_acc_ 与配套四处搬运/清零代码，连带删除「参数梯度长度与参数不一致」这条 V3TR1026 检查（原地累加没有第二份长度）
- 默认学习率取 0.02 而非收敛更快的 0.05：判据是同一 lr 在 batch 1/4/16 三档都逐 epoch 单调，0.05 三档都有回升点，0.1 批间不一致，0.2 震荡；常量只作默认起点，Trainer 不缩放调用方配置
- F5 的 nb=4 臂把 v1 的学习率乘 nb（0.05→0.2），因为 sample 口径下 v3 梯度是 Σg、v1 是 (1/nb)Σg，不对齐 lr 比较的就是两个不同的量；对齐后实测 diff=0/max_abs=0
- BN running 更新次数用算子内只读计数器取证（CPU 与 GPU 宿主侧 EMA 两处各 +1），而不是靠比较统计值反推
- lr 标定做成 EXCLUDE_FROM_ALL 探针（t17_lr_sweep）而不是塞进 ctest，避免回归时间随 lr 档数线性增长

## 验证方式与结果
构建（单目标串行，构建前 Get-Process msbuild,cl,link,cmake 确认无活跃构建）：cmake --build build --config Release --target test_train_loss_bridge / test_v3_trainer / test_train_session / test_train_plan / test_yolov8_loss / test_gpu_batch_norm / t17_lr_sweep 全部成功（无 error）。
锚定回归：ctest --test-dir build -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$" ⇒ 5/5 Passed，0 failed，4.71s。
桥单段对拍（test_train_loss_bridge，7/7 Passed）：synth nb=3 loss bit-diff=0、dPred bit-diff=0、assign=3/3（每样本增量 1 的样本数 3/3）、param_grad bit-diff=0（params=4，pg_accum=3/3 vs 3/3）；real det loss=33.7867、loss 与 dPred memcmp 差 0、max_abs=0、max_rel=0、assign=1。
前向次数与 assign 计数（assign_once_per_sample）：nb=1 ⇒ assign 增量 1 / forward 次数 1；nb=2 ⇒ 2/2；nb=4 ⇒ 4/4（不再是 2N）。
denom_scope 读回 sample；配置写 batch 时打印两条 conflict note 且读回仍 sample、step_sample 成功 assign=1。
前向次数与 BN 更新次数（test_v3_trainer F4 single_forward_per_sample）：臂A（4 样本/batch 4 ⇒ 1 批）forward 次数=4、两个 batch_norm 的 running_update_count 增量=4,4、steps=1；臂B（4 样本/batch 1 ⇒ 4 批）forward=4、BN 增量=4,4、steps=4 ⇒ 每批更新次数 == 批样本数（两遍协议时代是 2N=8）。
真实数据 3 epoch（real_dataset_train_epochs，2721 张真实 jpg / 2 类 / 训练取 32 样本 batch 2 / cosine lr 0.05→0.001）：epoch0 train=24.3028 val=22.0782、epoch1 train=20.6136 val=19.6231、epoch2 train=18.4932 val=18.7192，逐批 48 个、第 1 批 26.8809 → 末批 18.8197。
lr 试错（t17_lr_sweep，真实数据集 96 样本 ×6 epoch，SGD momentum=0/max_grad_norm=10，batch{1,4,16}×lr{0.2,0.1,0.05,0.02,0.01,0.005}）：lr=0.2 三档全震荡（batch16 e0=204.373）；lr=0.1 batch1 19.189→12.426 但 e4 回升到 18.15、batch4 非单调；lr=0.05 batch1 18.043→11.780、batch4 23.108→11.998、batch16 26.401→17.502 但三档都有回升点；lr=0.02 batch1 21.485→12.135、batch4 23.571→12.177、batch16 25.508→20.689，三档逐 epoch 单调 ⇒ 取作默认 kSampleScopeLr=2.0e-2f；lr=0.01 单调但更慢；0.005 过小。
同 seed 两次运行（same_seed_bitwise_reproducible）：9 个逐批损失 memcmp 差 0（first_diff=-1、max_abs=0）、参数快照逐位相同（params_bit_equal=1）。
参数梯度对拍（F5 param_grad_parity_vs_v1_by_batch_size）：初始化 3758 元素 diff=0/max_abs=0；nb=1 关裁剪 diff=472/3758、max_abs=5.96046e-08（v3 位移 0.214038）；nb=1 开裁剪 diff=0（位移 0.058887，不具区分力）；nb=4 关裁剪（v1 等效 lr=0.2）diff=0、max_abs=0、位级相同=1。
检查点（checkpoint_restore_and_refuse_exact_resume）：参数级恢复 params_bit_equal=1、epoch=1、steps=3；exact_resume=true ⇒ V3TR1025 位精确续训不支持且拒绝后参数快照不变；有状态优化器 ⇒ V3TR1025。grep 确认 param_grad_acc_ 无代码残留（仅注释的历史说明）。
冻结路径：git diff --numstat -- src/AI/neural_network/training/ ⇒ 仅 29 22 dag_trainer.cpp（与本轮开工前实测完全一致，本轮未触碰）；git diff --numstat -- src/AI/neural_network/v3/compile/ ⇒ 38 1 compile.cpp / 11 0 exec_plan.cpp / 199 5 lower.cpp（与开工前一致）。
注释 token 自查：本轮改动的 .h/.cpp 新增注释中加粗标记、反引号、围栏、emoji 命中 0（仅存 char 双星指针这类指针写法）；batch_norm_operator.* 中原有的历史违规行未被本轮触碰、按 STANDARDS §3 容忍条款保留。

## 未完成项
- 手册目录（§目录）只列到第 10 节，新增/改写的 §11~§13 未进 TOC（属既有状态，本轮未扩，避免中文锚点写错）
- 其他纳入 T4/T5 视线的下游若将来要用 sample 口径批量训练，需要一个按 batch 自动缩放 lr 的策略；本轮按用户要求只做标定常量，未引入自动缩放
- 池形态（TrainExecMode::pool）与 GradPolicy::accumulate 的组合未单独跑用例（pool 的验收门仍在 test_train_session 的 forward/backward 对拍上）

## 遗留风险
- sample 口径把批更新量放大到 nb 倍：固定 lr 的等效步长仍随 batch 变化（0.02 在 batch=16 上等效 0.32），大批 + 大 lr 的组合没有穷举；真机大批训练前建议先按 t17_lr_sweep 复跑一次
- BN batch 统计仍是单样本（v3 逐样本前向的既有设计差异，用户已裁定不做批量栈化），loss 下降门通过但 BN 统计数值仍与 v1 不可比
- t17_lr_sweep 依赖真实数据集资产与本地 jpg，未资产化的机器上无法复跑该表（探针会打印找不到资产并返回 2）
- batch_norm_operator.* 中原有的历史注释违规（加粗标记与反引号）仍在文件里，虽非本轮新增且不在 diff 内，但若后续质量轮按整文件 grep 会命中
- grep 基线口径差异：任务书要求 training/ 的 numstat 为「7 1 与 29 22」，本轮开工前后实测都只有一条 29 22 dag_trainer.cpp，7 1 那条在当前工作区不存在（可能指别的路径或已被合并），已按「与开工前完全一致」作为冻结证据

## 下一步建议
质量轮可独立复跑的命令：ctest --test-dir build -C Release -R "^(test_v3_trainer|test_train_loss_bridge|test_train_session|test_train_plan|test_yolov8_loss)$"（应 5/5 Passed）；lr 表复跑：cmake --build build --config Release --target t17_lr_sweep 后 build\\tests\\Release\\neural_network\\t17_lr_sweep.exe examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/annotations/instances.json examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8/images 6。质量轮重点核：桥的单段是否还有拷贝路径（应无）、GradPolicy 缺省 clear 下 T1 位级对拍是否仍 0 差、注释 token 在 diff 内是否为 0、手册 §12/§13 的历史形态标注是否与本轮代码一致。

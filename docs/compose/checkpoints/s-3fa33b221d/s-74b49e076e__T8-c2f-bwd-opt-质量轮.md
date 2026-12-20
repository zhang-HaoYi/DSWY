# T8-c2f-bwd-opt-质量轮

生成时间：2026-12-20T07:48:04.226Z
> 会话：s-74b49e076e

## 本轮目标
只读独立验收 T8（c2f 反向 GPU 减分配与驻留复用）：逐条核对质量门、独立复测干净 OFF batch8、独立裁定 126.994>125 与 D1、复核 test_dag_trainer 红，审查 diff 范围与手册同步，复跑 16 项测试。

## 变更文件
- 未修改任何生产源码/测试/文档/方案；只写 %TEMP%\dsh-40Z1XF\t8_qa_20261220\ 证据日志（58 个）与本检查点。
- 独立复测证据：c_run1/2/3.log + c_warmup.log（clean batch8，--arms batch）、exact_cmd_run.log（用户原命令一次）、abw_0..7_*.log（同窗全开/全关 4+4 batch A/B）、qaab_*.log（4 个逐开关 --breakdown --ab-env 独立复跑）、reg_*.log（16 项测试默认）、off_*.log（11 项 GPU/对拍测试全关对照）、dag_default.log/dag_t8off.log（test_dag_trainer 默认与全关）。

## 关键决策
- T8 质量轮结论：FAIL。性能门「干净 OFF batch8 中位较 T7 124.518 有可测下降」未达成；D1「任何中间态不得劣于 125」按实现轮与本轮独立 clean 3 次中位（126.994 / 127.822）均未满足。
- 126.994>125 的独立裁定：该中间态按测量不满足 D1 的 ≤125 硬线，构成验收意义上的中间态不达标；但不能归因为 T8 四个开关的代码回退——同窗 4+4 全开/全关 A/B（ON 中位 124.404 vs OFF 135.090，OFF 受并行编译干扰）、逐项逐样本 bwd A/B（均 ON≤OFF，改善 10–15%）以及全关计数与 T7 完全一致（5405 / 515878356）均不支持 T8 造成回退。T8 bench 编入了并行未提交 RHI 改动，T7 基线跨窗口比较被混杂；需隔离窗口复测才能定因。
- test_dag_trainer.run_injects_assigner_only_when_explicit 红：确认为 T7/HEAD 既有红、非 T8 引入（T7 日志同测试/同 806 行/同三组 loss；T8 开关全关同样红且同值；T8 diff 未触碰该路径；失败是 cfg.assigner 注入与 JSON assigner_type 路径不等价）。但 T8 门的『v3 测试全绿』字面未满足，须按既有红登记。
- diff 范围：T8 仅 8 文件，无 v1/数据集/data/loss/BN/CPU 计算臂/缺省超参越界，NaN 语义未改；并行改动不得计入 T8 越界或漏项。
- 手册：开关表与代码一致；位级等价证据引用 CPU test_dag_trainer 属证据口径不当（真实 GPU ON/OFF 证据是本轮 bench loss 轨迹一致）；train.md A/B 未标注逐样本 breakdown 口径。

## 验证方式与结果
【环境】build 构型 Release、build/CMakeCache MYLIB_DEBUG_LAYER=OFF；bench exe 2026-12-20 14:10:25 新于 T8 源文件（c2f_operator.cpp 12:42、fill_zero_shader.h 12:34），16 个测试 exe 14:27–14:42 新于源码；电源 Turbo(6fecc5ae-f350-48a5-b669-b472cb895ccf)，CPU 性能计数器 175–198%（valid 窗口），RTX 5060 Laptop（驱动 621.40）无计算进程、nvidia-smi 温度约 62–65C、GPU 空闲；并行会话 Release 构建（%TEMP%\\dsh-final-qa-build）间歇有 cl/MSBuild，valid 窗口 CPU load 4–15%。ctest 未用，全部 exe 直跑。
【干净 OFF batch8】warmup 丢弃后三次：126.093 / 127.822 / 131.166 ms/图，中位 127.822；用户原命令（默认臂含 batch+persample）一次 batch=127.234（persample=576.658，仅供参考）。实现轮 clean 三次：128.486 / 125.401 / 126.994，中位 126.994。T7 基线（evidence_t7_qa/t7_measure_summary_v3_20261220_102545.txt）：129.823 / 124.518 / 122.782，中位 124.518。结论：两套 clean 中位均 >124.518 且 >125，「较 124.518 有可测下降」未达成；若按 D1 字面「任何中间态不得劣于 125」，T8 中间态不满足。早先两次窗口（基础频/静频 88%、20 个 cl 并发）读数 263/137/255 与 155/130/177 已识别污染，不作门。
【同窗全开关 A/B（batch 4+4，交替）】ON 123.167 / 124.780 / 136.425 / 124.028，中位 124.404；OFF 136.832 / 138.986 / 133.347 / 129.823，中位 135.090。OFF 运行中 cl 计数 9/1/1/2、ON 0/4/2/1，方向仅作参考：默认全开不劣于回退态。计数：ON dispatch_total=5283 up_bytes=392998356；OFF dispatch_total=5405 up_bytes=515878356（与 T7 计数完全一致，证明全关回退路径还原 T7 状态）。11 次 ON/OFF 训练 loss 轨迹逐项相同：47.2747/42.3025/41.3352/38.5183/34.4005。
【逐项 A/B 独立复跑（--breakdown --ab-env，n_each=11，其余三开关置 0）】RESIDENT bwd 370.230→314.811（−15.0%）；ADD_INPLACE 455.822→387.529（−15.0%）；SLICE_FIXED 457.327→408.673（−10.6%）；SANITIZE 474.928→471.566（−0.7%）；fwd 差异（±3–14%）属噪声（四开关均只在反向生效）。方向与实现轮 bwd 改善一致（414.798→403.727 / 748.521→720.084 / 408.852→404.562 / 444.472→417.428）。注意 --ab-env 实际跑 MYLIB_V3_TRAIN_BATCH=0 的逐样本臂，不是 batch8 门协议。
【测试】默认 16 项 exe 直跑：15 绿，test_dag_trainer 10/11 红。test_gpu_c2f 28/28、elementwise_add 10/10、channel_slice 10/10、gpu_parity_ops ALL PASSED、op_parity_operators 93 cases failed=0、op_parity_fusion 15 cases failed=0、v3_batch_parity 3/3、v3_train_gpu 4/4、v3_train_batch 7/7、v3_trainer 18/18、train_session 5/5、gpu_training_e2e 1/1、gpu_backward_tensor 18/18、v3_train_cmd_epilogue 2/2、yolov8_batch_train 1/1，全部 exit=0。全关四开关后 GPU/对拍 11 项同样全绿（exit=0）。
【test_dag_trainer 独立裁定】默认与 T8 全关均 exit=1；失败为 loss_y==loss_z false（X=26.038437、Z=26.728767 均正常，Y=25.986013），两态逐位相同；T7 QA 基线 ctest_v3_train_validation_t7.log 已出现同一测试、同一 test_dag_trainer.cpp:806 同一失败及同一三组 loss；ctest_full_t7.log 亦记录 test_dag_trainer ***Failed（早于 T8 实现轮）。git status/diff 显示 test_dag_trainer.cpp、src/AI/neural_network/training/dag_trainer.cpp、assigner/loss_bridge 均未改动，失败点属 cfg.assigner 注入路径（dag_trainer.cpp:599–614）与 JSON assigner_type 路径不等价，属 HEAD 内并行 CQGLW-TAA 功能，非 T8。结论：既存红、非 T8 引入；但 T8 质量门「v3 相关测试全绿」字面未满足，应按既有红名单登记。
【diff 范围】T8 实际仅 8 文件：src/AI/neural_network/operators/c2f_operator.cpp、include/AI/neural_network/operators/c2f_operator.h、src/AI/neural_network/operators/elementwise_add_operator.cpp、include/AI/neural_network/operators/elementwise_add_operator.h、include/AI/neural_network/gpu/shaders/channel_slice_shader.h、新增 include/AI/neural_network/gpu/shaders/fill_zero_shader.h、docs/开发手册/ai/neural_network/operators/c2f_operator.md、docs/开发手册/ai/neural_network/v3/train.md；全部 hunk 属 T8；未碰 v1/数据集 data/loss/BN/优化器/缺省超参/CPU 计算臂；NaN 分歧语义未改；git diff --check 干净。并行改动（include/rhi 11:47–11:48、data/detect_dataset 12:20、debug/*、examples/model、tests CMakeLists 的 T2 调试层改动、数据集标注等）不属 T8，不计越界或漏项；其中 rhi/debug/data 改动早于 bench 构建时间，已编入 T8 bench exe，导致 T7 基线跨窗口比较混入并行变量。
【手册】c2f_operator.md §5.5 与 train.md §13.19 开关表 5 行（4 个 MYLIB_V3_C2F_BWD_* + MYLIB_C2F_BWD_TRACE）缺省/回退/探针语义与代码一致（每调用 getenv、仅精确 "0" 关、缺省开、TRACE 缺省 0、融合仅 fp32 且 n+2≤8、失败回退逐段）。小问题：c2f_operator.md 用 test_dag_trainer loss 逐位相同作为位级等价证据，但该测试走 CPU 路径，不覆盖 T8 的 GPU 开关（真实 GPU 开关证据是本轮 bench 的 ON/OFF loss 轨迹一致）；train.md 的 T8 A/B 行未注明是 breakdown 逐样本（n_each=11）而非 batch8 门协议。

## 未完成项
- T8 质量门「干净 OFF batch8 中位较 T7 基线 124.518 有可测下降」未达成（实现轮 126.994；本轮 127.822 / 127.234）；且 D1「任何中间态不得劣于 125」按测量未满足。
- 方案 ④ 的「sanitize 与链尾 add 融合」未实现（只做了首建批内清零、避免关批同步）；方案 ① 的「中间梯度走缓冲池驻留复用」只覆盖 grad_f/grad_cv1 成员槽，未覆盖子链中间梯度。实现轮检查点未把这两项显式列为未完成/范围缩减。
- test_dag_trainer 红为 T7 既有红，未出现在实现轮「全绿」表述中；T8 质量门『v3 相关测试全绿』字面未满足，需登记既有红名单（非 T8 责任）。
- ctest 未运行（沙箱不能写 build/Testing），全部用 exe 直跑替代。
- T8 干净窗口仍受并行 Release 构建（间歇 cl/MSBuild）与并行未提交 rhi/debug/data 改动影响；跨窗口 T7 对比非纯 T8 A/B，需在完全隔离窗口复测。

## 遗留风险
- D1 终点是 ≤115 必达、≤125 永不回退；T8 当前连 ≤125 中间态都没保住。c2f 反向自身 A/B 有 10–15%（逐样本）bwd 改善，但 batch8 端到端未体现；需 T9/T10 及 RHI dispatch 描述符开销层面继续打，不能依赖 T8 单独达标。
- T8 bench/测试 exe 编入了并行未提交的 RHI/debug/data 改动（修改早于 exe），与 T7 基线不是同一代码基线；并行改动若在 T8 之后继续变化，读数会漂移。
- 四个开关缺省开：逐样本 bwd A/B 证明不劣（SANITIZE 近中性），但 batch8 门协议未证明收益；若父会话要求以 batch 门为缺省极性依据，可整体/逐项回退（全关实测 dispatch_total=5405、up_bytes=515878356 与 T7 计数一致，路径可回），但回退后仍不解决当前 >125 的状态。
- 驻留槽长期持有缓冲可能挤占池可用供给（实现轮风险）；融合拆分仅 fp32 且 n+2≤8，fp16 或 n>6 回退逐段；NaN 语义未变。
- ElementwiseAddOperator::add_gpu(a,b) 非 dst 重载在每次调用无条件下 getenv + steady_clock::now()（即使 TRACE≠3），是通用 add 路径的小额额外 CPU 开销；不影响正确性，但与手册『零行为变化』并存时需注意开销并非零。
- 本轮临时证据目录 %TEMP%\dsh-40Z1XF\t8_qa_20261220 可能被回收；关键读数已写入本检查点。

## 下一步建议
父会话裁定：T8 质量轮 FAIL（性能门未过；其余正确性/范围/手册门通过但有上述小问题）。建议：(1) 记录 T8 未达「较 124.518 可测下降」及 D1 中间态 >125；(2) 在无并行构建/无并行改动干扰的隔离窗口，用 Turbo + cpuPerf≥130 + GPU 空闲重跑干净 batch8 三次（可用 --arms batch 对齐 T7 日志），如仍 >125，则不可把 T8 视作合格中间态，且需决定是否保留缺省 ON（当前证据显示 ON 不劣于 OFF，收益在逐样本 bwd）；(3) test_dag_trainer 红按 T7 既有红登记/由 CQGLW-TAA 责任方处理，不计 T8；(4) 后续 T9/T10 继续推进时同步累积 batch8 门证据，T12 前必须有 ≤125 且 ≤115 必达；(5) 建议补齐/明确记录方案 ④ 融合与 ① 中间梯度未做项，或由父会话确认缩减范围；(6) 可考虑修正 add_gpu 非 dst 路径的无条件计时开销与手册证据表述（用 GPU ON/OFF loss 轨迹/bench 代替 CPU test_dag_trainer 证据）。

# fp16/fp32 混合精度 P4 阶段拆解计划（2026-10-14）

> 上游文档：方案书 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`（§0 硬约束 C1-C8 / §7 / §9.2 / §10 P4 与 P2-前置 / §11 R4）；交接提示词 `docs/compose/plans/2026-10-12-fp16-fp32-handoff-prompt-round2.md`（§2 已定结论 / §4 P4 条目 / §5 施工纪律）。
> 本文 = P4 开工前的拆解计划，**本轮零代码改动**，待用户确认后下一轮施工。计划与代码冲突处一律按代码实况写，末节「方案偏差回报」单列。
> 硬红线：不改方案书与交接文档；不写代码；不 git add/commit；不触碰用户并行路径（`dx12_context.h` / `multi_gpu.h` / `vcpkg.json` / `detect_head_operator.cpp` 未提交 DFL 注释 / docs 大量删除新增）。

## 1. 目标与前置状态

### 1.1 P4 目标（方案 §10 P4 原文逐条落解）

1. **c2f ON 臂验证**：子算子自动继承，预期零编排层改动；若需改 = 设计回退信号（判定分支见 §2.1）。
2. **detect_head 头卷积接入 + 终端转换联调**：真机 ON 轨端到端联调验证，非重写；反向仍 CPU，不动阶段 1 语义。
3. **ciou/dfl 确认零 diff**：源码不动 + ON 轨输入仅值舍入，给出核验方式。
4. **§9.2⑤ e2e 带状三闸用例新建**：逐轮 ⓐ 单步 loss 相对偏差 < ε₁（初值 5e-3）、ⓑ 累积 loss < ε₂（初值 1e-2）、ⓒ mAP 落差 < 2%（不可测记 N/A）；外加全程无 NaN + PR 低阈值段不塌；首轮实测后按「实测最大相对偏差 ×2」校准一次并留归因记录（禁止事后顺手放宽）。
5. **已修项 ON 下保持验证（修复轮④）**：① 换人探针（Jaccard 0.7 仍成立）；② 候选池探针（成员资格/面积比分布不漂移）；③ min_pos_iou 过滤边界漂移（ON vs OFF 同数据对照）。denom_scope 按缺省 sample。
6. **P2-前置真实数据集过闸（ON 轨放开前置）**：同数据同 seed OFF vs ON 终端 logits 低 conf 段分桶对拍；判读归用户；偏移分支见 §4。
7. **OFF 轨门禁（每阶段必跑）**：全量套件 + hex box/dfl + FNV 现状零变化。

### 1.2 前置状态（父会话 2026-10-14 已核实，直接采用）

| 项 | 值 |
|---|---|
| HEAD | `f7476c03`（用户并行 checkpoint：SPPF mid_channels + DetectHead branch_depth r1+r2） |
| 工作区 | 大量未提交 fp16 P0-P3+T4 改动（约 37 修改 + 6 新增）；detect_head/sppf 部分 fp16 接线已被用户扫进 `f7476c03` |
| 用户并行路径（不得触碰） | `include/rhi/directx12/dx12_context.h`、`include/rhi/multi_gpu.h`、`vcpkg.json`、`detect_head_operator.cpp` 未提交 DFL 注释、docs 下大量删除/新增 |
| 门禁基线（全部绿） | `test_fp16_ops` 25/25、`test_gpu_batch_norm_fp16` 9/9、`test_yolov8_loss` 34/34、`test_grad_scaler` 6/6、`test_fp16_convert` 8/8 |
| 测试 exe | `build/tests/Release/neural_network/`，VS18 生成器 Release |
| OFF 基线 | hex total 实测 `0x41C80FC9`（box=`0x3F551B71` / dfl=`0x41300FC2`）、FNV `0xf14b8c5450fc0b08` |
| 既有失败（范围外） | `test_conv_bn_silu_fusion` 退出 0xC0000005（既有已知 AV，内容绿）；`test_gl_command_batch.batch_release_reacquire` 预存红 |

### 1.3 已核实的 P4 相关代码现状（探查结论，决定 P4 是「验证为主」还是「实现为主」）

- **detect_head 接入已就位**：头 1x1 卷积经 `cls_heads_[i]/reg_heads_[i]->forward_device`（`detect_head_operator.cpp:792/:800`）下沉到 Conv2d 前向——P2 conv fp16 变体自动生效；组装核 `pick_shader` 已接（`:844-851`）；终端输出存储随输入 dtype（`:826-830`）；各尺度输入 dtype 一致性守卫（`:735-742`）。**P4 对 detect_head 是联调验证，不是接线实现**。
- **终端转换收口已实现**：`compute_context.h:345`（`download_from_gpu` fp16→fp32）、`:399`（multi）、`:464`（multi_ptrs）——loss 拿到的恒 fp32。
- **c2f 工作区已有 4 处 dtype 接线（未提交）**：`c2f_operator.cpp` cat 缓冲（`:795` 一带，`gpu_flows_[0].gpu.dtype()`）、sanitize_zero（`:869` 一带）、grad_f（`:1012` 一带）、grad_cv1（`:1113` 一带）——P4 验证对象即这 4 处 + 子算子继承。
- **c2f/detect ON 臂测试覆盖现状 = 零**：`test_fp16_ops.cpp:21-24` 头注明言「本文件仍不设 c2f ON 臂」「detect_assemble 数值对拍：复杂 harness，随 P4 e2e（登记）」；`test_gpu_c2f.cpp` 22 用例全 fp32 对拍（无 fp16 关键词）。
- **ciou/dfl 源码零 fp16 改动已成立**：`git status -- src/AI/neural_network/loss include/AI/neural_network/loss` 干净；loss 目录 rg `fp16|autocast|half_bits|GpuDType` 零命中。
- **P2-前置合成链 preflight 已交付**：`test_fp16_ops.cpp:1037-1123`（5 桶偏移表 + `envelope_ok` 硬断言，2026-10-13 实测过）；**真实数据集版待做**（`:1035/:1122` 注释明登）。
- **`test_yolov8_e2e` 不能挂三闸**：该文件（`tests/ai/neural_network/test_yolov8_e2e.cpp`，337 行）是纯结构验证——配置解析/DAG 构建/拓扑/router/推理引擎构建，**无训练、无 loss、无 seed/dataset 消费**；三闸载体须新建（载体先例见 §3.2）。

## 2. 改动文件清单

> 分「须改/新建」与「预期零改动」两类。所有行号为 2026-10-14 实况（方案旧行号漂移见末节回报）。

### 2.1 须改 / 新建

| # | 文件 | 改什么 | 备注 |
|---|---|---|---|
| 1 | `tests/ai/neural_network/test_gpu_c2f.cpp`（或 `test_fp16_ops.cpp` 尾部） | **新增 c2f ON 臂用例**：`precision_scope(true)` 下 forward GPU vs fp32 参考容差对拍 + backward ON vs CPU 对拍（同 P2 反向链口径），短链 shortcut/无 shortcut/batch2 三形态至少各 1；同时解除 `test_fp16_ops.cpp:21-24` 头注「不设 c2f ON 臂」登记（若选在后者做则同文件改注释） | **判定分支**：ON 臂若跑不通、且修复点超出「4 处 dtype 接线 + 子算子继承」（即需要动 c2f 编排结构/路由/缓冲生命周期）⇒ **设计回退信号**：立即停手，回报「c2f 零编排层改动假设失败 + 具体缺口」，等用户裁决，不擅自改编排层 |
| 2 | `tests/ai/neural_network/test_yolov8_fp16_e2e.cpp`（**新建**） | §9.2⑤ 带状三闸 e2e 用例（详见 §3.2 设计） | 载体先例：`test_yolov8_batch_train.cpp`（SynthDet 合成数据 + `TrainResult.losses` 断言）+ `test_dag_trainer.cpp:699-709`（同进程双臂背靠背先例）+ `test_yolov8_train_attrib_probe.cpp`（apple 真机 smoke 模式先例） |
| 3 | `tests/ai/neural_network/CMakeLists.txt` | 登记 #2、#5 新目标（`mylib_add_executable` + `target_link_libraries` + `add_test`，照 `:1590-1613` test_fp16_ops 段 / `:886-895` batch_train 段先例；ON 轨需真机 ⇒ 按 attrib probe `:1451-1458` 补链 GL+DX12 口径） | 新目标须补 RHI 后端链接（全局存在性宏符号面口径） |
| 4 | `tests/ai/neural_network/test_cqglw_taa_churn_probe.cpp` | **新增 ON 臂（round-trip 臂）**：S5-arms 同场景同种子，全部合成 pred 输入经 `core::float_to_half_bits`→`half_bits_to_float` 舍入后重跑，断言 ema 臂 `meanJ > 0.7` 仍成立（`:793` 既有硬断言同阈值）；旧 6 用例与其断言不动 | 分配器全 CPU fp32 ⇒ fp16 影响分配器的唯一通道 = 输入值舍入（设计依据见 §3.3①） |
| 5 | `tests/ai/neural_network/test_fp16_lowconf_realdataset.cpp`（**新建**） | P2-前置真实数据集双臂对拍工具（详见 §4） | 合成链 preflight 先例 `test_fp16_ops.cpp:1037`；数据加载先例 attrib probe 头注 `:27-33` |
| 6 | `tests/ai/neural_network/test_cqglw_taa_cand_pool_probe.cpp` | **新增 ON 臂**：三臂合成 pred 经 half round-trip 后复跑，断言 VERDICT 三元组不变、候选池成员资格逐锚一致、面积比分布（分桶计数）不漂移 | 只读探针性质保持（缺省零 src/include 改动） |
| 7 | `tests/ai/neural_network/test_cqglw_taa_targeted.cpp` | **追加** min_pos_iou ON 对照用例（新 case，不改既有 `:2039/:2100/:2135/:2171` 四用例与金标）：边界构造（IoU=0.3±δ 贴线样本）经 half round-trip 后断言过滤归属与 OFF 一致；δ 取 half ulp 在该 IoU 量级的可解释上界 | 若同数据真实对照需要训练产出 pred ⇒ 并入 #2 e2e 采集（§3.3③） |
| 8 | （可能）`tests/ai/neural_network/test_fp16_ops.cpp` | dfl/ciou「ON 轨输入仅值舍入」对拍断言可挂此文件（若不并入 #2）：终端 logits 经 round-trip 后跑 `Yolov8Loss::compute`，断言与 fp32 直喂的 loss 差仅值舍入量级、且无 NaN | 源码零改动（§2.2-3） |

### 2.2 预期零改动项（P4 改动清单里明确「不动」的）

| # | 对象 | 理由 |
|---|---|---|
| 1 | c2f 编排层（`c2f_operator.cpp` 除工作区已有 4 处 dtype 接线外） | 方案 §7.1 预期零编排层改动；需改 = 回退信号（§2.1-1 判定分支） |
| 2 | `detect_head_operator.cpp/.h`（生产代码） | §1.3 已核实接线全部就位；P4 只联调验证。⚠️ 其中未提交 DFL 注释为用户并行改动，**不得触碰** |
| 3 | `src/AI/neural_network/loss/` + `include/AI/neural_network/loss/` + `core/ciou_geometry.h` | ciou/dfl 零 diff 的核心承诺；P4 前提已成立（git status 干净 + 关键词零命中），P4 只加核验 |
| 4 | `compute_context.h` 转换收口三函数 | P2 已落地（`:345/:399/:464`）；联调只消费不修改 |
| 5 | `dag_trainer.cpp` 精度管道（`precision_scope :273`、GradScaler `:281-282/:1704/:1784/:1802`） | P0/P1 已落地；三闸只读 `TrainResult` |
| 6 | loss 白名单 / NetworkConfig / RHI 公有接口 | C7/C8 红线：精度不进 loss 白名单、不进网络配置、dispatcher 公有接口不动 |
| 7 | `batch_norm_operator.cpp:222-223`（running 唯一写点） | C3：ON/OFF 两轨同态，P4 不碰 |
| 8 | 探针既有断言与金标（churn 旧 6 用例、cand_pool 只读性质、targeted 四个 min_pos_iou 用例、FNV/hex 基线） | 追加臂不动旧臂（先例：churn S5「不改旧 6 用例与其断言」） |

### 2.3 不在 P4 范围

- 「终端 logits 强制 fp32」开关（TrainConfig 新字段）——**仅当** §4 分支流程判定「偏移」时才上，属条件改动，开工前不存在。
- P5 性能 A/B、P6 路线 B、demo 菜单（T4 已完成）。
- GPU 反向 fp16 扩展到 detect_head 反向（阶段 2 预留，R9：反向仍 CPU 不动）。

## 3. 测试门清单

### 3.1 OFF 轨门禁（每阶段必跑，零新用例，全部纯 CPU 可跑部分 + 既有真机项）

| 项 | 内容 | 断言/容差 | 真机 |
|---|---|---|---|
| OFF-1 | 门禁五基线复跑：`test_fp16_ops` 25 + `test_gpu_batch_norm_fp16` 9 + `test_yolov8_loss` 34 + `test_grad_scaler` 6 + `test_fp16_convert` 8 | 全绿零变化 | `test_fp16_ops`/`test_gpu_batch_norm_fp16` 需 GPU（无 GPU 时其内部 skip 机制照常） |
| OFF-2 | P4 相关既有套件：`test_gpu_c2f` 22、`test_yolov8_e2e` 6（实数 DEBUG_TEST=6）、`test_yolov8_batch_train` 1、`test_cqglw_taa_targeted` 54、`test_cqglw_taa_churn_probe`、`test_cqglw_taa_cand_pool_probe` 2、`test_batch_grad_scale`（FNV） | 全绿；churn/cand_pool 旧臂断言零变化 | churn/cand_pool/targeted 纯 CPU |
| OFF-3 | hex 位级：`test_yolov8_loss` 打印 total/box/dfl | box=`0x3F551B71`、dfl=`0x41300FC2`、total 实测对照 `0x41C80FC9`（引用前先实测，交接 §2.2-5 纪律） | 纯 CPU |
| OFF-4 | FNV：`test_batch_grad_scale` / `test_cqglw_taa_size_select_probe` | `0xf14b8c5450fc0b08` 现状零变化 | 纯 CPU |
| OFF-5 | 套件总盘（对照 R1 验收口径 10 套件 241 用例 + P0-P3 新增） | 现状零变化；**引用总数字前先实测**（工作区含未提交改动，README 可能漂移） | 混合 |

### 3.2 ON 轨三闸（§9.2⑤ e2e 带状容差，新用例设计）

**载体**：新建 `test_yolov8_fp16_e2e.cpp`，同进程双臂背靠背（先例 `test_dag_trainer.cpp:699-709` 的 `run_cpu(false)`/`run_cpu(true)` 模式，此处为 `run(device=RHI, autocast=false/true)`）。**双臂前置断言：起始权重位级相同**（同 seed `init_params` 确定性初始化后显式断言，协议与 §4.1 对拍协议①同款——位级不同即停，不进三闸）。

**用例分两档**（都做）：

| 臂 | 数据 | 轮次 | 路径 |
|---|---|---|---|
| 档A（快，进 CTest） | `SynthDetDataset`（`test_yolov8_batch_train.cpp` 内既有夹具）或 zhizhiworkroom（10 图 ndjson，`examples/yolov8_demo/res/datasets/zhizhiworkroom.ndjson`） | 短程 5-10 epoch、batch 小、seed=42 | 真机（ON 臂需 device=RHI） |
| 档B（真实分布，可 smoke） | apple 数据集（`examples/yolov8_demo/res/datasets/apple-forked-on-8-25-2026coco`，741 图 COCO；加载照 attrib probe 头注 `:27-33` 的 4 参 `data::DetectDataset(coco_path, images_dir)`，路径先例 `test_yolov8_gen_gap_probe.cpp:240-243`） | smoke 模式 `argv[1]`（先例 attrib probe `:53-56`），epochs 短 + `val_interval` 短 | 真机（GL 或 DX12；建议与基线门禁同后端） |

**前置地板检验（必须先于三闸判读）**：GPU 训练非确定性未知 ⇒ 先跑 **OFF-OFF 复现性地板**（同 seed 同配置 OFF 臂连跑两遍）：
- 若 OFF-OFF 逐轮 loss 相对偏差 ≈0（确定性）⇒ 三闸直接对 ON-OFF 判。
- 若 OFF-OFF 本身有偏差 D0 ⇒ 三闸阈值必须与 D0 分开记账（`|ON−OFF|` 显著大于 `D0` 才算 ON 引入），并在归因记录里写明地板值——**不许把地板当 ON 偏移，也不许拿地板当借口放宽**。

**三闸断言（逐轮）**：

| 闸 | 公式 | 初值 | 校准纪律 |
|---|---|---|---|
| ⓐ 单步 | `\|ON_epoch_i − OFF_epoch_i\| / \|OFF_epoch_i\| < ε₁`（`TrainResult.losses` 逐元素，`dag_trainer.h:165`） | ε₁ = 5e-3（≈10×2⁻¹¹；推导 `ε₁ = k·2⁻¹¹·√n_eff`，交接 §2.2-2 已定 2⁻¹¹ 口径） | 首轮实测取最大相对偏差，按 **×2** 校准一次并写归因记录（文件内注释：实测值/校准后值/差异解释）；禁止事后顺手再放宽 |
| ⓑ 累积 | `\|ΣON − ΣOFF\| / ΣOFF < ε₂`（独立定标，不从 ε₁ 外推） | ε₂ = 1e-2 | 同上 ×2 一次 |
| ⓒ mAP | `\|AP_ON − AP_OFF\| < 2%`（绝对百分点） | `TrainResult.pr_curve.average_precision`（`dag_trainer.h:186`） | 由 `vis_cfg.pr_curve.enabled=true` 填充（`dag_trainer.cpp:1976-1977`）；短轮次 val 未产出有效 PR ⇒ 记 **N/A** 并写明原因（「条件可测」） |
| 附加① | 全程无 NaN | `std::isfinite` 逐 loss；两臂皆查 | 任一轮 NaN = 红 |
| 附加② | PR 低阈值段不塌 | `pr_curve` 低阈值（高 recall）段 precision 不出现 OFF 臂有值而 ON 臂为 0 的塌陷；档B apple/zhizhi 上可判 | 不可测同 ⓒ 记 N/A |
| 附加③ | ciou/dfl 零 diff 联动断言（**双语义，勿混读**） | (a) 下载收口自证：同一份 fp16 位型终端 logits，经 `download_from_gpu`（`compute_context.h:345`）收口展开的 fp32 直喂 loss，vs 该 fp16 位型直接 half→float 转换后喂 loss ⇒ **位级一致**（验证收口②本身零损）；(b) 值舍入口径：收口 loss vs **原始 fp32 logits** 直喂 loss 的差 ⇒ **仅舍入量级**（loss 全 CPU fp32 零改动，差异只能来自 logits 值舍入），进三闸 ε 体系判，**不做位级断言**——「ON-loss vs OFF-loss 位级对拍」不是本项语义，禁止这样读。可如 §2.1-8 挂独立小用例 | (a) 位级；(b) 舍入量级（同 §2.1-8 口径，进三闸 ε） |

**记录**：每用例打印 `[P4-E2E] epoch=… loss_off=… loss_on=… rel=…` + 最终三闸 PASS/FAIL 汇总行；校准归因写入测试文件头注。

### 3.3 已修项三探针（修复轮④，ON 下保持验证）

| # | 探针 | 测试文件与断言位置 | ON 臂设计 | 容差/阈值 | 真机 |
|---|---|---|---|---|---|
| ① | 换人探针（Jaccard 0.7） | `test_cqglw_taa_churn_probe.cpp`；硬断言在 `:793`（`meanJ > 0.7`，S5-ema 臂，头注 `:42/:696-698` 载明「不放宽阈值」） | **round-trip 臂**：S5 同场景同种子，合成 pred/logit 输入全部过 `float→half→float`（`core/fp16.h` 单源 RNE）后重跑，**断言与 OFF 臂同款 `meanJ > 0.7`**；旧臂不动 | 0.7 硬阈值不放宽；round-trip 本身零成本、确定性 | 纯 CPU |
| ② | 候选池探针（成员资格/面积比） | `test_cqglw_taa_cand_pool_probe.cpp`（2 用例；头注 `:5` VERDICT=partial/yes/yes） | 同 ① round-trip：复跑三臂合成 × 阶段A/B 交叉核对，断言 (a) VERDICT 三元组不变；(b) 逐锚成员资格（S1 中心∈GT ∧ IoU>0 ∧ min_pos_iou）与 OFF 臂逐位一致的锚数差 = 0（或超差逐锚归因）；(c) 面积比分桶计数不漂移（分桶边界打印对照） | 成员资格是布尔判定，允许的翻转仅限「IoU 恰在半 ulp 边界」的贴线样本——出现即逐锚归因，不能解释 = 红 | 纯 CPU |
| ③ | min_pos_iou 过滤边界漂移 | `test_cqglw_taa_targeted.cpp` 既有四用例 `:2039/:2100/:2135/:2171`（**不动**）+ 新追加 ON 对照 case（§2.1-7） | 层(a) 合成边界构造 round-trip：IoU=0.3±δ 贴线锚经半精度舍入后，断言过滤结果与全 fp32 一致或差异可归因（δ=half 在 0.3 量级的 ulp 折算）；层(b) **同数据对照**：e2e 档B（apple 同 seed 同数据）OFF/ON 各跑，采集分配器 `min_pos_iou` 过滤带内候选，对照过滤翻转率——载体可参考 `test_yolov8_wgeo_monitor_probe.cpp:631` 的 `tc.assigner_params["min_pos_iou"]=0.2` 注入先例 | 贴线样本翻转必须能归因到具体 half 舍入；无归因翻转 = 红 | 层(a) 纯 CPU；层(b) 真机 |
| 附 | denom_scope | 按缺省 `sample`（交接纪律；`batch` 臂待 apple A/B 实训定案，不并入 P4） | — | — | — |

### 3.4 P2-前置门（ON 轨放开前，详见 §4）

| 项 | 内容 | 断言 | 真机 |
|---|---|---|---|
| G-1 | 合成链 preflight（既有） | `test_fp16_ops` 内 `terminal_logits_lowconf_preflight`（`:1037`）envelope_ok=yes | 真机（GL fixture） |
| G-2 | 真实数据集双臂分桶表 | 硬断言 = 数学包络（照 preflight `k_dot_eps` 口径）；**业务判读「显著偏移」归用户**（表即交付物） | 真机 |
| G-3 | 分支流程 | 无显著偏移 → 放开 ON（P4 三闸/探针跑真机 ON 臂）；偏移 → 先上「终端 logits 强制 fp32」开关（TrainConfig 进字段）再开 ON，且开关两臂各留一档回归 | 真机 |

## 4. P2-前置真实数据集过闸安排

**时点**：P4 首项（在三闸/探针真机 ON 臂之前）；合成链 preflight 已过（envelope_ok=yes），BN P3 已落地 ⇒ 真实 YOLOv8 全链现可 ON 跑（交接 §4 已确认）。

### 4.1 数据集与入口

| 项 | 安排 |
|---|---|
| 数据集 | **首选 apple**：`examples/yolov8_demo/res/datasets/apple-forked-on-8-25-2026coco`（741 图，COCO `annotations/instances.json` + `images/`，与 attrib probe / apple A/B 实训同源——与当前小目标排查语境一致，R4 动机正是它）；**备选小集**：`zhizhiworkroom`（10 图 ndjson，快）。**无需用户提供**（仓内已探明；若用户想换数据集再行确认） |
| 运行入口 | 新建 `tests/ai/neural_network/test_fp16_lowconf_realdataset.cpp`（CTest 目标，登记 CMake）；数据加载照 `test_yolov8_train_attrib_probe.cpp` 头注 `:27-33`（`data::DetectDataset ds(coco_path, images_dir)` 4 参构造，img_size 640 / cache_size 32）；网络 = `YOLOV8N_JSON` 预设 + `build(config, &ds)`（num_classes auto） |
| 对拍协议 | ① 同初始权重：同 seed 构建两份（或一份权重显式同步——用 `init_params(seed)` 确定性初始化后复制，具体以「两臂起始权重位级相同」为断言）；② 同数据同 seed：取固定 K 个样本（train 前 N + val 全部，固定索引不 shuffle）；③ OFF 臂前向收集终端 logits（`router.get_as_cpu` 口径同 `dag_trainer.cpp:1541` terminal_dl），ON 臂同法；④ 按 conf 分桶对照。**不做训练**（预检只需前向分布，省时且免训练非确定性混杂）；训练全程版由三闸承担 |
| 分桶表模板 | 沿用 `[PREFLIGHT]` 5 桶（照 `test_fp16_ops.cpp:1088-1094`：\|l\|<0.1 / 0.1-0.5 / 0.5-1.0 / 1.0-4.0 / ≥4.0）**外加 conf 轴**（sigmoid 后 conf<0.01 / 0.01-0.05 / 0.05-0.25 / ≥0.25 四桶），每桶输出 `n / mean\|diff\| / max\|diff\| / OFF 分位数 vs ON 分位数（p50/p90）`；重点行 = 低 conf 桶 + 小目标 GT 关联样本（可用标注框面积过滤打标） |
| 执行者 | 实现者子代理跑出表；**判读归用户**（「无显著偏移→放开」的业务裁决）；判读结论进 P4 完工回报 |
| 分支流程 | 表判「无显著偏移」→ 进入 §3.2/§3.3 真机 ON 臂；判「偏移」→ **停**，先实现「终端 logits 强制 fp32」开关（`TrainConfig` 新字段，detect head 输出→loss 下载边界保 fp32，链路其余 fp16；开关 OFF/ON 两臂各留一档回归）后重过本闸。**若启用该开关（TrainConfig 新字段 = 公共头变更），按交接 §5-9 口径验证：至少一个真实 TU include 该头并编译通过** |

### 4.2 过闸完成判据

- G-1 envelope_ok=yes（已过，复跑确认）；G-2 分桶表交付 + 用户判读结论落档；G-3 分支落实（直接放开，或开关两档回归绿）。
- 过闸前：P4 的三闸真机 ON 臂、探针层(b) 真实对照**不跑**；纯 CPU round-trip 臂（§3.3 层(a)）不受此门限制可先行。

## 5. 执行顺序

```
第1步  实现者子代理·纯CPU批次：
       c2f ON 臂用例（§2.1-1）→ ciou/dfl 核验（grep + 对拍断言 §2.1-8）
       → 三探针 round-trip 臂（§2.1-4/6/7 层a）→ OFF 轨门禁 §3.1 全跑
       [真机：仅 OFF-1/2 中 GPU 用例需卡；其余纯 CPU]
第2步  质量门子代理：审 diff（对照 §2.2 零改动清单逐项核）+ 复跑 OFF 门禁
       + 亲跑新用例；发现 P0/P1 → 第3步修复轮 → 重跑门禁
第3步  （仅当第2步有红）实现者修复轮 → 质量门复审
第4步  实现者·真机批次（P2-前置过闸，§4）：
       G-1 复跑 → G-2 真实数据集分桶表 → 交用户判读
       ├─ 无偏移 → 继续
       └─ 偏移 → 先上 fp32 开关（条件改动）→ 重过闸 → 继续
第5步  实现者·真机批次：e2e 三闸（§3.2，先 OFF-OFF 地板 → OFF/ON 双臂）
       + 探针层(b) 同数据对照（§3.3③）→ 首轮实测 → ε ×2 校准一次 + 归因记录
第6步  质量门子代理·真机复审：三闸/探针/校准记录 + OFF 轨终跑
第7步  完工回报（格式 §7）→ 用户裁决是否进入 P5
```

- **每步之间不 commit**（施工纪律 §5-7）；第 1 步纯 CPU 可先行、不必等真机窗口。
- c2f 判定分支触发（§2.1-1）⇒ 立即停在第 1 步回报，不进第 4 步。
- 性能观测（若有）同 exe 同构建，与 3.9→4.2 s/step 取证隔离（R5）；P4 不下性能结论（P5 才做）。

## 6. 风险与陷阱对照（方案 §11 + 交接 §2.3，摘 P4 相关）

| # | 风险/陷阱 | 来源 | P4 处置 |
|---|---|---|---|
| T1 | **OFF 轨铁律 autocast=0 位级一致**；分支隔离，禁重构顺手改缺省路径运算顺序 | C1 / 交接 §5-1 | §3.1 每批必跑；探针新臂只追加不改旧断言 |
| T2 | **set_shader 缓存键 name 优先** ⇒ fp16 变体一律经 `fp16_select.h::pick_shader`，禁手写三元共名 | R6 / 交接 §2.3 | e2e/探针若新建 GPU 调用点，检查必过 pick_shader；`test_fp16_ops::pick_shader_independent_names_cpu`（`:248`）已在盯 |
| T3 | **packed half 双线程 RMW**：写端必须原子 And+Or 定式（掩码不相交、And 先于己 Or） | 交接 §2.3 | P4 不新写 packed 写端；c2f ON 臂若暴露既有写端问题按归因上报不擅改 |
| T4 | **fp16 分配字节 word 取整 `ceil(n/2)*4`**（奇数长度欠 2 字节越界） | 交接 §2.3 | c2f cat/grad 缓冲多为偶数，但 batch×ch×HW 奇数形态用例（batch2/odd 通道）须覆盖 |
| T5 | **`backward_anchor_dtype()` 是 ON 轨反向 dy 上传统一锚**（非 `active_dtype()`） | 交接 §2.3 | c2f ON 臂反向对拍时核对调用走锚函数 |
| T6 | **upload/download 以 `gt.dtype()` 为唯一权威**（形参仅兼容） | 交接 §2.3 | 联调只走既有收口，不绕过 |
| T7 | **detect_head 反向仍 CPU（阶段 1）**：ON 轨反向大头在 fp32，性能预期与联调范围都不含反向 | R9 / `.h:21` | 三闸判 loss 不判速度；不动 `backward_multi` |
| T8 | **终端 logits 低 conf 舍入可能掩盖 A2/min_pos_iou/size_select_gamma 修复或加重小目标塌陷** | **R4（P4 首要风险）** | §4 P2-前置过闸为 ON 放开强制前置；§3.3 三探针为训练全程回归性复验 |
| T9 | **GPU 训练非确定性**（未量化）可能吞掉/伪造三闸信号 | 本轮新增设计点 | OFF-OFF 地板先行，三闸与地板分账记归因 |
| T10 | **ε 校准纪律**：先量化定死再开 ON；首轮 ×2 校准一次留归因；禁事后顺手放宽 | §9.2⑤ 量化前置 / 交接 §5-10 | 校准记录进测试文件头注；质量门审「有无第二次放宽」 |
| T11 | **3.9→4.2 s/step 回退取证混淆** | R5 / 交接 §2.4 | 同 exe 同构建；P4 不做性能结论 |
| T12 | `test_conv_bn_silu_fusion` 退出 0xC0000005 = 既有已知 AV | 交接 §2.4 | 门禁判读按「内容绿 + 已知 AV」口径，不归咎 P4 |
| T13 | BN running 唯一写点 = `batch_norm_operator.cpp:222-223`（GPU 前向无写点是既有行为） | R7 / 交接 §2.3 | ON/OFF 同态，P4 不碰不「顺手修」 |
| T14 | 用户并行路径（`dx12_context.h` / `multi_gpu.h` / `vcpkg.json` / DFL 注释 / docs）混在工作区 | 交接 §3 | P4 diff 白名单 = §2.1 列表；发现 diff 越界先问用户（ADR 2026-10-07 先例） |
| T15 | 「移植/旧跑过」不作金标；容差紧起步逐超限归因 | 交接 §5-10 / 既有纪律 | 三闸超限先归因再谈阈值 |

## 7. 回报格式模板（P4 完工回报照此填）

```
【P4 完工回报】
- 改动文件清单：逐条 file:line + 一句话改了什么；预期零改动项列「未触碰」核对结果
- 测试门逐项：
  · OFF 轨：五基线数字原样（25/9/34/6/8 …）+ hex box/dfl/total 实测 + FNV + 套件总盘
  · ON 轨三闸：ε₁/ε₂ 初值与校准后值 + 归因记录摘要 + ⓐⓑⓒ 各 PASS/FAIL + NaN/PR 结论
  · OFF-OFF 地板：复现性偏差 D0（值 + 判定分支选择）
  · 三探针：①meanJ 值 vs 0.7 ②VERDICT/成员资格/面积比结论 ③边界翻转归因
  · P2-前置：分桶表路径 + 用户判读结论（无偏移/偏移→开关档位）
- 真机或纯 CPU：逐项标注（哪些真机 GL/DX12、哪些纯 CPU）
- 遗留风险：新发现 + 与 §6 对照；c2f 判定分支是否触发
- 方案偏差回报：「方案 §x.x 说 Y，实况为 Z（file:line）」——按实况施工，不回改方案
```

---

## 附：方案偏差回报（本轮探查，按实况施工不回改方案）

| 方案/交接所载 | 实况（2026-10-14 实读） |
|---|---|
| 方案 §2.1 `dag_trainer.h:44`「现无精度字段」 | 结构体 `TrainConfig` 起于 `:44`；三字段已落地于 **`:62-65`**（`autocast` / `loss_scale_init` / `loss_scale_growth_interval`） |
| 方案 §2.2 scope 挂 `dag_trainer.cpp:243` | `precision_scope` 在 **`:273`**；GradScaler 构造 **`:281-282`** |
| 方案 §4 缩放点 `:1653`/`:1724`、解除 `:1734` 前、opt_step `:1733-1734` | 缩放 **`:1704-1705`**（检测分支）/ **`:1784-1785`**（非检测）；解除 **`:1802-1803`**；`opt_step` segment **`:1810`** |
| 方案 §3.2/§9.2⑥ terminal_dl `:1493`、cpu_taa_loss `:1521`、grad_epilogue `:1369` | terminal_dl **`:1541`** 与 **`:1734`**；cpu_taa_loss **`:1569`** 与 **`:1749`**；grad_epilogue **`:1417`**；另有 prologue_upload `:482`、compute_batch `:795/:1407`、close_drain `:426/:831` |
| 方案 §5.2 running 唯一写点 `:189-190`；交接 §6 `:191-192` | **`batch_norm_operator.cpp:222-223`**（两版文档均漂移） |
| 方案 §2.2 demo `build_train_config:197` / 交接「demo `autocast=true`」 | `train_yolov8.cpp:89`（`autocast = true` 默认）；透传 **`:222`**（cfg.autocast = app_cfg.autocast） |
| 方案 §10 P4 载体写「`test_yolov8_e2e` 短轮次」 | `test_yolov8_e2e.cpp` **无训练环节**（6 用例纯结构验证）⇒ 三闸须**新建** `test_yolov8_fp16_e2e.cpp`（§2.1-2）；分段计时/loss 数据面在 `TrainResult` 与 `segment_timer`（§3.2） |
| 方案 §9.1 hex total `0x41B8CA1C` | 已失效（交接 §2.2-5 裁决）；实测 **`0x41C80FC9`**，box/dfl 仍符 |
| 方案 §9.2⑤ ε₁ 推导 `2⁻¹²` | 交接 §2.2-2 已改判 **2⁻¹¹**（RNE unit roundoff），初值 5e-3 不变 |
| 方案 §7.1 c2f「预期零编排层改动」 | 工作区已有 4 处 dtype 接线（cat/sanitize_zero/grad_f/grad_cv1，未提交）——属 P2 遗留验证对象；`test_fp16_ops` 头注已登记「不设 c2f ON 臂、detect_assemble 对拍随 P4 e2e」⇒ P4 负担 = 新建 ON 臂 + 判定分支（§2.1-1） |
| 交接 §4「真实 YOLOv8 数据集双臂对拍现可跑」 | 数据集仓内已探明（`examples/yolov8_demo/res/datasets/` 6 套：apple 741 图 / zhizhiworkroom 10 图 / puss-anime / weeds / 123 / 4），**无需用户提供**；入口与协议见 §4 |
| 方案 §3.3②(c)「面积比分桶计数不漂移」 | r1 实测：S3 成员资格差=0、VERDICT ON==OFF，但 f05/f10 分桶计数在 29 个 GT 漂移（patho=9 + mixed=20）——归因=合成臂构造上恰含 ratio=4.0/2.0 **原子**、`reasonable_*` 仅 1e-6 贴线容差，half 舍入必然击穿（gt06 121→0 全灭即全为 4.0 原子）；**处置=接受构造性贴线漂移，以 (a) ON==OFF VERDICT + (b) 成员资格=0 + POOL_RT_RATIO 逐锚归因证据行把关**，不做 =0 硬断言（见 `test_cqglw_taa_cand_pool_probe.cpp` 测试 3 头注与质量门 P1-2 修复轮） |

# yolov8-pose变体预设与v3-pose完整训练及model侧联动与输出目录统一

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-26T02:42:37.344Z
> 会话：s-e654111108（session-c6017fce-2edc-4dee-840e-5e27318607f7）
> 路线裁定：A 段（路线 1，共享最终质量轮）：T1 → T2 → T3 → T4 → 最终质量轮（全量编译+数据提取+跨模块对比，覆盖 T1-T4 全部验收）；随后 T5（路线 2 独立闭环，自带全量质量轮）。全部子任务串行执行，任一子任务按 实现轮→只读质量轮→（未过）修复轮→修复审查轮 推进；A 段一旦开始必须全部完成才可跳出。

---

## 0. 目标与范围

按 python 先验程序（E:\文档\work_space\python\除草机-框选-关键点模型）的 yolov8n-pose 模型结构，在 include/AI/neural_network/config/yolov8_pose_presets.h 落两条预设（标准 yolov8n-pose + 框选-关键点魔改变体 kpt_shape=[3,3]/flip_idx=[0,1,2]，num_classes 按 D10 由数据集派生），组织方式仿现有 yolov8_presets.h（命名空间+编译期字面量+独立 POSE 共享尾宏，尾段为 pose_head 与 kpt loss 键）。pose 训练能力全部落 v3 执行器：trainer 补 kpt/det+kpt 任务声明（现只声明 det，trainer.cpp:570）→ kpt 损失接通（v3/loss 已有 kpt 项）→ pose_head 训练态反向承载（实现轮先探针判定训练图形态，含 pose_head 复合算子则补 CPU backward 与 GPU 前/反向着色器，着色器按用户要求继承 yolov8n 前向+反向的全部优化方案、不参考库内 pose 前向）→ 参数更新 → 用户已入库的辣椒苗 DSWY 数据集（examples/model/res/datasets/辣椒苗，5 类/131 标注/13 关键点正例）真实数据 e2e 训练（loss 下降、kpt 指标、同 seed 位级一致）。v1 冻结不动，仅在 UI 状态行对 pose 显示拒绝并阻止进入（推理与训练两入口）。class_name.txt 扩展关键点槽位（向后兼容纯类名行），颜色不入文件、由程序按条目数推导；model 侧框绘制由固定绿改按类多色，并经黑盒层扩展（V3FrameOutcome 增 kp 字段）尽量绘制关键点数据。D3D12/DXC 遗留问题按调研修正后的口径处理：建全局输出目录统一登记点、修复未配置的 target（my-cloud、根 mylib_runtime_hwinfo）平铺，不动 Platform.cmake 每 exe 一份部署口径。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 预设落盘** | 文件为 include/AI/neural_network/config/yolov8_pose_presets.h（用户裁定：修正原文 presete/.hpp 拼写与扩展名，随目录 .h 约定），含两条预设：YOLOV8N_POSE_JSON（上游 yolov8-pose.yaml 结构原样）+ 框选-关键点魔改变体（python 真源结构键 kpt_shape=[3,3]、flip_idx=[0,1,2]；num_classes 按 D10 处理）；组织方式仿 yolov8_presets.h：命名空间 AI::neural_network::yolov8::presets + 编译期字符串字面量 + 独立 MYLIB_YOLOV8_POSE_SHARED_TAIL 宏（不得复用现有 tail：pose 尾段 connections 是 pose_head 非 detect、loss.params 带 kpt 键），用完 #undef | 两条 JSON 均过 ConfigParser::parse_json/validate 的单测；魔改条与 python configs/dataset.yaml 结构键逐键一致（kpt_shape/flip_idx/层结构；num_classes 按 D10 以数据集派生为准）、标准条与上游 yolov8-pose.yaml 层结构逐层一致；MODEL_PRESETS 注册两条；开发手册 config 页同轮同步 |
| **C2 v1 冻结与 pose 显示拒绝** | v1 训练语义冻结件（src/AI/neural_network/training/dag_trainer.*、loss/yolov8_loss.*、versioning/checkpoint_io.*、data/detect_dataset.*）只读不改；v1 对 pose 的拒绝形态=UI 状态行提示（用户裁定），落在推理子菜单状态行与训练配置菜单两处入口：识别到 pose 模型/预设时状态行显示不支持并阻止进入 v1 路径；pose 与 v1 的性能/训练改造一律不做 | git diff 不出现冻结件；手动/测试验证两入口的状态行拒绝提示出现且不进入 v1；v1 既有 det 路径回归绿 |
| **C3 DSWY 关键点规则与数据读入** | 训练数据读入严格按 DSWY 协议：v 口径 0=不存在 1=遮挡 2=准确（R1，协议 L93）；所属关键点与通识关键点区分（所属住 annotations[].keypoints、每框恰一个 v>0=V6；通识住顶层 generic_keypoints、一框 0..N）；保护框内部不允许任何 v>0（V7）；v=0 ⇒ x=y=0（V8）；坐标绝对像素。e2e 数据集=用户已入库的辣椒苗 DSWY 数据集（info.protocol_version=1.0、keypoint_v_mapping accurate=2/occluded=1 已与 DSWY 一致）；辣椒苗=保护框（用户裁定原话：「辣椒苗 是保护框。」）——其 101 个标注关键点已全零占位（行为符合 V7），但数据缺 categories[].protected:true 声明，且 keypoint_slot_by_category 将其映射到 slot 0、num_keypoints=3 与保护语义矛盾，按「以 DSWY 为准」修数据补齐保护声明与占位口径，使 V6/V7 对全部 131 标注判绿；训练与绘制侧保护框关键点目标全屏蔽、不绘制关键点；用户提示数据与规则可能有微小差异（裁定原话：「外部的数据集是DSWY成规则前的前体，DSWY与其可能由微小的差异」），凡校验发现与协议不一致，一律以 DSWY 协议为准修正读入或数据，差异逐条落检查点清单，不许静默吞掉；仅当回退使用外部前体数据时才经 dswy_flags 做 1↔2 机械翻转 | 数据读入单测钉住 V5-V8 校验（dswy_validator 全绿）；辣椒苗数据集过协议校验且保护声明修正后 V6/V7 对全部 131 标注判绿；差异清单落检查点；e2e 数据经协议校验后才进训练 |
| **C4 训练态着色器继承 yolov8n 优化方案** | 新增 pose 训练态着色器与会话路径必须继承库内 yolov8n 前向+反向的现有着色器优化方案：GPU 常驻三段式（Prologue/Compute/Epilogue，Compute 段 batch_io=0、参数梯度核内算批尾收、终端预测唯一下载）、录制减负 T-P2（描述符缓存 end_batch 不无条件 clear、UAV barrier 只对本 dispatch 写下一读、flush 审计、DX12 权重合并上传、begin_batch 批录默认）、节点级命令批+批尾一次提交一次 fence（fence 3N→3）、fp16 packed 半字存储（读端 unpack/写端半字原子/累加恒 fp32）、共享内存分块 GEMM、BN 训练态 GPU 零下载、fp16_select 三轴变体防缓存错命中等（清单锚点见调研：conv2d_shader.h:588、batch_norm_shader.h:13-25、2026-09-22 方案 :84-157、train_session.h:51-66）；明确不参考库内 pose 前向实现 | 实现轮对照清单逐项评审；GPU 归因（gpu_stats/telemetry 的 bwd_gpu_core 段）显示 pose 反向节点走 GPU 常驻路径；同 seed 两 v3 实例逐位一致、梯度对拍测试绿 |
| **C5 绘制与 class 条目挂钩** | class_name.txt 每条目扩展关键点槽位信息（与 DSWY keypoint_types / kpt_shape 对应），向后兼容纯类名旧文件；颜色不入文件，由程序按条目数推导（用户裁定原话：「关键点槽位，颜色由程序根据条目数量自行推导即可」）；框绘制替换固定绿（inference_v1v2.cpp:1248、inference_v3_stage.cpp:1013 及标签底色）为按类多色；关键点绘制走黑盒层内部处理：V3FrameOutcome 扩展 kp 字段、v3_build_outcome 搬运，尽量绘制存在的关键点数据，det-only 兜底与既有消费方不破坏；保护框（辣椒苗）不绘制关键点 | 旧纯类名文件读取回归绿；新格式槽位解析单测；≥2 类不同色的绘制验证；有 kp 输出画点、无 kp 模型行为不变；聚合构建绿 |
| **C6 输出目录统一登记点** | 只做：在 cmake 侧建全局输出目录统一登记点（Variables.cmake/ModuleHelpers.cmake 方向），修复未配置输出目录的 target（examples/my-cloud 缺 RUNTIME_OUTPUT_DIRECTORY、根 mylib_runtime_hwinfo.lib 落 build 根）；不动 cmake/Platform.cmake 每 exe 一份的 DXC/D3D12 部署口径，不收敛 68 份 dxcompiler.dll 冗余（用户裁定）；注意 cmake/Variables.cmake 基线已含用户并行改动（M），动工前重新 git status 核对 | 重新配置构建后 my-cloud 与 mylib_runtime_hwinfo 产物落位符合 STANDARDS §4.5/§5 输出路径；既有 target（tests/<cfg>/<模块>、bin/<cfg>/<交付物>）输出无回归（抽查） |
| **C7 STANDARDS 与手册同轮** | 全部改动遵守 STANDARDS.md（命名蛇形/大驼峰、头源分离、注释禁令禁 ** 反引号 围栏 emoji、新测试 debug::test 注册 CTest、examples 结构、§7 自查清单）；涉及模块的开发手册页与代码同轮变更（config/yolov8_presets.md、v3/demo.md、v3/train.md、data/dswy_dataset.md、rhi/dx12_toolchain.md 等对应页） | §7 自查清单逐项过；受影响手册页 diff 与代码 diff 同轮；test_ai 与 examples 聚合目标构建通过 |
| **C8 真实数据 e2e 训练验收** | e2e 数据集=用户已入库的辣椒苗 DSWY 数据集（examples/model/res/datasets/辣椒苗，无需拷贝，用户指认「新入库的标注DSWY格式数据集」）；v3 GPU 路径真实训练：loss 逐轮下降、kpt 指标产出、同 seed 两次运行逐位一致、nan_grad_count=0；训练时长用 TrainerOptions 的 max_train_samples/epoch 数控制，验收看趋势非完全收敛 | e2e 测试或取证脚本产出 EpochStats 序列（loss 下降）入检查点；同 seed 对拍断言绿；test_ai + examples 聚合构建绿 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| pose 预设 | yolov8_presets.h 仅 YOLOV8N/SMALL 两条 det 预设，无 pose | yolov8_pose_presets.h 两条 pose 预设可解析、注册进 MODEL_PRESETS、可驱动训练 |
| v3 pose 训练链 | trainer.cpp:570 只声明 det 任务；pose_head_operator 无反向（failure）无 GPU（supports_gpu 恒 false）；v3/loss kpt 项存在但未接通；lower.cpp 已有 kpt/det+kpt 任务种类登记 | kpt 任务声明→compile_train（train_plan.cpp:203）→kpt 损失→pose_head 训练态反向（CPU+GPU 着色器）→参数更新全链接通，e2e loss 下降 |
| v1 对 pose | 零专门逻辑，pose 模型可静默进入 v1 路径 | 推理与训练两入口 UI 状态行显示 pose 不支持并阻止进入 |
| 框绘制 | 固定绿色两处（inference_v1v2.cpp:1248、inference_v3_stage.cpp:1013），class 条目与颜色零关联 | 按类多色（颜色由程序按条目数推导）+ 关键点数据绘制（黑盒层扩展） |
| class_name.txt | 每行一个类名，无颜色无关键点字段 | 条目含关键点槽位，向后兼容纯类名行 |
| 关键点训练数据 | 用户已入库辣椒苗 DSWY 数据集（30 图/131 标注/13 关键点正例/5 类/kpt_shape[3,3]/v 已是 DSWY 口径；此前库内无带 keypoints 的数据集） | 读入过 dswy_validator V5-V8（含辣椒苗保护框声明修正）并支撑 v3 pose e2e 训练（nc 由数据集 5 类派生，见 D10；保护框不画点不计 kpt 损失） |
| 输出目录 | my-cloud 落 build/examples/my-cloud/<cfg>、根 mylib_runtime_hwinfo.lib 落 build/<cfg>，无全局登记点 | 统一登记点建立，未配置 target 落位符合 STANDARDS §4.5/§5，既有 target 无回归 |

## 3. 明确不做

- 不做 v1 性能线、不改 v1 训练语义（冻结件只读）
- 不收敛 68 份 dxcompiler.dll 每 exe 一份冗余、不动 cmake/Platform.cmake 部署口径（用户裁定）
- 不做 pose 推理提速遗留账（2026-11-29 方案挂账：conv2d/GEMM 内核与 detect_head 卷积、pose_head 推理 GPU 入口的 T10.5 三期）
- 不改 examples/yolov8_demo 旧巨石的绘制与训练 UI，仅保证聚合构建通过
- 不设 v1↔v3 位级对拍门（沿既有裁定：只钉同 seed 两 v3 实例逐位一致）
- 不改标注工具 examples/数据集标注
- 不引入构建期 DXC 编译（仓库本无 .hlsl/.cso/OUTPUT 型 custom command，shader 维持运行时编译）

## 4. 关键决策

- D1 预设构成=标准 pose + 魔改变体两条（用户裁定）
- D2 文件名=yolov8_pose_presets.h（用户裁定，修正 presete/.hpp）
- D3 class 条目文件=class_name.txt（用户裁定）；条目加关键点槽位、颜色由程序按条目数推导（用户裁定原话：「关键点槽位，颜色由程序根据条目数量自行推导即可」）
- D4 v1 pose 拒绝=UI 状态行提示（用户裁定）
- D5 训练验收=真实数据 e2e 训练（用户裁定）
- D6 DXC 遗留=统一输出目录登记点（用户裁定），不碰部署口径与 DLL 冗余
- D7 数据集=e2e 用用户已入库的辣椒苗 DSWY 数据集（用户指认原话：「新入库的标注DSWY格式数据集」，路径 examples/model/res/datasets/辣椒苗），替代原「拷贝前体 90 张」方案；差异处理原则保留（用户裁定原话：「拷贝入库，但注意，外部的数据集是DSWY成规则前的前体，DSWY与其可能由微小的差异。」——现入库数据已是 DSWY 格式，若校验发现与协议微小差异，以 DSWY 协议为准）；辣椒苗=保护框（用户裁定原话：「辣椒苗 是保护框。」），其保护声明缺失按 C3 修数据补齐
- D8 训练图形态探针前置：实现轮第一步先判定 pose 训练计划节点构成——含 pose_head 复合算子则补其 CPU backward + GPU 前/反向着色器；若前端已拆为标准算子序列则直接接通任务与损失（两分支验收门相同：梯度对拍+e2e loss 下降+同 seed 位级一致）
- D9 路线裁定：T1-T4 存在共享模块（预设←训练、class 条目←绘制与训练、model_manager 库侧共用、examples/model/train 被 T2/T3/T4 触碰）→ 路线 1（A 段共享最终质量轮）；T5 与其余任务读写集完全不相交 → 路线 2 独立闭环（自带全量质量轮）；执行方式=全部串行（不满足并发判据 1，且 T5 涉用户并行编辑的 Variables.cmake 保守串行）
- D10 num_classes 口径：辣椒苗数据集 5 类 ≠ python 真源 nc=4；trainer.cpp:477-501 既有 auto 解析会从数据集 class_names 派生 num_classes，故预设 num_classes 按 read_nc_state 支持的形态落盘（优先 auto，实现轮按其实际支持定），e2e 以数据集 5 类为准；C1 的「与 python 逐键一致」对 num_classes 键豁免，结构键（kpt_shape/flip_idx/层结构）仍逐键一致

## 5. 风险

- pose_head 训练态反向的数值正确性：由 D8 探针前置 + 梯度对拍 + 同 seed 位级一致三重把关
- v1 Yolov8Loss 冻结不支持 kpt：kpt 损失必须走 v3/loss 自有实现，任何「顺手改 v1」都违反 C2
- 辣椒苗数据集与 DSWY 的潜在微差（用户提示）：dswy_validator 校验把关，差异以协议为准、清单落检查点不许静默吞掉；预设 nc（python 4 类）与数据集 5 类失配风险由 D10 auto 派生化解，e2e 前核对 num_classes
- cmake/Variables.cmake 基线已 M（用户并行编辑）：T5 动工前重新 git status，发现新改动先问用户
- pose ONNX 资产 gitignored（yolov8n-pose-关键点-框选.onnx）：e2e 结构来源为预设 JSON 而非 ONNX；如需 ONNX 对拍资产缺失按 STANDARDS §4.8 SKIP
- 真实训练时长/显存不可预估：e2e 用 max_train_samples 与小 epoch 控制，验收看 loss 趋势；构建前检测活跃 cmake/ninja 进程防产物抢占

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · pose预设落盘

**路线：** 路线 1
**改动意图：** 新建 yolov8_pose_presets.h 两条预设（标准 yolov8n-pose 按上游 yaml、魔改变体按 python 真源结构键 kpt_shape=[3,3]、flip_idx=[0,1,2]，num_classes 按 D10），独立 POSE 共享尾宏（尾段 pose_head + kpt loss 键），注册 MODEL_PRESETS，开发手册 config 页同步。
**涉及范围：** include/AI/neural_network/config/yolov8_pose_presets.h（新）；examples/model/train/train_presets.h；docs/开发手册/ai/neural_network/config/（yolov8_presets.md 更新或新页）；tests/ai/neural_network/test_yolov8_config.cpp（扩展或新 test_pose_config.cpp）

**质量门：**

- [ ] 两条 JSON 过 ConfigParser::parse_json/validate 单测
- [ ] 魔改条与 python configs/dataset.yaml 逐键一致；标准条与上游 yolov8-pose.yaml 层结构一致
- [ ] MODEL_PRESETS 出现两条（训练界面可见）
- [ ] 开发手册 config 页同轮同步
- [ ] test_ai 聚合构建绿

### T2 · v3-pose完整训练

**路线：** 路线 1
**改动意图：** 核心任务。打通 kpt/det+kpt 训练链：trainer.cpp 补 kpt 任务声明（head spec 含 SpeciesKpt/class_species，过 train_plan.cpp:203 入口条件）→ kpt 损失接进 LossBridge/train_runner（v1 Yolov8Loss 冻结不支持 kpt，kpt 损失必须走 v3/loss 自有实现）→ 按 D8 探针判定训练图形态并承载 pose_head 训练态反向（CPU backward + GPU 前/反向着色器，按 C4 继承 yolov8n 优化方案）→ 参数更新。辣椒苗数据集按 C3 接入校验（dswy_validator V5-V8，差异以 DSWY 为准）→ 真实数据 e2e。
**涉及范围：** src/AI/neural_network/v3/train/{trainer.cpp,train_plan.cpp,loss_bridge*,train_runner*}；v3/loss/*；v3/run/train_session*；operators/pose_head_operator.{h,cpp}；gpu/shaders/*（新训练态着色器）；v3/compile/*（如需）；src/AI/neural_network/data/dswy_dataset.*、registry/dataset_registry.cpp（读入适配如需）；examples/model/res/datasets/辣椒苗（已入库，只读接入）；tests/ai/neural_network/v3/*

**质量门：**

- [ ] kpt 任务过 compile_train 入口（V3TR1001 不再触发）
- [ ] 梯度对拍单测绿（数值梯度 vs 解析，kpt 路径）
- [ ] 同 seed 两 v3 实例逐位一致；nan_grad_count=0
- [ ] GPU 归因显示 pose 反向节点走 GPU 常驻路径（bwd_gpu_core/telemetry）
- [ ] 辣椒苗数据集过 dswy_validator V5-V8（辣椒苗保护声明修正后 V6/V7 对全部 131 标注判绿）；与协议差异清单落检查点（以 DSWY 为准）
- [ ] e2e：loss 逐轮下降、kpt 指标产出（EpochStats 序列入检查点）
- [ ] test_ai + examples 聚合构建绿

### T3 · class条目扩展

**路线：** 路线 1
**改动意图：** class_name.txt 条目扩展关键点槽位（向后兼容纯类名行；保护类如辣椒苗无关键点槽位），读写两端改造（model_manager.load_class_names 读、训练 start_training/train_v3 写），并落颜色推导函数（按条目数派生调色板，供 T4 绘制共用）。
**涉及范围：** include/AI/neural_network/models/model_manager.h；examples/model/train/{start_training.cpp,train_v3.cpp}；颜色推导函数落点（库侧共用处）；tests；对应手册页

**质量门：**

- [ ] 旧纯类名文件读取回归绿
- [ ] 新格式槽位解析单测绿；魔改模型条目含 3 槽位
- [ ] 训练写出路径生成新格式
- [ ] 颜色推导函数确定性单测（同条目数同色序）
- [ ] 聚合构建绿

### T4 · model侧联动

**路线：** 路线 1
**改动意图：** examples/model 侧：v3 训练入口支持 pose 预设接线；v1 推理与训练两入口 UI 状态行 pose 拒绝并阻止进入；框绘制固定绿替换为按类多色（用 T3 推导函数）；黑盒层扩展——V3FrameOutcome 增 kp 字段、v3_build_outcome 搬运、绘制关键点点位（颜色随类，骨架连线可得则画），det-only 兜底不破坏。
**涉及范围：** examples/model/ui/{run_menu.cpp,train_config_menu.cpp}；examples/model/run/{inference_v1v2.cpp,inference_v3.h,inference_v3_stage.cpp,inference_v3_run.cpp}；examples/model/train/*（pose 接线）；docs/开发手册/ai/neural_network/v3/demo.md

**质量门：**

- [ ] v1 两入口选 pose → 状态行显示不支持且不进入 v1
- [ ] v3 绘制 ≥2 类不同色、标签底色同步
- [ ] 有 kp 输出画点、无 kp 模型行为不变（回归）
- [ ] v3 训练入口可选 pose 预设并启动（依赖 T1/T2）
- [ ] demo.md 同轮同步
- [ ] 构建+相关测试绿

### T5 · 输出目录统一登记点

**路线：** 路线 2
**改动意图：** 建全局输出目录统一登记点（Variables.cmake/ModuleHelpers.cmake 方向），修复未配置 target（examples/my-cloud、根 mylib_runtime_hwinfo）的平铺；不动 Platform.cmake 部署口径。动工前重新 git status 核对 Variables.cmake 用户并行改动。
**涉及范围：** cmake/Variables.cmake（注意用户并行编辑）；cmake/ModuleHelpers.cmake；CMakeLists.txt（:154 hwinfo）；examples/my-cloud/CMakeLists.txt；examples/docker-helper/CMakeLists.txt（如口径需对齐）；docs/开发手册/rhi/directx12/dx12_toolchain.md

**质量门：**

- [ ] 重新配置构建后 my-cloud 与 mylib_runtime_hwinfo 落位符合 STANDARDS §4.5/§5
- [ ] 既有 target 输出路径无回归（tests/<cfg>/<模块>、bin/<cfg>/<交付物> 抽查）
- [ ] 构建通过；对应手册页同步
- [ ] 本任务全量质量轮独立通过（路线 2）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-308ac03e3e] T1-pose-presets-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-308ac03e3e\T1-pose-presets-实现轮.md

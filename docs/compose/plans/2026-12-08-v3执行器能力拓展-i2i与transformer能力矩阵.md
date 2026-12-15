# v3执行器能力拓展-i2i与transformer能力矩阵

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-08T07:36:40.894Z
> 会话：s-62e4b17891（session-aa5647c3-35cb-4acf-b7c8-6fc49af188d2）
> 路线裁定：一期串行 T1→T2→T3→T4→T5，二期串行 T6→T7→T8→T9，三期串行 T10→T11；全部任务路线 1（共享 v3 注册表/lowering/matcher/compile 模块），每任务独立只读质量轮，全部完成后统一最终质量轮（全量编译+位级对拍+plan_hash 台账比对+§7 自查清单）。子任务默认串行派发；并发仅在读写集不相交且明确互不干扰时由父会话裁定。

---

## 0. 目标与范围

为 neural_network v3 执行器做能力拓展：一份方案覆盖三期——一期 CNN 计算位图 image-to-image Translation（ONNX 标准协议，含图像进出通路与成对数据集，打开初版方案已规划但生产 lowering 恒置 none 的 bitmap_space 声明/派生线与 node_cost 成本入口）、二期 Transformer 最小能力矩阵（序列布局声明解除 nchw 硬编码 + attention 等算子进 v3 + ONNX 白名单/ matcher 扩展 + GGUF 解析与 WeightBundle 权重装载双线路）、三期库原生 i2i 模型与 transformer 训练（消费与本方案并行的「v3 原生训练循环」并行线产出）。开工前置为阻断点消失（T13 收尾三件套 + 专项改动经用户授权提交）。全部子任务共享 v3 注册表/lowering/matcher 模块，按路线 1 串行推进、共享最终质量轮；方案符合「配置决定网络」设计哲学（2026-11-13 v3 方案 §0 原话与 v3引擎.txt 14 条门槛）。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 5 值 plan_hash 台账（dc1972e3b1876bbb / 3438dcde6ccf0240 / 041c8bda42cf7007 / bb0067336ec62d80 / 9e329b572655bcbb）与 RuleSetVersion 680b0be2f26cef6b 默认逐字不变** | plan_hash 内部实现已查明（exec_plan.h:197、exec_plan.cpp:320）：`plan_hash = fnv1a64_hex(canonical_json())`，是**编译后 ExecPlan（网络）级**哈希，canonical_json 含 rule_set_version（注册表快照）段——按用户 m 分支判定属「网络编译后」情形，既有网络的值应不变。达成手段 = 新算子按既有 `snapshot_visible=false` 先例登记不进快照（pose_head/registry.cpp:298,305 先例）⇒ 既有 5 张基准图 rule_set_version 不变、plan_hash 不变 | 默认门：质量轮跑既有 plan_hash 断言测试并逐值比对，5 值全等。**一次性例外**（用户裁定）：若某新算子规则确会改变既有图编译结果、必须进快照，则受影响值允许**一次性**变更——须登记新基线值并经用户确认后长期保持新值，不得反复漂移；新图自然得新值另立基线 |
| **C2 符合「配置决定网络」设计哲学（网络配置决定网络构建、算子各个独立、按配置顺序组建模型、IR 唯一真源）** | 权威口径 = docs/compose/plans/2026-11-13-v3-engine-ir-multitask.md:370 用户原话 + v3引擎.txt §六 14 条硬性门槛 | 实施轮无按模型名/backbone 的构图硬编码分支；新增能力全部经注册表契约（OperatorDesc/params_schema/shape_fn/onnx_expand）登记；执行期零 JSON/ONNX 解析；质量轮按 14 条门槛抽查 |
| **C3 src/network 与 include/network 为独立网络库，不得混入** | 用户关键约束：不要与 neural_network（src/AI/neural_network、include/AI/neural_network）混淆 | diff 范围不含 src/network、include/network；新代码 grep 无指向 network/ 的 include |
| **C4 旧 ai/network 存根仅参考不采信** | 用户关键约束：ai/network 分支为旧存根，参考意义不大；其 GGUF 头 header-only 从未编译且依赖旧 tensor 类型 | 新代码 grep 无 #include AI/network/（含 Compatible/gguf 旧头）；GGUF 格式知识可参考但实现独立落在 neural_network 侧 |
| **C5 一期 i2i 走 ONNX 标准协议；二期 transformer 走 ONNX 与 GGUF 并行线路** | 模型格式路线由用户排期裁定 | 一期有标准域 ONNX 导入→执行→导出 round-trip 用例；二期 ONNX 线路与 GGUF 线路各有权重装载后前向对拍一致的用例 |
| **C6 开工前置：阻断点消失 = T13 收尾三件套（删多余 exe、清探针文件、7 页 anchors 重跑）+ 专项改动经用户授权提交** | 用户裁定（q_blocker）；阻断点专项 = 2026-11-29-yolov8-pose-原生接入与提速.md 及其 T10–T13 提速轮 | git log 中 pose/性能专项文件已提交、工作树无该专项探针残留，方可派发 T1 实现轮 |
| **C7 STANDARDS.md §4/§6/§7 全程生效** | 新增/变更库行为必须配 test_ 单测注册 CTest；手册页按 engine 样式同轮同步；提交前过 §7 自查清单 | 每任务验收含「测试注册 CTest 且绿 + 手册页同轮更新」；质量轮逐项过 §7 清单 |
| **C8 性能不劣化 + 新算子入成本表** | bench 三臂不劣化；node_cost 按 op_key 硬编码、未知算子落 512 缺省是已登记设计债，新算子不得延续 | bench 既有门不劣化；新算子 node_cost 断言非 512 且成本表/注册表成本入口有登记 |
| **C9 新算子 CPU 位级对拍门** | v3 既定口径：执行器 vs 解释器/对拍 memcmp=0；确需容差须如实登记不得默认放宽 | 每新算子有位级对拍用例且 diff=0；质量轮复跑 |
| **C10 并行线边界：v3 原生训练循环是与本方案并行的独立并行线，不纳入本方案任务** | 用户裁定（q_parallel）；三期训练任务只消费其产出，共享面（算子内核、training::Optimizer）读写交叉须协调 | 方案任务清单无「训练循环本体」任务；T10/T11 验收不含训练循环改动；与并行线改动冲突时停下协商 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| v3 注册算子键数（i2i/transformer 词汇） | 14 键，i2i 与 transformer 算子为零（独立 Relu/MaxPool/Add、ConvTranspose、LayerNorm、embedding、softmax、matmul 均无） | 一期 +i2i 算子集（按参考模型能力矩阵），二期 +transformer 最小能力矩阵（embedding/LayerNorm/MHA/FFN/softmax/mask 逐项打勾） |
| 生产 lowering 的 bitmap_space 声明 | 恒置 none（声明缺失不是协议缺失，office 38 项全 none），注册表无 required_out_space | i2i/新 CNN 图按 channel/spatial/gemm 正确声明并派生位图，BitmapEntry.space 非 none 且与注册表规则一致 |
| node_cost 成本覆盖 | 按 op_key 硬编码，未知算子一律 512 缺省 | 一期/二期全部新算子入成本表（或注册表成本入口），断言非 512 |
| 图像进→网络→图像出通路 | 不存在（进/网络/出三段各自独立，输出无张量→图像还原、无图像级反 letterbox） | 一期端到端用例：图像进、v3 执行、图像出，几何与像素误差在登记容差内 |
| 成对图像数据集（input+target） | 不存在（detect/ndjson/v3 Sample 均为标注框语义，image 只是文件名） | 一期可用，配置驱动（dataset 键），供验证与三期训练复用 |
| ONNX 白名单与 matcher 支持面 | 23 算子白名单无 MatMul/LayerNormalization/Gelu 等；matcher 为 yolov8 家族 pattern，i2i/transformer 图在 V3C1021/V3C1022 被拒 | 白名单含 transformer 必需集与 i2i 叶子规则；两类参考图标准域导入用例过闸；白名单外仍确定性拒绝 |
| v3 序列布局声明 | lower_network_config 对图输入/节点输出硬编码 Layout::nchw，配置无法声明序列图 | 配置/ONNX 可声明 sequence 布局，image↔sequence 走显式 bridge（C8） |
| GGUF 线路 | neural_network 范围内零痕迹（旧 ai/network 4 头未编译、类型不兼容） | v3 frontend/gguf 解析 + 元数据映射 + blk.N.* 张量名→WeightBundle 装载，装载后前向与 ONNX 线路对拍一致 |
| plan_hash 台账 | 5 值 + rule_set 680b0be2f26cef6b | 逐字不变（C1） |

## 3. 明确不做

- 不实现 tokenizer / KV Cache / 采样生成通路（GGUF 深度 = 解析 + 权重装载入 v3，用户裁定 q_gguf）
- 不纳入 v3 原生训练循环的实现（独立并行线，用户裁定 q_parallel）；三期任务只消费其产出
- 不动 src/network、include/network（C3）
- 不采信 ai/network 旧存根代码实现（C4；GGUF 旧头仅作格式知识参考）
- 不支持零算子空配置：骨架 = ≥1 算子的纯结构 JSON（yolov8_presets.h 的 YOLOV8N_JSON 形态，结构声明不带权重）
- 不翻 SessionOptions::inline_intraop 缺省、不改 T12 性能门阈值（已知偏离 +0.3%~+2.4% 维持用户 2026-11-18 裁定）
- 不回改 v1/v2 冻结基线既有行为（为新算子补注册表键仅允许新增，不改既有键语义）
- 不做 webp 编解码、不做动态 batch/动态序列长（既定确定性拒绝面维持）

## 4. 关键决策

- 阻断点消失 = T13 收尾三件套 + 专项改动经用户授权提交（用户 q_blocker 裁定）
- 「cnn计算位图」= CNN 空间（channel/spatial/gemm）计算位图的声明与派生；初版方案 §0/§2 已明确规划不同数据空间区别，生产 lowering 恒置 none 属「声明缺失不是协议缺失」，本方案打开该线（用户反问「v3没规划吗？初版方案里明确规划了不同数据空间的区别」+ 答疑确认）
- 一份方案覆盖三期，分期任务（用户 q_scope 裁定）
- GGUF 线路 = 解析 + 权重装载入 v3（用户 q_gguf 裁定）
- v3 原生训练循环 = 与本方案并行的并行线，不纳入任务（用户 q_parallel 原话：「那是与本方案并行的并行线」）
- 一期范围含图像进出通路 + 成对图像数据集（用户 q_i2i_scope 裁定）
- 验收四门全部写入硬约束：5 值 plan_hash、CPU 位级对拍、性能不劣化、手册同步+测试覆盖（用户 q_accept 全选）
- 空网络骨架 = yolov8_presets.h 内联纯结构 JSON 空白模型，本意权重由内部训练生成；该约束 v1 期提出、v2/v3 未碰训练故未进入，v3 原生训练尽在咫尺（用户 q_skeleton 原话裁定）
- 阻断点专项流程已全 PASS（T1–T13 台账闭环、final-qa 可收尾），未闭环项 = T13 收尾三件套 + 未提交（调研结论）
- plan_hash 语义裁定（用户原话）：「如果是全部算子的集合的话，新算子一定会改动它，但是是一次性的，之后会保持到新值，如果是网络编译后（v3为编译网络）的算子，那么，这个值应该不变」——实测为编译网络级（含规则集段），故默认不变；必须进快照时一次性变更、登记新值后保持（C1）
- 一期收口交付：内部网络配置新增 **U-Net 系模型配置骨架**，与 yolo 预设并列于 config 下（用户裁定）
- 二期 ONNX 线路**没有现成模型**，如有用户会通知；无模型期间用合成/构造 ONNX 用例验证（用户裁定）
- 二期 GGUF 线路扫描 **E:\文档\AI\models**（lmstudio 模型保存位置）下的模型做解析验证（用户裁定；该目录在工作区外，实施时只读扫描，遇沙箱拒绝按全局约束提权）

## 5. 风险

- 工作树混有并行会话 500+ 行改动与 12 条 stash，提交须逐 hunk 授权，基线快照是区分本次变更的唯一依据
- bitmap_space 打开可能改变 bitmap_version 进而危及 5 值台账——必须门控（T2 验收硬项）
- matcher 通用化可能破坏 yolov8/pose 既有支持面与负例拒绝行为（T1/T8 验收硬项）
- 一期参考模型资产未定且 res/ 被 .gitignore，缺资产用例按 SKIP/77 口径处理；二期 ONNX 无现成模型（合成用例兜底，真实模型待用户通知）；GGUF 验证依赖外部目录 E:\文档\AI\models 的可用性
- GGUF 旧头类型不兼容且从未编译，独立实现工作量被低估的风险
- 三期依赖并行线（v3 原生训练循环）进度，可能滞后于一二期
- 并行线与本方案共享算子内核与 Optimizer 读写集，存在并发编辑冲突风险（C10）
- 阻断点未消失前开工违反 C6；T13 收尾三件套与提交依赖用户授权

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · i2i算子集与ONNX导入导出规则

**路线：** 路线 1
**改动意图：** 一期核心：为 image-to-image Translation 图补齐 v3 缺失算子与 ONNX 标准导入/导出规则——独立 Relu/Sigmoid/Tanh 叶子、独立 MaxPool/AvgPool、elementwise Add/Mul、双线性/任意尺寸 Resize，按一期参考模型（默认小型 U-Net，资产落地方式实施时确认）增补 ConvTranspose/pixelshuffle/InstanceNorm 等；每个算子在 ensure_builtin_registered 登记 OperatorDesc（params_schema/ports/shape_fn/onnx_expand），setup_table 补条目防 instantiate 静默跳过 setup，v1 注册表按需仅新增键供兜底实例化。理由：现 matcher 是 yolov8 家族 pattern，典型 i2i 图在 V3C1021/V3C1022 被确定性拒绝。
**涉及范围：** src/AI/neural_network/v3/compile/lower.cpp、compile.cpp、src/AI/neural_network/v3/registry/builtin_rules.cpp、src/AI/neural_network/v3/frontend/onnx/matcher.cpp、export_ir.cpp、src/AI/neural_network/registry/builtin_registry.cpp、include/AI/neural_network/operators/* 与 src/AI/neural_network/operators/*（新算子）、tests/ai/neural_network/v3/*、docs/开发手册/ai/neural_network/{operators,v3}/*

**质量门：**

- [ ] 新算子 IR 校验通过且 JSON/ONNX 两前端 typed params 逐键相等
- [ ] 标准域 ONNX 导入用例过闸，round-trip 导出可读回或如实登记不可读回边界
- [ ] CPU 位级对拍 memcmp=0（C9）
- [ ] 既有 yolov8/pose 支持面零回归：matcher 负例仍确定性拒绝
- [ ] node_cost 非 512 缺省（C8）
- [ ] test_ 单测注册 CTest 且绿 + 手册页同轮更新（C7）

### T2 · CNN计算位图空间声明与成本入口

**路线：** 路线 1
**改动意图：** 打开初版方案已规划、生产未启用的位图空间线：注册表补 required_out_space/BlockBitmapRule 声明，lowering 对 i2i/CNN 图按 channel/spatial/gemm 声明 bitmap_space（不再恒 none），node_cost 补成本入口；必须门控保证既有 5 张基准图（office/multitask 等）的 bitmap_version 与 plan_hash 逐字不变——空间声明不得使旧图缓存键漂移。
**涉及范围：** src/AI/neural_network/v3/compile/lower.cpp、src/AI/neural_network/v3/compile/exec_plan.cpp、include/AI/neural_network/v3/registry/registry.h、src/AI/neural_network/v3/ir/validate.cpp、tests/ai/neural_network/v3/test_onnx_export_multitask.cpp（扩展 T12 M1 正向用例）、docs/开发手册/ai/neural_network/{v3/bitmap.md,v3/ir.md,v3/exec_plan.md}

**质量门：**

- [ ] i2i 图编译后 BitmapEntry.space 非 none 且逐节点符合注册表规则
- [ ] 5 值 plan_hash + rule_set 逐字不变（C1），既有断言测试全绿
- [ ] 新算子成本断言非 512（C8）
- [ ] 位图校验 pass 对空间不匹配确定性拒绝
- [ ] 手册 bitmap/ir/exec_plan 页同步（C7）

### T3 · 图像进出通路与反letterbox

**路线：** 路线 1
**改动意图：** 补输出张量→图像还原（CHW float→HWC uint8、去归一化/色域、图像级反 letterbox：裁灰边+缩回原尺寸），打通 demo/测试的图像进→网络→图像出端到端；按 STANDARDS §8 优先复用既有碎片（letterbox、batch_visualizer 的 chw_to_bgr、CV::io::save_image）。
**涉及范围：** src/AI/neural_network/data/letterbox.*、src/AI/neural_network/data/batch_visualizer.*、v3 demo/测试装配链、tests/ai/neural_network/v3/*、docs/开发手册/ai/neural_network/data/* 与 v3/demo.md

**质量门：**

- [ ] 端到端图像进→图像出用例，几何反算与像素误差在登记容差内
- [ ] 图像级反 letterbox 与既有框级 unletterbox 口径一致
- [ ] test_ 单测注册 CTest 且绿 + 手册同步（C7）
- [ ] 既有检测可视化行为零回归

### T4 · 成对图像数据集

**路线：** 路线 1
**改动意图：** 新增 input+target 成对图像数据集：复用 detect_dataset 的按需 imread+LRU 骨架，扩展 v3 data schema 承载目标图，配置驱动（dataset 键）接入，供一期验证与三期训练复用。
**涉及范围：** src/AI/neural_network/data/*、src/AI/neural_network/v3/data/*、include/AI/neural_network/v3/data/*、config dataset 键、tests/ai/neural_network/*、docs/开发手册/ai/neural_network/{data,v3/data}.md

**质量门：**

- [ ] 成对样本加载单测（缺失 target 确定性报错）
- [ ] 配置 dataset 键符合配置决定网络（无硬编码路径语义）
- [ ] test_ 注册 CTest 且绿 + 手册同步（C7）
- [ ] 与 detect/ndjson 既有数据集互不破坏

### T5 · 一期i2i端到端验收（ONNX标准协议门）

**路线：** 路线 1
**改动意图：** 一期收口：参考模型（默认小型 U-Net 或裁定的替代模型）标准域 ONNX → matcher 导入 → 位图空间声明 → v3 执行 → 图像出，全链路验收；**交付 U-Net 系模型配置骨架预设（新 hpp，与 yolov8_presets.h 并列于 include/AI/neural_network/config/ 下，用户裁定）**；资产缺失按 SKIP/77 口径如实处理，参考模型资产落地方式（外部获取/合成）实施时确认。
**涉及范围：** include/AI/neural_network/config/*（新增 U-Net 系骨架预设 hpp）、tests/ai/neural_network/v3/*（新增 e2e 用例）、v3 demo、docs/开发手册/ai/neural_network/{config,v3}/*（一期能力矩阵章节）

**质量门：**

- [ ] 参考模型 ONNX 导入→执行→图像出 e2e 用例过（或资产缺失 SKIP 并登记）
- [ ] U-Net 系骨架预设 hpp 落地 config 下，与 yolo 预设并列、形态同构（纯结构 JSON、≥1 算子、不含权重）
- [ ] CPU 位级/容差对拍登记
- [ ] 一期能力矩阵逐项表打勾
- [ ] 5 值 plan_hash 不变（C1）+ 手册同步（C7）

### T6 · 序列布局声明与显式bridge

**路线：** 路线 1
**改动意图：** 二期奠基：解除 lower_network_config 对图输入/节点输出硬编码 Layout::nchw，支持配置/ONNX 声明 sequence 布局（IR Layout 枚举已有）；image↔sequence 转换按初版方案 14 条门槛之 C8「显式桥接」只以显式 bridge 节点出现，禁止隐式插适配器。
**涉及范围：** src/AI/neural_network/v3/compile/lower.cpp、src/AI/neural_network/v3/ir/*、bridge 登记、tests/ai/neural_network/v3/*、docs/开发手册/ai/neural_network/{v3/ir.md,v3/frontend_json.md,v3/registry.md}

**质量门：**

- [ ] 序列图 IR 校验通过、布局不符确定性拒绝
- [ ] 既有 nchw 图 5 值 plan_hash 不变（C1）
- [ ] bridge 显式可见（IR dump 有独立节点）
- [ ] test_ 注册 CTest 且绿 + 手册同步（C7）

### T7 · transformer最小能力矩阵算子

**路线：** 路线 1
**改动意图：** 最小能力矩阵逐项落地：Embedding、LayerNorm（或 RMSNorm 按参考模型裁定）、MHA（v1 AttentionOperator 登记进 v3：OperatorDesc+setup_table+onnx_expand，按需扩 causal mask/cross-attention 参数）、FFN（dense+activation 增 GELU）、独立 Softmax；输出头仅到最小前向（采样生成通路属非目标）。backward 仅登记现状（训练属并行线/三期）。
**涉及范围：** include|src/AI/neural_network/operators/{attention,layer_norm,embedding,softmax}_operator.*（新/改）、src/AI/neural_network/v3/compile/{lower.cpp,compile.cpp}、registry、tests/ai/neural_network/*、docs/开发手册/ai/neural_network/{operators,v3}/*

**质量门：**

- [ ] 能力矩阵逐项现状表全打勾（有/部分/无 → 全部「有」或如实登记边界）
- [ ] CPU 位级对拍（C9）
- [ ] attention 进 v3 后 setup 不再静默跳过（embed_dim 配置生效用例）
- [ ] test_ 注册 CTest 且绿 + 手册同步（C7）
- [ ] node_cost 非 512（C8）

### T8 · transformer ONNX线路

**路线：** 路线 1
**改动意图：** ONNX 线路：allowed_std_ops 白名单增 MatMul/LayerNormalization/Gelu(Erf)/ReduceMean/Cast 等 transformer 必需集；matcher 支持 transformer 图形态（或登记为明确 pattern 支持面）；attention 标准展开规则（graph_ir op_expand_table 由 unsupported 改展开）；白名单外维持确定性拒绝。**该线路没有现成模型（用户裁定），无模型期间以合成/构造的标准域 ONNX 用例验证；真实模型用户会通知，通知后补充真实模型导入用例。**
**涉及范围：** src/AI/neural_network/versioning/onnx/graph_ir.cpp、src/AI/neural_network/v3/frontend/onnx/matcher.cpp、src/AI/neural_network/v3/registry/builtin_rules.cpp、export_ir.cpp、tests/ai/neural_network/v3/test_frontend_onnx_*、docs/开发手册/ai/neural_network/v3/frontend_onnx.md

**质量门：**

- [ ] transformer 图标准域 ONNX 导入用例过闸（合成/构造用例；真实模型到位后由用户通知并补充用例）
- [ ] 白名单外算子仍 V3C1021 确定性拒绝（负例）
- [ ] 导出 round-trip 或如实登记不可读回边界
- [ ] 5 值 plan_hash 不变（C1）+ 手册同步（C7）

### T9 · GGUF线路：解析与权重装载

**路线：** 路线 1
**改动意图：** 新建 v3/frontend/gguf/：GGUF 二进制解析（格式知识可参考旧 ai/network 头但实现独立、不 include 旧类型，C4）、元数据 KV→配置映射、blk.N.* 张量名→WeightBundle canonical 节点名映射（复用 weight_axis_perm 轴置换通道）、权重反量化到 f32/f16 装载（首期 f32/f16 权重，块量化范围实施时按参考模型裁定）。不含 tokenizer/KV Cache（非目标）。**解析验证素材 = 扫描 E:\文档\AI\models（lmstudio 模型保存位置）下的模型（用户裁定）**：只读扫描该目录挑选合适 .gguf 做真实解析验证；目录在工作区外，遇沙箱拒绝按全局约束申请提权，不自行绕过。
**涉及范围：** src/AI/neural_network/v3/frontend/gguf/*（新目录）、include/AI/neural_network/v3/frontend/*、weight_bind、tests/ai/neural_network/v3/*（手造最小 GGUF fixture，参考 tests/ling_shu 写法）、E:\文档\AI\models（只读扫描验证素材）、docs/开发手册/ai/neural_network/v3/frontend_gguf.md（新页）

**质量门：**

- [ ] 手造 GGUF fixture 解析单测（magic/元数据/张量表）
- [ ] E:\文档\AI\models 下至少 1 个真实模型解析成功并登记（元数据/张量表/量化类型盘点）；不可读如实登记
- [ ] GGUF 装载权重后 transformer 图前向与 ONNX 线路对拍一致
- [ ] grep 无 include AI/network 旧头（C4）
- [ ] test_ 注册 CTest 且绿 + 手册新页（C7）

### T10 · 库原生i2i模型（三期）

**路线：** 路线 1
**改动意图：** 三期：库内纯结构骨架 JSON（yolov8_presets.h 形态）定义 i2i 网络 → 经并行线训练循环内部生成权重回填 → 推理图像出闭环。依赖并行线（v3 原生训练循环）进度，只消费不改其本体（C10）。
**涉及范围：** config 骨架预设（新 hpp）、训练接线（消费 TrainRunner/并行线产出）、tests/ai/neural_network/*、docs/开发手册/ai/neural_network/{config,training,v3}/*

**质量门：**

- [ ] 骨架配置→训练→权重回填→图像出闭环用例（或资产/并行线未到位如实 SKIP 登记）
- [ ] 骨架为 ≥1 算子纯结构 JSON，不含零算子配置
- [ ] 训练循环本体零改动（C10）
- [ ] test_ 注册 CTest 且绿 + 手册同步（C7）

### T11 · transformer训练接入（三期）

**路线：** 路线 1
**改动意图：** 三期：transformer 图接 v3 train 变体（损失/指标按能力矩阵扩展），依赖 T7 算子 backward 现状与并行线训练循环；有状态优化器检查点（V3TR1008）、LR 调度等以并行线边界为准，只消费不改本体（C10）。
**涉及范围：** src/AI/neural_network/v3/train/*、loss、tests/ai/neural_network/v3/*、docs/开发手册/ai/neural_network/v3/train.md

**质量门：**

- [ ] 合成/小数据 transformer 训练 loss 收敛用例
- [ ] 与并行线改动零冲突（读写交叉协商记录）
- [ ] 训练循环本体零改动（C10）
- [ ] test_ 注册 CTest 且绿 + 手册同步（C7）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）

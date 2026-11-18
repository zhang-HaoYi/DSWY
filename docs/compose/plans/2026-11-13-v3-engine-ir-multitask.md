# v3-engine-ir-multitask

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-13T10:34:55.730Z
> 会话：session-bb3ab365-f786-4256-b66b-ad87de7a09c8
> 路线裁定：B 段先跑 T0（纯文档、完全解耦），随后进入 A 段：T1 → T2 → T3 → T4 → T5 → T6 → T7 → T8 → T9 → T11 → T12 严格串行（共享 v3/ir、v3/registry、v3/compile 与 ExecPlan）。A 段一旦开始必须全部跑完，不得中途跳出。T10（DX12）为二期独立闭环，不属 A 段，首版收口后由用户裁定是否启动。每任务：实现轮 → 只读质量轮 →（未通过）修复轮 → 修复审查轮，每轮写检查点；全部任务通过后做最终质量轮（全量构建 + 定向 ctest + 三臂 bench + 手册全量锚点回核 + 位级证据汇总）。

---

## 0. 目标与范围

V3 = 在 mylib 内新增的推理/训练引擎层，v1/v2 冻结保留为不劣化基线（V3 上线且良好后 v1/v2 随即废弃）。唯一真源是规范化 IR：JSON 配置与标准 ONNX 只是两个前端，产出同一份带 schema 版本与规范化哈希的 IR；编译管线在编译期完成常量折叠、编译期权重重排、规则化融合、显式 bridge 插入、位图派生（节点块划分 + space + version/hash）、调度计划、内存计划与 train/infer 变体，产出 ExecPlan；参考解释器与并行执行器只消费 ExecPlan，交叉校验，位级 memcmp 全等（沿用 t9 口径）。注册表把算子（参数 schema、端口、形状规则、后端能力、块划分规则、ONNX 展开规则）、融合规则、子图模板、任务种类、bridge、后处理器统一契约化，setup 进契约，取代现有 4 份 dynamic_cast 分派表；融合与 ONNX 子图识别从硬编码识别器迁到规则，JSON/ONNX 两条前端由同一套规则折叠（CBS 三连折叠缺陷由此根治，而不是翻 operator_fusion 布尔）。多任务是 IR 一等公民：outputs[]/tasks[] 显式声明，同一 backbone 的共享子图只实例化一次，detect head 泛化为 cls/reg/kpt 多分支，关键点按草种独立通道 + 类别 embedding，类条件 loss mask 由 task 声明驱动；后处理器注册化，跨帧时序一致性做成按 stream 维护、显式 reset/advance 的状态处理器，状态不许藏进算子缓存。训练是同一 IR 派生的编译变体：train plan 含损失节点、反向序与梯度缓冲，多输出 loss 分路回写，CPU 先做小样本收敛与算子模块对拍以保证链路与数值正确，量产权重待 DX12 二期高性能训练接入。后端 CPU 先行、DX12 二期接同一 ExecPlan。精度口径沿用 t9 位级 memcmp；demo 是交付产物、可构建 V3，但不参与对拍、不作比值来源。V2 未闭环项不再施工，整理为「V2 缺省文案」写进开发手册并写明弃用条件。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 v1/v2 零改动基线** | v3 层新增，不改 v1/v2 生产路径的可观测行为与语义位置（逐算子 submit_and_wait、逐次读回、调用线程解码、帧隔离与守卫） | git diff 文件清单不含 inference_engine.* / async_inference_engine.* / parallel_inference_engine.* / async_parallel_engine.* / intraop_* 的生产行为改动；bench 断言 tp_ratio>=2.5、lat_ratio<=1.0 未变；t9_v1_v2_outputs_memcmp_identical 全绿 |
| **C2 精度口径 = 位级** | V3 解释器 vs V3 并行执行器、V3 vs V1（同图）输出位级 memcmp 全等（t9 口径）；任何非位级的对拍路径必须显式列出并单独审批，不得默认放宽 | 对拍用例断言 memcmp==0 且 diff 计数打印；grep 全仓 v3 测试无「容差 eps」默认参数；若有容差项，方案与用例中显式标注命名 |
| **C3 IR 唯一真源，派生可重建** | 删掉全部派生缓存（编译缓存、位图缓存、落盘 ONNX 产物）后，能从 JSON 或标准 ONNX 重建全部计划 | 删缓存重建用例：plan_hash 与删前一致；执行期无 JSON/ONNX 解析调用（grep v3/run 下 parse/load 零命中） |
| **C4 执行同源** | 解释器与并行执行器只从 ExecPlan 取节点序、块划分、缓冲与输出；执行器不得自建 DAG、不得运行时决定并行度 | grep v3 执行器零引用 intraop_scheduler / DAGBuilder；ExecPlan 为唯一输入；两条执行路径对同一 plan 位级一致 |
| **C5 编译期重活** | 布局转换、权重重排、融合、位图、调度、内存在编译期完成并缓存；执行期不做图变换 | 执行期无图变更（plan 只读，const 语义）；编译 pass 有前置/后置校验；权重重排有逐位对拍用例 |
| **C6 注册表契约** | 新增算子、融合规则、任务种类不需要改执行器代码；setup 进算子契约，消灭 4 份 dynamic_cast 分派表 | 「新增一个空算子 + 一条融合规则」的对照单测通过且执行器 diff 为零；grep 无新增 dynamic_cast 分派表副本 |
| **C7 多任务一等** | outputs[]/tasks[] 是 IR 字段；共享子图只实例化一次；类条件关键点通道与 mask 由 task 声明驱动，改草种表零代码改动 | 共享节点实例计数断言 == 1；改 species 表（配置）后重编译仍通过且通道数正确；IR 中可见 bridge 与 task 绑定 |
| **C8 显式桥接** | 位图空间/布局转换只以 IR 中可见的 bridge 节点出现，禁止隐式插入 | IR dump 中每个 bridge 都有独立节点与声明；grep 图构建处无「静默插适配器」分支 |
| **C9 DAG 只做视图** | v3 的图视图只提供拓扑/依赖/可达性/调度视图，不持有算子实例、不管资源、不解析配置 | 图视图组件的依赖图不含算子/资源/配置解析头；代码评审记录 |
| **C10 位图派生可重建** | 位图 = 节点块划分（channel/spatial/gemm）+ space 声明 + version + hash，由形状与算子规则派生，编译期定 | 位图删除重建哈希一致；不同线程预算产出不同 bitmap_version 且 plan_hash 可区分 |
| **C11 train/infer 是编译变体** | 同一 IR 派生两份 plan；图字段无 mode 污染（不出现 operator_fusion 之类图级模式布尔） | 同一 IR 产出 infer/train 两份 plan，plan_hash 可区分；IR 序列化中无 mode/fusion 开关字段 |
| **C12 编译缓存可复现** | 编译产物带 IR hash + 规则集版本 + 位图版本，同输入同版本产出同 plan_hash | 跨进程同输入重编译 plan_hash 一致；规则集版本变更时缓存失效并重编译 |
| **C13 训练数值正确性** | CPU 小样本收敛验证链路；每个算子有「参考实现 vs 优化实现」对拍；GPU 接入后每算子 GPU vs CPU 对拍（含回退路径） | 合成数据 loss 单调下降且可复现（固定种子）；算子对拍清单 100% 覆盖、缺一即失败；kpt loss mask 下非目标类别梯度为 0 |
| **C14 构建与权限纪律** | 只在既有 build 目录做定向 target 构建；被沙箱/权限拒绝时按 AGENTS.md 先申请提权重试同一命令，仍失败则停下报告 | 构建记录可复现；无换构建目录、改 ACL、降完整性级别的痕迹 |
| **C15 手册同步（脚本核对）** | 每个实现轮同步更新 docs/开发手册/ai/neural_network/v3/ 下对应页面，file:line 用脚本核对 | 质量轮跑锚点回核脚本，输出规模/OK/MISMATCH/NOTFOUND 计数，MISMATCH 必须为 0 |
| **C16 交付可证观测** | Session 提供 stats()：plan_hash、rule_set_version、bitmap_version、在途帧、每节点块数、交付策略；demo 退出打印 | demo 退出输出含全部字段；stats 字段与 plan 内实际值一致（对照断言） |
| **C17 demo 不参与对拍** | demo 是交付产物，只报本次运行实况；不参与三臂对比、不作比值来源，验收对拍全部落在 bench/tests | 方案与手册中 demo 数字一律标注「本次运行实况」；bench 三臂同机交替才是比值来源 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 图中间表示 | 无 IR；NetworkConfig 为 {name,version,vector<OperatorConfig>(std::any params),vector<Connection>,loss,dataset,operator_fusion}，直接喂 DAGBuilder（core/config.h:42-50）；无形状推导、无 schema 版本、无图哈希 | 规范化 IR：values/nodes/tasks/outputs/bridges + dtype/shape/layout/bitmap_space + schema_version + 规范化序列化 hash；形状推导与校验 pass 强制 |
| 算子契约 | OperatorRegistry 只登记工厂与布局（operator_registry.cpp:33-48）；setup 不在契约里，dynamic_cast 分派表 4 份副本（dag_builder.cpp:53、inference_engine.cpp:43、parallel_inference_engine.cpp:76、trainer.cpp:31） | 算子描述表：参数 schema、端口、形状规则、后端能力、块划分规则、ONNX 展开规则、setup 入口；执行器内零分派表副本 |
| 融合与 ONNX 子图识别 | fuse_conv_bn_silu 硬编码（dag_builder.cpp:241-313,443，受 operator_fusion 布尔控制）；ultralytics 识别器硬编码 emit_c2f/emit_sppf/emit_detect_head 且把 operator_fusion 钉成 false（ultralytics_recognizer.cpp:1783），独立 CBS 发射成 3 个算子（:1606-1633） | 融合规则与展开规则进注册表，JSON/ONNX 共用同一套；CBS 三连统一折叠为 conv_bn_silu，两前端算子集合一致；新增规则零执行器改动 |
| ONNX 主路径 | ONNX 只是容器：识别成功 → save_recognized_onnx 落盘融合 ONNX → engine->load（run_yolov8.cpp:1244-1264）；失败直接 LOG_ERROR 退出；识别器硬拒单输入/单输出以外的图（:1734-1745），单输出假设贯穿 detect 出口（:964）、kDflSides=4、4+nc 形状（standard_exporter.cpp:1081） | ONNX 直接 lowering 到 IR（无落盘中间件），规则化展开，单输出拼接与多输出两形态都支持；不支持形态给确定性错误 + 未识别节点清单；导出件为标准 ONNX（opset/initializer/I-O dims 完整）并可被外部工具加载（独立脚本验证，非门禁） |
| 执行路径 | V1 逐算子 for + 逐次读回（inference_engine.cpp:249-429）、V2 自造 FrameState 帧调度（parallel_inference_engine.cpp:951-997）、DAGTrainer 手写逆序（dag_trainer.cpp:1378）、RuntimeScheduler 生产零调用方 | ExecPlan 单源：解释器与并行执行器共同消费；训练反向由 train plan 驱动；两条执行路径交叉校验位级一致 |
| 并行度决策 | 6 处互不共享的判据：intraop_scheduler.cpp:639、dag_builder.cpp:103、parallel_inference_engine.h:72-106、runtime_scheduler.cpp:194、async_parallel_engine.h:80-84、inference_engine.cpp:517（线程局部 hint 绕过决策器） | 编译期成本模型 + 位图块划分 → 每节点宽度写进 ExecPlan；运行期零启发式；V2 的 cap=core_threads−1、load_effective、inflight_div 等常数不继承 |
| 位图 | bitmap_manager 是负载计数器（include/AI/network/core/bitmap_manager.h:26-73）；DAGNode::set_subtasks_by_bitmap 无调用方；无版本/哈希 | 节点块划分位图，由形状与算子规则派生，带 space/version/hash，可重建；运行期只消费 |
| 内存计划 | 无图级内存计划：Tensor 自持缓冲（core/tensor.h:294-296）、router 按值存图（tensor_router.h:62-63）；runtime/memory/ 在 src/AI 零引用 | 编译期生命周期分析 → arena 槽/别名分配，峰值可核算；缓冲来自 plan，执行期不自行分配（除动态轴） |
| 多输出/多任务 | detect head 只产一个扁平 1D 张量（detect_head_operator.cpp:561-584），解码元数据只认第一个 head（post_processor.cpp:94），NetworkConfig 无输出名声明；无 pose/keypoint 代码、无 task 字段消费方（ndjson_converter.h:91） | outputs[]/tasks[] 一等；detect head 泛化为 cls/reg/kpt 多分支；关键点按草种独立通道 + 类别 embedding；类条件 mask 由 task 声明；共享子图单实例 |
| 后处理与时序 | 4 个无状态 decoder（post_processor.cpp:404-444），跨帧逻辑在外部（demo）；无状态生命周期概念 | decoder/processor 注册化；状态处理器按 stream 维护，显式 reset/advance，状态不进算子缓存；时序一致性窗口可配 |
| 训练 | DAGTrainer 手写逆序、单 loss_fn_（dag_trainer.h:274）、target 硬编码每行 5 值（yolov8_loss.cpp:795）、无 mask、无 kpt、无 mAP/OKS/PCK（仅混淆矩阵与 PR/F1） | train plan 从同一 IR 派生（损失节点 + 反向序 + 梯度缓冲）；多输出 loss 分路回写；类条件 kpt mask；mAP/OKS/PCK；np 小样本收敛 + 算子对拍；量产权重待 DX12 |
| 精度证据 | t9_v1_v2_outputs_memcmp_identical（test_parallel_inference.cpp:1079）覆盖 V1 vs V2 | 扩展为三方：V1 vs V3 解释器 vs V3 并行执行器，全部位级 memcmp 全等 |
| 性能基线 | V1 单帧 355ms@32 路（640），office@160 p50 166.684ms/5.98fps（2026-11-02 T4a 修复轮:37）；V2 表现不如预期，仅作参考 | V3 吞吐与单帧不劣于 V1（同机交替三臂）；V3 ONNX 与 manual 两前端算子集合一致、耗时无系统性差异 |
| 后端 | CPU 主战场（DX12/GL 已有算子级 GPU 实现，训练走 DAGTrainer GPU 路径） | 首版 CPU-only 打通 IR/编译/多任务/训练收敛；DX12 二期接同一 ExecPlan，每算子 GPU vs CPU 对拍 |
| V2 收口 | T4 修复轮B（9 锚点 + 全量回核）、T4 修复审查、T5、S2、A1/A2、A3(a)(b)、T2 锚点 8/11 口径、intraop_scheduler.cpp:737,745 inflight_div 存疑均未闭环 | 不再施工；整理为「V2 缺省文案」写入开发手册，逐条记现状/原因/裁定/弃用条件（V3 上线且良好后 v1/v2 随即废弃） |

## 3. 明确不做

- 不重写 v1/v2，不改其行为；v1/v2 代码在本方案内不删（退役由后续文档与用户裁定）
- 不引入 onnxruntime 或任何第三方推理运行时作为依赖；导出件的外部可加载性用独立脚本验证，不进门禁
- 首版不做 GL 后端；DX12 为二期
- 不扩 ONNX 支持面到四尺度/yolov8-seg/其他 backbone——保持确定性拒绝，不做猜测性识别
- 不做动态 batch>1；不做全库 NHWC 切换（仅对声明需要的算子）
- 不做 3 引擎实例、不复制权重
- 执行期不做并行度启发式决策（v3 执行器不引用 intraop_scheduler）
- 不把解码搬出调用线程；不改运动补偿语义
- 不收编 examples 下其他 demo（yolov8_demo 之外）
- 不做分布式/多机/多进程推理
- 不提前做「参考解释器 + 并行执行器」之外的第三种执行后端
- 不在本方案内做真实田间数据采集与标注（数据链路先以合成噪声数据验证）
- 不在本方案内做自定义训练精度调优（mAP 等指标只验链路与可复现）

## 4. 关键决策

- V3 以新目录/新命名空间落地（include|src/AI/neural_network/v3/，namespace AI::neural_network::v3），v1/v2 冻结；不劣化基线 = V1（V2 仅作参考，因其表现不如预期）
- NetworkConfig 降级为前端输入：保留 JSON 解析兼容，但产出 IR，不再直接喂执行器；DAGBuilder/DAGNode/TensorRouter 属于 v1/v2 既有基建，v3 不复用其执行语义（只复用张量/算子实现的数值内核）
- IR 定义：values[]（dtype/shape/layout/bitmap_space/producer/consumers）+ nodes[]（op_key/version/params 类型化/ports）+ tasks[]（kind/outputs/head spec/post-processor/loss/metrics）+ outputs[] + bridges[]；schema_version 与规范化序列化 hash 是缓存与复现的根
- 注册表把「算子 / 融合规则 / 子图模板 / 任务种类 / bridge / 后处理器」统一契约化；setup 进算子契约，取代 4 份 dynamic_cast 分派表（dag_builder.cpp:53、inference_engine.cpp:43、parallel_inference_engine.cpp:76、trainer.cpp:31 只作为反例存在）
- 融合与 ONNX 子图识别从硬编码迁到规则：现有 fuse_conv_bn_silu 与识别器 emit_c2f/emit_sppf/emit_detect_head 都变成注册规则；CBS 三连由同一规则折叠，JSON 与 ONNX 产出同一 IR——这是 ONNX 路径差距的根治点，而不是翻 operator_fusion 布尔（翻了会与 apply_recognized_weights 的按索引配对冲突，ultralytics_recognizer.cpp:1893-1898）
- 权重重排 = 编译期一次性完成，布局由算子声明；现有 conv_weight_from_onnx/to_onnx 是恒等置换（graph_ir.cpp:546-595），V3 若改布局必须同时保留导出→导入的逐位对拍，不允许只改一侧
- 位图 = 节点块划分（channel/spatial/gemm）+ bitmap_space 声明 + version + hash；由形状与算子规则派生，编译期定，运行期只消费；这是 v3 文档里「位图派生」在本库的落地定义
- 调度 = 编译期成本模型 + 块划分；运行期零启发式；V2 的宽度口径、cap=core_threads−1、load_effective 判据、inflight_div 等全部不继承（它们属 V2 专属权衡）
- 交付策略参数化（ordered | latest）而不是双出口 API：V2 的 try_take_latest 能力以 policy 形式承接，保序语义仍为默认
- 状态后处理：processor 注册 + per-stream 状态存储 + 显式 reset/advance；状态不得藏进算子缓存；有状态处理器同一 stream 不可并发进入（这是对 V2 做法的纠偏）
- 多任务：outputs[]/tasks[] 一等；detect head 泛化为 cls/reg/kpt 多分支；关键点按草种独立通道 + 类别 embedding（两者都做）；类条件 loss mask 由 task 声明，编入 target spec
- train/infer 是同一 IR 的编译变体（两份 plan），不是图字段；同一 IR 产 plan_hash 可区分的 infer/train 计划
- 训练分两步：CPU 先出权重并确认链路与数值正确（小样本收敛 + 每算子参考/优化对拍），再推 DX12 高性能训练；GPU 接入后每算子 GPU vs CPU 对拍，保证回退路径与 GPU 数值正确性
- 数据：真实关键点标注尚未就绪，先以合成噪声数据集（可指定草种/关键点数/遮挡/重叠）验证链路与收敛；真实数据到位后不改编译与执行层
- demo 是交付产物：可构建 V3、退出打印 stats，但不参与三臂对拍、不作比值来源；验收对拍全部落在 bench/tests
- V2 未闭环项不再施工，整理为「V2 缺省文案」写入 docs/开发手册（含现状、未闭环原因、不再施工裁定、弃用条件、若重启需先读的上下文）
- 多作物一等（2026-11-14 用户追加）：一级作物（芦笋、辣椒等）只出框、绝不出关键点——结构层按类别在 head spec 声明关键点通道（作物类无关键点通道），后处理层对「关键点落入一级作物框/安全区」硬 veto 兜底；nc≥2 多作物模型是一等受保护公民，T5/T7/T9 验收必须含 nc≥2 用例
- 杂草必须支持多目标检测（2026-11-14 用户追加）：多草种、多实例同帧；不同草种形态与打击位置不同 ⇒ 按草种独立关键点通道（或共享通道 + 类别 embedding），按检测类别条件 gather，关键点语义统一为激光有效破坏点（依据 E:\桌面\除草机-框选-关键点模型.txt §二.1）
- 多任务数据集格式由用户 Python 侧编写并验证中，改点要求由用户交付；T7 target spec 与 T8 解析 schema 以用户交付格式为准，未交付前不自行冻结字段

## 5. 风险

- IR 重写周期长：13 个任务串行，多任务与训练同源会挤压在一起；首版只承诺推理 + CPU 训练收敛，量产权重明确依赖 DX12 二期
- 位级 memcmp 对布局/融合/并行归约极严：V2 已踩过 gemm 余数路径不位级（CONTEXT.md 红名单 raw_diff 1.907e-05），V3 必须固定归约顺序与块划分，否则位级门槛不可达
- 多输出与 kpt 通道改变解码/组装布局，历史 ONNX 与旧权重需重导；导出→导入的逐位对拍是唯一防线
- ONNX 识别器的参数配对依赖「拓扑序 == 发射序」（ultralytics_recognizer.cpp:1900-1912），规则化后必须改为按名字/形状配对，否则融合一改就报算子数不一致
- 训练侧 CPU 收敛慢；若合成数据分布过于简单，链路通但真实数据表现未知，验收口径必须写明「只验链路」
- DX12 二期：GPU 算子覆盖不均（部分算子无 GPU backward），回退路径数值差异会成为新缺陷源，需要每算子对拍而非端到端对拍
- 编译缓存跨机器/跨编译器可复现性受浮点与内存序影响，plan_hash 必须只覆盖确定性字段
- v1/v2 冻结但共享算子/张量实现，V3 若改动共享内核会同时动基线，任何共享改动必须跑 v1 基线与 t9 对拍
- 状态处理器与多帧在途交叉：乱序帧、stream 隔离、reset 时机都是并发缺陷高发区，需确定性用例而非仅压力测试
- 手册同步容易漂移：V2 因 file:line 漂移吃过 9 条 FAIL，V3 每轮必须跑锚点回核脚本，禁止手写行号
- demo 依赖真实相机与 OpenCV GUI，V3 demo 集成的验证需要人工实跑，子代理无法自动取证
- 13 个任务全部为路线 1 串行，A 段一旦开始必须跑完；中途插入用户并行改动（当前工作区 39 项未提交）会污染基线，每轮开工前必须核对 git status 与文件哈希
- 「安全」相关指标（危险假阳性率、拦截率）缺少真实田间数据与标定，本方案只能给接口与合成数据用例，不能宣称安全性已验收

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T0 · V2 缺省文案与退役条件（写进开发手册）

**路线：** 路线 2
**改动意图：** 把 V2 全部未闭环项整理成手册里的「V2 缺省」章节：T4 修复轮B（9 条锚点 + 全量回核脚本未做 + 检查点未写）、T4 修复审查轮、T4 demo 实跑取证、T12/T13 flaky、T5 minspeedup 分窗、S2（c2f/sppf/detect_head 内部 conv 并行）、A1 帧间饥饿未证明、A2 V2 慢于 V1 未定量归因、A3(a) overhead 含池排队污染闸门、A3(b) unit_cost 选择偏置、T2 文档锚点 8/11 口径不一、intraop_scheduler.cpp:737,745 的 inflight_div 与 P:118「删除」与 P:383「原样」矛盾、T7 BN/SiLU 与 G1' 的冲突。每一条写：现状、未闭环原因、不再施工的裁定、弃用条件（V3 上线且良好后 v1/v2 随即废弃）、若日后重启需先读的上下文（方案文件、检查点载体目录）。同时保留可采信结论（T3 闭环、T8 结案边界、A3 关闭与两缺陷）作为历史事实。纯文档，不写代码。
**涉及范围：** docs/开发手册/ai/neural_network/inference/{async_parallel_engine.md,parallel_inference_engine.md,inference_engine.md}；新增 docs/开发手册/ai/neural_network/v2-deferred.md

**质量门：**

- [ ] 逐条可索引（编号 + 一句话 + 证据 file:line），与 V2 台账（第 2 次移交提示词第九/十一节 + 2026-11-07 方案偏差台账）无遗漏
- [ ] 弃用条件写明：V3 上线且良好 → v1/v2 随即废弃；并写明「不拆除前的保留义务」（基线对拍仍要用）
- [ ] 不出现与事实冲突的「已完成」措辞；A3/T3/T8 的已结案结论作为历史事实保留但标注「V2 阶段结论，V3 不复用」
- [ ] inflight_div 的矛盾明确记录为「待裁定」，不自行判定
- [ ] 手册内链与锚点可达（无死链）

### T1 · v3 IR 与注册表契约

**路线：** 路线 1
**改动意图：** 新增 v3 目录与命名空间。IR 承载 values（name/dtype/shape/layout/bitmap_space/producer/consumers）、nodes（op_key/version/typed params/ports）、tasks（kind/outputs/head spec/post-processor/loss/metrics）、outputs[]、bridges[]、schema_version 与规范化序列化 hash。注册表把算子描述（params schema、端口、shape_fn、layout rule、backend capability、block/bitmap rule、ONNX expand rule、setup 入口）、fusion rule（pattern → replacement + 权重变换 + 校验）、subgraph template、task kind、bridge、processor 统一登记；RuleSetVersion = 注册表快照哈希。校验 pass：端口/形状/dtype/layout/任务/位图空间/输出声明，失败给确定性错误码 + 节点清单。
**涉及范围：** include/AI/neural_network/v3/ir/*、v3/registry/*；src/AI/neural_network/v3/{ir,registry}/*；tests/ai/neural_network/v3/test_ir_*.cpp；docs/开发手册/ai/neural_network/v3/{ir.md,registry.md}

**质量门：**

- [ ] IR 能表达多输出、tasks、bridge、bitmap space，带 schema_version；规范化序列化同输入同 hash（跨进程）
- [ ] 注册一条新算子 + 一条新融合规则，执行器零改动（对照单测通过）
- [ ] 校验能确定性拒绝：缺端口、形状不符、多输出未声明、位图空间不匹配四类
- [ ] v1/v2 既有 113 个 target 全部不受影响（v1/v2 零改动）
- [ ] IR dump 工具可用（供后续所有任务与质量轮取证）

### T2 · 编译管线 + ExecPlan + 参考解释器

**路线：** 路线 1
**改动意图：** 编译器：IR → ExecPlan。pass 链：常量折叠（含 BN 恒等、DFL anchor 常量）→ 编译期权重重排（按算子声明布局，逐位对拍）→ 规则化融合 → 显式 bridge 插入 → 位图派生（块划分 + space + version/hash）→ 调度计划（成本模型 → 每节点宽度/块数）→ 内存计划（生命周期/arena/别名/峰值核算）→ train|infer 变体 → ExecPlan（含 plan_hash 与缓存键：IR hash + 规则集版本 + 位图版本）。参考解释器只消费 ExecPlan，顺序执行保语义，先跑通 yolov8n 手动 JSON 并与 V1 位级 memcmp 全等。
**涉及范围：** src/AI/neural_network/v3/compile/*；v3/run/interpreter.*；tests/ai/neural_network/v3/{test_compile_*.cpp,test_plan_repro.cpp,test_interpreter_vs_v1.cpp}；docs/开发手册/ai/neural_network/v3/{compile.md,exec_plan.md,bitmap.md,memory_plan.md}

**质量门：**

- [ ] 解释器 vs V1 同图输出位级 memcmp 全等（t9 口径，含 @96/@160/@640 三档）
- [ ] 删缓存重建 plan_hash 一致；同 IR + 同规则集版本 + 同位图版本跨进程 plan_hash 一致
- [ ] 位图删除重建哈希一致；不同线程预算产出不同 bitmap_version 且 plan_hash 可区分
- [ ] 执行期无 JSON/ONNX 解析（grep）；plan 只读
- [ ] 新增融合规则只改注册表（对照单测），执行器与编译器 pass 代码零改动

### T3 · 前端：JSON→IR 与 ONNX→IR（规则化展开）

**路线：** 路线 1
**改动意图：** JSON 前端把现有 NetworkConfig 事实迁到 IR（保留解析兼容，产出 IR）。ONNX 前端直接 lowering 到 IR：标准子图（CBS、c2f、sppf、detect_head、DFL/decode 段）由注册表 onnx_expand 规则识别并折成复合节点，判定从硬编码识别器迁到规则；CBS 三连由融合规则统一折叠（等价修复 F1，且不需要翻 operator_fusion 布尔、不触发 apply_recognized_weights 的按索引配对冲突）；DFL anchor 作为常量进 IR；权重只重排一次；参数按名字+形状配对而不是下标。支持单输入/多输入、单输出拼接与多输出、batch=1；不支持形态给确定性错误码 + 未识别节点清单，不落盘中间产物、不猜。
**涉及范围：** src/AI/neural_network/v3/frontend/{json,onnx}/*；tests/ai/neural_network/v3/{test_frontend_json.cpp,test_frontend_onnx_*.cpp}；docs/开发手册/ai/neural_network/v3/{frontend_json.md,frontend_onnx.md}

**质量门：**

- [ ] 官方 yolov8n.onnx 与手写 JSON 产出同一 IR：节点集合、typed params、权重逐项一致，plan_hash 相同（若有差异必须逐项列出并解释）
- [ ] CBS 7 组折叠为 conv_bn_silu，两条前端算子数一致（对照 v1 路径的 37→30 事实）
- [ ] 多输出与单输出拼接两种形态各有用例（含官方 yolov8-pose 形态的通道 4+nc+3K）
- [ ] 失败路径确定性：错误码 + 未识别节点清单；无任何落盘中间 ONNX
- [ ] 导出→导入权重逐位对拍通过

### T4 · 并行执行器 + 交付策略 + bench 三臂

**路线：** 路线 1
**改动意图：** 执行器只消费 ExecPlan：帧槽、按位图块划分派发、缓冲来自内存计划、线程池复用（不新建池、不二次 init）、在途帧 N 可配。交付策略参数化 ordered | latest（V2 try_take_latest 能力以 policy 承接，不做双出口 API）。与解释器位级对拍（多帧多输入固定种子）。bench_inference_v1v2 扩为三臂：V1 / V3-manual / V3-ONNX，同机交替，自动断言 V3 不劣于 V1、V3 ONNX 与 manual 无系统性差异。
**涉及范围：** src/AI/neural_network/v3/run/{executor.*,delivery.*}；tests/ai/neural_network/v3/test_executor_*.cpp；tests/ai/neural_network/bench_inference_v1v2.cpp（新增 V3 两臂，不动既有断言）；docs/开发手册/ai/neural_network/v3/executor.md

**质量门：**

- [ ] 解释器 vs 并行执行器位级 memcmp 全等（在途 1/2/3 帧、ordered/latest 两策略）
- [ ] bench 三臂同机交替可产出并落盘记录（固定电源计划）；V3 吞吐 ≥ V1，单帧不劣于 V1
- [ ] 既有 bench 断言 2.5× 与 lat_ratio<=1.0 未被改动
- [ ] 执行器内零引用 intraop_scheduler / DAGBuilder（grep）（按 §7 2026-11-15 裁定：intraop 引用与驱动线程内联复合节点放行；DAGBuilder 仍禁）
- [ ] 在线途 3 帧下无缓冲踩踏（压力用例 + 位级重复性）

### T5 · 多任务 IR + 多输出 head + 标准 ONNX 导出

**路线：** 路线 1
**改动意图：** tasks[]/outputs[] 一等；detect head 泛化为 cls/reg/kpt 多分支（保留 DFL/box 语义），关键点按草种独立通道 + 类别 embedding 参数（两者都做），head spec 声明式（草种表来自 task 配置，改表零代码）。标准 ONNX 导出支持多输出（det 与 kpt 分张量，或官方单输出拼接形态），写全 opset/initializer/I-O dims/dtype 与 metadata（含 IR hash 与规则集版本）；round-trip：IR→ONNX→IR 图同构 + 权重逐位一致。共享 backbone 单实例。
**涉及范围：** src/AI/neural_network/v3/{ir/task.*,compile/head_spec.*,frontend/onnx/export.*}；复用 operators 数值内核；tests/ai/neural_network/v3/test_multitask_*.cpp；docs/开发手册/ai/neural_network/v3/multitask.md

**质量门：**

- [ ] 同一 backbone 两个任务共享节点实例计数 == 1（内存与实例断言）
- [ ] species 表改动零代码：改配置后通道数与 mask 形状正确，重编译通过
- [ ] 单输出拼接与多输出两形态都能编译、执行、导出、再导入（round-trip 权重逐位一致）
- [ ] 导出件通过自家 parser 读回同构；外部可加载性用独立脚本验证并留记录（非门禁）
- [ ] 多任务模型在合成输入上可执行并产出结构化多输出（含 kpt 通道）
- [ ] nc≥2 多作物（≥2 个一级作物类 + 杂草类）与杂草多目标（多实例同帧、按草种关键点通道）用例通过：作物类无关键点通道、共享 backbone 实例计数==1、改表零代码重编译

### T6 · 后处理与状态处理器（除草机识别侧职责）

**路线：** 路线 1
**改动意图：** decoder/processor 注册化：无状态解码（NMS、类条件 gather、框滤关键点）+ 有状态处理器（时序一致性：连续 N 帧稳定才入候选、单帧闪光丢弃）。per-stream 状态存储与显式生命周期（reset/advance），状态不进算子缓存；有状态处理器同一 stream 不可并发进入。安全区几何：d / r_spot / margin / u → allowed_offset；输出 priority / veto_reason（overlap_asparagus, too_close, low_kp_conf, temporal_unstable, class_ambiguous, kp_out_of_box）/ vision_pass 的结构化候选；识别侧只做候选生成门控，最终 veto 权在控制侧（接口写清）。
**涉及范围：** src/AI/neural_network/v3/run/processors/*；v3/ir/task 输出签名；tests/ai/neural_network/v3/test_postprocess_*.cpp；docs/开发手册/ai/neural_network/v3/postprocess.md

**质量门：**

- [ ] 六类 veto_reason 全覆盖单测（每条至少一正一反用例）
- [ ] 状态处理器按 stream 隔离：两路流交错输入互不污染；reset 后无残留（计数/内存断言）
- [ ] 多帧在途下状态推进顺序确定（ordered 语义）；乱序/丢帧被显式处理并记数
- [ ] 无状态处理器可并行、有状态处理器同 stream 串行（并发用例）
- [ ] allowed_offset < min_tol 时 veto 路径有独立用例
- [ ] 一级作物保护双防线：作物类结构上不产出关键点；「关键点落入一级作物框/安全区」必 veto 正反用例各一；veto_reason 类别条件化（overlap_crop 携带作物类别，兼容既有六类语义）

### T7 · 训练计划（train 变体）+ 多输出 loss 编排（CPU 收敛）

**路线：** 路线 1
**改动意图：** 从同一 IR 派生 train plan：前向复用推理计划节点 + 损失节点 + 反向序（plan 生成）+ 梯度缓冲（来自内存计划）+ 优化器/调度器绑定。执行器按 plan 跑反向，取代手写逆序循环。多输出 loss 编排：每任务 loss（det: cls/box/dfl；kpt: 类条件关键点损失）→ 加权和 → dPerOutput 分路回写；类条件 mask（非杂草类别/无 kpt 标注不参与）编入 target spec。CPU 上用合成噪声数据做小样本收敛与梯度正确性验证（不做量产）。
**涉及范围：** src/AI/neural_network/v3/{train/*,loss/*}；tests/ai/neural_network/v3/test_train_*.cpp；docs/开发手册/ai/neural_network/v3/train.md

**质量门：**

- [ ] 同一 IR 产 infer/train 两份 plan，plan_hash 可区分；IR 序列化无 mode 字段（图字段无模式污染）
- [ ] 反向由 plan 驱动：解释器训练与执行器训练各跑一遍，梯度位级一致
- [ ] 合成数据 loss 单调下降、固定种子可复现、可断点续训
- [ ] kpt loss mask：非目标类别/无标注实例梯度为 0（数值断言）
- [ ] CPU 产出权重可回载推理并给出与训练前不同的输出（链路闭环）
- [ ] nc≥2 下类条件 mask 复跑：非目标类与作物实例的关键点梯度==0（数值断言）

### T8 · 数据链路与指标（pose）

**路线：** 路线 1
**改动意图：** 数据集层：NDJSON/COCO 关键点解析（消费 ndjson_converter.h:91 的 task 字段）、点级 letterbox/翻转/缩放变换（与框变换同源、可逆）、类条件 mask 生成、合成噪声数据集生成器（可指定草种数、每实例关键点数、遮挡/重叠比例、样本量）。指标层：mAP（IoU 扫描）、OKS、PCK、逐类混淆矩阵、时序稳定率、漏打率/否决率。
**涉及范围：** src/AI/neural_network/v3/data/*、v3/metrics/*；tools/synth_pose_dataset.*；tests/ai/neural_network/v3/{test_data_*.cpp,test_metrics_*.cpp}；docs/开发手册/ai/neural_network/v3/{data.md,metrics.md}

**质量门：**

- [ ] 关键点与框的变换往返一致（正反变换误差 0 或位级），翻转后左右关键点索引语义正确
- [ ] 合成数据可生成、可复现（固定种子 + 元数据落盘）
- [ ] mAP/OKS/PCK 有与参考实现对齐的数值用例（给定输入 → 已知指标值）
- [ ] 无真实数据时验收口径写明「只验链路与可复现，不宣称精度」
- [ ] mask 生成与 loss 消费形状一致（联调用例）
- [ ] 解析 schema 以用户交付的多任务数据集格式为准（Python 侧验证中）；格式未交付前不冻结字段，交付后补对齐用例

### T9 · 算子模块对拍框架（CPU 参考 vs 优化实现）

**路线：** 路线 1
**改动意图：** 为每个注册算子建立对拍框架：参考实现（解释器路径，逐算子顺序执行）vs 优化实现（分块/多线程/融合）；覆盖融合算子与非融合三连的等价性（conv_bn_silu vs conv+bn+silu 位级一致）、多线程块划分变化下的归约顺序固定；该框架在 DX12 二期直接扩为 GPU vs CPU 通道（含回退路径）。这是用户要求的「算子独立模块对拍」的落地载体。
**涉及范围：** tests/ai/neural_network/v3/test_op_parity_*.cpp；v3/registry 中的 parity 声明；docs/开发手册/ai/neural_network/v3/parity.md

**质量门：**

- [ ] 每个注册算子都有对拍用例（清单 100% 覆盖，缺一即失败）
- [ ] conv_bn_silu vs conv+bn+silu 的等价性按 **2026-11-15 用户裁定口径**（见 §7 同日条）：融合 vs 三连 `max_abs ≤ 2e-5` 且良态 `max ULP ≤ 8`，两类配置（良态/抵消）都设断言并打印实测；**且恒等 BN（γ=1/β=0/μ=0/σ²=1−eps）下融合与三连必须逐字节相等**（证明折叠机制本身零误差）。未融合路径与其余所有对拍仍为位级口径。yolov8n 的 7 组 CBS 全量覆盖不变。
- [ ] 不同线程预算/块划分下位级一致（归约顺序固定）
- [ ] 对拍框架提供统一报告（算子 / 位级 / 最大差 / 用例数）

### T10 · DX12 接入 ExecPlan（二期）

**路线：** 路线 2
**改动意图：** 二期启动条件：首版（T0–T9、T11、T12）收口且用户裁定启动。内容：算子 GPU 实现按注册表 backends 接入 ExecPlan（kernel 选择、显存缓冲来自内存计划、异步提交与在途帧）；GPU vs CPU 每算子对拍（含无 GPU 反向算子的 CPU 回退路径）；训练高性能路径接入，量产权重由 V3 自己训出。不改 v1/v2。
**涉及范围：** src/AI/neural_network/v3/{compile/gpu_*,run/gpu_executor.*}；tests/ai/neural_network/v3/test_gpu_parity_*.cpp；docs/开发手册/ai/neural_network/v3/gpu_backend.md

**质量门：**

- [ ] 每个算子 GPU vs CPU 对拍通过（无 GPU 实现者必须显式声明回退并记录）
- [ ] 回退路径数值正确（回退与全 CPU 结果位级一致）
- [ ] 训练在 DX12 上产出可交付权重的完整闭环（训练→保存→V3 推理）
- [ ] v1/v2 路径零改动（git diff 与 t9 对拍验证）

### T11 · demo 构建 V3（交付产物，不参与对拍）

**路线：** 路线 1
**改动意图：** run_yolov8 增加 V3 引擎选择：装载（JSON / 标准 ONNX 直接 lowering 到 IR）→ 编译 → 执行 → 后处理，退出打印 Session::stats()（plan_hash、rule_set_version、bitmap_version、在途帧、每节点块数、交付策略）与结构化候选（含 veto_reason/priority）。保留 V1/V2 分支可用。demo 只报本次运行实况，不参与三臂对比、不作比值来源。
**涉及范围：** examples/yolov8_demo/run_yolov8.cpp（V3 分支）、examples/yolov8_demo/CMakeLists.txt；docs/开发手册/ai/neural_network/v3/demo.md

**质量门：**

- [ ] 构建产出 run_yolov8，V3 分支可跑通（合成输入可无人值守自测）
- [ ] 退出统计字段齐全且与 plan 内实际值一致
- [ ] V1/V2 分支仍可用（回归）
- [ ] 不引入相机/GUI 之外的新依赖；demo 数字在手册中标注「本次运行实况」

### T12 · 手册与验收收口

**路线：** 路线 1
**改动意图：** V3 手册全套（ir/registry/compile/exec_plan/bitmap/memory_plan/executor/frontend_json/frontend_onnx/multitask/postprocess/train/data/metrics/parity/demo）同步；性能不劣化三臂对比与缓存复现验收记录；位级证据汇总；锚点回核脚本全量跑；临时文件清理；按任务粒度提交（只暂存本方案路径）。
**涉及范围：** docs/开发手册/ai/neural_network/v3/*；验收记录文档；根 README 与项目上下文文档的 V3 条目

**质量门：**

- [ ] 锚点回核脚本 MISMATCH=0（全量，非抽样）
- [ ] 三臂同机对比记录落盘（固定电源计划）；删缓存重建 plan_hash 一致
- [ ] ctest 定向目标全绿；新增用例只增不删
- [ ] 临时产物清单核对后清理，不碰用户并行改动
- [ ] 提交只含本方案路径（git status 对照基线）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-11-13T10:57:50.768Z] 用户 2026-11-13 当面裁定：T0 为纯文档任务，豁免只读质量轮（原话「基本纯文档更改派质量轮浪费token，我批准的」）。T0 实现轮完成后不派质量轮，直接进入 A 段 T1；T0 产出不再有独立质量轮结论，其手册内容由 T12 收口时的锚点回核脚本与最终质量轮全量覆盖。本条为对 skill「每轮实现→质量→修复→审查」流程的用户授权偏离，记录进偏差台账。
- [2026-11-14T16:35:19+08:00] 用户 2026-11-14 追加四项要求并指示「记录」进方案：①一级作物（芦笋/辣椒）只出框绝不出关键点——结构层通道声明 + 后处理硬 veto 双防线；②nc≥2 多作物是一等受保护公民，T5/T7/T9 须含 nc≥2 用例；③杂草必须支持多目标检测（多草种多实例、按草种独立关键点通道，依据 E:\桌面\除草机-框选-关键点模型.txt）；④多任务数据集格式待用户 Python 侧交付，T7/T8 schema 以其为准。增补由父会话派子代理落盘（父会话不直接连写），§4 与 §6 同步更新。
- [2026-11-14T11:58:35.938Z] T2 质量轮判定未通过（5 门 PASS，但报中危实现缺陷 D1：compile.cpp is_identity_bn 未判 eps，BN 缺省 eps=1e-5 ⇒ 折叠后与 V1 非位级；另 3 处手册偏差 D4-1/2/3）。按流程需开 T2 修复轮；但本会话进程为 Low Mandatory Level（whoami /groups 已验：Mandatory Label\Low），build\ 与既有源码均为 Medium 完整性，低完整性写/构建被 MIC 拒绝（实测 build 写入 Access denied），且子代理审批服务不可用（质量轮 build 工具两次含 danger-full-access 提权均报 no approval service）⇒ 子代理无法完成代码修改与重建。故需父会话带 sandbox_permissions 提权执行：①写权限探测 ②D1 最小修复 + 4 页手册偏差修正 ③定向 target 重建与 3 测复跑，随后派只读修复审查轮独立复核（其只读+直跑 exe 能力已由质量轮验证可用）。

- [2026-11-14T23:10+08:00] T3 质量轮裁定与口径修正（父会话据只读质量轮结论登记）：①「识别迁到规则」未达成——v3 ONNX 前端仍调用 v1 硬编码识别器（ultralytics_recognizer.cpp:1734-1745 单输入/单输出闸门），v3 侧只有 onnx_expand 规则登记 + V3C1022 契约闸门 + 规则化融合；5 条质量门按字面 5/5 PASS，按 §6 T3 改动意图判未达成。A 项（matcher 迁移 + c2f/sppf/detect/DFL 结构匹配）建议作为 **T5 前置的独立任务**，不在 T4 前做；T4 只用未融合 37 节点 plan。②方案 §6 T3 门 2 的「37→30」为文本错误，正确口径 **37→23**（v1 test_yolov8_e2e.cpp:155-157 断言 37−7×2=23；T3 两前端实测 37→23、conv_bn_silu=7、leftover=0）。③门 3/门 5 注记顺延 T5：当前多输出为合成 IR 用例、导出为 v1 路径过渡证据 ⇒ **T5 门禁必须显式加「v3 多输出 ONNX 导入」与「v3 IR→ONNX→IR round-trip（权重逐位）」**。④D 缺口：conv_bn_silu 三源权重合成未实现，融合 plan 载权不可执行（bind_frontend_weights 37 vs 23 ⇒ V3W1001）⇒ **T9 前必须补，T4 不得启用融合 arm**。
- [2026-11-15] T4 修复轮 r2 用户裁定（父会话转达，逐字引用用户原话）：「不冲突，引用intraop是ai层面的逻辑封装，runtime只是个提供线程的池子，不参与具体调度，只参与执行。」落地范围：①**允许** v3 executor 引用/复用 AI 层 intraop 封装（如 `core::intraop_subtask_scope` / 算子内 intraop 并行）以实现复合节点（c2f/sppf/batch_norm/detect_head 等）的算子内并行；②**仍然禁止**改 `include/runtime/**`、`src/runtime/**`（thread_pool.* 等）的任何代码/语义，也不得改其 init 口径；③**对 §6 T4 门 4「执行器内零引用 intraop_scheduler / DAGBuilder」**：intraop（intraop_scheduler / intraop_parallel / intraop_subtask_scope）引用部分放行，**DAGBuilder 仍禁**；④**对 §9.3「内联执行只允许一种形态」**：放行「驱动线程内联执行单块复合节点」这一形态（驱动线程=API 调用线程，非池任务上下文，且该内联执行不等待任何子任务），`inline_waits == 0`（池任务内等待子任务）仍是硬门、不放宽。本条只作放行，不改变 §6 T4 其余质量门（解释器 vs 执行器位级 diff=0、real 吞吐 ≥V1、latency ≤V1、线程池零 diff 等）与既有阈值/断言。T4 修复轮 r2 按此实现与实测（执行模型见 docs/开发手册/ai/neural_network/v3/executor.md）。
- [2026-11-15] **T4 通过记录 + 残余风险**（父会话据修复审查轮结论登记；用户 2026-11-15 裁定原文见上一条，不再重复长引用）。
  - **结论链**：T4 质量轮 **FAIL**（延迟硬门：latency 比 1.046~1.050 > 1.0）→ 修复轮 r2（内联执行 `auto_single_frame`、intraop 复用通道缺省关闭）→ 修复审查轮 **R1–R10 全 PASS** ⇒ **T4 判通过**。
  - **关键数字**：latency 官方两次 **0.964~0.973**（t4_v3_logs/r2_bench_official1/2.out）；审查独立跑 **0.978~0.992**（t4_v3_logs/qa2_bench_official.out）；real **2.46~2.71×V1**；parity 九档 **diff=0**；t9 **memcmp_fail=0**；ctest **14/14**；手册锚点 **414/0**（SCALE=414、MISMATCH=0、NOTFOUND=0）。
  - **残余风险与后续门禁**：
    1. **余量薄**（官方 2.7~3.6%；A/B 60 帧口径曾见 1.042/1.203）⇒ **T12 最终质量轮必须以 ≥2 次干净窗口重跑三臂并记录 latency≤1.0，不达标即不得收口**。
    2. **intraop 复用通道待开**：须等 T9 把算子块内核做成 16 列位级对齐后再开启该通道，并补 parity 工件（当前 `inline_intraop=true` 实测 1~3 ULP 非确定差异）。
    3. **计时口径偏差**：内联档计时起点相对 V1 略有利 ≈0.3~1.5ms（0.2%~1%），如实记录、不掩盖。
    4. **T5 多分支注意**：在途 1 时内联会把独立分支串到驱动线程（并行度下降），T5 多分支用例需留意。
    5. **既有 V2 门禁噪声**：既有 V2 2.5× 读数漂移 2.203~2.642 会让 bench 偶发 EXIT=2，属既有门禁、非 V3。

- [2026-11-15] **T5 实现轮决策与偏差**（子代理执行，父会话复核；条目只追加，不改原文）：
  - **A 项闭环方式**：新增 v3 自有 matcher（src/AI/neural_network/v3/frontend/onnx/matcher.cpp，由 v1 recognizer 算法迁入 v3 命名空间并改为注册表规则驱动），前端不再调用 `ultralytics_recognizer`（grep 只命中注释）。`OnnxRuleDesc` 增 `matcher` / `expander` 实现键并进快照；匹配骨架由 pattern 推导（CBS=三条子规则拼接、c2f/sppf=复合 pattern、detect_head 原子必须在 pattern 内），实测「删 c2f pattern 的 Split ⇒ V3C1022」证明 pattern 参与匹配。范围：拓扑判定沿用 yolov8 家族支持面，不是任意图匹配器；v1 识别器零 diff。
  - **C 项（多输出导入）**：matcher 支持 `graph.output.size() > 1` 逐输出 lowering 并保持 ONNX 声明序；`detect_head` 多输出拆张量仍确定性拒绝（pose 资产缺失；属 T6/T8）。多输出导入取证改用 v3 自有导出的本原语图（conv/bn/silu/concat/upsample/maxpool）round-trip，非官方 pose。
  - **门 5 v3 版**：新增 `export_ir_to_onnx`（标准 ONNX，opset13/ir7、I-O dims、initializer、metadata 含 ir_hash 与规则集版本；单输出拼接与多输出同路径）。round-trip 实测两形态 graph_diff=0、权重 memcmp=0、plan_hash 相同；导出件经第三方 `onnx`（1.23.2）load+checker PASS（独立脚本，非门禁）。
  - **导出支持面偏差**：复合算子（c2f/sppf/detect_head）**不展开导出**（V3C1030 确定性拒绝），因为其标准展开属 v1 standard_exporter 口径、猜测性展开会破 C1/位级口径。多任务 det+kpt 模型的「导出/再导入」因此本轮为 PARTIAL：执行/编译/多输出已在合成 IR 取证，导出留待 T12 与 v1 导出器统一。
  - **多任务落地口径**：det 任务分支节点用 `detect_head`，kpt 任务分支节点用 1×1 `conv2d`（out_channels=Σ_species 3·K_s，按草种独立通道）；类别 embedding 以 `{nc, embed_dim}` 形状声明（学习量归 T7）；作物物种 keypoints 必须 0，作物类 `class_kpt_channels==0`（结构无通道）+ validate 断言；草种表由 JSON task_config 驱动（改表零代码，实测 8→6 通道 54→48、plan_hash 可区分）。
  - **未启用融合 arm**（D 遗留）：本轮所有 plan 均为未融合形态；`conv_bn_silu` 三源权重合成仍未实现，T9 前必须补（沿用 T3 质量轮 D 结论）。
  - **环境（2026-11-15 修复轮按真实记录更正，不抹历史）**：T5 实现轮 15:33–15:35 曾**两次 LNK1104**（用户并行 rhi 构建重写 rhi_dx12.lib / message.lib），当时 7 个目标未做最终重链；质量轮与修复轮重建时该阻塞**已解除**（17 目标全部重链通过）。测试指令为定向 `cmake --build ... --target`，未改 rhi/顶层 CMake/examples；tests CMake 仅纯追加 3 个 T5 target（含复用 T4 的 `if(TARGET mylib_rhi_vulkan)` 补链写法）。

- [2026-11-15] **T5 修复轮（P1–P4；只修质量轮所指问题，不扩大导出支持面、不做顺手优化）**：
  - **P1 多输入语义不再静默变化**：matcher 保留 `graph.input` 的真实名字与声明序（`matched_network::inputs`，include/AI/neural_network/v3/frontend/onnx/matcher.h:99），新增 `check_graph_inputs`（matcher.cpp:472）对「图输入与算子输出混合 / 一节点吃两图输入 / 图输入非首输入位 / 图输入未被消费」给确定性 V3C1021 + 节点/输入名清单；前端 `bind_graph_inputs`（frontend_onnx.cpp:79）按源图边把每个源节点 input_00 绑定到正确图输入 value，**同一图输入只留一个 IR 输入（去重）**，真实名字/顺序保留在 `FrontendDiagnostics::source_inputs`（frontend.h:58）与 `CanonicalMap::value`（canonicalize 的 move 后键退化一并修正，frontend.cpp:270）。实测：两输入（`in_a`/`in_b`）⇒ ir_inputs=2、`naming.value` 名映射正确、边绑定正确、解释器 vs 直接构造同构 IR diff=0/896 elems；一输入喂两源 ⇒ ir_inputs=1、两源共享同一 value、diff=0；三类不支持形态均确定性拒绝。官方 office 模型仍 37 节点 / 262 源节点全消费（P1 对单输入路径零回归）。
  - **P2 补测与导出 metadata**：`export_ir_to_onnx` 导出前先 `canonicalize_ir`（export_ir.cpp:170），`mylib_ir_hash` 改为 **canonical IR hash（== 再导入后 ir_hash）**，另写 `mylib_source_ir_hash` 记录调用方传入 IR（两形态实测 metadata=`10553db8d8191dc6`/`ede211a22a3b3b0d` 与导入后 ir_hash 逐字符相等）；新增 V3C1030 正反用例（复合算子 c2f/sppf/detect_head 清单拒绝 + 本原语导出成功 + 多图输入拒绝）与「metadata.ir_hash == 导入后 canonical ir_hash」断言（两形态各一）；failures 陈旧用例按实际语义更名 `multi_output_bare_conv_leaf_rejected`（拒绝原因=顶层裸 Conv 非登记形态，不是「单输出闸门」），detect_head 多输出确定性拒绝由 matcher 用例 `detect_head_multi_output_rejected` 覆盖。
  - **P3 文档与锚点**（只改 v3 手册 + 锚点脚本）：修正 frontend_onnx.md 的 :26/:29/:119 等错锚点、multitask.md §2/§3 字段锚点（kind 39/branch_node 40/num_classes 41/reg_max 42/strides 44/species 45/class_species 46/embed_dim 47/outputs 48；det_channels 127、reg_channels 128、class_kpt_offset 184、class_kpt_channels 186）；plan_hash 证据由旧中间值 `969dca6530f92a38` 更正为 **bb0067336ec62d80** 并标注旧值为中间日志；matcher 措辞更正为「pattern 由规则声明、分派按 op_type」（registry.md/frontend_onnx.md）；错误码 V3C1023、V3C1030–V3C1033、V3T1001–V3T1006、V3W1001–V3W1004 补进 compile.md §5（含 file:line）、multitask.md §10、frontend_onnx.md §7、ir.md §5（5004 bad_head_spec）。锚点脚本强化为「任何 `path.ext:NNN`（含无反引号）都必须：文件存在 + 行号在范围 + cited 行非空 + 主 token 命中」——单符号表格行严格（标识符 window=1、错误码 ±5），多符号行/散文任一 token 命中（标识符 ±3、错误码 ±8）；强化后 10 页 **SCALE=553 OK=553 MISMATCH=0 NOTFOUND=0 VERDICT=PASS**（实现轮旧脚本 492/492 曾放过上述偏差）。
  - **P4 环境历史更正**：见上一条 §7 T5 实现轮「环境」——把「rhi/Vulkan 未遇编译/链接失败」更正为真实记录（实现轮两次 LNK1104 已记录、修复轮重建解除），不抹历史。
  - **范围边界（如实记录）**：导出侧仍是**单输入**支持面（多输入导出 ⇒ V3C1030，显式用例覆盖）；导入侧多输入已支持；未新增任何导出算子、未动融合 arm、未改 v1/v2 与 runtime/thread_pool。

- [2026-11-15] **T6（第一阶段）登记与决策**（子代理执行，父会话复核；条目只追加，不改原文）：
  - **T5 残留③ 已登记并落实**：杂草多实例同帧的**实例级**断言落为 `test_postprocess_decode` 的用例 `grass_multi_instance_same_frame_isolation`（tests/ai/neural_network/v3/test_postprocess_decode.cpp:315）——同一帧 4 个草实例跨 3 个草种（grass_a 两株 + grass_b + grass_c），每实例独立解码、按检测类别 gather 到各自 slot；断言 kp 落在自己框内、kp_slot 正确（0/0/1/2）、记录数 = 实例数 + 1 条芦笋证据、**跨种串通道计数 0**、kp_out_of_box 0。
  - **rule_set_version 变化说明**：`registry::ProcessorDesc` 新增 stage / 输入输出签名 / 参数 schema / 函数入口（入口只记存在性 0/1，C12 无指针）并进注册表快照。**rule_set_version 随注册表增长而变化是预期行为；T1–T5 手册里的 plan_hash 证据对应 T6 之前的规则集快照，重新编译（登记处理器后）将得到新 hash。** 空处理器集合的注册表快照仍与 T1–T5 逐字节一致（`processors: []`），故既有 T1–T5 用例的 plan_hash 基线不受影响（veto 用例 `chain_resolution_and_registry_contract` 断言「空注册表 vs 登记后 version 不同、重复登记幂等」）。
  - **落地范围**：新增 `ai_neural_network_v3_processors` 静态库（7 个源文件）与三套用例（decode 10 / safety 10 / veto 13，共 33 例全绿；ctest 3/3）。处理器链由 IR `Task.post_processor` 声明解析、按 stage 升序定序（**解析期是唯一排序点，运行期不排序、不决策**）；七步管线第 1–5、7 步实现（NMS → 类别条件 gather → 框滤关键点 → 保护区安全区 → allowed_offset → 风险分级），第 6 步时序只落 `StreamStateStore` / `stateful` / `advance(ctx)` 契约占位。新增处理器「注册 + 声明进 task ⇒ 零代码改动即被执行」有对照单测（`custom_processor_zero_code`）。
  - **时序阶段留待第二阶段**：per-stream 状态存储与 reset/advance 判定、`window_frames=2`、关联门限（`max(assoc_tol_px_min, assoc_tol_ratio×框短边)` + `assoc_iou_min`）、`single_frame_policy=exempt` + `floor=2`、同 stream 不可并发进入、乱序/丢帧显式记数均**未实现**；本阶段全链路断言「永不出现 temporal_unstable、temporal_frames_seen 恒 0」（不假装通过），该类 veto 的六类语义仅以规则级用例覆盖主因选择 / vision_pass / priority 三条规则。
  - **新发现口径（供后续任务参考）**：①`class_ambiguous` 的「本类置信度低」分支在缺省配置下不可达（`nms.conf_threshold == class_gate.min_class_conf == 0.25`，NMS 用严格大于），缺省只会由 `min_margin` 分支触发；②`overlap` 与 `too_close` 不一定同时出现——关键点落在外扩矩形**角部**时 `d_zone=0`（overlap 成立）而 `d≈margin×√2≈14.1 mm` ⇒ `allowed_offset≈+3.4 mm`（不 too_close），与 Python 控制接口文档 §5.1 的语义固有形态一致。
  - **范围边界（如实记录）**：本阶段未接推理后端（T4 执行器 / T11 demo 的 det 与 kpt 分张量合并口径待集成时给出）；未改 v1/v2、runtime、thread_pool、rhi、examples 与顶层 CMake；`tests/ai/neural_network/CMakeLists.txt` 与 `src/AI/neural_network/CMakeLists.txt` 仅纯追加。

- [2026-11-15] **T6 第二阶段（时序）登记与决策**（子代理执行，父会话复核；条目只追加，不改既有行）：
  - **落地范围**：新增 `include|src/AI/neural_network/v3/run/processors/stream_state.{h,cpp}`（`PerStreamStateStore` + `StreamLease` + `temporal_assoc_tolerance_px`）；`processor.h` 冻结时序契约（`TemporalCounters` / `TemporalTrackSnapshot` / `TemporalStreamSnapshot` / `TemporalOutcome` / `StreamStateStore` 全生命周期 / `ProcessorContext::store+stream_id`）；`pipeline.h/.cpp` 接入 store 与 stream 键并新增 `require_stateful_context` run 门；`builtin_processors.cpp` 第 6 步由占位改为实现（`run_step_temporal`）；`postprocess_types.cpp` `validate_record` 新增两条时序不变量。新增用例 `tests/ai/neural_network/v3/test_postprocess_temporal.cpp`（14 例）；两处 CMake 仅纯追加（src 侧 +1 行源文件、tests 侧 +1 个 target 块）。库与 4 个用例 TU **编译通过**。
  - **★ 单帧语义纠正（第一阶段口径作废）**：第一阶段「participated=false / `temporal_frames_seen` 恒 0 / 不施加 floor」的口径**已被本阶段纠正为 Python 的 exempt 语义**（`src/temporal.py` 单帧豁免分支 + `postprocess.py` 第 7 步 `if priority > -1: priority = max(priority, single_frame_priority_floor)`）：单帧/短序列（`sequence_length < window_frames`）且 `single_frame_policy=exempt` ⇒ `temporal_frames_seen=1` + `temporal_exemptions=["temporal_single_frame_exempt"]` + **不**产生 `temporal_unstable` + `priority=max(p, 2)`（方向：priority 越小越危险 ⇒ floor 是「不得更危险」的下限，含 high_risk 的 0 档）；`veto` 档全部按 `temporal_unstable`；`error` 档确定性 `V3P1012`（不产出候选、状态不推进）。保护区作物记录恒不参与（`temporal_frames_seen=0`、豁免为空），由 `validate_record` 强制。
  - **新增错误码（V3P1xxx，确定性）**：`V3P1008` 有状态处理器缺必需上下文（store/config/frame 为空）；`V3P1009` stream 键非法（空 id / `sequence_length < -1` / 对未创建 stream 求快照）；`V3P1010` 同 stream 并发进入被检测到（per-stream 互斥 + `try_lock`，确定性 busy，**不阻塞、无死锁、无粘滞**）；`V3P1011` 乱序帧（`frame_index <= last_frame_index`）确定性拒绝推进（状态不变）；`V3P1012` `single_frame_policy=error` 且序列无法满足窗口。run 期唯一判定点：`require_stateful_context`（链里有 `stateful=true` 就必须有 store + 非空 stream 键）；无状态链不要求 store（可并行前提）。
  - **计数合同（字段名固定，供 T11 `Session::stats()`）**：`frames_advanced` / `observations` / `tracks_created` / `tracks_matched` / `tracks_evicted` / `tracks_cleared_on_discontinuity` / `tracks_active` / `max_tracks_active` / `temporal_unstable` / `exempted_single_frame` / `out_of_order_frames` / `dropped_frames` / `drop_events` / `enter_conflicts` / `resets`（+ 仅 `total_counters()` 有意义的 `streams_created` / `streams_destroyed`）。读取入口 `stream_counters` / `total_counters` / `snapshot`，同一批计数逐帧写进 `step6_temporal_consistency.*` 诊断。
  - **确定规则（关联 / 淘汰 / 乱序 / 丢帧 / 并发）**：①关联 = 同类 + `IoU >= assoc_iou_min` + `kp 距离 <= max(assoc_tol_px_min, assoc_tol_ratio × 本帧记录框短边)`，两条门限**都**要满足；配对按 (距离升序, `raw_index` 升序, `track_id` 升序) 全序后**全局贪心**（不依赖容器迭代顺序/浮点并列）；②淘汰 = 严格连续语义，帧末淘汰本帧未匹配轨迹 ⇒ 活跃轨迹数 ≤ 本帧观测数（内存有界）；③乱序 = 拒绝推进 + `out_of_order_frames`；④丢帧 = `dropped_frames += (跳号-1)`、`drop_events += 1`、轨迹连续性中断（既有轨迹清空并计入 `tracks_cleared_on_discontinuity`）、本帧一律 `frames_seen=1`；⑤并发 = 无状态可并行（2 线程结果与串行逐字节一致），有状态同 stream `try_lock` busy + `enter_conflicts` 计数，`StreamLease` 提供确定性取证。
  - **规则集版本变化说明**：`v3.pp.temporal` 的 `description` 由「第二阶段占位/未参与时序」改为实现口径；处理器 description 是声明式字段、进注册表快照 ⇒ **`rule_set_version` 会变化**（与第一阶段条目同款预期行为）。T1–T5 手册里的 plan_hash 证据仍对应 T6 之前的规则集快照；空处理器集合快照不变、既有 T1–T5 用例的 plan_hash 基线不受影响。
  - **第一阶段用例期望变更清单（逐条；断言只增不减，无删例）**：
    1. `tests/ai/neural_network/v3/test_postprocess_veto.cpp:269`（用例 `temporal_unstable_phase1`，名字保留以保用例谱系）：原期望「全链路 `temporal_frames_seen==0`、`temporal_exemptions` 空、`pipeline.temporal_participated=="false"`、`step6_*_participated=="false"`」→ 新期望「草种记录 `temporal_frames_seen==1`、豁免含 `temporal_single_frame_exempt`、`priority>=floor`、`participated=="true"`、`single_frame_mode=="true"`；作物记录仍 0/空」；依据 = `src/temporal.py` 单帧豁免分支（`TEMPORAL_EXEMPTION_SINGLE_FRAME`、`single_frame_priority_floor`）+ `src/postprocess.py` 第 6 步回写与第 7 步 floor。
    2. `tests/ai/neural_network/v3/test_postprocess_veto.cpp:547`（用例 `multitask_nc4_real_schema_full_chain`）：原期望 `step6_temporal_consistency.participated=="false"` → 新期望 `"true"`；依据同上（第 6 步现在真的执行）。
    3. `tests/ai/neural_network/v3/test_postprocess_safety.cpp:388`（用例 `below_min_tol_high_risk_branch`）：原期望 `priority==0` → 新期望 `priority==2`（单帧豁免 floor 对 `priority > -1` 的每一档生效，含 high_risk 的 0 档）；依据 = `src/postprocess.py::_grade_priority` 的 `if priority > -1: priority = max(priority, floor)`。
    4. `tests/ai/neural_network/v3/postprocess_test_utils.h` 的 `run_full` 与 veto 用例里唯一一处直接 `run_postprocess` 调用：仅**补充** `PerStreamStateStore` 与 stream 键实参（有状态处理器必须拿到 store 的契约），非期望值变更。
  - **范围边界（如实记录）**：未改 v1/v2、runtime、thread_pool、rhi、examples、顶层 CMake、cmake/**；未新增导出算子、未动融合 arm；`src/AI/neural_network/CMakeLists.txt` 仅 +1 源文件行（并把该块首行注释由「无状态七步管线」更正为「含第 6 步 per-stream 时序状态处理器」）、`tests/ai/neural_network/CMakeLists.txt` 仅 +1 target 块。
  - **环境阻塞与解除（如实记录，非本轮改动）**：2026-11-15 19:44–19:59，4 个 postprocess target 在**链接**阶段失败：`mylib_rhi_vulkan.lib(vk_backend_register.obj) : error LNK2001: 无法解析的外部符号 rhi::vulkan::detail::create_vk_context_instance(void)`。根因是用户并行会话未跟踪目录 `src/rhi_vulkan/`（git `??`）只注册骨架、该符号**全仓只有声明（include/rhi/vulkan/vk_backend.h:88）没有定义**，而 `include/rhi/force_register_all.h:76` 在 `MYLIB_RHI_HAS_VULKAN` 下无条件引用 `vulkan::register_backend()`（`build/CMakeCache.txt` 的 `MYLIB_RHI_WITH_VULKAN=ON` 非本轮所改）⇒ 任何链接 rhi/CV/ai_network 的 target 都失败；**未改动的 `test_postprocess_decode` 目标报同一错误**可复现对照。按纪律未改 rhi/**、未改 build 缓存/构建目录、未加桩定义、未换命令。**20:00 并行会话补齐该定义后，本轮按同一条定向构建命令重跑即全部链接成功**；随后取证：decode **10/10**、safety **10/10**、veto **13/13**、temporal **14/14**（四个 exe 各跑 2 次、stdout SHA256 逐字节一致、退出码 0），`ctest -R test_postprocess` **4/4 passed**，既有 v3 回归 test_ir_registry / test_plan_repro / test_multitask_head_spec 各 **4/4**，锚点 `SCALE=162 OK=162 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`（`t6_v3_logs/p2_anchors_final.out`）。故障期原文与解除后证据全部落在 `t6_v3_logs/p2_build_status.md` 与 `t6_v3_logs/p2_*.out`。

- [2026-11-15] **T6 通过记录（后处理与状态处理器）**（子代理执行，父会话复核；条目只追加，不改既有行）：
  - **结论链**：第一阶段（核心）实现 → 质量轮 **FAIL**（仅文档锚点）→ 修复轮 → 修复审查轮 **PASS**；第二阶段（时序）实现轮 → 总质量轮 **PASS**（H1–H11 全 PASS）⇒ **T6 判通过**。
  - **关键数字**：4 个 target / **36 例**（decode **10**、safety **10**、veto **13**、temporal **14**）各两次独立运行 stdout **逐字节一致**、exit 0；`ctest -R test_postprocess` **4/4**；既有 v3 回归 test_ir_registry / test_plan_repro / test_multitask_head_spec 各 **4/4**（`plan_hash=dc1972e3b1876bbb` 未变）；手册锚点 **SCALE=162 OK=162 MISMATCH=0 NOTFOUND=0 VERDICT=PASS**；锚点负控（改 §9.6 行号）**MISMATCH=1 / exit 1**。
  - **语义纠正（第一阶段口径作废）**：第一阶段「participated=false / `temporal_frames_seen` 恒 0 / 不施加 floor」已纠正为 Python exempt 口径——单帧/短序列 ⇒ `temporal_frames_seen=1` + `temporal_exemptions=[temporal_single_frame_exempt]` + 不产生 `temporal_unstable` + 第 7 步 `priority = max(p, floor=2)`，**且 floor 对 high_risk 的 0 档生效**（`priority > -1`；作物 -1 / veto -2 不受影响）。
  - **低危与移交给后续任务的项**：
    1. 低危：pipeline.cpp 旧注释「时序未参与 ⇒ temporal_exemptions 恒空 ⇒ 不改变档位」与实现矛盾（代码正确、仅注释陈旧）——**已在本修复轮回填：只改注释、文件保持 200 行不变**。
    2. **T11**：RawPrediction 目前是「4+nc+kpt_channels 行 × anchors」合并口径，接真实后端需补 **det/kpt 双张量 → 合并**适配，并校验行序/通道映射；`Session::stats()` 需消费 temporal 计数（字段合同见 postprocess.md §9.5 / §9.8）；关联容差按**解码后被图像边界裁剪的框短边**计算，接真实后端需复核该口径。
    3. **T12**：5 条 no-token 锚点需人工复核；`check_anchors.ps1` 的 `-Md` / `-Root` 可复用到其余 v3 手册页；T5 六条残留按 §7 T5 修复轮条目继续跟踪。
  - **T6 残余非阻断，不阻塞 T7**；本修复轮复验：定向 rebuild 成功，decode 10/10、safety 10/10、veto 13/13、temporal 14/14，锚点仍 **SCALE=162 MISMATCH=0**（行数未变，数字不变）。

- [2026-11-15] **用户追加：T9 后插入「哲学符合性质量轮」+ rhi 回退策略变更告知**（父会话记录，依据 E:\桌面\v3引擎.txt）：
  - 用户原话要点：「t9后插质量轮，检测v3是否破坏了哲学理念 网络配置决定网络构建，算子各个独立，按照配置顺序组建模型，包括ir逻辑等等」。
  - **位置与性质**：插在 T9 通过之后、T11 之前；**只读**、不改代码；独立于 T9 自身的「算子对拍」质量轮（后者验数值等价，本轮回核设计性质）。检查点用 `task=T9`、`name=philosophy-audit`、`round=质量轮`，不与 T9 的对拍质量轮同文件。
  - **判定口径**：以 v3引擎.txt §六「14 条硬性门槛」逐条为准（唯一真源 / 同源执行 / 位图派生 / 性能不劣化 / ONNX 主路径 / 编译期重活 / 注册表契约 / 分层图 / 多任务一等 / DAG 不上帝 / 显式桥接 / train-infer 变体 / fast path 注册化 / 缓存可复现），并额外核用户点名的四条性质：
    ① **网络配置决定网络构建**——构图不存在按模型名/backbone 的硬编码分支；前端只解析配置与 ONNX 结构，构图由配置/规则驱动（matcher 的 yolov8 家族支持面属 §7 已登记的支持面裁定，不是构图分支，但必须能指认它的边界）。
    ② **算子各个独立**——算子实例状态互不共享、不互引图、不自持路由；融合规则只做等价变换（conv_bn_silu vs conv+bn+silu 位级）；确需共享缓存的算子必须在注册表显式声明 `shared_state=true` 并给并发契约（§9.3）。
    ③ **按配置顺序组建模型**——节点/边由配置声明序确定且可复现；改配置顺序 ⇒ 语义正确、plan_hash 可区分；执行序只来自 ExecPlan。
    ④ **IR 逻辑**——IR 唯一真源；位图/计划/缓存皆为派生视图且删缓存可重建；执行期零配置/ONNX 解析；DAG 只作视图。
  - **交付要求**：逐条给 PASS/FAIL + 证据（file:line、测试名或命令输出），**不允许只写结论**；出现 FAIL 则开修复轮，再派修复审查轮复核。该轮不通过，T9 不得视为可移交收口。
  - **环境变更（用户 2026-11-15 告知）**：rhi 后端回退策略由「dx12 优先」改为 **dx12 → vk → gl**。预期对 V3 无影响（V3 只走 CPU 数值内核，不做 rhi context 创建）；T11/T12 若涉 rhi context 或 GPU 后端选择需按新顺序复核，CPU 位级对拍口径不受影响。另注：`src/rhi_vulkan/`、`include/rhi/vulkan/` 是用户并行在写目录，构建可能瞬时失败（本轮 T6 已遇 `create_vk_context_instance` 缺定义导致全仓不可链接，用户修好后恢复）。

- [2026-11-15] **T7 实现轮登记与决策**（子代理执行，父会话复核；条目只追加，不改既有行）：
  - **落地范围**：新增 `include|src/AI/neural_network/v3/loss/{loss.h,loss.cpp}`（多输出损失编排）与 `include|src/AI/neural_network/v3/train/{train_plan.h,train_plan.cpp,train_runner.h,train_runner.cpp}`（train 变体派生 pass + plan 驱动训练执行）；新增 `tests/ai/neural_network/v3/test_train_plan.cpp`（5 例，一门一文件）；新增 `docs/开发手册/ai/neural_network/v3/train.md`。库目标 `mylib_ai_neural_network_v3_train`（src/AI/neural_network/CMakeLists.txt:259，末尾纯追加）、用例目标 `test_train_plan`（tests/ai/neural_network/CMakeLists.txt:2645，配方照抄 v3 块）。**未改**任何既有 v3/compile 源文件：`compile_train` 只是新增 pass 模块，infer 计划的编译与 hash 行为一字未动。
  - **train 变体派生方式（C11）**：`compile_train`（src/AI/neural_network/v3/train/train_plan.cpp:64）先以 `CompileOptions{variant=infer}` 编出推理计划，前向节点/端口/参数/权重重排逐字复用；随后 ①按 IR task 的 head spec 派生每任务损失节点并追加（`loss/<task>` + 标量 loss value）②由 plan 依赖图求损失输入的上游闭包、按前向节点序逆序生成 `backward_order`（**不是手写逆序循环**）③为贡献子图每个 value 追加 `grad/<value>` 内存槽（字节数来自 value 形状，进 plan.memory 并重算 arena/峰值上界）④绑定优化器/调度器参数（`TrainBinding`，含 `stateful` 标记）。实测 `infer_hash=086f8106fbc8758e` / `train_hash=910f0b95040c752a`（可区分，且有独立用例断言）。
  - **IR 无模式字段（C11 断言，不靠人工检查）**：用例对 `dump_json(ir)`（2639 字节）全文断言 `"mode"` / `"fusion"` / `"operator_fusion"` / `"variant"` / `"train"` / `"infer"` 均无命中；变体只出现在 plan 侧（infer 计划 `"variant":"infer"`、train 计划 `"variant":"train"`）。
  - **多输出 loss 编排**：det → `cls`（BCE-with-logits，全 anchor）/`dfl`（每边 reg_max 箱 softmax 软标签 CE）/`box`（DFL 期望值上的平滑 L1，beta=1）；kpt → 类条件 gather 的 `pose` 项 + `vis` 存在性项；`total=Σ wᵢ·partᵢ`，同时输出 `dPerOutput`（输出 value 名 → 与预测等长的梯度）分路回写。权重缺省 = Python 侧 ultralytics 口径 `cls 0.5 / box 7.5 / dfl 1.5 / pose 12.0 / vis 1.0`，全部走配置 params（`loss_*` 键 + 任务级覆盖），**loss 代码里无类别索引/草种数常量**；实测只改配置 `loss_box=3.0` ⇒ 加权分项按 3.0 生效且 `plan_hash` 变化（`910f0b95040c752a → 372145a650365ae8`，表驱动零代码）。
  - **类条件 mask（P3，数值断言）**：nc=4 真 schema（0 asparagus 作物 / 1,2,3 grass_a/b/c 各 1 槽、KPT_SHAPE=(3,3)、vis∈{0,1}）下断言：本类 slot 非零（实测 7 个非零通道）、**非本类 slot 全 0**、作物类实例（has=1）**27 通道全 0**、无关键点标注实例（grass_b，has=0）**27 通道全 0**；`vis=0` 的点其 (x,y) 梯度为 0 而 vis_logit 梯度非 0。mask 形状 `{nc,3*maxK}=[4,9]` 与 T5 `HeadLayout::loss_mask_shape` 同形同值（用例直接比对派生结果）。
  - **plan 驱动反向 + 双驱动梯度位级一致（P5）**：`TrainRunner::step`（src/AI/neural_network/v3/train/train_runner.cpp:258）严格按 `plan.backward_order` 逐节点调 `backward/backward_multi`，梯度按端口序累积；前向有两种驱动——`sequential`（单线程，与 `run::Interpreter` 同语义）与 `parallel`（依赖就绪集 + 整节点 forward 派发，不切分块）。实测 `forward bit-diff=0 / param_grad bit-diff=0 / value_grad bit-diff=0`（6 个参数张量、memcmp 逐字节，差异计数 0）。
  - **CPU 合成小样本收敛（P4）**：`x{4,4}→dense(4→8)→silu→{dense(8→68)=det, dense(8→27)=kpt}`，A=4 anchors、3 正样本；SGD/lr=0.01/momentum=0/全批；300 步 loss `204.944 → 17.3397(@149) → 14.9515(@299)`，**逐步非增（容差 0）**；同 IR 同配置重跑 loss 序列**逐位相同**（差异 0）；检查点（12 步存 → 新计划回载 → 再 288 步）loss 序列与不间断 300 步**逐位相同**（差异 0）；训练后权重搬回推理计划，解释器输出最大绝对差 **0.491579**（≠0，链路闭环）。
  - **零回归**：同轮重链并运行既有 v3 用例——`test_plan_repro` 4/4、`test_compile_passes` 11/11、`test_ir_hash` 6/6、`test_ir_model` 5/5、`test_ir_registry` 4/4、`test_ir_validate` 8/8、`test_multitask_head_spec` 4/4、`test_postprocess_decode` 10/10、`test_postprocess_safety` 10/10、`test_postprocess_veto` 13/13、`test_postprocess_temporal` 14/14，全部 exit 0（共 89 例）；新增 `test_train_plan` 5/5。
  - **手册与锚点（C15）**：`train.md` 新建（train/infer 变体、损失编排、mask 语义、plan 驱动反向、CPU 收敛口径含「只验链路与可复现，不宣称精度」、检查点、错误码表、范围边界）；`check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\train.md` 实测 **SCALE=15 OK=15 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS**。
  - **★ 与方案字面的偏差/口径（如实记录，不写成已达成）**：
    1. **box 项不是 CIoU**：Python 量产口径是 CIoU，本轮 CPU 合成链路用「DFL 期望值上的平滑 L1」作可微分替代（链路可收敛可复现）；CIoU 属精度调优（方案 §3 不宣称精度），T7 未做，train.md §3.1 显式标注为已知差异。
    2. **「执行器训练」的含义**：`v3::run::Session` 对 train 变体**有意拒绝**（executor 的 `V3R1006`），故本轮的「执行器口径训练」= 执行器派发语义的**整节点并行前向** + 同一份 plan 反向驱动；executor 前向与顺序前向的位级一致由 T4 门取证，本用例在同一计划上直接断言两条训练路径梯度逐字节一致。未把训练塞进 `run::Session`，也未改 executor 一行。
    3. **合成图的分支节点是 dense 替身**（真实 detect_head/conv2d 分支几何属 T5 面），故用例显式 `run_ir_validation=false`，并在用例内**断言校验开启时该 IR 被拒绝**（`bad_head_spec`）——没有绕过生产校验，也没有为凑绿删断言。
    4. **检查点只覆盖无状态 SGD**：`TrainBinding.stateful=(optimizer!="sgd"||momentum!=0)`；有状态优化器（动量/Adam 矩）不在检查点内，`load_checkpoint` 对其返回 `V3TR1008` 而非假装精确续训。
    5. **target spec 是本实现的最小集**，以用户 Python 侧交付格式为准（T8 对齐），不宣称已冻结。
  - **环境（如实记录）**：本轮多次遇 `LNK1104/LNK1181`（无法打开 `mylib_config.lib` / `mylib_network.lib` / `mylib_runtime_device.lib` / `mylib_rhi_vulkan.lib`），均为**用户并行会话重建同一 build 目录**所致；按纪律原命令重试 2–3 次后全部链接成功（未换构建目录、未改缓存、未加桩）。收工时 `git status --porcelain` **83 行**（开工 80 行）；我方改动仅为新增 v3/loss、v3/train、test_train_plan、train.md 与两处 CMake **纯追加**（`git diff --numstat` 删除 0 行），`include|src/runtime/**`、`thread_pool.*`、`rhi/**`、`examples/**`、顶层 CMake 与 `v3/run/processors/**` 的修改时间均早于本会话开工（非本轮所改）。

- [2026-11-15] **T7 修复轮**（子代理执行；只修质量轮所指 M1/L3–L8，不做顺手优化、不扩功能；**未碰 H6①、未改 executor/Interpreter/Session**，H6① 仍待父会话裁定）：
  - **M1（中危，梯度缓冲真来自内存计划）**：`TrainRunner` 构造期按 `plan.grad_buffers` 查 `plan.memory.slots`（槽号 + `size_bytes` 必须一致，否则 `V3TR1006`），静态轴槽分配进单块 arena（`offset` 即该槽在 arena 内的位置），动态轴槽首次写入按需分配；`step` 删除局部 `vgrad`，值梯度（含 `dPerOutput` 分路与反向端口累积）一律写回计划梯度槽。`include/AI/neural_network/v3/train/train_runner.h:14` 注释与实现对齐，并注明「`grad/<value>` 槽承载值梯度；参数梯度由 `Parameter::grad` 承载，不进 plan」。执行期断言（`test_train_plan` 的 `loss_orchestration_and_mask_shape` M1 段）：槽号/字节以 `plan.memory` 为权威、缓冲指针落在 arena 槽区间内（`p>=base`、`p+count<=base+size`、`p-base==offset`）、arena 总字节 == 内存计划静态 grad 槽字节和、反向执行后槽内容 == 对外记录值梯度（逐字节）。实测 `grad/v_det slot=6 bytes=1088 arena_bytes=1840`（5 个 grad 槽：1088+432+128+128+64）。位级不回归：`forward/param_grad/value_grad bit-diff=0`（6 参数张量）、`loss[0]=204.944 / loss[149]=17.3397 / loss[299]=14.9515` 与修复前**同值**；新旧 stdout 仅多 1 行 `[grad]` 证据行 + L4 措辞行（`qa2_old_vs_new_stdout.diff`），其余逐字节一致；两次独立运行 stdout SHA256 均 `CFD2DAA757772632867196238991897855FA70697B44E3AFFAAB4F5729E3763D`。实现只改梯度缓冲来源（同一累加次序、同类型 float），两独立计划的 arena 地址不同仍逐位一致 ⇒ 判地址无关的同一字节结果；旧二进制不输出位模式，故未做「旧 exe 逐位 dump」对拍（工具能力边界，如实记录）。
  - **L3（det 68 口径 + T11 移交项）**：`train.md` §3.2 补注「det 输出 68 = `cls_channels(4)` + `reg_channels(64)`（`detect_head` raw cls_first），与 `HeadLayout::det_channels(=4+nc=8)` 不是同一口径」，并登记「loss 未读取 `block_order`」为 **T11 接真实 `detect_head` 时必须复核 `block_order` 并补「raw det 宽度 vs HeadLayout」对照断言** 的移交项（§8 表后同步登记）。
  - **L4（288 步 + 回载权重口径）**：测试注释「再跑 28 步」→「288 步」；核对代码后确认回载链是 `12 步存 → 新计划回载 → 再跑 288 步（合计 300 步）`，loss 序列与不间断 300 步逐位相同 ⇒ `trnC` 是 **300 步权重**（不是 12 步）；`train.md` §6 与测试注释均改为「300 步权重」并写明依据（质量轮「12 步权重」表述已更正）。
  - **L5（单调断言与手册一致）**：断言改为**严格非增**（`l1[i] > l1[i-1]` 即失败，容差 0，不设 1e-12 噪声容差），300 步实测仍通过；手册 §6 同步为「严格非增，容差 0」。
  - **L6（错误码 file:line）**：`train.md` §8 表为 11 个错误码补 file:line（`V3TR1001` src/AI/neural_network/v3/train/train_plan.cpp:175、`1002`:100、`1003`:95、`1004`:110、`1005`:232；`V3TR1006` src/AI/neural_network/v3/train/train_runner.cpp:63、`1007`:196、`1008`:523、`1009`:175；`V3L2001` src/AI/neural_network/v3/loss/loss.cpp:168、`V3L2002`:174）。**注意**：M1 改了 `train_runner.cpp` 行号，故 1006/1007/1008/1009 以修复后实际行号为准（63/196/523/175，均已 read 核对）；`train.md` 其余被 M1 位移的锚点（tests/ai/neural_network/v3/test_train_plan.cpp:319/429/581/637/713、src/AI/neural_network/v3/train/train_runner.cpp:318/498）一并回核。锚点脚本实测 **SCALE=26 OK=26 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS**（原 15 + 新增 11）。
  - **L7（IR dump 取证）**：用例新增 env 开关 `T7_IR_DUMP=<路径>`，常规运行不写文件、stdout 不变；实跑落盘 `t7_v3_logs/t7_synth_ir.json`（**2639 字节**，SHA256 `695BA82436B4E0F4F3291C1A43360295796ADD06B915B7B85D09FD393A2C12CE`），六个禁键 `"mode"/"fusion"/"operator_fusion"/"variant"/"train"/"infer"` 全文 0 命中，供质量轮独立 grep 复现。
  - **L8（只登记）**：`check_anchors.ps1` 仍是单页脚本；T12 需逐页跑并把各页 SCALE 合计（本页现为 26）。
  - **复验数字**：定向重建 `mylib_ai_neural_network_v3_train` + `test_train_plan` 成功（一次 C2664 为 aligned_allocator 类型不匹配，已改泛型 lambda 后通过）；`test_train_plan` 5/5、exit 0、两次 stdout SHA256 一致（`CFD2DAA7…`）；11 个既有 v3 target 回归 **89/89 全绿**（plan_repro 4、compile_passes 11、ir_hash 6、ir_model 5、ir_registry 4、ir_validate 8、multitask_head_spec 4、postprocess_decode 10、safety 10、veto 13、temporal 14）；锚点 26/26 PASS；`git status --porcelain` 收工 83 行（开工 83 行，改动均在未跟踪的新文件内，未增删跟踪文件）。
  - **H6① 状态**：本轮**未触碰**「执行器训练」口径、未扩展 executor/Interpreter、未改 Session 的 `V3R1006`、未改测试两臂命名；等待父会话/用户裁定。
- [2026-11-15] **T7 移交项（T11 必须复核）**：train 侧 loss 目前按 `cls_first` 固定切片（68 = 4+64），**未读取 `detect_head.block_order`**；T11 接真实 `detect_head` / conv2d 分支时必须核对 raw 输出顺序 ↔ loss 切片，并补「raw 68 vs `HeadLayout.det_channels(4+nc)`」的对照断言（`train.md` §3.2/§8 已写）。T12 需逐页跑锚点脚本并汇总 SCALE（本页 26）。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）

---
- [s-e0eefbabe6] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-e0eefbabe6（本次 5 个文件，载体共 5 个）
- [s-333c558bda] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-e0eefbabe6（本次 11 个文件，载体共 16 个）
- [s-31a93ae647] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-e0eefbabe6（本次 16 个文件，载体共 32 个）
- [s-02543bdbd2] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-e0eefbabe6（本次 7 个文件，载体共 39 个）
- [s-02543bdbd2] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-e0eefbabe6（本次 10 个文件，载体共 42 个）
- [s-55ce5208b4] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-e0eefbabe6（本次 6 个文件，载体共 48 个）

## 9. 追加条款（2026-11-13 用户追加：原生算子间/内并发）

> 用户原话：「v2 做的并不完美的一步——算子间/内并行。现有的线程池为库统一，所以 ai 不得魔改它，只是做了上层的薄封装。v3 必做的，就是原生支持算子间/内并发。算子间提交任务后，直接回退，防止站着位置；算子提交的任务拆分后提交线程池（这一步是算子内并行）；然后算子间获取任务结果，推进下一步。」
> 本节对 §1 硬约束、§2 基线、§3 明确不做、§4 决策、§6 T4 质量门做增补，冲突时以本节为准，其余条款不变。

### 9.1 追加硬约束 C18（原生算子间/内并发）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C18 线程池只读 + 提交即回退** | 库统一线程池是库级公共资源，AI 侧不得魔改（`thread_pool.*` 语义、`max_threads`、affinity 槽位、溢出 FIFO、`submit_lightweight`、init 次数全不动）；V3 只做「上层原生并发编排」。执行模型：节点＝可调度单元，块＝池任务；算子间提交任务后**立即回退**，不阻塞、不自旋、不占线程等自己的子任务；算子内把块拆分后提交同一池；节点完成由块完成计数驱动，靠依赖计数推进下一步（算子间取结果→推进） | `thread_pool.*` git diff 为空；执行期计数 `inline_waits`（在池任务内等待子任务）恒为 0；不出现「1 个线程持锁等 K 个块」形态（调试计数器断言）；64 节点 × 3 帧压力用例无饥饿、位级一致 |

### 9.2 追加基线行

| 指标 | 现状 | 目标 |
|------|------|------|
| 执行模型（算子间/内并发） | V2 是薄封装：帧内 inter-op 投全局池 + 驱动线程内联，算子内由 `intraop_scheduler/parallel/continuation` 三件套决定，存在「占线程等待」与 6 处互不共享判据；池为库统一、AI 不得改（`thread_pool.cpp:139-241,632`；`intraop_scheduler.cpp:639`） | V3 原生：就绪队列 + 块完成计数 + 依赖递减；提交即回退（`inline_waits==0`）；每节点宽度/块数来自 ExecPlan 位图，运行期零启发式；节点完成回调只「递减消费者依赖 + 推入就绪队列 + 让出线程」，不递归执行下游（避免栈深与占位） |

### 9.3 追加决策

- 执行器 = 就绪队列 + 原子块完成计数 + 依赖递减；节点完成回调只做三件事（递减消费者依赖、把新就绪节点推入队列、让出当前线程），不在回调里递归执行下游节点。
- 内联执行只允许一种形态：由就绪队列驱动者在「无空闲 worker 且已持有调度权」时执行一个块，且该块不得等待任何外部任务。（按 §7 2026-11-15 裁定：intraop 引用与驱动线程内联复合节点放行；`inline_waits == 0` 仍为硬门）
- 算子实例状态口径：v3 由内存计划为每帧/每节点分配 scratch，**默认不靠「每算子一把 mutex」**；个别必须共享缓存的算子由注册表显式声明 `shared_state=true` 并给出并发契约。这是对 V2「每算子 mutex 守卫 + 帧隔离 router」做法的纠偏，不继承其守卫模型。
- 块粒度来自编译期位图（C10），执行期不得再算宽度；`inline_waits` 作为交付可证观测字段进 `Session::stats()`（并入 C16）。

### 9.4 T4 追加质量门（覆盖 §6 T4 的对应条目，其余不变）

- [ ] `inline_waits == 0`（全程计数，非抽样）
- [ ] `thread_pool.*` 零 diff（git diff 空）
- [ ] 64 节点 × 3 帧压力：无饥饿（完成时间 ≈ ceil(总块数 / 池线程数) × 块耗时，允许 ±20%）、结果位级一致
- [ ] 「1 线程等 K 块」形态不存在（调试计数器断言），且有反例用例证明检测有效
- [ ] `Session::stats()` 输出 `blocks_dispatched / blocks_completed / inline_waits`

### 9.5 追加非目标

- 不修改 `thread_pool.*` 任何语义（含 `max_threads`、affinity、溢出 FIFO、`submit_lightweight`、init 次数）
- 不常驻自建调度线程（就绪队列驱动者按需运行，不新增常驻线程）

- [2026-11-15] **T7 通过记录（训练计划 + 多输出 loss 编排）**（子代理执行，父会话复核）：结论链=实现轮→质量轮 FAIL（2 中危：H6①「执行器训练」字面未达成、D2 梯度缓冲未从内存计划消费）→用户裁定改写门槛（T4 先例）→修复轮→修复审查轮 PASS ⇒ T7 判通过。门槛改写：原「解释器训练与执行器训练各跑一遍」改为「同一 train plan 反向驱动唯一 + 两种前向驱动 sequential（Interpreter 同语义）/parallel（执行器派发语义）梯度逐字节一致」；原字面表述作废；Session 内训练不属 T7，登记后续任务；落点 train.md §5.2。关键数字：infer_hash=086f8106fbc8758e / train_hash=910f0b95040c752a；IR 2639 字节六禁键 0 命中；forward/param_grad/value_grad bit-diff=0（6 参数张量）；loss 204.944→17.3397@149→14.9515@299 严格非增；两次运行 stdout 字节一致；复现/续训差异 0；grad v_det slot=6/1088 bytes/arena=1840；既有 v3 回归 89/89（plan_hash=dc1972e3b1876bbb 未变）；锚点 train.md SCALE=26 MISMATCH=0。残余（低危不阻断）：①测试「槽内容==value_grads」是同一槽回读自比较；②V3TR1006 复用三义、V3TR1007 新增两义，手册 §8 未说明；③绝对旧新 300 步逐位对拍未做（工具边界）；④det 68=cls+reg（cls_first）≠ HeadLayout.det_channels、loss 未读 block_order ⇒ T11 复核项。

- [2026-11-15] **T8 实现轮（数据层，只做数据层不做指标层）**（子代理执行，父会话复核；条目只追加，不改既有行）：
  - **变更文件**（只新增 + 两处文件末尾纯追加）：新增 `include|src/AI/neural_network/v3/data/{schema,dataset,geometry,synthetic}.{h,cpp}`（8 个文件）、`tests/ai/neural_network/v3/test_data_parse.cpp`（7 例）、`tests/ai/neural_network/v3/test_data_geometry.cpp`（5 例）、`docs/开发手册/ai/neural_network/v3/data.md`；新静态库 `ai_neural_network_v3_data`（src/AI/neural_network/CMakeLists.txt:284 末尾纯追加，DEPENDS ai_neural_network_v3 + nlohmann_json PUBLIC）；测试目标 test_data_parse / test_data_geometry（tests/ai/neural_network/CMakeLists.txt:2668 / :2688 末尾纯追加，配方照抄既有 v3 块：DEPENDS + WHOLE_ARCHIVE opengl + WIN32 dx12 + if(TARGET mylib_rhi_vulkan) 补链 + add_test + TIMEOUT；test_data_parse 额外链 ai_neural_network_v3_train 以复用 T7 LossSpec 做 mask 等价性断言）。
  - **schema 对齐点**（真源 src/keypoint_schema.py + 数据集格式要求.md）：**14 字段/行**（`5 + NUM_KEYPOINTS*KEYPOINT_DIM`）、**nc=4**（0 asparagus 作物 slot=-1 / 1/2/3 grass_a/b/c 各独占 slot 0/1/2）、**KPT_SHAPE=(3,3)**、**vis 只用 0/1**、坐标归一化 `[0,1]`、vis=0 坐标必须字面量 0；类别表/槽位/KPT_SHAPE 全部来自 JSON 或 T5 HeadSpec（KptSchemaConfig），代码无类别索引/草种数常量 —— 用 nc=3 / kpt_shape=[2,3] / 槽位 [-1,0,1] 的配置实测可解析（改表零代码）。
  - **变换可逆口径**（geometry）：letterbox 返回 ratio/pad/forward/inverse（1280×720→640×640：ratio=0.5、new=640×360、pad=(0,140)）；翻转像素域 `x'=(W-1)-x` 且**槽位索引不变**（真源 FLIP_IDX=(0,1,2) 恒等，不交换 slot）；框四角与关键点走同一 `map_point` 函数族。实测：像素域 letterbox 正逆 max|err| ratio=0.5 **0（位级）**、ratio=0.64 **1.14e-13**（≤1e-9，乘除各一次 ≤1ulp）；归一化域样本往返 kpt err **0** / box **2.78e-17**（≤1e-12，含除 W 两次 double 舍入，无法位级相等，理由已注明）；翻转两次像素域整数坐标 **4/4 位级相等**、样本级 kpt 0 / box 8.33e-17 且 vis/槽位不变。vis=0 槽位按 schema 保持 (0,0) 不参与映射（正逆对称）。
  - **mask 与 T7 一致性**：数据层 mask 形状 `[nc, keypoint_dim*num_keypoints]=[4,9]`，语义=作物类整行 0 / 非本类 slot 0 / 本类 slot 三元组 1 / 实例本类 slot vis=0 ⇒ 整行 0（`instance_kpt_mask`）。与 T7 `LossSpec::kpt_class_mask()` **逐元素差异=0**（同一通道表 nc=4、max_k=3、offset={-1,0,3,6}、channels={0,3,3,3} 派生，class-relative 口径；`kpt_mask_shape()` 同 [4,9]）。**发现并钉住的口径差异（T11 复核项）**：T5 `HeadLayout::loss_mask_shape` 宽度=3*max_species_keypoints ⇒ 真 schema（每草种 1 点）给 **[4,3]**，T7 夹具口径（每草种 K=3）给 **[4,9]**；数据层按 KPT_SHAPE 槽位数取 [4,9]，通道表（kpt_channels=9 / class_kpt_offset / class_kpt_channels）与 T5 逐项相等。⇒ 训练适配器必须把「本类 slot 三元组压缩到 j=0」T7 loss 才消费到同一组点（否则 grass_b/c 读到 target 第 0 点=0）；本轮未改 T7 语义，登记 T9/T11。
  - **合成生成器确定性**（synthetic）：参数 num_samples / min,max_instances / occlusion_ratio / overlap_ratio / seed；随机数用 splitmix64 纯整数位运算（不用 std::uniform_*），坐标量化 1e-6 微像素、落盘 6 位小数；同种子两次 `to_ndjson` **字节相同**（1448 bytes / 6 样本 / 8 实例），不同种子不同字节；`write_noise_dataset` 落 `<dir>/noise.ndjson + metadata.json`（schema_version=V3D1 / seed / 参数 / 类别表 / 槽位表 / mask 形状），两处写盘字节相同；写盘→`parse_ndjson_file` 读回**诊断 0、逐样本网格相等（误差 0）**。遮挡语义=真源 §5.3「整株不标」（occlusion=1.0 实测 5 实例全为作物、有点=0）；重叠语义=相邻框重叠（overlap=1.0 实测 12/12）。
  - **错误码清单（V3D3xxx）**：V3D3001 行字段数不符 / V3D3002 class_id 越界 / V3D3003 跨种串通道（本类 slot 漏点、其余 slot 非 0、COCO category 未映射）/ V3D3004 vis 非 0/1 / V3D3005 作物类带关键点（红线）/ V3D3006 关键点数≠KPT_SHAPE / V3D3007 框非法 / V3D3008 坐标越界或 vis=0 坐标未写 0 / V3D3009 配置非法（含与 HeadLayout 不一致）/ V3D3010 JSON/IO 解析失败 / V3D3011 slot 被多类占用（配置级）/ V3D3012 几何参数非法。每条诊断带 行号 + 实例索引 + 类别。
  - **验证命令与数字**：`cmake --build build --config Release --target test_data_parse test_data_geometry` 通过（LTCG 链接成功）；test_data_parse **7/7 PASSED**、test_data_geometry **5/5 PASSED**（各跑一次 exit 0，日志 t8_v3_logs/test_data_parse.out / test_data_geometry.out；两用例各再跑一次，stdout SHA256 逐字节一致：parse 44426C1F…F17FC177 / geo E0571BB2…2F99CE626）；`ctest --test-dir build -C Release -R "test_data_|test_train_plan|test_multitask_head_spec"` ⇒ **4/4 passed**（含 T7 train_plan 与 T5 multitask 回归）；既有 v3 回归子集（ir_model / ir_hash / ir_validate / ir_registry / compile_passes / plan_repro / interpreter_vs_v1 / frontend_json / multitask_head_spec）⇒ **9/9 passed**（t8_v3_logs/ctest_v3_regression.txt）；锚点 `check_anchors.ps1 -Md docs\开发手册\ai\neural_network\v3\data.md` ⇒ **SCALE=30 OK=30 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS**；git status 行数 **83→84**（唯一新增顶层条目 `?? t8_v3_logs/`，其余新增文件均在既有未跟踪的 v3 目录内；两处 CMake 仅末尾纯追加）。
  - **未实现项（如实记录）**：①指标层 mAP / OKS / PCK / 混淆矩阵 / 时序稳定率 / 漏打率 / 否决率 —— 属 T8 后半，未实现、无任何精度数字；②真实 Python 数据联调**已做**（只读取证探针 t8_v3_logs/qa_t8_real_data_probe.cpp，独立小工程 t8_v3_logs/probe 不注册进 ctest、不改仓库 CMake）：Python 工程 data/labels 的 **360 个真实 txt 全部解析、bad=0、诊断 0**，904 实例，class 0/1/2/3 = 222/222/239/221，slot0/1/2 非零 vis = 222/239/221 与 owner 类别实例数逐一相等（跨种串通道 0），全零实例 222 == 作物实例 222，VERDICT=PASS（t8_v3_logs/qa_real_probe.out）；残余=未与 Python `verify_dataset_format.py` 的诊断文本逐条对拍，NDJSON 格式由本层自定（Python 工程无 ndjson_converter 实现可照抄）；③T5/T7 mask 宽度口径差异未在 T5/T7 侧修复（T7 语义冻结）⇒ T9 适配器 + T11 复核；④违规实例仍保留在内存样本（诊断标记拒收，不静默丢弃），三格式口径一致但未与 Python 校验器的「逐行报错后是否继续」口径对拍。
  - **范围边界**：未改 runtime/**、thread_pool.*、v1/v2 生产路径、rhi/**、examples/**、顶层 CMake、cmake/**、v3/run/processors/**、v3/train/**、v3/loss/**；未碰 `_ros_cmake_probe/`、`src/rhi_vulkan/`、`include/rhi/vulkan/`、`tests/rhi/*`、`t6_v3_logs/`、`t7_v3_logs/`（只写 t8_v3_logs/）；未做 git 回滚类操作。

- [2026-11-15] **T8 数据层通过记录**：实现轮 → 质量轮 **PASS**。数字：`test_data_parse` **7/7**、`test_data_geometry` **5/5**（各跑一次 exit 0，日志 `t8_v3_logs/`）；**两次运行 stdout 字节一致**（确定性）；合成生成器同种子 `to_ndjson` **SHA256=07D676052EFB12DA113CE61C334DC82204F687A7E6093D93D37C59C4EFC8BD09**（**1448 B**）；真实数据联调 **360 个 txt / 0 诊断 / 904 实例 / 逐类 222-222-239-221 / 跨种串通道 0**；文档锚点 `check_anchors.ps1` **SCALE=30 OK=30 MISMATCH=0**。**未做项（如实）**：①指标层 mAP / OKS / PCK / 混淆矩阵 / 时序稳定率 / 漏打率 / 否决率 —— 全部未实现、无精度数字；②与 Python `verify_dataset_format.py` 的诊断文本**未做逐条对拍**；③NDJSON 格式为本层自定（非外部标准）。**T9 前置（必须转交；已由 2026-11-15 T9 前置实现轮落地：`target_adapter` + `test_target_adapter` 6/6）**：**mask 宽度碰撞** —— 真 schema `HeadLayout=[4,3]`（nc=4 × 3 关键点）vs 数据层/T7 夹具 `[4,9]`，T9 训练适配器必须把本类 slot 三元组**压缩到 j=0**，否则 `grass_b/grass_c` 的点会被读成第 0 点（静默错位）。低危：补「不同种子 ⇒ 不同字节」的显式断言。
- [2026-11-15] **T11 追加要求（用户裁定）：demo 侧必须支持现有单任务模型** —— 用户原话「虽然 v3 上线后承接一个多任务模型的发布，但 demo 侧测试时必须支持现有的单任务模型（yolov8n-office）」。落地要求：①`examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx`（标准 ONNX 直接 lowering）与 `yolov8n-office-old/{yolov8n-office-old_config.json, .onnx}`（JSON+ONNX，**37 operators / 42 connections / operator_fusion=false**，即 T3/T4 的 37 节点证据基）两条入口都要在 demo V3 分支跑通；②**det-only 后处理口径必须先定**（office 是 80 类 COCO 口径、无关键点、无作物/草种语义 ⇒ T6 的安全区 / overlap_crop / priority 不适用，须给 decode-only 或 `not_applicable` 的显式口径并写进 postprocess.md 与 demo.md，**禁止**把 COCO 类别塞进草种槽位）；③多任务 nc=4 模型仍为发布形态，两条路各自打印 `Session::stats()`，demo 数字只作「本次运行实况」、不参与三臂对拍。
- [2026-11-15] **用户裁定：单 ONNX 为唯一主路径，JSON 仅旧版本兼容**（原话「v3框架要求单onnx为主线，json只限于旧版本兼容」）。落地口径：
  · (a) 发布与演示的默认路径 = 标准化 ONNX 单文件，且必须经库原生编译管线（IR→编译→ExecPlan），**不允许直跑 ONNX**；
  · (b) JSON 前端保留，但**仅用于旧资产兼容**（如 `yolov8n-office-old` 的 JSON+ONNX 组合）；**任何新能力不得只能通过 JSON 表达**，只能靠 JSON 才能启用的能力视为不满足主线要求；
  · (c) **ONNX 标注协议（外部可解析，不要求可执行）**：多任务模型的 `tasks[]` / head spec（nc、物种表、slot 映射、KPT_SHAPE）/ 后处理链声明 / **位图声明（space + version + hash）**，通过 **ONNX 标注协议**（库扩展 metadata + 自定义 domain 的节点/属性）随单 ONNX 文件一起发布。校验口径：外部 `onnx.load` 必须成功、`onnx.checker` 必须 PASS（opset/IR 版本、I-O dims、initializer 完整，文件本身是合法标准 ONNX）；外部解析器必须能读出：图**算子集合**（含库自定义 domain 的算子标识与属性）、以及标注里的 head spec / 物种表 / slot 映射 / KPT_SHAPE / **位图 space+version+hash**；**不要求** onnxruntime 能直接执行（复合节点语义由库自己解释）；已知冲突与收口项：T5 当前对复合算子（c2f/sppf/detect_head）导出走 V3C1030 确定性拒绝，等于「多任务模型无法导出为单 ONNX」⇒ 按本裁定，**T12 必须补「多任务模型 → 单 ONNX + 外部可解析（算子与位图可读）」链路**，否则多任务发布形态不满足单 ONNX 主线；该项登记为 T12 收口前置。
  · (d) T11 的 office 单任务回归应走 ONNX 入口（`yolov8n-office.onnx`），旧 JSON 入口只作为旧版兼容回归，不得作为主路径证据。
- [2026-11-15] **T9 前置 D 结果（conv_bn_silu 三源权重合成，实现轮）**：**已完成** ①三源合成公式实现并进**注册表** `FusionRule::weight_fold`（`registry.h` 契约 `FoldTensor/FoldSourceNode/FoldResult/WeightFoldFn`；唯一实现 `builtin_rules.cpp::fold_cbs_conv_bn_silu`，编译器/前端/执行器零权重算术）：`scale_o = γ_o/sqrt(σ²_o+eps)`（double 逐通道）、`w′_o = w_o·scale_o`、`b′_o = (b_o−μ_o)·scale_o+β_o`，**所有乘加在 double 域完成、只在写回 float 时舍入一次**；同时输出**残差恒等 BN**（γ=1/β=0/μ=0/σ²=1−eps，所选 float 使 FP32 下 `σ²+1e-5f==1.0f` ⇒ `inv_std==1`、`u=z` 位级恒等，隔离 1e-5 缩放污染）。②**载权打通**：`bind_frontend_weights(plan,bundle,reg)` 按 `ExecPlan::fusions`（融合溯源，**不入** canonical_json/plan_hash）取三源权重 → 合成 → 逐槽回填；融合时**不再要求权重包与计划节点数相等**（3 源 → 1 融合节点实测 `nodes_bound=1 folded=1 tensors=4 elems=10 bn_sets=1`，解释器执行成功）；失败给确定性码 `V3W1001`（缺源节点，含完整清单）/`V3W1002`/`V3W1003`/`V3W1005`。③**开关**：`CompileOptions::enable_fusion` **缺省 false**；缺省下既有未融合 plan 形态/hash 不变 —— `test_plan_repro` **4/4 PASSED，`plan_hash=dc1972e3b1876bbb` 与 T2 基线逐字节相同**；两条 T3 融合结构用例（`test_frontend_json::cbs_fold_via_registry`、`test_frontend_onnx_parity::cbs_fold_both_frontends`）改为显式 `enable_fusion=true`，断言（37→23、7 组、同 hash）原样保留。④**用例** `tests/ai/neural_network/v3/test_fusion_weights.cpp`（CMake 末尾纯追加）**7/7 PASSED**：手算对拍（含 eps、γ=1/β=0 退化、多通道不串）、载权打通+可执行、与三连的 memcmp+ULP、默认关闭 hash 不变、良态 ULP 门。⑤文档 `docs/开发手册/ai/neural_network/v3/parity.md`（公式/精度口径/开关/实测差异/默认开启缺口）；`check_anchors.ps1` → **SCALE=162 OK=162 MISMATCH=0 VERDICT=PASS**。
  · **位级还是 ULP（明确）**：**非位级**。同一 CBS 组（216 输出元素）：良态（全正权重/正输入、无抵消）`memcmp=NO`、差异元素 166、**max ULP=7**、max_abs=1.526e-05、max_rel=4.72e-07；抵消配置（u 可近 0，silu 压缩放大）`memcmp=NO`、差异元素 171、**max ULP=246**、max_abs=1.669e-06。原因：未融合对 `z` 逐元素做 BN，融合改的是卷积乘加输入（`w·scale`），舍入点不同；折叠误差绝对量级 ≈1e-6 × `Σ|xw|`。**未调换口径、未挑有利样本**：两个配置与两个门（绝对差 / 良态 ULP）都写进用例并如实打印。
  · **融合 arm 能否默认开启**：**不能**。开启前仍需：①T9 的「位级一致」门不满足（需按 parity.md §5 路径把 BN 内联进 conv 累加顺序，或三连统一走同一融合内核，或由用户裁定把门改成「绝对差/相对差」显式口径）；②ONNX 前端的 `batch_norm` **未把 `epsilon` 属性写进 IR params**（目前恒按缺省 1e-5）；③JSON/checkpoint 的 `compile::bind_weights` 路线尚未接融合溯源；④真实 37 节点 office 网尚**未**用「融合 + 合成权重」端到端跑通（T3 两条用例只验结构折叠）。故 `enable_fusion` 保持缺省 false。
  · 范围边界：未改 runtime/**、thread_pool.*、v1/v2 生产路径、rhi/**、examples/**、顶层 CMake、cmake/**、v3/run/processors/**、v3/train/**、v3/loss/**；未碰 `_ros_cmake_probe/`、`src/rhi_vulkan/`、`include/rhi/vulkan/`、`tests/rhi/*`、既有 `t*_v3_logs/`（日志在 `t9pre_v3_logs/`）。副作用：`registry.h` 新增内容使 `postprocess.md` 的 7 处行号引用后移，已同步更新（锚点校验 PASS）。

- [2026-11-15] **用户裁定：融合等价性改为容差门 + 显式例外（C2 例外项）** —— 事实：FP32 下 conv_bn_silu 与 conv→bn→silu 位级不可达（良态 diff 166/216、max ULP 7、max_abs 1.526e-05；抵消配置 max ULP 246、max_abs 1.669e-06；根因=舍入点不同，折叠把 scale=γ/sqrt(σ²+eps) 折进卷积权重，折叠误差量级≈1e-6×Σ|xw|）。裁定：①§6 T9 该门改写为「融合 vs 三连：max_abs ≤ 2e-5 且良态 max ULP ≤ 8（良态/抵消两类配置都设断言并打印实测），且恒等 BN（γ=1/β=0/μ=0/σ²=1−eps）下融合与三连逐字节相等以证明折叠机制零误差」；②本条作为 **C2（位级口径）的显式例外项**登记，例外范围仅限 conv(+bn)(+silu) 折叠类融合；未融合路径与其他所有对拍仍为位级；③`enable_fusion` 仍缺省 false，默认开启的三项前置（ONNX `BatchNormalization.epsilon` 写入 IR params；`compile::bind_weights` 路线的融合溯源；真实 37 节点 office 网端到端）见 docs/开发手册/ai/neural_network/v3/parity.md。落点：方案 §6 T9 门 + parity.md。

- [2026-11-15] **T9 前置（slot→j=0 压缩）实现轮**：新增 `include|src/AI/neural_network/v3/data/target_adapter.{h,cpp}`（`slot_layout_from_head_spec` / `check_layout_against_head_layout` / `build_class_targets`）——类 c 的本类 slot 区间 `[class_slot_base[c], +K_s)`，全局 slot `base+j` 的三元组写入第 c 行 **j**（单一公式 `j = slot - class_slot_base[c]`，无 K=1/K>1 分支），行宽 = `HeadLayout::loss_mask_shape[1] = 3*maxK`；作物整行 0、非本类 slot 忽略（跨类双防线）、实例 vis=0 整行 0，mask 与 target 同步。**用例** `tests/ai/neural_network/v3/test_target_adapter.cpp`（CMake 末尾纯追加，src 源列表 1 行纯追加）**6/6 PASSED**（exit 0，日志 `t9pre_v3_logs/`）：真 schema 形状 **`[4,3]`**，grass_a/b/c 真值 (0.31,0.32)/(0.51,0.61)/(0.71,0.72) 各自落在本行 **j=0** 三元组、作物行全 0、无标注行全 0；**反证两条**：跨类（grass_b 的点写进 slot0）被忽略——错误读 slot0 会得到 0.90/0.80 与真值不同；不压缩（grass_c slot2 直写 j=2）在行宽 3 下越界取不到点 ⇒ 真值断言必翻红；**等价性**：K_s=3 夹具形状 `[4,9]`，与既有类内点序号口径 **xy 差异 0 / mask 差异 0**，与 T7 `LossSpec::kpt_class_mask` **差异 0**；错误路径（kpts 过短 / class_id 越界）result 失败。**未做项（如实）**：①真实训练接入（数据层→`KptTarget`/`DetTarget` 的 anchor 分配、多实例/类目标行合并）未做；②T9 parity 框架未做；③同图同类多实例语义只定义为「最后一个带标注实例」，未做 anchor 级分配。**未改** T7 loss 语义与 T8 解析语义；`runtime/**`、`thread_pool.*`、v1/v2、`rhi/**`、`examples/**`、顶层 CMake、`cmake/**`、`v3/run/processors/**`、`v3/train/**` 与 `v3/loss/**` 既有行为零改动；日志落 `t9pre_v3_logs/`。

- [2026-11-17] **T9 实现轮 + 质量轮通过记录（算子模块对拍框架）**（实现轮、质量轮各由独立子代理执行，父会话复核；条目只追加，不改既有行）：**结论链 = 实现轮 → 质量轮 PASS（九门全 PASS）**，T9 判通过；唯一与实现者自述的不一致是 inline_intraop 三次测量区间（实现者记 53913~59510，质量轮复跑 59911~61111；该档按定义非确定，已登记 L1），其余数字全部复现。
  - **九门逐门结论（质量轮 A–I，只读复核 + 自行重跑取证）**：
    · 门 1「覆盖」PASS —— 运行时真源 `Registry::operator_keys()`=**13**，用例可构造集合与注册表**双向集合断言**（`missing_builders=0` / `extra_builders=0`，无硬编码跳过；dfl_anchor 走折叠 payload 逐位专用用例）；`rows=14 cases=87 failed=0`。
    · 门 2「位级」PASS —— 13 个 single_op 行**全部 `bit_equal=YES diff=0`**（每行=1 次解释器参照 + 5 档执行配置，含 `i1_no_kernels`），operators 用例断言全为 memcmp、零容差；conv 块内核专项 budget 1/2/3/4/8/13/16/32 **8 档实测 blocks 逐一 == budget**、`plan.schedule[0].blocks` 断言 + dispatched/completed 打印、`diff=0 elems=28224`，`no_kernels` 对照同样 diff=0。
    · 门 3「融合容差（C2 显式例外）」PASS —— 良态 `max_abs=1.52588e-05`（≤2e-5）、`max_ulp=7`（≤8）、diff 166/216；抵消 `max_abs=1.66893e-06`（≤2e-5）、`ULP=246`（只打印不设门）；恒等 BN（σ²=0.99999 使 `float(σ²+1e-5)==1.0f`）折叠 `w′/b′` 与源逐位相等且输出 `memcmp=0`；office **7 组 CBS** 由 `plan.fusions.size()==7` 断言 + 每组 sources 逐一验 conv2d→batch_norm→silu（`chains_ok=YES`）、**37→23**、`conv_bn_silu=7`、`batch_norm=0`；例外仅限 cbs_fusion 行。
    · 门 4「统一报告」PASS —— 报告表列=算子/位级/max_abs/max_ulp/diff/用例数/结论；FAIL 行由 `print_report` 计数，operators main 返回 1、fusion main 在 77 之前返回 1，DEBUG 断言失败本身非 0（只读轮未做负控，已登记未完成项）。
    · 门 5「融合 arm 三项前置」PASS —— ①eps schema=可选 float64 且 `ParamSpec::snapshot_visible=false`（lower.cpp:171-172、registry.h:33-43），快照跳过（registry.cpp:228）；matcher 仅非缺省 eps 写 params，`eps=0.001` IR→ONNX→IR 保留、缺省归一化为无键；②`bind_weights` 融合溯源分支（weight_layout.cpp:167-311）按 `plan.fusions` 取三源→4 参数槽 + 1 组 running，实测 3 源→1 节点 `folded=1 tensors=4 nodes_bound=1`、office `folded=7 fold_sources=21 nodes_bound=23 tensors=240 elems=3162480`，`V3W1001`（含缺源清单）/`V3W1005` 确定性命中；③office 端到端：**融合执行器 vs 融合解释器 `bit_equal=YES diff=0 elems=75600`**，**整网融合 vs 未融合 `memcmp=NO`、diff=60558/75600、max_abs=3.8147e-05、max_ulp=180224 —— 非位级、不宣称位级**，输出行显式标注「整网非单组」且 row verdict=「记录」。
    · 门 6「inline_intraop」PASS（门=缺省 false 且诊断档如实记录，非位级不冒充）—— 缺省 `false`（executor.h:96），false 档 `diff=0`（`nodes_inlined=30`、`inline_waits=0`）；`T9_MEASURE_INLINE_INTRAOP=1` 三次实测 `bit_equal=NO`；operators/core 内核 mtime 未变。
    · 门 7「文档锚点」PASS —— 质量轮自行重跑 `check_anchors.ps1` 四页：**parity 42/42、compile 73/73、frontend_onnx 73/73、executor 40/40，SCALE=42/73/73/40 合计 228，MISMATCH=0 / NOTFOUND=0 / EMPTY=0，四页 VERDICT=PASS**；抽核 compile.cpp:612、tests CMakeLists:2745/:2769 命中。
    · 门 8「回归」PASS —— **既有 v3 回归 12/12 全绿（exit 0）**：ir_model 5、ir_hash 6、ir_validate 8、ir_registry 4、compile_passes 11、**plan_repro 4 且 `plan_hash=dc1972e3b1876bbb`（cross-proc parent/child1/child2 全同，T2 基线未变）**、multitask_head_spec 4、fusion_weights 7、target_adapter 6、frontend_json 3、frontend_onnx_parity 4（roundtrip nodes=37 tensors=354 elems=3173072 memcmp_fail=0）、executor_parity 1（diff=0 elems=979776）；两处既有用例改动核为**契约对齐而非凑绿**——int64 eps 改为断言 `V3C1001/param_type_mismatch` 拒绝（double eps=0 折叠仍由 (d) 覆盖）、`fusion_only_from_registry` 融合臂显式 `enable_fusion=true` 后原断言逐条保留。
    · 门 9「C1–C4 交叉」PASS —— T9 窗口内受保护路径零改动（mtime + `git status --porcelain` 双向，87→87 行）：未碰 `runtime/**`、`thread_pool.*`、v1/v2 生产路径、`rhi/**`、`examples/**`、顶层 CMake、`cmake/**`、`v3/run/processors/**`、`v3/train/**`、`v3/loss/**`；`v3/run/executor.cpp` 仅 include exec_plan/tensor/gemm/conv2d_operator/thread_pool（零 dag_builder/config_parser/intraop_scheduler），run 子树 parse/load 命中仅注释与 T6 既有 postprocess_config（仅测试调用、无生产调用方）；C2 位级口径的**唯一例外**即 2026-11-15 裁定的 conv(+bn)(+silu) 折叠类融合（门 3），未融合路径与其他全部对拍仍为位级。
  - **关键数字汇总**：13 算子 / 87 例 / failed=0；operators 两跑 stdout 逐字节一致 SHA256=`86B66716…C30ED8`、fusion 两跑一致 SHA256=`1E9E3AB1…3BD72B`；conv budget 8 档 diff=0 elems=28224；融合良态 1.52588e-05 / ULP 7、抵消 1.66893e-06 / ULP 246、恒等 BN memcmp=0；office fusions=7 / 37→23 / 融合执行器 vs 解释器 diff=0 elems=75600；整网融合 vs 未融合 diff=60558/75600、max_abs=3.8147e-05、ULP=180224（非位级、不宣称）；bind `folded=7 / sources=21 / nodes_bound=23`；`plan_hash=dc1972e3b1876bbb` 回归；12 回归用例全绿；四页锚点 SCALE=42/73/73/40 合计 228、MISMATCH=0。
  - **改动文件清单**：`src/AI/neural_network/v3/compile/lower.cpp`（batch_norm 可选 float64 eps + snapshot_visible=false）、`src/AI/neural_network/v3/compile/compile.cpp`（v3 侧 activation 键缺省工厂 RELU）、`src/AI/neural_network/v3/compile/weight_layout.h|.cpp`（bind_weights 融合溯源分支 + WeightBindReport.folded_nodes/fold_source_nodes、V3W1001/1002/1003/1005）、`include|src/AI/neural_network/v3/registry/registry.h|.cpp`（ParamSpec::snapshot_visible，快照跳过 false 项）、新增 `tests/ai/neural_network/v3/test_op_parity_common.h`（CompareResult + 统一报告 + ensure_pool）、新增 `test_op_parity_operators.cpp`（覆盖门 + 13 算子执行矩阵 + conv 块数扫描 + inline_intraop 诊断档）、新增 `test_op_parity_fusion.cpp`（融合三档 + ONNX eps roundtrip + office 37 节点端到端 + bind 错误码）、`tests/ai/neural_network/v3/test_compile_passes.cpp`（两处既有用例契约对齐）、`tests/ai/neural_network/CMakeLists.txt`（末尾纯追加两个测试目标，删除 0 行）、四份手册 `docs/开发手册/ai/neural_network/v3/{parity,compile,frontend_onnx,executor}.md`；取证目录 `t9_v3_logs/`（新增，唯一新增顶层条目）。
  - **质量轮登记的问题（不阻断 T9，登记 T12 / 待用户裁定）**：
    · **中危 M1 `activation` 键语义空洞** —— `compile.cpp:612-614` 局部工厂**固定实例化 RELU**，`negative_slope` 不参与数值（activation_operator.cpp:35-37/83-92），注册表 schema 无类型选择 ⇒ v3 IR 无法表达 sigmoid/leaky_relu，对拍用例的 `negative_slope=0.1` 是形式覆盖；修法建议（补 type 参数或显式声明 activation=RELU 别名）交 T12 / philosophy-audit 裁定。
    · **中危 M2 eps 只覆盖独立 batch_norm** —— ONNX `BatchNormalization.epsilon` 仅在独立 bn 节点写进 IR params；c2f/sppf/detect_head 内部 cbs_unit 虽读入 bn_eps（matcher.cpp:229-232），但 emit_c2f（:1524-1530）/emit_sppf（:1635-1641）只回填 γ/β/running，**非缺省 epsilon 被静默按 1e-5 处理**；office-old 资产实测 **BN 节点数=0** 故本轮未暴露；扩复合算子 eps 契约会**动 v1 operator setup，受 C1 约束** ⇒ 登记 T12 待用户裁定。
    · **低危 6 条**：L1 `inline_intraop` 文档区间（53913~59510 / 1.72e-05~4.20e-05 / ULP 100352~196608）与本次复跑（59911~61111 / 3.43e-05~4.58e-05 / ULP 65536~294912）**不符需更新**（parity.md §8、executor.md §3.1，标注运行相关）；L2 fusion 整网 **1e-3 sanity 断言**（test_op_parity_fusion.cpp:763）超出裁定门口径、未单独登记；L3 office 端到端仍走**旧 JSON+checkpoint 入口**（§7 2026-11-15 裁定单 ONNX 为发布/演示主线）⇒ **T11 必须补单 ONNX 主路径证据**；L4 7 组 CBS **未逐组做融合执行器 vs 解释器数值对拍**（只有结构全量断言 + 单组三档 + 23 节点整体一次）；L5 `registry.md` 既有锚点漂移（15 MISMATCH / 5 EMPTY，T9 前置 D 起）留 T12；L6 office 资产被 `.gitignore` 忽略，**缺失时 fusion 返回 77 Skipped**、整网数字不可复现。
  - **残余 / 门禁（保持现状，改动需用户裁定）**：
    · `inline_intraop` **仍非位级且缺省 false**——缺「算子内 conv 行段切分 16 列对齐」条件；诊断档按定义非确定，数字只作量级证据，**不得当门**（否则 flaky）；下一步需用户裁定允许改共享 intraop 切分口径（会动 V1 基线比特、C1 禁止）或改「三连统一走融合内核 / 内联路径复刻整段 gemm 分块」。
    · **融合 arm 仍缺省关闭**：`enable_fusion` 缺省 false；整网 3.8e-05 > 单组 2e-5，若默认开启需**用户裁定整网阈值**（或扩展「按 CBS 组切子图对拍」，框架已具备逐组 `plan.fusions` 溯源可复用）。
    · **`snapshot_visible=false` 是保 `plan_hash` 基线的机制**（先实测到「加 eps 后 plan_hash 由 `dc1972e3b1876bbb` 变 `8ef4cfec78a69c2c`」才引入）：它只把类型收紧为 float64、不改变既有 IR 编译结果（带 eps 计划由 `ir_hash` 区分）；**新增参数若进快照会破坏基线**——未来注册表若要求快照完整覆盖声明式字段，须由父会话/用户裁定是否接受基线更新。
    · 未做项如实：质量轮**未做负控**（不改源码构造失败输入验证「FAIL ⇒ exit≠0」，结论基于 main/print_report/DEBUG 断言的代码路径审查）；回归以既有 exe 直跑退出码取证（未走 ctest 包装，构建由父会话代跑）。

- [2026-11-17] **T9 哲学符合性质量轮（只读）FAIL**（独立子代理只读执行，父会话复核；条目只追加，不改既有行）：依据 §7 2026-11-15 用户追加条目，以 v3引擎.txt §六 **14 条硬性门槛**为唯一真源，逐条核 v3 是否破坏「网络配置决定网络构建 / 算子各个独立 / 按配置顺序组建模型 / IR 逻辑」。**结论 = FAIL（窄口径）：14 条门槛中 12 PASS、2 FAIL。** 本轮零文件改动（未 write/edit/build，仅直跑既有 exe 与 grep/read），git status 开工/收工均 **87 行**。
  - **两条 FAIL**：①**gate 1「唯一真源」FAIL（M2）** —— ONNX 复合算子 c2f/sppf/detect_head 内部的 `BatchNormalization.epsilon` 被 matcher 读入 cbs_unit（matcher.cpp:729-732）却**不进 IR 且无任何拒绝**（`emit_c2f` :1524-1531 / `emit_sppf` :1634-1641 只回填 γ/β/running；仅独立 BN 在 :1770 写 eps），非缺省 eps 被静默按 v1 内部 1e-5 计算（恒等 BN 还会因 γ=√(1+eps)（graph_ir.h:266-270）与内部 1e-5 产生 ~eps/2 二次缩放偏差）⇒ IR 不是该模型语义的完整唯一真源，前端也未按「不支持形态确定性拒绝」处理。②**gate 7「注册表契约」FAIL（M1 + R1）** —— **M1 activation 契约空洞**：注册表 schema 声明 `negative_slope`（lower.cpp:210-211）但 instantiate 固定 `ActivationOperator(RELU)`（compile.cpp:612-614），setup 读后 RELU 不使用（activation_operator.cpp:83-92），IR/配置无法表达 sigmoid/leaky/tanh（parity.md:73 自述「无参数」与 schema 自相矛盾）；**R1 块内核按 op_key 硬编码**：executor.cpp:448 `op_key=="conv2d"` 直接分派，而 executor.h:35 称「块内核表由 T9 扩展」未落地（registry.h:69-73 BlockBitmapRule 无 kernel 入口）。
  - **用户点名四条性质**：①「网络配置决定网络构建」**PASS**（全仓无按模型名/backbone 的构图分支；ONNX 识别由注册表 `OnnxRuleDesc` pattern 驱动，边界确定性拒绝 V3C1021/V3C1022，matcher.cpp:1802 明示支持面）。②「算子各个独立」**PASS**（每节点独立实例 exec_plan.h:131-133；无跨实例共享可变数值状态；融合只经注册表权重合成）——但 **§9.3 `shared_state` 声明机制缺失（R2）**，全仓无该字段（仅 v1 dag_scheduler.h:139 同名异义）；当前无算子实际共享缓存故条件性未触发，机制仍缺位。③「按配置顺序组建」**PASS**（IR 节点按配置声明序建立 lower.cpp:249-269；执行序只来自 plan，interpreter.cpp:41-43 / executor.cpp:438-466）——**口径偏差**：纯节点声明序重排经规范化后 plan_hash 不变（serialize.cpp:326-349、frontend.cpp:95-154、test_ir_hash:117-128 明确断言），与「改序 ⇒ plan_hash 可区分」字面不符；语义序（outputs[] 声明序、端口/边序）仍可区分，属**规范化设计**，建议澄清条款而非改实现（改实现会破 C12 基线与跨进程确定性）。④「IR 逻辑」**FAIL，仅 M2**；其余（DAG 只作视图、执行期零配置/ONNX 解析、位图/计划/缓存皆派生且删缓存可重建）PASS。
  - **性能类门 4/5/13 归 T12 取证、不计本轮 FAIL**（只采信 t4_v3_logs/r2_bench_official1/2.out 与 qa2_bench_official.out；只读窗口未复跑三臂 bench）。
  - **本轮复跑证据数字（摘要）**：删缓存重建 **plan_hash=`dc1972e3b1876bbb`**（test_plan_repro 4/4；cache_key=`cccb11e5fc9bf0c9|536a6c13760b9735|7393acd6a1adf5ff`；ruleset A=536a6c13760b9735 / B=db99405e190fef1f；cross-proc parent/child1/child2 全同）；位图预算 **b3=`29c779969ff5ae16` / b7=`7d67000794d12a52`**（纯整数 derive_bitmap，exec_plan.cpp:136-164）；**executor vs interp `diff=0 elems=925344`**、inline_waits=0；**ONNX/JSON 同 IR `ae23ba85600eea4a`、同 plan `bb0067336ec62d80`**（source_nodes=262 全消费、weights memcmp_fail=0 tensors=354 elems=3173072）；**V1 vs V3 interp 位级 `memcmp_fail=0 elems=1312416`**；其余：op_parity_operators 4/4（rows=14 cases=87 failed=0）、op_parity_fusion 7/7（rows=9 cases=15 failed=0）、ir_hash 6/6、compile_passes 11/11、ir_registry 4/4、ir_model 5/5、ir_validate 8/8、frontend_json 3/3、multitask_head_spec 4/4、train_plan 5/5、frontend_onnx_matcher 6/6、onnx_roundtrip 3/3，全部 exit 0。
  - **登记项（本轮不改代码）**：R3 位图成本模型按 op_key 硬编码（exec_plan.cpp:96-125，新算子只能落 512 缺省成本）；L1（性质③口径偏差）；L2 JSON 前端图输出规则按算子类型硬编码（lower.cpp:366-379）；L3 ONNX 前端固定写 legacy 元数据（matcher.cpp:1984-1999）；L4 多任务单 ONNX 导出走 V3C1030（export_ir.cpp:150 仅 6 算子）属 T12 收口前置；L6 t4_v3_logs 新旧 bench 日志并存（bench_v3_office.out:79/88 为修复前 FAIL），T12 汇总须标注当前口径；L7 T4 余量仅 2.7~3.6%。

- [2026-11-17] **T9 哲学修复轮 + 修复审查轮 PASS（四条门槛载体全关闭）**（修复轮、只读修复审查轮各由独立子代理执行，父会话复核；条目只追加，不改既有行）：**结论链 = 哲学符合性质量轮 FAIL（12 PASS + 2 FAIL）→ 修复轮（M2 / M1 / R1 / R2）→ 修复审查轮 A–H 全 PASS** ⇒ M1/M2/R1/R2 四条载体关闭，14 条门槛可转**全 PASS**（性能与多任务单 ONNX 仍按计划归 T12），可进 T11。
  - **M2（gate 1 唯一真源）**：matcher 新增 `require_composite_bn_eps`（matcher.cpp:2164-2180；|eps−1e-5f|>1e-12f ⇒ **V3C1021**，报文含**复合算子名 + 节点名 + 实测 eps**），三处调用覆盖 **c2f**（入口 cv2 + chain 内全部 CBS，matcher.cpp:1357/1528-1531）/ **sppf**（cv1、cv2，:1632-1634）/ **detect_head**（分支 cbs 循环，:1295-1296）：ε≠1e-5 ⇒ 确定性拒绝，缺省 ε 不误拒；**独立 BN 仍由 IR 的 `batch_norm.eps` 承载**（matcher.cpp:1782 写 params）；仅改 v3 matcher，v1 operators mtime 未变（C1 未破）。
  - **M1（gate 7 注册表契约）**：activation schema 增 `type`（string：**relu / sigmoid / tanh / leaky_relu**；`snapshot_visible=false`，值与 IR params 一起进 ir_hash → plan_hash / cache_key），relu/sigmoid/tanh 复用 v1 `ActivationOperator`，**leaky_relu 由 v3 局部 `V3LeakyRelu` 承载** IR 斜率（compile.cpp:1000-1042；v1 leaky 斜率写死 0.01 且 C1 禁改），**非 leaky 带 slope / 未知 type ⇒ V3C1025**（compile.cpp:1048-1108）；`setup_table` 删除 activation 项；`negative_slope` 仅 leaky 生效，彻底消除「schema 有参数、数值不使用」。
  - **R1（gate 7 块内核硬编码）**：`OperatorDesc.block_kernel_kind` → `PlanNode.block_kernel_kind`（exec_plan.h:48-52，注明同 PlanFusion 先例**不进 canonical_json / plan_hash**）；执行器 `pick_block_kernel`（executor.cpp:1374-1391）**只按 plan 字段选择，已无 `op_key=="conv2d"` 字符串分派**；kind 无实现或实例类型不符 ⇒ **回落整节点前向并计 `stats.block_kernel_fallback_nodes`**；conv2d 数值位级不变。
  - **R2（§9.3 shared_state）**：`OperatorDesc` 增 `shared_state` / `shared_state_contract`（registry.h:100-102，三字段均**不进快照**）；**注册期（registry.cpp:53-56）+ 编译期（compile.cpp:968-980）双校验**「shared_state=true 无契约 ⇒ **V3C1024** 且不落库」；缺省 false 行为零变化。
  - **关键数字**：**21/21 target exit 0**（修复轮全量构建+回归、审查轮独立重跑各一遍；FIX_FAIL_COUNT=0，见 t9_v3_logs/fix_summary.txt）；**plan_hash=`dc1972e3b1876bbb` 逐字节不变**（cache_key=`cccb11e5fc9bf0c9|536a6c13760b9735|7393acd6a1adf5ff`、budget b3=`29c779969ff5ae16` / b7=`7d67000794d12a52`、ruleset A/B 同基线、cross-proc 全同；[repro] block_kernel_kind=conv_1:conv2d,bn_1:-,silu_1:-,conv_2:conv2d,silu_2:-，用例内改字段值后 plan_hash/canonical_json 不变）；**op_parity_operators 5/5**（rows=14 cases=87 failed=0；[activation] 四 type sem=PASS、default_type=relu、relu+slope 与未知 type ⇒ V3C1025）、**op_parity_fusion 7/7**（rows=9 cases=15 failed=0）、**frontend_onnx_failures 5/5**（ε=0.001 ⇒ V3C1021 报文「复合算子 c2f 内部的 BatchNormalization.epsilon=0.001000（节点 conv）」；ε=1e-5 **不误拒**、继续走后续结构校验）、**executor_delivery_stats 3/3**（kind-conv2d-fallback fallback=1 diff=0、kind-unknown fallback=1、kind-none / kind-switch-off fallback=0）、**ir_registry 5/5**（shared_state=true 无契约 V3C1024 拒收且不落库；快照中性 base==with_new=`abd9f4103876f58b`，RuleSetVersion 逐字节同）；其余回归全绿：ir_hash 6/6、ir_model 5/5、ir_validate 8/8、compile_passes 11/11、plan_repro 4/4、interpreter_vs_v1 1/1（memcmp_fail=0 elems=1312416）、frontend_json 3/3、frontend_onnx_parity 4/4、executor_parity 1/1（9 档 diff=0、inline_waits=0）、executor_stress 1/1、multitask_head_spec 4/4、frontend_onnx_matcher 6/6、onnx_roundtrip 3/3、train_plan 5/5、fusion_weights 7/7、target_adapter 6/6。
  - **文档与锚点**：**14 页**（v3 手册实有 14 个 .md；修复轮自述「15 页」为**计数笔误**）全部 `MISMATCH=0 / NOTFOUND=0 / EMPTY=0 / VERDICT=PASS`：compile 73、executor 42、frontend_onnx 74、parity 42、registry 43、exec_plan 32、bitmap 13、memory_plan 17、multitask 54、postprocess 162、frontend_json 24、ir 30、data 30、train 26；旧矛盾表述（parity.md「activation 无参数」、executor 硬编码、「执行器零改动」偏乐观）均已更正。
  - **红线**：修复轮开工/收工 git status 均 **87 行**；修复审查轮开工 87 → 收工 **88 行**，唯一 +1 为**外部并发改动 `include/engine/asset/model/pmx_model.h`**（PMX r2 注释/结构变更，mtime 21:11:33，非本任务、不在 v3 允许范围路径内）⇒ 已隔离出 T9 收口证据；窗口内 v1/v2 operators/core/runtime/thread_pool/rhi/examples/顶层 CMake/cmake **零 mtime 变化**。
  - **登记残余（低危，不阻断；T12 / 后续）**：①块内核**选择**已注册表化但**实现表仍编译期固定**（`pick_block_kernel` 内 `kind=="conv2d"` 是唯一实现分支；executor.md:107 / registry.md:123「只需登记声明 + 提供实现用例」属偏乐观措辞，建议更正或做 kind→实现注册）；②M2 的 **sppf / detect_head 无独立合成用例**（仅 c2f 用例 + 同一 helper 静态核验，建议 T12 补一条）；③M2 报文用 CBS 的 **Conv 节点名**而非 BN 节点名（可定位但不指向 BN 本体，精确化需 cbs_unit 增 bn_node 并再动锚点）；④R2 **编译期闸在实例化之后**（极端旁路下可能先报 V3C1003/V3C1025，同为确定性拒绝、无接受路径；注册期校验为首要闸）；⑤executor_parity **TOTAL elems 波动 898128→952560**（latest 策略丢帧所致，各档 diff 恒 0，非回归、非断言变化）；⑥`type` **不进 RuleSetVersion 但进 ir_hash**（缓存语义已核：值经 ir_hash→cache_key/plan_hash；当前仅键、无落盘缓存，schema 合法值集合变化不会失效，低危）；⑦**T12 仍需**三臂 bench（latency≤1.0、≥2 干净窗口）、多任务单 ONNX 导出/标注协议、registry.md 既有锚点漂移修复。

- [2026-11-17] **T11 demo（V3 无人值守入口）通过记录**（实现轮、只读质量轮各由独立子代理执行，父会话复核；条目只追加，不改既有行）：**结论链 = 实现轮 → 质量轮 PASS（A–G 全 PASS，无 FAIL）** ⇒ T11 判通过，下一任务 T12（收口）。
  - **落地范围**：`examples/yolov8_demo/run_yolov8.cpp` 新增 V3 无人值守分支（`--v3 --entry onnx|json`、`--model/--image/--frames/--threads/--conf/--out/--multitask/--help`；无参数时原交互菜单 V1/V2 不变）；`examples/yolov8_demo/CMakeLists.txt` 末尾纯追加 4 个 v3 库链接（my_lib_ai_neural_network_v3 / _v3_frontend / _v3_executor / _v3_processors）；新建 `docs/开发手册/ai/neural_network/v3/demo.md`；`postprocess.md` 增 §12 det-only 口径（office/COCO 80 类 decode-only：只走第 1 步 NMS+DFL 解码，第 2–7 步 not_applicable、priority=null、绝不调用 `run_postprocess`）；**v3 源码零改动**。
  - **关键数字（实测）**：三条入口各跑 2 遍 **EXIT=0**，剥离线程 id 后 stdout **逐字节一致**；office **ONNX** 与旧 **JSON+ONNX** 均 **plan_hash=`041c8bda42cf7007` / ir_hash=`ae23ba85600eea4a` / rule=680b0be2f26cef6b / bitmap=00d2fec441a14819**（两前端同 IR 的现场证据）；JSON 入口 **37 ops / 42 conn / operator_fusion=false**；`--multitask --frames 2` **plan_hash=`7b77ae38e701bcd3`**、**6 节点 / 2 输出**、候选 **154 条**（targets 117 / crop 37 / veto=class_ambiguous）+ temporal **frames_advanced=2 / tracks_matched=105 / unstable=129**；det-only **候选 0 条 = 空集证据**（`--conf 0.01` 得 **29** 条、`0.0001` 得 **1267** 条，证明解码链路正常）；stats 字段齐全（**node_blocks 求和 80 = blocks_dispatched 80**、多任务 9/帧×2=18、**inline_waits=0**、plan_hash 对照行=是）；中文 `--out` 落盘正确（手工 JSON、priority:null、六步 not_applicable）；锚点 demo.md **24/24**、postprocess.md **168/168** MISMATCH=0。
  - **修复记录**：候选 JSON 落盘先经 nlohmann abort（改为手工 JSON）、UTF-8→宽路径、**argv ACP→UTF-8 归一**（否则中文路径写坏到 `E:\�ĵ�\…`）。
  - **低危（登记 T12，不阻断）**：① demo.md §7.1 的 frame_slots/arena 对照与实现不符；② demo.md 未写清「det-only 空集证据 + 降 conf 可看非空」；③ `--model` 传路径报错误导、`--engine v1|v2` 未进 help；④ temporal 计数落在 demo 适配层而非 `Session::stats` 内置，real 多任务资产/导出布局待 T12；⑤ 外部并行改动 `pmx_model.*`、`tests/engine/test_model_dispatcher.cpp` 在窗口内被改、无 T11 标记，不归本任务。
  - **结论**：T11 通过 ⇒ 下一任务 **T12（收口）**。

- [2026-11-18] **T12 收口前置（多任务单 ONNX + 外部可解析标注协议）实现轮**（子代理执行，父会话复核；条目只追加，不改既有行）：**结论 = 缺口闭合**：多任务模型（c2f/sppf/detect_head）不再被 V3C1030 拒绝，而是以 `com.mylib.v3` 自定义域节点导出（opset import=1，op_type=C2f/Sppf/DetectHead），随文件携带标注协议（tasks/head spec/后处理链/位图声明）；外部 python onnx 1.23.2 `load` + `checker.check` PASS，144 项外部断言全 PASS。
  - **落地范围**：`include|src/AI/neural_network/v3/frontend/onnx/export_ir.{h,cpp}`（复合算子自定义域 + 全权重 initializer `<node>.param|mean|var.<i>` + 形状推导含复合算子 + 标注协议 + 位图声明 + `OnnxExportReport::custom_nodes`）；`tests/ai/neural_network/v3/test_onnx_export_multitask.cpp`（新增，2 例：office 真实资产 / 合成 nc=4 det+kpt）+ `tests/ai/neural_network/CMakeLists.txt` 末尾纯追加 target；`test_onnx_roundtrip.cpp`（原复合算子 V3C1030 负控按契约对齐改为支持面外算子 `nms`；新增 `MYLIB_T12_EXPORT_DIR` 重导本原语导出件）；`test_frontend_onnx_failures.cpp`（补非首输入位用例 + sppf/detect_head 复合 BN eps 用例）；`test_frontend_onnx_matcher.cpp`（detect 多输出用例按真实原因更名）；`t12_v3_logs/external_parse_check.py`（独立外部解析脚本，不注册 ctest、不改仓库 CMake）；手册 `frontend_onnx.md`（§6/§7/§8/§9/§11 重写导出支持面/自定义域/标注键/V3C1030–1033 口径）、`multitask.md`（§8 单 ONNX 发布形态 + §9 用例）、`compile.md`（§5 错误码行）、`parity.md`（导出 eps 锚点）、`frontend_onnx.h`（detect 多输出降级表述）；`t5_v3_logs/evidence_summary.txt:139` 旧 SCALE=492 更正为 T5 修复轮复跑口径 553 并注明 T12 逐页复核。
  - **标注协议（外部固定键）**：`mylib_graph_form` / `mylib_ir_hash`（canonical）/ `mylib_source_ir_hash` / `mylib_rule_set_version` / `mylib_export_schema="2"` / `mylib_annotation_protocol="v3-single-onnx-1"` / `mylib_tasks_json`（tasks 全字段 + head spec 全参数 + nc/物种表/class_species slot 映射/kpt_shape/det_channels/reg_channels/class_kpt_offset/class_kpt_channels/loss_mask_shape/embedding_shape，`params` 原样带出 T5 task_config 字段）/ `mylib_postprocess_chain_json` / `mylib_bitmap_json`（space + spaces + version + hash；version/hash 由调用方从 `ExecPlan::bitmap_version` 传入，本库 version 即 fnv1a64_hex ⇒ 两者同值；未传入时为空串，该键此时仅声明空间）。
  - **关键数字（实测，日志 `t12_v3_logs/`）**：office 37 IR 节点 → **44 ONNX 节点 / 10 自定义域节点 / 356 initializer / 3,173,080 元素**（权重 3,173,072 + 2×Resize scales×4）、输出 dims **`[1,84,8400]`**、canonical `ir_hash=ae23ba85600eea4a`、`plan_hash=bb0067336ec62d80`、bitmap=`00d2fec441a14819`；合成 nc=4 det+kpt → **6 节点 / 1 自定义节点 / 22 initializer / 3,974 元素 / 2 输出**、det `[1,8,12288]`、kpt `[1,18,64,64]`、`class_kpt_offset=[-1,-1,0,9]`、`class_kpt_channels=[0,0,9,9]`、`loss_mask_shape=[4,9]`、`kpt_shape=[3,3]`、两次导出**字节一致**（21,109 B）、`plan_hash=79ab3d56ec8dbd14` / bitmap=`c49bc414796a51d8`（thread_budget=4）；**外部脚本 `CHECKS=144 FAILED=0 VERDICT=PASS`**（`t12_v3_logs/external_parse_check.out`；office+multitask+重导本原语件）；定向 ctest **7/7 passed**；13 个目标 **72 例全绿**、各跑 2 次剥 pid/thread id 后 stdout SHA256 一致；**`test_plan_repro` 4/4 且 `plan_hash=dc1972e3b1876bbb` 逐字节不变**。
  - **T5 六条残留逐条**：①非首输入位拒绝已补用例（`conv_shift` Conv(w,in_a) ⇒ V3C1021「只支持首输入位」，`test_frontend_onnx_failures`）⇒ **闭环**；②detect 多输出代理用例按真实原因更名 `detect_model_with_extra_graph_output_rejected`（真实拒绝=DFL 解码段 Mul 非 SiLU），手册 §6.1/§6.2 降级为「无专门识别路径、无真实 pose 多头资产用例」⇒ **闭环（更名+降级，不改生产语义）**；③t5_v3_logs 陈旧 metadata 证据：已用当前二进制重导 `t12_v3_logs/{office_export,multitask_export,roundtrip_concat,roundtrip_multi}.onnx` 并经外部 checker 与 canonical hash 断言，手册 §11.3 标注 T5 旧件为 schema=1 时代文件 ⇒ **闭环（重导）**；④`evidence_summary.txt:139` SCALE=492 更正 ⇒ **闭环**；⑤杂草多实例同帧实例级断言已在 T6 落地（`test_postprocess_decode.cpp:315`，postprocess.md §11 已登记）⇒ **登记闭环**；⑥`frontend_onnx.h`/`frontend_onnx.md` 多输出/多输入陈旧声明已更正（支持面=多输入导入 + 多输出导入；detect_head 拆分无专门路径）⇒ **闭环**。
  - **T9 残留②结论**：sppf 完整合成用例（cv1→MaxPool×3→Concat→cv2）覆盖 cv1/cv2 非缺省 ε ⇒ V3C1021（报文含 `复合算子 sppf` + 节点名 + 实测 eps），缺省 ε 正常 lowering 为单 sppf 算子；detect_head 用官方 office 模型**注入** BN 到检测头分支 CBS（真实 262 节点图）⇒ ε=0.001 被 `复合算子 detect_head` 闸拒绝、ε=1e-5 正常 lowering 且 IR 仍 37 节点；c2f 已有用例不重复 ⇒ **闭环（残余②所指 sppf/detect_head 无独立用例已消除）**。
  - **登记缺口（不实现，如实）**：①**导出件不能再由 v3 matcher 导入**——matcher 对非标准域节点确定性拒绝（matcher.cpp:1871），自定义域语义只由库自己解释；「多任务导出→库再导入」不在本轮支持面（§7 2026-11-15 裁定只要求外部可解析、不要求可执行）。②`Task.post_processor` 的 stage/输入输出签名需查处理器注册表，IR 与标注只声明 key（stage 不臆造）。③多任务 tasks 的挂接仍走 `attach_task_config`（JSON 前端生产 wiring 未做，T5 已登记）；本轮合成用例按 canonical 名构造并断言 canonicalize 幂等。④`t5_v3_logs/export_*.onnx` 未删除（证据目录不改），以 t12 重导件为准。
  - **红线/范围**：未改 `runtime/**`、`thread_pool.*`、v1/v2 生产路径、`rhi/**`、`examples/**`、顶层 CMake、`cmake/`、`v3/run/processors/**`、`v3/train/**`、`v3/loss/**` 既有语义；未做 git 回滚/暂存/提交；`tests/ai/neural_network/CMakeLists.txt` 仅末尾纯追加 1 个 target；git status 开工 **96 行**（HEAD `ecdc0786`）→ 收工见检查点；`include|src/runtime`、`*thread_pool*` git diff 为空。

- [2026-11-18] **T12 收口子轮 2（bench 两窗 + M1 位图空间闭环 + M2 数字 + L1/L2 + demo 帮助）实现轮**（子代理执行，父会话复核；条目只追加，不改既有行）：**结论 = 大部分闭环，性能硬门如实 FAIL**：M1/M2 闭环、L1/L2 闭环、demo 帮助与 `--model` 路径校验落地、缓存与位级证据复跑；三臂 bench 两窗 **latency ratio 1.017~1.024 > 1.0**（两窗一致），real tier PASS，V2 2.5× 门既有漂移 ⇒ 两窗 EXIT=2，交父会话裁定。
  - **M1（中危，闭环）**：不生产改 lowering 语义/基线的前提下，新增位图空间正向用例 `bitmap_space_and_max_pool2d_single_onnx`（tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:725）：合成 IR conv2d→max_pool2d→conv2d，value 显式声明 `BitmapSpace::channel/spatial/gemm`（夹具 tests/ai/neural_network/v3/test_onnx_export_multitask.cpp:164），编译后断言 `plan.bitmap.entries` 逐节点 space 一致（channel/spatial/gemm），再用 `OnnxExportOptions::bitmap_space` 把编译位图传导出端 ⇒ `space` 4 项（v_n00/v_n01/v_n02 + input）与 `spaces={"channel","gemm","spatial"}` 非空、plan bitmap=`9e590e2390aca4c2`；导出件 `t12_v3_logs/space_maxpool_export.onnx` 外部 checker PASS。外部脚本扩 `check_space_maxpool`（值 ∈ {channel,spatial,gemm}、图输入 none、spaces 集合、version/hash 非空）并保留 office/multitask 的键存在 + version/hash 断言（未删任何断言）⇒ `CHECKS=181 FAILED=0 VERDICT=PASS`。**口径如实**：真实前端/内置注册表未声明 `required_out_space`（lower.cpp:342/358、validate.cpp:533）⇒ office 38 项 / multitask 7 项 space 全 none、spaces=[]，是**声明缺失不是协议缺失**；协议非 none 由正向件证明（frontend_onnx.md §9/§11.2、multitask.md §8.1 已改写）。
  - **M2（低，闭环）**：frontend_onnx.md / multitask.md 的 `CHECKS=122` 改为脚本当前实际 **181** 并写生成命令。
  - **L1（低，闭环）**：office 无 tasks ⇒ `head_spec_json="{}"`，head 语义只在 `params_json`；frontend_onnx.md §11.2 / multitask.md §8.1 已写明，外部脚本对两形态分别断言。
  - **L2（低，闭环）**：`max_pool2d` 本原语导出并入 M1 正向用例（ONNX `MaxPool` + `kernel_shape[2,2]`/`strides[2,2]`/`pads[0,0,0,0]`/`ceil_mode=0`、checker PASS、metadata 正常、输出 `[1,4,16,16]`、4 init/260 元素），手册 §8 测试索引已登记。
  - **D（T11 低危③，闭环）**：`--engine v1|v2|v3` 进 `v3_print_usage`（run_yolov8.cpp:2753）；`--model` 传路径/`.onnx` 后缀明确报错并指向 `--image`/目录名（run_yolov8.cpp:2813）；定向重建 run_yolov8 后实跑取证 `--help`（t12_v3_logs/demo_help.out）与 `--model res/models/yolov8n-office.onnx`（t12_v3_logs/demo_model_path.out，退出 0）；V1/V2 菜单与 `--engine v1|v2` 回退执行路径未改。
  - **bench 两窗（T12 硬门，FAIL）**：命令 = T4 官方口径（`--graphs office --tiers real,latency --frames 30 --latency-frames 200 --rounds 1 --warmup 10 --round-warmup 2 --input-hw 160 --assert`），两次独立进程、中间无构建；BENCH-ENV 两窗一致（AMD Ryzen 9 9955HX 16-Core/32 线程/pool 32/AVX-512、CPU、input_hw=160、电源 Turbo）。W1（bench_t12_w1.out）：real V1 5.88 / V2 11.26（1.916）/ V3-manual 2.737（lat 0.354）/ V3-ONNX 2.761（lat 0.355）；latency V1 5.68 / V2 5.80（1.022）/ V3-manual 0.989（**lat 1.018**）/ V3-ONNX 0.992（**lat 1.017**）；EXIT=2。W2（bench_t12_w2.out）：real V1 5.89 / V2 11.11（1.886）/ V3-manual 2.780（lat 0.352）/ V3-ONNX 2.722（**lat 0.355**）；latency V1 5.82 / V2 5.86（1.008）/ V3-manual 0.990（**lat 1.021**）/ V3-ONNX 0.980（**lat 1.024**）；EXIT=2。判定：**real 两窗 PASS（≥1）**；**latency 两窗 FAIL（>1.0）**，缺口 ~1.7~2.4%，与既有 T4 余量 2.7~3.6% 同向，两窗一致 ⇒ 非单点抖动，未改阈值/断言、未重跑到过；EXIT=2 另含 **V2 real 1.916/1.886 < 2.5 的既有门禁漂移**（V1/V2 生产路径本轮零改动）。
  - **缓存/位级复跑**：`test_plan_repro` 两跑 EXIT=0、剥 PID 后 SHA256 一致（87060F06…）：`plan_hash=dc1972e3b1876bbb`（基线未变）、`cache_key=cccb11e5fc9bf0c9|536a6c13760b9735|7393acd6a1adf5ff`、budget b3/b7=`29c779969ff5ae16`/`7d67000794d12a52`、ruleset A/B=`536a6c13760b9735`/`db99405e190fef1f`、cross-proc parent/child1/child2 全同；`test_interpreter_vs_v1` 亲跑 **@96/@160/@640 memcmp_fail=0（27216/75600/1209600，TOTAL memcmp_fail=0 elems=1312416）**；`test_onnx_export_multitask` 3/3、两跑 stdout SHA256 一致（9DBA8D35…）。
  - **验收记录页**：新建 docs/开发手册/ai/neural_network/v3/acceptance.md（环境/两窗 bench 表/缓存复现/单 ONNX 与外部解析/位级汇总/锚点状态/T12 残留/清理清单/提交边界）。锚点四页 **SCALE=179 全 PASS**（frontend_onnx 83、multitask 57、demo 26、acceptance 13；MISMATCH=0 NOTFOUND=0 EMPTY=0），并修正 demo.md 因 T12 头文件行漂移的 `frontend_onnx.h:50→52`。
  - **红线**：未做 git 回滚/暂存/提交；未改 runtime/**、thread_pool.*、v1/v2 生产路径、rhi/**、顶层 CMake、cmake/**、v3/run/processors/**、v3/train/**、v3/loss/**；examples 仅 run_yolov8.cpp；未改 enable_fusion 缺省与 plan_hash 基线；tests/CMake 未改（只改用例源码）；日志全部落 t12_v3_logs/。
  - **残留（如实）**：latency 硬门未过（交裁定）；v3 手册全量页合计（除本轮四页）与 registry.md 既有漂移留最终质量轮；导出件不可再导入 / tasks wiring / post_processor stage 口径 / 真实 pose 多头资产 / T7 det 68 vs HeadLayout / T8 指标层未实现等按 acceptance.md §7 登记。

- [2026-11-18] **T12 文档收口子轮（手册全量同步 + 全量锚点回核 + 验收记录定稿）**（子代理执行，父会话复核；条目只追加，不改既有行）：**结论 = 手册门闭合（16 页全量锚点 0 错）、验收记录定稿、bench 硬门按当前证据 FAIL（冷却重测见下）**。
  - **16 页锚点全量（T12 硬门）**：用**新路径** `docs/compose/tools/check_anchors.ps1`（`t6_v3_logs/check_anchors.ps1` 的副本，tar 同字节；原文件保留待收尾清理）逐页跑 ⇒ **SCALE 合计 750，MISMATCH=0 / NOTFOUND=0 / EMPTY=0，16 页全 PASS**：ir 30、registry 47、compile 73、exec_plan 33、bitmap 13、memory_plan 17、frontend_json 24、frontend_onnx 83、executor 43、multitask 58、postprocess 170、train 36、data 30、parity 46、demo 28、acceptance 19（日志 `t12_v3_logs/anchors_final_<页>.out`）。脚本用法与盲区写进 acceptance.md §6。
  - **修掉的既有漂移（全部按当前代码实况改文档，未改代码迁就文档）**：①`exec_plan.md` 的 `input_values` `exec_plan.h:110→130`、`outputs` `:109→129`、`set_training(false)` `compile.cpp:869→905`（原锚点被「value/plan」弱 token 蒙过，属脚本 `[no-token]`/窗口盲区）；②`bitmap.md` 的 `Bitmap :67→85`、`thread_budget :85→86`、`version :87→88`（同类盲区）；③`registry.md` 的 matcher 分派锚点 `matcher.cpp:2028→2040`、V3C1022 报文锚点 `:2133→2050`，并把不实的引用报文「matcher 键未知」更正为真实报文「注册表缺 onnx_expand 规则: <op_type>」；④`executor.md` §3.1 的 `inline_intraop` 区间改「运行相关」并列三观测；⑤`registry.md`/`executor.md` 块内核「只需登记 + 用例」的乐观措辞改为「选择已注册表化、实现表仍编译期固定」；⑥`parity.md` 登记整网 1e-3 sanity 断言（`test_op_parity_fusion.cpp:763`，超出 C2 口径）、7 组 CBS 未逐组数值对拍、office 资产被 `.gitignore` 忽略致缺失时 77 Skipped；⑦`executor.md`/`parity.md` 写明 `test_executor_parity` 的 TOTAL elems 波动（898128↔952560，latest 丢帧）判读口径：只看每档 diff=0；⑧`bitmap.md`/`exec_plan.md` 写明成本模型按 op_key 硬编码、新算子落 512 缺省；⑨`demo.md` §7.1 按 `v3_print_session_stats`（run_yolov8.cpp:1828）实际打印字段改写（不打印 `frame_slots`、`arena_bytes` 取 `plan.memory.arena_bytes`），§5/§10 补 det-only 空集证据（conf 0.25 ⇒ 0 条、0.01 ⇒ 29、0.0001 ⇒ 1267，本次运行实况），§6 补时序计数只在 demo 适配层、关联容差按裁剪后框短边、RawPrediction 合并口径与 det/kpt 双张量适配未做；⑩`postprocess.md` §9.8 纠正「T11 Session::stats 直接消费」为「demo 适配层消费、SessionStats 无时序字段」。
  - **T7/T8/T9/T11 移交项逐条核对（C/D 组）**：T7 亲读实现 ⇒「det 68 = cls(4)+reg(64)、cls_first 固定切片、不读 `block_order`」**成立**；且 `HeadSpec`（multitask.h:38）无 `block_order` 字段、而 `detect_head` 算子支持 `reg_first`（detect_head_operator.cpp:270）⇒ 接入声明 `reg_first` 的真实检测头时 loss 会静默错位（本轮无此配置），结论写入 train.md §3.2/§8 与 acceptance.md §7.1。T8：指标层 7 项未实现、与 `verify_dataset_format.py` 诊断文本未逐条对拍、NDJSON 自定、真实数据 360/904/222-222-239-221 与合成 SHA256 `07D67605…`（1448 B）、mask [4,9] vs HeadLayout [4,3] 与 target_adapter 压缩均已核对并在 data.md 保留/补齐 SHA。T9 五项残余（块内核实现表、sppf/detect_head ε 报文用 Conv 名、编译期闸在实例化之后、`type` 不进 RuleSetVersion 但进 ir_hash、inline_intraop 三观测）逐条登记进 registry.md §5.1 / parity.md / executor.md。T11 低危四项（frame_slots/arena、det-only 空集、temporal 计数归属、关联容差/合并口径）与 demo 帮助/`--model` 校验口径已在 demo.md 同步。
  - **T12 文档取证**：`T9_MEASURE_INLINE_INTRAOP=1 build\tests\Release\neural_network\test_op_parity_operators.exe` ⇒ `[inline_intraop] false bit_equal=YES diff=0` / `true diff=53836/75600 max_abs=1.52588e-05 max_ulp=65536 nodes_inlined=30`（`t12_v3_logs/qa_docs_inline_intraop.out`，5/5 PASSED），与 T9 两次观测同向、区间运行相关。
  - **bench 硬门（如实）**：W1/W2 两窗 latency `v3manual_lat_over_v1`=1.018/1.021、`v3onnx`=1.017/1.024 ⇒ **FAIL**（real 两窗 PASS 2.737/2.780、2.761/2.722）；EXIT=2 另含既有 V2 2.5× 漂移（1.916/1.886）。根因线索：V1 自身 latency `e2e_p50`=168.85ms（W1）vs T4 基线 145.95ms、V3 也从 141.16ms 升到 171.92ms ⇒ 两臂同时变慢，更像环境/热状态而非 V3 单方面退化，但未证实前记 FAIL。**冷却重测两窗 w3/w4 在本条写作时尚未落盘**（`t12_v3_logs/bench_retake_env.txt` 已生成），结论以 acceptance.md §2 为准：两窗 ≤1.0 则改记「T12 性能门达标（重测两窗 ≤1.0），w1/w2 为热/负载窗口」并保留原 FAIL 数字；否则维持 FAIL。**未改阈值、未挑数、所有窗口都列出**。
  - **验收记录页定稿**：acceptance.md 更新为 16 页 SCALE 表（合计 750）、bench 两窗+重测口径与根因线索、缓存/位级证据汇总、单 ONNX `CHECKS=181` 生成命令、T12 残留 18 条逐条登记（§7.1）、清理清单（含 `docs/compose/tools/check_anchors.ps1`）与提交边界（HEAD `ecdc0786`、`git status --porcelain` 开工 97 → 收工 98 行，唯一 +1 为本轮新增 `?? docs/compose/tools/`；未做 git 回滚/暂存/提交）。
  - **红线**：本轮只改 `docs/开发手册/ai/neural_network/v3/*.md` 与新增 `docs/compose/tools/check_anchors.ps1`，日志只写 `t12_v3_logs/`；未改任何源码/测试/CMake/方案既有行；`git status` 中非 docs 的 M 项 mtime 全部早于本会话开工（最新 run_yolov8.cpp 20:03:26、tests CMake 19:05:13，均非本轮所改）；未删 t*_v3_logs。
  - **残余（交父会话/最终质量轮）**：latency 硬门（重测判读见上）；冷却重测两窗结果；导出件不可再导入 / tasks wiring / post_processor stage 口径 / 真实 pose 多头资产 / 融合 arm 缺省关闭 / 整网融合阈值；`t6_v3_logs/check_anchors.ps1` 原文件待收尾清理裁定。

- [2026-11-18] **T12 性能门冷却重测结论：FAIL（不改阈值、不挑窗）**（并行子轮 `t12-bench-retake` 执行、父会话转达；条目只追加，不改既有行）：
  - **陈旧二进制重建（按实登记）**：重测前 bench exe mtime=2026-11-15 19:13:21、SHA256=`E36DBE31…`，所链接 v3 库 mtime=2026-11-18 20:08 ⇒ 二进制比库旧约 3 天；只定向重建该 target（未改源/CMake）：新 exe 20:22:58、SHA256=`B5E9587D…`。重建后 `plan_hash=5952f002b21f1ab6`（manual==onnx）、`bitmap=1d023c569bc19417`、`budget=2`、`nodes=37`、latency `nodes_inlined=6060`、`inline_waits=0`，与 R2 窗逐项一致 ⇒ R2 结论未被陈旧二进制推翻，但「R2 跑旧 exe」这一事实登记。
  - **逐窗（同一官方命令）**：R2-w1 170.943/171.923/171.724 ⇒ **1.018/1.017 FAIL**；R2-w2 169.512/171.294/171.677 ⇒ **1.021/1.024 FAIL**；**W3 = 168.913/171.584/171.255 ⇒ 1.016/1.014 FAIL**（real 2.732/2.711 PASS）；W4 = **污染窗作废**（20:39:10–20:39:51 用户侧 Weixin+WeChatAppEx×8+smartscreen+crashpad 等 17 进程压 latency 段，V3-manual 200 帧 120.3s、p99 1600ms）；W5 = 替换作废窗一次、**非干净窗**（Silent+负载 54%，V1 real 0.76fps、V2 latency ratio 0.138 失真）⇒ 读数 **0.975/0.944 仅参考、不作达标证据**。日志 `t12_v3_logs/bench_retake_w3/w4/w5.out`、`bench_retake_env.txt`、`bench_retake_summary.md`。
  - **总判定 = FAIL，T12 硬门未满足、不可收口**：三个干净 Turbo 窗一致 **1.014~1.024 > 1.0**，缺口 **+1.4%~+2.4%**。**未改阈值、未挑窗、污染窗保留列出**。归因：V3 绝对延迟稳定（~171.6~172.0ms）、V1 自身在 148→169→176ms 漂移（T4 官方窗 145.8~147.1ms）⇒ **ratio 翻转由 V1 漂移驱动**，阈值与噪声同量级；不是 V3 相对 R2 的代码回归。
  - **环境事实**：`powercfg /getactivescheme` 在 Turbo(`6fecc5ae`)↔Silent(`64a64f24`) 自跳（20:20:51 Turbo → 20:28:21 Silent → 20:32:03 Turbo → 20:48:00 Silent，未执行 setactive）；温度 Access Denied；CIM 频率无分辨力；常驻 wallpaper64/YunX/MoBaiTool/HwMonitor/Dock 等。
  - **下一步二选一（不得改阈值/不得挑窗）**：①固定 Turbo、清常驻与突发应用后补两个干净窗复测；②用户显式裁定接受 ~1.5~2% 缺口并记为已知偏离。acceptance.md §0/§2/§7 已同步为「除性能门外全通过；性能门 FAIL，T12 不判收口」。

- [2026-11-18] **用户裁定：接受性能缺口作为已知偏离 + 授权收尾（T12 按此收口）**（父会话转达用户 22:2x 当场口头裁定；条目只追加，不改既有行）：
  - **裁定原文口径**：接受性能缺口（干净窗 **1.003~1.024**、缺口 **+0.3%~+2.4%**）作为**已知偏离**，按此收口；**不改阈值、不改断言**；并授权收尾（清理 `t*_v3_logs`、只暂存本方案路径提交、删除移交载体）。
  - **收尾窗（`qa_close_bench_w1/w2`）**：latency ratio **0.832/0.831**（w1）与 **0.886/0.882**（w2）均 ≤1.0，但 V1 绝对 `e2e_p50`=269.0/260.5ms（T4 145.95ms、R2/W3 干净窗 ~169ms）⇒ 与 W5 同属「V1 变慢使 ratio 变小」的带载读数，**不推翻此前干净窗 +1.4%~+2.4% 缺口**、不作达标证据（不挑窗）；环境 `qa_close_bench_env.txt`（电源 Performance `27fa6203`、exe 22:04 重建、常驻 msedge/Weixin/Dock/HwMonitor、Load 24%）。
  - **文档落点**：acceptance.md §0 改为「性能门按用户裁定接受为已知偏离，T12 按此收口」、§2.2 记裁定（记录人/日期/后续关缺口须另开性能修复轮）、§7 第 8 条同步；页首标注 `t*_v3_logs/` 为过程日志、收尾已清理（路径仅作来源记录）；README「已完成里程碑」与 CONTEXT「相关文档」各加一条 V3 T12 收口记录。
  - **边界**：本轮只改文档（acceptance.md / README.md / CONTEXT.md / 本方案 §7 追加），未动代码/测试/CMake/阈值/断言/日志，未做 git 操作。

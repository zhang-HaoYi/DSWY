# infer-v1v2-parallel-and-onnx-protocol

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）；用户评审两轮反馈 + GL 显存 bug 两轮只读诊断 + 实测日志已并入
> 定稿时间：2026-11-01T02:25:02.106Z；修订：2026-11-01（R1：T4 拆分、V1 允许重构、解码不移动、GL 退化为 V1、旧 onnx 重导；R2：GL 告警初判为采样退化；R3：改判为 GL 落核显；R4：实测日志推翻 R3——GL 上下文在 RTX 5060，显存分母取到了 AMD 610M，生产顺序 DX12→GL→CPU）
> 会话：session-a46505c6-e7af-4ad6-a87c-4577f503006e
> 路线裁定：T1 → T2 → T3（ONNX 段，路线 1，共享 versioning/onnx 与 checkpoint_io）→ T4a → T4b → T5 → T6（实现段，路线 1，共享 inference/ 与 compute/ 与 rhi）。七个任务严格串行，A 段一旦开始必须全部跑完；每个任务实现轮 → 只读质量轮 →（未通过）修复轮 → 修复审查轮，最后统一做最终质量轮（全量 Release 构建 + 104 个 ctest 目标 + 用例计数 + 基准两臂 + 手册全量核对）。

> **执行口径（用户裁定，覆盖下文各任务质量门里的"全量 ctest -C Release 全绿"条目）**
>
> 1. **测试分级**：实现轮与只读质量轮**不做完整重型探针、不跑全量 ctest**，只跑与本任务直接相关的定向单元测试（目标级构建 + `ctest -R` 过滤 + `--output-on-failure`）。全量 Release 构建 + 104 个 ctest 目标 + 用例计数，只在**最终质量轮**执行一次。
> 2. **T6 挂起**：GL 侧问题已定性为**预存缺陷**——现有全部程序只保证 DX12 正确性，GL 路径从未做过正确性测试。故 T6 本轮**不实现、不验收**，也不纳入最终质量轮范围。串行段收缩为 T1 → T2 → T3 → T4a → T4b → T5。
> 3. **C7 口径修正**：受第 2 条影响，"1007 用例全绿"在最终质量轮改为**与基线红名单比对、不得新增红**；基线红名单以最终质量轮实测结果为准，须先交用户裁定，不得自行放宽。
> 4. **提权口径（2026-11-02 用户裁定，覆盖 C10 的"提权重试"部分）**：会话审批策略已改为 `never`、文件策略为 `danger-full-access`。**任何命令不得再设置 `sandbox_permissions`**（审批提示被禁用，提权请求会被自动拒绝，反而让命令失败）；构建/测试按当前最小够用权限直接运行。命令仍被策略拒绝时：记录命令原文与完整错误，不换构建目录、不改 ACL、不降完整性级别、不重试带 `sandbox_permissions` 的版本，交由用户处理。此条同样适用于派发的所有子代理。

---

## 0. 目标与范围

把 AI/neural_network 现有串行推理定锚为 V1：**行为零变化**（三处强制同步的语义位置不动：逐算子 submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码），但**文件允许重构**（加基类、拆内部实现、整理工具函数），只要输出与提交/读回/解码的语义不变。

新增 V2 = 单引擎内的并行推理：同一份只读权重、单套算子对象，帧间以流水线重叠方式拉开推进距离（错位来自相机取帧周期本身——帧到达间隔不会是 0）、每算子使用守卫防止中转缓存踩踏；外部异步层新增 AsyncParallelEngine，最多同时向引擎投递 3 帧（缺省 3、可配、满队列丢最旧、保序交付）。rev 只经引擎初始化参数传入、缺省 V1。

**解码留在调用线程**（移出会破坏运动补偿时序），因此 V2 的单帧延迟抓手是：帧内 inter-op、算子内多线程、每帧一次批提交、DetectHead 合并读回——不含解码搬线程。

同时补全 ONNX 协议：双形态导出（内部融合图保留 + 标准算子图展开）、每算子 attribute 与 graph 输入输出 dims/dtype 全写、库内公共 onnx→NetworkConfig 重建入口，并新增 ultralytics 识别器，使仓内真实 yolov8n.onnx 可直接载入推理，取代离线 Python 转换脚本。

并修复 GL 侧已实测的显存告警。用户实测日志否掉了"GL 落核显"这条：`GL_RENDERER = NVIDIA GeForce RTX 5060 Laptop GPU/PCIe/SSE2`、`4.6.0 NVIDIA 617.42`，上下文确实在独显上。因此定判改为：**显存读数取到了另一张适配器**——告警里的容量 356MB 与 AMD 610M 的专用显存（334/483MB）吻合，而 monitor 是按"dedicated 最大/首张适配器"猜的，从未与 GL 上下文所在适配器按 LUID 对齐；再叠加分母用的是 `info.Budget`（动态建议预算）而非物理容量，`CurrentUsage≥Budget` 属常见 ⇒ 钳成 100% ⇒ 进溢出模式并因 85/80 滞回自激振荡（进入→retire 释放→<80 退出→再进入）。训练不报是因为批内峰值没顶到 85% 线。**另：生产后端顺序是 DX12 → GL（DX≤11 老机器回退）→ CPU，所以 GL 显存问题只影响回退路径；单帧延迟的主战场仍是 DX12。**

分 T1–T6 七个任务（T4 拆为 T4a/T4b）严格串行：ONNX 段 T1–T3 先跑，实现段 T4a（引擎骨架 + 在途层 + 算子内并行接线）、T4b（新写多线程内核）、T5 DX12、T6 GL（选卡与口径修正 + V2 退化为 V1 + 池加锁）。每任务一个质量门，最后给全量最终质量轮；V2 性能以新增基准目标自动断言（3 帧在途下吞吐 ≥2.5×V1 且单帧延迟不劣于 V1），基准必须记录实际适配器。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 V1 行为锚定（不是文件冻结）** | V1 路径的可观测行为与三处强制同步的语义位置必须保留（逐算子 submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码）；文件允许重构：加基类、拆内部实现、整理工具函数都可以，但不得改变输出、不得改变提交/读回/解码发生在哪一层 | V1 既有用例全绿；V1 输出与改动前基线 ≤1e-5；基准 V1 单帧耗时劣化 ≤10%；提交次数与读回次数与基线一致（遥测断言） |
| **C2 rev 只经引擎初始化参数传入：不写入 NetworkConfig、不写配置文件、不做 CMake 宏；缺省 V1，V2 必须显式指定** | 配置文件只决定算子种类与接线；rev 是引擎初始化参数 | 全仓 grep 无 config 侧 rev 键与 MYLIB_AI_INFER_REV 宏；缺省构造走 V1；测试覆盖 V1/V2 两种选型 |
| **C3 结果等价：V2 与 V1 同输入结果浮点差 ≤1e-5，检测框集合（类别+框数+坐标）必须一致**〔**修订指引（2026-11-06，R15③/R17④ 覆盖本行张量口径）**：断言收口到**结果级**——「框集合一致 + box/conf ≤1e-5」（实测 ≤1.788e-07）；原始张量差（真实图 1.6~5.5e-5、合成@640 达 0.26）仅打印参考、登记 CONTEXT.md「gemm N/M 余数路径不位级不变」条目、不设门、不改 gemm；两臂等宽时 0.000e+00 为可复现充分实验〕 | 并行引入的归约顺序差异不得改变检测结论 | 新增 V1/V2 对拍测试，多帧多输入随机种子下断言；基准目标同跑两臂 |
| **C4 在途语义：max_inflight 缺省 3 且可配；保序交付（帧 N 结果先于 N+1 交出）；满队列丢最旧帧并计入 dropped 统计** | 外部只看到"最多 3 帧在途"，内部并行对外无感 | 测试断言交付顺序单调、dropped 计数正确、上限生效（提交 5 帧交付不超过 3 帧在途） |
| **C5 单引擎单算子集单权重：不允许 3 个引擎实例、不允许权重副本；并发安全靠每算子使用守卫 + 输出句柄（shared_ptr<rhi::buffer>）交接** | 内存不随并发度线性膨胀 | 断言引擎内算子对象只有一套；V2 三帧并发峰值内存增量小于单份权重（yolov8n 约 12MB）；压力测试下无 GpuTensor 数据踩踏 |
| **C6 零新增第三方依赖：不引入 onnxruntime；标准图验收用自家 onnx_parser 读回并与仓内 tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx 对拍** | 契约靠自家解析器自证 | CMake 依赖 diff 为零；验收测试只读仓内样板文件 |
| **C7 全量单元测试必须过：Release 下 104 个 ctest 目标、1007 用例全绿，新增用例只增不删** | 用户明确要求单元测试一定要过 | ctest --test-dir build -C Release 全绿；用例计数只增不减（以 ctest -N 计数为凭） |
| **C8 手册同步：每个任务涉及的模块同步更新 docs/开发手册/ai/neural_network/** 与 docs/开发手册/rhi/**，含 V1 定锚语义、ONNX 算子映射表、V2 并发模型、在途语义、GL 选卡与退化说明** | 手册与代码同源 | 质量轮逐节核对文档与代码 file:line 一致，无漂移 |
| **C9 每任务一次 git 提交，只暂存本任务路径（用户会并行编辑，不得整库 add）** | T4a/T4b 天然各一次提交 | git log 每个提交的文件集合与任务 scope 一致；基线之外的他人改动不出现在提交中 |
| **C10 构建与测试命令固定：cmake --build build --config Release --target <目标>；ctest --test-dir build -C Release -R <过滤>；被权限/沙箱拒绝时按 AGENTS.md 提权重试同一命令，不换构建目录、不改 ACL、不降完整性级别** | 不绕行 | 各实现轮命令记录可复现；无构建目录变更痕迹 |
| **C11 显存口径必须是物理容量、且必须绑到 GL 上下文所在适配器** | 现状：monitor 的适配器按"dedicated 最大/首张"猜，与 GL 上下文实际适配器无 LUID 对齐（实测 GL 在 RTX 5060，分母却取到 AMD 610M 的 356MB）；分母用 `info.Budget`（动态建议预算）；采样失败时 `avail_kb` 保持 0 ⇒ `used=total` ⇒ 恰好 100% | 分母改为 DXGI `DedicatedVideoMemory` / NVX `DEDICATED_VIDMEM_NVX`；适配器按 LUID 对齐 GL 上下文；启动日志打印 GL_RENDERER + adapter LUID + 三值；采样失败返回"未知"；告警带 adapter 名 + LUID + used/total MB；溢出模式单测覆盖进入/滞回/退出 |
| **C12 显存/适配器日志必须能自证** | 现有 GL 初始化只打厂商/渲染器/版本/GLSL，**不打显存容量**；告警只有百分比，无法判断分母来自哪张卡 | GL 初始化补打 NVX dedicated/available/current 与 DXGI 分支的 adapter Description/LUID/DedicatedVideoMemory/Budget；告警带 adapter 名 + LUID + used/total MB；与 DX12 选中的适配器做一致性校验并打印 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 生产后端顺序 | DX12 主用 → GL（DX≤11 老机器回退）→ CPU 兜底 | 不变；GL 回退路径须显存读数正确、适配器可归因、V2 显式退化 |
| 推理并发度 | AsyncInferenceEngine 单 worker，在途恒为 1（async_inference_engine.cpp:154,174-259） | AsyncParallelEngine 3 帧在途（缺省 3、可配、保序交付、满队列丢最旧） |
| 推理版本选型 | 无任何 V1/V2 概念；InferenceEngine 唯一实现，无抽象接口 | IInferenceEngine 抽象 + rev 初始化参数（缺省 V1）+ ParallelInferenceEngine 实现 V2 |
| 单帧延迟抓手 | 逐算子 submit_and_wait、逐次读回、调用线程解码；inter-op 调度器建完即弃（inference_engine.cpp:262 串行 for）；num_subtasks 恒 0 | V2 路径：帧内 inter-op + num_subtasks + 算子内多线程（先接线 GEMM 后新写内核）+ 每帧一次批提交 + 合并读回；**解码仍留在调用线程** |
| 单帧端到端耗时基线 | 无任何耗时测点（run_yolov8.cpp 无 chrono/FPS） | 新增基准目标给出 V1 基线数值（必须记录适配器）；V2 吞吐 ≥2.5×V1、单帧不劣于 V1（自动断言） |
| 帧间错位来源 | — | 由相机取帧周期提供（提交间隔非 0），不另设计人为错位；基准按真实节奏与零间隔两档各测一次 |
| ONNX 结构自描述 | graph.node attribute 恒空（kernel_shape/pads/strides/dilations/axis 在产物 0 次）；graph.input 无 dims、无 dtype 语义 | 每算子结构超参按映射表全写 attribute；graph.input/output 带 dims 与 elem_type；value_info 可选补全 |
| ONNX 标准互操作 | op_type = 内部名（conv2d/c2f/sppf…）落 mylib 自定义域；无标准算子图；无算子映射代码 | 双形态导出：内部融合图保留 + 标准算子图展开（c2f/sppf/detect_head 拆成标准子图、权重重排），与仓内 ultralytics yolov8n.onnx 节点类型直方图/参数量对拍 |
| 外部模型载入 | 必须 offline convert_yolov8n.py 转成 NetworkConfig + 重排权重；库内 onnx_adapter 对非 yolov8 标准图直接拒绝 | versioning/onnx/ultralytics_recognizer 识别标准图 → 内部融合 DAG，库内直读仓内 yolov8n.onnx 并前向出框 |
| 单文件自重建 | mylib_config 元数据与真实父边已落地；但库内无公共 onnx→NetworkConfig 入口，重建逻辑只在 examples/yolov8_demo/run_yolov8.cpp:456-487 | 库内公共入口 load_network_config_from_onnx()，缺外部 _config.json 时单 onnx 可重建并加载权重 |
| GL 显存告警 | 推理时反复打印 vram 100% / 缓冲池进入溢出模式；GL 上下文实测在 RTX 5060（日志为证），但分母 356MB 与 AMD 610M 专用显存（334/483MB）吻合 ⇒ 取错适配器；分母是动态 Budget；核显/小卡上 CurrentUsage≥Budget 常见 ⇒ 钳 100% | 分母改物理专用容量并绑 LUID；启动日志打 GL_RENDERER + LUID + 容量三值；采样失败不报 100%；连续 50 帧零假告警 |
| GL 池线程安全 | gl_buffer_pool.h 全篇无 mutex（DX12 池有 m_mutex），3 帧在途即 UB | 池加锁并有多线程获取/退役并发测试；溢出模式补单测 |
| 测试基线 | tests/ai/neural_network 105 文件 / 1007 用例 / 104 个 ctest 目标全绿（Release） | 全绿 + 新增并行/rev/ONNX/显存/池并发用例，用例数只增不减 |
| 文档 | 手册无推理并行与 rev 章节；compute_context.md 与 dag_builder.md 存在已知漂移 | 新增 V2 并发模型与在途语义章节、ONNX 算子映射表、V1 定锚说明、GL 选卡与退化说明；修正已知漂移 |

## 3. 明确不做

- 不引入 onnxruntime 或任何第三方 ONNX 运行时（本期不验收外部执行器）
- 不做 3 个引擎实例方案，不复制权重（并发安全靠每算子守卫 + 句柄交接）
- 不把解码移出调用线程（会破坏运动补偿时序）；也不在本期拆分运动补偿接口（另案）
- 不做 GL 3 路并行：GL 单上下文串行，本期 GL 下 V2 直接退化为 V1 串行并在日志/统计中标注
- 不通过"改退役语义/给 V1 加 epoch 推进"来治显存告警（诊断已否证该路径有效，且触碰 C1）
- 不保证 GL 在低端卡/核显上性能达标；核显或小显存卡上跑出的数据不得作为 T4 的验收依据
- 不引入第三方 GPU 选择库；`NvOptimusEnablement`/`AmdPowerXpressRequestHighPerformance` 只在 demo 可执行 TU 落地，不塞进库
- 不做旧 onnx（线性链、无 attribute）兼容分支：旧件本就是测试用的，重新训练/导出即可
- 不重构 compute_context 单例为多实例；T5 只扩多槽与加锁
- 不做 GPU 计时分路 / Nsight 级 profiling；性能只用端到端墙钟与吞吐
- 不改训练链路行为，只复用其 begin_batch/end_batch_submit/gemm_mt 基建
- 不新增第三方依赖、不动构建体系（rev 不入 CMake）
- 不重构 RuntimeScheduler 的公共语义给 V1 用；V2 需要时新增独立调度状态

## 4. 关键决策

- rev 只经引擎初始化参数传入（配置文件决定算子种类与接线，rev 不吃 config），缺省 V1 保投产行为不变
- V1 从"文件冻结"放宽为"行为锚定"：允许重构文件结构，但输出与三处强制同步的语义位置不变
- V2 并发模型＝单引擎 + 单套算子 + 单份只读权重 + 帧间流水线拉开距离 + 每算子使用守卫；不做 3 引擎实例、不复制权重
- 防踩踏判定：算子缓存是前向结果级状态（gpu_output_cache_ / cached_col_ / cached_input_），靠每算子 forward 期间独占 + 输出 shared_ptr 句柄交接解决，不逐调用化缓存（避免丢 GPU 驻留）
- 帧间错位来自相机取帧周期（帧到达间隔天然非 0），不额外设计人为错位；基准要按真实节奏测，同时用零间隔作压力档
- 解码留在调用线程；V2 的单帧延迟抓手只保留帧内 inter-op、算子内多线程、每帧一次批提交、合并读回
- 异步在途层独立成 AsyncParallelEngine，承接 3 帧在途与保序交付；引擎只负责帧内并行调度
- T4 拆为 T4a（骨架 + 在途层 + inter-op + 算子内并行接线）与 T4b（新写多线程内核），两步各一次 git 提交
- ONNX 双形态：内部融合图（库内自用、性能不变）+ 标准算子图（对外互操作），后者靠 graph_ir 统一表达
- ultralytics 识别器放在 versioning/ 下的 onnx 子目录（versioning/onnx/），命名 ultralytics_recognizer，不做 parser 层依赖倒挂
- 标准图验收靠自家 onnx_parser 读回 + 与仓内 ultralytics yolov8n.onnx 结构对拍；不引入 onnxruntime
- 旧 onnx 不做兼容，旧件重导
- **GL 显存告警定判（R4）**：不是池泄漏、不是退役失效（推理每算子 `retire_all`）、也不是 GL 落核显（日志证明在 5060）；是**显存读数绑错了适配器**（分母 356MB ≈ AMD 610M 专用显存）+ **分母用动态 Budget 而非物理容量** + 采样失败钳 100%。修法优先级：口径与 LUID 对齐 → 日志可自证 → 补测 → V2 退化；不改退役语义、不给 V1 加 epoch
- 生产后端顺序 DX12 → GL → CPU：性能验收以 DX12 为主战场；GL 只要求正确、可归因、显式退化
- 性能验收用新增基准目标自动断言（吞吐 ≥2.5×V1、单帧不劣于 V1），基准必须记录实际适配器与驱动版本
- 构建与测试一律 Release：cmake --build build --config Release --target <t> + ctest --test-dir build -C Release
- 后端分期按用户指定：T4a/T4b CPU → T5 DX12 → T6 GL

## 5. 风险

- 帧间错位由相机节奏提供是成立的，但如果验收用零间隔灌帧（压测档），三帧会撞在同一算子上退化成串行 —— 结论以真实节奏档为准，零间隔档只作下限观察，不据此调断言
- V2 与 V1 的 ≤1e-5 一致性在引入算子内多线程（GEMM 分块顺序变化）后可能被打破，需要固定归约顺序或按块累加顺序固定
- runtime 线程池进程内只能 init 一次且 core_threads=0 会降级为 1；V2 必须复用既有池，不能二次 init
- RuntimeScheduler 的 st_ 无锁、ready 全量 drain，多帧共用即数据竞争 —— V2 必须每帧独立调度状态或新写调度器
- buffer_pool 现按全局 submit_seq 退役，多帧在飞时可能回收仍被前帧引用的缓冲；T5 改按在途帧 epoch 若改错会造成随机花屏或崩溃
- DX12 每队列单个 fence_event 且硬契约“同一时刻至多一次 DIRECT fence 等待”，T5 解除该限制会影响训练链既有用法，需要 V1/训练路径保持原语义
- **GL 显存分母取到 AMD 610M（356MB）**：分母错卡会同时污染"是否该进溢出"的判断与显存诊断结论；修 C11/C12 时必须以 LUID 对齐为准，不能靠"取 dedicated 最大"猜
- 小显存/核显适配器上 `CurrentUsage≥Budget` 是常态，"切溢出省显存"反而更慢（每次 dispatch 重新 `glBufferData` + 映射）：低端卡上宁可让 Budget 触发只提示、不切溢出
- GL 池全篇无锁：3 帧在途会并发调用池（worker 与主线程），是独立于显存告警的 UB 源；溢出模式无单测，改造时缺回归网
- 显存百分比的分子分母跨三套口径（NVX 全卡 dedicated / DXGI 进程 Budget / device_info 的"可用"），任何单一数字都不能直接比较，需在手册写清口径表
- 标准算子映射的工作量集中在 c2f/sppf/detect_head 的展开与反向识别，两者必须保持同一套 graph_ir 语义，否则导出与识别会漂移
- T3 识别器对非 yolov8 系列（yolov8-seg/pose、其他 backbone）不做保证，需在文档里限定支持面
- 1007 个用例全量 Release 跑耗时较长，且用户会并行编辑工作区 —— 每轮必须先核对基线 git status / 文件哈希再提交
- 构建/测试若被沙箱或权限拒绝，必须按 AGENTS.md 提权重试同一命令，不得换构建目录或改 ACL
- 用户已并行改动 docs/开发手册/rhi/（当前未跟踪）与若干 plans 文件，提交时不得整库 add 扫入他人改动

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · ONNX 自描述补全与库内重建入口

**路线：** 路线 1
**改动意图：** 补齐 graph 内自描述：按算子映射表写 attribute（conv2d 的 kernel_shape/stride/padding/dilation/groups、pooling 的 kernel/stride/pad、concat 的 axis、upsample 的 scale、dense 的 axis、detect_head 的 num_classes/branch_depth 等），graph.input/output 带 dims 与 elem_type，metadata 补格式键；新增库内公共入口 load_network_config_from_onnx()，把现只在 examples/yolov8_demo/run_yolov8.cpp 的重建逻辑下沉到 versioning/，使单 onnx 不依赖外部 _config.json 即可重建并加载权重；保持既有 mylib_config 与真实父边不动。
**涉及范围：** src/AI/neural_network/versioning/checkpoint_io.{h,cpp}、versioning/onnx/ 新子模块（attr 映射表 + 重建入口）、tests/ai/neural_network/test_onnx_format.cpp（新增）、tests/ai/neural_network/test_checkpoint.cpp（扩展）、docs/开发手册/ai/neural_network/versioning/checkpoint_io.md

**质量门：**

- [ ] 导出产物的 attribute 与算子映射表逐项一致，parser 读回校验通过（kernel_shape/pads/strides/dilations/axis 均非空）
- [ ] graph.input dims=[1,3,640,640]、elem_type=float；output 带 dims
- [ ] 删除外部 _config.json 后单 onnx 可重建 NetworkConfig 并加载权重，前向输出与带 json 路径 ≤1e-5
- [ ] 既有 mylib_config 键与父边断言保持通过
- [ ] 全量 ctest -C Release 全绿

### T2 · 标准算子图双形态导出

**路线：** 路线 1
**改动意图：** 在 versioning/onnx/ 下设 graph_ir（中间图表示 + 内部算子⇄标准算子映射表）与 standard_exporter：把内部融合算子展开为标准 ONNX 子图（c2f→Split/Conv/Sigmoid/Mul/Add 组合、sppf→MaxPool 串+Concat、detect_head→三尺度 Conv 分支+Concat+DFL 表达、conv_bn_silu→Conv/BN/Sigmoid），完成权重重排（含 BN 恒等化约定）；导出保留双形态：融合图供库内自用、标准图供外部工具；写出 float/int/string/ints 属性。
**涉及范围：** src/AI/neural_network/versioning/onnx/{graph_ir,standard_exporter}.{h,cpp}、src/AI/neural_network/versioning/checkpoint_io.cpp（双形态写出口）、tests/ai/neural_network/test_onnx_standard_export.cpp（新增）、docs/开发手册/ai/neural_network/versioning/onnx_export.md（新增）

**质量门：**

- [ ] 导出标准图能被自家 onnx_parser 完整读回，节点 topological 有序
- [ ] 与仓内 tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx 对拍：算子类型直方图落在允许集合内、总参数量一致、DFL 锚点存在
- [ ] 权重重排后抽样若干张量与源 ultralytics 张量逐位相等
- [ ] 标准图与融合图两形态并存导出均不破坏 T1 断言
- [ ] 全量 ctest -C Release 全绿

### T3 · ultralytics 识别器：标准图直读进内部融合 DAG

**路线：** 路线 1
**改动意图：** 在 versioning/onnx/ 下设 ultralytics_recognizer：识别标准子图形态并还原为内部融合算子（c2f/sppf/detect_head/conv_bn_silu），自动处理 BN 恒等化（γ=sqrt(1+1e-5)、running 0/1）、DFL 丢弃、bottom-up skip 接线（c2f_5 / sppf）、权重重排；产出 NetworkConfig + 权重并直接交给推理引擎。提供公共入口 load_ultralytics_onnx()，作为 convert_yolov8n.py 的库内替代（脚本保留但不作为唯一路径）。
**涉及范围：** src/AI/neural_network/versioning/onnx/ultralytics_recognizer.{h,cpp}、tests/ai/neural_network/test_ultralytics_recognizer.cpp（新增）、docs/开发手册/ai/neural_network/ultralytics_model_loading.md（增库内直读章节）、docs/开发手册/ai/neural_network/versioning/onnx_recognizer.md（新增）

**质量门：**

- [ ] 直接载入仓内真实 yolov8n.onnx，建网成功且前向产出检测框（非空、置信度分布合理）
- [ ] 与现有 convert_yolov8n.py 产物在同输入下检测框集合一致、分数差 ≤1e-5
- [ ] 识别失败的图给出明确错误码与未识别节点清单，不静默降级
- [ ] 全量 ctest -C Release 全绿

### T0a · 官方 onnx 直读回退入库（用户裁定新增，前置卫生，先于 T4a）

**路线：** 路线 1（与 T4a 共享 tests/ai/neural_network/CMakeLists.txt 与 build/）
**改动意图：** `examples/yolov8_demo/run_yolov8.cpp` 中已由用户实跑验证但未提交的官方 onnx 直读回退（无 `_config.json` 且无 `mylib_config` 元数据时 `load_ultralytics_onnx()` → `save_recognized_onnx()` 写临时 `<name>_mylib_fused.onnx` → `engine->load()`）**单列一笔提交**入库（不并入 T4a），并同时修三个隐患：临时文件名固定会互相覆盖、临时文件无清理、`temp_directory_path(tmp_ec)` 的 `ec` 未检查。
**涉及范围：** examples/yolov8_demo/run_yolov8.cpp（必要时同目录 CMakeLists.txt）
**质量门：**

- [ ] 有 `_config.json` 与无 `_config.json` 两条路径都能建网并前向出框
- [ ] 临时文件名唯一化（并发/重跑不互相覆盖）、正常与失败路径均清理、`ec` 被检查且有明确错误出口
- [ ] 单列一笔 commit，只含该任务路径
- [ ] 定向构建通过（不跑 GPU 三后端对拍、不跑全量 ctest）

### T0b · 资产缺失 skip 语义统一（用户裁定新增，前置卫生，先于 T4a）

**路线：** 路线 1
**改动意图：** 真实模型资产缺失时打印 `[SKIP]` 后 `return 0` 会让 ctest 报 Passed（0 断言），与 `test_yolov8_config` 同类情形 FAILED 的口径互相矛盾。统一改用 CTest `SKIP_RETURN_CODE`：缺资产时 main 返回统一跳过码，并在 `tests/ai/neural_network/CMakeLists.txt` 对相关目标设 `SKIP_RETURN_CODE`；另加 `MYLIB_REQUIRE_ASSETS` 严格模式（置位时缺资产 → Failed 并给出明确原因）。
**涉及范围：** tests/ai/neural_network/{test_onnx_standard_export,test_ultralytics_recognizer,test_yolov8_config}.cpp、tests/ai/neural_network/CMakeLists.txt。**`tests/rhi/**` 与 `include/rhi/**` 为禁区**（用户并行改动）。
**质量门：**

- [ ] 资产缺失时 ctest 状态为 Skipped（不再是 Passed）
- [ ] `MYLIB_REQUIRE_ASSETS=1` 时同一缺失情形为 Failed 且原因明确
- [ ] 资产在位时三个目标全绿，断言数不减
- [ ] 单列一笔 commit，只含该任务路径

### T4a · V1 定锚 + V2 引擎骨架 + 异步在途层 + 算子内并行接线

**路线：** 路线 1
**改动意图：** 新增 inference/i_inference_engine.h 抽象（predict/build_dag 等），V1 的 InferenceEngine 挂基类（允许顺带重构内部实现，行为不变）；新增 InferRev 枚举与 init 参数（缺省 V1），工厂按 rev 构造。新增 ParallelInferenceEngine（V2）：单引擎单套算子单份权重，每帧独立路由与执行状态，帧间流水线重叠推进，每算子使用守卫（forward 期间独占，输出以 shared_ptr 句柄交接）防中转缓存踩踏；帧内 inter-op 走全局 runtime 线程池（不重复 init）；算子内并行第一步——给 DAG 节点补 num_subtasks 并把现有 gemm_mt 接进推理路径。新增 AsyncParallelEngine：最多 3 帧在途（缺省 3、可配）、保序交付、满队列丢最旧并计 dropped。新增基准目标测 V1/V2 两臂，输出必须记录实际适配器（GL_RENDERER / DXGI Description）与驱动版本。
**涉及范围：** include/AI/neural_network/inference/{i_inference_engine,parallel_inference_engine,async_parallel_engine}.h、src/AI/neural_network/inference/{parallel_inference_engine,async_parallel_engine,inference_factory}.cpp、include/AI/neural_network/inference/inference_engine.h（基类 + 允许重构）、src/AI/neural_network/runtime/runtime_scheduler.cpp（V2 调度状态入口）、src/AI/neural_network/core/gemm.cpp（推理路径接线）、tests/ai/neural_network/{test_parallel_inference,test_async_parallel,bench_inference_v1v2}.cpp（新增）、tests/ai/neural_network/CMakeLists.txt、docs/开发手册/ai/neural_network/inference/*.md

**质量门：**

- [ ] V1 行为不变：既有 inference/async_inference 用例全绿，V1 输出与基线 ≤1e-5，提交/读回次数不变
- [ ] V2 与 V1 同输入结果 ≤1e-5、检测框集合一致（含随机种子多轮）
- [ ] 3 帧在途：保序交付、上限生效、满队列丢最旧计数正确
- [ ] 峰值内存增量 < 单份权重（不复制权重、不建多引擎）
- [ ] 基准输出记录适配器与驱动版本；真实帧节奏档下 3 帧在途吞吐 ≥2.5×V1 且单帧延迟不劣于 V1
- [ ] 全量 ctest -C Release 全绿

### T4b · 算子内多线程新内核

**路线：** 路线 1
**改动意图：** 在 T4a 接线基础上，为 conv2d / pooling / concat 等热点算子新写算子内多线程内核（按输出块切分、每线程独立 scratch 或分块累加固定顺序），并保持与单线程路径 ≤1e-5 一致；接 DAG 的 num_subtasks 语义。此任务单独一次提交，用于度量算子内并行对单帧延迟的净收益。
**涉及范围：** src/AI/neural_network/operators/{conv2d,pooling,concat}_operator.cpp、include/AI/neural_network/operators/{conv2d,pooling,concat}_operator.h、tests/ai/neural_network/test_intra_op_parallel.cpp（新增）、docs/开发手册/ai/neural_network/operators/{conv2d,pooling,concat}_operator.md

**质量门：**

- [ ] 多线程内核与单线程路径结果 ≤1e-5（固定累加顺序）
- [ ] 单帧延迟相对 T4a 有可测下降（基准记录前后数值）
- [ ] 无线程池内嵌套提交（in_pool_task 死锁防护）
- [ ] 全量 ctest -C Release 全绿

### T5 · DX12 后端并发提交支持

**路线：** 路线 1
**改动意图：** compute_shader 的 dispatcher 从单槽 deferred_pending_ 扩为按帧多槽（每帧独立 recorder 与批状态），推理 V2 路径改为每帧一次 begin_batch→end_batch_submit；dx12_command_pool 的 allocator 池加锁；每队列 fence 支持多值在飞与按帧等待（解除“同一时刻至多一次 DIRECT fence CPU 等待”对 V2 的限制，V1/训练路径保持原状）；帧数从硬编码 2 改为可配 ≥ max_inflight；buffer_pool 回收改用按在途帧 epoch 而非全局 submit_seq；DetectHead 三输入改用 get_as_cpu_multi 合并读回。
**涉及范围：** include/AI/neural_network/compute/compute_shader.h、include/rhi/directx12/{dx12_context,dx12_command,dx12_device,dx12_command_queue}.h、include/rhi/buffer_pool.h、src/AI/neural_network/inference/parallel_inference_engine.cpp、tests/ai/neural_network/test_v2_dx12_parallel.cpp（新增）、docs/开发手册/rhi/command_queue.md、docs/开发手册/ai/neural_network/compute/compute_shader.md

**质量门：**

- [ ] V2 在 DX12 下 3 帧并发无 fence 串行化残留（提交次数≈帧数而非算子数）
- [ ] 多帧在飞时 buffer 回收不越界（压力测试 + 断言无 use-after-recycle）
- [ ] 合并读回后 DetectHead 数值与逐次读回 ≤1e-5
- [ ] V1/训练路径行为与提交次数不变
- [ ] **DX 调试层检测（用户 2026-11-02 新增，硬要求）**：DX12 初始化与基准启动都必须**探测并打印 D3D12 调试层是否启用**（`D3D12GetDebugInterface` 拿 `ID3D12Debug`/`ID3D12Debug1` + 对设备 `QueryInterface(ID3D12InfoQueue)` 探测），因为调试层开启会额外带来 **2–3 倍性能开销**；基准的 `[BENCH-ENV]` 行必须包含该字段。**调试层开启时性能断言不得作为结论**：标注「测量无效（带调试层）」并跳过 2.5×/单帧断言，绝不允许把带调试层的 V2 数字与不带调试层的 V1 基线相比；手册 DX12 章节记录该口径与探测方式。**两臂必须同状态（用户补充）**：V1 基线本身也可能是在调试层开启下采集的，而调试层按 dispatch 计开销、V1 是逐算子 `submit_and_wait`，被放大的倍数与 V2 不同 ⇒ **比值同样会失真**。因此基准必须在同一进程、同一状态下测 V1 与 V2，逐臂打印状态并断言两臂状态一致；状态为 ON 时**两臂数字同时作废**（不是只作废 V2），须关闭调试层、重采 V1 基线后再判 2.5×。
- [ ] 全量 ctest -C Release 全绿

### T6 · GL：显存口径与适配器修正 + V2 显式退化为 V1 + 池线程安全

**路线：** 路线 1
**改动意图：** 按 R4 定判分五步。(1) **取证**：GL 初始化日志补打显存容量（NVX dedicated/available/current 或 DXGI 分支的 adapter Description/LUID/DedicatedVideoMemory/Budget），把现在只有厂商/渲染器/版本/GLSL 的信息补全；确认分母 356MB 到底取自哪张卡（已知 GL 上下文在 RTX 5060，356MB 与 AMD 610M 专用显存吻合）。(2) **改口径与绑定**：分母从 `info.Budget` 改为 `DXGI_ADAPTER_DESC1.DedicatedVideoMemory`（DXGI 回退）/ `DEDICATED_VIDMEM_NVX`（NVX）；monitor 的适配器改为与 GL 上下文所在适配器**按 LUID 对齐**（不再按 dedicated 最大猜）；采样失败返回"未知"而不是钳 100%；告警带 adapter 名 + LUID + used/total MB；低端卡/核显上 Budget 触发只提示、不切溢出。(3) **修错枚举**：gl_device.h:393-397 与 gl_multi_gpu.h:84-95 把 `TOTAL_AVAILABLE_MEMORY_NVX`/`GL_TEXTURE_FREE_MEMORY_ATI`（可用/剩余）当容量，改 `DEDICATED_VIDMEM_NVX`。(4) **补测与退化**：溢出模式单测（进入/85-80 滞回自激振荡/退出）；GL 池加锁（对齐 DX12 池 m_mutex）+ 并发 acquire/retire 测试；工厂在 GL 后端请求 V2 时直接构造 V1 串行实现并标注 degradation。(5) **一致性校验**：GL 与 DX12 选中适配器不一致时打印告警（同一进程可能两者都初始化）。
**涉及范围：** include/rhi/opengl/{gl_device,gl_buffer_pool,gl_vram_monitor,gl_multi_gpu}.h、include/rhi/buffer_pool.h、src/AI/neural_network/compute/compute_context_vram.cpp、src/AI/neural_network/inference/inference_factory.cpp（GL 退化）、tests/ai/neural_network/{test_v2_gl_fallback,test_gl_vram_accounting}.cpp（新增）、tests/rhi/test_buffer_pool_overflow.cpp（新增）、docs/开发手册/rhi/opengl/gl_buffer_pool.md、docs/开发手册/ai/neural_network/compute/compute_context.md

**质量门：**

- [ ] 启动日志含 GL_RENDERER + adapter LUID + DedicatedVideoMemory/Budget；手册记录实测适配器与分母来源
- [ ] 分母为物理专用容量且绑到 GL 上下文所在适配器（LUID 一致），不再取到 AMD 610M 那类非上下文卡
- [ ] 采样失败不再出现假 100%；告警带 adapter 名 + LUID + used/total MB
- [ ] 连续 50 帧推理显存稳态不单调增长、零假"进入溢出模式"；低端卡下 Budget 触发仅提示不切溢出
- [ ] 三处错枚举改为 DEDICATED；溢出模式单测（进入/滞回/退出）与 GL 池并发测试通过
- [ ] GL 下请求 V2 得到 V1 串行，日志/统计明确标注退化
- [ ] GL 与 DX12 适配器不一致时有告警
- [ ] 全量 ctest -C Release 全绿

### T7 · run_yolov8 V2 引擎支持（用户 2026-11-07 新增；承接挂起的性能观察面）

**路线：** 单任务独立闭环（与 T5 文件不相交，可并行）
**改动意图：** `examples/yolov8_demo/run_yolov8.cpp` 现只定向构建 V1 引擎；增强为可选 V1/V2——**缺省 V1**、rev 只经 `create_inference_engine(InferRev)` 初始化参数传入（C2：不入 NetworkConfig/配置文件/CMake 宏/环境变量）、V1 路径逐字不变（diff 纯增量）；运行时打印所选 rev 与滚动帧耗时/FPS 统计，把 bench 2.5× 性能模块挂起后的观察面承接进来。
**涉及范围：** examples/yolov8_demo/run_yolov8.cpp（同目录 CMakeLists 只读，需改先上报）

**质量门：**

- [ ] 定向构建通过（目标名以 examples CMakeLists 实开为准；exe mtime > 源 mtime 自证）
- [ ] C2 全仓 grep：无 config 侧 rev 键、无 MYLIB_AI_INFER_REV 类宏、无环境变量开关
- [ ] 缺省路径纯增量（V1 分支 git diff 逐字一致）；未知 rev 明确报错、不静默降级
- [ ] V2 构造有 ParallelInferenceEngine 日志自证；统计打印含 rev 标签；set_device/初始化顺序未破坏
- [ ] 验收边界（用户 2026-11-07 裁定）：质量轮只做**构建 + 代码审查**，`run_yolov8.exe` 实跑由用户亲自执行（交互菜单+相机+GUI 属探针禁区）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-11-01T02:49:33.038Z] 把 GL 显存告警的最终判定并入方案 T6：只读诊断第二轮推翻了我此前写进方案的"采样退化"结论，改判为"GL 未选卡落核显 → 无 NVX → DXGI 回退 → 分母取动态 Budget(356MB) → 早早触发溢出模式并自激振荡"，并影响 C11/C12、基线表、风险与 T6 质量门。方案文件属父会话职责（longrun plan 只允许父会话），无法派发，故由父会话直接改这一次。
- [2026-11-02T12:04:49.190Z] T0a/T0b 收尾轮剩余的写工作区动作（缺失/严格场景的资产临时改名与恢复、删除两份 dsh_probe_tool.txt 垃圾、以及两笔 git 提交）由父会话直接执行，原因有三：(1) 子代理 pwsh 进程为 Low 完整性级别，写 .git/ 与 res/ 资产会被 no-write-up 拒绝，而资产改名必须与 ctest 在同一写方内原子配对，交给子代理会留下资产被改名的中间态风险；(2) 用户明确指示「git 提交在父会话做最小提权即可」；(3) 构建已按用户要求由子代理通过 build 工具完成，本轮父会话只承担 Low IL 无法完成的写工作区部分，不承担任何长程实现。缺失/严格场景实测证据已完整取得（3x Skipped / 3x Failed + [REQUIRE-ASSETS]，资产哈希前后一致）。
- [2026-11-02T13:53:58.912Z] 用户刚补充了一条关键判读口径（V1 基线本身也可能是开着 DX 调试层采的，因此性能比较必须是同状态下的两臂，跨状态比值作废），必须立刻写进方案 §6 的 T5 质量门与 §9 修订记录，否则 T5 实施与最终质量轮会按错误口径判定。方案文件（docs/compose/plans/**）按 workflow 只能由父会话维护（longrun plan 限父会话），无法派发给子代理，故本次由父会话直接编辑方案两处。
- [2026-11-02T14:30:26.910Z] T4a 已通过第 2 修复轮（竞态修复 + 文档订正，6/6 定向测试通过），需要父会话完成三件写工作：① 把用户刚下的裁定「本轮加速比读数（2.151×/2.173×）暂时按环境问题归置」写入方案 §9 修订记录（R12）；② 订正方案 R9 里与盘上日志不一致的数字（R9 写 2.886×/1.061×/2.490×，实测日志为 2.883×/1.042×/2.486×）；③ 按用户指示「git 提交在父会话做最小提权即可」提交 T4a 的全部任务路径。方案文件（docs/compose/plans/**）按 workflow 只允许父会话维护，无法派发；git 提交亦按用户裁定由父会话执行。T4a 的代码与文档实现全部由子代理完成，父会话不承担实现工作。
- [2026-11-02T14:32:02.104Z] 提交 T4a 的 27 个任务路径（include/AI、src/AI、tests/ai、docs/开发手册/ai 四个目录，已先只读核对暂存集合与用户并行改动完全隔离）。T4a 的代码与文档全部由子代理实现并已通过第 2 修复轮，父会话只做 git 提交这一步；按用户明确指示「git 提交在父会话做最小提权即可」，提交由父会话执行。
- [2026-11-02T15:27:36.884Z] 用户指出 %TEMP%\dsh-checkpoints 会在明日交接时被系统清理，导致交接提示词里的检查点引用变成死链。需要父会话把今天 T0a/T0b/T4a/T4b 共十余份检查点复制到仓库内持久位置 docs/compose/plans/2026-11-02-checkpoints/ 并生成索引，同时订正交接提示词的路径引用。这是纯落盘/归档操作（docs/compose/plans/** 按惯例不入库），不涉及实现，也不适合派子代理（内容来自父会话自己的交接上下文）。
- [2026-11-02T15:28:03.657Z] 交接提示词 §0 第 4 步仍指向 C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\，而用户已指出该目录会在明日交接时被系统清理。需把该引用改为持久归档路径 docs/compose/plans/2026-11-02-checkpoints/（17 份检查点已复制完成，索引 README 已写入）。交接词是本任务的核心交付物，路径写错会让下一会话直接失去上下文，必须由父会话修正（该文件刚由父会话创建，内容只存在于父会话上下文）。
- [2026-11-04T10:30:08.298Z] T4c 修复审查轮已终判通过，按方案 C9「每任务一次 git 提交、只暂存本任务路径」由父会话执行提交：暂存 23 路径（实现轮 16 M + 修复轮新增 3 M test_async_parallel/test_gemm_mt/test_gemm_f16 + 4 ?? intraop_scheduler.{h,cpp}/test_intraop_scheduler.cpp/core/intraop_scheduler.md）。提交必须在父会话做（子代理被禁止 git add/commit，用户既往裁定「git 提交在父会话做最小提权即可」）。此刻工作区含用户并行红线：include/runtime/thread_pool.hpp、src/runtime/thread_pool.cpp、tests/runtime/**（runtime 线程池优化并行轮，用户 2026-11-04 告知）、include/rhi/**、tests/rhi/**、docs/开发手册/rhi/**、docs/compose/**（全部排除不暂存）。同时这是本会话父会话第 3 次写操作前的例行 note。
- [2026-11-05T11:17:12.237Z] T4d 质量轮（2026-11-05）两处偏离 skill 惯例，均由用户裁定或守卫强制，另记录提交动作：①用户 2026-11-05 裁定「C8 手册由质量轮写」（推翻「质量轮只读」惯例）——docs/开发手册/ai/neural_network/inference/inference_engine.md 由质量轮子代理按实测写入（§5.0/§5.4 订正/§5.7 新增，文内 file:line 均实开核对）；②两段式采样「改动前」段需把 3 个任务文件临时置回 HEAD，子代理执行 git checkout -- 被安全网守卫拦截（Rule: git.checkout-double-dash，理由：永久丢弃未提交改动），子代理按「被拒不绕行」纪律停手上报，改由父会话执行守卫指定的 git stash push -m T4d-qc-seg1-baseline -- <3路径>，采样后子代理从 qr_backup 逐字节还原（SHA256 三文件 match，diff 恢复 3 files/292+/6−），stash@{0} 于提交后清理。③质量轮终判通过（硬门两段 6.94→6.96 fps、比值 0.997~1.003 全在 ±2% 内；ctest 8/8；计数 7→9/14→15 独立复算），按 C9 随后由父会话提交 T4d 的 4 个路径（3 任务 + 手册），用户并行红线（rhi/runtime docs/compose）全程未动。
- [2026-11-05T12:27:32.484Z] 父会话直接编辑方案（新增 R15，方案文件仅父会话可改）：用户 2026-11-05 二次裁定三项，且需修正 R14① 的归因——诊断轮证实 11-05 质量轮的「硬门通过/改后=0.000e+00/19:06 复测」全部基于陈旧二进制（Copy-Item 还原保留旧 mtime ⇒ MSBuild up-to-date 不重编，铁证=重建前 exe 仅 7 用例无 t8/t9），「未复现」反证作废；真二进制下 @160 V1 硬门未通过（real 6.94→5.15 fps −25.8%、p50 +35%，两跑自重复 ≤0.12%，与 11-04 幅度吻合）⇒ 11-04 跌落是真实退步非窗口污染。用户裁定：①硬门处置=B（修 in_pool 绕闸机制后背靠背两段取证）；②C3=a（收口到结果级 ≤1e-5、原始差定性 gemm N 余数固有 ULP 差、不改 gemm）；③防复发规程（还原后删 obj→重建→行为自证）入册。随即派 T4d 修复轮。
- [2026-11-05T14:27:59.894Z] 父会话直接编辑两份手册（修复审查轮 E1/E2 纯数字级订正，13 处，审查轮已给出精确 from→to）：①docs/开发手册/ai/neural_network/core/intraop_scheduler.md §4 API 表 12 行号漏随头文件 +6 传播（:147→153、:161→167、:169→175、:174→180、:192→198、:195→201、:198→204、:203→209、:211→217、:261→267、:264→270、:278→284）；②docs/开发手册/ai/neural_network/inference/inference_engine.md §5.7 L303 peak_blocks=19→与所引 fix_test_parallel_inference.log 一致并注明轮间波动。属 13 个数字的机械订正、无逻辑改动，派子代理成本高于收益，故父会话直接改；改后由修复审查轮子代理定点复核闭环。E3 六处既有不精确与 T5 既定行号清扫重叠，留 T5 合并修。
- [2026-11-05T14:42:49.387Z] 父会话执行 T4d 修复批 git 提交（C9「每任务一次提交、只暂存本任务路径」，用户既往裁定提交在父会话做）：暂存 11 路径 = 修复轮 10 路径（src/AI/neural_network/core/intraop_scheduler.cpp、include/AI/neural_network/core/intraop_scheduler.h、tests/ai/neural_network/{test_intraop_scheduler,test_intra_op_parallel}.cpp、手册 6 篇 {core/intraop_scheduler,core/intraop_parallel,inference/inference_engine,operators/conv2d_operator,operators/pooling_operator,operators/concat_operator}.md）+ CONTEXT.md（用户 2026-11-05 裁定「并入 T4d 修复批」的 gemm 缺陷登记条目）。质量链已闭环：修复轮→修复审查轮（7/8 过、E1/E2 手册 13 处数字）→父会话订正→定点复核闭环通过。提交前将 git status 全列归类，红线（rhi 6 M+tests/rhi+docs/开发手册/rhi+docs/compose+opengl）一律排除。
- [2026-11-06T07:35:21.298Z] 把上一会话 T4d 收口结果补记为方案 R16（①修复链与两笔提交 6d17b484/8b90b68e；②硬门终态=修后 −5.1% 挂起及用户裁定；③§6 T5 涉及范围两处路径不存在的勘误；④E3 六处行号并入 T5 清扫）——方案文件 docs/compose/plans/** 按 workflow 只能由父会话维护，无子代理通道，故本次由父会话直接编辑方案 §9。
- [2026-11-06T12:25:48.166Z] 用户指令「rhi 相关文件早就闭合了，一起交了吧」——把用户并行 rhi 批次（opengl 5 头、tests/rhi 2 项、docs/开发手册/rhi/ 整目录、CONTEXT.md、README.md）由父会话执行一笔 git 提交。git 提交按既往裁定只能父会话做（子代理禁 git add/commit），且提交前需只读核对 diff 归类（CONTEXT/README 是否 rhi 相关），属父会话职责，无法派发子代理。
- [2026-11-07T06:28:51.637Z] 方案 §1 C3 原文仍是张量口径（「V2 与 V1 同输入结果浮点差 ≤1e-5」），与用户裁定 R15③/R17④ 的结果级收口（框集合一致 + box/conf ≤1e-5，原始张量差仅登记不设门）冲突；需在 §1 C3 行加一行修订指引指向 R15③/R17④，否则后续会话按原文执行会再次把原始张量差当门。方案文件按 workflow 只能父会话维护，无子代理通道，故由父会话直接编辑这一处。
- [2026-11-07T10:51:23.392Z] 本会话产生四项需入方案的裁定与事实：①开工三裁定（C1 遥测=结构性证明不插桩、640 正式采样不跑、ctest 维持对应集）；②归因发现 bench --device rhi 从未接线（历史「DX12 读数」实为 CPU）及用户「先接线 DX12 再复测」裁定、崩溃诊断与按用户四条约束（不泄露/不自制线程池/不魔改 runtime）完成的退出期崩溃修复；③**新任务 T7**（run_yolov8.cpp 支持 V2 引擎 + 运行统计，承接性能观察面）与**用户裁定 v1/v2 性能模块（bench 2.5× 正式复测）暂时挂起、由 T7 承接**——这改变了方案原定的最终验收关口，必须写进 §9 修订记录并在 §6 登记 T7，否则后续会话仍会按原方案去跑 2.5× 复测。方案文件按 workflow 只能父会话维护，无子代理通道，故由父会话直接编辑。
- [2026-11-07T10:55:49.702Z] 方案 §9 需追加 R18：记录本会话开工三裁定（C1=结构性证明、640 不跑、ctest 维持对应集）、C3 断言收口与手册清扫闭环、归因发现 bench 从未接线（历史 DX12 读数实为 CPU）与退出期崩溃根因及按用户四条约束的修复、新任务 T7 登记、以及**性能模块（bench 2.5× 正式复测）挂起改由 T7 承接**这一验收关口变更。不写入的话，后续会话会按 R17⑤ 去执行已挂起的 2.5× 复测。方案文件按 workflow 只能父会话维护（longrun plan/note 限父会话），无法派发；上一次 note 后的两次编辑（§6 T7 段、本条 R18）均属同一任务登记动作的延续。
- [2026-11-07T14:24:36.456Z] 收尾轮方案 §9 需追加 R19：①T7 质量轮 PASS（3 条 minor 备注留档）；②流水线诊断根因（载体 3 槽 0 缓冲令牌环 + 相位聚簇 + 73% 丢弃）与用户裁定「修复落载体侧错峰派发」；③错峰修复+审查闭环（探针 max gap 433→~200ms、9/9 含新时间线 T9、C4 不变量全保持）；④用户裁定「吞吐稳态 −2~4% 有条件接受、不回滚、bootstrap 450ms 先验保留」与「2 minor（TOC 锖、§8 措辞）留档不修」；⑤收尾授权（含删除 docs/compose/checkpoints 全部移交载体）。这些是收尾后唯一持久台账（载体将被删），必须进方案。方案文件按 workflow 只能父会话维护；收尾轮的 README/CONTEXT 更新与删除/提交属 workflow 明确的父会话职责，另行处理。
- [2026-11-07T14:29:20.737Z] 收尾轮的 git 提交与删除操作必须由父会话执行：既定规则「子代理禁 git add/commit」，workflow 收尾序列（提交只暂存基线外本次路径、删除移交载体与任务期临时产物）本就是父会话职责；用户已明确授权收尾轮（含删除 docs/compose/checkpoints）。本笔为 T5 收尾批提交（11 路径已核对暂存，红线 CONTEXT/README/docs-compose/t9-handoff 排除在外），后续还有 T7 批与 README/CONTEXT 台账批两笔提交及删除操作，均属同一收尾授权序列。
- [2026-11-07T14:44:49.387Z] 收尾轮第 3 笔 git 提交（README.md + CONTEXT.md 台账，内容为收尾子代理按既有风格追加、git diff 自证只增不改）——子代理禁 git add/commit，提交留父会话；属用户已授权的收尾序列（与前两笔 3029a6d4/11dc0205 同一授权），暂存仅此两路径、排除用户并行的 docs/compose/plans/2026-10-27-t9-handoff-prompt.md。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- T0a-onnx-fallback-done-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T0a-onnx-fallback-done-实现轮.md
- T0b-asset-skip-done-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T0b-asset-skip-done-实现轮.md

## 9. 修订记录

- 2026-11-01（R1，用户评审）：T4 拆为 T4a/T4b；C1 由"文件冻结"放宽为"行为锚定，允许重构"；解码确定不移出调用线程；GL 本期不做并行、V2 退化为 V1；旧 onnx 兼容明确不做（旧件仅测试用）；帧间错位来源更正为相机取帧周期。
- 2026-11-01（R2，GL 诊断第一轮）：否证"推理链不回收"（推理每算子 `retire_all` 全量退役）；初判 100% 为采样退化值；新增 C11（读数可信可归因）与 C12（适配器显式且一致）；T6 改为"取证 → 修枚举与采样 → 补测与池加锁 → V2 退化"。
- 2026-11-01（R3，GL 诊断第二轮 + 用户实测 356MB）：改判为 GL 无选卡能力落核显、无 NVX 走 DXGI、分母取动态 Budget ⇒ 早触发溢出且自激振荡。
- 2026-11-01（R5，用户裁定，实施期）：**测试分级**——实现轮/质量轮只跑定向单测，不做完整重型探针与全量 ctest，全量留给最终质量轮一次；**T6 挂起**——GL 侧为预存缺陷（只保证过 DX12 正确性，GL 从未做正确性测试），本轮不实现不验收，串行段收缩为 T1→T2→T3→T4a→T4b→T5；**C7 口径**随之改为"与基线红名单比对、不得新增红"，基线红名单须经用户裁定。
- 2026-11-02（R6，用户裁定，T4a 派发前）：五条口径落定——(1) **GPU 时段**：当前环境 RTX 5060 独占，允许跑与本任务对应的单元测试，**不允许全量探针**；(2) **适配器绑定**：确认现有约定（只钉 RTX 5060、NvOptimusEnablement 仅在 demo 可执行 TU 不进库、基准必打印适配器名 + 驱动版本、GPU 用例串行且结束即回收）；(3) **基线红名单**：3 个红留到最终质量轮与实测一并定性，现在不豁免；(4) **A 项入库**：`run_yolov8.cpp` 官方 onnx 直读回退单列 commit 入库并修三隐患 → 新增 T0a；(5) **资产缺失 = 绿灯**：本期统一改用 CTest `SKIP_RETURN_CODE`（另加 `MYLIB_REQUIRE_ASSETS` 严格模式）→ 新增 T0b。串行段扩为 T0a → T0b → T4a → T4b → T5（T1–T3 已收口）。
- 2026-11-01（R4，用户实测初始化日志）：**推翻 R3 的"落核显"**——`GL_RENDERER = NVIDIA GeForce RTX 5060 Laptop GPU`，上下文在独显；356MB 与 AMD 610M 专用显存（334/483MB）吻合 ⇒ 分母取自**非上下文适配器**。C11 改为"分母物理容量 + 按 LUID 绑定 GL 上下文"；C12 改为"显存/适配器日志必须能自证"；新增基线行"生产后端顺序 DX12→GL→CPU"，性能验收以 DX12 为主战场；T6 改为五步（取证补打容量 → 口径与 LUID → 修错枚举 → 补测与退化 → GL/DX12 一致性告警）。
- 2026-11-02（R7，用户裁定，T4a 收口前）：**T4a 的 CPU 档 2.5× 按实测 2.27× 准许通过，但该 2.27× 跑的是合成小图（参数 18200），用户要求派修复轮改用真实 yolov8n 补测后再议**。裁定与要求：(1) 2.27× 本身可接受，理由「CPU 到 2.27 没问题，准许（这才 T4a，T4b 也有提速）」；(2) **必须补真实 yolov8n 档实测**——用 `examples/yolov8_demo/res/models/yolov8n-office-old/` 配对产物（onnx + config）与 `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 官方直出两条路径，给出两臂吞吐与单帧延迟；(3) **2.5× 的正式验收后移到最终质量轮（T4b/T5 之后、DX12 主战场）**——断言不放宽，只推迟判定期；(4) 单帧「V2 不劣于 V1」须以正式采样协议判定（预热丢弃、≥200 帧、3 轮取中位数、在途 1 单独成档），T4a 阶段测得的 1.065×（V2 慢 6.5%，6 帧样本）与 0.942×（40 帧在途 3）只作初步观察，不作结论；(5) 合成图档保留作对照，但结论以真实模型档为准。CPU 档合成图实测明细（留档）：real 档（间隔 3ms、在途 3、40 帧）V1 59.34fps → V2 134.70fps = 2.27×；zero 档 1.797×（仅下限观察）；理论上限约 2.57×（3 帧 + 每算子守卫独占，n/(1+(n-1)/m)）。
- 2026-11-02（R8，用户裁定，T4a 修复轮进行中）：**真实模型档的主力路径改用 T3 识别器（官方直出 onnx 直读）**。即主路径为 `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` → `versioning::onnx::load_ultralytics_onnx` 识别 → 库内融合形态 → `engine->load`；`examples/yolov8_demo/res/models/yolov8n-office-old/` 的 onnx + config 配对产物**降为对照/回归档**，不再作为主基准与主用例的载入路径。该口径适用于后续全部真实模型基准与用例（T4b / T5 / 最终质量轮）。当前修复轮（a32857c9）不追加要求、不改指令；其产出在下一轮按本口径调整为主 T3 识别器档 + 次配对档。
- 2026-11-02（R9，用户裁定，T4a 修复轮终段）：三条收窄——(1) **CPU 推理侧绝对性能慢已由用户确认属既定事实**，CPU 提速另行排期，**不在本期任务内**（实测本机 CPU：配对图 @640 约 2637ms/帧、@320 约 651ms、@160 约 167ms，随像素近线性）；(2) **性能主战场是 DX12，排期在 T5，不属于 T4a 职责**；(3) **T4a 修复轮的唯一验收点收窄为「CPU 加速比（V2/V1 吞吐比）断言正确」**——真实模型档在途 3 的吞吐比断言判读必须稳，阈值不得动。真实 yolov8n 实测（CPU=AMD Ryzen 9 9955HX 16C/32T、AVX-512、池 32 线程、V2 帧并发上限 4、intraop 自动、interop 开、每轮 200 帧 × 3 轮取中位数）：配对图 @160 在途 3 real 档 V1 5.97fps → V2 17.23fps = **2.883× ≥2.5 PASS**（逐轮 2.882/2.881/2.885）；官方直出 @160 = 2.878×（逐轮 2.883/2.763/2.890；未加轮内预热时的 2.502× 是「每轮重建引擎」的冷启动伪趋势，预热后消失）；合成对照 @96 = 2.353×；配对图 @640 少帧诊断 = 2.486×。**单帧延迟档 @160 在途 1：V1 167.08ms → V2 174.13ms = 1.042×（V2 慢 4.2%；`--intraop 1` 复测 1.001 ⇒ 全部来自 intra-op 池提交开销，非固有退化）**，作为已知观测留档——其正式判定随 CPU 提速排期与最终质量轮（DX12 主战场）处理，本轮不作为阻塞项；断言本身保留、不放宽。
- 2026-11-02（R10，用户裁定，T5 要求新增）：**DX12 必须检测是否开着 DX 调试层**——调试层会多出 2–3 倍性能开销。落实口径：(1) DX12 初始化日志与基准 `[BENCH-ENV]` 行各打印一行调试层状态，探测方式为 `D3D12GetDebugInterface`（`ID3D12Debug`/`ID3D12Debug1`）+ 设备 `QueryInterface(ID3D12InfoQueue)`；(2) **调试层开启时性能断言不得作为结论**——标注「测量无效（带调试层）」并跳过 2.5× 与单帧断言，禁止拿带调试层的数字与不带调试层的 V1 基线比；(3) 手册 `docs/开发手册/rhi/command_queue.md` 与 inference 的 DX12 章节记录该口径（T6 已挂起，故写 T5 侧手册）。已并入 §6 的 T5 质量门。
- 2026-11-02（R11，用户补充，针对 R10）：**V1 基线也可能是在调试层开启状态下采集的**，所以不能只校验 V2 一侧。定判：性能比较必须是「**同状态下的两臂**」——基准在同一进程内以同一调试层状态分别测 V1 与 V2，逐臂打印状态字段并断言两臂一致；无同状态证据（或状态为 ON）时，2.5× 与单帧断言一律**不判**，两臂数字同时作废，须关闭调试层后**重采 V1 基线**再判。禁止出现「V1 带调试层 / V2 不带」或反过来的跨状态比值。T5 派发时须把本条的探测与断言实现并入基准的 `[BENCH-ENV]` 与断言段。
- 2026-11-02（R12，用户裁定，T4a 收口）：**T4a 第 2 修复轮后的加速比读数（200 帧×3 轮：V1 6.95fps / V2 14.95fps = 2.151×，复测 2.173×）暂时按环境问题归置，不作为回归判定**。依据（实施者 A/B 三组，同晚同机 office@160、60 帧×3 轮）：去掉 router 互斥 → V2 14.57fps；改回「先跑完全部 V1 轮次」旧顺序 → 14.93fps；加锁 + 逐轮交替 → 14.63–15.42fps ⇒ **锁与轮次交替均无可测开销**。同晚 V1 读数在 4.12–6.95fps 间漂 69%、V1 帧均 166.7ms→143.0ms（快 15%）、V2 慢 13%；基准期间后台 DSH/Trae/Starward 共耗约 175 CPU 秒；21:34 用同一命令测得 2.883×。**处置**：(1) 2.5× 的正式验收仍留最终质量轮，届时须在**安静窗口**（关闭后台占用）用同一命令重测，V1 锚点应回到 ~5.98fps / 166.7ms；(2) 今后一切性能读数引用必须带日期与机器负载说明，**禁止跨窗口比较**；(3) 已订正 R9 的记数偏差（2.886→2.883、1.061→1.042、2.490→2.486），以检查点与盘上日志为准。**另记遗留**：`parallel_inference_engine.md §8` 称「RHI 下帧内 inter-op 关闭」，但代码 `:570-572` 的 use_interop 只判 enable_interop/pool_ready/in_pool，**RHI 下并未关闭**——该文档/实现不一致归入 T5 处理（要么在 RHI 下真的关闭并计数，要么改文档），T4a 不修。C1 的「提交次数/读回次数遥测断言」仍无用例（不改 V1 代码即无插桩点），登记为最终质量轮前的遗留项。
- 2026-11-03（R13，用户裁定，T4c 实现轮进行中）：**V1 缺省吃算子内并行红利（修订 C1）**。用户澄清的红利结构：推理侧两段 = 推理器 + 网络——V1 = 串行「异步」推理器（单 worker、在途 1、一次一图）+ 后串行网络，其应得红利为**网络内分块加速 = 算子内并行**（标准 CPU 推理策略）；V2 = 3 帧并行推理器 + 后并行能力网络，除算子内 + 帧内 inter-op 外**额外**吃帧间流水线。现状（2026-11-03 实测）：线程局部 hint 仅 V2 设置（`parallel_inference_engine.cpp:217/:315`），V1 全部算子单线程、三份红利一份未吃。裁定：(1) V1 生产路径**缺省**开启算子内并行，宽度由 T4c 决策器统一给出（V1 在 predict 路径设线程局部 hint）；三处强制同步锚点（逐算子 submit_and_wait、逐次读回、调用线程解码）与输出逐位不变**不动**。(2) **C1 修订**：原「`inference_engine.cpp` 零改动、num_subtasks 缺省 0」改为「三锚点 + 输出逐位一致（memcmp）+ 提交/读回次数不变；允许为算子内并行接线改动 inference_engine.cpp」，仅限接线所需，超出即违规。(3) 实现单列为 **T4d**，串行段变为 T4c → T4d → T5 → 最终质量轮（A 段仍须整段跑完）。(4) 已查证：AsyncInferenceEngine 的 worker 是专用 `std::thread`（`async_inference_engine.cpp:154`），非池任务 ⇒ `in_pool_task` 不会把异步 V1 的算子内并行内联退化，「缺省吃」在生产异步路径成立。(5) T4d 质量门：**@160 real 档 V1 读数实测不变**（由 T4c 的「@160 小块判不值得」结论背书 ⇒ 2.5× 分母不动；若变则停下交用户裁定，不许自行调断言）；V1/V2 输出逐位一致；三锚点 file:line 不动；同步与异步两路径都实测吃到（@320/@640 档决策器统计 parallel_calls>0 且 V1 变快属预期）；@320/@640 V1 提速不计回归。(6) T4c 质量轮的追加内容点相应落实为：核对红利结构现状——V2 三红利（算子内/帧内 inter-op/帧间流水线）未被 T4c 决策器误伤、V1 此时尚未接入且 T4c 对 V1 零影响，完整「V1/V2 都吃到」的验收落在 T4d 质量轮与最终质量轮。
- 2026-11-05（R14，用户裁定，T4d 质量轮收口）：①T4d 干净窗口两段重采**通过**（18:50–19:04 负载 ≤8%，real V1 6.94→6.96 fps、p50 145.77→145.73ms、latency 6.96→6.94，|Δ|≤1.4%<±2%；ctest 8/8 两轮；计数 7→9/14→15 独立复算），11-04 的 −25.3% 跌落**确定归窗口污染**（runtime 标定进程重叠 215s），硬门关闭；T4d 已提交 `6d17b484`（4 路径 367+/8−：3 任务 + inference_engine.md 手册）。②C3 真实图 `output_max_abs_diff` 在 **HEAD 基线即 >1e-5**（今日 seg1=1.717e-05、11-04=1.907e-05；框集合一致、box 坐标 ≤1.8e-07、合成档 @320 逐位 0 均过；改后读数 11-04=2.289e-05 vs 05-05=0.000e+00 不一致 ⇒ 路径依赖）——用户否掉「登记为既有问题」，**派只读诊断轮查 V1 串行路径 vs V2/块化路径数值差来源**（任务名 T4d-c3-parity-diag），查清后再定修或收口。③用户告知 **runtime 收工、后续无冲突** ⇒ T5 对 `include/rhi/buffer_pool.h` 按无冲突推进；提交仍守 C9，buffer_pool.h 若同时含用户与 T5 两拨改动，先分离核对再暂存。
- 2026-11-05（R15，用户裁定，C3 诊断轮后；同时修正 R14①）：①**R14① 归因作废**——诊断轮证实 11-05 质量轮的「硬门通过 / 改后=0.000e+00 / 19:06 ctest 复测」全部基于**陈旧二进制**（Copy-Item 还原保留旧 mtime ⇒ MSBuild up-to-date 不重编；铁证=重建前 `test_parallel_inference.exe` 仅 7 用例无 t8/t9），「未复现」反证无效；真二进制下 @160 V1 硬门**未通过**：real 6.94→5.15 fps（−25.8%）、p50 145.77→196.6ms（+35%），两跑自重复 ≤0.12%、heavy=0，与 11-04 的 −25.3%/+34% 幅度吻合 ⇒ **11-04 跌落是真实退步，非窗口污染**。②硬门处置=**B**：修 in_pool 绕闸机制——`intraop_scheduler.cpp` 的 `nominal_width_context`（约 :256-260/:498-507）不得绕过负载/grain/加速比闸门，池内并行执行不可用即应回原串行路径（R13-(1)「宽度由决策器统一给出」对池内同样成立）；修后**背靠背两段**重采取证；顺带代码级论证生产 V1（同步直调、AsyncInferenceEngine 专用线程）@160 走真闸门不受影响。③C3 处置=**a（收口结果级，不改 gemm）**：判「框集合一致 + box/conf ≤1e-5」（实测全部 ≤1.788e-07）；原始张量差（1.6~5.5e-5、合成@640 达 0.26）定性为「两臂块划分不一致时 gemm N 余数标量路径两次舍入 vs 微核 FMA 链一次收缩的固有 ULP 差」（`gemm.h:639-671` × `conv2d_operator.cpp:179` vs `:418` N 不同 × 两臂 hint 32/8），**两臂等宽 ⇒ 0.000e+00 为可复现充分决定性实验**；gemm_mt M 切块位级成立（MYLIB_GEMM_MT=0 读数不变）、pooling/concat/c2f/sppf 无块路径无贡献。④防复发规程入册：**任何文件还原后必须删对应 obj（或 touch 源）→ build 工具重建 → 行为自证（用例数/特有打印行/CL tlog 时刻），三步齐全才算二进制与工作区一致**；证据目录 `build/_stale_t4d_obj_backup/` 留存勿回滚。
- 2026-11-05（R16，接续会话补记，归档上会话 T4d 收口结果与 T5 范围勘误）：①**T4d 全链收口**——实现批 `6d17b484`（4 路径 367+/8−：inference_engine.cpp predict 接线 2 hunk + test_parallel_inference T8/T9 + test_async_inference T6 + inference_engine.md 手册）+ 修复批 `8b90b68e`（11 路径 287+/8−：intraop_scheduler.{h,cpp} ②a 池内第一道闸回原路径、2 个测试断言跟随意图改写、6 篇手册同步、CONTEXT.md gemm 缺陷登记），质量链=质量轮→C3 诊断质量轮→修复轮→修复审查轮→E1/E2 订正→定点复核闭环（载体 docs/compose/checkpoints/T4d-T4d-v1-intraop/ 与 T4d-T4d-c3-parity-diag/）。②**硬门终态=修后背靠背 A/B @160 real V1 吞吐 0.949（−5.1%）挂起**（p50 +1.27% 带内、latency 档与 @320 四项全带内）；用户裁定：问题未知、不再背靠背复采、runtime 线程池不成熟的猜测仅记录不排查，留最终质量轮或专项处置；C3 已按 R15③ 收口结果级（框集合一致 + box/conf ≤1.788e-07）。③**方案 §6 T5 涉及范围两处路径不存在（勘误，照抄会写错文件）**：`include/AI/neural_network/compute/compute_shader.h` → 实际为 `include/rhi/compute_shader.h`（类 rhi::compute_shader_dispatcher，头内联）；手册 `docs/开发手册/ai/neural_network/compute/compute_shader.md` → 实际为 `docs/开发手册/rhi/compute_shader.md`。④**E3 六处行号/区间不精确并入 T5 文档清扫**（修复审查轮登记的 conv2d_operator.md:290/:293、pooling_operator.md:303、concat_operator.md:211-212、4 篇 intraop_parallel.cpp:116-127，实核值见 2026-11-05 交接词 §4 G 表）。
- 2026-11-06（R17，用户裁定，最终质量轮收口；本会话移交）：①**T5 全链收口并提交**——实现轮→质量轮（P1 fence 等待事件缺 thread_local、P2 手册行号）→修复轮→修复审查轮闭环，提交 `6a664f89`（18 路径 1584+/379−，buffer_pool.h 含用户 atomic 底子经分离核对随 T5 入库）；用户 rhi 批经其裁定「早就闭合一起交」另行提交 `d3315a63`（129 路径：opengl 5 头 + tests/rhi 2 项 + rhi 手册整目录）。②**最终质量轮总判未通过**（检查点 %TEMP%\dsh-checkpoints\T5-final-quality-质量轮.md，窗口 2026-11-06 20:35–23:05，HEAD 全程 d3315a63）；执行口径经用户现场两次变更：全量 ALL_BUILD/全量 ctest 收缩为「对应集」（neural 111 + rhi 19 + 红名单目标）、**本轮 V1/V2 读数只作参考不作基线**。③**红名单裁定**：基线 4 复现照登（test_yolov8/test_yolov8_memory/test_yolov8_wgeo_monitor_probe/test_gpu_cpu_benchmark_dx12）、1 未复现（test_onnx_standard_export 本轮绿）；**3 个基线外新红全部纳入基线红名单留档、本任务不修**（test_ultralytics_recognizer raw_diff 1.907e-05、test_rhi_dx12 HLSL X3000、test_gpu_cpu_benchmark 非 dx12 同 NDJSON 根因）；3 个无法编译旧目标（test_neural_network_core C2259 / test_operator_registry LNK2001 glew / test_config_parser LNK2001 dx12 register_backend，均 10-07 前既有）按用户「用完不维护」口径只报告不修。④**C3 断言按 R15③ 收口到结果级**（用户选定）：test_ultralytics_recognizer.cpp:420 与 bench c3_output_diff 断言改为「框集合一致 + box/conf ≤1e-5」，原始张量差继续登记 CONTEXT gemm 缺陷条目——**执行留修复轮（移交下一会话）**。⑤**2.5× 正式判定推迟到下一会话**（用户裁定）：本轮参考读数 real 2.185×、latency e2e p50 比 0.970 PASS、两臂调试层 OFF 状态门通过、22:15 负载 11.2% 非安静窗口；复测前须先归因 run_yolov8 DX12 ~24fps vs bench @640 V1 0.44/V2 0.96fps（25–50×）与 bench v2_interop=0 vs test interop_tasks=100 两处矛盾。⑥**手册清扫（10 漂移 D1–D10 + 2 缺口：buffer_pool.md 无 epoch 章、dx12_context.md 未同步 T5 三处）推迟到下一会话**（用户：「移交会话，今天太晚了」）。⑦挂起项：−5.1% 维持挂起（照登）；**C1 遥测（结构性证明 vs 插桩）与 640 采样（跑 vs 不跑）用户出现互斥双选 ⇒ 记为未定，下一会话开工前须再确认**；C3 遗留两项（confidence 单列探针、gemm 余数 FMA 化）留专项。⑧红利结构终验通过：V1 算子内（T8 parallel_calls>0、T9 memcmp 0）+ V2 四红利（batch_tail=24≈帧数、serial_frames=0、peak_frames=3、interop_tasks=100、三臂差 0、epoch 无 use-after-recycle）；用例计数 104→114 只增不减。
- 2026-11-07（R18，用户裁定，接续会话执行期）：①**开工三裁定**：C1 遥测=**结构性证明**（不插桩，以 inference_engine.cpp 零 diff + 三锚点 file:line 不动 + V1 用例全绿作论证）；640 正式采样=**不跑**；ctest=**维持对应集**（不恢复全量）。②**C3 断言两处已按 R15③/R17④ 收口**（test_ultralytics_recognizer.cpp:420 只留 NaN 健全性门、bench parity_ok 删张量门改结果级），recognizer 5/5 绿、修复审查轮 A 项闭环；同类候选断言（test_parallel_inference:413、test_v2_dx12_parallel 五处等）不在裁定范围、当前全绿不动。③**手册清扫 D1–D12 完成**：26+3 处行号、D11 buffer_pool.md epoch 章、D12 dx12_context.md T5 三处同步、C3 口径句，strict 引用 102→134 全过 0 残留，审查轮 B 项闭环。④**归因两矛盾闭合**（T5-perf-attribution）：bench `--device rhi` **从未接线**（make_engine 不调 set_device、缺省 CPU，bench:166 自注「本轮不跑 GPU」）⇒ 历史全部「DX12 读数」实为 CPU @640（2307ms≈CPU 2637ms），与用户 DX12 观察 0.2s/框（24fps=相机刷新）不可比；`v2_interop=0` 属计数口径（official 图近链式无 fan-out、恒不触发「同时就绪≥2 投池」计数），非故障非丢并行。用户裁定「先接线 DX12 再复测」⇒ bench 两臂 set_device(RHI)+逐臂 device 自证+设备不一致即「测量无效」门落地（T5-bench-device-wire，审查轮 C 项闭环）。⑤**接线暴露退出期崩溃并修复**：0xC0000005 实为**退出期静态析构崩溃**（stdout 全缓冲丢尾造成「运行中崩」假象）；根因=MSVC 主线程 thread_local 析构早于 atexit ⇒ `~compute_context→shutdown→local_binding_table().erase` 访问已销毁表（compute_shader.h:181/:1686-1689）；修复按用户四条约束执行——**放弃「永不销毁」**（worker 线程表无释放钩子=新增泄漏）、表存储原样零泄漏、析构路径 `shutdown(false)` 完全不取本线程 TLS（显式运行期调用语义逐字保留）、**不自制线程池、不碰 runtime**；7 场景退出码全 0、RHI 短跑正常产出 [BENCH-VERDICT]（逐臂 device=RHI、c3 结果级 PASS）、两组定向 ctest 绿（修复审查轮在途）。⑥**新任务 T7**：run_yolov8.cpp 支持 V2 引擎+运行统计（§6 已登记）；**v1/v2 性能模块（bench 2.5× 正式复测）暂时挂起、由 T7 承接**——原最终质量轮的 2.5× 关口本轮不再执行。⑦DX12 短跑参考读数（18:33–18:37、负载 16–20%，仅记录禁跨窗相减）：tp 1.248–1.387（<2.5 FAIL）、lat 1.094–1.108（>1.0 FAIL）、c3 结果级 PASS、调试层 OFF——正式判定随性能模块挂起。
- 2026-11-07（R19，用户裁定，T7 与收尾轮）：①**T7 质量轮 PASS**（V1 零变化逐项闭环含 frame_id 自增无消费者、V2 分支/C2/统计/T0a 四组合/相对 include 全过；3 条非阻断备注 F1 注释失实、F2 启动日志易误读、F3 V2 窗口 FPS 口径边界——**留档不修**）。②**V2 卡顿归因**（T7-v2-pipeline-diag）：非组屏障——载体 AsyncParallelEngine 是「3 执行槽、0 排队缓冲」令牌环（并发=max_inflight），相机节拍≪服务时间时满载丢弃（探针 73.2%）+ 三车道相位被首轮准入钉死并守恒 ⇒ 完成聚成 3 连发(30–125ms)+296–401ms 空窗、周期≈470ms；用例/ bench 全为计数与顺序断言、无时间线属性（结构性盲区）。③用户裁定**修复落载体侧错峰派发**（不超 3 在途、C4 字面不动、对所有生产者生效）→ T7-v2-pipeline-fix+审查闭环：派发间隔下限=滚动 EMA(service)/max_inflight、bootstrap 450ms 先验（首帧立即派发、首帧完成即换真值）、条件变量事件驱动；探针 max gap 433/401→189–289ms（p95 420→185–196）、间隔≈150–158ms、C4 全不变量保持、test_async_parallel 9/9（新增 T9 时间线用例 [75,300]ms 边界 6 连跑无 flaky）、手册 §8+平移同步。④**吞吐裁定**：剔首 2s 稳态修后比修前/基线低约 2–4%（真实小幅容量损失，≤0.25fps，非截断）——用户裁定「**有条件接受**」，不回滚、bootstrap 先验保留；2 个 minor（async_parallel_engine.md:18 TOC 锚差一连字符、§8「容量两版等价」措辞与实测不符）**留档不修**。⑤**收尾授权**（用户 2026-11-07）：全部修复链闭环后直接进收尾轮——更新 README/CONTEXT/里程碑、**删除 docs/compose/checkpoints/ 全部移交载体**、build/ 与 include/debug/ 任务期临时产物清单核对后清理、按批提交、总汇报；不再另行请示。

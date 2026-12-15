# T1-observability-metrics-实现轮

生成时间：2026-11-08T01:43:17.486Z

## 本轮目标
补全 demo 退出观测面（ParallelInferenceEngine::stats() 与 core::get_intraop_sched_stats() 全字段）并修正 note_take_ 的指标口径（fps=(N-1)/(t_last-t_first)、三行分立、V2 排干帧如实计入 delivered/completed），为 T2–T5 提供唯一量尺。零行为变更、库层零改动。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:45-49 — 新增两个库公共头 include（core/intraop_scheduler.h、inference/parallel_inference_engine.h）：前者提供 get_intraop_sched_stats 与 intraop_sched_stats/intraop_reject/intraop_op_kind，后者提供 ParallelInferenceEngine::stats() 的真实字段类型。均为只读引入，不改库。
- examples/yolov8_demo/run_yolov8.cpp:600-610 — DemoAsyncLayer 构造处，在把 unique_ptr 移交 AsyncParallelEngine 之前记下 ParallelInferenceEngine* 裸指针（v2_engine_）：AsyncParallelEngine 不暴露被接管的引擎，而 ParallelInferenceEngine::stats() 是判定闸门的唯一量尺。工厂对 InferRev::V2 恒返回该类型（inference_factory.cpp:27），静态转型即可、无需 RTTI；所有权仍在 v2_，退出打印早于析构。
- examples/yolov8_demo/run_yolov8.cpp:716-718 — 新增 public 访问器 v2_engine()（仅 V2 非空）。
- examples/yolov8_demo/run_yolov8.cpp:656-680 — T1 第 4 件：V2 排干路径改为对每个被取走的结果各调一次 note_take_，再保留最新一帧返回。旧实现只在排干结束后对 latest 记一次，导致窗口帧数 = 「显示刷新次数」（系统性低估吞吐分子），与 V1 交付口径不同源。
- examples/yolov8_demo/run_yolov8.cpp:720-740 — 新增 percentile()（线性插值分位，空表返回 0.0）与 mean_of()（空表返回 0.0）两个纯函数 helper，保证 N<2 时不出 inf/NaN。
- examples/yolov8_demo/run_yolov8.cpp:753-830 — 重写 note_take_ 指标记账与打印：① fps 改 (N-1)/(t_last-t_first)（win_begin_ = 首帧取回时刻，now = 末帧取回，win_s 即 N-1 个间隔），消除 N/(N-1) 系统性高估；② rate_ok=(N>=2 && win_s>0) 才出比率，否则 fps_buf 写「样本不足」；③ 新增 win_lat_ms_/win_fwd_ms_ 两个样本窗收集 submit→take 与 elapsed_ms；④ 三行分立（V2 分支）：吞吐（交付帧数/取回墙钟秒）、单帧前向（elapsed_ms 均值+p50/p95，不含入队等待）、感知延迟（submit→take 均值+p50/p95，含入队等待+letterbox+前向+解码），标签写明单位与含义；⑤ V1 分支保持改前同一格式串、同一参数表、同一行数，仅 fps 数值按新口径修正（父子会话裁定「修正口径本身就是 T1 交付物」）。均值为兼容旧口径保留「累加/窗口帧数」算法，故 V1 除 fps 外每个数值位级不变。
- examples/yolov8_demo/run_yolov8.cpp:836-846 — 新增窗口样本容器 win_lat_ms_/win_fwd_ms_ 并移除了计划中的 win_last_tp_（fps 分母直接用 win_begin_..now，无冗余状态）。
- examples/yolov8_demo/run_yolov8.cpp:850-940 — 新增 print_exit_observability(v2_engine, rev) 静态函数：按库头真实字段打印 ParallelInferenceEngine::stats()（frames/frames_failed/peak_concurrent_frames/max_concurrent_frames、node_executions/interop_node_tasks/inline_node_executions/peak_nodes_in_flight/gpu_handoffs、guard_contentions/interop_degraded_frames/intraop_degraded_nodes/serial_frames、intraop_subtasks/max_inflight_hint）；V1 分支只打一行「未启用…故不打印 0 冒充」，绝不用假 0 冒充实测值。随后打印 get_intraop_sched_stats()：decisions/parallel_calls/rejected_calls/rejected_degraded/peak_blocks/peak_width_budget；reject_reason[] 逐原因各一行（9 类全分布，名称取自库 intraop_reject_name）；speedup_mean[] 按 op-kind 分别打印（conv2d/pooling/concat）；滑窗 speedup_samples/unit_samples/overhead_ns/overhead_samples/load_mean/load_instant/load_samples；load_effective 因结构体无该聚合字段，按 decide_intraop 同式（瞬时>=均值取 ceil(均值)，否则取瞬时）复算并在行内明标「复算值，非结构体字段」；last_reject/last_blocks/last_work_units/last_serial_ns/last_save_ns。
- examples/yolov8_demo/run_yolov8.cpp:1342-1345 — 在既有 V2 在途层退出统计之后调用 print_exit_observability(async_engine.v2_engine(), app_cfg.infer_rev)，两分支都进入（V1 只新增「未启用」一行 + 核心层 intraop 快照）。

## 关键决策
- 口径冲突裁定（父会话批准，采纳保守解）：T1 第 3 条要求「窗口打印扩为三行」与「V1 输出逐行一致」不能同时满足，因窗口打印在 V1/V2 共用的 note_take_ 内。裁定结果：三行细分只给 V2 分支；V1 保持改前一行、同一格式串、同一参数表、同一行数，仅 fps 数值按新口径修正。理由：方案 T1 质量门原文「同一窗口内平均 ms 与等效 FPS 满足 Little 定律…不再出现 355ms 却 4.5FPS 的自相矛盾」中的 355ms 正是 V1 自己的数字，故「逐行一致」约束的是行的结构与数量，而非那个已知错误数值；修正口径本身就是 T1 要交付的东西。
- 退出统计块归属裁定（父会话补正 B）：T1 质量门「仅新增 exit 统计行」是对 V1 唯一被显式授权的新增形态，故两个分支都进 print_exit_observability。但来源归属严格分开：ParallelInferenceEngine::stats() 是 V2 专有，V1 路径根本不构造该引擎 ⇒ V1 只打一行明确的「未启用（本次走 V1 路径…故不打印 0 冒充）」；core::get_intraop_sched_stats() 是核心层全局快照、V1/V2 共用同一套算子与同一决策器 ⇒ 两分支都照实打印。判定标准：读者能一眼区分「实测真值」与「此路径无该引擎」，不用 0 混淆二者。V1 实测 decisions=1474 确非 0，证明该快照在 V1 下也是真值。
- load_effective 的取法：intraop_sched_stats 结构体（intraop_scheduler.h:233-265）真实字段只有 load_mean / load_instant / load_samples，没有 load_effective 聚合字段（load_effective 仅作为 intraop_decision 的单次决策值存在，intraop_scheduler.cpp:544-546）。按「不臆造字段」要求，如实打印两个真实字段，并按 decide_intraop 同式复算快照值且行内明标「复算值，非结构体字段」，避免质量轮把它误读为库字段。
- V2 引擎指针的获取方式：AsyncParallelEngine 只接管所有权、不暴露内部引擎，故在其构造前用 static_cast 记录裸指针（无需 RTTI，且 /GR 未开启也不受影响）。生命周期安全：唯一所有权在 v2_ 中，退出打印发生在 run_inference 栈上 async_engine 析构之前。
- 均值口径为兼容旧行保留「窗口累加 / 窗口帧数」（未配对到提交时间戳的帧贡献 0），仅分位使用真实配对样本。这样 V1 的「平均」「最新」两列在改动前后位级一致，V1 行的语义变化被限制在 fps 一列。

## 验证方式与结果
构建：由父会话在其会话执行 `cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target run_yolov8`（我这边 build 工具被 never 审批策略拦下、pwsh 被 BUILD-EXEC-GUARD 拦下，无法自编译）。结果：成功，产物 `build\bin\Release\yolov8_demo\run_yolov8.exe`，mtime 2026-11-08 09:34:36，首次编译后源码又有改动、父会话复编后再次刷新。仅既有告警 C4244（来自 include/parser/onnx/onnx_proto.h:169,178 的 to_floats 模板），与本次改动无关；run_yolov8.cpp 本体零 error、零新增告警。

实跑：V1/V2 各一次，同一 exe、同一模型 yolov8n-office、同机（NUMBER_OF_PROCESSORS=32，k_input_size=640），交互菜单驱动（2 配置参数 → 3 选模型 → 1 → 0 返回 → 1 开始推理）。打印未崩、字段全部有值。

【V1 实测】窗口行：`性能 [V1] 窗口 5 帧 | 平均 348.00 ms | 最新 351.93 ms | 等效 3.6 FPS`、`性能 [V1] 窗口 5 帧 | 平均 326.67 ms | 最新 336.59 ms | 等效 3.8 FPS` —— 与改前同一格式串、同一行数，仅 fps 列变化。
V1 退出：「推理循环已退出（submitted=119 accepted=119 dropped_in=104 completed=13 dropped_out=0）」；「V2 引擎统计（ParallelInferenceEngine::stats）: 未启用（…故不打印 0 冒充）」；intraop：decisions=1474 parallel_calls=885 rejected_calls=589 rejected_degraded=0 peak_blocks=32 peak_width_budget=32；reject_reason 全分布 = none 0 / hint_off 0 / env_off 0 / pool_uninit 0 / in_pool_task 0 / grain 182 / load_saturated 0 / not_worthwhile 405 / probe 2；speedup_mean conv2d=2.350 pooling=4.743 concat=0.000；speedup_samples=883 unit_samples=589 overhead_ns=270587.5 overhead_samples=877 load_mean=0.000 load_instant=0 load_samples=1474；load_effective 复算值=0.000；last_reject=grain last_blocks=1 last_work_units=1638400 last_serial_ns=57459.8 last_save_ns=0.0。

【V2 实测】三行窗口：
窗口A「性能 [V2] 窗口吞吐: 交付 3 帧（延迟配对 3 帧） / 取回墙钟 1.072 s = 1.87 帧/s（fps=(N-1)/(t_last-t_first)）」+「单帧前向: 均值 962.79 ms | p50 1205.45 ms | p95 1220.64 ms | 样本 3」+「感知延迟: 均值 991.54 ms | p50 1235.28 ms | p95 1237.39 ms | 样本 3」。
窗口B「窗口吞吐: 交付 5 帧（延迟配对 5 帧） / 取回墙钟 1.039 s = 3.85 帧/s」+「单帧前向: 均值 624.41 ms | p50 542.78 ms | p95 1076.53 ms | 样本 5」+「感知延迟: 均值 677.27 ms | p50 612.78 ms | p95 1116.65 ms | 样本 5」。
V2 退出：「推理循环已退出（submitted=289 accepted=108 dropped_in=245 completed=44 dropped_out=0）」；「V2 在途层退出统计: submitted=289 accepted=108 dropped=245 completed=44 failed=0 delivered=41 dropped_out=0 in_flight=0 peak_in_flight=3 peak_concurrent=3」；「ParallelInferenceEngine::stats 帧级 frames=44 failed=0 peak_concurrent_frames=3 max_concurrent_frames=4」；「节点级 node_executions=1628 interop_node_tasks=0 inline_node_executions=1628 peak_nodes_in_flight=3 gpu_handoffs=1408」；「退化面 guard_contentions=18 interop_degraded_frames=0 intraop_degraded_nodes=0 serial_frames=0」；「并行宽度 intraop_subtasks=8 max_inflight_hint=4」；intraop：decisions=1188 parallel_calls=714 rejected_calls=474 rejected_degraded=0 peak_blocks=8 peak_width_budget=8；reject_reason = none 0 / hint_off 0 / env_off 0 / pool_uninit 0 / in_pool_task 0 / grain 104 / load_saturated 0 / not_worthwhile 368 / probe 2；speedup_mean conv2d=2.606 pooling=4.743 concat=0.000；speedup_samples=712 unit_samples=474 overhead_ns=371475.0 overhead_samples=706 load_mean=1.000 load_instant=0 load_samples=1188；load_effective 复算值=0.000；last_reject=grain last_blocks=1 last_work_units=1638400 last_serial_ns=75491.2。

【口径修正前后对比 — 同一窗口同时算两式】
V1 窗口1：N=5，取回墙钟 win_s=1.111 s（=4/3.6）。旧式 fps=N/win_s=5/1.111=**4.5 FPS**；新式 fps=(N-1)/win_s=4/1.111=**3.6 FPS**。比值 4.5/3.6 = 1.25 = N/(N-1) = 5/4，正是被消除的系统性高估。
V1 窗口2：旧式 5/1.0526=**4.8 FPS**（实际打印旧值会显示 4.8），新式 4/1.0526=**3.8 FPS**；比值同为 1.25。
V2 窗口A：旧式 3/1.072=**2.80 帧/s**，新式 2/1.072=**1.87 帧/s**（比值 3/2=1.5，N=3 窗口高估 50%，与方案 §2 描述的「3 帧窗口高估 50%」完全吻合）。
V2 窗口B：旧式 5/1.039=**4.81 帧/s**，新式 4/1.039=**3.85 帧/s**（比值 1.25）。
Little 定律自洽性：新式下 V2 窗口B 感知延迟 677.27 ms × 3.85 帧/s = 2.61 帧在途（与 peak_in_flight=3 同量级）；V1 窗口1 348.00 ms × 3.6 = 1.25 帧在途，而旧式 348.00 ms × 4.5 = 1.57 帧在途 —— 旧式把只有 4 个取回间隔的窗口按 5 帧除，L=λW 恒等式被破坏，即方案点名的「自相矛盾」。

【V2 排干计数修正的实证】V2 在途层 delivered=41，而窗口打印累计交付帧数与之一致（窗口A 3 + 窗口B 5 …，均按每个被取走的结果计数）；旧实现每个窗口只会按「显示刷新次数」计一次 note_take_，交付 41 帧会被压缩成远小的数字。completed=44、delivered=41、dropped_out=0 三者关系自洽（44 完成 − 41 交付 = 3 帧仍在 delivery_ 队列或因保序未及取走）。

【未实跑项】无。V1/V2 两臂均已真跑并取到真实数值。

## 未完成项
- 无未完成的 T1 交付条目：补观测面（stats 全字段 + reject_reason 全分布 + speedup_mean 按 op-kind + load_effective）、修 fps 口径、三行分立、V2 排干计数四件事全部落地并实跑验证。
- 留待后续任务（非 T1 范围）：intraop_subtasks=8 与 max_inflight_hint=4 证实方案 §0 诊断的「V2 声明宽度 8 而非物理并行度 32」，属 T2 的修复目标；本任务只负责让它可见。
- 留待后续任务：interop_node_tasks=0 / inline_node_executions=1628 说明 V2 帧内 inter-op 实际全部内联执行（未投池），这是 T2 需要核实的「load_effective 是否随在途帧数上升」的现场证据。
- 留待后续任务：load_mean=1.000 恒定、load_effective 复算值末端为 0（瞬时值回落所致），说明负载预算在 V2 在途 3 稳态下并未被真实压低到预期，属 T2/T5 的判定素材（C6 要求 load_effective 均值 ≥2 的前提是 T2 先解耦宽度）。

## 遗留风险
- 本会话的 pwsh 沙箱后端在收尾阶段失效（报错：sandbox mode workspace-write requested but no sandbox backend is usable on this host; Runner failure: windows-acl-run: --temp 不是已存在目录 C:\Users\QQ302\AppData\Local\Temp\dsh-d2gqOm）。导致最后一次 `git status` / `git diff --stat` 自查无法执行。此前的 diff 自查已确认改动仅落在 examples/yolov8_demo/run_yolov8.cpp（另有一处与本次无关的既有 docs 未跟踪/已修改项，系前序产物，未触碰）。建议父会话在自身会话补跑一次 git status 与 git diff --stat 做最终确认。禁止的处理方式（改 ACL / 降完整性 / 换构建目录）均未采用。
- V1 行的 fps 数值按新口径变化（如 4.5 → 3.6 FPS）。这是父会话明确裁定的预期行为，但若质量轮按「逐行逐字位级一致」机械比对，会把该项判为差异。检查点已记录裁定依据（方案 T1 质量门原文点名 355ms/4.5FPS 这一 V1 数字必须被修正）。
- intraop_sched_stats 没有 load_effective 聚合字段，demo 侧只能按 decide_intraop 同式「复算」一个快照值。该值与决策器内部逐次决策的 load_effective 不是同一统计口径（前者是全局快照复算，后者是每次决策的瞬时值），T2/T5 若要把 load_effective ≥2 作为 C6 判据，应改用「逐次决策值」的分布而非本行的复算快照；本行已在输出里明标「复算值，非结构体字段」，但仍存在被误读为库字段的风险。
- V2 引擎裸指针是 static_cast 强转，依赖「工厂对 InferRev::V2 恒返回 ParallelInferenceEngine」这一当前事实（inference_factory.cpp:27）。若后续任务改工厂返回类型（如加包装层），该转换会静默变成未定义行为。建议 T2/T3 若动工厂返回值，同步检查此处。
- 本机 demo 实测数字受机器状态影响（V2 窗口A 前向 p50 1205 ms 与窗口B p50 543 ms 差异很大，含冷启动/预热效应）。本轮目的只是确认打印不崩、字段有值，数值不构成性能结论；T6 正式验收需按方案要求预热 ≥10 帧并多轮取中位数。

## 下一步建议
T1 完成，交接给质量轮（父会话按 references/quality-round 独立验收）。质量轮建议按以下可核验项比对：(1) V1/V2 各跑一次，输出含全部 stats 字段与 reject_reason 全分布 —— 本检查点已附两臂真实输出；(2) 同一窗口「平均 ms」与「等效 FPS」满足 Little 定律 —— 见 verification 段的新旧两式对比（4.5→3.6、4.8→3.8、2.80→1.87、4.81→3.85，比值恰为 N/(N-1)）；(3) V1 行结构与行数不变、V1 不打印 V2 专有项 —— 本实现 V1 窗口仅一行（同格式串），退出时 V2 引擎只打「未启用」一行而非假 0；(4) git diff 仅触及 run_yolov8.cpp、库层零改动 —— 需父会话在自身会话补跑确认（我的 pwsh 沙箱已失效）。

质量轮通过后进入 T2（库层解耦每帧算子内并行宽度与在途帧数）。T2 可直接使用本轮产出的量尺：本机现场证据已显示 intraop_subtasks=8（应为 32）、max_inflight_hint=4（真实在途 3）、interop_node_tasks=0 / inline_node_executions=1628（帧内 inter-op 全内联未投池）、conv2d speedup_mean=2.606（高于 kMinSpeedup=1.25，说明 V2 下 conv2d 闸门尚未锁死，但 not_worthwhile=368 占比仍高），这些正是 T2 质量门要对照的基线。

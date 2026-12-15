# T1-observability-metrics-修复轮

生成时间：2026-11-08T02:47:53.180Z

## 本轮目标
收口质量轮指出的 4 项（P0-1/P0-2、M2/P1-1、P1-2 仅登记、P2-2），库层零改动、不改 V1 窗口行、不做顺手优化，编译通过。

## 变更文件
- 【P0-1 / 质量门 M1】删掉结构性恒 0 的伪测量 load_effective 复算式，改为明确的不可得声明（不含任何数字）。原代码 examples/yolov8_demo/run_yolov8.cpp 在 print_exit_observability 末尾按 (instant>=mean)?ceil(mean):instant 复算并打印 {:.3f}；质量轮证明两操作数在打印时刻恒 0（打印在 run_inference 主线程，该线程从未被 intraop_frame_context_scope 注入——注入点只有 parallel_inference_engine.cpp:718 帧驱动线程与 :727 池 worker ⇒ t_inflight_frames 恒 0；打印时 async_engine.stop() 已跑完、块全收割 ⇒ g_inflight_blocks 恒 0）⇒ 任何输入下都是 0.000。现改为 run_yolov8.cpp:1038-1039 的单行不可得声明，硬要求达成：输出中不含任何看似实测的 load_effective 数值。
- 【P0-2 口径注】run_yolov8.cpp:1012-1021 的 load_mean 行内联标注：load_mean = 末 kWindowSize=8 次决策的滑窗尾值，非稳态均值，并附 file:line 锚点（intraop_scheduler.cpp:43 定长窗 / :299 note_locked 逐条 push / :742 stats 取算术均值）；同一行还为 load_instant 标注「打印时刻 current_load() 快照」。注释块 run_yolov8.cpp:1014-1021 进一步写明 T2/T6 若拿 load_effective≥2 当 C6 判据必须用逐次决策值分布、不能拿本行反推（否则得出『预算没咬住』的反向结论）。
- 【M2 / P1-1】给 Little 定律检查补真实分母 L（平均在途帧数），全部在 demo 侧完成、库层零改动：新增 struct InflightSummary（run_yolov8.cpp:595-601）；新增 sample_inflight()（run_yolov8.cpp:720-762，含为何必须 demo 侧做的论证与两臂各自的精确口径）；新增 inflight_summary()（run_yolov8.cpp:764-772）；新增成员 taken_total_/inflight_samples_/inflight_sum_/inflight_peak_（run_yolov8.cpp:932-939）；note_take_ 内 ++taken_total_（run_yolov8.cpp:829）；推理循环每轮迭代采样一次 async_engine.sample_inflight()（run_yolov8.cpp:1422）。口径：V1 = accepted − taken_total_ − dropped_input − dropped_output（展开即输入队列长度+结果槽占用）；V2 = in_flight + (completed − taken_total_ − dropped_output)（折叠 pending/执行中 + 交付队列长度）。取 V1 用减 dropped_input 的而非朴素 accepted−taken：V1 的丢弃必然是「先 accepted 后 pop_front 丢最旧」（async_inference_engine.cpp:272-283）⇒ 不减会把丢弃帧永久算作在途（submitted=119/dropped_in=104 时虚高 100 帧）。未取 V2 的 accepted−dropped 直接减：V2 的 stat_dropped_ 混着「丢 pending 队首（已 accepted）」与「队列满直接拒收（从未 accepted）」两类事件（async_parallel_engine.cpp:84-98），减它会重复扣减。
- 【M2 / P1-1 退出块打印】run_yolov8.cpp:1445-1464 在退出统计块（两分支共有，非窗口行）新增：「在途帧数（Little 检查的 L，demo 侧累计）: 平均 {:.2f} 帧 | 峰值 {} 帧 | 采样 {} 次」；V1 分支追加专用注（run_yolov8.cpp:1451-1457）显式标注该值受丢帧影响、λ 只反映存活帧、不等价于全部提交帧在途数；两分支共有口径注（run_yolov8.cpp:1461-1464）写明「窗口平均 ms 仅覆盖存活帧（丢弃帧无驻留样本），故 L=λW 对本行严格不成立；供参考 L 见上行平均在途」。V1 窗口行未改：run_yolov8.cpp:897 仍是同一行、同格式串、同字段顺序、同字段数。
- 【P2-2】run_yolov8.cpp:611-625 给 static_cast<ParallelInferenceEngine*> 加依赖锚点注释：把正确性锚到 src/AI/neural_network/inference/inference_factory.cpp:31（case InferRev::V2 ⇒ make_unique<ParallelInferenceEngine>()）与 :20（返回类型 std::unique_ptr<IInferenceEngine>），并写明 T2/T3 一旦改工厂返回类型/加包装层/改 case V2 具体类型必须同步改本行，否则 static_cast 类型不符是未定义行为且无编译期/运行期告警；注释同时声明不引入 RTTI 动态转型（/GR 未开启，且属越界重构）。未改类型、未重构工厂。

## 关键决策
- P0-1 选「改为不可得声明」而非「直接删行」：质量轮 P0-2 同时要求 load_mean 的口径注，两者同属滑窗口径面，保留一行明确声明可避免读者把「没有 load_effective 行」误读成「忘了打」，也与相邻的 V1「不打印 0 冒充」处理风格一致。硬要求「不得输出任何看似实测的 load_effective 数值」已满足——该行无任何数字。
- P0-2 的口径注采用「行内后缀 + 注释块」双写：只放注释块容易被只读输出行的人漏看，行内写清才能防 T2/T6 拿滑窗尾值当稳态均值反推 C6 结论。
- M2 分母必须 demo 侧算的依据经代码核实：V2 的 Stats.in_flight 语义是「已 accepted、未交付」，完成帧会在 async_parallel_engine.cpp:298-300 被移出 in_flight_ 再入 delivery_ 队列 ⇒ 直接拿它当 L 会漏掉交付队列里的帧；V1 的 Stats 完全没有在途字段（async_inference_engine.cpp:393-404）。故两臂都按引擎计数在 demo 侧自行合成，符合『必须在 demo 侧完成、库层零改动』。
- M2 采样点定为「每轮迭代末尾、提交与取回都做完之后」：放在提交前会系统性少算一帧（当轮提交的帧还没进流水线），放在取回前后都同源可比；采样次数 = 迭代次数，故均值是按迭代次数的时间均值，相机帧率稳定时与按时间均值等价——此点已写进 sample_inflight() 的注释，避免 T6 误判口径。
- M2 新增输出全部落在退出统计块（run_yolov8.cpp:1445-1464），不进 note_take_ 的窗口打印：符合「不新增 V2 专有输出到 V1 分支、退出统计块是唯一允许两分支共有的新增区」的硬约束。
- P1-2 按要求只登记不改代码：rate_ok = (win_frames_ >= 2) && (win_s > 0.0)（run_yolov8.cpp:866）为假时 V1 打印『等效 样本不足 FPS』（run_yolov8.cpp:897 的 fps_buf，run_yolov8.cpp:871 填充），这是改前不可能出现的文本态（改前打 1/win_s），系消除 inf/NaN 的必要代价、质量轮已接受。
- P2-2 只加注释不动类型：不引入 RTTI（/GR 未开启）、不重构工厂（越界），也不加运行期断言——断言会引入额外开销且 RTTI 关闭时无法可靠校验，注释锚点是本约束下最合适的手段。
- 未触碰 docs/compose/plans/2026-10-27-t9-handoff-prompt.md 的既有 M 状态；未修 P2-1/P2-3（按要求留档不修）。

## 验证方式与结果
编译：`cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target run_yolov8` 成功，产物 `build\bin\Release\yolov8_demo\run_yolov8.exe`（mtime 2026-11-08 10:5x），零 error；告警仅有既有的 C4244（全部来自 include/parser/onnx/onnx_proto.h:169,178 的 to_floats 模板实例化，与本次改动无关），run_yolov8.cpp 本体零新增告警。构建目录为既有 build，未改 ACL/完整性/换目录。本轮共复编 3 次（首次全量、改 load_mean 行内注后、改 V2 在途口径后），均成功。

实跑：**本轮未实跑**（需人工操作交互菜单 + 真实相机 + GUI，我无法自动驱动；按要求未改造代码使其可自动跑，也未编造任何数值）。

自查：`git diff --name-only` = docs/compose/plans/2026-10-27-t9-handoff-prompt.md（基线既有 M，非本轮所改）、examples/yolov8_demo/run_yolov8.cpp。库层确认零改动：`git diff --name-only -- include src CMakeLists.txt vcpkg.json` 输出为空。`git status --porcelain` 另有一批 ?? 未跟踪 docs 与 include/debug 目录，均为前序产物，本轮未触碰。

逐条核对硬约束：① V1 窗口行未改——run_yolov8.cpp:897 仍是一行、同格式串、同字段顺序、同字段数（fps 走 fps_buf 占位 {}，数值按新口径）；② 未向 V1 分支新增 V2 专有输出——在途帧数三行中，每分支看到的差异只有 V1 专属的一条口径注，且该注不属 V2 专有项；③ load_effective 行无任何数字（仅常量文本）；④ 未修 P2-1/P2-3。

## 未完成项
（无）

## 遗留风险
- 本轮未实跑：demo 是交互式菜单 + 真实相机 + OpenCV GUI，需人工在菜单里选参数/选模型/开始推理，本会话无法自动驱动，也未改造代码使其可自动跑。故新增的在途帧数三行、load_effective 不可得声明、load_mean 行内注解均**未经真机输出验证**——只能保证编译通过、格式串参数个数与类型一致（已人工核对三行：{:.2f}/{} /{} 对 mean/peak/samples；不可得行为纯常量串无参数）。T2 前建议父会话安排一次 V1/V2 各跑一遍取真实输出。
- V1 的在途 L 公式（accepted − taken − dropped_in − dropped_out）依赖『V1 的丢弃必然是先 accepted 后丢最旧』这一实现事实（async_inference_engine.cpp:272-283 先 pop_front 计 dropped_input、再 push 新帧计 accepted，submit 与 submit_frame 两条路径同序）。若后续任务改动 V1 的丢弃顺序或改成「未 accept 即拒收」，该式会低估，需同步修改 sample_inflight()。
- V2 的在途 L 公式把 completed − taken − dropped_output 当作交付队列长度：若 T4 引入 try_take_latest() 并跳过 seq、或改动 delivery_ 的丢弃策略（async_parallel_engine.cpp:294-297 目前按 max_inflight 封顶丢最旧），该式需重新核对；T4 动交付路径时应同步检查 run_yolov8.cpp 的 sample_inflight()。
- V2 的 in_flight 与 completed 是两次独立加锁读取（stats() 一把锁内取全部字段，但 sample_inflight 只调用一次 stats() 故同源），仍有极小概率在一次采样内出现 completed 已增而 in_flight 未减的中间态（两者都在 mutex_ 内更新，实际上同锁域，风险很低）；已用分量级钳零兜住负值，但若出现瞬时虚高 1 帧，属统计噪声不影响 ≤10% 判定。
- load_effective 改为「不可得」后，方案 C6 判据「load_effective 在 3 帧在飞时稳定 ≥2」在 T2 之前**没有任何可读来源**——这是质量轮要求造成的已知缺口，不是本轮的疏漏。T2 必须按不可得声明里写的「补观测 API」（例如把最近一次决策的 load_effective 或逐次分布放进 intraop_sched_stats），否则 T2 自己的质量门（load_effective 均值 ≥2）无法验收。此项应由父会话在派发 T2 时明确写进任务。
- run_yolov8.cpp 现有 diff 为 +321/-11 行（相对 T1 实现轮基线继续增长约 60 行），全部是注释与本轮新增的 demo 侧 helper；git diff --name-only 确认仍只有 run_yolov8.cpp（另有基线既有的 docs/compose/plans/2026-10-27-t9-handoff-prompt.md，非本轮所改）。

## 下一步建议
（未填写）

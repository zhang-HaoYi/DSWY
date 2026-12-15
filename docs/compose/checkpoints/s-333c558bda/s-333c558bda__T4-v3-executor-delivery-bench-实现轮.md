# T4-v3-executor-delivery-bench-实现轮

生成时间：2026-11-15T02:13:06.917Z
> 会话：s-333c558bda

## 本轮目标
实现 V3 并行执行器（只消费 ExecPlan：就绪队列 + 消费者依赖递减 + 每节点块完成计数 + 提交即回退 + 线程池复用 + 在途 N + ordered/latest 交付策略 + stats），新增 3 个执行器测试（解释器位级对拍、64 节点×3 帧压力、交付/统计/inline_waits 反例），bench 追加 V3-manual/V3-ONNX 两臂（与 V1 同机交替），新增 executor.md 与 9 页锚点回核脚本；v1/v2 生产路径与既有 bench 断言零改动。

## 变更文件
- include/AI/neural_network/v3/run/executor.h — 新增 Session/SessionOptions/SessionStats/Delivery/DeliveryPolicy 契约（stats 含 plan_hash/rule_set_version/bitmap_version/node_blocks/blocks_*/inline_waits/frames_*）
- src/AI/neural_network/v3/run/executor.cpp — 新增执行器实现（~1070 行）：依赖边/槽表初始化、就绪队列+deferred 单飞行、块任务派发、conv2d 块内核（im2col 阶段 A + 输出通道切分 gemm 阶段 B）、ordered/latest 交付、inline_waits 检测、错误码 V3R1001-1013
- src/AI/neural_network/CMakeLists.txt — 纯追加 mylib_ai_neural_network_v3_executor 静态库（DEPENDS ai_neural_network_v3 ai_neural_network）
- tests/ai/neural_network/v3/test_executor_parity.cpp — 新增：office 37 节点计划在 在途1/2/3 × ordered/latest + 整节点路径 下与解释器逐字节 memcmp、diff 计数、stats 对照、blocks 对账
- tests/ai/neural_network/v3/test_executor_stress.cpp — 新增：手工 64 节点测试计划 × 3 帧（每节点 4ms 固定工作量）：完成时间/ideal≤1.20、位级一致、两批重复一致、blocks 对账
- tests/ai/neural_network/v3/test_executor_delivery_stats.cpp — 新增：ordered/latest 语义、过期帧 dropped、V3R1008 背压、stats 与 plan 对照、池任务内 run_frame 反例（inline_waits≥1）、train 变体 V3R1006
- tests/ai/neural_network/CMakeLists.txt — 纯追加 3 个 test_executor_* target + bench 追加链接 v3 executor/frontend
- tests/ai/neural_network/bench_inference_v1v2.cpp — 纯追加 V3 三臂段（V3Bundle/build_v3_plan/run_v3_round/run_v3_tiers + BENCH-V3-* 判据），既有 V2 2.5× 与 lat_ratio<=1.0 断言行未改；Graph 增加 v3_cfg_path/v3_onnx_path
- docs/开发手册/ai/neural_network/v3/executor.md — 新增执行器手册（拓扑/执行模型/块内核/并发契约/内存槽/交付策略/stats/错误码/测试索引/范围声明）
- docs/开发手册/ai/neural_network/v3/exec_plan.md — 末尾追加 §10（T4 执行器如何消费 plan）
- t4_v3_logs/t4_anchor_check.ps1 + t4_anchor_check.out — 9 页锚点回核（复用 t3 机制）
- t4_v3_logs/evidence_summary.txt — 门禁命令、构建阻断证据、静态核对、风险清单

## 关键决策
- 执行模型按 C18：节点=可调度单元、块=池任务；就绪队列 + 消费者依赖递减 + 每节点块完成计数；块任务体内不等待其它任务（提交即回退），节点完成回调只做「发布输出槽 / 递减依赖 / 推入就绪队列 / 让出线程」，不递归执行下游。
- 为了不占线程，T4 不实现「驱动者内联执行一个块」路径（只派发）；inline_waits 只在池任务内调用 run_frame/wait_take 时计数（反例检测），生产调用方恒 0。
- 算子实例状态审计：v1/v2 算子存在可变实例级前向缓存（conv2d cached_input_/cached_col_、pooling cached_input_、silu cached_input_、BN xhat_ 等）⇒ 整节点前向采用「同节点跨帧单飞行」（节点忙保持就绪等待，不引入 per-op mutex）；不采用每算子 mutex 守卫。
- 块内核范围裁定：T4 只为 conv2d 实现真实块并行（按输出通道切分 + 每帧每节点共享 im2col 列缓冲，gemm 行切分位级等价单线程）；其余节点按「1 个整节点前向 + blocks-1 个完成令牌」派发（块计数/依赖完整、不重复计算）。按算子块内核与对拍归 T9，T4 不扩。
- 块任务数只取 plan.schedule[i].blocks（缺失/不等长 ⇒ V3R1011），执行期零宽度计算；槽/别名只取 plan.memory.slots，输出按 plan.outputs 收集；plan 只读。
- 交付策略单一 API + policy 字段：ordered 只交付当前最小提交序帧（缺省），latest 交付最新完成帧并把更早的已完成帧计 dropped；在途满时优先丢弃未开始帧，否则 V3R1008（调用方背压）。
- 防御性裁定：conv 块内核在「输出槽==输入槽」或输入布局非 image 时退回整节点前向（f.generic_fallback），避免别名槽踩踏与非 NCHW 误算；帧 failed 后交付/擦除前必须等 active 块任务归零（防 UAF）。
- bench 只增不改：新增 V3 三臂段与 [BENCH-V3-*] 判据；既有 2.5× 与 lat_ratio<=1.0 阈值断言一行未动；V3 只使用未融合 37 节点计划（注册表不登记融合规则，T3 决策 D）。
- 构建/测试阻断：本会话 build 工具报 no approval service，pwsh 构建类命令被 BUILD-EXEC-GUARD 拦截，sandbox_permissions=danger-full-access 重试被拒 ⇒ 本轮未编译、未跑 ctest、未跑 bench；不得将任何门禁写成已完成。

## 验证方式与结果
已实测（与构建无关）：锚点回核 t4_anchor_check.ps1 覆盖 9 页（既有 8 页 + executor.md）：SCALE=400 OK=400 MISMATCH=0 NOTFOUND=0 VERDICT=PASS（t4_v3_logs/t4_anchor_check.out）。红线静态核对：executor.h/.cpp 中 intraop/DAGBuilder/dag_builder 仅命中 1 处注释、无代码引用；git diff thread_pool.* 为空。改动面：git status 50 行（基线 49 + 新增 t4_v3_logs/），新文件都在既有 untracked v3 目录；两份 CMakeLists 纯追加。未实测（被阻断）：mylib_ai_neural_network_v3_executor 及 3 个测试 target 编译、test_executor_parity/stress/delivery_stats 运行、T1/T2/T3/t9 回归、bench 三臂；因此位级 diff 计数、inline_waits 实测、stress 完成时间/比值、bench 三臂比值、ctest 结果均无数字。阻断证据与恢复后命令见 t4_v3_logs/evidence_summary.txt。

## 未完成项
- 编译验证：新增执行器库与 3 个测试 target 未编译（构建审批服务缺失，见 evidence_summary）
- 测试执行与门禁数字：解释器 vs 执行器 memcmp diff、64 节点×3 帧完成时间/比值、inline_waits 反例计数、交付策略/统计断言、t9 回归均未跑
- bench 三臂：[BENCH-V3-RATIO]/[BENCH-V3-VERDICT] 未产出；V3 吞吐≥V1、单帧 e2e≤V1、ONNX/manual 比值三项未实测
- executor.md §10 实测数字为空（已如实写明；构建后必须补）
- conv2d 块内核与 Conv2dOperator::forward 的位级等价性、槽别名复用下无踩踏、stress 时间比值≤1.20 均需实测确认

## 遗留风险
- 【高】未编译：executor.cpp（~1070 行）+ 3 测试 + bench V3 段为静态编写，首次构建可能有编译错误；重点检查 include/命名空间（已修 ::runtime:: 与 AI::neural_network::runtime 的歧义）、闭包捕获与私有嵌套类型
- 【高】位级对拍：conv 块内核走 pool 任务内 core::gemm 单线程路径，与解释器主线程 gemm 的行切分是否位级一致需实测；若不一致优先查 gemm 路由（in_pool_task / t_intraop_subtasks）
- 【中】性能：块内核只覆盖 conv2d，c2f/sppf/detect 复合节点仍单任务；V3 吞吐≥V1、单帧≤V1 未验证，可能不达标
- 【中】stress 时间断言 best_ratio≤1.20 依赖 16 物理核与固定 4ms spin；机器负载/SMT 可能超限，需按打印的 ideal/actual 裁定
- 【中】640 输入下 conv 块内核的每帧 im2col 列缓冲峰值可达数百 MB/帧（3 帧在途），可能内存吃紧；bench 证据建议先用 --input-hw 160
- 【低】latest 在途满丢「未开始帧」路径未单独构造用例；run_frame 与 async 策略混用不在契约内（文档已写）

## 下一步建议
父会话（具备构建审批）按 t4_v3_logs/evidence_summary.txt 的顺序执行：1) 定向构建 executor 库与 test_executor_*（如首次编译报错，按错误修 include/符号）；2) 跑 3 个新增测试并记录 diff/inline_waits/ratio；3) 回归 T1/T2/T3/t9 定向 ctest；4) 跑 bench office --tiers real,latency --frames 30 --rounds 1 --input-hw 160 --assert 记录三臂比值与 V3 verdict；5) 用实测数字补 executor.md §10 与 evidence_summary；6) 若性能/比值未达门禁，按数据决定是否开修复轮（不得删断言或放宽既有阈值）。

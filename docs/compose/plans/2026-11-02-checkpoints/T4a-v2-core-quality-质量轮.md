# T4a-v2-core-quality-质量轮

生成时间：2026-11-02T13:56:33.584Z

## 本轮目标
只读独立复算 T4a 三子轮（p1 抽象层 / p2 V2 并行引擎 / perf-real 修复轮）的全部结论：C1 定锚、C2 rev 口径、C3 对拍、C4 在途语义、C5 结构、基准方法学、CPU 加速比（R9 唯一验收点）、文档一致性与卫生。

## 变更文件
- 无源码改动（只读轮）：仅重新构建 5 个 T4a 目标并运行定向 ctest/基准短跑；工作区未新增/修改任何文件（git status 前后一致）

## 关键决策
- 按 R9 判读：单帧延迟 1.042×（我这轮短跑 1.107×）FAIL 是已知观测，不作 T4a 阻塞项；吞吐断言读数正确且阈值未动 → R9 唯一验收点通过
- 按未收窄的质量门判：C8（手册/注释与代码 file:line 一致）未满足 + 并发路径存在未申报的 UB ⇒ 本轮判「未通过」，但阻塞原因不是性能读数

## 验证方式与结果
构建：cmake --build build --config Release --target test_parallel_inference test_async_parallel test_inference test_async_inference bench_inference_v1v2 → 全部成功（5/5）。定向 ctest（精确锚定 6 目标）：test_inference 17/17 PASSED 但退出期 SegFault（0xC0000005，既有噪声：docs/compose/plans/2026-10-14-fp16-p4-r3-handoff-prompt.md:52 已登记；本轮直跑 3 次中 1 次复现 -1073741819），test_async_inference 14/14 Passed、test_async_parallel 8/8 Passed、test_parallel_inference 6/6 Passed（exit=0）、bench smoke 2/2 Passed（6.67s + 6.28s）→ 5/6 Passed（唯一红=test_inference 退出期 AV）。C3 复算：test_parallel_inference 日志「帧=9，输出最大绝对差=0.000，检测框最大坐标差=0.000，累计框数=900」；bench [BENCH-PARITY] office output_max_abs_diff=0.000e+00 boxes_equal=1（2/2 框）。C4：8 用例全绿（上限=3 实测峰值 3、乱序完成保序、丢最旧 dropped 计数 2、缺省 3 可配、失败不破序、stop 拒收）。C1：git diff --stat 对 inference_engine.cpp 为空（零改动）；三处强制同步位置 inference_engine.cpp:293（逐算子串行 for）、:373/:391（逐次 get_as_cpu）、:552/:600（调用线程内解码）原样；V1 头 diff 仅继承/override/值类型上移/supports_concurrent_predict()。C2：全仓无 MYLIB_AI_INFER_REV 宏（仅 infer_rev.h:5 注释）、config.h/JSON/CMake 无 rev 键；工厂缺省 V1、V2=ParallelInferenceEngine、未知 rev 返回 nullptr。C5：单 dag_/单算子集/单权重（指针集与参数量不变量断言通过）、每帧独立 FrameState（不复用 DAGBuildResult::router / RuntimeScheduler::st_）、每算子守卫覆盖 forward+交接。加速比独立复算（R9 唯一验收点）：自行短跑 office@160/60 帧/1 轮/real 档 → V1 5.96fps、V2 16.84fps = 2.827×；带 --assert 短跑 → 2.843×，[BENCH-VERDICT] 打印 throughput PASS / latency 1.107 FAIL / C3 PASS、EXIT=2；与日志 A2（200×3：V1 5.98 / V2 17.23 = 2.883×，逐轮 2.882/2.881/2.885）量级与方向一致 ≥2.5。断言阈值未动：bench_inference_v1v2.cpp:1444（≥2.5）、:1450（≤1.0）、:1465-1469（C3 ≤1e-5+框集合）。

## 未完成项
- 未通过项 1（代码，高危·未观测）：帧内 inter-op 并发写同一帧的 TensorRouter 无锁——parallel_inference_engine.cpp:543-549/553-568/572 让驱动线程与池任务同时执行节点，run_node_ 在 :321/:360/:394 并发 store 同一 std::map（include/AI/neural_network/runtime/tensor_router.h:61-64 无 mutex；tensor_router.cpp:6 store 无锁）⇒ 数据竞争（UB）。实测 test_parallel_inference 连跑 30 次 0 失败（潜伏），但日志「节点在飞峰值=4」证明该路径真的并发执行。手册 parallel_inference_engine.md:27/§2.2 声称「每帧独立 router ⇒ 并发 predict 安全」，未覆盖帧内并发。
- 未通过项 2（文档 C8 漂移）：(a) async_parallel_engine.md §4/§5 file:line 全面过期（doc:86→实际 96-98、doc:89→127、doc:93→88、doc:134 池任务体 :140-175→实际 179-214、doc:135 按序交付 :181-214→实际 220-253、doc:136 :221-244→259-281、doc:137 :248-264→287-303、doc:132 提交 :51-95→62-106，偏差 11–40 行）；(b) parallel_inference_engine.md §7.4 仍写旧实测 2.27×（2.27/2.70/0.94 与「2.27×<2.5× 的原因」），已被修复轮 2.883×/2.353×/2.486× 取代，且 0.94「V2 略优」与实测 1.042 FAIL 矛盾；(c) infer_rev.md:93 同样残留「本轮实测 2.27×」；(d) parallel_inference_engine.md:210 写 --interval-us 缺省 5000µs，代码缺省 3000µs（bench_inference_v1v2.cpp:125）；(e) tests/ai/neural_network/CMakeLists.txt:492 注释仍写「V2 未实现的明确错误出口」；(f) parallel_inference_engine.md §9 小漂移（complete_node_ 标 :402-451，实际 402-447；op_guards 标 :243-253，实际 244-256）。
- 观察项（非阻塞）：real 档三轮 v2_interop=0 / v2_peak_nodes=3 ⇒ 真实模型上帧内 inter-op 一次都没触发，2.883× 全部来自帧级流水线；inter-op 仅在合成图测试（test_parallel_inference）被验证。
- 观察项：R9 记录的 2.886×/1.061×/2.490× 与盘上 A2 日志（2.883×/1.042×/2.486×）不一致（R9 数字疑取自更早一轮），建议父会话按日志订正方案。
- 观察项：perf-real 轮只重建了 bench_inference_v1v2.exe（21:44:55，在 21:44–21:52 窗口内）；四个测试 exe 仍是 p2 的 20:50–20:52 产物（源文件未再改，本次复核重建后结果一致）。
- 方法学小项：V1/V2 轮次不交错（先跑完全部 V1 再跑 V2），存在温度/频率漂移偏差；RHI 适配器+驱动打印代码就位但因 CPU-only 未实测（R9 下属 T5）。
- 未能验证：C1 质量门「提交次数/读回次数与基线一致的遥测断言」无对应用例（仅有零改动+提示缺省 0 的结构证据）；未知 InferRev 取值报错无单测覆盖（代码 default 分支返回 nullptr）。

## 遗留风险
- 帧内 router 数据竞争在真实 yolov8n 上未触发（interop=0），但一旦出现多分支 DAG 或 T4b 打开更细粒度节点，可能表现为随机丢张量/崩溃，且现有 30 次重复未复现 ⇒ 属潜伏缺陷，需按 UB 修而不是按可复现红修
- 手册 §7.4 旧数字若不更新，最终质量轮（DX12 主战场）会按错误基线判读单帧延迟与吞吐
- R9 与日志数字不一致（2.886/1.061/2.490 vs 2.883/1.042/2.486）会污染后续轮次的基线引用

## 下一步建议
父会话裁定：未通过项 1 需修复轮在 V2 帧执行器给「帧内 router 写」加互斥（或在守卫内改为节点局部输出、帧锁合并），并补一条多分支 DAG 的并发压力用例；未通过项 2 需一轮文档同步（只改手册/CMake 注释，不动源码行为）。修复后建议做修复审查轮，再进 T4b。

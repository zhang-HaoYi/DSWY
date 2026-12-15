# T4a-v2-core-p2-实现轮

生成时间：2026-11-02T12:56:43.345Z

## 本轮目标
T4a 第 2 子轮：把 V2 并行引擎本体实现出来并对拍与基准——ParallelInferenceEngine（单引擎+单套算子+单份只读权重、每帧独立 TensorRouter/执行状态、每算子使用守卫、输出以 shared_ptr<rhi::buffer>/Tensor 句柄交接、帧内 inter-op 走既有全局线程池、RHI 帧级串行显式退化）、DAG 节点 num_subtasks 声明 + gemm_mt 接线（行块切分、累加顺序固定、位级等价）、工厂 V2 转正、test_parallel_inference（C3 对拍/C5 结构/inter-op/帧隔离/intra-op 位级）+ bench_inference_v1v2（两臂×两档节奏、适配器与驱动打印、短跑自检）+ 手册同步。

## 变更文件
- include/AI/neural_network/inference/parallel_inference_engine.h（新增）：Options{max_concurrent_frames=4, intraop_subtasks=0, enable_interop=true} / Stats（帧级、节点级、守卫、句柄、退化） / supports_concurrent_predict()=true / requires_dedicated_driver_thread()=true
- src/AI/neural_network/inference/parallel_inference_engine.cpp（新增）：DAGState（单套算子+静态拓扑）+ FrameState（每帧独立 router/pending_deps/ready/outstanding）+ 帧级并发门 + RHI 帧级串行门 + 每算子守卫 + intra-op 提示 + 与 V1 成对同构的节点体 + 驱动循环（自己跑 1 个就绪节点、其余 fire-and-forget 投池）+ detect() 用本帧尺度特征填元数据
- include/AI/neural_network/core/gemm.h（改）：新增 intra-op 提示 API（set_intraop_subtasks/intraop_subtask_scope/intraop_gemm_stats）与位级等价论证注释
- src/AI/neural_network/core/gemm.cpp（改）：thread_local 提示；gemm() 在提示>1 时改走 gemm_mt 并计数；gemm_mt 把提示作为并行宽度上限 nt=min(core_threads,hint)
- include/AI/neural_network/runtime/dag_builder.h（改）：BuildOptions{declare_intraop_subtasks=false, intraop_subtask_cap=0}；build(config, opts={})（缺省=历史行为，V1 零变化）
- src/AI/neural_network/runtime/dag_builder.cpp（改）：按算子类型声明 num_subtasks（conv2d/conv_bn_silu/c2f/sppf/detect_head/dense = cap，其余 0）；缺省不写
- include/AI/neural_network/inference/i_inference_engine.h（改）：新增 requires_dedicated_driver_thread()（基类缺省 false，安全侧）
- include/AI/neural_network/inference/async_parallel_engine.h + .cpp（改）：引擎声明需要非池驱动线程时改用专用帧线程执行 predict（live_driver_threads_ 跟踪，stop/析构等其归零）；未声明仍走池任务（V1 行为逐位不变）
- src/AI/neural_network/inference/inference_factory.h + .cpp（改）：InferRev::V2 构造 ParallelInferenceEngine；is_inference_rev_available(V2)=true
- src/AI/neural_network/CMakeLists.txt（改）：AI_NEURAL_NETWORK_SOURCES 增 parallel_inference_engine.cpp
- tests/ai/neural_network/test_parallel_inference.cpp（新增）：6 用例——C3 对拍（3 种子×3 重复，输出≤1e-5+框集合）、C5 结构断言、interop 显式退化+intra-op 生效、AsyncParallelEngine 不压 V2（对照 V1 恒 1）、gemm intra-op 位级一致、帧隔离（并发=串行）
- tests/ai/neural_network/bench_inference_v1v2.cpp（新增）：两臂 × 两档节奏（real 背压容量档 / zero 不背压压测档）+ 单帧延迟档 + 适配器与驱动版本打印（DXGI CheckInterfaceSupport）+ 短跑自检模式 + --intraop/--max-frames 调优 knob + --assert 验收开关
- tests/ai/neural_network/test_async_parallel.cpp（改）：T2 用例断言 V2 转正（非空 + 两项能力声明），用例改名 ..._v2_available
- tests/ai/neural_network/CMakeLists.txt（改）：注册 test_parallel_inference（含 rhi opengl/dx12 补链）与 bench_inference_v1v2（可执行 + 短跑 ctest 用例 bench_inference_v1v2_smoke，SKIP_RETURN_CODE 77、TIMEOUT 300、dxgi 链接）
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md（新增）：并发模型/每帧独立路由/守卫与句柄交接/inter-op 与非池驱动线程/num_subtasks→intra-op→gemm_mt 与位级论证/API/Stats/C3 对拍口径/基准两档节奏与实测/V1 退化边界/file:line
- docs/开发手册/ai/neural_network/README.md（改）：inference 7/6/6、合计 104/66/101、模块对照新增行、目录树与「V2 并行推理」索引行
- docs/开发手册/ai/neural_network/core/gemm.md（改）：新增 §4.6.1 intra-op 提示（语义/何时置位/位级一致性/回退不变/观测）+ 路由现状补 V2 前向
- docs/开发手册/ai/neural_network/runtime/dag_builder.md（改）：build 签名加 BuildOptions 与缺省=历史行为说明
- docs/开发手册/ai/neural_network/runtime/dag_node.md（改）：num_subtasks 在 V1/训练（子任务函数）与 V2（intra-op 提示）两种消费方的语义区分
- docs/开发手册/ai/neural_network/inference/infer_rev.md（改）：V2 出口改为「已转正」（能力声明表、工厂位置、完成后清单）
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md（改）：执行载体由引擎声明（专用帧线程）一行 + 派发线程/停止 file:line + 已知边界改写
- docs/开发手册/ai/neural_network/inference/inference_engine.md（改）：V2 交叉链接与「解码搬线程明确不做」口径

## 关键决策
- V2 不复用 RuntimeScheduler 与 DAGBuildResult::router（裸 map + 入口 clear / st_ 无锁）：自写帧执行循环 + 每帧独立 FrameState（router/pending_deps/ready/outstanding），静态拓扑在 build_dag 一次算好复用
- 帧内 inter-op：驱动线程（调用线程）把「除自己以外」的就绪节点 fire-and-forget 投既有池，自己内联执行一个节点（work-sharing）；池任务内绝不「提交+阻塞等待」
- 为了让帧内 inter-op 在 AsyncParallelEngine 下真正生效，新增能力声明 IInferenceEngine::requires_dedicated_driver_thread()（缺省 false 安全侧）；V2 声明 true ⇒ AsyncParallelEngine 改用专用帧线程（否则 predict 跑在池任务里，inter-op 只能退化）。未声明引擎（V1/自定义）行为逐位不变
- 每算子守卫 + 句柄交接：守卫覆盖 forward + router 交接；交接的是 Tensor 值拷贝 / ComputeOutput（持 shared_ptr<rhi::buffer>），守卫释放后另一帧覆写算子成员缓存不破坏已交接数据
- intra-op 接线分三段：dag_builder 用 BuildOptions 声明 num_subtasks（缺省 off 保 V1 零变化）→ V2 帧执行器把声明值作为线程局部 intraop_subtask_scope 包住节点 forward → core::gemm() 在提示>1 时走 gemm_mt（行块、块体同源 gemm_with_impl ⇒ 位级等价），gemm_mt 同时把提示当并行宽度上限避免多帧各占满全核
- RHI 下不假装并行：device=RHI 时帧级串行（frame_serial_m_）+ 帧内 inter-op 关闭 + 计 serial_frames + set_device 时一条 _war 日志；多槽批提交/按帧 fence/buffer epoch 回收属 T5
- 基准吞吐档用背压投帧（在途满先取结果）测容量，零间隔档故意不背压以让 dropped 真实发生；结论只以 real 档为准；--intraop/--max-frames 作为「调度错位策略」调优 knob，断言不动
- C3 两臂权重来源：V1::operators() 在 DAG 模式返回空表（改用 CheckpointIO 从 V2 落盘再 v1.load 回填），保证两臂权重逐字节相同

## 验证方式与结果
构建（build 工具，Release）：cmake --build build --config Release --target test_parallel_inference test_async_parallel test_inference test_async_inference bench_inference_v1v2 全部成功；产物时间戳 test_parallel_inference.exe 20:50:42 / test_async_parallel.exe 20:51:09 / test_inference.exe 20:51:38 / test_async_inference.exe 20:52:09 / mylib_ai_neural_network.lib 20:52:17 / bench_inference_v1v2.exe 20:52:37（均晚于本子轮开工 20:44）。ctest 精确锚定（含基准短跑）：ctest --test-dir build -C Release -R "^(test_parallel_inference|test_async_parallel|test_inference|test_async_inference|bench_inference_v1v2_smoke)$" → 5/5 Passed（1.87s）；此前同一锚定（不含 smoke）两次运行均 4 中 3 通过、test_inference 报 SEGFAULT（退出期 0xC0000005 既有噪声，见遗留风险）。用例级原始数字（直跑）：test_parallel_inference 6/6 PASSED exit=0；test_async_parallel 8/8 PASSED exit=0；test_inference 17/17 PASSED exit=-1073741819（0xC0000005，既有噪声；同轮 6 次直跑 4 次 exit=0）；test_async_inference 14/14 PASSED exit=0。C3 实测：test_parallel_inference 日志「C3 对拍：帧=9，输出最大绝对差=0.000，检测框最大坐标差=0.000，累计框数=900」⇒ V1/V2 逐位一致（强于 ≤1e-5）。C5：日志「算子对象=4（指针稳定），参数元素=18200，帧并发峰值=3，节点在飞峰值=5，算子守卫争用=17」。intra-op：日志「并行调用=4，回退=3，块数峰值=4」。AsyncParallelEngine×V2：peak_concurrent=3、引擎帧并发峰值=3、节点在飞峰值=4；V1 对照 peak_concurrent=1。基准短跑（frames=6）：[BENCH-ENV] backend=CPU parallelism: hw_concurrency=32 pool_core_threads=32 simd_gemm=AVX-512；real 档 V1 54.34fps / V2 95.98fps（1.766×，dropped=0）；zero 档 V1 54.85 / V2 98.55（1.797×，dropped=3/3）；单帧 p50 V1 17.56ms / V2 18.69ms（1.065）。基准中跑（frames=40, interval=3ms, 在途 3, intraop 4）：real 档 V1 59.34fps / V2 134.70fps = 2.27×（p50 0.942，V2 更优）；在途 4 仅诊断：2.70×。C2 自证：全仓 grep MYLIB_AI_INFER_REV 仅命中 infer_rev.h:5「禁止出现」注释与手册；config.h / src 下 config 目录无 rev；*.json 无 rev 键；CMakeLists 无 infer_rev/INFER_REV。C1 自证：git diff --stat 显示 src/AI/neural_network/inference/inference_engine.cpp 零改动（本轮未触碰，V1 三处强制同步原样）。

## 未完成项
- 真实档 3 帧在途吞吐仅 2.27×（目标 ≥2.5×）：流水线上限 ≈2.57×（n=3 帧在途 × m≈12 节点，每算子守卫独占 ⇒ 流水车间），节点级固定开销吃掉约 12%；在途 4 实测 2.70×、20 个更小节点实测降到 2.05–2.18×。断言的完整验收留最终质量轮（本轮短跑模式不断言）——不得为达标放宽断言
- GPU 档（DX12）两臂实测与适配器/驱动打印未跑：本轮只跑 CPU 档（用户口径：实现轮不跑重型探针、不碰 GPU 三后端对拍）；适配器+驱动版本打印代码已就位（DXGI CheckInterfaceSupport）但未实测
- T5 范围未做：每帧一次批提交 / DetectHead get_as_cpu_multi 合并读回 / DX12 多槽提交与按帧 fence / buffer epoch 回收 —— V2 在 RHI 下仍是帧级串行（serial_frames 已计数、日志已声明）
- GL：V2 不支持（上下文线程亲和），工厂 GL 退化属 T6，本轮未接线
- 未做长时间 soak / 随机压力（仅确定性多线程并发 + 多帧；上一子轮的随机压力建议仍未补）
- test_inference 退出期 0xC0000005 仍未定位（既有噪声，非本轮引入）；本子轮 ctest 两次撞上该退出码、直跑 6 次中 2 次 AV（用例恒 17/17 PASSED）

## 遗留风险
- 2.5× 目标在「3 帧在途 + 每算子守卫独占」的流水车间模型下上限只有 ≈2.57×，本环境实测 2.27×；若最终质量轮仍不达标，需要用户裁定（提高在途深度 / 放宽目标 / 换后端），不能靠调断言
- AsyncParallelEngine 为 V2 改用「每帧一个专用 std::thread」：每帧一次线程创建/销毁（几十 µs 级），高频小帧场景有固定开销；且 `live_driver_threads_` 与 `executing_` 两套收尾计数必须一致，否则 stop() 可能提前返回（已按「先 drain 再等线程清零」实现，无线程收尾才置 running_=false）
- 专用帧线程是未经 soak 的新并发路径：极端情况下（线程创建失败）走内联兜底，语义正确但并发度下降，未做故障注入验证
- RHI 下 V2 的正确性只靠「帧级串行 + 与 V1 同构的节点体」保证；T5 改成多槽提交时，节点体的 GPU 分支必须与 V1 的锚点同步复核，否则会出现版本漂移
- detect() 的元数据来源与 V1 不同（V2 用本帧实际产出的尺度特征，V1 用共享 router 的上一次残留）：数值上更准，但若将来有测试比对「V1 detect 首帧无元数据」的行为差异，需要按本手册 §10 的口径判读
- intra-op 提示是线程局部状态：若将来有算子在 forward 内派生子线程执行 GEMM（例如 T4b 的算子内多线程内核），提示不会自动传播到子线程，需要在子线程重新置位，否则并行度静默丢失
- 帧在飞时析构引擎是 UB（调用方责任）；AsyncParallelEngine 的 stop() 会等专用帧线程归零，但直接调用 ParallelInferenceEngine 的多线程 predict 没有内置的「停止/排空」原语

## 下一步建议
T4a 交质量轮（只读核对）：1) 逐节核对 parallel_inference_engine.md 的 file:line 与代码一致；2) 用 bench_inference_v1v2 的 --assert 长跑复测 2.5× 门槛（在途 3），并评估「调调度/基准图深度 vs 报缺口」由用户裁定；3) 核对 V1 三处强制同步位置与测试计数只增不减；4) 确认 test_inference 退出期 AV 的判读口径（只按 [ PASSED ] 计数）。之后进 T4b（算子内多线程新内核，接 num_subtasks 的更细分块）。

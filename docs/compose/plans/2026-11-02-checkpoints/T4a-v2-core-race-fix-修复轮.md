# T4a-v2-core-race-fix-修复轮

生成时间：2026-11-02T14:25:19.191Z

## 本轮目标
修掉质量轮判红的两项：①V2 帧内 inter-op 并发读写同一帧 TensorRouter 的数据竞争（UB）；②C8 手册/注释 file:line 漂移。按纪律不做其它优化。

## 变更文件
- src/AI/neural_network/inference/parallel_inference_engine.cpp:120-152 — FrameState 新增 std::mutex router_m，并在结构体处写明「每帧一把、锁序 op_guards_ → router_m、与 frame->m 从不嵌套」的完整论证（方案 A 的理由与代价）
- src/AI/neural_network/inference/parallel_inference_engine.cpp:293-297,328-344 — run_node_ 新增四个 router 访问闭包（router_store / router_store_compute / router_cpu / router_cpu_value），全部在 router_m 内完成，读路径一律返回值拷贝
- src/AI/neural_network/inference/parallel_inference_engine.cpp:346-443 — 三个节点分支（源/单输入/多输入）改为经闭包访问 router：源输入由「const& 长期持有」改为锁内值拷贝（map 并发插入会让引用/结构失效），GPU 直取 ComputeOutput 分支在锁内拷贝句柄（shared_ptr 保活）
- src/AI/neural_network/inference/parallel_inference_engine.cpp:562-566,629-631 — 两处独占点（帧首写源输入、帧尾收集输出）补注释说明为何不必取锁（未派发 / outstanding==0 经 frame->m 的 release-acquire 边同步）
- tests/ai/neural_network/test_parallel_inference.cpp — 新增 make_multibranch_graph（1 stem + 4 支路×2 层 conv + 4 输入 detect_head = 10 节点）与用例 t7_multibranch_concurrent_stress（4 线程×6 帧×3 轮=72 帧在飞 + 24 帧串行基线；比 ≤1e-5、失败=0、interop_node_tasks>0、peak_nodes_in_flight≥2；90s 看门狗超时 std::_Exit(3)，死锁不挂住 CI）；文件头覆盖清单同步
- tests/ai/neural_network/test_async_parallel.cpp:298-300 — 补断言 create_inference_engine(static_cast<InferRev>(99)) == nullptr（质量轮未能验证项）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1343-1382 — 两臂由「先跑完全部 V1 轮次再跑 V2」改为逐轮交替（round i 内先 V1 后 V2），中位数口径不变；注释写明原偏差
- tests/ai/neural_network/CMakeLists.txt:489-493 — 过期注释订正：V2 已转正、未知 rev 返回 nullptr
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md §4/§5 — 逐条订正 file:line（见 verification 清单）
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md — 新增 §2.2.1（帧内 router 互斥：锁序/独占点/代价/A-B 实测）、§2.2 code block 补 router_m、§2.3/§2.4/§3.1/§4.1 行号订正、§6 补 T7 用例行、§7.1 缺省间隔 5000→3000µs、§7.4 整体改写为真实模型实测（旧 2.27×/2.70/0.94 全部删除）、§9 全表行号重算、§10 并发覆盖与 router 现状
- docs/开发手册/ai/neural_network/inference/infer_rev.md:92-97 — 残留「本轮实测 2.27×（上限约 2.57×）」同步为真实模型档数字与 v2_interop=0 口径

## 关键决策
- 选**方案 A（每帧一把 router 互斥）**而不是 B/C：B 要把 run_node_ 改成「返回输出值、complete_node_ 在帧锁内合并」，改动面大且会移动与 V1 成对同构的 store 位置（C3 的实现依据）；C 分片锁实现复杂且 C8 收益为零。方案 A 不碰 tensor_router.{h,cpp} 任何一行 ⇒ V1/训练/既有调用方逐位不受影响（grep 全部 TensorRouter 使用点：V1 InferenceEngine、dag_trainer、dag_builder 构建期、单元测试，均不使用新增锁）
- 锁序定为 **op_guards_[i] → router_m**：守卫是每节点一把（单套算子对象一算子一节点），同帧两线程各持不同守卫、最多在 router_m 上短暂排队，不可能成环；且 router_m 是每帧一把、与 frame->m 从不嵌套 ⇒ 无死锁面
- 读路径一律取**值**（get/get_as_cpu 返回拷贝、ComputeOutput 拷贝持 shared_ptr），不在锁外长期持有 router 内部引用——并发插入会改红黑树结构，引用稳定但等价于「跨线程观察结构变化」的隐患
- 帧首写源输入 / 帧尾收集输出两处保留无锁并写明理由（前者尚无节点在跑；后者 outstanding==0 由 frame->m 提供 release/acquire 边），避免无意义加锁与误导后人
- 基准轮次交替：先做 A/B 证明它不是读数变化原因（原顺序 V2 14.93 vs 交替 14.63–15.42）后才保留，属方法学改进而非性能手段

## 验证方式与结果
竞态修法（问题 1）：方案 A，每帧一把 router_m，覆盖 run_node_ 全部 8 处 router 访问（store×3 :364/:407/:441、store_compute×2 :354/:392、get 源输入 :348、get_as_cpu 单输入 :400 与多输入 :416、GPU 直取 ComputeOutput :375-388），读路径全值拷贝；未改 tensor_router.{h,cpp}（git status 无该文件改动），V1 inference_engine.cpp 零改动。锁序：op_guards_[i] → router_m（写进 FrameState :130-149 注释与 run_node_ :293-297 注释），router_m 与 frame->m 从不嵌套、池任务内仍只提交不等待。加速比复测（office@160、real 档、在途 3、CPU AVX-512、Release）：200 帧×3 轮 → V1 6.95 fps（per-round 6.87/6.96/6.95，帧 p50 143.0ms）/ V2 14.95 fps（15.08/14.90/14.95，p50 198.1ms）= **2.151×**，复测一轮 6.91/15.02 = **2.173×**（均 <2.5，见遗留风险）；60 帧×3 轮 → V1 5.92–5.98 / V2 14.63–15.42 = **2.471 / 2.576×**。A/B 定位（三组对照，同一晚同一机器）：①去掉 router_m 锁 → V2 14.57 fps；②改回「先跑完 V1 轮次」原顺序 → V2 14.93 fps；③加锁+交替 → 14.63–15.42 fps ⇒ 锁与轮次交替都无可测开销，与 21:34 历史 2.883×（V1 5.98 / V2 17.23）的差异来自机器状态（今晚 V1 反而快 15%、V2 慢 13%，后台 DSH/Trae/Starward 三分钟耗 175 CPU 秒；同晚 V1 读数在 4.12–6.95 fps 间漂 69%）。压力用例：t7_multibranch_concurrent_stress（10 节点多分支图、4 线程×6 帧×3 轮 = 72 帧在飞 + 24 帧串行基线）：7/7 PASSED exit=0，日志「帧=96（并发 72 + 串行基线 24），线程=4，轮=3，耗时=45.4ms，与基线最大绝对差=0.000，失败=0，节点在飞峰值=10，投池节点=401，守卫争用=139」；C3 对拍仍为「帧=9，输出最大绝对差=0.000，框差=0.000，累计框数=900」。ctest 定向 6 目标：6/6 Passed（test_inference 0.14s、test_async_inference 0.16s、test_async_parallel 0.32s、test_parallel_inference 0.29s、bench smoke 6.76s、bench real_smoke 6.27s，总 13.97s，CTEST_EXIT=0）。文档逐条订正清单（改前→改后，均已复核代码）：(a) async_parallel_engine.md §4.1 `:85-87`→`:96-98`、§4.1 `:116`→`:127`（`:37` 保持正确）、§4.2 `:77`→`:88`、§4.2 `:165-166`→`:204-205`、§4.2 `:181-214`→`:220-253`、§4.3 `:59-74`→`:70-85`、§4.3 `:184-188`→`:224-227`、§5 构造 `:23-45`→`:23-52`、提交 `:51-95`→`:62-106`（内部 :59→:70、:60-68→:71-79、:69-73→:80-84、:76-87→:87-98）、派发线程 `:101-170`→`:112-173`（投池 :174→:163、内联 :180→:169；:132-158 原就正确）、池任务体 `:140-175`→`:179-214`（:166→:205、:161-171→:200-210）、按序交付 `:181-214`→`:220-253`（:184-188→:224-227、:203-206→:242-245）、取结果 `:221-244`→`:259-281`、统计 `:248-264`→`:287-303`、停止 `:290-336`→`:305-335`（:331 正确）；(b) parallel_inference_engine.md §7.4 整段重写：删掉 2.27×/2.70×/「0.94 V2 略优」/「2.27<2.5 的原因」，改为 office@160 real 2.883×（V1 5.98 / p50 166.7ms，V2 17.23 / 172.5ms）、official@160 2.878×（5.98 / 17.21）、synthetic@96 对照 2.353×（65.08 / 153.14）、office@640 诊断 2.486×（0.38 fps 2632ms/帧 → 0.94 fps p50 2647ms）、latency e2e p50 比 1.042 FAIL（167.1→174.1ms；`--intraop 1` 复测 e2e p50 比 0.998 / 吞吐比 1.001）；并把 **v2_interop=0（真实模型档帧内 inter-op 一次未触发、2.883× 全来自帧级流水线）** 与「读数依赖机器状态，引用须带日期」（含本轮 2.151/2.173 与三组 A/B 对照）写进该节；(c) infer_rev.md:92-97「本轮实测 2.27×（上限约 2.57×）」→真实模型档 2.883/2.878/2.353/2.486 + 1.042 FAIL + intraop 1 复测 + v2_interop=0 指针；(d) parallel_inference_engine.md:210 `--interval-us` 缺省 5000µs→**3000µs**（对齐 bench_inference_v1v2.cpp:125）；(e) tests/ai/neural_network/CMakeLists.txt:492「InferRev 工厂缺省 V1 + V2 未实现的明确错误出口」→「缺省 V1、V2 已转正（ParallelInferenceEngine）、未知 rev 返回 nullptr（不静默退化）」；(f) parallel_inference_engine.md §9 complete_node_ `:402-451`→`:449-494`、§2.3 op_guards `:243-253`→`:263-275`，并因本轮插入行把 §2.3 守卫 `:282-286`→`:307-311`、run_node_ `:275`→`:300`、§2.4 `:311`/`:345`→`:354`/`:392`、§3.1 `:453`→`:500`、`:429-443`→`:476-483`、§4.1 `:290`→`:314-315`、构造函数 `:138-153`→`:157-172`、build_dag `:189-273`→`:208-284`、run_node_ `:275-400`→`:300-443`、run_frame_ `:453-624`→`:500-670`、forward/predict/detect `:626-920`→`:676-967`、stats `:923-943`→`:973-991`、专用帧线程 `:42-47,...`→`:42-48,132-158,329-333`、工厂 `:25-31`→`:26-31`。产物时间戳（2026-11-02）：test_parallel_inference.exe 22:23:18、test_async_parallel.exe 22:23:41、bench_inference_v1v2.exe 22:24:05、mylib_ai_neural_network.lib 22:23:50。

## 未完成项
- **加速比硬指标未在本轮复现 ≥2.5×**：同一命令 office@160/200 帧×3 轮/real 档落 2.151×/2.173×（60 帧×3 轮落 2.471/2.576×）。三组 A/B（去锁 14.57、原顺序 14.93、加锁 14.63–15.42）证明不是本轮代码改动，差值是机器状态；但按用户「≥2.5×」硬指标，本轮拿不出达标读数，需在安静窗口复测（V1 锚点应回到 ~5.98 fps / 166.7ms）
- C1「提交次数/读回次数与基线一致的遥测断言」仍无用例：不改 V1 代码就无法在测试侧插桩提交/读回计数，本轮按指示不做，登记为遗留（仍是 C1 质量门的未验证项）
- 观察项（非阻塞，未修，只上报）：手册 §8 写「RHI 下帧级串行 + 帧内 inter-op 关闭」，但代码 use_interop 只判 enable_interop/pool_ready/in_pool（parallel_inference_engine.cpp:570-572），**未在 RHI 下关闭帧内 inter-op** —— 文档与实现不一致，属本轮范围外的既有漂移，需父会话裁定是改代码还是改文档
- 观察项：本轮给源算子输入加了一次值拷贝（锁内取 get 的返回值），yolov8n@160 是 3×160×160≈307KB，A/B 证明整体无可测影响，但严格说与 V1「源输入 const&」不再逐字同构（数值语义不变）

## 遗留风险
- 加速比读数对机器状态极敏感：本轮同晚 V1 在 4.12–6.95 fps、V2 在 10.49–15.42 fps 间漂移（V1 极差 69%），两臂对「核心可用性」敏感度不同（V1 单核、V2 24 线程）⇒ 比值在 2.15–2.58 之间不可复现；若最终质量轮在忙碌机器上判 2.5×，会得出与代码无关的红
- router_m 把「帧内并发」从 UB 变成有锁正确，但**性能上仍受每帧一把锁串行**：真实模型档 interop=0 无影响（A/B 已证），若 T4b 打开更细粒度节点让帧内真的并发，锁会成为帧内并行度的上限（届时可按方案 B 改节点局部槽）
- t7 压力用例是合成小图（10 节点、45ms 级），只能证明「不崩/不错/不死锁」，不能证明真实模型在高并发下的正确性；真实模型档 interop=0，故真实模型对这条路径的覆盖仍为 0
- GPU 路径的 get_as_cpu 下载现在持 router_m（RHI 下帧级已串行，且 compute_context 内部有锁，不回取 router_m ⇒ 无环），但该组合**未在 GPU 上实测**（本轮纪律不跑 GPU 探针），T5 改多槽提交时需复核

## 下一步建议
交修复审查轮：①复核 t7 用例是否真覆盖「帧内并发写同一帧 map」路径（peak_nodes_in_flight=10、投池 401 可作证据）；②确认锁序注释与实现一致（op_guards_ → router_m，无反向获取点）；③由父会话裁定加速比硬指标：是「在安静窗口重测」还是「按 A/B 证据判本轮无性能回归、比值以历史 2.883× 为基线」；④裁定 §8 RHI 帧内 inter-op 文档/实现不一致如何收口（建议 T5 一并处理，本轮不动）。

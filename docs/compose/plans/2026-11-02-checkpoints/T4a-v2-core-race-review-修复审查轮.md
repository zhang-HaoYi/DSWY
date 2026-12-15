# T4a-v2-core-race-review-修复审查轮

生成时间：2026-11-02T14:37:51.656Z

## 本轮目标
只读复核第 2 修复轮是否真正闭环质量轮的两条阻塞项（V2 帧内 router 数据竞争 UB、C8 手册/注释 file:line 漂移），并核对提交 138923de 的路径范围与用户并行改动是否原样保留

## 变更文件
- 无（只读轮）：未改代码/文档/资产/索引；仅运行定向 ctest 与 4 个测试可执行文件，git status 前后一致（16 条）

## 关键决策
- 闭环判定：质量轮两条阻塞项（帧内 router 竞争、C8 文档漂移）均已实质修复
- t7 压力用例有效：多分支同帧并发、多帧在飞（守卫争用 123 为跨帧重叠证据）、断言齐全且有死锁看门狗
- 提交 138923de 范围恰为 27 个本任务路径，未扫入用户 rhi/plans 改动

## 验证方式与结果
A 竞态：FrameState 确有 std::mutex router_m（parallel_inference_engine.cpp:150）及 :132-149 锁序/论证注释；router 直接访问穷尽 13 处（331/335/339/343 四个闭包均在 router_m 内；377/378/385 在 :376-388 锁块内；564 帧首独占点-未派发；637/645/646/661/662 帧尾独占点-outstanding==0 经 frame->m 同步），闭包调用 348/354/364/392/400/407/416/441 全部经锁；GPU 直取分支在锁内 from_gpu→share_buffer 拷贝 shared_ptr（compute_io.h:42-48、gpu_tensor.h:97-105）⇒ 锁外保活；锁序仅 op_guards_[i]→router_m（:307 先取守卫），无反向、无 router_m↔frame->m 嵌套（complete_node_ :465 在 run_node_ 返回后取 frame->m）。tensor_router.{h,cpp} 与 V1 inference_engine.cpp 对 aa37e587..138923de 零 diff、git status 干净。B：t7 = make_multibranch_graph（1 stem + 4×2 conv + 4 输入 head=10 节点，4 支路同帧就绪）4 线程×6 帧×3 轮=72 帧并发 + 24 帧串行基线，90s 看门狗 _Exit(3)；断言 ≤1e-5/失败=0/compared=72/interop_node_tasks>0/peak_nodes_in_flight≥2；实跑 7/7 PASSED exit=0，T7 日志：帧=96、45.2ms、最大差=0.000、失败=0、节点在飞峰值=9、投池=394、守卫争用=123（争用⇒跨帧重叠）。C 文档：(a) async §4/§5 抽查 :37/:96-98/:88/:204-205/:220-253/:62-106/:112-173/:179-214/:305-335/:331 全部指对；(b) §7.4 已无 2.27/2.70/「V2 略优」/「2.27<2.5 原因」，新数字与 Temp\bench_t4a_logs2 盘上日志逐条一致（A2 2.883×、B2 2.878×、C2 2.353×、D2 2.486×、A2 latency 1.042 FAIL、E 1.001），v2_interop=0 已写明；(c) infer_rev.md:92-97 旧数字已清；(d) bench :125 缺省 3000µs 与文档 §7.1 一致；(e) tests CMakeLists :489-493 已改「V2 已转正/未知 rev 返回 nullptr」；(f) §9/§2.3/§2.4/§3.1/§4.1 抽查 :157-172/:208-284/:263-267/:270-275/:300-443/:449-494/:500-670/:676-967/:973-991/:150/:354/:392/:375-388/:562-566、gemm.cpp:159/229-233/332-335、dag_builder.cpp:103-116/589-607 全部指对（dag_builder 103-121 尾部多 5 行注释属轻微跨界，非误指）。D：138923de 恰 27 路径，全部落在 include/AI/**、src/AI/**、tests/ai/**、docs/开发手册/ai/**，无 rhi/plans；git status 仍为用户 16 条并行改动（rhi 六头 + tests/rhi/CMakeLists.txt + plans + docs/开发手册/rhi/ + 未跟踪 tests/rhi/test_gl_buffer_pool_overflow.cpp）。E：定向 ctest 6/6 Passed（0.12/0.14/0.31/0.31/7.31/6.09s，总 14.32s，CTEST_EXIT=0），test_async_parallel 8/8、test_async_inference 14/14；C3 对拍仍「帧=9，输出最大绝对差=0.000，检测框最大坐标差=0.000，累计框数=900」。F：§8 RHI「帧内 inter-op 关闭」与代码 use_interop(:572) 不一致已由方案 R12 明确归入 T5（T4a 不修），代码语义未改；C1 提交/读回遥测断言仍登记为遗留（修复轮未完成项 + R12），仓内无该用例。

## 未完成项
- 非阻塞观察：parallel_inference_engine.md §7.4 表头写「2026-11-02 21:34 那次正式采样」，而 official/synthetic/@640/latency 日志实际为 21:37–21:44（数字本身与日志一致，仅采样时刻措辞略窄）
- 非阻塞遗留：手册 §8 仍写「RHI 下帧内 inter-op 关闭」与代码不符，已按 R12 记 T5 处理，T4a 不动

## 遗留风险
- router_m 把帧内并发从 UB 变为有锁正确，但每帧一把锁仍是帧内并行度上限（T4b 打开细粒度节点后需复核）
- §8 文档与实现不一致将在 T5 前继续误导读者（已在方案 R12 登记）

## 下一步建议
父会话可按闭环处理并进入 T4b；性能读数按 R12 留最终质量轮安静窗口重测，不在本轮判 2.151×

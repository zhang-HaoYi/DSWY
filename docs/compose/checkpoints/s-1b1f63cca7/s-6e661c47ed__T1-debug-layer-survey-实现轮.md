# T1-debug-layer-survey-实现轮

生成时间：2026-12-10T10:45:20.040Z
> 会话：s-6e661c47ed

## 本轮目标
只读地面测绘：v3 调试层（MYLIB_V3_PROFILE）与 rhi 调试层（RHI_DEBUG_ENABLE）现状、现有性能可观测能力、调试层开启后的开销面、既有 CPU 侧结论与禁区边界，为「开启 v3 调试层后定位性能热点并优化（含 CPU）」新阶段提供事实清单。零写入（git status --porcelain 533 行不变）。

## 变更文件
- 面1 开关事实：include/mylib/debug_profile.h:44-50 定义 MYLIB_V3_PROFILE，缺省 _DEBUG?1:0；:64 派生 MYLIB_DEBUG_PROFILE；include/rhi/debug/rhi_debug_config.h:70-72 的 RHI_DEBUG_ENABLE 缺省取 MYLIB_DEBUG_PROFILE ⇒ 一处开关两层同开（无运行期门、无 CMake option）。Release 构型两层都关，Debug 构型两层都开。
- 面1 v3 侧无「校验/validation」层：唯一设施是 profile_layer（采集层），不含逐元素/逐资源正确性校验；rhi 侧 validation 只有 Vulkan 的 vk_validation_layer_*（tests/rhi/test_rhi_vk_context.cpp:166）与 DX12 的 D3D12 调试层探测（include/rhi/directx12/dx12_context.h:52-96），后者只探测不挂校验回调。
- 面1 v3 调试层四类证据落点：src/AI/neural_network/v3/run/executor.cpp:866/:954/:1101（begin_node_pool/inline）、:1162（task_scope）、:1358（end_node_frame）、:1377（frame_completed）；src/AI/neural_network/v3/run/gpu_executor.cpp:534-535/:561/:568（帧与逐节点打点）、:835/:847/:854（end_mark/note_upload/record_gpu_node）、:935/:941。共 29 处 V3PROF_* 宏调用点。
- 面2 timeline 现状：include/rhi/debug/perf_timeline.h:49-55 的 MYLIB_PERF_TIMELINE 只认 MYLIB_PERF_PROFILE，全仓无任何定义点（CMake 与源码均无 -D）；profile_layer.cpp:31-38 的 __has_include 分支因此恒不成立 ⇒ attach_rhi_timeline() 落到 :644 的恒 false 实现；src/AI/neural_network/v3/run/profile_layer.cpp:536/:639 之外全仓无 set_timeline_sink 调用者（0 调用者，与 executor.md:265 记载一致）。
- 面2 bench 粒度：tests/ai/neural_network/bench_inference_v1v2.cpp:145 已挂 MYLIB_V3_PROFILE_DECLARE_LAYER；只测整网（[BENCH-MED]:1268 帧级 p50/p95/p99），逐算子粒度只能靠调试层退出期 CSV（v3_profile.csv 13 字段），bench 本身不输出逐算子行；[INTRAOP-STATS]:1964 需 MYLIB_V3_INTRAOP_STATS=1。
- 面3 预判热点（CPU）：executor.cpp:676 的 make_unique<node_sample> + 3 个 std::string（profile_layer.cpp:677-682）+ registry_add 的 unordered_map 插入（profile_layer.cpp:659-666，持 impl->mu）= 每 (帧,节点) 一次堆分配与锁；每执行单元 2 次 steady_clock（profile_layer.cpp:834、:855）与 2-3 次 relaxed 原子 RMW（:836/:837/:859/:860/:861）。
- 面3 预判热点（GPU）：gpu_executor.cpp:568 每节点 V3PROF_TL_BEGIN_MARK → profile_layer.cpp:567-571 取 g_tl_mutex（全局互斥锁）；:835 同理。一旦挂上 timeline sink，每节点两次全局锁 + 每帧 collect 一次 ResolveQueryData+Map+memcpy（dx12_perf_timeline.h:190-205、:444-470），且 collect 是唯一阻塞点。
- 面3 预判热点（rhi 层）：98 处 RHI_TRACE 中 info 级 65 处（dx12_command.h 18、dx12_command_queue.h 19、dx12_descriptor_set.h 18、dx12_staging_buffer.h 10），开启态缺省 current_debug_level=info（rhi_debug_config.h:117-122）⇒ info 全部求值；trace_write（:181-207）每次调用 2 次 steady_clock + 3 次 relaxed 原子 + 1 次 std::string 分配 + print()（src/message/print.cpp:781 全进程 console 互斥锁 + :784 replace_placeholders + :786 ostringstream + :801 std::cout.flush）。实测开销基线 272.2 µs/次（CHANGELOG.md:225，合成口径）。
- 面3 既有 ON/OFF 对比数字：old/t5_logs/T5_evidence.md:65-75 给出 on/off frame_p50 比 1.0089 / 0.9436（均值 0.9762），同构 OFF 自身散度 6.6% ⇒ 只作上界、不具方向性；且含编译差异（两个 exe）。这是全仓唯一的调试层 on/off 对比数字。
- 面4 CPU 侧结论：old/t7_cpu_ab/REPORT.md:19-29 = 无结论（6 对比值中位 1.042、区间 0.829–1.182 跨 1.0，窗口 CPU 26%–77% 波动）；old/t6_fusion_arm/REPORT.md:16 = 融合对 CPU 无收益（比值中位 ≈1.03）；batch_norm_operator.md:297-304 = BN 循环重写有已证实收益（单次 49.215→0.493 ms、带宽 0.054→2.5966 GB/s、占 c2f 墙钟 91.77%→13.01%）；executor.md:293 = 「V3 CPU 相对 V1 无收益」已因 BN 修复失效（现 0.878–0.944 / 0.586–0.821）。
- 面4 GPU 当前口径：executor.md:294 与 gpu_backend.md:393 = 融合 arm 148.544 ms / 未融合 188.420 ms（old/t6_fusion_arm/REPORT.md:83-84），T5 历史 195.688 ms 只作锚点、三者不得相减；命令批整帧负结果 ≈慢 2×（gpu_backend.md:646-653）。
- 面5 禁区：docs/compose/plans/2026-11-21-v3-executor-perf-profiling.md:18-30 定义 C1–C13（C4 runtime 零改动、C5 v1/v2 生产路径白名单、C6 rhi 不得新增 AI 依赖、C7 顶层 CMakeLists+cmake/、C8 v3/{run/processors,train,loss,data}、C9 infer_rev.h）；docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md:26-32 定义 C1–C7（同样禁 rhi→AI、禁顶层 CMake）。
- 面5 与本次直接冲突的禁区：工作区当前已改 src/runtime/device/*（git diff --numstat 显示 nvidia_smi_probe 三文件 +12/−5）与顶层 CMakeLists.txt(+35/−2)、cmake/Variables.cmake(+7)，说明「禁区」是按专项方案口径而非仓库现状；调试层开关落在头文件宏（include/mylib/debug_profile.h）不在 runtime，故本轮优化若只碰 profile_layer.* / executor.* / gpu_executor.* / rhi debug 头，可不撞 C4/C7。
- 验证：git status --porcelain 前后均为 533 行（零写入）；只用了 read/grep/glob/git show/git diff/git status，未跑 exe、未构建、未格式化。

## 关键决策
（无）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- Release 构型两层调试层均关（debug_profile.h:45-49），要取证必须显式把该头改成 1 或编 Debug 构型；而改该头是全局动作，会影响 rhi 与 AI 两侧所有 TU（ODR 层面安全，因为是唯一的宏定义点）。
- timeline 挂接还缺 MYLIB_PERF_PROFILE 的定义点（全仓无），只把 MYLIB_V3_PROFILE 置 1 得到的仍是 timeline=[]；两开关互不派生（rhi_debug_config.md:157-159 明确「无关且并存」）。
- profile_layer.cpp:664 的 samples.push_back 与 :473-475 的故意不释放 ⇒ 长跑内存线性增长（每节点一个 node_sample），调试层开启时长跑本身会改变显存/内存口径。
- rhi 侧 info 级 65 处热路径在开启态缺省全开（current_debug_level=info），单次 272.2 µs × 每帧数十次 dispatch/submit 即可达数十 ms/帧；但该数字来自合成负载口径（CHANGELOG.md:225），真实 office 图上未测。

## 下一步建议
父会话据本清单决定：(a) 是否先补 timeline sink 适配器（不动执行器，可拿到 GPU 在算/在等的证据）；(b) 是否先做 CPU 侧热点定位（用现有 v3_profile.csv 逐算子 wall_ms 即可，无需开 rhi 层）；(c) 调试层自身开销的优化面落在 profile_layer.cpp 的热路径（堆分配 + 全局锁 + 每单元两次时钟）。

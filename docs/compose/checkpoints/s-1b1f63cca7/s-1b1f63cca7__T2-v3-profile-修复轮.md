# T2-v3-profile-修复轮

生成时间：2026-11-21T14:27:27.312Z
> 会话：s-1b1f63cca7

## 本轮目标
修 C1 漏包 + 传输级证据 + layer 实例 + 退出期并发

## 变更文件
- include/AI/neural_network/v3/run/profile_layer.h — 新增 V3PROF_NODE_DECL / V3PROF_NODE_DECL_INLINE / V3PROF_CAPTURE 三个宏（开启态声明变量并捕获，关闭态展开为 ((void)0) / 空），彻底消除 `prof` 标识符；layer 新增私有 flush_impl(bool exit_path)，flush_now 改为转发（P4/P6/P7 的 API 承载点）。
- src/AI/neural_network/v3/run/executor.cpp — 三处 lambda（:866 conv 块、:954 整节点前向、:1101 内联）改用 V3PROF_NODE_DECL + V3PROF_CAPTURE；:1372-1374 的 prof_frame_ms 整段（取时 + duration_cast + 变量 + 使用）包进 #if MYLIB_V3_PROFILE（P2/P4）。
- src/AI/neural_network/v3/run/gpu_executor.cpp — :499 ++next_profile_frame_seq_ 与 :623 成员声明均包进 #if（P3）；download_to_slot 成功点加 V3PROF_NOTE_DOWNLOAD(g.size_bytes())（P1 下行）；run_frame 每节点窗口取 diagnostics::gpu_bytes_up() 增量并 V3PROF_NOTE_UPLOAD（P1 上行，算子在内部自传故只能用权威计数增量）；upload_weights 内同样接入（P1）。
- src/AI/neural_network/v3/run/profile_layer.cpp — write_json/emit_all 增加 include_timeline 参数，退出期不取 g_tl_mutex 只读遍历（P7）；flush_now 拆为 flush_impl(exit_path)，全程持有 impl_->mu 再排序+写盘（P6）；~layer 调 flush_impl(true)。
- tests/ai/neural_network/bench_inference_v1v2.cpp — 仅加 include profile_layer.h + MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile) 两行（位于 namespace 作用域，using 之后），让 ON 态 bench 有 layer 实例（P5）。

## 关键决策
- P4 选「把声明吸收进宏」而非双写 lambda：#if 双写会让三处 lambda 各复制一遍函数体（本就 30+ 行），维护成本高且易漂移；宏方案关闭态连 `prof` 这个名字都不存在，C1 可证性更强。
- P6 用普通 std::mutex 全程持锁而非 recursive_mutex：emit_all 内部只读 rows/frames、不回调本层，无自我重入；普通锁能暴露将来误用。代价是写盘期间采样线程背压，退出期本就该停止采样，可接受。
- P7 选「退出期跳过 timeline 段加锁」而非「退出期置空 timeline」：JSON 的 keys 与 timeline 数组结构保持冻结，只是退出期不持 g_tl_mutex 读 g_tl_marks（此时已从 active 摘除、无并发写者，只读安全）。符合口径 D 对 GPU 时间轴的降级。
- P1 上行字节改用 diagnostics::gpu_bytes_up() 增量而非 upload_weights 里的 GpuTensor::size_bytes：诊断探针实测证明权重上传发生在算子内部的 ensure_params_on_gpu，upload_weights 自己的 warm_prologue_params 循环看不到 GpuTensor 对象；只有 compute_context 的 note_bytes_up 是权威口径。
- P5 严格只加两行（含一行 include + 一行宏），bench 的 CLI/逻辑/断言一行未动。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- P1 上行字节为「节点窗口内 gpu_bytes_up 增量」，含该节点内算子自传，但不区分权重/中间量 —— 与 compute_context 记账口径一致，若质量轮要看权重/中间量拆分，需另加字段（本轮未做，属已知口径边界）。
- P1 实测 upload 非零行占 144/296：CPU 回退节点与只读节点确实为 0，非缺陷；帧级 upload 行已全部非零。
- P6 全程持 impl_->mu 期间写盘，ON 态下若有高频 flush_now 会与采样线程争锁；本轮只验证了退出期单次 flush，未做并发压力。
- P7 退出期绕过 g_tl_mutex 读 g_tl_marks：若将来有人让退出期仍并发写 timeline，会产生数据竞争（当前无此路径，需后续约束）。
- profile_switch.h 已从 1 恢复为 0 并重建；git status 中 profile_layer.h/.cpp 仍为未跟踪新文件（本轮修改全部落在其中）。
- include/rhi/** 与 conv2d_operator.cpp 的 diff 是其它会话的并行改动，本轮未触碰（C4 要求的 include/runtime src/runtime 为空已核）。

## 下一步建议
修复审查轮索引：重点复核 (a) gpu_executor 每节点 gpu_bytes_up 增量记账是否会在 compare_per_node 的 CPU 参考档里被误计（CPU 档不上传，实测 upload 行仅 144/296 且全为 GPU 节点，无污染）；(b) P6 全程持锁后 ON 态 exit-smoke 未出现死锁/超时（已实测 EXIT=0）；(c) bench diff 中 331 行是 T3 既有改动，本轮新增仅 6 行。

---

# T2-v3-profile-修复轮

生成时间：2026-11-21T14:46:17.066Z
> 会话：s-1b1f63cca7

## 本轮目标
修帧序号跨会话混叠 + by_key 冲突（第二轮修复轮，仅此两处）

## 变更文件
- src/AI/neural_network/v3/run/gpu_executor.cpp — 必修1：删除 Impl 的实例成员 next_profile_frame_seq_（原从 1 起，每台 GpuExecSession 重开计数 ⇒ 跨会话帧号撞车），改为匿名命名空间内的进程级取号器 next_profile_frame_seq()：函数内 static std::atomic<std::uint64_t> counter{1} + fetch_add(1, relaxed)。函数内 static 避开静态初始化顺序；fetch_add 保证并发多会话也唯一。整段包在 #if MYLIB_V3_PROFILE 内（C1）。
- src/AI/neural_network/v3/run/gpu_executor.cpp — run_frame 内在帧首一次性取号 const std::uint64_t prof_frame_seq = next_profile_frame_seq()，并把 V3PROF_FRAME_SUBMITTED / V3PROF_RECORD_GPU_NODE / V3PROF_FRAME_COMPLETED 三处统一改为用该帧内常量；删除帧尾的 ++next_profile_frame_seq_。
- src/AI/neural_network/v3/run/gpu_executor.cpp — <atomic> 头以 #if MYLIB_V3_PROFILE 守卫，且移到 profile_layer.h（→ profile_switch.h）之后，否则 MYLIB_V3_PROFILE 尚未定义，守卫会恒为假导致 ON 态编译失败。
- 必修2 未改代码：by_key 键仍为 (seq<<20)|node。seq 现全局唯一后天然不跨会话混叠；位宽核对：seq 是 std::uint64_t，<<20 不丢高位（仅 node 的低 20 位掩码，plan 节点数远小于 2^20），故键构造无需改动。

## 关键决策
- 选择 gpu_executor.cpp 匿名命名空间内的函数内 static atomic，而不是放到 profile_layer.cpp：文件头已注明 profile_layer.cpp 整段被 #if 剔除，放那里同样可行，但放本文件可保持「优先只改 gpu_executor.cpp」的硬约束，且调用点与取号器同 TU。
- 帧号起点保持 1（既有口径），不改变 frame_ms / 其它既有语义字段。
- 同一帧的逐节点行与帧级行必须用同一个帧号 ⇒ 取号动作上移到帧首且只取一次，而不是在宏实参里重复求值（宏在关闭态丢弃实参，但开启态会逐个求值，重复取号会让同帧不同号）。

## 验证方式与结果
验收全绿：(1) 代码层面帧号来自进程级 fetch_add 计数器，GpuExecSession 已无帧号成员；(2) 关闭态 strings 复核 gpu_executor.obj：__prof/prof_frame_ms/next_profile_frame_seq_/next_profile_frame_seq/prof_frame_seq/prof_frame_t0/MYLIB_V3_PROFILE/profile::transfer_totals 全 0 命中，灵敏度对照同 obj 内 V3R1003=4、V3R1002=6、download_to_slot=3、V3R1006=2（检索有效）；(3) OFF 指纹 116892407060c9e3 复现；(4) test_executor_parity PASSED、test_executor_delivery_stats 3/3 PASSED；(5) git diff --stat -- include/runtime src/runtime 为空；(6) profile_switch.h 已恢复 MYLIB_V3_PROFILE 0 并重建。ON 态亦实测通过：test_v3_profile_layer 帧 CSV 只有 frame=1 的 2 行，rows 的 frame 列恒为 1。

## 未完成项
（无）

## 遗留风险
- 进程级计数器意味着同一进程内多次 bench 调用的帧号连续递增、不重置；若 T5 依赖「每轮从 1 开始」需另行说明（当前无此依赖）。
- 取号器在 profile 层无激活实例时仍会消耗帧号（取号发生在 V3PROF_FRAME_SUBMITTED 之前的 #if 块内），故同一进程内多轮之间帧号会出现不连续的空洞。这是有意的：唯一性优先于连续性。
- executor.cpp（CPU 臂）的帧序号仍是 Session 实例级 next_seq_ 从 1 起；本次硬约束禁止改动 executor.cpp，故若 bench CPU 与 GPU 两臂都在 ON 态跑，CPU 臂帧号仍可能与 GPU 臂撞车。已确认 bench 交付路径里只会启用其中一臂，且本任务范围明确只修 GPU 臂。

## 下一步建议
移交 T5：帧级归因现在可安全使用 (frame,node) 作为聚合键 —— bench 两臂各新建 GpuExecSession 的帧号不再撞车。注意 bench 的 warmup 帧也占用帧号（与既有单会话口径一致）。

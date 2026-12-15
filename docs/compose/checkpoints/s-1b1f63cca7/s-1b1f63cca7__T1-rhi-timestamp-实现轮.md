# T1-rhi-timestamp-实现轮

生成时间：2026-11-21T12:43:36.757Z
> 会话：s-1b1f63cca7

## 本轮目标
rhi debug 时间戳总体抽象 + DX12 实现

## 变更文件
- include/rhi/debug/perf_timeline.h（新增，142→205 行）— 零后端依赖的 timestamps 总体抽象：mycroe MYLIB_PERF_PROFILE⇒MYLIB_PERF_TIMELINE=1，关闭时接口整体消失；perf_timeline 抽象基类（签名与方案 T2 契约逐字一致，未改）；进程级槽位 get/install_perf_timeline（inline 函数内 static atomic，无需新 .cpp、不动 CMake）；unavailable_perf_timeline + gl_perf_timeline/vk_perf_timeline 恒不可用实现位。
- include/rhi/directx12/dx12_perf_timeline.h（新增）— header-only DX12 实现：QUERY_HEAP_TYPE_TIMESTAMP query heap(2×128) + READBACK buffer + GetTimestampFrequency；begin/end_mark 各自有 allocator/list，Reset→EndQuery→Close→Execute 闭环后交同一 DIRECT 队列（不依赖应用命令列表录制态，也不与其 open list 冲突）；collect() 才 ResolveQueryData+Signal+等待+Map（唯一阻塞点）；未 bind/建不出资源 ⇒ available()=false 且 backend_name 带原因，不伪造。
- src/rhi_dx12/dx12_backend_register.cpp（+42/-0）— register_backend() 内幂等挂载：装惰性解析钩子（resolve_active_dx12_target 经 rhi::get_active_device()→dx12_device::get_context()→get_dx12_device()/get_command_queue()），并 install_perf_timeline(&instance())；注册期不建设备/不建 heap。
- include/rhi/types.h（+51/-0）— 新增 MYLIB_PERF_FENCE_STATS 编译期开关（缺省 1，理由与消费者清单写在注释里）+ rhi_perf_fence_stats_enabled 常量；fence_wait_elapsed 在关闭态退化为空类（不取时/不入桶/无成员）。
- src/rhi/fence_wait_counter.cpp（+29/-0）— 记账侧（原子/thread_local/steady_clock）整体进 #if MYLIB_PERF_FENCE_STATS；关闭态 getter/reset 保留为恒 0 空实现，保证既有测试与 AI telemetry 引用照旧编译链接。
- include/rhi/directx12/dx12_context.h（+6/-0）— 两处 wait 埋点（wait_for_direct_fence_value、wait_for_queue）包进 #if MYLIB_PERF_FENCE_STATS。
- include/rhi/opengl/gl_command.h（+12/-0）— 三处 wait 埋点（submit_and_wait、submit_deferred 兜底、wait_deferred）包进同一门；fence_wait_kind_guard 保留不动（只是线程局部 kind 标记，不影响控制流）。

## 关键决策
- 抽象头零后端依赖照 fp16_env.h 做：只含 <atomic>/<cstdint>/<vector>，进程级槽位用 inline 函数内 static atomic（ODR 唯一），因此不需要新增 src/rhi/debug/*.cpp、也不需要改 src/rhi/CMakeLists.txt（都未改动，符合 C7 优先 header-only）。
- 接口签名严格按方案给定的 T2 契约逐字实现，一字未改（含 k_invalid_slot=0xFFFFFFFFu 与 const char* label 由调用方保活的语义），T2 可直接按契约编码。
- DX12 不需要应用命令列表处于录制态：本实现自带 allocator/list 环（每 slot 一对），单条 EndQuery 的微命令列表立即 Execute 到应用同一个 DIRECT 队列 —— 时间戳因此落在队列真实执行序列的对应位置，语义=节点边界打点。这也回避了方案 §5 里「EndQuery 需要录制态」的风险，不需要报 false。
- 粒度诚实标注而非假装细粒度：v3 每节点 submit_and_wait，故只能节点边界打点；已在头注释明确写出「每个 mark 额外一次 ExecuteCommandLists，属观测者效应须在报告标注」。
- MYLIB_PERF_FENCE_STATS 缺省取 1 而非跟随 MYLIB_PERF_PROFILE：先 grep 确认了生产侧（gpu_path_telemetry.cpp、dag_trainer.cpp）与至少 6 个既有测试读它，其中 test_fp16_perf_ab 硬断言 fence_total>0、test_v2_dx12_parallel 断言 batch_tail 次数上下界 —— 缺省关会直接红测试，故保留既有口径，零开销关闭态改为显式 -DMYLIB_PERF_FENCE_STATS=0（已编译验证可过）。
- GL/VK 空实现放抽象头内而非各后端目录：两后端当前只需「报不可用」行为，无需后端私有头/资源；放此可保证参与编译，且不把 glew/vulkan 头拖进任何包含抽象头的 TU。当前两后端均不 install ⇒ 槽位保持 null。
- DX12 挂载用「注册期装钩子 + 使用期惰性解析」而非注册期直接建资源：注册期根本没有设备（上下文尚未创建），且符合 fp16_env.h 既有惰性钩子形态与「零静态初始化」ADR。解析入口选 rhi::get_active_device()（引擎/宿主在上下文就绪后设置），是进程级最可靠的设备侧入口。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
质量轮请独立复核以下证据（均可重跑）：① 抽象头无后端依赖 — 一次性编译探针 TU 只 include perf_timeline.h，用 #ifdef _D3D12_H_ / _WINDOWS_ / GL_GLEW_H_ / VULKAN_H_ 做 #error 断言，profile on/off 两态均编译+运行通过（探针已删，需重建才能复现）；② DX12 真实值 — 探针实测 GetTimestampFrequency=1000000000 Hz，一轮 3 mark 得 2.99/0.044/0.015 ms 且全部 >0 单调，第二轮 1 mark 仍 >0（allocator 复用正确）；③ 挂载链路 — 编译 dx12_backend_register.cpp 进探针后验证：register 前槽位 null、register 后非 null 且幂等（再次 register 同一对象）、无活跃设备时 available()=false 且 backend_name 报 unbound、set_active_device 后 available()=true、抽象接口收到 2 个真实 mark（1.20/0.084 ms）、teardown 不崩；④ 关闭态零开销 — strings 对 mylib_rhi.lib/mylib_rhi_dx12.lib 检索 10 个 schema 串 0 命中，dumpbin 符号 0 命中，且均有灵敏度对照（'DX12_Command_Buffer' 444 命中 / 'fence_wait_count' 3 符号，证明检索有效）；⑤ 回归 — test_device_caps 4/4 PASS，test_rhi_fallback_matrix ALL PASSED，均 exit 0；⑥ 禁区 — git diff -- include/runtime src/runtime 为空；我改的 5 个文件全为纯追加 -0 行；新增 rhi 文件无 AI/ 引用。⚠ 已知未做项（请质量轮重点看）：GL/VK 只给恒不可用实现位、未接真实 query（方案允许）；DX12 时间戳**未在真实 v3 GPU 执行路径上端到端验证**，只用独立设备+独立队列探针验证，与 v3 共用队列时的插桩位置需 T2 接线后复核；begin_frame 在上一帧未 collect 时会多做一次 signal+wait（防 allocator 复用在飞，属有意行为但会让误用路径变慢）。

---

# T1-rhi-timestamp-实现轮

生成时间：2026-11-21T12:44:46.102Z
> 会话：s-1b1f63cca7

## 本轮目标
rhi debug 时间戳总体抽象 + DX12 实现

## 变更文件
- include/rhi/debug/perf_timeline.h（新增，205 行）— 零后端依赖的时间戳总体抽象：MYLIB_PERF_PROFILE⇒MYLIB_PERF_TIMELINE=1，关闭时接口整体消失；perf_timeline 抽象基类签名与方案 T2 契约逐字一致（未改）；进程级槽位 get/install_perf_timeline（inline 函数内 static atomic，无需新 .cpp、不动 CMake）；unavailable_perf_timeline + gl_perf_timeline/vk_perf_timeline 恒不可用实现位。
- include/rhi/directx12/dx12_perf_timeline.h（新增）— header-only DX12 实现：QUERY_HEAP_TYPE_TIMESTAMP query heap(2×128) + READBACK buffer + GetTimestampFrequency；begin/end_mark 各自有 allocator/list，Reset→EndQuery→Close→Execute 闭环后交同一 DIRECT 队列（不依赖应用命令列表录制态，也不与其 open list 冲突）；collect() 才 ResolveQueryData+Signal+等待+Map（唯一阻塞点）；未 bind/建不出资源 ⇒ available()=false 且 backend_name 带原因，不伪造。
- src/rhi_dx12/dx12_backend_register.cpp（+42/-0）— register_backend() 内幂等挂载：装惰性解析钩子（resolve_active_dx12_target 经 rhi::get_active_device()→dx12_device::get_context()→get_dx12_device()/get_command_queue()），并 install_perf_timeline(&instance())；注册期不建设备/不建 heap。
- include/rhi/types.h（+51/-0）— 新增 MYLIB_PERF_FENCE_STATS 编译期开关（缺省 1，理由与消费者清单写在注释里）+ rhi_perf_fence_stats_enabled 常量；fence_wait_elapsed 在关闭态退化为空类（不取时/不入桶/无成员）。
- src/rhi/fence_wait_counter.cpp（+29/-0）— 记账侧（原子/thread_local/steady_clock）整体进 #if MYLIB_PERF_FENCE_STATS；关闭态 getter/reset 保留为恒 0 空实现，保证既有测试与 AI telemetry 引用照旧编译链接。
- include/rhi/directx12/dx12_context.h（+6/-0）— 两处 wait 埋点（wait_for_direct_fence_value、wait_for_queue）包进 #if MYLIB_PERF_FENCE_STATS。
- include/rhi/opengl/gl_command.h（+12/-0）— 三处 wait 埋点（submit_and_wait、submit_deferred 兜底、wait_deferred）包进同一门；fence_wait_kind_guard 保留不动（只是线程局部 kind 标记，不影响控制流）。

## 关键决策
- 抽象头零后端依赖照 fp16_env.h 做：只含 <atomic>/<cstdint>/<vector>，进程级槽位用 inline 函数内 static atomic（ODR 唯一），因此不需要新增 src/rhi/debug/*.cpp、也不需要改 src/rhi/CMakeLists.txt（两处 CMake 均未改动，符合 C7 优先 header-only）。
- 接口签名严格按方案给定的 T2 契约逐字实现，一字未改（含 k_invalid_slot=0xFFFFFFFFu 与 const char* label 由调用方保活的语义），T2 可直接按契约编码。
- DX12 不需要应用命令列表处于录制态：本实现自带 allocator/list 环（每 slot 一对），单条 EndQuery 的微命令列表立即 Execute 到应用同一个 DIRECT 队列 —— 时间戳因此落在队列真实执行序列的对应位置，语义=节点边界打点。这也回避了方案 §5 里「EndQuery 需要录制态」的风险，不需要报 false。
- 粒度诚实标注而非假装细粒度：v3 每节点 submit_and_wait，故只能节点边界打点；已在头注释明确写出「每个 mark 额外一次 ExecuteCommandLists，属观测者效应须在报告标注」。
- MYLIB_PERF_FENCE_STATS 缺省取 1 而非跟随 MYLIB_PERF_PROFILE：先 grep 确认了生产侧（gpu_path_telemetry.cpp、dag_trainer.cpp）与至少 6 个既有测试读它，其中 test_fp16_perf_ab 硬断言 fence_total>0、test_v2_dx12_parallel 断言 batch_tail 次数上下界 —— 缺省关会直接红测试，故保留既有口径，零开销关闭态改为显式 -DMYLIB_PERF_FENCE_STATS=0（已编译验证可过）。
- GL/VK 空实现放抽象头内而非各后端目录：两后端当前只需「报不可用」行为，无需后端私有头/资源；放此可保证参与编译，且不把 glew/vulkan 头拖进任何包含抽象头的 TU。当前两后端均不 install ⇒ 槽位保持 null。
- DX12 挂载用「注册期装钩子 + 使用期惰性解析」而非注册期直接建资源：注册期根本没有设备（上下文尚未创建），且符合 fp16_env.h 既有惰性钩子形态与「零静态初始化」ADR。解析入口选 rhi::get_active_device()（引擎/宿主在上下文就绪后设置），是进程级最可靠的设备侧入口。
- 一次性编译探针全部放在 build/t1_probe、build/t1_chk 内，验证完已整目录删除，仓内不留探针文件（git status 只剩两个新增头）。

## 验证方式与结果
全部自测已完成，逐条对应验收：\n\n【1 抽象头无后端依赖】一次性探针 TU 只 #include perf_timeline.h，随后用 #ifdef _D3D12_H_ / _WINDOWS_ / GL_GLEW_H_ / VULKAN_H_ 做 #error 断言。profile off 与 on 两态均『编译 OK + 运行 OK』。已删探针。\n\n【2 DX12 真实时间戳】探针实测：GetTimestampFrequency = 1000000000 Hz（1 GHz，非零）；一轮 begin_frame/3×begin_mark/3×end_mark/end_frame/collect 收齐 3 mark = 2.992096 / 0.043936 / 0.015392 ms，全部 >0 且非负单调；第二轮（验证 allocator 复用）1 mark >0。\n\n【3 无设备/未挂载不崩】无 bind 时 available()=false、frequency=0、begin_frame()=false、begin_mark()=k_invalid_slot、collect() 不追加任何数据（无伪造）、bind(nullptr,nullptr)=false 且仍不可用、backend_name 报 'dx12(unbound: no D3D12 device/queue)'；挂载链路探针另验证：register 前槽位 null、register 后非 null 且幂等（再次 register 返回同一对象）、无活跃设备时不可用、set_active_device(真实 dx12 device) 后 available()=true 且抽象接口收到 2 个真实 mark（1.202752 / 0.084352 ms）、teardown 不崩。\n\n【4 GL/VK 恒不可用】gl/vk 实例 available()=false、begin_frame()=false、begin_mark()=k_invalid_slot、collect() 零输出、backend_name 分别为 'gl'/'vk'、全程不抛不崩。\n\n【5 关闭态零开销】mylib_rhi.lib 与 mylib_rhi_dx12.lib（默认构建，宏未定义）对 10 个 schema 串（perf_timeline / timeline_mark / k_invalid_slot / install_perf_timeline / gl_perf_timeline / vk_perf_timeline / unbound: no D3D12 device / CreateQueryHeap / GetTimestampFrequency / ResolveQueryData）均 0 命中；dumpbin /symbols 对 'perf_timeline' 0 命中。灵敏度对照：同一工具下 'DX12_Command_Buffer' 444 命中、dumpbin 'fence_wait_count' 3 符号、profile-on 探针 exe 内 'perf_timeline' 2 命中 —— 证明检索有效而非工具失效。另验证 MYLIB_PERF_FENCE_STATS=0 下 fence_wait_counter.cpp、gl_command.h（含 fence_wait_kind_guard 未使用问题）、dx12 头均正常编译（关闭态 OK）。\n\n【6 既有测试不回归】test_device_caps：4 tests ran / 4 PASSED / exit 0（探针前后各跑一次，结果一致）。test_rhi_fallback_matrix：ALL PASSED / exit 0。\n\n【7 禁区】git diff --stat -- include/runtime src/runtime 输出为空（PASS）。我改的 5 个文件 numstat 全为 +N -0（types.h +51-0、dx12_context.h +6-0、gl_command.h +12-0、fence_wait_counter.cpp +29-0、dx12_backend_register.cpp +42-0），纯追加无删除。新增/修改 rhi 文件 grep 'include.*AI/' 0 命中（C6 PASS）。顶层 CMakeLists.txt 与 cmake/ 虽有 dirty，但 git diff 中 0 个 perf 相关标记，且在我动手前就已 dirty（并行改动），我未触碰（C7 PASS）。所有一次性探针目录 build/t1_probe、build/t1_chk 已删除，仓内无残留。

## 未完成项
- GL/VK 真实时间戳 query 未实现 —— 只提供恒不可用实现位（方案 §6 T1 明确允许『留实现位、当前报不可用』），行为正确、挂载点已备好。
- fence_wait 埋点的『缺省零开销』未达成 —— 实现为显式 -DMYLIB_PERF_FENCE_STATS=0 才零开销，缺省仍保留埋点。理由：6+ 既有测试与 2 处生产 telemetry 依赖该读数，其中 test_fp16_perf_ab 硬断言 fence_total>0、test_v2_dx12_parallel 断言 batch_tail 次数区间，缺省关会直接红测试；改默认值需跨任务同步改测试与重录基线，超出 T1 授权范围，已按任务书『先 grep 确认哪些测试读它，不要破坏它们』保留 getter 与缺省口径。
- DX12 时间戳未接入 v3 GPU 执行体（未在 executor/gpu_executor 内实际 begin_frame/begin_mark）—— 那是 T2 的接线范围，T1 只交付抽象与后端实现。因此『v3 真实帧上取到 GPU 时间轴』这一条尚未端到端见证。

## 遗留风险
- 【最大风险】DX12 时间戳未在真实 v3 GPU 执行路径上端到端验证：只用独立 ID3D12Device + 独立 DIRECT 队列探针验证了 query/collect 正确性。与 v3 共用队列时，本实现每次 mark 额外插入一条微命令列表，会改变队列上的提交序列（观测者效应），实际插桩位置与开销需 T2 接线后复核。
- MYLIB_PERF_FENCE_STATS 我按「缺省保持既有口径(1)」实现，与任务书上『profile 关闭时埋点整段消失』的初衷有偏差：当前默认构建（未加任何宏）仍保留 fence_wait 埋点开销，零开销需显式 -DMYLIB_PERF_FENCE_STATS=0。原因是缺省关会直接打破 test_fp16_perf_ab 与 test_v2_dx12_parallel 的断言。若质量轮认为应改为自动跟随 MYLIB_PERF_PROFILE，需同步改这两个测试并重录基线，属跨任务改动，我未擅自做。
- fence_wait 关闭态（FENCE_STATS=0）下，fence_wait_kind_guard 仍会执行（线程局部 kind 读写），只是其保护下的 note_fence_wait/fence_wait_elapsed 消失。这是有意的（guard 在 compute_shader.h/dx12_device.h 调用点分布广，关掉会连带改控制流形态），但严格说关闭态并非「一行不剩」，guard 的 thread_local 写仍在。
- GL/VK 只提供恒不可用实现位，未接真实 query（方案明确允许）。且这两个后端当前不调用 install_perf_timeline，所以走 GL/VK 时 get_perf_timeline() 返回 null 而非不可用对象——调用方必须同时处理 null 与 available()==false 两种「不可用」形态（已在头注释写明，T2 编码时需注意）。
- collect() 使用单一 READBACK buffer 且每次全量 ResolveQueryData(0..count)，帧内 slot 上限 128。若 T2 单帧节点数超 128，begin_mark 会如实返回 k_invalid_slot 而非静默丢数据，但多出的节点将没有时间戳。
- 标签指针由调用方保活（契约如此）：若 T2 传入临时 std::string::c_str()，collect() 时可能悬垂。这是方案给定契约的一部分，我未改动签名，已在此登记为使用侧风险。

## 下一步建议
质量轮请独立复核（证据可重跑）：① 抽象头无后端依赖 — 一次性 TU 只 include perf_timeline.h，用 #ifdef _D3D12_H_/_WINDOWS_/GL_GLEW_H_/VULKAN_H_ 做 #error 断言，on/off 两态均编译+运行通过（探针已删，需重建复现）；② DX12 真实值 — GetTimestampFrequency=1000000000 Hz，一轮 3 mark 得 2.99/0.044/0.015 ms 全 >0 单调，第二轮 1 mark 仍 >0（allocator 复用正确）；③ 挂载链路 — 编译 dx12_backend_register.cpp 进探针验证：register 前槽位 null、register 后非 null 且幂等、无活跃设备时 available()=false 且报 unbound、set_active_device 后 available()=true、抽象接口收到 2 个真实 mark（1.20/0.084 ms）、teardown 不崩；④ 关闭态零开销 — strings 检索 10 个 schema 串在两库 0 命中、dumpbin 符号 0 命中，且有灵敏度对照（'DX12_Command_Buffer' 444 命中 / 'fence_wait_count' 3 符号）；⑤ 回归 — test_device_caps 4/4 PASS、test_rhi_fallback_matrix ALL PASSED，均 exit 0；⑥ 禁区 — git diff -- include/runtime src/runtime 为空，5 个改动文件全为纯追加 -0 行，新增 rhi 文件无 AI/ 引用。重点复核项见「未完成项/遗留风险」。

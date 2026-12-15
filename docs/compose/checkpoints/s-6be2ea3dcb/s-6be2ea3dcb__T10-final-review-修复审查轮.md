# T10-final-review-修复审查轮

生成时间：2026-11-20T13:33:18.858Z
> 会话：s-6be2ea3dcb

## 本轮目标
只读复核两件事：(A) T10.2 修复轮是否闭环质量轮「2 必须修 + 5 建议」；(B) 文档同步轮是否把 rhi 现状与用户 5 条裁定写对。独立实跑 + 逐行读源码 + ≥30 处锚点语义抽查。总判定：A=PASS（2 必须修全闭环、5 建议全落地）；B=PASS（5 裁定均有落点、现状重述语义与源码一致、§10 收敛、5 份文档锚点全 MISMATCH=0），但存在 2 处「交接前必修」的措辞失真（陈述的验证命令现在字面不成立）与 5 项 minor。可进入交接（先改 2 处措辞更稳）。

## 变更文件
- （只读审查轮）未修改任何文件、未构建、未改 git；仅读取源码/文档、运行已构建 exe、跑 check_anchors.ps1、只读 git 查询；检查点写入本会话正式目录。

## 关键决策
- A 判 PASS：质量轮 2 个必须修均在代码/文档层闭环且有实跑证据（编译回归消除、文档语义回填），5 条建议全部落地且逐条读码/实跑核验；test_gl_command_batch 的 1 例运行期失败与 2026-10-09 基线同断言同数值，判既有失败成立。
- B 判 PASS：5 条用户裁定均有明确落点且措辞与裁定一致（唯 e 的 §8 落点缺正文）；rhi 现状重述的行号语义抽查 30+ 处全部相符；史实更正（vk_no_fallback 零提交 / HEAD 逐候选 continue / Win priority={dx12,opengl}）经 git log -S 与 HEAD blob 核实成立；§10 收敛干净；5 份文档锚点 MISMATCH=0。
- 结论：可以进入交接；建议交接前先做 2 处「措辞失真」修补（各 1-2 行）：①把 4 处「git grep vk_no_fallback 零命中」限定为代码树；②把 §1 G5 落地检查与 §6 gate 177 的「git diff 仅含 gl_buffer_pool.h」补上 gl_resources.h 的纯注释清理。其余 5 项 minor 留下一会话。
- 本轮为只读审查，不改文件、不构建、不改 git；实跑仅用已构建产物（核过 mtime：test_gl_command_batch 20:51:24、device_caps 20:51:43、fallback_matrix 20:52:00、GL 池 20:52:28、overflow 20:52:47、dx12 池 20:53:05、vk 池 20:53:23、gpu_dense 20:56:20、rhi_dx12 20:20:09、interpreter_vs_v1 20:29:38）。

## 验证方式与结果
【A. T10.2 修复闭环：PASS】
A1 release 适配（PASS）：tests/ai/test_gl_command_batch.cpp:440 = `pool_->release(rhi::buffer_handle{std::move(out1.buffer), out1.element_count});`（:436-438 注释说明 move 必要性，:439 先存 out1_raw，:440 之后不再引用 out1 ⇒ 无残留引用）。语义核对：buffer_pool.h:45-55 的 element_count 定义为「4 字节元素=字节/4」，gpu_tensor（include/AI/network/gpu/gpu_backend.h:130-188）element_count 同为 float 元素数、size_bytes=×4 ⇒ 传 element_count 正确；buffer_handle 聚合初始化按成员顺序，buffer move 后 element_count 不受影响。全仓调用点复核：`git grep -n "release(\|acquire(" -- tests src include` + `git grep buffer_pool` ⇒ rhi::buffer_pool 的收发点只有 compute_context_vram.cpp:154(acquire)、gpu_backend.cpp:170(acquire)、test_dx12_buffer_pool.cpp 各 acquire/:196 release(handle)、test_rhi_buffer_pool.cpp 各 acquire、tests/ai/test_gl_command_batch.cpp:440；gpu_tensor→池的显式调用点确为唯一且已改为句柄 ⇒「全仓唯一」说法成立（gpu_tensor 自持 shared_ptr 经删除器回池不算调用点）。实跑 build\tests\Release\ai\test_gl_command_batch.exe（mtime 2026-11-20 20:51:24，晚于修复）→ 8 例 7 过 1 失败（f.batch_release_reacquire 2 条断言）；与 build\_p1_cmb_base.log（2026-10-09 22:42:23，7 例 6 过）第 89-103 行比对：同用例、同两条断言 `首个不一致 @idx=0 actual=0.000000 expected=0.313153`、同 `out1b.buffer.get()==out1_raw` / `expect_close` 失败、同 2 failures；仅断言行号 453/462 → 456/465（本轮新增注释+out1_raw 行致 +3）⇒「逐字相同、属既有失败」成立；且基线与本轮所有权语义等价（旧版 release 按值收 gpu_tensor，std::move 同样移出 buffer），失效机制同源。
A2 buffer_pool.md（PASS，字面小瑕）：依赖表 (:40-46) 仅 atomic/cstdint/memory/mutex/resources.h/string/vector，与 buffer_pool.h:23-30 实际 include 逐项一致；AI include 已删（:48 显式声明不再 include gpu_backend.h）；API 表 acquire/release 收发 `rhi::buffer_handle`（:80-81）并注明 move 传参；§3 新增 buffer_handle 结构表（:54-66）。锚点 16/16 MISMATCH=0 PASS。grep gpu_tensor 该文档仍有 3 处（:48/:56/:66），均为「不再 include / 不再触碰」的否定性说明，非依赖或 API 残留 ⇒ 语义 PASS，但未满足「grep 应为空」的字面判据。
A3 五条建议（全 PASS）：①gpu_backend.md:89-94 §3.1 已改 HEAD 基线（priority={dx12,opengl}、auto={dx12,gl}+注册尾部追加、vk 位归并行 C8），读 HEAD 版 context.h 逐条核实（HEAD priority 行、auto candidates 行、逐候选 continue）⇒ 与 HEAD 一致；②test_device_caps.cpp:223-231「feature_level>=120 且 !fp16_shader_compiler_available ⇒ 打印原因 + return 77」，实跑 4/4 PASSED（本机 DX12 真机，skip 分支未触发，仅代码路径核验）；③compute_context.h:111-119 成功日志仅在 backend!=opengl 时追加 gl=deferred，实跑 test_gpu_dense 日志 `backend=opengl vk=placeholder(excluded)`（无 gl=deferred）2/2 PASSED，无矛盾组合；④`git grep host_data -- include/rhi` 零命中，git diff 显示 gl_resources.h（4 行）与 resources.h（1 行）均为纯注释改写（host_data→调用方主机镜像），无行为改动；⑤context.md 已含 select_backend/probe_backend/probe_backends/create_with_fallback/create_with_fallback_or_throw/select_with_report 6 个工厂 API + §5「后端回退（C9…）」小节，锚点 4/4 PASS。

【B. 文档同步：PASS】
B4 五裁定落地：a 见 §1 G5(md:39)/§0 GL(md:22)/§3(md:85)/§5 R1(md:112)/§10 已关闭项④(md:320)，措辞即「不含 GL 能力/行为改动（除 buffer_pool 签名适配这一必需项）」；b 见 §1 G4(md:38)/§2 VK(md:72)/§4(md:101)/§9.3(md:274-275/286)，三处均写 auto={dx12,vulkan,opengl} + AI compute 恒 excluded={vulkan}；c 见 §1.2(md:55-62) 证据表带行号——LastTest.log(2026-11-15 15:44:38, 1026 行) :309=X3000(3,34)、:326=X3000(3,37) 与 _p1_cmb_base.log:89-103 均实读核对；d 见 §1.1-d(md:52)/§10-6(md:318)/gpu_backend.md:83、:282；e 见 §1.1-e(md:53)/§10-5(md:317)/gpu_backend.md:283；唯 §1.1-e 落点列写了 §8，但 §8(md:237-244) 正文未写「机型固定本机 + 换机作废」，实际落在 §10-5（minor）。
B5 现状重述准确（PASS，抽查 30+ 行号全语义相符）：context.h 278/282(priority={dx12,vulkan,opengl})/303(probe_backend)/360(probe_backends)/392/406(两工厂)/421(select_with_report)/428(候选循环)/437(is_excluded)/516(build_candidates)/523(auto 三候选)/538(preferred=dx12 {dx12,opengl})/546(build_failure_message)/565(log_selection)/589(capability_summary)；buffer_pool.h 45(handle)/64/68/162；device.h 35/50/53/55/61-63/65/215/232(9 键非纯虚、未知 false)；dx12_device.h 437/445/459/472(显式候选)/493/496(DXC 预检)/497/501/508-512(SSBO 2^bits-1)；compute_context.h 78/83/105/118/192/214/232；test_device_caps.cpp 50/102/133/171 与 test_rhi_fallback_matrix.cpp 121/181/209/242/278 实读为对应用例；CMakeLists 60/66/67。
B6 史实更正自洽（PASS，附口径问题）：`git log -S vk_no_fallback --oneline` 空输出（零提交）；`git show HEAD:include/rhi/context.h` 无 vk_no_fallback 且 priority={dx12,opengl}、auto candidates={dx12,opengl}+注册尾部追加、create/initialize 失败逐候选 try/catch+continue（HEAD:307-334）⇒ 三句史实均成立；但「git grep vk_no_fallback 零命中」在 plan md:72/:113/:279 与 gpu_backend.md:94 现在字面不成立（文档自身 6 处命中该 token），须限定为代码树。
B7 T10.2 完成度（有据；实为 10 条勾非 9）：逐条复跑——test_device_caps 4/4（21:2x 与 21:40 两次均 4/4，[CAP] 行逐字同）；test_rhi_fallback_matrix ALL PASSED EXIT=0；`git grep --untracked AI/ -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` exit 1；三池 GL 3/3、dx12 7/7、vk 9/9（另 overflow 5/5）；9 个 test_gpu_* Release exe（activation/backward_tensor/batch_norm/batch_norm_fp16/batch_recording/conv2d_gemm/conv2d/dense/dx12_cbs_silu）实跑 9/9 EXIT=0；test_interpreter_vs_v1 实跑 memcmp_fail=0 elems=1312416 EXIT=0；构建门有 exe(20:51-20:56) 与三库 lib(20:56:01/02) 时间戳佐证但无 msbuild 日志；test_rhi_dx12 实跑 5/7（vector_add(3,34)、grayscale(3,37) X3000）与豁免表一致。未见「未跑却声称通过」的用例级断言；9/9 GPU 无处可复现的日志来源（20:56 LastTest.log 只含 8 个 target、GPU 仅 test_gpu_dense 2/2），属证据可追溯性弱（本轮已独立复跑补证）。
B8 §10（PASS）：6 项均为真未决（T10.3/4、翻译器、GL 补齐、干净窗协议、驱动台账、无 DX12 真机验证）；「已关闭项」5 条与实际一致，无已裁定项残留主体。
B9 锚点复跑（PASS）：方案 SCALE=273 OK=273 MISMATCH=0；gpu_backend.md 74/74；context.md 4/4；buffer_pool.md 16/16；device.md SCALE=0（无锚点，trivially PASS）。

## 未完成项
- 交接前必修-1（措辞，1-2 行）：方案 md:72/:113/:279 与 gpu_backend.md:94 的「git grep vk_no_fallback 零命中」现字面不成立（文档自身含该 token），应改为「代码树（include/ src/ tests/）零命中」或给 grep 加路径限定；史实主体（零提交、HEAD 无该特判）已核实为真。
- 交接前必修-2（措辞，1-2 行）：方案 §1 G5 落地检查(md:39) 与 §6 T10.2 gate 177(md:177) 称 `git diff -- include/rhi/opengl/` 「只含 gl_buffer_pool.h 的签名适配」，实际还有 include/rhi/opengl/gl_resources.h 的 4 行纯注释清理（建议④）；应补注「另有 gl_resources.h/resources.h 纯注释改写，无行为改动」。
- minor-1：§1.1-e 落点列写「§8、§10-5」，但 §8(md:237-244) 正文未写「机型固定本机 RTX 5060 Laptop + 当前驱动 + 换机旧数据作废」；裁定实际落在 §10-5。建议补 1 条到 §8 或改落点列。
- minor-2：§10-6(md:318) 称 test_device_caps「三处 [SKIP] + return 77」，实为 4 个 [SKIP] 打印 + 4 个 return 77（test_device_caps.cpp:199-200/206-208/212-218/223-231）。
- minor-3：gpu_backend.md:230（§8.1③）交叉引用「是否单开一轮仍是开放项（见 §10-5）」有误——§10 第 5 行是 attention 缺口，翻译器开放项在方案 §10-2。
- minor-4：docs/开发手册/rhi/vulkan/vk_backend.md:31 与 vk_context.md:76 仍以现在时描述「context.h 的 vk_no_fallback 分支（vk 失败不回退直接抛）」，与 T10.2 已删除该分支的事实矛盾（属 vk 会话文档，不在本轮门内，但对外可见）。
- minor-5：T10.0b 证据边界与 §6 gate 176 的「9/9 Passed」引用 build/Testing/Temporary/LastTest.log(20:56) 不严密——该日志只覆盖 8 个 target，GPU 仅 test_gpu_dense 2/2；本轮已独立复跑 9/9 补证，建议把来源改写为「质量轮实跑 + 2026-11-20 21:4x 复核」。另 test_device_caps.cpp:16 注释仍引「方案 §10-2 裁定」，现无 DX12 分级在 §10-6。

## 遗留风险
（无）

## 下一步建议
回父会话（lead）：报「A=PASS、B=PASS，可进入交接」+ 交接前必修 2 项（均为措辞，各 1-2 行）+ 5 项 minor；并给出本轮独立实跑证据（status/ctest/三池/GPU 9/9/memcmp/rhi_dx12 5/7/锚点全 PASS）。

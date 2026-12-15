# T10-rhi-generic-修复轮

生成时间：2026-11-20T12:59:06.823Z
> 会话：s-6be2ea3dcb

## 本轮目标
修复质量轮 2 项必须修（test_gl_command_batch 的 buffer_pool::release 句柄适配、buffer_pool.md 语义回填）+ 采纳 5 条低风险建议（gpu_backend.md 归属措辞、test_device_caps DXC skip、compute_context 成功日志、rhi 头注释 host_data、context.md 快照），不做范围扩张（不改 GL/VK 能力/auto vk 顺序/阈值）。

## 变更文件
- tests/ai/test_gl_command_batch.cpp:440 — 必须修1：pool_->release(std::move(out1)) 改为 pool_->release(rhi::buffer_handle{std::move(out1.buffer), out1.element_count})，把 gpu_tensor 的 buffer 所有权 move 进 RHI 通用句柄（release 按值传参，拷贝会保留引用导致空转），并更新注释；target test_gl_command_batch 现可编译。
- docs/开发手册/rhi/buffer_pool.md — 必须修2：依赖表删掉 AI/network/gpu/gpu_backend.h，改为实际 include（atomic/cstdint/memory/mutex/resources.h/string/vector）+ G3 去 AI 依赖说明；API 表 acquire/release 改 rhi::buffer_handle 并补 OOM/move 语义；§3 新增 struct buffer_handle（buffer/element_count=字节/4/size_bytes=×4/explicit bool/reset、shared_ptr<buffer> 轻量包装与自定义删除器归还路径）。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — 建议1：§3.1 纠正归属（HEAD 提交基线 Win priority={dx12,opengl}、auto={dx12,gl}；vulkan 位由并行 C8 会话加入，工作树现状为 dx12→vulkan→opengl；注明 auto 的 vk 位随 C8 变化、AI compute 恒 excluded={vulkan} 不受影响）；同步修正因 compute_context.h 行位移的锚点（:185→:192、:225→:232）与成功日志锚点（:111→:118）。
- tests/rhi/test_device_caps.cpp — 建议2：feature_level≥12_0 但 fp16_shader_compiler_available(DXC)=0 时打印具体原因并 return 77（CTest SKIP），不再硬失败；feature_level<120 分支保持原样。
- include/AI/neural_network/compute/compute_context.h — 建议3：成功日志改为只在 backend != opengl 时追加 gl=deferred(capability)（无 DX12 机器实际选中 GL 时不再自相矛盾）；失败路径日志不变。
- include/rhi/opengl/gl_buffer_pool.h、include/rhi/opengl/gl_resources.h、include/rhi/resources.h — 建议4：9 处纯注释 gpu_tensor.host_data/host_data 清理为「调用方主机镜像」（gl_buffer_pool.h:9/19/113/122/312/420、gl_resources.h:163/223、resources.h:41），不改任何行为。
- docs/开发手册/rhi/context.md — 建议5：重写自动生成的乱码 API 表为当前实现（select_backend / probe_backend / probe_backends / create_with_fallback / create_with_fallback_or_throw / select_with_report 含 excluded 与逐候选回退），并在 §5 新增「后端回退（C9：逐候选回退，无按后端特判）」小节（build_candidates :516、excluded 分支 :437、build_failure_message :546、log_selection :565）。

## 关键决策
- 必须修1 采用聚合初始化 rhi::buffer_handle{std::move(out1.buffer), out1.element_count}（buffer_handle 为独立结构体，无 gpu_tensor 转换构造；全仓 grep release(/acquire( 确认这是唯一 gpu_tensor→池调用点，无隐式转换遗留假设）
- 全仓 rhi::buffer_pool::release 调用点核查：tests/rhi/test_dx12_buffer_pool.cpp:196（buffer_handle）、compute_context_vram.cpp/gpu_backend.cpp 只 acquire 后取 handle.buffer 或 move，均与新签名一致；tests/rhi/test_rhi_vk_buffer_pool.cpp 同款句柄
- test_device_caps skip 门只针对 DXC（按父会话指令字面），未把 fp16_device_support 一并纳入 skip 分档（避免阈值扩张）
- compute_context 成功日志仅对 opengl 条件化；失败路径保留 gl=deferred(capability)（无选中后端时不构成矛盾，且为既定策略标签）
- context.md 因原为自动生成乱码快照且零锚点，重写为人工可读 API 表 + 4 条已核验锚点（脚本 PASS）
- 未触碰 include/rhi/opengl/gl_buffer_pool.h 的签名适配本身（GL 池 vs G5 待用户裁定项保持原样）、未改 auto vk 顺序、未改阈值、未扩 GL 功能

## 验证方式与结果
构建（build 工具，cmake --build build --config Release，8 targets）：test_gl_command_batch、test_device_caps、test_rhi_fallback_matrix、test_rhi_buffer_pool、test_gl_buffer_pool_overflow、test_dx12_buffer_pool、test_rhi_vk_buffer_pool、test_gpu_dense 全部产出 exe（时间戳 20:51-20:56），mylib_rhi_dx12/opengl/vulkan 三库同步重建（mylib_rhi 为接口目标无独立 vcxproj），无 error C/LNK。ctest -C Release 8 项：7 Passed、1 Failed（test_gl_command_batch）。test_gl_command_batch 实跑 8 用例 7 过 1 失败（f.batch_release_reacquire）；经核对 build/_p1_cmb_base.log（2026-10-09 22:42）于 T10.2/T7 之前即同样 2 failures、同 actual=0.000000 expected=0.313153、同两条断言 ⇒ 既有运行期失败，非本次句柄适配引入；编译回归已消除。test_device_caps 4/4 PASSED（[CAP] backend=3 feature_level=122 fp16=1(dev=1,compiler=1)，probe dx12 available=1，3 后端 probe_backends 打印）；test_rhi_fallback_matrix == ALL PASSED ==（含 fallback opengl 穿透 vk、all_fail no-throw/or_throw）；test_rhi_buffer_pool/test_gpu_dense（2/2，日志确认 backend=opengl 时不再打 gl=deferred）/test_dx12_buffer_pool/test_rhi_vk_buffer_pool/test_gl_buffer_pool_overflow 均 Passed。锚点：buffer_pool.md SCALE=16 OK=16 MISMATCH=0 PASS；gpu_backend.md SCALE=75 OK=75 MISMATCH=0 PASS；context.md SCALE=4 OK=4 MISMATCH=0 PASS。git status：96 行 = 基线 92 行 + 本次改到的 4 个原干净文件（tests/ai/test_gl_command_batch.cpp、docs/开发手册/rhi/context.md、include/rhi/opengl/gl_resources.h、include/rhi/resources.h），其余改动文件均在既有 92 行清单内，无额外文件。

## 未完成项
- test_gl_command_batch f.batch_release_reacquire 运行期失败为既有（2026-10-09 日志同签名），本轮未修（不在授权范围）；如需修另立任务
- 质量轮建议中未分配给本轮的项保持原样：GL/VK get_device_info 未填 info.backend（建议-2/4）、计划门措辞豁免（待用户裁定）
- 并行 vk/C8 会话与 lead docs 改动未回滚，工作树仍共享

## 遗留风险
- build 输出被截断，靠 exe 时间戳（20:51-20:56）+ lib 输出与无 error C/LNK 判定成功，未保留完整 msbuild 日志
- 并行会话持续改工作树，test_gl_command_batch 仅定向构建；其他受 compute_context.h 影响的 target 未全量构建
- test_device_caps 的 DXC skip 分支本机为 DX12 真机未触发，仅代码路径审查；无 DX12 机器实测仍缺

## 下一步建议
回父会话（lead）摘要：2 项必须修完成并验证、5 条建议采纳、构建/用例/锚点/git status 证据齐备；提请裁定 GL 池 vs G5、auto vk 顺序、既有失败豁免。

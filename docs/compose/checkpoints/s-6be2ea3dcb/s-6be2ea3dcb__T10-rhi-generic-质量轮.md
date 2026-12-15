# T10-rhi-generic-质量轮

生成时间：2026-11-20T12:45:49.138Z
> 会话：s-6be2ea3dcb

## 本轮目标
T10.2 独立只读质量轮：逐条复核 G8 设备能力 API、probe_backend 注册≠可用、G3 buffer_pool 去 AI 依赖、C9 回退语义、test_rhi_dx12 2 例既有失败、v1/v2 GPU 回归+位级、GL 池签名适配越界判定、两份文档语义、范围与卫生。总体判定：未通过（2 项必须修、3 项待用户裁定/门措辞需修订、4 项建议）。

## 变更文件
- 只读质量轮，未修改任何文件；检查点写入本会话正式目录（T10-rhi-generic-质量轮）。

## 关键决策
- 判定：未通过（2 必须修 + 3 待裁定 + 6 建议）；T10.2 的核心实现（G8/G3/C9/probe）经独立实跑与源码核对成立，但存在 1 个既有测试目标编译回归和 1 份文档语义未回填。
- test_rhi_dx12 2 例失败确认为既有（11/15 LastTest.log 同 5/7 同列 X3000 + HEAD README 2026-08-21 记录），且与 dense (3,33) 同根因（[numthreads] 属性落到首资源声明，':' 列号随首资源名长度 33/34/37 精确位移）。
- GL 池 10 行改动判为 G3 必需接口适配而非能力扩张，但字面违反 G5，交用户裁定。
- buffer_pool.md 锚点 PASS 但语义 FAIL：锚点只验 token 不验语义，本轮语义抽查抓到依赖表/API 表仍是旧 AI 类型。

## 验证方式与结果
【只读验证，未改文件/未构建/未改 git】HEAD=d9425474，git status 92 行（与实现轮自述一致）。

1) G8 设备能力（PASS）：git diff include/rhi/device.h 显示新增 8 字段全部追加在既有 dedicated_system_memory 之后，device_name/workgroup/SSBO/显存位置语义未动；supports_capability(key) 为非纯虚默认实现（未知键 false，9 个键由 device_info 派生），无任何后端覆写；supports_feature 仍 10 项图形表、能力键（fp16_native/feature_level_12_0/compute_queue）在 supports_feature 下为 false（test_device_caps 断言）。DX12 侧为真值：dx12_device.h 用显式候选数组查 feature level、OPTIONS4 Native16BitShaderOps、DXC 预检、get_compute_command_queue、2^MaxGPUVirtualAddressBitsPerResource-1、DXGI GetDesc1 按 LUID 取显存/名。实跑 test_device_caps.exe → 4/4 PASSED，[CAP] device_info: backend=3 name="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248（与方案 §7 探针值和 G8 门一致，非占位）。小瑕：GL/VK 的 get_device_info 未填 info.backend（仍 none），建议补。

2) 注册≠可用（PASS）：probe_backend 代码真做 is_backend_registered→create(try/catch)→initialize(try/catch)→shutdown（失败与成功都 shutdown）；每个失败路径都写 reason（未注册/创建异常/创建返回空上下文/initialize 异常/initialize 失败）；available()=registered&&created&&initialized；probe_backends 用 build_candidates(auto) 逐候选直探。实跑 test_device_caps：probe(directx12) registered=1 created=1 initialized=1 available=1 reason=""；未注册 webui available=0 且 reason 非空（断言通过）；probe_backends 打印 3 行。

3) G3 去 AI 依赖（PASS）：`git grep -n --untracked "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` 无匹配（exit 1，含未跟踪 vk 目录）。rhi::buffer_handle 保留原 element_count=字节/4、size_bytes()=element_count*4、reset、bool；GL/DX12 池 diff 仅签名与删除 host_data 预填（2 幂分桶、pending 延迟退役、epoch 水位、LRU/OOM 救援、generation 均未动）；VK 池（未跟踪）同款签名、bucket_key/retire_until/LRU 保留。两处 AI 适配点 diff 为纯句柄适配（compute_context_vram: handle.buffer；gpu_backend: buf.buffer=move(handle.buffer)，host_data 本层已 resize，OOM 返回空 buffer 旧语义不变）。实跑：GL 池 test_rhi_buffer_pool 3/3 PASSED；dx12 池 7/7 PASSED；vk 池 9/9 PASSED；GL 池溢出状态机 5/5 PASSED。

4) C9 回退语义（PASS，④仅源码证据）：git grep vk_no_fallback 全仓 0 命中（特判已删）；select_with_report 对 excluded/未注册/create 异常/空 ctx/initialize 异常/initialize false 全部记 reason 后 continue（失败候选均 shutdown）；create_with_fallback 全失败返回 nullptr（旧契约），create_with_fallback_or_throw 抛 rhi_error 且文案含候选链+逐候选原因；build_candidates(preferred=dx12)={dx12,opengl} 不含 vk，auto={dx12,vk,gl} 且 vk 失败不挡路。实跑 test_rhi_fallback_matrix → ALL PASSED（含 fallback_no_vk_throw 5 段；vk_excluded 正反证：不排除时 vk 会被选中、排除后绝不选 vk；dx12_preferred 链=dx12,opengl；all_fail：no-throw nullptr + or_throw 文案含 DirectX12/OpenGL/initialize 失败）；test_rhi_register_fallback EXIT=0。compute_context::initialize 传 excluded={vulkan}（compute_context.h:78）并在选择期 try/catch 降级 last_error_+return false，available()=initialized_&&device_&&dispatcher_ ⇒ 源码满足 available()==false 不抛穿（未做运行期注入用例）。

5) test_rhi_dx12 2 例失败（PASS：确认既有）：本机实跑 5/7 FAILED vector_add(3,34 X3000)、grayscale_conversion(3,37 X3000)。既有证据：①build/tests/rhi/Testing/Temporary/LastTest.log（2026-11-15 15:44，早于 T10.2）同一 5/7、同样两条 error X3000 同列；②HEAD 版 include/rhi/directx12/README.md:697（记为 2026-08-21 确认）明写 vector_add/grayscale_conversion 因翻译器 X3000 失败。与 dense (3,33) 同根因判定：三例报错 token 均为首个资源声明 `RWStructuredBuffer<float> <name> : register(u0);` 的 ':'，列号随首资源名长度精确位移（Input=5→33、InputA=6→34、InputRGBA=9→37）⇒ [numthreads] 就地替换后属性落到资源声明而非 main，即 R4 记录的 dx12_shader.h:587 翻译缺陷；dense 19:06 批同型 (3,33)。结论：非 T10.2 引入，但「rhi 全绿」字面不成立。

6) v1/v2 GPU 回归+位级（部分 PASS）：实跑 9 个已构建代表用例 ctest -R "^test_gpu_(dense|conv2d|conv2d_gemm|batch_norm|batch_norm_fp16|backward_tensor|dx12_cbs_silu|activation|batch_recording)$" → 9/9 Passed（activation/dx12_cbs_silu/dense/batch_norm/batch_norm_fp16/conv2d/conv2d_gemm/batch_recording/backward_tensor）。全量 ctest -R "^test_gpu_" → 9/30 Passed、21 Not Run（仅这 9 个 Release exe 已构建，其余目标在只读轮不能构建；之前 11/15 Debug 旧 exe 不算）。计划 G1「31 个 test_gpu_* 全绿」在本轮无法取证。test_interpreter_vs_v1.exe → EXIT=0，[@96/@160/@640] memcmp_fail=0，TOTAL memcmp_fail=0 elems=1312416，repeat 双跑位级一致。

7) GL 池签名适配 vs G5（待裁定）：diff 仅 include/rhi/opengl/gl_buffer_pool.h 10 行（acquire 返回/ release 收 rhi::buffer_handle、删 host_data.resize、注释），src/rhi_opengl 未改；无能力扩张/行为改动（分桶/延迟退役/epoch 逐字未变）。判定：这是 G3 去 AI 依赖的**唯一可行**接口适配（抽象基类换签名后所有实现必须跟），不是越界能力改动；但它字面违反 G5「T10.2 git diff 不含 include/rhi/opengl/** 的语义改动」——G3 与 G5 在接口层天然冲突，须用户裁定。读法 A（接受为必需适配）：G5 门改措辞为「不含 GL 能力/行为改动（除 G3 必需的 buffer_pool 签名适配）」，无需回滚，但需确认 host_data 预填移除无外部消费者（仓内已核：仅测试，且只用 .buffer）；读法 B（严格字面）：判越界，需回滚 GL 池——但回滚即无法实现 rhi::buffer_pool 去 AI 抽象（要么恢复 AI 依赖，要么为 GL 另造适配层），实质等于推翻 G3。另：auto 优先级 Win 由 HEAD 的 dx12→gl 变为 dx12→vk→gl、vk 位提到 gl 前，是并行 vk 会话 C8 的改动（test_rhi_register_fallback ④ 注释自证），非 T10.2；对 AI compute 无影响（excluded），但通用 RHI auto 在 vk 可 initialize 时会选 vk 而非 gl，若「GL 次选不被 vk 挡路」按通读口径则残留挡路（vk initialize 失败场景已被 fallback_no_vk_throw 覆盖）。

8) 文档（gpu_backend.md PASS（1 处归属不实），buffer_pool.md FAIL）：两份锚点各跑一次 check_anchors.ps1 → gpu_backend.md SCALE=76 OK=76 MISMATCH=0 PASS；buffer_pool.md SCALE=16 OK=16 MISMATCH=0 PASS。gpu_backend.md 语义抽查 11 处（probe 真实三段、feature_level 显式候选、fp16 两层、compute_queue、SSBO 2^bits-1 与实测 1099511627775、9 个能力键、[CAP] 行与实跑逐字一致、选择日志格式、preferred=dx12 回退 gl、§8.3 9 处 not_implemented（实计 9）、§9 命令）均与实现一致；仅 §3.1（md:91-92）把「T10.2 前 Win 优先级 = dx12→vulkan→opengl / auto 候选 {dx12, vulkan, gl}」写成既有事实——HEAD 实为 priority={dx12,opengl}、auto={dx12,gl}+尾部追加已注册项，vk 进优先级是并行会话改动，需改归属措辞。buffer_pool.md 锚点虽 PASS 但语义仍是改前：md:43 依赖表仍列 `AI/network/gpu/gpu_backend.h`；md:61-62 API 表仍为 `AI::network::gpu::gpu_tensor acquire/release`；§3 无 rhi::buffer_handle——与 G3 直接矛盾，必须修。另 docs/开发手册/rhi/context.md（不在本轮门内）仍内嵌旧版 select_backend/create_with_fallback 快照（无 excluded/无逐候选报告），建议同步。

9) 范围与卫生（FAIL：1 项必须修）：T10.2 生产 hunk 无 #if 0（全仓仅 compute_context.h:128 旧注释提到）、无注释掉分支、无 printf/cout/TODO/FIXME 残留；rhi 无 AI include；新增测试仅 2 个（test_device_caps.cpp、test_rhi_fallback_matrix.cpp；tests/rhi 下另 4 个 vk 测试属并行会话）；git status 92 行与自述一致、T10.2 增量可归因。但发现**既有测试目标编译被签名变更打断**：tests/ai/test_gl_command_batch.cpp:439 `pool_->release(std::move(out1))`，out1 为 AI::network::gpu::gpu_tensor（无到 rhi::buffer_handle 的转换），而 release 现只收 buffer_handle ⇒ 目标（build/tests/ai/test_gl_command_batch.vcxproj 已配置、10/22 曾编译 Debug obj）现在必然编译失败；实现轮只定向构建了 9+9 个 target，未覆盖此目标。必须修（1 行：包成 rhi::buffer_handle{out1.buffer, out1.element_count} 或等价适配）。另有若干 rhi 头注释仍写 gpu_tensor.host_data（纯注释、非依赖；建议清理）。

## 未完成项
- 必须修-1：tests/ai/test_gl_command_batch.cpp:439 传 gpu_tensor 给 rhi::buffer_pool::release(buffer_handle) ⇒ 目标编译失败；修后把该 target 纳入构建/ctest 验证（G3「构建绿」不再有例外）。
- 必须修-2：docs/开发手册/rhi/buffer_pool.md 依赖表(md:43)与 API 表(md:61-62)仍是 AI gpu_tensor/旧 include；改为 rhi::buffer_handle + 新 include 清单（resources.h），§3 补 buffer_handle 类型；再跑锚点。
- 待用户裁定-1：include/rhi/opengl/gl_buffer_pool.h 10 行签名适配 vs G5 字面门。建议裁定为「G3 必需适配、非语义改动」，并把 G5 检查改为排除 buffer_pool 接口签名；若裁定越界则需回滚并重议 G3（实际不可行）。
- 待用户裁定-2：并行 vk 会话把 Win auto 优先级改为 dx12→vulkan→opengl（HEAD 为 dx12→gl）；AI compute 已 excluded 不受影响，但通用 RHI auto 在 vk 可 initialize 时会优先 vk（9 处 not_implemented）而非 gl。请裁定是否保留该顺序（C8）。
- 待用户裁定-3：计划门措辞与实际证据冲突需修订：G3 的 `ctest -R "^test_rhi" 全 0` 与既有 test_rhi_dx12 2 例失败不可同时成立；G1 的「31 个 test_gpu_* 全绿」本轮只有 9 个 exe 可跑（21 Not Run）。建议把 2 例列既有豁免、其余在可构建环境补跑。
- 建议-1：gpu_backend.md §3.1(md:91-92) 把 vk 进优先级写成「T10.2 前既有/不变」，与 HEAD 不符，改为「T10.2 前 {dx12,gl}；vk 位由并行 C8 会话新增」。
- 建议-2：GL/VK 的 get_device_info 未填 info.backend（DX12 填了）；建议三后端统一填，免调用方误读 none。
- 建议-3：test_device_caps 在 feature_level>=120 但无 DXC 的机器会硬失败（断言 fp16/DXC 必真）而非 skip；建议改为 skip/分档门。
- 建议-4：compute_context 成功日志无条件打 `gl=deferred(capability)`，在无 DX12 机器上实际选中 gl 时自相矛盾（v1/v2 GL 路径仍用 compute_context）；建议按 backend 条件输出。
- 建议-5：rhi 头注释仍多处引用 `gpu_tensor.host_data`（gl_buffer_pool.h:9/19/113/122/312/420、gl_resources.h:163/223、resources.h:41），G3 后应为「调用方主机镜像」；纯注释建议清理。
- 建议-6：docs/开发手册/rhi/context.md 仍内嵌旧版 select_backend/create_with_fallback 源码快照，已被本轮重写，建议文档同步轮更新。
- 未验证限制：只读轮不能构建，21 个 test_gpu_* 目标未跑；compute_context 的 C9 异常边界仅源码核对（无可注入用例）；无 DX12 机器的 skip 分支未真机验证。

## 遗留风险
- test_gl_command_batch 编译回归未在实现轮构建中暴露：说明「定向构建」的验收方法会漏掉受签名变更影响的既有 target，后续同类接口改动应 grep 全仓调用点并按 target 构建。
- 并行会话（vk C8）与 T10.2 共用工作树：select_backend 优先级、test_rhi_register_fallback 等改动归属混杂；质量轮按「T10.2 hunk」判，但合入顺序若不同结论可能变化。
- 剩余 21 个 test_gpu_* 未跑，G1「31 个全绿」仍是未取证门。
- 无 DX12 机器 skip 分支、compute_context C9 边界仍无运行期证据。

## 下一步建议
lead 修复轮：①修 test_gl_command_batch 的 release 适配并构建该 target；②改 buffer_pool.md 的依赖/API 表 + buffer_handle 段落并复跑锚点；③把 gpu_backend.md §3.1 归属措辞改对；④征用户裁定 GL 池适配/G5 门、auto vk 顺序、计划门豁免；⑤在可构建环境补跑剩余 test_gpu_* 全量。

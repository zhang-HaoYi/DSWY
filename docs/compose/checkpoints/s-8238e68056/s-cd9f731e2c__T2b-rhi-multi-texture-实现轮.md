# T2b-rhi-multi-texture-实现轮

生成时间：2026-12-19T02:09:38.559Z
> 会话：s-cd9f731e2c

## 本轮目标
按 docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md §6 T2（总方案 T2b）落地 rhi 多贴图绑定：resources.h 新增带默认实现的非纯虚 bind_graphics_texture_table（默认体循环调旧接口，旧路径逐位不变）；DX12 建设备级共享 shader-visible SRV 表堆（容量 64，先例 m_dsv_heap），override 内 CopyDescriptorsSimple 拷 N 个 SRV → SetDescriptorHeaps → SetGraphicsRootDescriptorTable；GL 走默认实现；根签名 srv_count 仍由 refl->textures 反射自动决定，不改构建逻辑；同步 DX12 README 与 docs/rhi_dev_log.md，并在既有 test_rhi_dx12 目标内新增 4 条用例钉住新行为。

## 变更文件
- include/rhi/resources.h — 新增一个非纯虚虚函数 bind_graphics_texture_table（+20 行）。默认体循环 count 次调既有 bind_graphics_texture(first_slot + i, textures[i])，textures 为 nullptr 或 count 为 0 直接返回。既有四个调用方零改动、旧路径行为逐位不变；GL / WebUI / 调试包装不写 override 即走默认体
- include/rhi/directx12/dx12_context.h — 新增设备级共享 shader-visible SRV 表堆（+77 行）：k_srv_table_capacity = 64 常量、ensure_srv_table_heap() 幂等懒建、get_srv_table_heap / get_srv_table_cpu_handle / get_srv_table_gpu_handle / srv_table_capacity / get_srv_table_descriptor_size 访问器、m_srv_table_heap 与 m_srv_table_descriptor_size 成员；create_descriptor_heaps() 末尾挂建堆（失败 _war 不阻断）、shutdown() 内 Reset 释放。归属口径与既有 m_dsv_heap 同构
- include/rhi/directx12/dx12_command.h — 覆写 bind_graphics_texture_table（+89 行）：逐槽 ID3D12Device::CopyDescriptorsSimple 把各纹理自己的 SRV 拷进表堆连续 N 槽 → SetDescriptorHeaps 一次 → SetGraphicsRootDescriptorTable 指向该段起始槽。槽位用环形游标 m_srv_table_cursor 分配（begin() 复位为 0，录满 64 槽回绕并打 RHI_TRACE 告警），避免同段录制内重写同一槽覆盖先录 draw 的贴图；空指针槽拷本批第一个有效 SRV 占位；三处退化路径（无 context/device、表堆不可用、整批无有效 SRV）退回基类默认实现。另补 <algorithm> 包含（std::min）
- include/rhi/directx12/dx12_pipeline.h — 新增只读查询 get_srv_table_descriptor_count() 与成员 m_srv_table_descriptor_count（+9 行），把原本局部化的 srv_count 暴露出来供测试断言反射结果。根签名构建逻辑本身零改动
- include/rhi/directx12/dx12_resources.h — 新增 dx12_texture::get_srv_cpu_handle()（+10 行），供 CopyDescriptorsSimple 取源描述符；未建好 SRV 时返回空句柄（ptr == 0），调用方据此跳过该槽位
- tests/rhi/test_rhi_dx12.cpp — 在既有目标内新增 4 条用例（+521 行，未新增测试目标）：default_table_bind_equals_sequential_single_binds（纯 CPU 桩，默认实现 vs N 次旧接口的槽号/指针序列逐项相同、非零 first_slot 递增、count=0 与 nullptr 零调用）、shared_srv_table_heap_lifecycle（容量 64、懒建幂等、槽 1 > 槽 0、越界返回空句柄）、three_slot_reflection_sets_srv_count_three（三槽 HLSL ⇒ 反射 textures=3、srv_count=3、根参数索引=1）、three_slot_bind_and_sample_end_to_end（三纯色纹理经表绑定真被采样，主路径读回 (255,255,255)，判别力对照 t0 换黑后读回 (0,255,255)）
- include/rhi/directx12/README.md — 新增 §12b「多贴图绑定与设备级共享 SRV 表堆（T2b，2026-12-19）」（+62 行）：抽象面只增不改表、表堆生命周期表、表绑定覆写三步、环形槽位分配与已知限制、空指针槽占位、三处退化路径、根签名 srv_count 未动、采样器未新增、四条例测试取证表
- docs/rhi_dev_log.md — 追加「T2b：rhi 多贴图绑定 + 设备级共享 SRV 表堆（2026-12-19 实现轮）」（+77 行）：抽象面、表堆、覆写与环形分配、根签名未动、测试取证表、预存失败 C11 登记
- docs/开发手册/rhi/resources.md — command_buffer API 表补 bind_graphics_texture_table 一行（+1 行），标注非纯虚带默认实现与两后端口径
- docs/开发手册/rhi/directx12/dx12_command.md — dx12_command_buffer API 表补 bind_graphics_texture_table override 一行（+1 行）
- docs/开发手册/rhi/directx12/dx12_context.md — dx12_context API 表补 6 行表堆访问器（+6 行）

## 关键决策
- CopyDescriptorsSimple 是 ID3D12Device 的成员而非 ID3D12GraphicsCommandList 的成员：首版误挂在命令列表上，编译报 C2039「不是 ID3D12GraphicsCommandList 的成员」，已改正为 m_device->CopyDescriptorsSimple
- 槽位分配用环形游标而非固定槽 0..N-1：CopyDescriptorsSimple 是设备侧 CPU 立即拷贝，而 GPU 在 ExecuteCommandLists 之后才读堆 ⇒ 同段录制里第二次绑同一槽会覆盖第一次内容，先录的 draw 会读到后绑的贴图。改为每次绑定从游标取一段连续 N 槽并前移，begin() 复位为 0，录满 64 槽才回绕并告警。已知限制：一段录制内绑定超过 21 次（64/3）时可能失真；方案 §5 已登记退路「三元组缓存表槽」，本轮不做
- 表堆容量 64 按方案原文；归属口径与既有 m_dsv_heap 完全同构（上下文持有、命令侧只写槽、shutdown 释放），未另立平行生命周期
- 为让测试能断言「反射自动决定 srv_count」，在 dx12_pipeline_layout 上新增只读查询 get_srv_table_descriptor_count()。原代码把 srv_count 局部化在 create_root_signature 内，测试无法取证；这是取证需要的只读暴露，根签名构建逻辑本身零改动
- 退化路径三处一律调 command_buffer::bind_graphics_texture_table(...) 走基类默认体（即逐槽旧接口），保证任何降级情形下行为与旧路径逐位一致，不静默丢绑定
- 空指针槽位拷「本批第一个有效 SRV」占位，不留未初始化描述符槽（否则着色器采样到非法描述符）；整批无一有效 SRV 则整体退回默认实现
- 判别力对照是本轮特意加的：只断言「主路径读回白色」无法排除「着色器根本没采样、输出恒白」这种恒真断言，把 t0 换成黑纹理后红通道归零（实测 255→0）才证明三个槽位真的按顺序绑到了三张表项上
- 未新增测试目标（C2）：4 条用例全部加进既有 test_rhi_dx12 目标，tests/rhi/CMakeLists.txt 与 tests/engine/CMakeLists.txt 零 diff

## 验证方式与结果
【构建（真实执行）】全部用 build 工具在固定 build 目录（VS 18 2026 / x64 / Release）串行执行，每次启动前先确认无活跃 cmake/MSBuild/ninja/cl/link 进程。全程未换构建目录、未改 ACL/完整性级别、未关安全策略、未使用 sandbox_permissions、无 LNK1104。
1) cmake --build build --config Release --target mylib_rhi → exit 0，mylib_rhi.vcxproj -> build\src\rhi\Release\mylib_rhi.lib，零错误。
2) cmake --build build --config Release --target test_rhi_dx12（首次）→ exit 1，唯一错误：dx12_command.h(809,33): error C2039: "CopyDescriptorsSimple": 不是 "ID3D12GraphicsCommandList" 的成员。定性：我把设备侧 API 误挂在命令列表上。修复：改 m_device->CopyDescriptorsSimple 并补环形槽位分配。
3) cmake --build build --config Release --target test_rhi_dx12（第二次）→ exit 0，test_rhi_dx12.vcxproj -> build\tests\Release\rhi\test_rhi_dx12.exe。仅既有 LNK4075 与 C4530 警告，无新增警告类别。
4) cmake --build build --config Release --target test_rhi_dx12（第三次，加判别力对照后）→ exit 0。
5) cmake --build build --config Release --target test_rhi_dx12（第四次，修同态屏障后）→ exit 0。
6) cmake --build build --config Release --target test_model_dispatcher test_ecs test_engine_runtime test_coordinate test_context_spike test_ui_canvas_bridge → exit 0，六个目标全部产出 exe（mylib_engine 一并重编，rhi 头变更未引入任何编译回归）。

【ctest（真实执行，跑了两轮）】
ctest --test-dir build/tests/engine -C Release --output-on-failure
第一轮：「100% tests passed, 0 tests failed out of 8」，Total Test time (real) = 23.17 sec。
第二轮（文档改完后复跑）：「100% tests passed, 0 tests failed out of 8」，Total Test time (real) = 55.29 sec。
逐目标两轮均 Passed：test_coordinate 0.11s｜test_context_spike 0.92s｜test_context_host 5.67s｜test_ui_canvas_bridge 15.25s｜test_engine_runtime 0.30s｜test_ecs 0.42s｜test_depth_backproject_cv 0.14s｜test_model_dispatcher 0.35s。基线 8/8 保持全绿。

【新增用例实跑】build\tests\Release\rhi\test_rhi_dx12.exe → 「[==========] 11 tests ran」「[  PASSED  ] 9」「[  FAILED  ] 2」，EXITCODE=1。11 = 既有 7 + 本轮新增 4，4 条新增全部 OK：
  [       OK ] rhi_multi_texture.default_table_bind_equals_sequential_single_binds
  [       OK ] dx12_compute_fixture.shared_srv_table_heap_lifecycle
  [       OK ] dx12_compute_fixture.three_slot_reflection_sets_srv_count_three
  [       OK ] dx12_compute_fixture.three_slot_bind_and_sample_end_to_end
端到端用例的真实输出两行：[T2b 三槽读回] 主路径 rgba=255,255,255,255 与 [T2b 三槽读回] 对照(t0=黑) rgba=0,255,255,255 —— 判别力成立。

【P-T2 五条质量门自检结论（逐条）】
① device.h/types.h 零 hunk；resources.h 仅一个带默认实现的虚函数 —— 通过。git diff --numstat include/rhi/device.h 无输出（零 hunk）；include/rhi/types.h 有 3/1 但内容是与本轮无关的用户并行改动（第 552 行附近 MYLIB_PERF_FENCE_STATS 注释措辞，git diff 已逐行核对），非本次 hunk。resources.h diff 全文核对：唯一新增块是 bind_graphics_texture_table 声明 + 默认体（+20/-0），非纯虚、默认体循环调旧接口，既有声明签名零改动。
② ui_canvas_bridge.cpp、rhi_ui_renderer.cpp 零 hunk，旧路径行为逐位不变 —— 通过。git diff --numstat src/engine/ui_canvas_bridge.cpp src/ui_rhi/rhi_ui_renderer.cpp 无任何输出（两文件零 hunk）；preview_app.cpp 同样零 hunk。旧路径行为不变的直接证据是第 1 条新增用例：默认实现的调用序列与 N 次单槽旧接口调用逐项相同（槽号 + 纹理指针），另有非零 first_slot 递增、count=0 与 nullptr 零调用三项边界断言。
③ DX12 三槽绑定可用：HLSL 声明 t0/t1/t2 ⇒ srv_count=3，无需改根签名构建逻辑 —— 通过。three_slot_reflection_sets_srv_count_three 实测反射 textures.size()==3（binding 0/1/2 逐一断言）、get_srv_table_descriptor_count()==3、get_srv_table_root_index()==1、根签名非空。dx12_pipeline.h 的 create_root_signature 反射循环体零改动（只加了赋值一行把已有的局部 srv_count 存进成员，供只读取证）。three_slot_bind_and_sample_end_to_end 进一步证明三槽真被采样。
④ 表堆初始化/shutdown 生命周期完整，end_ui_render_pass 后无悬垂 descriptor —— 通过（生命周期部分）+ 如实标注（end_ui_render_pass 部分）。初始化：ensure_srv_table_heap() 幂等，shared_srv_table_heap_lifecycle 实测重复调用仍成功、槽 1 > 槽 0、越界（64 与 1000）返回空句柄。shutdown：dx12_context::shutdown() 内 m_srv_table_heap.Reset() + 步长归零。悬垂面：表堆由上下文持有，命令侧只写槽、不持有堆指针；bind_graphics_texture_table 每次调用都重新经 m_context->get_srv_table_heap() 取堆，不缓存裸指针；end_ui_render_pass 本身不触碰表堆（未改该方法）。如实标注：夹具 tear_down 走 shutdown，debug layer 在 Release 下未开启（MYLIB_DEBUG_LAYER=ON 但 dx12_context 的 EnableDebugLayer 全在 #ifdef _DEBUG 内），故「debug layer 零 ERROR」这一条本轮无法以自动化方式取证。
⑤ 三张贴图共用静态采样器 s0，不新增 —— 通过。dx12_pipeline.h 的 static_samplers 段零 hunk（git diff 逐行核对，+9 行全在 srv_count 赋值与 getter/成员声明处）；测试 HLSL 三槽用例显式只用 register(s0) 一个 SamplerState。

【自检红线核对（git diff --stat 逐文件行数）】
include/rhi/resources.h +20/-0｜include/rhi/directx12/dx12_context.h +77/-0｜include/rhi/directx12/dx12_command.h +89/-0｜include/rhi/directx12/dx12_pipeline.h +9/-0｜include/rhi/directx12/dx12_resources.h +10/-0｜tests/rhi/test_rhi_dx12.cpp +521/-0｜include/rhi/directx12/README.md +62/-0｜docs/rhi_dev_log.md +77/-0｜docs/开发手册/rhi/resources.md +1/-0｜docs/开发手册/rhi/directx12/dx12_command.md +1/-0｜docs/开发手册/rhi/directx12/dx12_context.md +6/-0。合计 11 文件、+873/-0，全部纯新增，零删除、零既有行改写。
红线文件零 hunk 复核：include/rhi/device.h（零）、src/engine/ui_canvas_bridge.cpp（零）、src/ui_rhi/rhi_ui_renderer.cpp（零）、examples/云杼/模型预览/preview_app.cpp（零）。tests/engine/test_context_host.cpp 未触碰。tests/rhi/CMakeLists.txt 与 tests/engine/CMakeLists.txt 零 diff（未新增测试目标）。

【注释规范 §3.2 自检】对 6 个代码文件（resources.h / dx12_context.h / dx12_command.h / dx12_pipeline.h / dx12_resources.h / test_rhi_dx12.cpp）的 git diff -U0 新增行逐行筛：+ 行数分别为 20/77/89/9/10/521，命中 ** 0 条、反引号 0 条、三反引号 0 条、emoji 0 条（窄集合 [\u2600-\u27BF\u2B00-\u2BFF\uFE0F] 与代理对 0 条）。md 文档按 §6.2 允许 Markdown 排版，未受 §3.2 约束。

【工作区实测】git status --porcelain 开工时 109 项，收工时 122 项（净增 13 项：本轮 11 个文件从未跟踪/M 变为 M，其中 docs/rhi_dev_log.md、include/rhi/directx12/README.md、docs/开发手册/rhi/resources.md、docs/开发手册/rhi/directx12/dx12_command.md、docs/开发手册/rhi/directx12/dx12_context.md 五个为本轮新出现的 M；另 2 项增量来自并行会话）。本轮改动与用户并行改动无同文件同行冲突：本轮 11 个文件中，除 resources.h 与 dx12 三个头为共享文件外，其余均为本轮独占；共享文件的并行改动（include/rhi/types.h、include/rhi/compute_shader.h、include/rhi/opengl/gl_command.h、include/rhi/debug/rhi_debug_config.h）与本轮 hunk 无重叠，未覆盖任何用户改动。

## 未完成项
- 「DX12 debug layer 零 ERROR」无法本轮取证：dx12_context 的 EnableDebugLayer 全在 #ifdef _DEBUG 内（Release 不开），故表绑定的描述符合法性只能靠「端到端读回值正确 + 判别力对照」间接证明，不能直接读 debug layer 错误计数。若要硬证据需切 Debug 构型或改构建选项，超出本轮范围（且会改变 T1 确立的构型）。
- 环形槽位分配的已知限制未消除：一段录制内表绑定超过 21 次（64/3）时，先录的 draw 可能读到后绑的贴图。方案 §5 已登记退路「三元组缓存表槽」，本轮按方案原文不做。当前调用方（preview_app 逐 draw 单贴图、UI 单贴图）都不触发该上限。
- GL 侧未新增编排（按方案原文「GL 走默认实现即可」）。因此 GL 的三槽真采样行为本轮没有新增用例钉住 —— 默认实现的等价性由纯 CPU 桩用例证明，但「GL 上 t0/t1/t2 三槽真能采到三张贴图」这一端到端事实未测（GL 侧需要三槽 GLSL 着色器 + FBO 读回，属 P-T3 范围）。
- test_rhi_dx12 有 2 条本轮之前即失败的预存失败（vector_add、grayscale_conversion，GLSL→HLSL 转换产出非法 HLSL，error X3000 指向 layout(std430, binding = N)）。本轮改动前已在同一二进制上复现同样 2 条失败，与本轮无关；该目标不在 C2 的 tests/engine 固定目标集合内，不影响 C2 口径。已按 C11 如实登记，未静默绕过、未降低验收口径。
- 「三张贴图共用静态采样器 s0，不新增」这条是代码核对结论（static_samplers 段零 hunk）而非运行期取证 —— 采样器是根签名静态项，运行期无法直接查询其数量，只能靠源码零改动 + 着色器只声明 s0 佐证。

## 遗留风险
- 环形游标的上限 21 次绑定/录制段是真实缺陷面：P-T3 落地 sphere+toon 三槽后，若同一录制段内逐材质绑三槽（24 材质 ⇒ 24 次绑定），就会超过 64/3=21 次而触发回绕，先录的材质会读到后录材质的贴图。P-T3 开工前必须先决定：要么实现方案 §5 的「三元组缓存表槽」，要么每材质单独一段录制 + 提交。这是 T2c 的高危前置项。
- m_srv_table_cursor 的复位只在 begin() 里。若调用方在 begin() 之外调 bind_graphics_texture_table（当前无此调用方，但接口是公开的），游标会持续增长并频繁回绕告警。已在注释中写明 begin() 复位语义，但接口层没有强制约束。
- 表堆是设备级共享资源，但 dx12_command_buffer 是每个 buffer 独立实例。多命令缓冲并发录制（V2 每帧独立 recorder）时会共享同一张表堆的同一批槽位 ⇒ 两个 recorder 并发写同一槽会互相覆盖。当前调用方都是单命令缓冲串行录制，未触发；若后续引入多 recorder 并发录制，需要改成每 recorder 一段槽区间或每 recorder 一张表堆。
- bind_graphics_texture_table 的 count 被静默钳到 capacity（64）：count > 64 时只拷前 64 个，不报错不告警。当前三槽语义用不到，但接口层缺少显式告警，属潜在静默截断。
- 空指针槽位拷「本批第一个有效 SRV」占位，语义上是「该槽绑了别人的贴图」而非「该槽无贴图」。P-T3 的「缺失回退 1×1 白纹理」需求必须在调用方补白纹理指针，不能依赖这里的占位 —— 否则 sphere/toon 缺失时会错误采到 base 贴图而非白色。
- 预存失败 vector_add / grayscale_conversion 长期红，若后续有人误把它当作本轮回归会误判；且这两条覆盖的是 DX12 计算路径的 GLSL→HLSL 转换，长期不修会掩盖真实回归。

## 下一步建议
建议质量轮重点核验：(1) 逐行读 include/rhi/resources.h 的新增块，确认是「非纯虚 + 默认体循环调旧接口 + 既有签名零改动」，并独立复算 git diff 确认 device.h 与两个调用方文件零 hunk；(2) 独立复跑 build\tests\Release\rhi\test_rhi_dx12.exe，核对 11 ran / 9 passed / 4 条新增全 OK / 2 条预存失败，并重点验证「主路径 255,255,255 与对照 0,255,255 两行输出」是否真出自本轮代码路径而非环境巧合（可临时把对照的 tex_k 换回 tex_r，预期对照变回 255 即证对照有效）；(3) 独立复算 dx12_pipeline.h 的 srv_count 反射链路，确认 create_root_signature 的循环体本身零 hunk，新增的只是把局部值存进成员；(4) 独立复核环形游标逻辑：构造一段录制内绑定 22 次的场景，验证第 22 次是否触发回绕告警（RHI_TRACE），以及回绕后的实际语义是否如注释所述；(5) 复核 shutdown 释放路径与命令侧不缓存堆裸指针的结论（grep m_srv_table_heap 的全部引用点，确认除 get_srv_table_heap() 外无裸指针外泄）；(6) 复核 11 个文件的注释规范（+ 行筛 ** / 反引号 / 围栏 / emoji）；(7) 复核 docs/rhi_dev_log.md 与 DX12 README §12b 的行号引用是否与当前工作区一致；(8) 判定「debug layer 零 ERROR」无法取证这一条是否可接受（当前 Release 构型下确实取不到，若质量轮认为必须则需回退给父会话裁决构型）。

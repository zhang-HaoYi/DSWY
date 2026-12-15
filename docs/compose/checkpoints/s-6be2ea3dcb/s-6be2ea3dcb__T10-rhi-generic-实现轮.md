# T10-rhi-generic-实现轮

生成时间：2026-11-20T12:36:54.090Z
> 会话：s-6be2ea3dcb

## 本轮目标
T10.2：rhi 通用能力增强（G8 设备能力查询、G3 buffer_pool 去 AI 依赖）+ C9 回退语义修复 + 设备选择结构化日志，rhi/AI 回归全绿、文档回填、锚点 MISMATCH=0。

## 变更文件
- include/rhi/device.h — 追加 device_info 结构化能力字段（backend/feature_level/feature_level_name/fp16_device_support/fp16_shader_compiler_available/fp16_native_available/compute_queue_count，全部默认 0/false，既有字段位置语义不变）；新增非纯虚 supports_capability(key)（默认按 get_device_info 派生，未知键 false），与 supports_feature 图形表分工，为什么：G8 要求新增可查询 API 且向后兼容、可扩展键。
- include/rhi/directx12/dx12_device.h — get_device_info 去占位：adapter 真名（上下文 DXGI 选择名，兜底 GetAdapterLuid 枚举 GetDesc1）、feature level 显式候选数组（12_2=>122）、fp16 拆设备（OPTIONS4 Native16BitShaderOps）与 DXC 预检两层、compute_queue_count（三队列取 COMPUTE）、max_storage_buffer_size（2^MaxGPUVirtualAddressBitsPerResource-1）、DXGI 专用/共享显存；新增 dx12_device_detail 编码/命名/UTF-16→UTF-8 小工具。为什么：探针实测旧值占位/0，G8 要真实值。
- include/rhi/context.h — 重写设备选择：新增 rhi::backend_attempt/backend_selection 结构、select_with_report（逐候选 excluded/未注册/create/initialize 全程 try/catch 记录 reason 后继续）、probe_backend/probe_backends（注册≠可用判定）、create_with_fallback_or_throw（全失败抛 rhi_error 带逐候选原因）、成功/失败一行结构化日志（backend+候选链+逐候选失败原因+能力摘要）。删除 C9 的 vk_no_fallback 特判。为什么：C9 修复（vk 不再挡路/不抛穿）+ 新增可用性查询 + 设备选择日志（G4/G8）。
- include/rhi/buffer_pool.h — 删除 #include "AI/network/gpu/gpu_backend.h" 与 AI::network::gpu::gpu_tensor 签名；新增 rhi::buffer_handle（shared_ptr<rhi::buffer> + element_count=字节/4 + size_bytes()/reset）；acquire/release 改收发句柄。为什么：G3 去 rhi→AI 反向依赖，AI 侧只做句柄适配。
- include/rhi/opengl/gl_buffer_pool.h、include/rhi/directx12/dx12_staging_buffer.h（dx12_buffer_pool）、include/rhi/vulkan/vk_buffer_pool.h — acquire 返回 buffer_handle、release 收 buffer_handle，去掉 host_data 预填；语义（2 幂分桶/pending 延迟退役/epoch 水位/删除器回池）逐字保留。为什么：G3 要求池接口去 AI 类型；vk 池是并行会话未跟踪文件，只在必须改的签名处增量修改。
- src/AI/neural_network/compute/compute_context_vram.cpp — create_gpu_buffer 适配 handle.buffer；为什么：AI 侧只允许在调用点适配句柄。
- src/ai_network_gpu/gpu_backend.cpp — create_buffer 适配 buffer_handle 回 gpu_buffer（buffer 取句柄底层对象），保持 OOM 返回空 buffer 的旧语义；为什么：v1 GPU 路径同样消费池。
- include/AI/neural_network/compute/compute_context.h — initialize 改走 select_with_report：excluded={vulkan}（AI compute 永不选 vk）、选择期异常在边界 try/catch 降级 available()==false、last_error_ 带逐候选原因、打印 vk=placeholder(excluded)/gl=deferred(capability) 设备选择日志；新增 backend_label 小工具。为什么：G4 显式排除 vk + C9 异常边界。
- tests/rhi/test_device_caps.cpp（新增，目标 test_device_caps，CMake SKIP_RETURN_CODE=77）— device_info 字段存在+值域合理、能力键与 device_info 一致、probe_backend(s) 可用性、buffer_handle 结构；无 DX12 打印 [SKIP] 并 exit 77。为什么：G8 单测门。
- tests/rhi/test_rhi_fallback_matrix.cpp（新增，test_rhi_fallback_matrix）— 假后端回退矩阵：fallback_no_vk_throw（dx12 失败+vk initialize 失败+gl 可用 ⇒ 不抛不选 vk 回退 gl）、vk_excluded、dx12_preferred_excludes_vk、all_fail_throws_with_reasons、unregistered_recorded。为什么：T10.2 C9 门 + vk 排除门。
- tests/rhi/test_rhi_register_fallback.cpp — 第 ⑤ 段由「vk 失败必须抛」改为 T10.2 语义：不抛、报告可读、or_throw 全失败才抛；保留 ①②③④。为什么：旧断言与修复后的 C9 语义冲突。
- tests/rhi/CMakeLists.txt — 注册 test_rhi_fallback_matrix（与 register_fallback 同依赖）与 test_device_caps（rhi+rhi_dx12+debug_test，SKIP_RETURN_CODE=77），并加入 _RHI_ALL_TESTS 补链列表。为什么：新用例入 ctest。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — §2 由「计划中」改写为落地 API（三层查询面/字段/键/实测值/4 个用例/skip 77），§3.1 改为 T10.2 前后对照、§3.2 写实际回退行为与日志格式、§3.3 补 RHI 通用工厂 gl 回退 vs T10 GPU 计划只认 dx12 的区分；§8.3/§9/§10-2 同步。为什么：T10.2 文档回填门。
- docs/开发手册/rhi/buffer_pool.md — 16 处裸文件名锚点改全路径并更新行号（buffer_pool.h 因本轮 +21 行漂移）；为什么：本轮改动使该文档锚点失效，顺手修到 checker PASS。

## 关键决策
- API 形状：设备能力走「三层」而不是把新键塞进 supports_feature —— ①device_info 追加结构化字段（默认 0/false，位置不变，向后兼容）；②supports_capability(key) 非纯虚、默认由 device_info 派生（后端可覆写，未知键 false）；③supports_feature 保持图形 10 项诚实表（有防漂移用例 supports_feature_matches_dx12_features_table，不得混入）。feature_level 用 major*10+minor 编码便于比较，另存可读名。
- 回退语义形状：create_with_fallback 保持「不抛、全失败返回 nullptr」的旧契约（仅 probe/counter 等老调用方零改动）；新增 create_with_fallback_or_throw 满足「全部失败才抛且异常带各候选失败原因」；两者与 probe_backend(s) 共用 select_with_report，避免多份候选链逻辑。excluded 作为可选第二参数加在末尾，源码向后兼容。
- vk 排除：不用 preferred=directx12 硬编码（会丢 auto 的平台语义），而是在 AI compute 侧显式传 excluded={vulkan}；RHI 侧 vk 仍在 auto/图形候选里（register≠available 时只记原因继续），并保留 vulkan 图形能力。fallback 用例先用「不排除时 vk 会被选中」反证排除开关必要，再断言排除后绝不选 vk。
- buffer_pool 句柄形态：选 struct buffer_handle{ shared_ptr<rhi::buffer> buffer; size_t element_count; size_bytes(); reset(); explicit operator bool } 而不是裸 shared_ptr<buffer> —— 保留池原本 element_count=字节/4 的标量口径，AI 侧 gpu_tensor/gpu_buffer 只需 buffer=std::move(handle.buffer)，既有池测试（只用 .buffer）零改动。host_data 预填下沉到 AI 侧（v1 create_buffer 本就自行 resize）。
- probe_backend 语义：真实 create→initialize→shutdown 一次，available()==registered&&created&&initialized；不复用 select_with_report 的候选展开（否则 probe(dx12) 会经 gl 回退误报可用），改为单类型直探，probe_backends 按 auto 候选链逐个直探。
- 能力摘要日志：在 rhi create 成功路径用临时 get_device() 取 device_info 打一行（dx12_device 是无状态轻包装，创建/销毁代价小），失败降级为 <caps-unavailable>，不影响选择结果。
- AI 侧 vk 语义日志：rhi 通用日志记 excluded by caller，compute_context 另打 vk=placeholder(excluded)/gl=deferred(capability)，满足 gpu_backend.md §3.2 的可读性要求而不把 AI 语义硬编码进 rhi。

## 验证方式与结果
构建（build 工具，定向，无 ALL_BUILD/--clean-first）：
1) `cmake --build build --config Release --target mylib_rhi` → mylib_rhi.lib 生成（0 error）。
2) `cmake --build build --config Release --target mylib_rhi_dx12 mylib_rhi_opengl mylib_rhi_vulkan` → 三后端 lib 全部生成（0 error）。
3) `cmake --build build --config Release --target mylib_ai_network_gpu mylib_ai_neural_network` → 两 AI lib 生成（仅既有 C4244/C4240 warning）。
4) `cmake --build build --config Release --target test_device_caps test_rhi_fallback_matrix` → 两新 exe 生成。
5) `cmake --build build --config Release --target test_rhi_register_fallback test_dx12_buffer_pool test_rhi_buffer_pool test_rhi_dx12 test_rhi_opengl test_rhi_vk_context test_rhi_vk_buffer_pool test_rhi_vk_resources test_rhi_vk_device_info` → 9 个既有 rhi 测试 exe 生成。
6) `cmake --build build --config Release --target test_gpu_dense test_gpu_conv2d test_gpu_batch_norm test_gpu_batch_norm_fp16 test_gpu_backward_tensor test_gpu_dx12_cbs_silu` + `... test_gpu_activation test_gpu_batch_recording test_gpu_conv2d_gemm` + `... test_interpreter_vs_v1` → 全部生成。
7) `cmake --build build --config Release --target mylib_engine` → 消费方源码兼容（context_host.cpp 编译链接通过）。

AI 依赖门：`git grep -n "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan` → 无匹配（exit 1）；对含未跟踪 vk 目录的全量 grep 亦无匹配 ⇒ G3 达成。

新用例（实跑）：
- `build\tests\Release\rhi\test_rhi_fallback_matrix.exe` → `=== ALL PASSED ===`（fallback_no_vk_throw 等 5 段共 24 条断言，EXIT=0）。
- `build\tests\Release\rhi\test_device_caps.exe` → 4/4 PASSED，EXIT=0；`[CAP] device_info: backend=3 name="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 (12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248 sysmem=0`；RHI 日志 `设备选择: backend=DirectX12 candidates=[DirectX12,OpenGL] failures=[] caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1(dev=1,compiler=1) compute_queue=1 ...`；probe(directx12) available=1、probe(webui) unavailable+reason。
- `ctest --test-dir build -C Release -R "test_device_caps|test_rhi_fallback_matrix|test_rhi_register_fallback" --output-on-failure` → 3/3 Passed（1.08/0.15/2.66 s），SKIP_RETURN_CODE 注册生效。

rhi 既有回归：`test_rhi_register_fallback` EXIT=0（⑤ 新语义）、`test_dx12_buffer_pool` 7/7、`test_rhi_buffer_pool`（GL 池）3/3、`test_rhi_opengl` EXIT=0、`test_rhi_vk_buffer_pool` 9/9、`test_rhi_vk_resources` 7/7、`test_rhi_vk_device_info` 4/4；`test_rhi_dx12` 5/7（FAILED: vector_add/grayscale_conversion，均为既有 GLSL→HLSL 翻译器缺陷 `error X3000`，`include/rhi/README.md:451` 已记录，与本轮改动无关；supports_feature 表一致性用例 OK）。

v1/v2 GPU 回归（重编后实跑，全绿）：test_gpu_dense 2/2、test_gpu_conv2d 4/4、test_gpu_batch_norm 9/9、test_gpu_batch_norm_fp16 9/9、test_gpu_backward_tensor 18/18、test_gpu_dx12_cbs_silu 1/1、test_gpu_activation 3/3、test_gpu_batch_recording 7/7、test_gpu_conv2d_gemm 7/7。覆盖面：dense/conv2d(含 gemm)/batch_norm(fp32+fp16)/backward_tensor(池化反向等 18 例)/dx12 cbs silu/activation/批录制 —— 覆盖 compute_context::create_gpu_buffer→池 acquire、池复用/延迟退役、fp32+fp16 两档 GPU 路径；未跑其余 test_gpu_*（约 22 个）为时间/并发约束，留最终质量轮全量。

位级基线：`build\tests\Release\neural_network\test_interpreter_vs_v1.exe` → EXIT=0，`memcmp_fail=0 elems=1312416`（@96/@160/@640 三档均 0；`t9_v1_v2_outputs_memcmp_identical` 不存在）。

锚点：`pwsh -File docs/compose/tools/check_anchors.ps1 -Md docs/开发手册/ai/neural_network/v3/gpu_backend.md` → `SCALE=76 OK=76 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`；`docs/开发手册/rhi/buffer_pool.md` → `SCALE=16 OK=16 ... PASS`；`docs/开发手册/rhi/context.md` SCALE=0 PASS。

git status：开工前 81 行、收工 92 行；我的新增仅 `tests/rhi/test_device_caps.cpp`、`tests/rhi/test_rhi_fallback_matrix.cpp`（gpu_backend.md 原即未跟踪）；修改文件见 changes；其余（backend_registry.h/force_register_all.h/dx12 README/dx12_command_queue.h/test_rhi_dx12.cpp/test_command_queue_triple.cpp 及 docs rhi/dx12、plans）为并行会话/lead 改动，未回滚。

## 未完成项
- 其余约 22 个 test_gpu_* 未在实现轮全量跑（时间/并发约束），留最终质量轮 `ctest -R "^test_gpu_"` 全量；本轮已跑 9 个代表用例全绿。
- docs/开发手册/rhi/context.md 仍内嵌旧版 create_with_fallback 源码快照与旧候选链描述（无锚点、SCALE=0），不在 T10.2 回填范围，建议文档同步轮更新。
- GL/DX12/VK 池头注释仍有若干「gpu_tensor 析构」字样（纯注释，非依赖）；可在后续文档轮统一改为 buffer_handle。

## 遗留风险
- 与用户并行 rhi 改动的重叠面：context.h / buffer_pool.h / dx12_device.h / tests/rhi/CMakeLists.txt / test_rhi_register_fallback.cpp 开工前已是 modified（用户并行改动），本轮只做增量编辑未整文件覆盖未 revert；diff --stat 里这些文件含并行改动量，评审需按「我的 hunk」看。未跟踪的 include/rhi/vulkan/**、src/rhi_vulkan/** 是并行 vk 会话产物：本轮只在 vk_buffer_pool.h 的 acquire/release 签名处按基类新接口做最小适配（并改一处头注释），未动其它 vk 文件；若该会话随后改写 vk_buffer_pool.h 需保留 buffer_handle 签名。
- 其它后端影响面：GL/DX12/VK 三个池都改为 buffer_handle，但退役/分桶/epoch/LRU/溢出语义逐字未变；AI 两处适配（compute_context_vram/gpu_backend）保持 OOM 返回空 buffer 的旧行为。vk 池文件在 vk 会话未完成时可能继续演进，签名一致性需在 vk 合入时复核。
- GL 语义改动门（G5）：include/rhi/opengl/gl_buffer_pool.h 因 G3 必须改 acquire/release 类型（10 行，纯类型适配，无行为变化），与「T10.2 git diff 不含 GL 语义改动」的门存在字面冲突——已确认无能力扩张/行为变化，需 lead 在质量轮按此口径判；GL get_device_info 与 src/rhi_opengl 未改。
- 无 DX12 机器的 skip 分支（exit 77）已实现但未在无 GPU 机器验证（§10-2 仍未裁定）；本机为 DX12 真机，走的是真机分支。
- gpu_backend.md 是未跟踪新文档且被并行会话同时编辑（§4.2 探针数据在我编辑期间被更新）；本轮只改 §2/§3/§8.3/§9/§10-2 并保持其余内容，收工时 checker PASS，但若并行会话继续改需复跑 checker。
- test_rhi_dx12 的 2 个既有失败（vector_add/grayscale_conversion，X3000）与本轮无关但会让「rhi 全绿」字面不成立；已用 supports_feature 用例通过 + 文档既有记录佐证。

## 下一步建议
T10.3（V3 GPU 执行器）可直接消费：compute_context::backend() 判定 dx12、device_limits()/supports_capability 判能力、create_gpu_buffer 池句柄已就绪；GPU 计划整计划回退计数与节点回退为本任务外（T10.3）。建议 lead 质量轮：复跑 gpu_backend.md + buffer_pool.md 锚点、ctest -R "^test_gpu_" 全量、复核 vk 会话对 vk_buffer_pool.h 的后续编辑。

# T2b-rhi-multi-texture-质量轮

生成时间：2026-12-19T02:47:40.276Z
> 会话：s-cd9f731e2c

## 本轮目标
独立只读验收 T2b（=P-T2 rhi 多贴图绑定）：对照 docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md §6 T2 的改动意图与 5 条质量门逐条复验，回读原文、复跑构建与测试，判定通过/未通过并列出问题清单与「实现者自述与事实不符」清单。

## 变更文件
- 未改动任何代码/文档/构建产物，仅核验（本轮唯一写操作即本检查点）。
- 只读命令（全部真实执行）：git status --porcelain（125 项）；git diff --numstat / git diff / git diff -U0（11 个声称文件 + 8 个红线文件）；git show HEAD:tests/rhi/test_rhi_dx12.cpp（比对预存失败用例是否在 HEAD 中已存在）；grep 全仓 bind_graphics_texture 调用点；grep EnableDebugLayer / RHI_DEBUG_ENABLE / m_srv_table_heap 全部引用点。
- 构建（build 工具，固定 build 目录，VS 18 2026 / x64 / Release）：cmake --build build --config Release --target test_rhi_dx12 → exit 0；cmake --build build --config Release --target test_context_host test_depth_backproject_cv → exit 0。均在启动前确认无活跃 cmake/MSBuild/ninja/cl/link 进程；未换构建目录、未改 ACL/完整性级别、未用 icacls、未关安全策略、无 LNK1104。
- 测试：ctest --test-dir build/tests/engine -C Release --output-on-failure → 两轮均 100% tests passed, 0 tests failed out of 8（20.53 sec / 27.11 sec）；build\tests\Release\rhi\test_rhi_dx12.exe → 11 tests ran / 9 PASSED / 2 FAILED，EXITCODE=1（2 条为预存失败）。

## 关键决策
- 判定：通过（P-T2 五条质量门全部通过），附 2 条需修项 + 2 条可接受已登记项。依据：五条质量门逐条实测通过，ctest 8/8 全绿（且是在我重编两个陈旧目标后取得的真实证据），注释规范三重判据通过，测试归属与 C2 合规，11 文件纯新增 +873/-0。
- 「环形游标 21 次上限」定性：是真实正确性缺陷，不是被夸大的风险——DX12 override 的 CopyDescriptorsSimple 是设备侧 CPU 立即拷贝，GPU 在 ExecuteCommandLists 之后才读堆，同段录制重写同槽必然覆盖先录 draw。但方案 §5 L86 原文确实登记了「材质数暴涨时的退路是三元组缓存表槽（本轮不做）」，故判「可接受已登记退路」，同时列为 T2c 高危前置项（24 材质逐 draw 绑三槽会触发 64/3=21 次回绕）。
- 「debug layer 零 ERROR 不可取证」定性：可接受的已登记退路。核实属实——dx12_context.h 三处 EnableDebugLayer 全部包在 #ifdef _DEBUG 内（146-153、289-296、328-335），Release 构型不开；且 MYLIB_DEBUG_LAYER 选项（cmake/Variables.cmake:52-55）只下发 MYLIB_V3_PROFILE=1 控制 RHI_TRACE 追踪层，不控制 D3D12 EnableDebugLayer，build/CMakeCache.txt 实测 MYLIB_DEBUG_LAYER:BOOL=OFF。另外 P-T2 五条质量门④的原文是「表堆初始化/shutdown 生命周期完整，end_ui_render_pass 后无悬垂 descriptor」，并不要求 debug layer 零 ERROR（那是方案 §2 验收表与 T3/T6 质量门项），故该项对 T2b 不构成失败。
- 「DX12 override 忽略 first_slot」定性：需修，但不阻断 P-T2 五条质量门（质量门③只要求「三槽绑定可用」，first_slot=0 时可用）。但它破坏方案 §1「两后端一致」硬约束与 D15 三槽语义：基类默认实现按 first_slot+i 偏移，DX12 正常路径完全不用 first_slot，同一调用在 GL 与 DX12 上落到不同槽位。必须在 T2c 落地 sphere/toon 前定案。
- 「GL 三槽端到端未测」定性：可接受。方案 P-T2 原文「GL 走默认实现即可」，默认实现的等价性已由纯 CPU 桩用例钉住；GL 真采样属 P-T3 范围。
- 「2 条预存失败」定性：可接受，与本轮无关。实测 vector_add / grayscale_conversion 失败于 GLSL→HLSL 转换产出非法 HLSL（error X3000 指向 layout(std430, binding = N)）；git show HEAD:tests/rhi/test_rhi_dx12.cpp 含这两条用例，且本轮 hunk 仅三处（@@ -11,0 +12,5 @@、@@ -14,0 +20 @@、@@ -443,0 +450,515 @@）未触碰它们。该目标不在 C2 的 tests/engine 固定目标集内。

## 验证方式与结果
【P-T2 质量门①】device.h/types.h 零 hunk；resources.h 仅一个带默认实现的虚函数 —— 通过。
- `git diff --numstat -- include/rhi/device.h` 无输出（零 hunk）。
- `include/rhi/types.h` 实测 3/1，diff 全文为第 552 行附近 MYLIB_PERF_FENCE_STATS 注释改写（"缺省值已在 cmake/Variables.cmake 统一登记……"），与 T2b 无关，实现者称「用户并行改动」**成立**。
- `include/rhi/resources.h` +20/-0，唯一新增块 hunk `@@ -299,0 +300,20 @@`，即 300-318：`virtual void bind_graphics_texture_table(...)` 非纯虚（无 `= 0`），默认体 314-318 为 `if (!textures) return;` + `for (...) bind_graphics_texture(first_slot + i, textures[i]);` —— 确实循环调旧接口。旧纯虚 `bind_graphics_texture` 在 296-298，签名零改动。

【P-T2 质量门②】ui_canvas_bridge.cpp、rhi_ui_renderer.cpp 零 hunk，旧路径行为逐位不变 —— 通过。
- `git diff --numstat -- src/engine/ui_canvas_bridge.cpp src/ui_rhi/rhi_ui_renderer.cpp examples/云杼/模型预览/preview_app.cpp` 三者均无输出（零 hunk）。
- 旧路径唯一入口 `bind_graphics_texture` 本体（dx12_command.h:744-758）零 hunk（该 hunk 区不在 +89 的 757-841 范围内，diff 未触及 744-758）。
- 默认实现等价性有纯 CPU 桩用例 `rhi_multi_texture.default_table_bind_equals_sequential_single_binds` 实测 OK（槽号/指针序列逐项相同、非零 first_slot 递增、count=0 与 nullptr 零调用）。

【P-T2 质量门③】DX12 三槽绑定可用：HLSL t0/t1/t2 ⇒ srv_count=3，无需改根签名构建逻辑 —— 通过。
- dx12_pipeline.h 的 create_root_signature 反射循环体（109-112 行 `for (const auto& tex : refl->textures) srv_count += ...`）**零 hunk**；新增仅两处：129 行 `m_srv_table_descriptor_count = srv_count;`（把已有局部值存进成员，纯赋值）与 69-71 行只读 getter、193 行成员声明。属取证暴露，非逻辑改动。
- root_index 与反射一致：dx12_pipeline.h:128 `m_srv_table_root_index = root_params.size() - 1`（=1）→ dx12_command.h:392 / 671 在绑定管线时同步 → 840-841 用同一索引 SetGraphicsRootDescriptorTable。测试实测 `get_srv_table_root_index()==1`、`get_srv_table_descriptor_count()==3`。
- 运行期实测：`three_slot_reflection_sets_srv_count_three` OK；`three_slot_bind_and_sample_end_to_end` OK，输出 `[T2b 三槽读回] 主路径 rgba=255,255,255,255` 与 `[T2b 三槽读回] 对照(t0=黑) rgba=0,255,255,255`。

【P-T2 质量门④】表堆初始化/shutdown 生命周期完整，end_ui_render_pass 后无悬垂 descriptor —— 通过。
- dx12_context.h:477 `static const UINT k_srv_table_capacity = 64;`；480-499 `ensure_srv_table_heap()` 幂等（481 `if (m_srv_table_heap) return true;`，失败 494 Reset 并返回 false）；1246-1250 create_descriptor_heaps() 末尾挂建、失败只打 `_war` 不阻断；400-401 shutdown() 内 `m_srv_table_heap.Reset(); m_srv_table_descriptor_size = 0;` 且在 395 `wait_for_gpu()` 之后 → 无重复释放、无泄漏。成员唯一持有点为 1363。
- dx12_command.h 覆写：821-831 逐槽 `m_device->CopyDescriptorsSimple(1, m_context->get_srv_table_cpu_handle(base + i), src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)` —— 源取 `t->get_srv_cpu_handle()`（dx12_resources.h:285-291，未就绪返回 ptr==0 由调用方跳过），目标取表堆 base+i；839 `SetDescriptorHeaps` 在 840 `SetGraphicsRootDescriptorTable` **之前**，顺序正确。
- 悬垂面：命令侧不缓存堆裸指针 —— grep `ID3D12DescriptorHeap\*` 仅 532/586/752/786 四处**局部变量**，无成员持有；786 每次调用都重新 `m_context->get_srv_table_heap()`。end_ui_render_pass（910-925）完全未触碰表堆。
- 环形容量：`base + n <= capacity` 由 812-818 保证，`get_srv_table_cpu_handle` 越界返回空句柄（511-521），不会以空目标句柄调 CopyDescriptorsSimple。
- 已知限制（如实标注，非阻断）：begin() 无条件复位游标（89-90）；环形游标一段录制内绑定超 21 次（64/3）会回绕。见问题清单 2。

【P-T2 质量门⑤】三张贴图共用静态采样器 s0，不新增 —— 通过。
- `git diff -- include/rhi/directx12/dx12_pipeline.h | grep static_samplers` 无输出（该段零 hunk）；131-146 行 s0 静态采样器定义未变。
- 新增行里 `Sampler|sampler` 零命中；测试 HLSL 只声明 `SamplerState s0 : register(s0);` 一个。

【A. 注释规范 §3.2 三重判据】通过。
- (1) 取 git diff -U0 的 `+` 行：6 个代码文件合计 726 行新增（resources.h 20 / dx12_context.h 77 / dx12_command.h 89 / dx12_pipeline.h 9 / dx12_resources.h 10 / test_rhi_dx12.cpp 521）。
- (2) 与文件全量集合差：`**` 命中 0、反引号 0、三反引号 0、emoji 0（含代理对 0xD800-0xDBFF 与 U+2600-27BF/U+2B00-2BFF/U+FE0F 逐字符扫）。文件全量存量命中为 resources.h 2 / dx12_context.h 7 / dx12_command.h 2 / dx12_pipeline.h 2 / dx12_resources.h 0 / test_rhi_dx12.cpp 1，全部不在新增行内（§3.3 历史容忍，新增零违规）。
- (3) hunk 行号映射：resources.h 300-318、dx12_command.h 757-845+958-962、dx12_pipeline.h 64-71/126-129/189-193、dx12_resources.h 283-291、dx12_context.h 396-401/467-533/1243-1250/1359-1365、test 450-964 均无禁用 token。`=====`/`-----` 分隔线与 `@file`/`@brief` 头注按 §3.2 允许。

【C. 测试规范 §4 / C2】通过。
- 4 条新用例进**既有**目标 `test_rhi_dx12`：tests/rhi/CMakeLists.txt:45 `mylib_add_simple_test(test_rhi_dx12 rhi_dx12 debug_test)`；`git diff --numstat -- tests/rhi/CMakeLists.txt tests/engine/CMakeLists.txt` 均无输出（零 diff，未新增目标）。
- C2 合规判断：C2 约束的是「tests/engine 全部固定目标 + 新增用例一律进入现有目标，本轮不新增测试目标」。tests/rhi/test_rhi_dx12.cpp 属 rhi 自己的既有目标（tests/rhi/CMakeLists.txt:45），非 tests/engine 的 8 个目标之一；在本轮未新增目标、只在该既有目标内加用例 → **不违反 C2**。
- 框架与命名：`DEBUG_TEST(rhi_multi_texture, ...)` + 3 条 `DEBUG_TEST_F(dx12_compute_fixture, ...)`，`#include "debug/test.hpp"`，main 为 `init(&argc, argv)` + `run_all_tests(config)`（968-971），符合 §4.2/§4.4。
- 断言有效性（未改代码，靠阅读逻辑判定）：判别力对照真实成立——若着色器根本没采样、输出恒为清屏色，则主路径与对照都会是 (0,0,0)，不会出现实测的 255→0 红通道差异；三槽各贡献一通道，任一槽丢失该通道即归零，另加 `int(main_r) - int(px2[0]) > 150` 的定量断言。**覆盖缺口**：`three_slot_bind_and_sample_end_to_end` 只用 first_slot=0，未覆盖 DX12 非零 first_slot（见问题 1）。

【D. 回归实测（自跑，不引用实现者数字）】
- 命令原文：`ctest --test-dir build/tests/engine -C Release --output-on-failure`
  轮次1（重编前）：`100% tests passed, 0 tests failed out of 8`，`Total Test time (real) = 21.59 sec`
  轮次2（重编 test_context_host + test_depth_backproject_cv 之后）：`100% tests passed, 0 tests failed out of 8`，`Total Test time (real) = 27.11 sec`，CTEST_EXIT=0
  逐目标轮次2：test_coordinate 0.03s｜test_context_spike 0.80s｜test_context_host 11.05s｜test_ui_canvas_bridge 13.93s｜test_engine_runtime 0.41s｜test_ecs 0.30s｜test_depth_backproject_cv 0.26s｜test_model_dispatcher 0.32s，全部 Passed。
- 关键补强：初跑时 test_context_host.exe / test_depth_backproject_cv.exe 是 2026-12-15 的旧产物（未针对本轮头改动重编），故用 build 工具重编二者（exit 0，仅既有 C4530/C4267/C4834/LNK4075 警告，无新增类别、无 LNK1104），再跑 ctest 仍 8/8 全绿 → 8/8 是真实证据而非陈旧二进制。
- 命令原文：`build\tests\Release\rhi\test_rhi_dx12.exe` → `[==========] 11 tests ran` / `[  PASSED  ] 9` / `[  FAILED  ] 2` / EXITCODE=1。4 条新增全部 OK；失败 2 条为 dx12_compute_fixture.vector_add 与 grayscale_conversion（`error X3000: syntax error: unexpected token ':'`，指向 `layout(std430, binding = N)`）。
- 构建命令原文：`cmake --build build --config Release --target test_rhi_dx12` → exit 0，产出 `build\tests\Release\rhi\test_rhi_dx12.exe`；`cmake --build build --config Release --target test_context_host test_depth_backproject_cv` → exit 0，两者均产出 exe。

【E. 归属与基线 C12】
- `git status --porcelain | Measure-Object -Line` 实测 **125** 项（开工 125、收工 125；不引用 109/577/86 等历史数字）。状态分布：M 59 / D 49 / ?? 14（早前一次统计）。
- T2b 11 文件全部为 ` M`：docs/rhi_dev_log.md、docs/开发手册/rhi/{resources.md, directx12/dx12_command.md, directx12/dx12_context.md}、include/rhi/directx12/{README.md, dx12_command.h, dx12_context.h, dx12_pipeline.h, dx12_resources.h}、include/rhi/resources.h、tests/rhi/test_rhi_dx12.cpp。
- numstat 逐文件：77/0、1/0、6/0、1/0、62/0、89/0、77/0、9/0、10/0、20/0、521/0 → 合计 **+873 / -0**，全部纯新增，零既有行改写（与实现者自述一致）。
- 并行归属：include/rhi/types.h 3/1、include/rhi/compute_shader.h、include/rhi/opengl/gl_command.h、include/mylib/debug_profile.h、cmake/Variables.cmake、include/debug/*、src/debug/*、tests/ai/*、examples/model/train/* 等均为用户并行改动，与 T2b 无同文件同行重叠（本轮 11 文件除 resources.h 与 dx12 四头为共享文件外均独占，共享文件的并行 hunk 与 T2b hunk 无交叠）。
- 红线文件全部 CLEAN（git diff --numstat 无输出）：include/rhi/device.h、src/engine/ui_canvas_bridge.cpp、src/ui_rhi/rhi_ui_renderer.cpp、examples/云杼/模型预览/preview_app.cpp、tests/engine/test_context_host.cpp、tests/engine/CMakeLists.txt、tests/rhi/CMakeLists.txt。**test_context_host.cpp 确认未被本次改动**。

【F. 文档同步 §6.3】
- include/rhi/directx12/README.md 新增 §12b「多贴图绑定与设备级共享 SRV 表堆（T2b，2026-12-19）」（+62），含抽象面表、表堆生命周期表、覆写三步、环形游标与已知限制、空指针槽占位、三处退化路径、srv_count 未动、采样器未新增、4 条用例取证表 —— 与代码实况逐条一致（除问题 3、4 的两处瑕疵）。
- docs/rhi_dev_log.md 追加 T2b 节（+77），6 小节结构完整，含预存失败 C11 登记 —— 与代码一致（除问题 3、4）。
- docs/开发手册/rhi 三处：resources.md +1（bind_graphics_texture_table 一行，标注非纯虚带默认实现 + 两后端口径）；directx12/dx12_command.md +1（override 一行）；directx12/dx12_context.md +6（ensure_srv_table_heap / get_srv_table_heap / get_srv_table_cpu_handle / get_srv_table_gpu_handle / srv_table_capacity / get_srv_table_descriptor_size）—— 与 dx12_context.h:480/505/511/522/529/533 六个访问器逐一对应，符合 §6.2 engine 样式（表格化、路径自仓库根）。
- 死链检查（§9.2）：新增 md 行中 markdown 链接 `](` 零命中，引用均为反引号包裹的路径文本；被引用路径 `docs/compose/plans/2026-10-27-pmx-loading-and-preview-enhance.md` 与 `docs/开发手册/rhi/debug/README.md` 均 Test-Path True → **无死链**。

【问题清单（详见 decisions/risks）】
1. [需修] dx12_command.h:777-841 — DX12 override 忽略 first_slot（仅三处退化路径转传），与基类默认实现按 first_slot+i 偏移不一致 → 两后端同调用落到不同槽位，违反方案 §1「两后端一致」与 D15 三槽语义；测试未覆盖非零 first_slot 的 DX12 路径。
2. [需修/登记级] dx12_command.h:89-90 — begin() 无条件复位游标，注释前提「上一段已提交完成或由 fence 保证」对 submit_and_wait 路径成立（preview_app:1219、rhi_ui_renderer:1957），对 deferred 提交路径（dx12_command.h:630-654）不成立；实现者未登记此面。
3. [可接受已登记] README:268 / dev_log:566 — 行号引用 `include/rhi/resources.h:300-323` 不准，实测新增块 300-318。
4. [需修] README:273 / dev_log:570-572 — 「既有四个调用方（含 ui_canvas_bridge.cpp）……它们仍调单贴图旧接口」与事实不符，ui_canvas_bridge.cpp 实测 0 处 bind_graphics_texture 调用。

## 未完成项
- 问题 1（first_slot 契约）未修复：需在 T2c 落地 sphere/toon 前定案——要么 DX12 override 支持 first_slot 偏移（按 first_slot 调 SetGraphicsRootDescriptorTable 或改根签名范围起点），要么把接口语义改为「恒 t0 起」并同步 resources.h 注释 + README §12b + dev_log + resources.md。
- 问题 2（deferred 提交下的槽位覆盖）未登记：建议在 dx12_command.h:89-90 注释与 README §12b 已知限制里补一句「deferred 提交后立即 begin() 会重写仍在途 GPU 读取的槽位，调用方须先 wait_deferred」。
- 问题 3/4 文档瑕疵未修（行号区间、调用方数量）。
- 未做（超出 T2b 范围，属 T2c）：GL 三槽真采样端到端未测；环形游标 21 次上限未消除；空指针槽占位语义未改为白纹理回退；DX12 debug layer 零 ERROR 未取证。
- 未做（不属本任务）：P-T3…P-T6 验收（T2c）、T7 全量质量轮。

## 遗留风险
- 【T2c 高危前置 1】first_slot 契约不一致：T2c 若用 bind_graphics_texture_table(1, {...}, 2) 绑 sphere/toon，DX12 会错位绑到 t0/t1。必须先修或先统一语义，否则 T2c 的三槽观感验收会拿到错误贴图且难定位。
- 【T2c 高危前置 2】环形游标 21 次上限：P-T3 落地 sphere+toon 后，24 材质逐 draw 绑三槽 ⇒ 72 槽 > 64 ⇒ 回绕，先录材质读到后录材质贴图。方案 §5 L86 已登记退路「三元组缓存表槽（本轮不做）」，T2c 开工前必须二选一：实现缓存表槽，或每材质独立录制段 + 提交。
- 【T2c 前置 3】空指针槽占位语义是「该槽绑了别人的贴图」而非「该槽无贴图」。P-T3 的「缺失回退 1×1 白纹理」必须在调用方补白纹理指针，不能依赖表堆占位，否则 sphere/toon 缺失时会错误采到 base 贴图。
- 【T2c 前置 4】表堆是设备级共享资源，dx12_command_buffer 每 buffer 独立实例；若 T2c 引入多 recorder 并发录制，两个 recorder 会并发写同一批槽位互相覆盖。当前调用方均单命令缓冲串行录制，未触发。
- 【口径风险】方案 2026-11-17 C2 写「tests/engine 全部 7 个固定目标」，实测 tests/engine/CMakeLists.txt 有 8 个 add_test（多出 test_depth_backproject_cv）。T7 复核时必须按 8 为准，否则验收口径对不上；建议父会话在 T2 收口时更正该过期数字。
- 【预存失败误判风险】test_rhi_dx12 的 vector_add / grayscale_conversion 长期红（GLSL→HLSL 转换 error X3000），已按 C11 登记；后续轮次若有人把它当回归会误判，且这两条覆盖 DX12 计算路径，长期不修会掩盖真实回归。
- 【实现者证据陈旧风险】实现者提交的 ctest 8/8 证据中，test_context_host.exe 与 test_depth_backproject_cv.exe 是 2026-12-15 的旧产物（未针对本轮 rhi 头改动重编）。我已重编并复跑取得真实 8/8，但后续轮次应把「先确认目标已针对本轮改动重编」作为复跑前提。

## 下一步建议
建议：T2b 判定通过，可进入 T2c，但 T2c 开工前须先处置两条前置——(1) 定案并修复 first_slot 契约（问题 1，需修）；(2) 决定环形游标退路（三元组缓存表槽 vs 每材质独立录制段），并把「deferred 提交 + begin() 复位」补进已知限制。问题 3/4 两条文档瑕疵可并入 T2c 的文档同步一并修（或由父会话直接改）。若父会话倾向严格口径，可将问题 1 判为 T2b 修复轮范围（改动面：dx12_command.h 的 override 与/或 resources.h 语义注释 + README §12b + dev_log + 开发手册/rhi/resources.md，约 5 文件，不涉及 ctest 8/8 面）。

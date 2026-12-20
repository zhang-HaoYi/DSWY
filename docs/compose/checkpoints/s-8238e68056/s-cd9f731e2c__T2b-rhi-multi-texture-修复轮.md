# T2b-rhi-multi-texture-修复轮

生成时间：2026-12-19T03:18:32.118Z
> 会话：s-cd9f731e2c

## 本轮目标
只处理 T2b 质量轮指出的 4 条问题（DX12 override 忽略 first_slot；begin() 无条件复位游标对 deferred 提交不成立；文档行号引用不准；文档「四个调用方」事实错误），不做顺手优化、不扩大范围，并用真实构建与测试取证。

## 变更文件
- include/rhi/resources.h:300-328 — 新增块从 20 行扩到 30 行，补「槽位契约」与「差异边界」两段注释（textures[i] 落 first_slot + i；非零 first_slot 受支持；DX12 覆写按同一偏移落槽；DX12 会把 t0..t(first_slot-1) 填占位描述符）。对应质量轮问题 1 的「函数注释明确契约」要求，函数体与签名零改动
- include/rhi/directx12/dx12_command.h:782-789 — 新增「槽位契约」注释块，说明 DX12 为何要从段起点 base 起先填低位占位槽。对应问题 1
- include/rhi/directx12/dx12_command.h:810-818 — 新增 first_slot 越界守卫：first_slot >= capacity 或 first_slot + n > capacity 时打 RHI_TRACE 并退回基类默认实现逐槽绑，绝不静默绑到 t0。对应问题 1（「不允许静默不一致」）
- include/rhi/directx12/dx12_command.h:834-864 — 环形分配从「占 n 槽」改为「占 span = first_slot + n 槽」；新增 t0..t(first_slot-1) 的低位占位填充循环；本批纹理改写进 base + first_slot + i。对应问题 1（核心修复：DX12 现在按 first_slot + i 落槽）
- include/rhi/directx12/dx12_command.h:89-98 — begin() 游标复位注释改写为如实口径：前提是上一段走 submit_and_wait 或 submit_deferred 后已 wait_deferred；本函数不查询 fence 状态，对 deferred 提交路径不成立；调用方必须先 wait_deferred 再 begin。对应问题 2（选方案 b）
- tests/rhi/test_rhi_dx12.cpp:965-1172 — 新增用例 dx12_compute_fixture.three_slot_bind_respects_nonzero_first_slot（+208 行，进既有 test_rhi_dx12 目标，未新增目标）。first_slot=1 绑 {绿,蓝}，HLSL 输出 float4(t0.r, t1.g, t2.b)；断言 t1 绿 255 / t2 蓝 255 / t0 红 0。对应问题 1 的「补一条 first_slot != 0 用例」
- include/rhi/directx12/README.md:268-275 — 行号引用 300-323 改为实测 300-328（问题 3）；「既有四个调用方」改为「既有三个调用方」并列出 rhi_ui_renderer.cpp / preview_app.cpp / debug_resource.h（问题 4）；抽象面表新增「槽位契约」一行
- include/rhi/directx12/README.md:292-311 — 新增「槽位契约（两后端一致，修复轮 2026-12-19）」小节与「已知限制（deferred 提交与 begin() 复位）」小节。对应问题 1、2 的文档同步
- include/rhi/directx12/README.md:336 — 测试取证表补第 5 条用例一行（含实测读回 0,255,255）
- docs/rhi_dev_log.md:566-573 — 行号 300-323 改为 300-328（问题 3）；「既有四个调用方」改为「既有三个调用方」并加注「ui_canvas_bridge.cpp 实测 0 处 bind_graphics_texture 调用，不在此列」（问题 4）；补槽位契约一句
- docs/rhi_dev_log.md:591-612 — 新增「槽位契约（修复轮 2026-12-19 定案：DX12 遵循 first_slot）」与「已知限制（deferred 提交与 begin() 复位，修复轮 2026-12-19 登记）」两段，后者带 preview_app.cpp:1219 / rhi_ui_renderer.cpp:1957 两个 submit_and_wait 证据点。对应问题 1、2
- docs/rhi_dev_log.md:617-618 — 测试取证表补第 5 条用例一行（含实测输出片段）
- docs/开发手册/rhi/resources.md:256 — bind_graphics_texture_table 行补「槽位契约」与「差异边界」口径（§6.3 手册与代码同轮同步）
- docs/开发手册/rhi/directx12/dx12_command.md:281 — override 行补 first_slot 落槽实现口径、越界退回默认实现、以及 begin() 复位前提对 deferred 不成立的已知限制指引

## 关键决策
- 问题 1 选「让 DX12 override 与基类默认实现语义一致」而非「契约限定 first_slot 必须为 0」。理由：根签名把 t0 起连续 srv_count 个槽整体映射到描述符表，表堆段起点 base 可任意偏移，故 first_slot 偏移完全可实现——只需从 base 起先把 t0..t(first_slot-1) 填占位描述符，再把本批纹理写进 base + first_slot + i。选这条路才满足子方案 §1「两后端一致」与 D15 三槽语义，且不牺牲 T2c 用 bind_graphics_texture_table(1, {sphere, toon}, 2) 的能力。越界（first_slot + n > 64）时退回默认实现逐槽绑并打 RHI_TRACE，不留静默错位
- 问题 1 附带决策：差异边界如实写进 resources.h 注释与两份文档，而不是假装两后端完全等价。默认实现完全不触碰 first_slot 之前的槽位；DX12 因描述符表整体映射，会把这些低位槽填成本批第一个有效 SRV 的占位描述符。这是描述符表结构决定的可观测差异，不是错位，故登记而非隐藏
- 问题 2 选方案 (b)：保持 begin() 无条件复位，但把注释改写成与代码实况一致，并在 docs/rhi_dev_log.md 的 T2b 节新增「已知限制（deferred 提交与 begin() 复位）」正式登记。理由：方案 (a) 要按 fence/提交状态判断，需在 dx12_command_buffer 里新增「上一段提交是否已完成」的状态位，而 submit_deferred 的 token 由调用方持有、命令缓冲本身不记录——要可靠判断就得改 submit_deferred/wait_deferred 的接口契约，属扩大范围（本轮明令不做顺手优化）。方案 (b) 是质量轮明确认可的「已登记退路」，且本轮问题 2 的实质就是「注释承诺了代码不保证的事」，改注释+登记即闭环
- 问题 4 独立核实结果（不采信质量轮清单，自己 grep）：全仓 bind_graphics_texture( 单贴图调用点实测为 3 个真实调用方——examples/云杼/模型预览/preview_app.cpp:1179,1181；src/ui_rhi/rhi_ui_renderer.cpp:1891,1896；include/rhi/debug/debug_resource.h:521,523（override 转发）。src/engine/ui_canvas_bridge.cpp 实测 bind_graphics_texture 出现次数 = 0，与质量轮结论一致。文档按「三个调用方」改写并显式注明 ui_canvas_bridge.cpp 不在列
- 问题 3 按实测行号改写：resources.h 新增块经本轮扩写后为 300-328（git diff -U0 实测 hunk 头 @@ -299,0 +300,30 @@），非质量轮所说的 300-318（那是修复前 20 行版本的行号）。README:268 与 dev_log:566 均改为 300-328

## 验证方式与结果
【构建（真实执行，build 工具，固定 build 目录 VS 18 2026 / x64 / Release）】构建前两次均先 Get-Process cmake,MSBuild,ninja,cl,link 确认无活跃构建进程（首次检测到外部 cmake 24220/47864 + MSBuild 43408 占用，等待至 2026-12-19T11:10:05 全部退出后才动手）。1) cmake --build build --config Release --target test_rhi_dx12 → exit 0，产出 build\tests\Release\rhi\test_rhi_dx12.exe，仅既有 C4530 / LNK4075 警告，无新增警告类别、无 LNK1104、未用 sandbox_permissions、未改 ACL/完整性级别/构建目录。2) cmake --build build --config Release --target test_context_host test_depth_backproject_cv test_model_dispatcher test_ecs test_engine_runtime test_coordinate test_context_spike test_ui_canvas_bridge → exit 0，8 个目标全部重新产出 exe（因 resources.h / dx12_command.h 头变更触发重编，非陈旧二进制）。二进制 test_rhi_dx12.exe mtime 11:10:25 晚于三个改动源文件（resources.h 11:03:02 / dx12_command.h 11:03:39 / test_rhi_dx12.cpp 11:04:17）。

【ctest（真实执行）】命令原文：ctest --test-dir build/tests/engine -C Release --output-on-failure → 汇总行「100% tests passed, 0 tests failed out of 8」，「Total Test time (real) = 22.20 sec」，CTEST_EXIT=0。逐目标：test_coordinate 0.15s｜test_context_spike 0.60s｜test_context_host 5.32s｜test_ui_canvas_bridge 14.45s｜test_engine_runtime 0.72s｜test_ecs 0.46s｜test_depth_backproject_cv 0.15s｜test_model_dispatcher 0.33s，全部 Passed。基线 8/8 保持全绿。

【rhi 测试目标（真实执行，跑了两轮结果一致）】命令原文：build\tests\Release\rhi\test_rhi_dx12.exe → 「[==========] 12 tests ran」「[  PASSED  ] 10」「[  FAILED  ] 2」，EXITCODE=1。修复前基线为 11 ran / 9 PASSED / 2 FAILED；本轮 12 ran / 10 PASSED / 2 FAILED，增量恰为新增的 1 条用例，失败数未增加（仍为预存失败 vector_add 与 grayscale_conversion，与本轮无关）。新增用例实测 OK，并输出判别力证据行：「[T2b first_slot 读回] first_slot=1 rgba=0,255,255,255」（t1 绿 255 = tex_g 落对槽位；t2 蓝 255 = tex_b 落对槽位；t0 红 0 = 低位占位）。原有用例 three_slot_bind_and_sample_end_to_end 仍输出「主路径 rgba=255,255,255,255」与「对照(t0=黑) rgba=0,255,255,255」，未被本次改动破坏。

【注释规范 §3.2 三重判据（全部真实执行）】判据(1)：git diff -U0 取 + 行（排除 +++），三个代码文件合计 882 行新增（resources.h 30 / dx12_command.h 121 / test_rhi_dx12.cpp 731）。判据(2)：与文件全量违规行集合做差——全量扫描 resources.h 命中 2 行（234、235）、dx12_command.h 命中 2 行（885、937）、test_rhi_dx12.cpp 命中 1 行（1178，内容为 int main(int argc, char** argv) 的代码而非注释），逐条确认全部不在本轮新增行内（均为 HEAD 存量，属 §3.3 历史容忍）；本轮 + 行中 ** 命中 0、反引号 0、三反引号 0、emoji 0。判据(3)：hunk 行号映射回源码逐条确认——resources.h 300-328（新增块）、dx12_command.h 89-98（begin 注释）、dx12_command.h 782-874（槽位契约 + override）、test_rhi_dx12.cpp 965-1172（新用例）四段逐行扫描，禁用 token 零命中；===== / ----- 分隔线与 @file/@brief 按 §3.2 允许。结论：新增零违规，§3.2 通过。

【C12 归属与红线】开工 git status --porcelain 实测 125 项，收工 127 项（净增 2 项来自并行会话的未跟踪目录，非本轮）；本轮改动 7 个文件 numstat 全部纯新增、零删除：docs/rhi_dev_log.md 99/0、docs/开发手册/rhi/directx12/dx12_command.md 1/0、docs/开发手册/rhi/resources.md 1/0、include/rhi/directx12/README.md 78/0、include/rhi/directx12/dx12_command.h 121/0、include/rhi/resources.h 30/0、tests/rhi/test_rhi_dx12.cpp 731/0，合计 +1061/-0。红线文件 git diff --numstat 全部无输出（CLEAN）：include/rhi/device.h、src/engine/ui_canvas_bridge.cpp、src/ui_rhi/rhi_ui_renderer.cpp、examples/云杼/模型预览/preview_app.cpp、tests/engine/test_context_host.cpp、tests/engine/CMakeLists.txt、tests/rhi/CMakeLists.txt。tests/engine/test_context_host.cpp 确认未被本轮改动（git status --porcelain 该路径无输出）。未新增测试目标（C2）：tests/rhi/CMakeLists.txt 零 diff，新用例进既有 test_rhi_dx12 目标。

【文档完整性自检】两份手册页表格行完整性校验：broken rows = 0，bind_graphics_texture_table 两行均以 | 结尾。README 本轮改动纯新增（git diff 无 - 行），既有 T9 段落（如 :215 的 begin_ui_render_pass 行号引用）未被本轮触碰，按 §3.3 容忍。残留「四个调用方」全仓 0 命中，残留 resources.h:300-323 全仓 0 命中。

【C1 构建完整性】全程未出现 LNK1104 / access denied；未使用 icacls、未改 ACL 或完整性级别、未换构建目录、未关安全策略；外部工作流占用 build/ 时按要求等待而非绕过。

## 未完成项
- 问题 1 的 GL 侧端到端未测：新增用例只钉住 DX12 的 first_slot 语义；GL 三槽真采样仍无用例（GL 需要三槽 GLSL + FBO 读回，属 P-T3 范围，本轮不扩大范围）。GL 与 DX12 的「同一槽位」一致性目前由默认实现代码 + DX12 override 代码双向对读 + 两侧各自用例共同佐证，没有同一次调用跨后端对拍的自动化用例
- 环形游标 21 次上限未消除（方案 §5 已登记为「本轮不做」的退路，属 T2c 前置裁决项，本轮明令不修）。注意：本轮把单次绑定的占用量从 n 槽改为 span = first_slot + n 槽，first_slot 非零时单次占用更大，回绕会更早发生——这一面已写进 dx12_command.h 的环形分配注释，但未改方案 §5 的「64/3=21」这个估算口径，T2c 复算时必须按 span 而非 n 计
- DX12 debug layer 零 ERROR 仍未取证：Release 构型下 EnableDebugLayer 全在 #ifdef _DEBUG 内，与实现轮结论一致，本轮未改构型
- 空指针槽占位语义仍是「绑了别人的贴图」而非「无贴图」，P-T3 的 1×1 白纹理回退必须由调用方补指针（T2c 前置项，未变）
- first_slot 越界退回默认实现这条分支（first_slot + n > 64）没有自动化用例覆盖：构造该场景需要 first_slot 接近 64，DX12 会走逐槽旧接口，而旧接口本身忽略 slot（bind_graphics_texture 的 (void)slot），端到端读回无法区分「退回默认实现」与「正确落槽」。当前仅由代码阅读 + RHI_TRACE 日志佐证，未做运行期取证

## 遗留风险
- 【T2c 高危前置 1，已缓解但需复核】first_slot 契约已在 DX12 落地并有用例钉住，但 T2c 若用 bind_graphics_texture_table(1, {sphere, toon}, 2) 绑三槽，DX12 会额外占用 1 个低位占位槽（span = 3 而非 2），且会把 t0 重写成占位描述符。若 T2c 期望「t0 保持 base 贴图不变、只补 t1/t2」，当前实现会覆盖 t0——调用方必须改为一次绑全 {base, sphere, toon} 从 t0 起绑，或接受 t0 被占位覆盖。这一面已写进 resources.h 注释与两份文档的「差异边界」，但 T2c 落地前必须复读确认
- 【T2c 高危前置 2，未变】环形游标容量上限：P-T3 落地 sphere+toon 后 24 材质逐 draw 绑三槽，按 span 计 24 × 3 = 72 > 64 ⇒ 回绕，先录材质读到后录材质贴图。方案 §5 已登记退路「三元组缓存表槽」，T2c 开工前必须二选一：实现缓存表槽，或每材质独立录制段 + 提交
- 【口径风险，未变】方案 2026-11-17 C2 写「tests/engine 全部 7 个固定目标」，实测 tests/engine/CMakeLists.txt 有 8 个 add_test。本轮 ctest 按 8 个跑并 8/8 全绿；T7 复核时须按 8 为准
- 【预存失败误判风险，未变】test_rhi_dx12 的 vector_add / grayscale_conversion 长期红（GLSL→HLSL 转换 error X3000，指向 layout(std430, binding = N)），已按 C11 登记。本轮失败数仍为 2，未增加；但若后续有人把它当本轮回归会误判
- 【换行符提示，无害】git 对 include/rhi/directx12/dx12_command.h 持续输出 warning: LF will be replaced by CRLF the next time Git touches it。实测该文件在 HEAD 就是裸 LF（CRLF=0 / bare-LF=977），本轮改动后仍为裸 LF（CRLF=0 / bare-LF=1098），我的编辑没有改变换行风格，是 core.autocrlf=true 下的既有现象，diff 为 121/0 纯新增、无整文件重写。提交时无需处理，但提交人应知悉该提示不是本轮引入
- 【文档行号漂移】README 既有 T9 段落 :215 引用 begin_ui_render_pass(..., dx12_command.h:779-780)，本轮 override 扩写后该函数实际在 889 行（HEAD 时是 770，已因实现轮 +89 行漂移过）。该行属 T9 段落、非本轮范围，按 §3.3 未顺手整改；若 T2c 或后续轮次要修行号引用，这里还有一处待改

## 下一步建议
建议修复审查轮重点复核 4 项：(1) 逐行读 dx12_command.h:790-874 的 override，确认 first_slot 落槽路径正确——特别是 span = first_slot + n 的环形占用、低位占位填充循环、以及越界退回默认实现三处的边界（first_slot=0 时应与修复前行为逐位一致，这是回归重点）；(2) 独立复跑 build\tests\Release\rhi\test_rhi_dx12.exe，核对 12 ran / 10 PASSED / 2 FAILED 与「[T2b first_slot 读回] first_slot=1 rgba=0,255,255,255」这一行，并确认失败 2 条仍是 vector_add / grayscale_conversion；(3) 独立复跑 ctest --test-dir build/tests/engine -C Release，确认 8/8 且目标已针对本轮头变更重编（可查 exe mtime 晚于 resources.h / dx12_command.h）；(4) 复核问题 2 的登记是否到位——dx12_command.h:89-98 注释、README 的「已知限制（deferred 提交与 begin() 复位）」、dev_log 同名小节三处口径是否一致，且是否如实写明「begin() 不查询 fence 状态」这一实质。另请复核问题 4 的调用方清单（我实测 3 个：rhi_ui_renderer.cpp / preview_app.cpp / debug_resource.h，ui_canvas_bridge.cpp 为 0），以及问题 3 的行号 300-328 是否与 git diff -U0 的 @@ -299,0 +300,30 @@ 一致。

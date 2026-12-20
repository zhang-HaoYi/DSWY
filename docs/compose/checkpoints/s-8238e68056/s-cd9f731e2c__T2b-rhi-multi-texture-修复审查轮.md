# T2b-rhi-multi-texture-修复审查轮

生成时间：2026-12-19T03:28:15.957Z
> 会话：s-cd9f731e2c

## 本轮目标
只读复核 T2b 修复轮是否闭环：对照质量轮 4 条问题逐条回读原文、复跑命令，判定闭环/未闭环，并给出是否可进入 T2c 的建议。

## 变更文件
- 未改动任何代码/文档/构建产物（本轮唯一写操作为本检查点）。只读命令全部真实执行：git status --porcelain（127 项）；git diff --numstat（T2b 7 文件 + 红线 8 文件）；git diff -U0（resources.h / dx12_command.h / test_rhi_dx12.cpp / README / dev_log 的 hunk 头）；git show HEAD:<file> 逐文件回读（用于判定存量违规与行号漂移归属）；Select-String 全仓 grep bind_graphics_texture / submit_deferred；Get-ChildItem 比对源文件与 exe mtime；Test-Path 死链检查。
- 测试（真实执行，未重编——exe mtime 11:10:25 晚于全部改动源 11:03:02/11:03:39/11:04:17，且 dx12_resources.h 9:52 / dx12_pipeline.h 9:57 / dx12_context.h 10:00 均早于 exe，故非陈旧产物，按 §3A「必要时重编」判定无需重编，同时避免与外部活跃 MSBuild 抢 build/）：ctest --test-dir build/tests/engine -C Release --output-on-failure → 100% tests passed, 0 tests failed out of 8，Total 22.05 sec，CTEST_EXIT=0；build\tests\Release\rhi\test_rhi_dx12.exe → 12 tests ran / 10 PASSED / 2 FAILED，EXITCODE=1。
- 构建进程核查：开工与复核期间外部 cmake/MSBuild/link（PID 47740/45892/48868/49044）在跑，全部指向 tests/ai/neural_network/v3 的 AI 目标（test_v3_* / test_train_*），未触及 rhi；未出现 LNK1104，未用 sandbox_permissions，未改 ACL/完整性级别，未换构建目录。

## 关键决策
- 问题 1（DX12 override 忽略 first_slot）判定：闭环。独立回读 dx12_command.h:790-874 确认落槽计算确为 base + first_slot + i（852-863 行），不是换个写法的同一错误；span = first_slot + n 的环形占用（834-836）、t0..t(first_slot-1) 低位占位填充（846-851）、游标前移 base + span（864）三处自洽，无重叠、无漏槽。
- 问题 1(b) 越界守卫判定：闭环。810-818 行守卫条件为 first_slot >= capacity || first_slot + n > capacity（先判 first_slot < 64 故无 uint32 溢出），命中时打 RHI_TRACE 后 return 走 command_buffer::bind_graphics_texture_table 默认实现逐槽绑，不是静默绑到 t0——行为正确。
- 问题 1(c) 低位占位是否构成新的静默破坏：判定为「已写明的差异边界」，可接受。resources.h:315-318、dx12_command.h:782-786、README:295-300、dev_log:596-602、开发手册 dx12_command.md:281 五处一致写明「默认实现不触碰低位槽，DX12 会填本批第一个有效 SRV 占位」。且对既有调用方零影响——独立 grep 实测三个调用方全部只用旧接口且 slot 恒为 0（preview_app 1179/1181、rhi_ui_renderer 1891/1896），first_slot 非零只出现在本轮新增测试里。唯一瑕疵是 resources.h:318 的处置建议「请分开绑定或从 t0 起一次绑全」——「分开绑定」在 DX12 上仍会被第二次表绑定的低位占位覆盖，属措辞不严（低severity，非静默破坏）。
- 问题 1(d) 新用例判别力：判定成立（靠阅读逻辑，未做变异测试）。若实现回退为忽略 first_slot（textures[i] 写进 base+i），则 t0=tex_g(红0)、t1=tex_b(绿0)、t2 未绑；断言 px[1] > 200（t1 绿通道）必然失败、px[2] > 200（t2 蓝）必然失败，用例会红。实测输出 [T2b first_slot 读回] first_slot=1 rgba=0,255,255,255 与契约推导逐位一致（base=0, span=3, 槽0=占位tex_g, 槽1=tex_g, 槽2=tex_b）。
- 问题 2（begin() 复位前提）判定：闭环。dx12_command.h:89-97 注释如实写明「本函数不查询 fence 状态」「对 deferred 提交路径不成立」「必须先 wait_deferred 再 begin」，与代码实况一致（97 行仅 m_srv_table_cursor = 0，无任何 fence 查询）；dev_log:610-618 正式登记，含 preview_app.cpp:1219 / rhi_ui_renderer.cpp:1957 两个 submit_and_wait 证据点（已逐一核对确为 submit_and_wait）。
- 问题 2 方案 (b) 是否可接受：可接受。修复者「选 (a) 需新增状态位并改 submit_deferred/wait_deferred 接口契约」的理由成立——已核实 submit_deferred(638-653) 只把 token 交给调用方、命令缓冲自身不留存（无成员记录），要可靠判断必须改接口。另发现一条加强理由：begin() 在 99-106 行无条件 m_allocator->Reset() 且其既有注释本就写「上一次提交的命令必须已完成」，即「begin 前必须已提交完成」是 T2b 之前就存在的既有前提，游标复位只是在该既有非法用法上多一个后果，故 (b) 不扩大范围而达到「不允许静默不一致」（注释+README+dev_log+手册四处如实登记）。
- 问题 3（行号引用不准）判定：闭环。自跑 git diff -U0 -- include/rhi/resources.h 得 @@ -299,0 +300,30 @@，新增块为 300-329（第 329 行是尾部空行），函数本体 300-328；README:268 与 dev_log:566 均写 300-328，与实测一致（沿用「函数本体跨度」口径）。全仓残留 300-323 / 300-318 实测 0 命中。
- 问题 4（调用方数量）判定：闭环，且文档写法与我的独立 grep 一致。我自己全仓 grep（include/src/tests/examples 的 .h/.hpp/.cpp）得：定义/声明 5 处（resources.h:296 纯虚、dx12_command.h:751、gl_command.h:513、debug_resource.h:521、test:501 桩），真实调用 6 处——preview_app.cpp:1179,1181、rhi_ui_renderer.cpp:1891,1896、debug_resource.h:523（装饰器转发）、resources.h:326（新默认体自身）。生产侧独立调用方 = 2 个（preview_app、rhi_ui_renderer）+ 1 个转发器（debug_resource.h），与文档「三个调用方」口径吻合；src/engine/ui_canvas_bridge.cpp 实测 bind_graphics_texture 出现次数 0（该文件只有 submit_and_wait 447/451 与注释），质量轮指出的「四个调用方」错误确已改正，全仓「四个调用方」残留 0 命中。
- README:215 T9 段落 dx12_command.h:779-780 漂移归属判定：属存量，不在本轮新增漂移之列（关键判断点结论）。实测 HEAD 中 begin_ui_render_pass 在 770-771 行，而 README 引的是 779-780 —— 即该引用在 HEAD 就已错 9 行，不是「原本正确被本次改动挤偏」；本轮实现轮 +89、修复轮 +119（hunk 23、89-97、767-875）把它推到 889-890，漂移从 9 行放大到 110 行。故按 §3.3 不属必须本轮修，但放大后该引用已实质误导，建议 T2c 文档同步时顺带改为 889-890。

## 验证方式与结果
【问题 1 实测】dx12_command.h:790-874 逐行回读：852-863 行落槽为 base + first_slot + i；847-851 低位占位循环；864 游标 = base + span；866-873 GPU 句柄按 base × 步长偏移 + SetDescriptorHeaps 在 SetGraphicsRootDescriptorTable 之前。越界守卫 812-818 命中后 return 走默认实现（非静默 t0）。新用例 965-1173 实测 OK 并输出 [T2b first_slot 读回] first_slot=1 rgba=0,255,255,255。

【问题 2 实测】dx12_command.h:89-97 注释与代码一致（97 行仅复位游标，无 fence 查询）；submit_deferred 638-653 / wait_deferred 655-661 确认 token 由调用方持有、缓冲不留存；dev_log:610-618 登记存在且写明局限与两个 submit_and_wait 证据点（preview_app.cpp:1219、rhi_ui_renderer.cpp:1957 已核对）；README:308-313 同名小节口径一致。

【问题 3 实测】git diff -U0 -- include/rhi/resources.h → @@ -299,0 +300,30 @@；README:268 = 300-328，dev_log:566 = 300-328；全仓「300-323」「300-318」0 命中。

【问题 4 实测】自跑全仓 grep 得真实调用点：preview_app.cpp:1179,1181 / rhi_ui_renderer.cpp:1891,1896 / debug_resource.h:523（转发）/ resources.h:326（默认体）；ui_canvas_bridge.cpp = 0；README:273 与 dev_log:572-575 均写「三个调用方」并显式注明 ui_canvas_bridge.cpp 0 处，与实测一致。

【A 回归实测（自跑，不引用他人数字）】ctest --test-dir build/tests/engine -C Release --output-on-failure → 「100% tests passed, 0 tests failed out of 8」，Total 22.05 sec，CTEST_EXIT=0；逐目标 test_coordinate 0.06｜test_context_spike 1.25｜test_context_host 6.81｜test_ui_canvas_bridge 13.08｜test_engine_runtime 0.32｜test_ecs 0.20｜test_depth_backproject_cv 0.03｜test_model_dispatcher 0.28，全 Passed。build\tests\Release\rhi\test_rhi_dx12.exe → 「12 tests ran / PASSED 10 / FAILED 2」，EXITCODE=1，失败仍为 dx12_compute_fixture.vector_add 与 grayscale_conversion（两条在 HEAD 的 test_rhi_dx12.cpp:64/139 已存在，属预存失败，按 C11 登记），失败数未增加。陈旧性核查：test_rhi_dx12.exe mtime 11:10:25 晚于 resources.h 11:03:02 / dx12_command.h 11:03:39 / test_rhi_dx12.cpp 11:04:17，且 dx12_resources.h 9:52、dx12_pipeline.h 9:57、dx12_context.h 10:00、compute_shader.h 12-17 均早于 exe ⇒ 二进制对当前源码有效，无需重编。

【B 注释规范 §3.2 三重判据（自跑）】(1) git diff -U0 取 + 行（排除 +++）：resources.h 30 / dx12_command.h 121 / test_rhi_dx12.cpp 731 = 882 行，** 命中 0、反引号 0、三反引号 0、emoji（U+2600-27BF/U+2B00-2BFF/U+FE0F）0。(2) 文件全量集合差：worktree 命中 resources.h:234,235 / dx12_command.h:885,937 / test_rhi_dx12.cpp:1178 共 5 处；git show HEAD 同名文件命中 resources.h:234,235 / dx12_command.h:766,818 / test:447 共 5 处，文本逐一相同 ⇒ 全部为 HEAD 存量（§3.3 历史容忍），且均不在本轮 + 行内（+ 行区间为 23、89-97、767-875、993-994；test 为 12-16、20、450-1174）。(3) hunk 行号映射回源码逐段扫描，无禁用 token；===== / ----- 分隔线与 @file/@brief 属允许。

【C 范围与红线】未新增测试目标：git diff --numstat -- tests/rhi/CMakeLists.txt tests/engine/CMakeLists.txt 无输出（ZERO DIFF），新用例进既有 test_rhi_dx12。红线：device.h 零 diff；types.h 3/1 且内容为 MYLIB_PERF_FENCE_STATS 缺省值注释（指向 cmake/Variables.cmake，与 T2b 无关，属用户并行编辑，§3.3 允许）；ui_canvas_bridge.cpp、rhi_ui_renderer.cpp、preview_app.cpp、test_context_host.cpp 全部零 diff。git status --porcelain 实测 127 项（M 64 / D 49 / ?? 14），T2b 7 文件全部为「 M」，无同行冲突；14 项未跟踪为并行会话产物（checkpoints s-7183ae43b9/s-a16b0b25b7/s-feec21ec2f、两份 plans、开发手册/rhi/debug/README.md、AI v3 train artifacts 与 5 个 tests/ai 文件、tests/debug/），均不属本轮。

【D 文档一致性】README §12b（262-336）与 dev_log T2b 节（558-653）与代码逐条对读一致：表堆生命周期、三处退化路径、空指针占位、srv_count 未动、采样器未新增、5 条用例取证表（含第 5 条 first_slot 用例及实测片段）均可与源码对应；开发手册 resources.md:256 与 directx12/dx12_command.md:281 已同步槽位契约与 deferred 已知限制；死链检查：新增 md 行 ]( 0 命中，引用路径 docs/compose/plans/2026-10-27-...md 与 docs/开发手册/rhi/debug/README.md 均 Test-Path True。

【发现的新增低危残留（不影响 4 条闭环）】R1 dx12_command.h:778-779 环形段落仍写「取一段连续 N 槽」，与修复轮改后的 span = first_slot + n（834-835 行注释与 836 行代码）口径不一致——修复轮只做新增未改写该段摘要，属语义变更后的邻近注释滞后。R2 README:305 / dev_log:607 的「21 次（64/3）」未按 span 复算（first_slot 非零时单次占用 > 3，回绕更早），修复者已自述未改方案 §5 口径。R3 resources.h:318「请分开绑定或从 t0 起一次绑全」中「分开绑定」在 DX12 上仍会被低位占位覆盖，措辞不严。R4 count > capacity 时 n = min(count, capacity)（807 行）静默截断至 64，无用例无文档（3 槽场景不触发）。

## 未完成项
- 本轮为只读复核，无未完成的修复动作。
- R1/R2/R3/R4 四条低危残留未由我修改（本轮禁止改文件），建议并入 T2c 文档同步或由父会话直接处置；其中 R3 建议在 T2c 动 bind_graphics_texture_table(1, ...) 之前收敛为「必须从 t0 起一次绑全」。
- 未做变异测试（回退实现验证用例判别力），判别力结论来自逻辑推演 + 实测输出与契约推导逐位吻合，未实际改码验证。
- 未重编：mtime 比对已证明二进制对当前源码有效，且外部 MSBuild 正在占用 build/，按 §3A「必要时重编」判定无需重编。

## 遗留风险
- 【T2c 高危前置 1，已缓解】first_slot 契约已落地并有用例钉住，但 DX12 会把 t0..t(first_slot-1) 覆盖成占位描述符。T2c 若用 bind_graphics_texture_table(1, {sphere, toon}, 2) 期望「t0 仍是 base」，会拿到 sphere 而非 base，且观感上像贴图错乱、难定位。T2c 必须改为从 t0 起一次绑全 {base, sphere, toon}。
- 【T2c 高危前置 2，未变】环形游标容量上限：按 span 计 24 材质 × 3 = 72 > 64 ⇒ 回绕，先录材质读到后录材质贴图。方案 §5 L86 已登记退路「三元组缓存表槽（本轮不做）」，T2c 开工前必须二选一。
- 【T2c 前置 3，未变】空指针槽占位语义是「绑了别人的贴图」而非「无贴图」，P-T3 的 1×1 白纹理回退必须由调用方补指针。
- 【T2c 前置 4，未变】表堆是设备级共享资源而命令缓冲每 buffer 独立实例；若 T2c 引入多 recorder 并发录制，两个 recorder 会并发写同一批槽位互相覆盖。当前调用方均单缓冲串行录制，未触发。
- 【T2c 前置 5】deferred 提交与 begin() 复位已在四处文档登记为调用方契约（无运行期强制）；T2c 若引入 deferred 必须 wait_deferred 后再 begin()，否则游标回 0 重写仍在途槽位（且该用法在 allocator Reset 上本就非法）。
- 【文档漂移】README:215 引用 dx12_command.h:779-780，实测 889-890（HEAD 时已是 770，属存量漂移，本轮放大到 110 行）。T9 范围，按 §3.3 未修，但建议 T2c 顺带改。
- 【口径风险，未变】方案 2026-11-17 C2 写「tests/engine 全部 7 个固定目标」，实测 tests/engine/CMakeLists.txt 有 8 个 add_test；本轮 ctest 按 8 跑并 8/8 全绿。T7 复核须按 8 为准。
- 【预存失败误判风险，未变】test_rhi_dx12 的 vector_add / grayscale_conversion 长期红（GLSL→HLSL 转换 error X3000，指向 layout(std430, binding = N)），已按 C11 登记；本轮失败数仍为 2 未增加，但后续若有人当作回归会误判。
- 【外部构建占用】复核期间外部 cmake/MSBuild/link 持续在跑 AI 训练目标（PID 47740 等），后续若同时构建 rhi 目标可能遇 LNK1104；按 C1 应等待而非换目录/改 ACL。

## 下一步建议
结论：闭环。质量轮 4 条问题全部独立复核通过（问题 1 落槽/守卫/差异边界/判别力四项、问题 2 注释如实+dev_log 登记+方案 (b) 理由成立、问题 3 行号 300-328 与 git diff -U0 一致、问题 4 调用方清单与自跑 grep 一致），回归 8/8 全绿与 rhi 12 ran/10 PASSED/2 FAILED（失败数未增加，仍为预存失败）实测达成，注释规范新增零违规、5 处存量违规经 HEAD 回读确认为既有，红线与 C2 合规，无自述与事实不符。建议父会话裁定「可进入 T2c」，并把四条低危残留（R1 环形段落 N→span 措辞、R2 21 次口径按 span 复算、R3「分开绑定」措辞、R4 count>64 截断）并入 T2c 文档同步；T2c 开工前必须先裁决：① 绑定方式（必须从 t0 起一次绑全）② 环形游标退路（三元组缓存表槽 vs 每材质独立录制段，按 span 复算容量）③ 空指针槽→1×1 白纹理由调用方补指针 ④ deferred 必须先 wait_deferred ⑤ README:215 T9 行号顺带改为 889-890 ⑥ C2 的 7 vs 8 目标口径按 8 为准。

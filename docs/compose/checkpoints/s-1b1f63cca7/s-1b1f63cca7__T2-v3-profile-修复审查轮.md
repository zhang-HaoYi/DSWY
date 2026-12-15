# T2-v3-profile-修复审查轮

生成时间：2026-11-21T14:38:29.633Z
> 会话：s-1b1f63cca7

## 本轮目标
复核 T2 v3 性能调试层修复轮是否真正闭环

## 变更文件
- 无代码改动（只读复核轮，仅写本检查点）

## 关键决策
- P1 部分闭环：上行/下行字节确有真实非零数据（t2p1_fix 产物 rows=296 up=30416896 nz=144 down=34572800 nz=296，与自述完全一致），口径来自 diagnostics::gpu_bytes_up() 增量（gpu_executor.cpp:285-286/490-495），实现位于 compute_context::note_bytes_up→gpu_path_telemetry.cpp:186 的全局累计计数；该计数是**进程级**累计，节点窗口增量仅在有唯一写者/单调推进时正确 —— 本 bench 单帧顺序执行，且实测所有 296 行 backend=dx12、上传只在 conv2d/batch_norm/c2f 节点（纯 GPU 节点）出现，未发现 CPU 参考档污染；但测试/bench 均在单执行器内顺序跑，跨会话并发未证。
- P1 CPU 参考污染：bench 显式 gopts.compare_per_node=false（bench_inference_v1v2.cpp:1690），test_v3_profile_layer 只跑 v3run::Session（CPU 执行器，无 GPU 上传路径），故两者都不污染；但 run_cpu_pass（gpu_executor.cpp:539）在 compare_per_node=true 时会上传吗未逐行核（时间不足），仅能确认 bench 档不会触发。
- P2/P3/P4 自查：executor.obj/gpu_executor.obj 中 __prof=0、prof_frame_ms=0、next_profile_frame_seq_=0；灵敏度对照 V3R1003=8/4、intraop_subtask_scope=9/0、blocks_dispatched=2/0、warm_prologue_params=4/4、download_to_slot=3，检索有效。`profile_layer` 命中 1 次/obj，上下文 = 头文件绝对路径串（MSVC 调试信息），非标识符，修复轮解释成立。
- P2 源码仍有真漏：executor.cpp:866/954/1101/1162 的宏调用点未包 #if，关闭态靠宏展开为空语句（(void)0 / false）——这些位置 lambda 捕获列表写成 `[..., op V3PROF_CAPTURE(prof)]`（:958/:980），关闭态展开后语法合法但**这是宏依赖的隐式正确性**，且 :1374-1378 的 prof_frame_ms 段确已包进 #if（P2 所称 1372-1374 已修属实）。
- P5 基本属实但有偏差：git diff HEAD 对 bench 该文件 added=327 removed=4，8 个 hunk；其中与本轮相关的仅 profile_layer.h include + MYLIB_V3_PROFILE_DECLARE_LAYER 两行（:144-145 及 3 行注释），自述「6 行」含注释，其余 321 行属 T3（gpu_executor.h include、run_v3_round_gpu、run_v3_tiers_gpu、abort 码），与 T3 检查点自述的改动面一致，bench 既有逻辑 4 删除行 = T3 的 device_tag/打印行，非 T2 引入。
- P6 无重入论证成立：flush_impl 持 impl_->mu（profile_layer.cpp:509）期间只调 emit_all→write_rows_csv/write_frames_csv/write_json，三者只读 rows/frames 且只走 fopen/fwrite/fflush/fclose（write_file_raw:171），无任何路径回调 close_sample/registry_add 等再次取 impl_->mu；故普通 mutex 不重入。但 write_json 退出期仍构造 unique_lock(g_tl_mutex, defer_lock) 不 lock（:426-427），仅读 g_tl_marks。
- P7 论证成立但降级是「明确不采集」非静默：~layer 先 compare_exchange 摘 g_active（:469-470），此后 begin_node_*/record_gpu_node/frame_* 全部在 layer::active()==nullptr 早退，timeline_end_frame 也早退 ⇒ 无并发写者，只读 g_tl_marks 安全；JSON 的 timeline 键与数组结构照常输出（:416-437），只是退出期不持锁、不再有新增标记。实测三份 exit-smoke 产物的 timeline 均为 0 条（attach_rhi_timeline 全仓无调用者，GPU 时间轴本就未挂接）。
- OFF 指纹 116892407060c9e3 复现：手跑 build/tests/Release/neural_network/test_v3_profile_layer.exe —— [v3-profile][gate] diff=0 outputs=1 fnv1a64=116892407060c9e3，EXIT=0，1 test PASSED。
- ON 构建内 layer-present vs layer-absent diff=0 断言当前**无法生效**：该断言在 #if MYLIB_V3_PROFILE 内（test_v3_profile_layer.cpp:425-570），而 build/ 下当前 exe 为 OFF 构型（扫描 upload_bytes/schema 键/peak_concurrency 均 0 命中，仅测试自身字面量命中），实测输出了「MYLIB_V3_PROFILE=0：关闭态只做位级门」分支 ⇒ 与质量轮结论相同，单构建内该硬门退化。
- MYLIB_V3_PROFILE 已恢复 0：profile_switch.h:21 `#  define MYLIB_V3_PROFILE 0`（mtime 22:23:32）；build/ 下 profile_layer.obj 仅 6161B（22:23:57），扫描 v3_profile/schema/upload_bytes/peak_concurrency/timeline/transfer_totals 全 0，属空 TU，无 ON 残留。
- 不回归 PASS：test_executor_parity.exe EXIT=0（[TOTAL] diff=0 elems=979776）；test_executor_delivery_stats.exe EXIT=0（3 tests PASSED）。
- C4 PASS：git diff --stat -- include/runtime src/runtime 为空。
- 改动面 PASS：git status 中 v3/run 下仅 executor.cpp、gpu_executor.cpp 为 M，profile_layer.h/.cpp、profile_switch.h 为未跟踪新增；conv2d_operator.h/.cpp 与 include/rhi/** 的 diff 检索 V3PROF/v3_profile/profile_layer/MYLIB_V3_PROFILE 全 0 命中；executor.h、gpu_executor.h 未在本轮 diff 中新增 profile 内容。
- 新增宏两态对称：profile_layer.h:251-255 开启态 V3PROF_NODE_DECL 声明变量、V3PROF_CAPTURE 展开 `, var`；296-298 关闭态分别展开 `((void)0)` 与空，且实参在替换表中不出现（预处理期丢弃，连实参表达式不求值）——两态对称，关闭态无标识符残留（obj 实测 __prof=0 佐证）。
- 新发现（中）：帧序号非全局唯一。GpuExecSession 的 next_profile_frame_seq_ 是实例成员（gpu_executor.cpp:661-663，从 1 起），bench 两臂各自新建会话 ⇒ 两份会话的 frame 号都从 1 开始。实测 /temp/t2p1_fix 产物 frames=8 行但 frame 列只有 {1,2,3,4} 四个不同值（各出现两次），rows=296 中 frame=1 有 74 行（37 节点 ×2），同 (frame,node) 出现两行。这正是 T5 取证要用的帧级聚合键，跨会话混叠会让 frames[] 条数翻倍、逐帧归因错配。
- 新发现（轻）：by_key 键为 (frame_seq<<20)|node（profile_layer.cpp:314-316），跨会话同帧号同节点会互相覆盖，end_node_frame 可能收口到另一会话的采样单元（close_sample 幂等保证不重复出行，但归属可能错）——与上一条同源，需把会话标识并入键或改用全局单调帧号。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- P1 上行字节为进程级累计计数 gpu_bytes_up 的节点窗口增量，只在单执行器顺序执行时成立；若将来同进程多会话/多线程并发跑 GPU 帧，其他会话的上传会被算进本节点窗口（当前产物为 dx12 单臂顺序，未见污染，但口径边界未在代码上锁定）
- 本次只读复核未重新构建 ON 构型（20 分钟预算内无法完成），ON 侧证据全部来自修复轮留下的 /temp/t2p1_fix、t2p1_probe、t2p1_gpu 产物与当前源码的静态比对，无法独立复现 ON 编译与运行
- run_cpu_pass（compare_per_node=true 时的纯 CPU 参考档）是否会触发 GPU 上传未逐行核实，仅确认 bench 档显式 false、单元测试不走 GPU 执行器

## 下一步建议
修复轮/实现者需处理两条新发现：①把 v3 调试层的帧序号改为跨会话唯一（全局 atomic 递增，或把 GpuExecSession 实例 id 并入 frame_seq/by_key 键），否则 frames[] 行数与逐帧归因在 bench 两臂（乃至将来多图并发）下混叠；②在 ON 构建里补一次真实运行 test_v3_profile_layer，让「layer-present vs layer-absent diff=0」这条硬门真正执行（当前 OFF 构型下该断言整段被 #if 剔除，形同虚设）。另建议父会话裁定：C1「不留分支」口径下，插桩点用宏展开 ((void)0)/false 是否满足落地检查（源码里仍有预处理期消失的宏调用，obj 已证 0 残留）。

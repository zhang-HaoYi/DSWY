# T3-zero-copy-bareframe-质量轮

生成时间：2026-11-11T10:58:43.070Z

## 本轮目标
独立只读验收 T3（消除源节点整张量拷贝 + 丢帧期 letterbox 白做）：逐条复核 A（源节点免拷贝与引用安全四条论证）、B（submit_frame 裸帧入口）、C（C1/C2/C3/C5/C6 硬约束自跑）、D（手册一致性与 file:line 脚本核对）、E（实现者自报的 test_parallel_inference 偶发失败 14/15 独立追查 + test_async_parallel 10/10 与断言力），不采信实现者自述，自己编译运行取证。

## 变更文件
- 无源码改动（只读轮）。说明：本轮未修改任何源码、头文件、文档或测试文件；git status --porcelain 计数与开工前一致（33 项），HEAD 仍为 ecdc0786。
- 仅产生并已删除的临时文件（均在 E:\文档\work_space\C++\My_lib 下、.tmp_ 前缀、已逐个核对绝对路径后按 LiteralPath 删除，剩余数=0）：.tmp_refs_extract.ps1、.tmp_refs_claims.ps1、.tmp_refs_claims.csv、.tmp_refs_dom.ps1、.tmp_refs_dom_out.txt、.tmp_refs_list.ps1、.tmp_refs_list_out.txt、.tmp_refs_out.txt、.tmp_verify_refs.ps1、.tmp_verify_refs_out.txt、.tmp_stale_prose.ps1、.tmp_stale_out.txt、.tmp_final_refs.ps1、.tmp_final_refs_out.txt、.tmp_run_parallel_10.txt、.tmp_run_async_10.txt、.tmp_t4_fail.txt、.tmp_t4_idle.txt。
- 构建产物（定向、增量）：build\tests\Release\neural_network\test_parallel_inference.exe 17:54:09、test_intraop_scheduler.exe 17:55:30、test_async_parallel.exe 17:57:24、build\src\AI\neural_network\Release\mylib_ai_neural_network.lib 17:55:58、build\bin\Release\yolov8_demo\run_yolov8.exe 18:38:43 —— 均新于对应源码（源码 16:54:17~17:29:32）。

## 关键决策
- 总裁定：**未通过**。两条独立否决项：(1) E 项——我复现了实现者报告的偶发失败，失败用例是 t4_async_parallel_keeps_v2_concurrent，而该用例同时走 T3 改动的两处路径（ParallelInferenceEngine 源节点分支 + AsyncParallelEngine dispatcher/execute_frame_），按本任务明令「若失败用例走的是这两处则风险显著上升，必须判未通过」；(2) D 项——实现者自称 file:line 回读 mismatches=0，我用自写断言式脚本（149 条）复核得 13 条 MISMATCH，其中多条是 T3 本轮新写入的陈旧行号，且与同一文档 §9 表的正确值自相矛盾。
- A 项全部通过（A1 值拷贝确实消失；A2 四条引用安全论证我逐条独立复核成立；A3 三条前提写在注释里但「回退条件」只写在手册 §2.2.2 而代码内无显式回退指令、无任何运行期断言——实现者的「无运行期断言」属实）。
- B 项全部通过（签名与 V1 同形；letterbox 确实移到执行侧；画布口径链 k_input_size→fill_postprocess_from_config:213-214→set_postprocess_config:1368→移交:1381 成立且单一事实源；两入口共用 admit_locked_/next_seq_/in_flight_/release_locked_；四条失败路径都落同一收尾记账；V1 行 HEAD:646 与 WORK:674 逐字节相同）。
- C 项全部通过（C1 diff 为空；C2 两行逐字未改且不在 diff；C6 cap=threads-1 在 :263 未动；C3 无新依赖/无线程池 init/无二次 init；C5 demo 退出统计未破坏、lb_warned_ 删除干净）。
- D 项未通过：手册内容（§9 五小节 / §2.2.2）齐备且与代码一致，但 file:line 有 13 条不符，含 3 组「正文旧值 vs §9 表新值」的文档内自相矛盾。
- E 项判定「与 T3 无法排除」而非「无关」：t4 失败机理是 T7 错峰派发（wait_until + service/N）在毫秒级 mock 服务下与帧完成赛跑，机制本身属 T7 遗留；但 t4 的执行路径 100% 经过 T3 改动点，且 T3 让源节点少一次拷贝、单帧更快 ⇒ 在同样错峰间隔下更容易「前一帧先完成」，方向上会抬高该失败率，故不能判无关。
- 构建纪律遵守情况：只做 4+1 个定向 target（mylib_ai_neural_network / test_parallel_inference / test_intraop_scheduler / test_async_parallel，另单独 run_yolov8），未做全量、未用 --clean-first、未新建构建目录、未改 ACL/完整性级别、全程无一次权限拒绝。
- 只读纪律遵守情况：未修改任何源码/头文件/文档/测试，未做任何 git checkout/restore/reset/stash/commit/add；git status --porcelain 仍为 33 项、HEAD 仍为 ecdc0786。唯一写盘是 .tmp_ 前缀的 18 个临时脚本/输出（已全部删除）与构建产物。

## 验证方式与结果
【A1 源节点值拷贝确实消失——通过】git diff parallel_inference_engine.cpp 显示 `- const Tensor input = router_cpu_value(name);` → `+ const Tensor& input = *router_cpu_ref(name);`；旧闭包 router_cpu_value（值返回）已整体删除，新闭包 router_cpu_ref 返回 `const Tensor*`（:457-460，锁内只 `&frame.router.get(n)`）。使用点 :488 `const Tensor& input = *router_cpu_ref(name);`；RHI 用途 :490 `gpu::ComputeInput::from_cpu(input, LayoutKind::image)`——查 include/AI/neural_network/gpu/compute_io.h:33-39，from_cpu 内部 `in.cpu = t;` 仍是拷贝，但这是 RHI 上传所必需、且与 V1 同形（inference_engine.cpp:320-323 完全同构），不是「换个名字仍拷贝」；CPU 用途 :498 `op->forward(input)`，形参签名经查为 `mylib::result<Tensor> forward(const Tensor& input)`（如 conv2d_operator.h:45），按引用接收，不再拷贝。全文已无 router_cpu_value 残留。

【A2 四条引用安全论证——我独立复核，五条全部成立】① tensor_router.h:62 实测为 `std::map<std::string, Tensor> tensors_;` → 节点式容器，插入其它键不使既有元素引用失效，成立。② 帧首独占写入：parallel_inference_engine.cpp:947-951 实测 `for (...) frame->router.store(operator_names[sources[i]], inputs[i]);`，:948 原文注释「此时本帧尚无任何节点在跑（未派发）⇒ 独占访问，不必取 frame->router_m」——声明真实存在，成立；注意读侧仍持锁（router_cpu_ref 内有 lock_guard），只有帧首写侧免锁，因写先于任何派发故无竞争。③ 本键再次写入 :504 `router_store(name, fwd.value())` 在 :498 forward 返回之后，成立。④ erase/clear 零调用：我自己 grep（不只信自述）`erase_cpu|router\.clear|\.clear\(\)` 得本文件仅 5 处命中，全部为注释（:478）或非 router 对象（:352 op_guards_.clear、:849 frame->ready.clear、:1067 out_deps->clear、:1366-1367 detect_cfg 的 feat_h/w_list.clear）；全仓 grep `erase_cpu|router\.clear\(\)` 的**真实调用点**只有 inference_engine.cpp:258（V1 条件 `dag_state_->dag->router.clear()`）与 training/dag_trainer.cpp 的 4 处（:713/:714/:2961/:2962/:3159/:3337），均不碰 V2 的每帧 FrameState router；多帧并发时每帧各自一个 router 实例（:938 make_shared<FrameState>），无跨帧 erase/clear 路径。⑤ static empty 线程安全：tensor_router.cpp:10-17 实测 `static const Tensor empty; ... return empty;`，magic-static 初始化线程安全，成立；**更关键的「源节点名字是否可能未命中」**：build_dag 的 sources[] 由「无入边」算出（:340-349），run_frame_ 在 :929 先校验 inputs.size()==sources.size() 否则直接失败返回，随后 :947-951 用**同一组** operator_names[sources[i]] 写入 ⇒ 名字必然命中，未命中路径实际不可达；即便命中失败，改动前 router_cpu_value 也是 get 返回的值拷贝（同样是那个空 Tensor），行为**等价**，未引入新的静默错误面。

【A3 三条回退条件是否写在代码里——部分通过，需记为表述夸大】代码注释 :467-486 把三条前提（std::map 节点式 / 帧首独占且本键下次写入晚于使用点 / 帧内无 erase/clear）逐条写明了，其中 ① 明确写了「若换成 unordered_map（rehash 会搬元素）或不连续容器，本引用写法立即失效」；但**代码内没有一段显式的「回退条件 ⇒ 必须改回值拷贝」指令**（grep 「回退」只命中 :384/:535 两处与 T3 无关的 GPU→CPU 回退）。显式三条回退清单**只**写在手册 parallel_inference_engine.md:110-112。检查点第 10 条称「已在代码内就地写明论证 + 三条回退条件」——论证属实、回退条件只到手册，属表述夸大。「无运行期断言」**属实**：全文件 grep `assert` 零命中。评估：对后续维护是可接受的残留风险（前提已就地可读、且失效模式是结构性改动而非日常改动），但「代码内已有回退指令」不成立。

【B4 签名与 letterbox 相位——通过】V1 async_inference_engine.h:191-192 声明 `size_t submit_frame(const uint8_t* bgr, int width, int height, uint64_t frame_id = 0);`；V2 async_parallel_engine.h:150 逐字同形。提交线程只做像素 memcpy：async_parallel_engine.cpp:153-154 `slot->raw_bgr.assign(bgr, bgr + w*h*3)`，该函数体内无任何 letterbox 调用；letterbox 在 execute_frame_ :311-336（调用 :323），位于 predict :339 之前。demo 侧：git diff 显示 V2 分支旧代码（`data::letterbox_meta meta; auto lb = letterbox_bgr_to_nchw(...); Tensor input({1,3,640,640}, lb.value()); return v2_->submit(std::move(input), id);`）已整体删除并替换为 :672 `return v2_->submit_frame(bgr, width, height, id);`，提交线程零像素变换成立。

【B5 画布边长口径链——通过，且无第二个可漂移口径】链路实测：run_yolov8.cpp:77 `static constexpr size_t k_input_size = 640;` → :212-214（在 fill_postprocess_from_config 内）`pcfg.input_h = k_input_size; pcfg.input_w = k_input_size;` → :1361 `fill_postprocess_from_config(pcfg, net_config)` → :1368 `engine->set_postprocess_config(pcfg)` → :1381 DemoAsyncLayer 构造（移交 engine_v2 所有权）。所以 submit_frame 读到的 postprocess_config().input_h 就是 640=k_input_size，单一事实源成立。engine 侧 V2 的 postprocess_config() 是 `postprocess_config() const override { return post_config_; }`（parallel_inference_engine.h:171），无第二套存储。demo 行为不变：显示侧 :1446 仍用 `compute_letterbox_meta(frame.cols, frame.rows, k_input_size)`，与执行侧 640 同一常量。

【B6 混用两入口的 seq/保序/记账——通过】submit(:77-110) 与 submit_frame(:112-175) 都：`++stat_submitted_`（:79/:115）→ `admit_locked_()`（:85/:140）→ `slot->seq = next_seq_++`（:92/:146）→ `in_flight_.emplace` + `pending_.push_back` + `++stat_accepted_` + peak 记账（:91-103/:145-163）→ `release_locked_()`（:105/:165）→ unlock 后 notify_one。两处主体逐字同构，seq 单调、保序交付（唯一 release_locked_ :386-419）、in_flight_ 记账不可能漂移。返回语义：admit_locked_ 返回 1 且 admit_granted_==false ⇒ 两入口都 `return 1` 且不入队（:86-89/:141-143），语义一致。

【B7 四条异常兜底——逐条读代码，通过】(a) letterbox 失败：:325-329 置 result.ok=false/error、ready=false，**不进 predict**；(b) 执行侧画布非法 double-check：:315-320 同样置 ok=false/ready=false；(c) predict 抛 std::exception：:347-351 catch，置 ok=false 并打 _war；(d) 抛非标准异常：:352-356 catch(...)。四条路径全部落在 try/catch 之内或其后，而收尾记账块 :358-376（`if (executing_ > 0) --executing_;` :361、置 done :371、`++stat_completed_`、失败 `++stat_failed_`、`release_locked_()` :375）位于 try/catch **之外且无条件**执行 ⇒ executing_ 不漏减、stop() 的 `drain_cv_.wait(executing_==0)` 不会永久挂起、worker 不 terminate。（附一条实现者未提及的小面：submit_frame 内 :153 `raw_bgr.assign` 若 bad_alloc 会向调用方抛出——但 V1 的 submit_frame :330 同样不捕获，非回归。）

【B8 demo V1 行逐字未动——通过】git show HEAD:examples/yolov8_demo/run_yolov8.cpp 取 :646 原文 `        return v1_->submit_frame(bgr, width, height, id);`；工作区 :674 逐字符比较 `-ceq` 判为 BYTE_IDENTICAL: YES。V2 分支已改调 submit_frame（:672）。

【C1——通过】`git diff --stat -- src/.../inference_engine.cpp src/.../async_inference_engine.cpp` 输出为空（脚本判 IsNullOrWhiteSpace ⇒ C1_OK: <empty>）。
【C2——通过】bench_inference_v1v2.cpp:1825 实为 `const bool tp_ok = tp_ratio >= 2.5;`、:1831 实为 `lat_ok = lat_ratio <= 1.0;`，两行原文在；`git diff -- bench_inference_v1v2.cpp | Select-String 'tp_ratio|lat_ratio'` 输出为空 ⇒ 两行不在 diff 里。
【C3——通过】vcpkg.json / 顶层 CMakeLists.txt 零 diff；src/AI/neural_network/CMakeLists.txt 只加了 intraop_continuation.cpp 源文件项（T8 产物，非第三方依赖）；tests/ai/neural_network/CMakeLists.txt 只加了 SOURCE_DIR 编译定义。T3 两个文件内无 `pool.init`/`get_pool().init`（只有注释里的历史说明「绝不 init」）；async_parallel_engine.cpp:66 的 dispatcher_ 与 :260 的专用帧线程均为既有代码（git diff 未触碰这两处）。
【C5——通过】demo 的 print_exit_observability（:977 定义、:1561 调用）完整保留：:982 `v2_engine->stats()`、:1008 `get_intraop_sched_stats()`，含 T2 的 load_effective_* 与 A3 的 reject×kind 矩阵，观测面未削弱。lb_warned_ 删除干净：全仓（demo + inference 目录）grep 零命中；git diff 显示删除的是 `- bool lb_warned_ = false;` 及其唯一使用点（V2 提交侧 letterbox 失败的一次性 LOG_WARN）。代价是 letterbox 失败告警由「提交侧一次性 LOG_WARN」变为「推理失败日志的既有去重路径」（run_yolov8.cpp:1451-1454 last_pred_error），不静默但形态变弱——实现者已在遗留风险段声明。
【C6——通过】intraop_continuation.cpp:263 实为 `const int cap = (threads > 1) ? (threads - 1) : 0;   // ★ −1 是 64 线程防线的本体`，未改（该文件为 untracked ??，git diff 恒空，故以原文核对为准）。

【D14 手册 content——通过】async_parallel_engine.md 新增 §9（:222 起）含五小节：9.1 契约表 / 9.2 与 submit(Tensor) 的关系 / 9.3 画布边长口径与为何不加 Options 字段 / 9.4 异常兜底四行表 / 9.5 回归用例；§5 实现位置表加 submit_frame 行、§6 分工表已改为「有，且 letterbox 在执行侧」、§4.4 submitted 口径改为两入口合计。
【D15 parallel 手册与代码一致——通过】§2.2.2（:78-112）的闭包/使用点对照表（router_cpu_value→router_cpu_ref :457-460、使用点 :488）、四条依据表（tensor_router.h:62 / parallel_inference_engine.cpp:949 / :504 vs :488-498 / 检索结论）、回退条件三条，逐条与源码核对一致。
【D16 file:line——未通过，我核出 13 条不符，无法复现 mismatches=0】自写断言式脚本（149 条「文件+行范围+期望出现在该范围内的源码子串」，范围命中即 PASS）：CHECKED=149 PASS=136 MISMATCH=13 OUT_OF_RANGE=0。全部 13 条如下（均已对照源码实际行）：
  (1) async_parallel_engine.md:193 称 `dispatch_interval_locked_()` 在 :126-134，实际定义在 **:201**；
  (2) async_parallel_engine.md:193 称 dispatcher_loop 错峰等待 :141-162，实际 dispatcher_loop 起点 **:211**、wait_until 在 **:236**（:141-143 实际是 submit_frame 的丢本次分支）；
  (3) async_parallel_engine.md:196 称 EMA 更新 :248-255，实际 **:365-369**；
  (4) async_parallel_engine.md:199 称 bootstrap 先验 ``:34``，实际 **:35**；
  (5) async_parallel_engine.md:208 称准入判定 :84，实际判定本体在 **:179**（:84 是一行注释）；
  (6) async_parallel_engine.md:209 称满载丢弃两分支 :85-98，实际 **:177-195**（:85-98 是 submit 的入队主体）；
  (7) async_parallel_engine.md:245 称 submit_frame 的 submitted 计数 :114，实际 **:115**（:114 是 unique_lock；submit 侧是 :79）；
  (8) async_parallel_engine.md:230 称 V1 像素拷贝 :329，实际 assign 在 **:330**（:329 是注释）；
  (9) parallel_inference_engine.md:62 称 run_frame_ :838-1063，实际 **:866-1091** —— 与同文档 §9 表（:620 写 :866-1091）**自相矛盾**；
  (10) parallel_inference_engine.md:153 称失败作废 :807-821，实际 **:840-848**；
  (11) parallel_inference_engine.md:590 调用链称 on_complete 闭包 :583-612 / finish :588 / release :597 / router.store :605 / complete_node_ :611，实际 **:611-640 / :616 / :625 / :633 / :639**（整段偏移 +28）；
  (12) parallel_inference_engine.md:600 称 complete_node_ :768-832、:602 称内联归还点 :658，实际 **:796-860**、归还点在 **:686** —— 同样与 §9 表（:619 写 :796-860、:618 写 :686）**自相矛盾**；
  (13) parallel_inference_engine.md:162 称专用帧线程 ``:383``，实际 live_driver_threads_==0 的等待在 **:497**；同段 ``:176-202`` 实际是 admit_locked_ 区，真正的 dedicated_driver_ 分支在 **:251-277**。
  归因说明：第 (9)(10)(11)(12)(13) 条所在文本均为本轮工作区**新增行**（git diff 中为 `+`），说明 T3 在更新 §9 表的同时把 §2.2/§3.1/§3.2/§8.1 正文写成了旧值/中间值；第 (1)-(8) 条是 async 手册 §8 正文与 §9.1 的行号，属同一类未重解析。故「回读至 mismatches=0」不成立，与「125 条 checked / mismatches=0」的自述冲突（我的覆盖含正文引用，不只表格）。
  另附**代码内注释**的同源不准（T3 本轮新写）：parallel_inference_engine.cpp:473 称帧首写源输入在 «:919-923»，实际 **:947-951**；:475-476 称本键再次写入在 «下方 :476 附近»，实际 **:504**；:484 称 static empty 在 «tensor_router.h:11-16»，实际在 **tensor_router.cpp:10-17**（header 的 11-16 是公开接口声明）。手册 §2.2.1 的 :947-951 是对的，即代码注释与手册互相矛盾。

【E17 偶发失败——已复现，判定「与 T3 无法排除」】逐次结果（表见 risks/unfinished 说明，全部为本轮实跑）：
  · test_parallel_inference 全量 10 连跑（后台作业 pwsh-6a7fe21f13f947bf）：RUN1 pass 15/15、**RUN2 FAIL t4_async_parallel_keeps_v2_concurrent**（14/15）、RUN3 pass、**RUN4 FAIL t4**（14/15）、RUN5~RUN10 全 pass ⇒ 2/10 失败（20%）。
  · 追加 5 次全量（作业 pwsh-5fcd98e382e44678）：attempt1 **FAIL t4**（peak_concurrent=1）、attempt2 pass(peak=3)、attempt3 pass(peak=2)、attempt4 pass(peak=3)、attempt5 pass(peak=2) ⇒ 1/5 失败。
  · 仅 t4 过滤 12 连跑（--debug_filter '*t4_*'）：失败 2 次（第 3、第 9 次；第 3 次 peak=1）、通过 10 次 ⇒ 2/12。
  · 仅 t4 再 10 连跑（低负载时段）：失败 1 次（第 8 次，peak=1）、通过 9 次 ⇒ 1/10。
  合计：全量 15 次 3 红（20%），t4 单测 22 次 3 红（13.6%）。失败输出（完整保留）：
    `AsyncParallelEngine×V2：peak_concurrent=1，引擎帧并发峰值=1，节点在飞峰值=2` / `Expected: ast.peak_concurrent >= 2 is true / Actual: false` / `Expected: vst.peak_concurrent_frames >= 2 is true / Actual: false` / `[ FAILED ] parallel_inference_fixture.t4_async_parallel_keeps_v2_concurrent (2 failures)`。即**失败用例固定为 t4，断言固定为 :586 与 :589**，node 在飞峰值恒 ≥2（说明节点级并发是好的，坏的是帧级并发没叠上）。
  机理定位：t4 一次性投 3 帧后连续 wait_take_result；AsyncParallelEngine 的错峰派发（dispatcher_loop :234-236 `deadline = last_dispatch_tp_ + dispatch_interval_locked_(); if (now >= deadline) break; dispatch_cv_.wait_until(lock, deadline);`）在 mock 服务≈0ms 时会让第 1 帧在第 2 帧被派发之前就跑完 ⇒ executing_ 回落、帧级峰值恒 1。该机制是 T7（2026-11-07 错峰派发）引入的既有赛跑，非 T3 新增（T3 的 git diff 未触碰 dispatcher_loop / dispatch_interval_locked_ / submit 的准入语义）。
  是否与 T3 相关：**无法排除**。理由：① t4 的图 make_detect_graph 的 conv_a 是无入边源节点 ⇒ 必经 T3 改动的 `deps.empty()` 分支；② t4 用 AsyncParallelEngine ⇒ 必经 T3 改动的 submit/execute_frame_ 收敛路径；③ 方向上 T3 让源节点少一次拷贝（尽管 t4 输入仅 16×48×48×4≈147KB）、单帧更快 ⇒ 在同样 service/N 间隔下更易「前一帧先完成」，会抬高该赛跑失败率。旁证（弱）：T2 修复轮检查点 :36 记录过「t4 曾失败，git stash 回基线复编后同样失败」，即该 flaky 早于 T3 就存在——但那是实现者自述、且我本轮被禁止 git stash，无法独立复现基线对照。
  另：test_async_parallel 我自己 10 连跑全部 10/10（运行 1~10 逐次 exit=0 ran=10 passed=10，耗时 6.2/3.9/1.8/1.7/1.8/1.6/1.6/1.7/1.7/1.8 s），与实现者 10/10 一致，未复现任何抖动；test_intraop_scheduler 我**只构建未运行**（不在 A~E 验收范围）。
【E18 新增 T10 的断言力——通过但有一处表述夸大】test_async_parallel.cpp:625 `DEBUG_TEST_F(..., submit_frame_letterbox_runs_on_execution_side)` 内共 **36 处 DEBUG_EXPECT_***（EQ/TRUE/FALSE），不是只打印：①断言进入 predict 的 shape 为 [1,3,96,96]（引擎 pcfg.input_h=96 故意非 640，若实现写死 640 会立刻挂）、predict_calls==1；②裸帧与 Tensor 交替混投 4 帧，断言交付 frame_id 顺序 0,1,2,3 且 submitted/accepted/completed/delivered 全为 4；③非方图口径/nullptr/宽高非正返回 0 且 accepted 不增、try_take_result 无值；④满队列且 pending 空时返回 1、dropped==1、被丢帧 predict_calls 不增。mock 侧新增 last_shape()/predict_calls() 观测面（shape_m_ 保护）确为真断言。**但**检查点第 15 条称「用 predict_calls 断言被丢帧没有进入 predict（即没白做 letterbox）」——该断言只能证明没进 predict，**不能**证明没白做 letterbox（若实现把 letterbox 放在提交侧，predict_calls 同样不增）；真正排掉该成本的是代码结构（:141-143 的 `return 1` 早于 :153 的 raw_bgr.assign 与任何像素变换），不是这条测试。属可接受但需更正的口径。

【构建纪律】只定向：cmake --build build --config Release --target mylib_ai_neural_network test_parallel_inference test_intraop_scheduler test_async_parallel（一次）+ --target run_yolov8（一次）。未做全量、未用 --clean-first、构建目录固定 build、未新建目录、未改 ACL/完整性级别、**零次权限拒绝**。产出时间戳均新于源码（见 changes）。

## 未完成项
- 【D 项·必须修】手册 file:line 13 条不符（清单见 verification D16），其中 parallel_inference_engine.md 内 §2.2/§3.1/§3.2/§8.1 正文与 §9 表给出两个互相矛盾的值（run_frame_ :838-1063 vs :866-1091；complete_node_ :768-832 vs :796-860；内联归还 :658 vs :686），async_parallel_engine.md §8 正文与 §9.1 也是旧值。修法建议：把两支脚本的覆盖范围从「§5/§9 表」扩到**全文所有 file:line（含正文、含代码注释）**，并加一条机器可判的交叉检查——同一文档同一符号只允许出现一个行号值。
- 【D 项·必须修】代码内 T3 注释三处行号不准（parallel_inference_engine.cpp:473 «:919-923» 应为 :947-951；:475-476 «下方 :476 附近» 应为 :504；:484 «tensor_router.h:11-16» 应为 tensor_router.cpp:10-17）。热路径旁的注释误导性最强，且与手册 §2.2.1/§2.2.2 自相矛盾。
- 【E 项·必须处置】t4_async_parallel_keeps_v2_concurrent 是被证实的 13.6%~20% 失败率 flaky（我 22 次 t4 单测 3 红、15 次全量 3 红），失败断言固定为 test_parallel_inference.cpp:586 `ast.peak_concurrent >= 2` 与 :589 `vst.peak_concurrent_frames >= 2`，根因是 T7 错峰派发与毫秒级 mock 服务的赛跑。当前状态是「一个已知会红的用例混在 T3 的验收信号里」，无论最终判定如何都应在 T3 收口前处置：(a) 让 t4 的 mock 服务时长足够长（与 staggered_dispatch 用例同法），使帧必然重叠；或 (b) 显式把 3 帧的派发间隔压到 0（Options 注入）；或 (c) 至少登记进 parallel_inference_engine.md 的已知边界（T2 检查点 :74 已指出「后者尚未在任何手册落纸」）。注意 (a)/(b) 是改测试断言/测试装置，属实现轮动作，不得由质量轮代做。
- 【待跟踪】实现者自报的「首跑 14/15」我已复现并定位到 t4，但「该 flaky 早于 T3 存在」这一关键归因只有 T2 检查点的自述旁证（称用 git stash 回基线后同样失败）；本轮明令禁止 git stash/checkout，故基线对照**无法独立复现**，需由有权限的轮次补一次真正的基线对照（例如在独立 worktree/副本上以 HEAD 构建同用例跑 N 次），才能把归因从「无法排除」收成「无关」。
- 【未验证项，本轮范围外】① @640 real 档位级回归（实现者亦未做）；② demo 两臂丢帧率对比（质量门第 3 条「V2 丢帧率不高于改动前」需真机 + 空闲机，本轮按纪律不采性能数字，未做）；③ test_intraop_scheduler 我只构建未运行（9/9 未复核，且该套件本身有 known flaky three_ops_bit_exact_through_decision_path）；④ run_yolov8 只构建未实跑（需相机）。

## 遗留风险
- 【高】t4 的 flaky 未闭环：13.6%~20% 的失败率会随机把后续任何一轮的验收信号打红，且失败用例经过 T3 的两处改动路径 ⇒ 无法把 T3 的「全绿」当作已证。建议修复轮先处置它，再重跑 T3 验收。
- 【中】源节点引用写法的正确性完全押在三条结构性前提上（std::map 节点式 / 帧首独占且本键下次写入晚于使用点 / 帧内无 erase/clear），既无编译期告警也无运行期断言（我 grep 确认全文件零 assert）。缓解是代码注释 + 手册 §2.2.2 的回退清单；但「回退条件」只在手册、代码内只有前提没有回退指令，未来改错的人未必读手册。建议修复轮把三条回退条件也压进代码注释（一句话即可）。
- 【中】file:line 漂移已连续多轮返工，本轮又新增 13 条不符（含同文档内自相矛盾的三组）。若继续以「§5/§9 表」为脚本覆盖边界，正文与代码注释会持续漏检。建议把核对脚本的覆盖口径写进手册的管理约定里（而不只是写「已脚本核出」）。
- 【中】手册与代码注释互相矛盾（代码 :484 说 static empty 在 tensor_router.h:11-16，手册 §2.2.2 说 tensor_router.cpp:11；代码 :473 说 :919-923，手册说 :947-951 且手册是对的）。读者若先读代码会得到错信息。
- 【低】T10 的「证明没白做 letterbox」表述夸大：predict_calls 断言不能区分「提交侧 letterbox + 丢帧」与「执行侧 letterbox + 丢帧」。结论仍然正确，但是靠代码结构（:141-143 return 1 早于 :153 assign）而非该测试。
- 【低】demo 侧删除 lb_warned_ 后，letterbox 失败告警从「提交侧一次性 LOG_WARN（含原因）」弱化为「推理失败日志的既有去重路径」，且原因文字由执行侧拼接。不静默，但形态确实变了——实现者已声明，我复核属实，非阻断。
- 【低】submit_frame 内 :153 raw_bgr.assign 的 bad_alloc 会向调用方抛出（未捕获），与 V1 submit_frame :330 同型，非回归，但值得在手册契约里点明「不承诺 noexcept」。
- 【低·环境】本轮测试全在非空闲机上跑（另有构建/测试进程并行），所有读数只作功能判定、不作性能判定；t4 的失败率可能被负载放大，真实稳态失败率需在空闲机上重测。

## 下一步建议
交父会话派**修复轮**（T3 质量轮判未通过），修复清单按优先级：
1) 【阻断】处置 t4_async_parallel_keeps_v2_concurrent 的 flaky：优先改测试装置使帧必然重叠（mock 服务时长与其错峰断言基线对齐，或对 3 帧注入零派发间隔），**不得**放宽 :586/:589 的 `>= 2` 阈值、**不得**删用例；同时在 parallel_inference_engine.md 的已知边界里落一条纸（T2 检查点 :74 已指出尚未落纸）。改完必须连跑 ≥20 次 t4 全绿，并把逐次结果写进检查点。
2) 【阻断】file:line 全量重解析：覆盖两份手册的**正文 + 表格 + 代码内注释**，并加「同文档同符号唯一行号」的机器交叉检查；至少修掉本轮列出的 13 条 + 代码注释 3 条。
3) 【应做】把 §2.2.2 的三条回退条件同步进 parallel_inference_engine.cpp 的 T3 注释块（一句话「出现以下任一 ⇒ :488 必须改回值拷贝：①换 unordered_map/flat_map ②帧内引入 erase_cpu/clear ③出现第二个写同键节点」）。
4) 【应做】更正 T10 的表述（predict_calls 证明的是「没进 predict」，不是「没白做 letterbox」）；手册 §9.5 与检查点同改。
5) 【可选·需权限轮次】真正的基线对照：在独立 worktree/副本上以 HEAD 构建 test_parallel_inference，t4 连跑 N 次，把该 flaky 的归因从「无法排除」收成「无关」或「T3 相关」。
6) 修完后交**再一轮质量轮**（不必等性能）。性能类验收（@640 real 位级、demo 两臂丢帧率、免拷贝收益）仍按纪律留到空闲机的最终验收轮，本轮未采任何计时。

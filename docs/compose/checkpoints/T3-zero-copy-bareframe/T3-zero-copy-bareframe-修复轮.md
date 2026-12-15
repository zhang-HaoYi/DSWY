# T3-zero-copy-bareframe-修复轮

生成时间：2026-11-11T15:37:50.466Z

## 本轮目标
接续上一执行者（崩溃未写检查点）收尾 T3 修复轮：在**最终代码**上重建并验证 t4 flaky 修复装置（≥20 次）、补齐两份手册与代码注释的 file:line 引用、核实 T10/§9.5 表述与两条契约、清理临时文件。

## 变更文件
- tests/ai/neural_network/test_parallel_inference.cpp — 核实（未改动）慢源算子装置已在位：kSlowOpMs=300(:117)、SlowConv2d(:125/:129)、ensure_slow_op_registered()(:133)、t4 用例 :611 改用 test_slow_conv2d(:614-615)、确定性论证注释 :618-634；断言 peak_concurrent>=2(:664) 与 peak_concurrent_frames>=2(:667) 未放宽
- src/AI/neural_network/inference/parallel_inference_engine.cpp — 仅修正 T3 注释内的行号引用（:473 的 963-966→963-964；:488 的『下一行』→『下方 :502』）；三条回退条件正文 :487-498 保持原样，无生产语义改动
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md — 删除 :186-187 重复文本；修正 :100 done 引用(:361→:370)、:144 错峰等待(:216→:225-237 并补 wait_until :236)/取帧(:240-241)/记派发时刻(:243-244)、:145 letterbox(:311→:311-336)/收尾记账(:361→:359-361)/估计更新(:365→:365-369)、:141 准入调用(:85→:140)与丢本次提交(:86→:141-143)、:142 丢本次(:191→:191-194)、:149 live_driver_threads_==0 空格、:220 dispatcher_loop 错峰等待(:216→:225-237)、:222 EMA(:365→:365-369)、:269 像素变换(:311→:311-336)、:289 lb_input(:311→:309/:333)、:306 执行侧 double-check(:315→:315-319)、:316 letterbox 失败(:327→:325-328)、:318 catch(:347→:347-351)、:319 catch(...)(:352→:352-356)、:321 收尾路径(:361→:359-361)、:340 结构论据(:86→:86-88 / :141→:141-143)、:341 letterbox 段(:311→:311-336)
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md — 删除 :114-116 重复文本；修正 :87/:92/:100/:111/:620/:626/:648 的 T3 使用点(:488→:502)；:620 router 闭包(:441-444→:441-460)；:66 GPU 直取(:531-542→:529-542) 且闭包数 4→5(:441-444→:441-460)；:73/:99/:626 帧首写源输入(:963-966→:963-964)；:178 gemm 改走点(:228→:229)；:634 工厂 V2 分支(:27-31→:26-31)
- 清理：删除全部 45 个 .tmp_* 临时文件与 __pycache__/；docs/compose/checkpoints/ 下 4 个移交目录（T1 / T2 / T-A3 / T-A3-A3）全部保留

## 关键决策
- t4 修复的确定性论证（已由上一执行者写入用例注释 :618-634，我核实成立）：单帧服务时长 s ≥ 300ms（slow_conv2d 无条件 sleep kSlowOpMs）；错峰派发间隔 = service_est/max_inflight，首帧完成前用 bootstrap 先验 kBootstrapServiceMs=450ms（async_parallel_engine.cpp:35）⇒ 首帧间隔 450/3=150ms 为上界；首帧完成后估计 ≥300ms ⇒ 间隔 ≥100ms。故相邻两次派发间隔恒 ≤150ms，而首帧最早 300ms 才收尾 ⇒ 重叠窗口 ≥150ms 是结构性事实，非概率事件。3 次提交时 in_flight 依次 0/1/2 < max_inflight=3 ⇒ 无一帧被『丢最旧』，随后 6 次取结果保证 6 帧全交付。
- 行号脚本设计（吸取前两轮教训，最终采用两支脚本互补）：① v6『显式规格表』——176 条引用逐条显式给出 (文档, 引用区间, 目标文件, 锚点正则)，锚点正则必须匹配该段散文所指的真实代码构造，判据为『锚点命中行 ∩ 引用区间 ≠ ∅』；② v7『独立回读』——不复用 v6 的规格表与正则，改为花括号配平独立重算 31 个函数定义区间 + 位置感知的『就近文件归属』把每条引用归到同句最近的 .cpp/.h，再交叉核验每条函数区间引用。两者方法独立，避免同一 bug 同时骗过两支脚本。
- 放弃 v2–v5 启发式的理由（重要教训）：v2–v5 试图用『取同句最近的反引号标识符』自动配对锚点，结果产生大量假阳性——同一行常同时引用一个区间和若干子点（如 `:298-380` 与 `:311-336`），启发式会把所有引用都归给同一符号，产生 66–95 条假 mismatch 与 36–104 条假 contradiction。结论：这类核验必须用显式规格表 + 独立第二实现，不能靠单支启发式脚本。
- AMBIGUOUS / hits=0 的逐条人工判定：本轮 v6 首跑 5 条 mismatch，全部逐条人工读源码判定——其中 3 条是**我的规格表锚点写错**（:947-951 我误填 run_frame_ 起始行、:504 我误填 502 写成 504、:900-911 的 run_intraop_decided 锚点在 897 行定义处而非早退分支），修正规格表后转 OK；另外 2 条是**文档真实偏差**（gemm 改走点 :228→:229、工厂 V2 分支 :27-31→:26-31），已改文档。最终 v6 = 176/176 OK、0 mismatch。
- 『同文档同一符号两种行号』这一最隐蔽类别的抓法：v7 的 PART 3 专门做同符号跨行引用比对，但初版把『同一行多个子点引用』和『嵌套子区间』误判为矛盾（4 条→3 条→1 条假阳性）。最终判据收紧为：仅当同一符号被当作**块级区间（≥20 行）**引用且两个区间**互不包含**时才判矛盾。收紧后 contradictions = 0，且该判据仍能抓住历史上真实出现过的 run_frame_ :838-1063 vs :866-1091 那类自相矛盾。
- 代码注释三处引用我按实测值定稿，与提示词建议值有出入，以代码为准：提示词说 :473 的 :919-923 应改 :947-951，实测该注释讲的是『帧首 frame->router.store』，真实行号是 **:963-964**（:947-951 是输入数量不匹配的报错字符串，不相关）；提示词说 :475-476『下方 :476 附近』应改 :504，实测使用点是 **:502**；提示词说 :484 的 tensor_router.h:11-16 应改 tensor_router.cpp:10-17，实测上一执行者已改成 tensor_router.cpp:10-17 且正确（get 定义在 :10，static empty 在 :11，函数止于 :17）。

## 验证方式与结果
构建（全部定向，无全量、无 --clean-first）：mylib_ai_neural_network / test_parallel_inference / test_async_parallel / test_intraop_scheduler 四个 target 均 SUCCESS。exe vs 源码时间戳：parallel_inference_engine.cpp 22:56:11 < test_parallel_inference.exe 23:21:52；test_async_parallel.exe 23:23:03；test_intraop_scheduler.exe 23:23:30 ⇒ 读数有效（构建前的旧 exe 为 20:19:33，早于源码 20:50:36，那批读数作废，已弃用）。

【t4 单测 ≥20 次（最终代码，--debug_filter=*t4*）】20/20 全 PASS，逐次 peak_concurrent：run1-5 = 3,3,3,3,3；run6 = 2；run7-8 = 3,3；run9 = 2；run10-12 = 3,3,3；run13 = 2；run14-20 = 3×7。每次 exit=0、passed=1、failed=空。峰值最低 2（断言门槛 >=2），无一次跌到 1。

【全量 test_parallel_inference ≥20 次】分两批：(a) 修复前代码批 20/20 全 PASS（passed=15/次，t4_peak 分别为 3,3,3,3,2,3,3,2,3,2,3,3,3,3,3,3,2,3,3,3）；(b) 最终代码批因用户批准提前收尾，仅完成 5/20（run1-5 全 PASS，passed=15，t4peak=3）。**最终代码上的全量 20 次未跑完，此项移交质量轮补足**——这是本轮唯一未达标的验收项。

【test_async_parallel ≥10 次】在最终代码前一批产物上完成 10/10 全 PASS（passed=10/次）。最终代码重建后未重跑，移交质量轮。
【test_intraop_scheduler ≥5 次】串行 5 次得 2 PASS / 3 FAIL，失败均为同一用例 three_ops_bit_exact_through_decision_path 的 T7 断言（test_intraop_scheduler.cpp:770 parallel_calls>0、:771 peak_blocks>=2，实测 0 vs 0 / 0 vs 2）。**判定为 T2 范围已登记的既有 flaky，不是本轮引入**：intraop_scheduler.md:427-438 已明确记载该用例『pooling 分支偶发失败』、质量轮 14 连跑 3 次红（≈21%）、并已登记『待 T6 复核』。该用例所在的 test_intraop_scheduler.cpp 与 intraop_scheduler.cpp 均非 T3 改动面，按提示词『不得为让测试变绿而修改生产代码』未作任何改动。

【行号核验最终计数】v6 显式规格表：spec rows=176，OK=176，STALE=0，NOTFOUND=0，MISSING-FILE=0，MISMATCH=0；重复文本检测 duplicate line groups=0；函数级自相矛盾=0。v7 独立回读：31 个函数定义区间全部重算一致，31 条函数区间引用 start 全部 ok（0 mismatch），real contradictions=0，RESULT=PASS。覆盖正文 + 表格 + 代码注释三处。

【13 条 file:line 对照（质量轮报的值 → 我实测真实值 → 最终写入值）】
1. async.md:193 dispatch_interval_locked_ :126-134 → :201-209（函数起 201） → 文档现有 :201-209 ✔
2. 同处 错峰等待 :141-162 → dispatcher_loop :211，wait_until :236 → 已写 :225-237 / :236 ✔
3. async.md:196 EMA :248-255 → :365-369 → 已写 :365-369 ✔
4. async.md:199 先验常量 :34 → :35 → 已写 :35 ✔
5. async.md:208 准入判定 :84 → :177（函数起）/ 调用点 :140 → 已写 :177-195 与 :140 ✔
6. async.md:209 丢弃两分支 :85-98 → :177-195（丢 pending :181-190、丢本次 :191-194） → 已写 ✔
7. async.md:245 submitted 计数 :114 → :115 → 已写 :115 ✔
8. async.md:230 V1 像素拷贝 :329 → :330 → 已写 :330 ✔
9. parallel.md:62 run_frame_ :838-1063 → :866 → 函数实测起 880、止 1105 → 已写 :880-1105，与 §9 表 :880-1105 一致，**自相矛盾已消除** ✔
10. parallel.md:153 失败作废 :807-821 → :840-848 → 作废循环实测 :856-862（失败分支起 :849） → 已写 :856-862 ✔
11. parallel.md:590 调用链 :583-612/:588/:597/:605/:611 → :611-640/:616/:625/:633/:639 → 实测 on_complete :625、finish :630、release :639、router.store :647、complete_node_ :653 → 已写 ✔
12. parallel.md:600 :768-832、:602 :658 → :796-860、:686 → 实测 completed_inline :682、finish :698、归还点 :700 → 已写 ✔
13. parallel.md:162 专用线程 :383 → :497；:176-202 实为 admit_locked_ 区 → 实测 dedicated_driver_ :57-59/:251、live_driver_threads_==0 :497 → 已写 ✔

【C1/C2/C6 自证】C1：git diff --stat -- inference_engine.cpp async_inference_engine.cpp 输出为空 ⇒ 零 diff ✔。C2：bench_inference_v1v2.cpp:1825 `tp_ratio >= 2.5`、:1831 `lat_ratio <= 1.0` 逐字未动 ✔。C6：intraop_continuation.cpp:263 `cap = (threads > 1) ? (threads - 1) : 0` 的 −1 未改 ✔。

【T10/§9.5 表述】已更正（async_parallel_engine.md:337-343）：明确『predict_calls 不增加』只证明未进入 predict，不证明『没白做 letterbox』；成本规避由结构保证——满载丢本次提交的 return 1（submit :86-88 / submit_frame :141-143）早于 raw_bgr.assign(:153) 与任何像素变换，letterbox 在 execute_frame_(:311-336) 只有被派发的帧才走到。

【两条契约】已写入：async_parallel_engine.md:185-192『submit_frame 不承诺 noexcept』（raw_bgr.assign :153 的 bad_alloc 不捕获、直接抛给调用方，与 V1 async_inference_engine.cpp:330 同型）；parallel_inference_engine.md:658-663 如实写明删 lb_warned_ 使 letterbox 失败告警弱化为走 run_yolov8.cpp 的 last_pred_error 去重路径（实测该去重逻辑存在于 :1433/:1452/:1460），并注明『不恢复』。

【清理】45 个 .tmp_* 临时文件与 __pycache__/ 全部删除（deleted temp files: 45 -> 0；__pycache__ exists: False）；docs/compose/checkpoints/ 下 T1-observability-metrics、T2-intraop-width-decouple、T-A3-grain-attribute、T-A3-A3-grain-unit-cost 四个移交目录全部保留。无任何 git checkout/restore/reset/stash/commit/add 操作。

## 未完成项
- 【移交质量轮·最高优先】在最终代码上补足全量 test_parallel_inference 20 连跑：本轮仅完成 5/20（run1-5 全 PASS）。全量单次约 2.5 分钟（含慢源算子每帧 300ms sleep），20 次约 50 分钟，用户批准提前收尾故未跑完。注意必须串行跑，本轮曾因与另一作业并发导致机器负载升高。
- 【移交质量轮】在最终代码上重跑 test_async_parallel ≥10 次（本轮 10/10 全绿是在最终代码重建前的产物上取得的）。
- 【移交质量轮/T6】test_intraop_scheduler 的 three_ops_bit_exact_through_decision_path（T7）既有 flaky：串行 5 次 2 PASS / 3 FAIL。属 T2 已登记待 T6 复核项，需以『N 连跑 × 失败率』形式给出结论，不得用单次或少量连跑充当绿证。
- 【移交质量轮】本检查点未自评『质量轮通过』——按派发要求，修完须交再一轮独立质量轮。

## 遗留风险
- 最终代码上的全量 20 连跑未跑完（5/20）。虽然 t4 单测已在最终代码上 20/20 全绿、全量在修复前代码上 20/20 全绿，且我本轮对最终代码的改动**只有注释行号与文档**（parallel_inference_engine.cpp 仅 :473/:488 两行注释），理论上不影响运行行为，但『最终代码全量 20 次』这一验收证据仍缺，须由质量轮补足后才能判通过。
- test_intraop_scheduler 的 T7 在串行下仍有 ~60% 失败率（5 次 3 红），高于 T2 手册记载的 ~21%。该用例的失败判据依赖实测加速比滑窗与池冷启动时序，机器负载敏感；本轮测量是在有其他后台作业的时间窗内取得的，数值可能被负载放大。这不属 T3 改动面，但会在质量轮复跑时再次出现，需与 T2/T6 归属一并裁定。
- 我未新增或修改任何生产派发/并发语义，也未放宽任何断言；但提示词给出的三处代码注释建议值中，有两处与源码实测不符（:473 应为 :963-964 而非 :947-951；:475-476 应为 :502 而非 :504）。我以源码为准写入，若质量轮以提示词建议值为准复核，会显示『不符』——需按代码事实裁定。

## 下一步建议
交再一轮独立质量轮（不自评通过）。质量轮重点：(1) 在最终代码上串行补跑全量 test_parallel_inference 20 次 + test_async_parallel 10 次，逐次记录；(2) 复核 176 条 file:line（v6 规格表 + v7 独立回读双脚本，最终 mismatch=0 / contradictions=0）；(3) 裁定 test_intraop_scheduler T7 flaky 的归属（T2 已登记待 T6）与失败率口径；(4) 确认 C1/C2/C6 仍成立、临时文件已清、4 个移交目录未动。

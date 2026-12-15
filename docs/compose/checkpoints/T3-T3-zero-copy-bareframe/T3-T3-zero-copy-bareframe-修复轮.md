# T3-T3-zero-copy-bareframe-修复轮

生成时间：2026-11-12T11:44:13.430Z

## 本轮目标
闭环 T3 修复审查轮指出的问题：P1 test_async_parallel 间歇性挂死（FAIL 主项，先看门狗定位再针对性修复）、P2 该 exe 丢弃 init() 返回值致 --debug_filter 静默失效、P3 手册 parallel_inference_engine.md 两处行号订正；不放宽断言、不删用例、不加 sleep 掩盖、不动已 PASS 项。

## 变更文件
- src/AI/neural_network/inference/async_parallel_engine.cpp:472 —— 根因修复：stop() 里 stop_.store 由「锁外写入」改为在 mutex_ 内发布（一行花括号作用域，1 行→1 行，全文件仍 504 行 ⇒ 所有 file:line 引用不受影响）。根因：dispatcher_loop 的谓词等待 :228-231 在持 mutex_ 下读 stop_，而原 stop() 在锁外 store+notify_all，「谓词判假→进入等待队列」窗口内的 notify 永久丢失 ⇒ dispatcher_.join()(:475) 无界挂死。锁内发布后写入与谓词检查同锁，窗口闭合；正常路径语义不变（stop_ 仍是第一个动作，仅多一次短暂加锁，mutex_ 各持有方均在有限时间内释放，cv 等待期间释放锁，无新等待环）。
- tests/ai/neural_network/test_async_parallel.cpp（P1 看门狗三件套）：① main 关闭 stdout 缓冲（setvbuf(_IONBF)+std::unitbuf）⇒ 最后一行输出即精确冻结点（审查轮两次挂死的冻结点正是被块缓冲污染）；② 90s 全量看门狗（仓内 test_intraop_scheduler / test_intra_op_parallel / test_parallel_inference 同款：超时打印+std::_Exit(2)），把静默挂死转成「打印卡在哪 + 判失败」；③ 主线程相位标记（case:set_up / ensure_pool / wait_entered / take_n / open_gate / 每个引擎作用域收尾的 stop:*），被标记者全部自带 ≤5s 内部超时，90s 后相位仍停在某标记 ⇒ 已越过它、挂在未标记区段。
- tests/ai/neural_network/test_async_parallel.cpp（P2 可观测性）：main 改为 auto config = debug::test::init(&argc, argv) 并透传 run_all_tests(config)（仓内 test_parallel_inference / test_file / test_argparse 同款惯例）；另加过滤器自检——filter_matches_any 命中 0 条时 stderr 打印 [ERROR] 并返回 2（run_all_tests 对 0 条返回 0，打错的过滤器会静默全绿）。
- tests/ai/neural_network/test_async_parallel.cpp（诊断打印）：take_n 超时/返回打印 [DIAG]、T6 取结果前后打印 [DIAG]，配合关缓冲用于把挂死点钉死到语句级。
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md :623 —— T8 驱动线程两态 由 :1023 改为 :1036-1048（改前先读代码核实：:1036 是「── T8 / S1-b：驱动线程上的两态」注释，:1045-1048 是两态代码；:1023 是池任务里的 complete_node_）。
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md :630 —— gemm 中位引用 :228 改为 :229（读代码核实 :229 是 if (t_intraop_subtasks > 1) 判据行，:228 是其上方注释行；与 §4.1 的 :229 写法一致）。
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md —— §5 实现位置表「停止」行补注 stop_ 锁内发布与 :471-501/:472/:473-474/:475/:481-487/:489/:497 分解，并在表下新增 blockquote 记录根因（谓词等待 :228-231 持锁读 stop_、锁外 notify 丢唤醒 ⇒ join 无界挂死、实测 14% 挂死率）与「正常路径语义不变」论证；行号均由读源码/脚本核对，非手写估值。

## 关键决策
（无）

## 验证方式与结果
根因定位证据（先看门狗后修）：修复前基线同机 25 连跑 = 23 绿 + 2 挂死（RUN#9 卡点相位 stop:T10.block3.engine_dtor；RUN#24 卡点相位 take_n.done —— 当时 T6 的 stop 相位标记因并行编辑失败未落盘，故相位停在上一个标记，两次均落在引擎析构 stop()）。RUN#9 的对象是 T10 block③ 的非法画布引擎（accepted==0 ⇒ executing_==0、live_driver_threads_==0），stop() 三处等待中只有 dispatcher_.join()(:475) 可达且无界，与「CPU≈0 全程阻塞」吻合；stdout 无缓冲后冻结点与相位互相印证。/ 修后验收：新鲜 exe（EXE 2026-11-12 19:17:45.138 > 测试源 19:11:58.980、引擎源 19:15:37.951；跑前 CPU 负载 7%、32 逻辑核、RAM 4.4/15.2GB）25 连跑逐次 exit=0、耗时 1.55~1.98s，FAIL=0/25（逐次记录见后台任务输出与 %TEMP%\ap_fix\run1..25.out）；对照基线 %TEMP%\ap_base（FAIL=2/25，两次均 90.1s 看门狗 exit=2）。/ P2 验证：--debug_filter=async_parallel_fixture.submit_frame_letterbox_runs_on_execution_side ⇒「1 test ran / PASSED 1」exit=0；--debug_filter=no_such_case_xyz ⇒ stderr「[ERROR] …未匹配任何用例（已注册 10 条）」exit=2。/ 用例规模：[==========] 10 tests ran、[PASSED] 10，无断言放宽、无用例删除。/ C1 红线：git diff --name-only -- inference_engine.cpp async_inference_engine.cpp 为空（零 diff）；本轮未触碰 conv2d_operator（工作区其 diff 属 T8 既有产出）。/ 手册行号：:623→:1036-1048、:630→:229 均先读源码核对；async_parallel_engine.md 的 :471-501/:472/:475/:489/:497/:228-231 由读源码确认，且源文件行数中性（504 行不变）故引用不漂移。/ 附带回归：定向构建并单跑 test_parallel_inference（共享生产代码改动确认）。

## 未完成项
- 未做线程栈级取证（仓内无 windbg/cdb）：RUN#24 的精确卡点是由「相位 + record_failure 立即打印 stderr 为空 ⇒ 断言未失败 ⇒ 卡在 try_take_result()/stats() 或其后的 stop()」推定，与 RUN#9 同判为 stop()，但不如栈转储直接。
- 25 连跑 0 挂死不等于概率归零：按 0/25 的 95% 置信上界仍约 11%，建议质量轮独立再连跑复核（本轮基线 2/25=8%/轮）。
- parallel_inference_engine.md 只订正了审查轮点名的 :623/:630 两处，未系统复核该表其它行号（属 T8 手册收口清单）。
- 测试内保留了 [DIAG] 诊断打印（P1 可观测性产物，每用例 1~3 行），若质量轮认为是噪声可移除，不影响断言。

## 遗留风险
- 修复只闭合 stop_ 的发布窗口：若日后有人在锁外新增对 stop_ 的写入（或新增读 stop_ 的谓词而不在锁下），同类丢唤醒会重现——async_parallel_engine.md 已注明谓词在持锁下读 stop_。
- 看门狗 90s 对正常 1.5~2s 是 30 倍余量，机器极度过载时理论上可能误杀（当前负载 7%，风险低）；外部单次运行超时设为 120s，看门狗先触发以保证诊断输出。
- 基线挂死率 8%/轮（2/25），修后 0/25；统计上仍留有约 11% 的 95% 置信上界，单轮 25 次不足以数学上排除残余概率，需质量轮独立复跑。
- RUN#24 未取得栈级证据（无调试器），根因归属 stop() 是强推定而非直接观测。

## 下一步建议
质量轮复核本检查点：① 核对 25 连跑逐次记录与 exe/源码时间戳；② 审 stop() 锁内发布的根因论证与「正常路径语义不变」是否成立（必要时独立连跑 ≥20 次）；③ 核 P2 过滤器自检两种情形；④ 核手册两处行号与 async_parallel_engine.md 新增段落的 file:line；⑤ 确认 C1 零 diff 与「未放宽断言/未删用例/未加 sleep」。

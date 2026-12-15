# T3-T3-zero-copy-bareframe-修复审查轮

生成时间：2026-11-12T12:11:42.917Z

## 本轮目标
独立复核 T3 死锁修复（第 2 轮修复审查）：①修法本体（stop() 锁内发布是否真实闭合丢唤醒窗口、改动面、不放宽断言、看门狗不掩盖失败、C1 红线）；②独立 ≥20 连跑 test_async_parallel + 全量 test_parallel_inference≥1 次；③P2 debug_filter 两向验证；④P3 两处行号 + async 手册 §5 及其余 file:line 脚本抽核；⑤C2/C6 抽核。只读审查 + 构建跑测试，不改任何源码/文档。

## 变更文件
- t3_fix_review2_logs/（新建，工作区根）：run_tap_loop.ps1 20 连跑脚本、run_tpi_once.ps1 全量单跑脚本、verify_refs.ps1 显式规格表核对脚本、tap_summary.log、tap_r1..20.out/err.log、tpi_r1..r3.out/err.log、p2a/p2b 日志——全部为测试运行输出与审查脚本
- t3_fix_review2_smoke.out / t3_fix_review2_smoke.err（工作区根，冒烟运行输出）
- 零源码/文档改动；无 git checkout/restore/reset/stash/commit/add；无 ACL/完整性/构建目录变更；exe 时间戳新于全部源码故未重建

## 关键决策
（无）

## 验证方式与结果
【任务1 修法本体 PASS】①锁内发布在位且窗口闭合（自行推导）：async_parallel_engine.cpp:472 `{ std::lock_guard lock(mutex_); stop_.store(true, release); }` 后 :473-474 notify、:475 join；dispatcher_loop 谓词 :228-231 与 :226/:238 的 stop_ 读取全部在持 mutex_ 下、wait(lock,pred) 在持锁下评估谓词后原子「解锁+入队」⇒ stop() 若先抢到锁则 store 发生在 waiter 入队前（醒来必见 true），若 dispatcher 持锁评估则 stop() 阻塞至其入队后才 store+notify ⇒「判假→入队」窗口内不可能再发生 store+notify，丢唤醒闭合；join 在锁外（lock_guard 作用域止于 :472）⇒ 无「持锁 join」新死锁面；锁面清单：mutex_ 各临界区均短、cv 等待均释放 mutex_，mutex_ 与 thread_reg_m_ 无嵌套对 ⇒ 无新等待环；顺带 result_cv_ 谓词(:443-445)读 stop_ 也随锁内发布闭合。②改动面：git diff vs HEAD 共 19 改 +14 未跟踪（33 项，属 T1/T2/T8/A3/T3 混合，未回滚）；按 mtime 隔离修复轮窗口（今日 15:30-19:45）恰为 4 个预期文件：test_async_parallel.cpp(19:11)、async_parallel_engine.cpp(19:15)、parallel_inference_engine.md(19:20)、async_parallel_engine.md(19:38)，其余 15 个改动文件 mtime 均为 10-27~11-11（逐个归属：t9-handoff=旧计划、intraop_scheduler.*=T2/T8、run_yolov8= T1、async_parallel_engine.h/parallel_inference_engine.cpp/test_parallel_inference.cpp=T3 实现轮、conv2d_operator.* / *CMakeLists* / dispatcher_slot_scope.h / intraop_continuation.* =T8、bench/test_intraop_scheduler=T2、parallel_inference_engine.h=T2/T8、async md/parallel md 双属修复轮与历史轮）；另 t3_fix_review_logs=第1轮审查产物、t3_fix_review2_logs=本轮产物。③不放宽断言：test_async_parallel.cpp diff 中删除含 DEBUG_EXPECT 的行=0、新增 36 条全为 T10/形状观测（实现轮）、DEBUG_TEST_F=10（修复轮未增删用例），实跑每跑 `10 tests ran`。④看门狗：90s 超时走 std::_Exit(2)（非 0 ⇒ 计失败），20 连跑 watchdog=0、最长单跑 2.58s 远低于 90s ⇒ 不误触发、不掩盖失败。⑤C1：git diff --name-only -- inference_engine.cpp async_inference_engine.cpp 为空；conv2d_operator.cpp mtime 2026-11-10（T8 期）修复轮未碰。⑥async cpp diff vs HEAD 全量复读：仅 T3 实现轮内容（letterbox.h include、admit_locked_ 抽取、submit_frame、execute_frame_ letterbox）+ stop() 单行修复（-裸 store / +锁内 store），dispatcher_loop 零改动，与自述一致。【任务2 独立连跑 PASS】exe 新鲜（test_async_parallel.exe 19:17:45 > 源 19:15:37/19:11:58，脚本 stale=False）；独立 20 连跑全绿：run1-20 全 exit=0、ran=10、passed=10、failed=0、watchdog=0，耗时 1.45~2.58s（tap_summary.log），0 挂死 0 红（20 次单独看 95%CI 上界≈14%，与修复轮 25/25 合计 45 连绿）；另冒烟 1 次（2.67s 10/10）与 P2 命中跑 1 次亦绿。test_parallel_inference 全量独立 3 次（理由：修复轮只自跑 1 次，本轮改动只在 async 路径但其链接同一 lib，故跑 3 次强化）：r1 67.1s、r2 54.4s、r3 51.1s 全 exit=0、ran=15、passed=15、failed=0、t9_v1_v2_outputs_memcmp_identical 全 OK，每跑前核 exe 19:40:11 ≥ 全部源码。【任务3 P2 PASS】--debug_filter 命中：`async_parallel_fixture.pool_is_reused_never_initialized` → `1 test ran / PASSED 1`、exit=0；不存在名 `this_filter_matches_nothing_xyz` → stderr [ERROR] 未匹配任何用例（已注册 10 条）、exit=2；main 写法 `auto config = debug::test::init(&argc, argv)` → `run_all_tests(config)` 与 test_parallel_inference.cpp 的 `auto cfg=init(...); run_all_tests(cfg)` 同款惯例一致。【任务4 P3+手册 PASS】脚本 verify_refs.ps1（显式规格表，非启发式）：async 手册 file:line 59 行规格全 OK、MISMATCH=0（覆盖 §5 全表 :38-67/:52/:66/:77-110/:85/:86-88/:91-100/:100-101/:92/:79/:112-170/:115/:127/:130/:137/:140/:141-143/:146/:153/:161-162/:177-195/:181-190/:191-194/:201-209/:35/:211-292/:225-237/:228-231/:236/:240-241/:243-244/:246/:251/:282/:288/:298-380/:309/:311-336/:315-319/:323/:325-328/:333/:339/:347-351/:352-356/:359-361/:365-369/:386-419/:390/:408/:426-432/:435-438/:441-447/:453-469/:471-501/:472/:475/:497/:228-231 谓词体 + §4/§7/§8/§9 抽核行）；cpp 实测 504 行（未漂移）；P3 独立核对全过：parallel.md:623 现引 :1036-1048 且 cpp:1036=「T8/S1-b：驱动线程上的两态」、:1048=&async_started);；cpp:1023 确为池任务 complete_node_(frame,idx)（旧值所指）；parallel.md:630 现引 :229 且无 :228 残留，gemm.cpp:229=`if (t_intraop_subtasks > 1) {`、:228 为注释行、:186/:327 亦符。【任务5 C2/C6 PASS】bench:1825 `const bool tp_ok = tp_ratio >= 2.5;` 与 :1831 `lat_ratio <= 1.0;` 与 HEAD 逐字节相同（HEAD L1696/L1702 同串；全部 diff hunk 止于 worktree L1493，未触及两行）；intraop_continuation.cpp:263 `const int cap = (threads > 1) ? (threads - 1) : 0;` 原样（mtime 非修复轮窗口）。【负载】跑前基线 4.5%/7.1%/6.0%/2.8%/8.2%/8.4%（Get-Counter），连跑后读数 45.9%（连跑结束瞬时值，期间无编译任务，疑后台 msedge/MoBaiTool 等瞬时活动）、TPI 各跑 after 10.4/14.3/12.9%；机器非空闲（msedgewebview2/MoBaiTool/HwMonitor 常驻），本轮未采性能结论，仅功能/死锁判定。

## 未完成项
- 20 连跑单独的统计上界仍≈14%（0/20），死锁「概率归零」的强证明需更大样本或代码论证采信——本轮以窗口闭合推导 + 修复轮 25/25 合计 45 连绿采信
- three_ops(T7) flaky 与负载对照仍留 T6（不在本轮范围）
- 修复轮自身检查点文件未见今日更新（T3-zero-copy-bareframe-修复轮.md 为 11-11 旧轮），其自述仅由父会话转述，本轮全部独立复核

## 遗留风险
- 挂死原为间歇性（≈14%），本轮 0/20 不能单独证明为 0——但根因窗口（stop_ 锁外 store vs 持锁谓词）经代码推导确已闭合
- 机器非空闲：连跑后 45.9% 的负载读数受背景进程污染（已标注），若复跑遇负载高峰时序敏感断言可能受影响
- 工作区 33 项未提交改动跨 T1/T2/T8/A3/T3 多任务，git diff 无法按轮隔离——本轮用 mtime 窗口隔离，若 mtime 被人为触碰会误判（本轮未发现异常）
- build\ 目录本轮未写入（无需重建、日志全落 t3_fix_review2_logs/），未触碰 ACL/完整性

## 下一步建议
T3 修复审查轮第 2 轮裁定通过，可交父会话收口 T3（或随 T6 全量验收一并复核）；建议 T6 时对 test_async_parallel 再做一次大样本 soak 以收紧挂死率上界

# T4-T4-try-take-latest-质量轮

生成时间：2026-11-12T14:24:38.141Z

## 本轮目标
独立复核 T4 实现轮自述：保序路径零变化、3 新单测有效性（独立连跑≥5）、demo V2 接入与 V1 行零改动、手册 file:line 抽核≥30条、C1-C4 硬约束与改动面、「值不值」评估复核

## 变更文件
- 只读审查，未改任何源码/文档
- t4_qa_logs/（工作区根，新建）：run1..run5.log（test_async_parallel 5 连跑）、test_parallel_inference_full.log（全量 15/15）
- build/ 定向产物：test_async_parallel.exe(21:46:17)、test_parallel_inference.exe、run_yolov8.exe(22:16)——均按纪律只定向 target 构建，无全量、无 --clean-first

## 关键决策
（无）

## 验证方式与结果
门1 PASS：diff 中 skipped_seq_ 唯一写点=cpp:485(try_take_latest)、唯一读点=cpp:397；不调用新出口时该集合恒空 ⇒ release_locked_ 新增 `||` 子句恒为0，与改动前逐位等价；try_take_result/wait_take_result/take_locked_ 函数体与签名零修改；Stats 仅增 taken_latest(h:103)；T4 文件内删除含 EXPECT/ASSERT 行=0（全仓4条删除全在 test_intraop_scheduler.cpp，T8 期，非本轮窗口）；既有10用例(HEAD9+T3的1)全在场。门2 PASS：新 exe 21:46:17>源码，独立5连跑全 exit=0、13/13、6.04~7.18s，DIAG 压帧窗口590.7~597.0ms、保序交seq2 606.2~613.6ms vs 取最新13.7~16.6ms、停滞期准入0vs3(5/5)、T13 delivered=5/taken_latest=2；test_parallel_inference 全量1次 15/15 PASSED exit=0 82.7s；三用例装置审查：闸门对齐起跑+延时定序=压帧三结构条件等价，阈值余量大(450/300/150 vs 实测590)，1ms poll 无固定 sleep，残余 flaky 面=T12/T13 依赖400/600ms头帧预算（本轮负载8~10%下绿，实现轮17~28%下绿）。门3 PASS：V2分支(run_yolov8:682-718)两出口混合+按seq最大选帧+每帧各note_take_一次；逐hunk确认T4的4处功能改动全在V2块内，V1分支:719-724与V1打印行:935在diff中仅作上下文（vs HEAD的V1行差异系T1口径修正，行内自标[T1]）；T1三行口径与Little两行独立LOG_INFO未被触碰；run_yolov8 定向构建成功未实跑。门4 FAIL（唯一FAIL）：抽核约120条，§5表/§10/§8/§9/h与多数跨文件锚点正确，但 md:114 admit_locked_:177-195 应为181-199（T4自身+4行漂移漏回填，证伪“86锚点脚本回核”）、run_yolov8:784 指向T4文件的281-284应为402-405、run_yolov8:992 parallel_inference_engine.h:78-100 应为:109-136（≥20行互不包含，按给定规则构成同符号矛盾）、:996/:1106 intraop_scheduler.h:272-278应为:312-314、:988 cpp:863-868应为:891、:1094 cpp:429应为:437、h:102 delivered注释未随两出口语义更新、md:461 引用不存在的 run6.log。门5 PASS：C1 两V1文件diff为空且Conv2dOperator::forward未碰；C2 bench:1825/:1831逐字原样；C3 无pool.init调用/find_package/vcpkg，T4仅新增标准库头<iterator>，无新线程池/新线程，CMakeLists两处属T8；改动面=20:40后mtime恰5个文件+日志，无越界。门6 PASS：独立复跑读数与自述一致；报告明确标注demo量级为推导非实测；0.000×口径修正（停滞期少丢帧≠算力收益）表述准确；独立判断同意“保留不回退”。

## 未完成项
- 门4 的9条文档锚点缺陷待修复轮处理（全部文档/注释级，零功能影响）
- demo 实跑取证仍缺口：接受代码级取证（构建+单测+结构论证）为 T4 验收依据，demo 实跑数值交 T6 或人工执行
- md 与 eval 自述“7次全绿”但 t4_impl_logs 仅 run1..5+run_final 共6个日志，次数口径需修正

## 遗留风险
- T12/T13 存在负载敏感窗口（400/600ms 头帧预算内须完成断言），本轮机器8~10%负载下5连跑全绿，高负载下理论可flaky
- demo 量级（百ms~秒级）仍为推导值，未经实跑；对外引用须保持“合成装置/推导”标注
- run_yolov8 中5处跨文件陈旧锚点多为 T1/A3/T2/T8 期既有漂移（非T4造成），已列入修复清单以免下轮再被当作T4缺陷
- 工作区33项未提交改动跨多任务，本轮用mtime(20:40后)隔离T4窗口，若mtime被人为触碰会误判

## 下一步建议
修复轮处理门4缺陷清单：P1 md:114 :177-195→:181-199；P1 run_yolov8:784 :281-284→:402-405；P2 run_yolov8:992→parallel_inference_engine.h:109-136；P2 :996/:1106→intraop_scheduler.h:312-314；P2 :988→intraop_scheduler.cpp:891；P2 :1094→:437；P3 :1037/:993 区间起点、async_parallel_engine.h:102 delivered注释、md:461 日志名。修完按脚本逐条回核后出修复审查轮；其余5门已PASS无需重验（仅需抽查修复行）

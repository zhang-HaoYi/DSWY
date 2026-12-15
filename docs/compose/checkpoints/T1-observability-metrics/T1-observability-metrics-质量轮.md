# T1-observability-metrics-质量轮

生成时间：2026-11-08T04:06:44.921Z

## 本轮目标
只读复核 T1 二次修复轮的 3 条最小修复是否真闭环、有无越界，并判定 T1 可否放行进入 T2

## 变更文件
- 本轮只读，未修改仓库任何文件、未 git add/commit、未改动任何既有检查点（上一轮 -修复轮.md 仍为 11080 字节 / 2026-11-08 10:47:53，与本轮会话起点 11:19:39 之前的状态逐位一致）
- 实读 方案 docs/compose/plans/2026-11-07-v2-inference-throughput-fix.md:1-171（§1 C1-C7、§6 T1 小节；§6 T2 小节为父会话扩围改写，按要求未评）
- 实读 T1 三份检查点：T1-observability-metrics-实现轮.md、-修复轮.md（46 行）、-r2-修复轮.md（61 行）
- 实读 examples/yolov8_demo/run_yolov8.cpp:563-590、590-799（sample_inflight 全函数）、840-929（note_take_/V1+V2 窗口行）、930-969、1026-1065（load_mean/load_effective）、1330-1449（推理循环与采样调用点）、1444-1533（退出块与 main）
- 实读库层事实源 src/AI/neural_network/inference/async_parallel_engine.cpp:60-189、230-359、357-390（submit 准入 :84、emplace :107、release_locked_ :272-305 的保序 break :281-284 与级联搬出 :274-302、delivery_ 封顶 :294、stats() :339-355）
- 实读 src/AI/neural_network/inference/async_inference_engine.cpp:175-188、240-259、263-287、389-404（:182-183 出队、:246 计 completed、:272-283 先丢后 accepted、:393-404 Stats 无在途字段）
- 实读 include/AI/neural_network/inference/async_parallel_engine.h:5-12、90-101、193（Stats 字段语义与 in_flight_ 声明）
- 实读 src/AI/neural_network/inference/inference_factory.cpp:15-36（P2-2 锚点 :20 / :31 核实）
- 实跑只读命令：git status --porcelain、git diff --stat、git diff --name-only -- include src CMakeLists.txt vcpkg.json（空）、git diff -U0 的 hunk 表与增删行清单、git diff 全文与上一轮审查时 diff 逐行 Compare-Object、Select-String 多次 grep（completed/in_delivery/taken_total_/getenv/argv/ceil/1422/1438/829/839/855/in_flight_）、Get-Item 取 mtime 与长度
- 为核对「上一轮被审版本」，解压并检索了父会话/兄弟会话的会话记录（C:/Users/QQ302/.dsh/sessions 下 b3ef9a78、d7dc52f8 的 session.v4.jsonl.zstd），取得上一轮 diff 全文与上轮 note_take_ 的 826-846 行号快照；此为只读读取，未触碰仓库

## 关键决策
- ① 3 条修复全部闭环：第 1 条 run_yolov8.cpp:767 现为 resident = static_cast<uint64_t>(st.in_flight);，in_delivery 标识符与 (completed − taken_total_ − dropped_output) 算式已从代码中彻底消失；第 2 条 :735-737 补上 worker 在飞 1 帧及 :182-183/:246 锚点，V1 公式 :769-771 与上轮逐字相同；第 3 条新检查点 :14/:32/:35 订正 829→839 并注现位 :855，且未覆盖上一轮检查点文件
- ② 新 V2 公式 resident = st.in_flight 语义正确：旧式确实结构性重复计数 S（已经 release 保序 break 卡在 in_flight_ 的 done 帧），展开 completed = delivered + dropped_output + |delivery_| + |S| 且 taken_total_ ≡ stat_delivered_ ⇒ 旧式 = |in_flight_| + |delivery_| + |S|，S 算两次，3 帧在飞时高估 67% 成立
- ③ 无越界改动：本轮相对上一轮净增 16 行全在注释区，新增 LOG_INFO 行数 20→20 且内容零差异；无新字段/新统计；V1 窗口行格式串、字段数与顺序未动；V1 在途公式未动；库层与构建脚本 diff 为空；T2 及以后零触碰；唯一可议的 :718-727/:729/:754-755 属第 1 条的连带改口，注释 only、必要且实现者已主动披露，判为可接受
- ④ 回归门全绿：M3（V1 行 :913-914 不变、V2 三行在 :889 if(rev_==V2) … :915 内）、M5（getenv/argv/argc/headless 命中 0、main :1516 只走 main_menu :1527）、P0-1（:1054-1055 纯常量无数字、ceil 只在 :974/:1046 注释）、P0-2（:1037-1042 滑窗尾值标注在）、P2-2（:615-624 注释 + :625 cast，factory :20/:31 锚点核实无误）、C7（exe 11:28:29 > src 11:21:59，仅既有 build/，零 error）
- ⑤ 结论：通过，T1 可放行进入 T2
- ⑥ 修正实现者自述的量级：交付残差结构上限是 max_inflight=3 帧（delivery_ 封顶 :294 + release_locked_ 级联放行 :274-302），不是注释所称 ≤1；但该措辞源自上一轮审查指令原文（我上一轮给出的），实现者照抄不算违规，登记为遗留项交 T4/T6 处置
- ⑦ 方向性判定：单向偏低不会制造「看着自洽其实是巧合」的假阳性验收——偏低只会让实测 L < λW，把 T6 的 ≤10% 检查推向不通过一侧

## 验证方式与结果
1) `grep st.completed|in_delivery|交付队列长度` 全文件仅剩 :710/:715（Stats 映射）、:749（注释里对已删旧式的历史记述）、:1449（退出打印），无任何残留的等价算式；:767 就是 `resident = static_cast<uint64_t>(st.in_flight);`。2) V1 公式 :769-771（gone = taken_total_ + dropped_input + dropped_output；resident = (accepted > gone) ? … : 0）与本轮解压出的上一轮 diff 中的 :753-755 逐字相同。3) 上一轮检查点 T1-observability-metrics-修复轮.md 现为 11080 字节 / 2026-11-08 10:47:53，与父会话给定基线逐位一致；本轮实现者会话起点为 11:19:39，早于任何写入，且其工具调用清单里没有任何一次写入该文件。4) `855: ++taken_total_;`（Select-String 实证）；上一轮会话快照为 839，差值 +16 与本轮净增行数（+346 vs 上轮 +330）吻合。5) `git diff --name-only -- include src CMakeLists.txt vcpkg.json` 输出为空。6) run_yolov8.exe mtime 11:28:29 > run_yolov8.cpp 11:21:59；编译日志零 error，告警仅 onnx_proto.h:169,178 既有 C4244。7) git diff 全文与上一轮审查时刻的 diff 逐行 Compare-Object：差异只有 16 行注释增补与 hunk 头偏移，新增 LOG_INFO 行数 old=20 / cur=20、内容 diff=0。8) 采样点 :1438 现为 async_engine.sample_inflight();，排干循环 :688-694 在其上游，两处引用 :749/:751 均为 :1438，全文无 1422 残留；实现者的锚点修正发生在 11:21:55/57、编译 11:22:14、源码 mtime 11:21:59，即在全部增行之后定锚。9) M3/M5/P0-1/P0-2/P2-2 的锚点行号均已用 Get-Content 逐行输出实证（:615 锚点注释起 / :625 static_cast / :889 if(rev_==V2) / :913-914 V1 窗口行两行 / :915 分支出口 / :1037-1042 load_mean 与滑窗注 / :1054-1055 load_effective 不可得 / :1516 int main() / :1527 main_menu 调用）；getenv/argv/argc/headless 全文件命中 0。【12:10 订正：本项原文误写了一个 :1605 的锚点，该行号不存在（文件共 1529 行），系本人笔误，已删去；其余锚点已重新逐行核对无误。】10) 10:50 之后被修改的非 build 文件全仓只有 examples/yolov8_demo/run_yolov8.cpp（11:21:59）；方案 md mtime 仍为 10:35:56，T2 小节未被触碰。

## 未完成项
- 本报告遗留 ①：run_yolov8.cpp:752 的「delivery_ 残差 ≤1 可不计」与结构上限不符——delivery_ 容量封顶 max_inflight=3（async_parallel_engine.cpp:294），且 release_locked_ 的 while（:274-302）一次调用可级联搬出多个连续 done 帧，故瞬时残差上限为 3 帧；该措辞源自上一轮审查指令原文，实现者照抄，不算本轮违规，须作为批注带去 T4/T6 订正为「≤ max_inflight、典型 ≤1」
- 本报告遗留 ②：run_yolov8.cpp:748「采样点紧随其后」与「残差可达 1」自相矛盾——若真紧随其后残差应≈0，既然承认残差存在，说明中间的绘制与 imshow（:1388-1434）足以放行一次级联；注释措辞需一并理顺
- 本报告遗留 ③（既有，非本轮）：inflight_samples_ 在相机取帧失败 continue（run_yolov8.cpp:1361）时跳过采样，故「采样 {} 次（每轮迭代一次）」在失败帧密集时不精确
- 本报告遗留 ④：本轮仍未实跑——demo 是交互式菜单 + 真实相机 + OpenCV GUI，本审查会话无法自动驱动，也未改造代码使其可自动跑。故 resident = in_flight 之后的在途均值/峰值未经真机输出验证；本检查点不含任何实跑数值，也未编造数据。仅能保证编译通过、类型与格式串一致（:1465-1467 的 {:.2f}/{} /{} 对 double mean / size_t peak / uint64_t samples 匹配）

## 遗留风险
- V2 的 L 现在系统性偏低（少算 delivery_ 残差），且结构上限是 3 帧而非注释所称的 1 帧；peak 同样硬性偏低（in_flight ≤ max_inflight=3，真实峰值可达 4）。T6 若只看峰值或只看均值，解读会踩坑。
- ★ 方向安全，不构成假阳性风险：偏低只会让实测 L < λW，把 T6 的「L=λW ≤10%」判定推向不通过一侧，不会制造「看着自洽其实是巧合」的通过假象。故该偏差是保守偏差，可接受。
- 遗留 ①②（:752 残差上限、:748 措辞矛盾）须作为批注带去 T4（改交付路径）与 T6（全量验收）处置，否则 T6 在 L=λW 不通过时会误判为「被测系统违反 Little 定律」，而第一嫌疑应是有序交付残差。
- T2 补 load_effective 聚合字段时，须一并复核 sample_inflight() 的注释依据（尤其 async_parallel_engine.cpp:281-284 的保序 break 语义），因为 T4 引入 try_take_latest() 后 in_flight_ 的构成可能改变（done 帧不再堆积而是被跳过）。
- 本轮结论建立在「上一轮检查点未被改动」的 mtime/长度比对与实现者工具调用清单之上；mtime 可被有意回拨，故该证据强度为「强一致但非密码学证明」。不过实现者会话记录中确无任何写入该文件的调用，二者互证。
- 本轮全程只读，未实跑；若 T6 需要真机数值，仍须人工在交互菜单下各跑 V1/V2 一遍取真实输出。

## 下一步建议
T1 放行；T2 按扩围方案（宽度解耦 + 超订防线 + 观测补丁）实施，注意 max(1,inflight_frames) 是 C1 唯一保命机制

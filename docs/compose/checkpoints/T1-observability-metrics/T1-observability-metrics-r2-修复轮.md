# T1-observability-metrics-r2-修复轮

生成时间：2026-11-08T03:23:21.100Z

## 本轮目标
按修复审查轮给出的最小修复集（3 条）二次修复：① V2 在途公式去掉结构性重复计数项；② 补 V1 展开式注释漏掉的 worker 正在 predict 的至多 1 帧；③ 在本检查点订正上一轮检查点 :11 的 taken_total_ 行号笔误（829 → 839）。库层零改动，不碰 V1 公式与窗口行，不碰 T2 及以后。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:739-754（原 735-752）——【第 1 条·唯一的门】V2 口径注整段重写：删掉旧式 resident = in_flight + (completed − taken_total_ − dropped_output)，改为 resident = in_flight；新增审查者给的四步推导（release_locked_ async_parallel_engine.cpp:281-284 的保序 break ⇒ done 帧留在 in_flight_；in_flight_ 语义含这类帧，准入判据 :84 用的就是 in_flight_.size()；展开 completed = |delivery_| + delivered + dropped_output + |S| ⇒ 旧式 = |in_flight_| + |delivery_| + |S|，S 算两次；3 帧在飞 seq0 慢 seq1/2 卡住 ⇒ 采样 5 / 真实 3，高估 67%），并写明 demo 每轮 while 排干 delivery_（run_yolov8.cpp:688-694，采样点紧随其后）故 in_delivery 项几乎全是虚高量、现 stats 无字段能排除 S。
- examples/yolov8_demo/run_yolov8.cpp:759-779 ——【第 1 条·代码】sample_inflight() 的 V2 分支删掉 in_delivery 局部变量与其钳零算式（旧 :760-764），改为 resident = static_cast<uint64_t>(st.in_flight)；就地留注释指向 async_parallel_engine.cpp:281-284 的保序 break 与「现 Stats 无字段能排除这些帧，故不做该拆分」。V1 分支一字未改（仍为 accepted − taken_total_ − dropped_input − dropped_output）。
- examples/yolov8_demo/run_yolov8.cpp:736-738 ——【第 2 条·一行注释】V1 展开式补上漏项：原「展开即『输入队列长度 + 结果槽占用』」改为「…+ worker 正在 predict 的至多 1 帧」，并补 file:line 依据（该帧已出队、未落结果槽：async_inference_engine.cpp:182-183 出队，:246 才计 completed ⇒ 不补记会少算 1 帧）。公式本身未动。
- examples/yolov8_demo/run_yolov8.cpp:718-728 ——【第 1 条·口径注的连带订正】sample_inflight 函数头注释同步改口：原文写「V2 的 in_flight **不含**已进 delivery_ 的帧 ⇒ 两臂都按『已进入 − 已离开』自行累计」，与删除该项后的口径矛盾；改为「V1 在 demo 侧推算、V2 直接读 in_flight」，并说明 in_flight 已含 pending/执行中/已完成待保序三类、唯一缺口是 delivery_ 残差（采样点在排干之后，≤1，可不计）。
- examples/yolov8_demo/run_yolov8.cpp:749,751 ——【行号锚点同步】注释里引用的采样点行号 :1422 随本轮增行漂移到 :1438，两处引用一并更新（实际 async_engine.sample_inflight() 现位于 :1438）。
- 检查点 C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T1-observability-metrics-r2-修复轮.md ——【第 3 条·笔误订正】上一轮检查点 .md:11 写「++taken_total_（run_yolov8.cpp:829）」，实际在 :839（上一轮当时的行号；本轮增行后现为 :855）。按「检查点按轮次独立、不得覆盖前一轮」的要求，未改动上一轮文件，只在本轮新检查点内写明订正。

## 关键决策
- 第 1 条严格照审查结论删项，不另找替代算法：现有 Stats 里没有能排除 S（卡在 in_flight_ 的 done 帧）的字段，审查者已明确「做不到就别保留该项」，故只留 resident = in_flight，并把被删项的推导与失效理由写进口径注，防止后来者以『少算了交付队列』为由加回去。
- 被删项不是改成在 demo 侧自行推算 delivery_ 长度（那样需要新增库层字段，越过『库层零改动、不加新字段』的硬约束），而是直接接受 delivery_ 残差 ≤1 的误差——依据是 demo 每轮 while 排干（run_yolov8.cpp:688-694）+ 采样点紧随其后，残差上限由 max_inflight 封顶的 delivery_ 长度决定，排干后基本为 0~1。
- 第 2 条只补注释不碰公式：V1 的减法抵消（accepted − taken − dropped_in − dropped_out）审查者已判定正确，本轮零改动，仅把展开式补完整，避免读者以为『队列长度 + 结果槽』就是全部在途。
- 函数头注释（:718-728）的改口属第 1 条的必然后果而非额外优化：若不改，同一函数的头注释会说 in_flight 不含 delivery_ 帧、正文却说直接读 in_flight，口径自相矛盾；改口只调整措辞，未改任何计算与输出。
- 注释里的 :1422 → :1438 属行号锚点保真（本轮新增注释行导致漂移），不属新增输出行或格式改动，未触碰窗口行与字段。
- 上一轮检查点文件一字未改：检查点按轮次独立，第 3 条的订正只落在本轮新检查点（同轮次文件名冲突 ⇒ name 用 observability-metrics-r2 区分）。

## 验证方式与结果

### 3 条修复对照表

| # | 审查问题 | 改法 | file:line |
|---|----------|------|-----------|
| 1（唯一的门） | V2 在途公式 `in_flight + (completed − taken_total_ − dropped_output)` **结构性重复计数**：`release_locked_`（async_parallel_engine.cpp:281-284）要求 seq 恰为 `next_deliver_seq_` 且 `st==done`，否则 break ⇒ 前序慢帧挡住时已完成帧以 `st=done` 留在 `in_flight_` 里，而 `in_flight_` 语义已含这类帧（准入判据 `:84` 用的就是 `in_flight_.size()`）⇒ 展开后 S 被算两次；3 帧在飞 / seq0 慢 / seq1/2 完成卡住 ⇒ 采样 5、真实 3，高估 67%。且 demo 每轮 while 排干 `delivery_`，`in_delivery` 项实际测到的基本全是 S。 | V2 分支**去掉** `(completed − taken_total_ − dropped_output)`，改为 `resident = st.in_flight`；口径注按审查者给定语义重写（采样固定在排干之后 688-694 → 1438，`delivery_` 残差 ≤1 可不计；`in_flight_` 含 pending/执行中/已完成待保序三类，正是 L 所需），并写入四步推导 + 「现 stats 无字段能排除 S」 | 口径注 `examples/yolov8_demo/run_yolov8.cpp:739-754`；代码 `run_yolov8.cpp:759-779`（`resident = static_cast<uint64_t>(st.in_flight);` 在 `:768`）；函数头注释连带改口 `:718-728` |
| 2（一行注释） | V1 展开式「队列长度 + 结果槽占用」**漏了 worker 正在 predict 的至多 1 帧**（`async_inference_engine.cpp:182-183` 已出队、`:246` 才 completed）。公式本身正确。 | 补上「+ worker 正在 predict 的至多 1 帧」并附 file:line 依据；**公式未动** | `run_yolov8.cpp:736-738` |
| 3（检查点笔误） | 上一轮检查点 `.md:11` 写 `++taken_total_（run_yolov8.cpp:829）`，实际在 `:839` | 本轮新检查点内写明订正；**未改动上一轮文件**（检查点按轮次独立、不得覆盖前一轮） | 订正对象：`C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\T1-observability-metrics-修复轮.md:11`（829 → 839，上一轮当时行号；本轮增行后 `++taken_total_;` 现位于 `run_yolov8.cpp:855`） |

### 第 3 条笔误订正（单独列明）
上一轮检查点 `T1-observability-metrics-修复轮.md:11` 中「`++taken_total_`（`run_yolov8.cpp:829`）」的**位置有误**，应为 `run_yolov8.cpp:839`（上一轮提交时的行号；本轮因新增注释行，该语句现位于 `run_yolov8.cpp:855`）。上一轮检查点文件按要求一字未改，订正只落在本文件。

### 编译结果
`cmake --build "E:\文档\work_space\C++\My_lib\build" --config Release --target run_yolov8` ⇒ **成功**，产物 `build\bin\Release\yolov8_demo\run_yolov8.exe`，零 error，无权限/完整性拒绝，未改 ACL、未降完整性、未换构建目录。告警仅既有的 C4244（全部来自 `include/parser/onnx/onnx_proto.h:169,178` 的 `to_floats` 模板实例化，与本次改动无关），`run_yolov8.cpp` 本体零新增告警（本轮只改注释与一处算式）。

### 自查
- `git status --porcelain`：` M docs/compose/plans/2026-10-27-t9-handoff-prompt.md`（基线既有，非本轮所改）、` M examples/yolov8_demo/run_yolov8.cpp`（本轮唯一改动），其余为一批判未跟踪 docs 与 `include/debug/` 目录（前序产物，本轮未触碰）。
- `git diff --name-only -- include src CMakeLists.txt vcpkg.json` ⇒ **输出为空**（库层与构建脚本零改动，C1/C3 未破）。
- `git diff --stat -- examples/yolov8_demo/run_yolov8.cpp` ⇒ `1 file changed, 346 insertions(+), 11 deletions(-)`（上一轮为 +321/−11，本轮净增约 30 行注释/行号锚点）。
- 未触碰：V1 在途公式（`run_yolov8.cpp:769-772` 一字未改）、V1 窗口行（格式串/字段数/字段顺序不变）、无新字段、无新输出行（仅第 1 条口径注措辞调整）、T2 及以后范围零触碰。

### 未实跑说明
**本轮未实跑。** demo 是交互式菜单 + 真实相机 + OpenCV GUI，本会话无法自动驱动，也未改造代码使其可自动跑。故 `resident = in_flight` 后的在途均值/峰值（退出块「在途帧数」行）**未经真机输出验证**；本文档不含任何实跑数值，也未编造数据。

## 未完成项
（无）

## 遗留风险
- 本轮未实跑：demo 是交互菜单 + 真实相机 + OpenCV GUI，本会话无法自动驱动，也未改造代码使其可自动跑。故 resident = in_flight 后的在途均值/峰值（退出块「在途帧数」行）**未经真机输出验证**，只能保证编译通过、类型与格式串一致（该行格式串 {:.2f} 对 double mean、{} 对 size_t peak、{} 对 size_t samples，本轮未动该行）。
- V2 的 L 现在系统性**略偏低**（少算 delivery_ 残差，理论上限为排干后残留 1 帧；若某轮 try_take_result 取到空队列而引擎恰好刚交付，残差可瞬时为 1）。这与改动前「高估 67%」相比方向相反且量级小一个数量级，但 T6 若做 L=λW ≤10% 判定，需知道这是已知的单向偏差来源。
- V2 的 resident 现在只依赖 in_flight 一个字段，好处是无跨域错位；但 in_flight 含「已完成待保序」的帧，这些帧的驻留时间包含被前序慢帧堵住的等待——L 因此包含保序排队，这对 Little 定律是正确口径（该帧确实还在系统内），但会与「纯前向耗时」直觉不符，解读时需注意。
- T4 引入 try_take_latest() 后若不再按 seq 推进 next_deliver_seq_、或改变 delivery_ 的丢弃策略（async_parallel_engine.cpp:294-297 现按 max_inflight 封顶丢最旧），in_flight_ 的构成会变（done 帧不再堆积而是被跳过），但 resident = in_flight 的写法本身仍成立；T4 动交付路径时应复核 sample_inflight() 的注释依据（:281-284 的 break 语义）。
- 第 3 条的笔误只在本轮检查点里订正，上一轮文件保持原样 ⇒ 若有人只读上一轮检查点，仍会看到 :829 这个错号。已在本轮检查点用『订正』小节显式指向，但无法消除上游文件的错误。
- 本轮注释净增约 30 行（git diff 现为 +346/−11，上一轮为 +321/−11），全部为注释与行号锚点更新，run_yolov8.cpp 本体零新增告警；编译告警仍只有既有的 onnx_proto.h:169,178 C4244 模板实例化。

## 下一步建议
交回父会话/质量轮复验这 3 条是否闭环（尤其第 1 条的推导是否与代码一致、口径注是否自洽）；T1 通过后再进 T2。实跑 V1/V2 各一遍取真实输出仍待人工执行。

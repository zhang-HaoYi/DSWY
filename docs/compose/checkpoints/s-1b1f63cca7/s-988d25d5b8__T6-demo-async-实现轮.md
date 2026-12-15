# T6-demo-async-实现轮

生成时间：2026-11-22T09:07:41.626Z
> 会话：s-988d25d5b8

## 本轮目标
按用户 2026-11-22 裁定「顺着 v1/v2 的异步调用来，相机实时刷新，与推理异步」：把 V3 CPU 臂的相机实时路径改成「主线程只采集/显示 + 异步泵 worker 调 Session」，使相机刷新不再被推理（含内联节点执行）阻塞；有限帧模式（--v3 --frames N）行为逐行保持不变。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:2674-2840 新增 CPU 臂异步泵 V3CpuPipe（仿 V3GpuPipe 的线程/队列形态，执行体换成 v3run::Session）：submit() 只保留「最新待执行帧」单槽，旧待帧被顶掉计 dropped（丢最旧）；worker 循环 session->submit + wait_take(50ms) 直到本帧交付（内联单块节点即在 worker 的 take_common 里执行）；结果单槽最新覆盖，未取走即覆盖计 dropped_output（对齐 V1 结果槽/V2 try_take_latest）；stop() 丢弃未开始待帧、把正在跑的帧做完再 join（≤1 帧等待）。理由：max_inflight=1+inline_intraop=true 时内联执行发生在调用等待接口的线程上，主循环自己调 submit/wait_take 就会被推理整段阻塞。
- examples/yolov8_demo/run_yolov8.cpp:3244-3315 CPU 臂拆成两分支：live_display ⇒ 主线程每轮只做 camera->get_color_image → letterbox 入帧 → pipe.submit（不阻塞）→ pipe.try_take_latest（非阻塞）→ v3_draw_overlay(当前相机帧)+imshow+waitKey；整段**不调用任何 Session 接口**（Session 只在 pipe.stop() 之后读一次 stats 作终态），每 60 相机帧打一次 [V3 stats] CPU 实时(异步泵)（submitted/completed/delivered/dropped/帧耗时），退出打一条异步泵终态汇总（相机帧/实际执行提交/完成/显示取走/待帧顶掉/结果覆盖丢弃/提交失败）。
- examples/yolov8_demo/run_yolov8.cpp:3246-3258,3316-3330 抽出 deliver_one 作为两分支共用的「一帧交付→校验和打印→更新最近框表」收口；有限帧分支保留原有同步循环（逐帧 submit / wait_take(50ms) / try_take），**语句零改动**，仅为落在 else 内整体缩进 +4（先用脚本只加前导空格，再用 git diff -w 核对行数与改前一致，证明确无语义变更）。
- examples/yolov8_demo/run_yolov8.cpp:2789-2811 worker 增加「等不到交付且 session->inflight()==0」防御：按 V3R1000 失败帧交付并跳出等待，避免执行器异常回收帧时 worker 永等、ESC 退出时 stop() 的 join 悬挂。
- examples/yolov8_demo/run_yolov8.cpp:3060-3062,3176-3181 口径日志更新：CPU 臂构造说明区分「相机实时=异步泵 worker 调 Session / 无相机=逐帧同步」；实时显示启动行区分 CPU（推理在 worker 线程）与 GPU（队列+worker）。
- 未改引擎/执行器/算子；max_inflight=1、inline_intraop=true、policy=latest、校验和与台账基线均未动。

## 关键决策
- 有限帧模式**不进**异步泵：保持 sync 逐帧 submit/wait_take/try_take（5/5 全交付、校验和 15/15 不变），避免把丢帧语义带进 --frames；用 if (live_display) 两分支 + 共同 deliver_one 收口。
- worker 是 Session 的唯一调用者（相机路径）；主线程只在 pipe.stop() 之后读一次 session->stats()（终态），因此相机循环与引擎锁完全解耦。
- 结果取回用单槽最新覆盖（对齐 V1 AsyncInferenceEngine 结果槽与 V2 try_take_latest 的显示语义），未取走即被覆盖计 dropped_output；待执行帧被新帧顶掉计 dropped（丢最旧）。
- 在途归零防御：wait_take 等不到交付且 session->inflight()==0 ⇒ 按 V3R1000 失败帧交付并跳出，避免异常路径让 worker 永等、stop() join 悬挂。
- 退出语义沿用 V3GpuPipe：不再接新帧，把正在执行的那一帧做完再 join（≤1 帧等待），保证已完成帧不丢。

## 验证方式与结果
构建：`cmake --build build --config Release --target run_yolov8` 成功（仅 onnx_proto.h 既有 C4244 警告）。有限模式（最终二进制，3 跑）：`run_yolov8.exe --v3 --frames 5` 均 exit 0、`[V3 stats] CPU 在途=1 submitted=5 completed=5 delivered=5 dropped=0`、台账基线一致行 5/5×3=15/15（校验和 0x9427604722699381522）、nodes_inlined=150（>0）、blocks_dispatched=1305/completed=1305、inline_waits=0、帧耗时 p50 620–646 ms（改前基线 p50 638–832 ms，同量级，不作门）。相机模式（本机 ASUS FHD webcam 索引 0 + 真实窗口，菜单路径 2→9→3→0→1 走 V3+相机，脚本 PostMessage WM_KEYDOWN/UP ESC 正常退出 exit 0）：日志「输入源: 真实相机（索引 0，RGB）」「CPU 臂 异步泵已启动」；终态 `相机帧(显示循环)=302 实际执行提交=25 完成=25 显示取走=24 待帧被顶掉(丢最旧)=276 结果覆盖丢弃=0 提交失败=0`，nodes_inlined=750(=30×25)、inline_waits=0；显示循环 ≈25–30 fps（302 帧/~10–12 s，与相机 30 fps 标称吻合）而推理 ≈2.5 fps（p50 ≈390–400 ms/帧）⇒ 相机刷新已与推理解耦（改前主循环被钳到 ~0.5–0.9 s/帧）。git status 基线 131 行（开工时 SHA256 193BAC5F…3341CC 记录于 %TEMP%\gi_status_before_raw.txt）→ 收工时 132 行；唯一差异是并行会话产生的未跟踪目录 `?? old/t6_gpu_lazy/`，本任务只改 examples/yolov8_demo/run_yolov8.cpp（该文件开工前已在脏列表内），未暂存/回滚任何用户改动；文件仍全 CRLF、无 BOM。

## 未完成项
- 相机模式显示为「最新相机帧 + 最近完成结果的框」（滞后≈1 帧推理耗时），未做同帧叠加（需 worker 回传该帧原图，每帧多一次 BGR 拷贝，本次未做，已在代码注释中如实说明）。
- 有限帧分支内既有的 live_display 死分支未清理（有意保留以便与改前逐行对照，代码内已注释说明）。
- 未做质量轮独立验收；开发手册（docs/开发手册）未同步本改动（父会话/后续轮处理）。

## 遗留风险
- 相机路径每帧在主线程做 letterbox（4.9MB 像素变换），实测 30 fps 相机可承受（302 帧/10–12 s），但更高分辨率/更高帧率相机会抬高主线程开销。
- 异步显示 ⇒ 框来自更早若干帧，滞后≈1 帧推理耗时（本机 0.39–0.65 s），快速运动场景框会偏；V3 无运动补偿（与既定口径一致，不新增）。
- 相机模式验证依赖本机摄像头 + 桌面会话（本次两个条件均满足），headless/CI 无法复现，只能按代码路径与日志口径核对。
- 有限帧分支保留死分支 + 未清理的 live 逻辑，若后续有人改动该分支需注意它只在无相机路径生效（已注释）。
- 并行会话正在产出 `old/t6_gpu_lazy/` 等未跟踪产物（另有 GPU lazy 实验），未来 git status 行数变化不代表本任务改动。

## 下一步建议
质量轮复核：线程模型/锁域（主线程零 Session 调用、stop 后读终态）、ESC 退出无悬挂、有限模式等价性（git diff -w 核对）、统计口径（dropped=待帧被顶掉、dropped_output=结果覆盖）；必要时才清理有限帧分支死分支或补同帧叠加。

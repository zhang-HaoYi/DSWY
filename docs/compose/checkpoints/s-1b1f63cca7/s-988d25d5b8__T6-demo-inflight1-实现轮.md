# T6-demo-inflight1-实现轮

生成时间：2026-11-22T08:50:01.211Z
> 会话：s-988d25d5b8

## 本轮目标
按用户 2026-11-22 裁定把 demo 的 CPU 臂改成 latency 模式（max_inflight=1），让上一轮加的 sopts.inline_intraop=true 真正生效（nodes_inlined>0、inline_waits=0），并保持帧校验和等于台账基线。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:1778-1783 — 新增 kDemoV3CpuInflight=1（CPU 臂 latency）+ 注释说明「执行器只在 max_inflight==1 时内联(executor.cpp:432-437)，3 帧在途实测 nodes_inlined=0」；kDemoV3Inflight=3 降级为 GPU 流水线队列深度，注释同步。
- examples/yolov8_demo/run_yolov8.cpp:2893 sopts.max_inflight = kDemoV3CpuInflight(=1)；inline_intraop=true 的注释补「只在 max_inflight==1 时有效」。
- examples/yolov8_demo/run_yolov8.cpp:2420 v3_print_pipeline_stats 增 int inflight 形参（原来固定打印 kDemoV3Inflight）→ CPU 两处传 1、GPU 两处传 3，日志不再说谎。
- examples/yolov8_demo/run_yolov8.cpp:3018-3026 live/无画面两条 LOG 用 inflight_hint(session?1:3) 打印在途；菜单状态行、--help 的 --frames 与菜单说明同步改为「CPU 1 帧 latency / GPU 3 帧」。
- examples/yolov8_demo/run_yolov8.cpp:3103-3110（伴随修复）：latency 下非实时路径先排空在途帧再提交（do_submit && session->inflight()<kDemoV3CpuInflight）。理由：只改 max_inflight=1 时，--frames 5 的 4 次提交全撞 V3R1008 背压（实测 run1：submitted=1 completed=1 submit_rejected=4），--frames N 会退化成 1 帧；实时路径仍保持「绝不阻塞、丢最新」。
- 179 处 CPU 臂/GPU 臂措辞注释（1751-1753、2849-2850、3008、3074、菜单/usage 文本）一并改为与实现一致。
- 目录/文件越界确认：只改 examples/yolov8_demo/run_yolov8.cpp（git diff --stat 1 file changed, 44 insertions, 21 deletions）；未动 GPU 分支结构与其它文件，未回滚/暂存/清理任何用户改动。

## 关键决策
- CPU 臂 in-flight 用新常量 kDemoV3CpuInflight=1 而不是字面 1：kDemoV3Inflight=3 仍被 GPU 分支与 V3GpuPipe 使用，保留其 GPU 语义，CPU 侧另立常量 + 注释。
- 日志诚实性：v3_print_pipeline_stats 从「固定 kDemoV3Inflight」改为调用方传参（CPU=1、GPU=3），并在运行时 LOG 中用 inflight_hint = session?kDemoV3CpuInflight:kDemoV3Inflight，避免日志写 3 而实跑 1。
- 为让 --frames N 在 latency 模式下真的跑满 N 帧，非实时路径必须先等一个完成帧再提交（一行条件 + 注释）；实时相机路径保持原有背压语义（绝不阻塞、丢最新），未改 GPU 分支。
- 未提交/未暂存/未回滚：并发写者在同一工作区修改 UI 与 pmx_model 文件，本轮一律不碰、不清理。

## 验证方式与结果
构建：`cmake --build build --config Release --target run_yolov8`（MSBuild 18.7.8，串行定向，不用 ALL_BUILD/--clean-first/-D；仅既有 C4244 onnx 转换警告）⇒ build/bin/Release/yolov8_demo/run_yolov8.exe 链接成功。冒烟命令（合成输入、无需相机）：`run_yolov8.exe --v3 --frames 5`。- run1（仅改 max_inflight=1、未排空）：EXIT=0，delivered=1、submit_rejected=4、nodes_inlined=30、单帧 1421.97ms —— 即发现并修复的背压退化。- run2：EXIT=0，EXIT 墙钟 3468ms；5 帧全交付（submitted=5 completed=5 delivered=5 dropped=0 submit_rejected=0），帧耗时 650.17/454.29/410.64/501.83/548.28 ms，p50=501.83ms；块: node_count=37 blocks_dispatched=1305 blocks_completed=1305 inline_waits=0 nodes_inlined=150；交付策略行：inline_policy=auto_single_frame inline_intraop=true max_inflight=1；5 条「帧校验和 vs 台账基线 0x9427604722699381522 … 一致=是」。- run3：EXIT=0，719.09/547.74/625.36/539.31/569.61ms，nodes_inlined=150 inline_waits=0，校验和一致 5/5。- run4：EXIT=0，591.79/627.01/602.67/571.41/585.03ms，nodes_inlined=150 inline_waits=0，校验和一致 5/5。结论文档：nodes_inlined 由上一轮 0 → 150（30 节点/帧×5），inline_waits 恒 0 ⇒ intraop 开关确已生效；每帧 ~410-720ms（p50≈500-600ms），比上一轮同命令 1743/2349/2897ms 快 3-5 倍，但未达预期的 ~200ms 量级（见风险）。对 air 排查：frame_ms 取自执行器 t_done-t_submit（executor.cpp:739），只含引擎、不含 demo 后处理/校验和；demo 自身无 warmup（首帧恒最慢），A/B 报告 old/t6_ab2_logs/AB2_report.md 的同机 640 latency p50≈185-305ms 是在 bench_inference_v1v2 + --warmup 10 下测得，且当前机器有并发负载（另有代理在写 UI/pmx 文件）⇒ 差值主要来自冷启动+宿主负载，未发现 demo 侧额外耗时源，按指示不强行改。git status：开工 127 行 / SHA256 9628e5c0…dd8433；收工时 129 行，且并发写者在同期改动 include/UI/Window/control/model.h(16:48:49)、include/engine/asset/model/pmx_model.h、src/engine/asset/model/pmx_model.cpp、docs/开发手册/engine/asset/model/pmx_model.md、未跟踪 old/t6_gpu_design/GPU_FUSION_DESIGN.md(16:43:41) ⇒ 行数变化不来自本轮（本轮唯一改动为 examples/yolov8_demo/run_yolov8.cpp）。

## 未完成项
- docs/开发手册 里若仍有「CPU 臂 3 帧在途」的表述，本轮未改（指示限定只改 demo 源文件）。
- 每帧耗时未达 ~200ms 量级，未定位到确定根因（只给出冷启动+宿主负载的判据）。
- 实时相机路径的丢帧行为未做实测（无相机）。

## 遗留风险
- 每帧 ~410-720ms（p50≈500-600ms），未达预期的 ~200ms；依据 frame_ms 只统计引擎执行、demo 无 warmup、A/B 参照为 warmup 10 的 bench ⇒ 暂判为冷启动 + 宿主并发负载（同期另有代理在工作区内写 UI/pmx 文件），需后续在同窗口 A/B 复核才能定论。
- 实时相机路径在 latency（在途 1）下会持续命中 V3R1008 背压并丢最新帧：若推理时间 > 相机帧间隔，CPU 直播帧率将被推理时间钳到 ~1.5-2 fps（demo 只对前 3 次拒绝打 WARN）。这是本次裁定的直接后果，是否改成「等完成帧」属行为变更，留给用户/后续轮决定。
- nodes_inlined=150 只证明内联执行生效，不证明 640 位级带宽内的 intraop 收益；本轮未做 A/B，不能把 3-5 倍改善全归因于 intraop（同时生效的还有从 3 帧争抢到单帧独占 32 线程池）。
- 工作区有并发写者：git status 行数在本轮期间从 127 漂到 129（model.h/pmx_model.* 与 old/t6_gpu_design/），任何后续「只多一行」核对都必须以本轮文件清单为准，不能只看行数。

## 下一步建议
质量轮：独立复核 (1) --frames 5 重跑取 3 跑数字与 nodes_inlined/inline_waits/校验和；(2) 同窗口 A/B（latency vs 上一轮 3-inflight）确认收益归因，并排查是否存在 warmup/首次分配造成的 ~300ms 冷启开销；(3) 裁定实时相机路径是否要把「丢最新」改成「等完成帧」；(4) 同步 docs/开发手册 中 V3 demo 的 max_inflight 口径（本轮按范围未改文档）。

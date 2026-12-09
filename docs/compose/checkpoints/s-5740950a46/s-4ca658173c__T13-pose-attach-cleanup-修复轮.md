# T13-pose-attach-cleanup-修复轮

生成时间：2026-12-05T15:04:07.364Z
> 会话：s-4ca658173c

## 本轮目标
T13 收尾清理：删多余交付 exe 与 4 个探针残留、修 3 处 P3 行号勘误与 arm3 证据指向、全量重跑 anchors（17 页覆盖「7 页」未知名单）并只修 demo.md 漂移、收尾自检（git 无 commit/add）。

## 变更文件
- build\bin\Release\yolov8_demo\run_yolov8_e2e.exe — 删除（5056512 B）：非交付 exe，先查无占用进程，Resolve-Path 绝对路径核对后 Remove-Item；保留 run_yolov8.exe
- build\bin\Release\yolov8_demo\run_yolov8_base_audit.exe — 删除（5049344 B）：同上；删后目录仅剩 run_yolov8.exe（+ yolov8_train.exe 为既有 target，未动）
- build\t14_pose_evidence\t13\_probe_write.txt、qa\_wtest2.txt、qa\_t13bqa_probe.txt、qa2\_qa2_probe.txt — 逐个 Resolve-Path 核对后删除（6/6/372/6 B），未删目录
- build\t14_pose_evidence\t13\README.md:71、REPORT_T13.md:23、t13d_doc_diff.log:46 — :413→:464 改为 :413→:466（demo.md 实际 §11 第 3 条在 :466）
- build\t14_pose_evidence\t13\t13d_doc_diff.log:61 — 附加 A 新文 :479 改为 :481（demo.md §12 推导/后处理条目实测 :481）
- docs\开发手册\ai\neural_network\v3\demo.md:374 — 证据引用拆分为臂1/臂2→t13c_demo_arms.log、臂3→qa_final/qa_final_arm3_office.log
- build\t14_pose_evidence\t13\REPORT_T13.md §4.2 — 追加取证说明「arm3 以 3 帧补跑取证」并注明 t13c_demo_arms.log 该臂为单帧
- build\t14_pose_evidence\t13\README.md:52 — 补注该臂在 C 轮为 --frames 1，3 帧补跑见 qa_final_arm3_office.log
- build\t14_pose_evidence\t13\qa\REPORT_T13B_QA.md 末尾 — 追加「（后续：GATE4 已由 T13-C 质量轮定案为外部/间歇性失败，挂账 P2。）」，:115 原话保留
- docs\开发手册\ai\neural_network\v3\demo.md — 修 8 处行号锚点：:2950 run_v3_demo→:3144(md:36,480)、:544 config_menu→:547(md:97,479)、:3778 main_menu→:4104(md:97)、:2527 v3_print_pipeline_stats→:2664(md:135,482)、:2334 v3_run_multitask_derived→:2462(md:285)、:2653 V3GpuPipe→:2866(md:482)、:2621 v3_draw_overlay→:2815(md:482)
- build\t14_pose_evidence\t13\t13_cleanup_anchors.log — 新建：17 页 anchors 首轮结果 + demo.md 修复后复跑
- build\t14_pose_evidence\t13\t13_cleanup.log — 新建：A/B/C/D 实测输出（删除清单、勘误原→新、anchors 数字、git 状态）

## 关键决策
- 「7 页 anchors」在方案/报告/检查点中均无确定名单（T13-D 检查点还称脚本仓库内不存在，已过时）⇒ 以全量 17 页覆盖该未知子集，并如实记录，不猜名单
- 只修 demo.md（T13 自有产物）的行号漂移；其余 16 页约 129 项为并行会话重构导致的既有漂移，按「不碰并行会话文件」「不确定不要猜」红线不动，列遗留
- demo.md 剩余 13 项中 CLI/表格行（md:74/78/79/80）期望 token 为整行并集、无法唯一定位单一符号，判为需人工判断，不猜改
- 删探针前未发现任何 run_yolov8* 进程占用；删除均以 Resolve-Path 结果与目标绝对路径逐字相等为前提

## 验证方式与结果
删除均实测 exists=False 并复核目录；demo.md:466/:481 用 read 462-489、476-484 逐行确认锚点语义；anchors 脚本实跑（docs\compose\tools\check_anchors.ps1）：demo.md 首轮 SCALE=71 OK=48 MISMATCH=18 EMPTY=5 FAIL → 修 8 处后 OK=58 MISMATCH=10 EMPTY=3（剩余 13 项列「需人工判断」）；git log -1 = 77c086c5（无新 commit）、git diff --cached --stat 为空、git status --porcelain 385 行（既有漂移+本轮文档改动，未 commit/add）。

## 未完成项
- 其余 16 页 anchors 漂移（约 129 项，含 gpu_backend.md 6 处 NOTFOUND）需单独一轮统一校正
- demo.md 剩余 13 项需人工判断（md:74/78/79/80/97:3765/124/226/248/290/336）
- 既有 P2：GATE4 高负载窗口偶发不稳，维持挂账

## 遗留风险
- demo.md 被并行会话共用，本轮改动了 9 行（8 处锚点 + 1 处证据引用），若并行会话同时编辑该文件可能产生覆盖冲突
- 其余 16 页约 129 项 anchors 漂移未修，手册整体 file:line 可信度仍偏低，需单独一轮统一校正
- gpu_backend.md 有 6 处 NOTFOUND（引用的文件/行不存在），性质比行号漂移更重，本轮未查

## 下一步建议
父会话：按最终消息核对删除/勘误清单；如需要可派一轮「文档 anchors 全量校正」处理其余 16 页；T13 可实现收尾（无新 commit）。

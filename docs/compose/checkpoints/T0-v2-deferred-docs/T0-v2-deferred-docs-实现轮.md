# T0-v2-deferred-docs-实现轮

生成时间：2026-11-13T11:19:28.468Z

## 本轮目标
把 V2 全部 13 项未闭环条目整理成开发手册「V2 缺省」主章节（纯文档、零代码），每条写五字段（现状/未闭环原因/不再施工的裁定/弃用条件/若重启需先读的上下文）+ 一句话摘要 + 证据 file:line；保留 T3/T8/A3 三条可采信历史事实并标注「V2 阶段结论，V3 不复用」；inflight_div 矛盾只记「待裁定」不判定；并给三个 inference 手册页追加指向 v2-deferred.md 的缺省说明小节

## 变更文件
- docs/开发手册/ai/neural_network/v2-deferred.md — 新增「V2 缺省」主章节：§1 口径、§2 未闭环条目 13 条（T4 修复轮B / T4 修复审查轮 / T4 demo 实跑取证 / T12-T13 flaky / T5 minspeedup 分窗 / S2 内部 conv 并行 / A1 帧间饥饿 / A2 未定量归因 / A3(a) / A3(b) / T2 锚点 8-11 口径不一 / intraop_scheduler.cpp:737,745 inflight_div 待裁定 / T7 与 G1' 冲突，每条五字段+证据行号）、§3 统一弃用条件与保留义务（V3 上线且良好→v1/v2 随即废弃；保留义务=bench tp_ratio>=2.5、lat_ratio<=1.0、t9_v1_v2_outputs_memcmp_identical 仍用）、§4 可采信历史事实（T3/T8/A3，均标「V2 阶段结论，V3 不复用」）、§5 证据源与检查点索引+抽样回核表
- docs/开发手册/ai/neural_network/inference/async_parallel_engine.md — 仅追加：目录新增「11. V2 缺省（未闭环项索引）」条目 + 文末新节（本页相关 4 条：T4 修复轮B/审查/取证/T12-T13 flaky，指向 ../v2-deferred.md，含弃用条件与保留义务）
- docs/开发手册/ai/neural_network/inference/parallel_inference_engine.md — 仅追加：目录新增「11. V2 缺省（未闭环项索引）」条目 + 文末新节（本页相关 8 条：T5/S2/A1/A2/A3(a)(b)/T2 锚点 8-11/inflight_div 待裁定，另提 T7，指向 ../v2-deferred.md，含弃用条件与保留义务与历史事实引用纪律）
- docs/开发手册/ai/neural_network/inference/inference_engine.md — 仅追加：目录新增「8. V2 缺省与退役条件」条目 + 文末新节（V1 是不劣化基线本体、弃用条件与三项保留义务的具体 file:line、退役由用户裁定）

## 关键决策
（无）

## 验证方式与结果
纯文档任务，未构建、未跑测试、未用任何 git 回滚/提交命令；文件范围经 git status + mtime 核对：本次仅写 4 个目标文件（core/intraop_scheduler.md 的 M 状态是 2026-11-11 既有改动，非本次）。file:line 全部实读核对（grep/read）：intraop_scheduler.cpp:737/:745（inflight_div 定义与除法）、:525-538（intraop_reject_name）、:75/:192/:142-143/:406-415/:997-999/:784/:805/:818、run_yolov8.cpp:1037（仍写 515-529 旧锚点）、dag_builder.cpp:103-116、intraop_scheduler.h:360/:345、bench:1825/:1831、test_parallel_inference.cpp:1079、test_async_parallel.cpp:944/:1016-1017/:1081；两份方案与第 2 次移交提示词按完整读取的行号引用（V2 方案章节边界经 grep 复核：§6.5=207-274、§6.6=277-367、偏差台账=370-387、撤销块 94-120、G1' 块 185-197、:118「删除」/:383「原样」原文核对）；检查点文件行号经 grep 核对（T4 质量轮:17/:20、T4 实现轮:13/:28、T2 质量轮:44/:47/:77/:83/:84、T2 修复轮:6/:17-19/:26/:38、T3 修复轮:17-19）；手册页行号经读取核对（async :226-228/:446-462/:452-458/:460-462、parallel :665-710/:667-671/:678-683、intraop_scheduler.md :166/:188/:352/:368）；文档内链全部用相对路径实存文件（../v2-deferred.md、./inference/*.md、./core/intraop_scheduler.md），TOC/正文锚点按仓库既有「去标点+空格转连字符」惯例生成并逐条比对；错别字「颱订」已改正为「超订」；grep 复核无与事实冲突的「已完成/已修复/已消除」措辞（仅出现在禁止性表述中）；13 条覆盖与 V3 方案 §6 T0 清单逐条对上

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
派 T0 质量轮（只读）：逐条核对 13 条与 V3 方案 §6 T0/第 2 次移交提示词第九、十一节无遗漏、五字段齐全、inflight_div 保持「待裁定」不被判定、历史事实均带「V2 阶段结论，V3 不复用」、弃用条件与保留义务每条复述、抽样复跑 file:line 回核、检查三个追加节的内链与锚点可达

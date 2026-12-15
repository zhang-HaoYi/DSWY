# T5-profile-evidence-质量轮

生成时间：2026-11-22T06:25:31.564Z
> 会话：s-988d25d5b8

## 本轮目标
只读独立复核 T5 实现轮报告与原始数据（整轮未改仓库），逐条判定方案 §6 T5 的 4 道质量门，核实数字可复算性、约束合规与报告一致性，输出 PASS/FAIL + 必改项。

## 变更文件
- (只读，无变更)

## 关键决策
- 数据口径：518 = 37×7×2（两个前端），不是 37×14 帧；报告 §0 注 5 的首现归属规则在 CPU CSV 上成立
- 门 1 PASS（37 节点/分段/前三全部复算一致）；门 3 PASS（CPU/DX12 p50 与窗口质量可复算）；门 2 PASS（直方图 1→31/2→6、pool 7/7 peak==dispatched、P≈1.0 均一致），但 §9『32 线程池上只用 1 核』是池占用断言，违反裁定 C，必删改；门 4 PASS（CPU 带外 54% 算术正确），但 DX12 带位套 CPU 阶段带 1.5–1.0s 属口径错误，应按方案 §2『不慢于同阶段 CPU』=195.7/2309.5=0.085× 判
- 『整帧≈单核串行』须加限定：inline_intraop 缺省 false ⇒ intraop_subtask_scope(0) ⇒ 算子内并行闸门关，本配置下执行链确为单线程；但 profile 的 dispatched 只记执行器投递单元，不能观测算子内部线程，也不能回答池占用率（裁定 C）
- D 项：`[v3-profile][row]/[frame]/[gate]` 全仓仅 tests/ai/neural_network/v3/test_v3_profile_layer.cpp:474/:543/:592 产出；bench 路径只有 src/AI/neural_network/v3/run/profile_layer.cpp:448 的 stderr 汇总行 ⇒ 判『方案描述偏差』而非实现缺口，4 门所需数据 100% 在 CSV/JSON，无需改代码/重跑，建议父会话改方案 §6 前置条件 4 措辞
- GPU 逐算子表实际是 2 run×2 臂×(2 round-warmup+3 measured) 的混合（GPU 帧号全局 1..10 唯一，不能按首现分臂），§9 的 GPU 20.0% 未标注来源且含污染 run；干净实测帧为 bn 8.96/silu 6.97/concat 6.90（合计 22.8%），定性结论不变
- lat_over_v1 的 bench 公式是 v3.e2e_p50/v1.e2e_p50（V3 顺序执行 e2e==frame）⇒ 0.646 的分母是 V1 e2e 302.866，非表中 V1 frame 272.399；报告 §7.2 表格算术不自洽

## 验证方式与结果
独立用 Python 只读复算（临时脚本在 %TEMP%\t5qa，未写仓库）：①v3_profile.csv 518 行 = 37 节点×7 帧×2 前端（frame 列仅 7 值、74 行/帧；每 (node,op_key) 每 run 14 样本；30 inline+7 pool=420/98 行），前端按同一 (frame,node) 首现=V3-manual 可稳定分离；②node10 259.8859ms/11.2528%，c2f 8 节点 1691.5114/73.241%，batch_norm 7 节点 412.6070/17.866%，前三 729.4446/31.5843%，逐行合计 100.687%；③有效并行度 Σ(dispatched×task_ms_mean)/frame_ms = 0.999876/0.998817/0.995676/0.998607（逐帧 min 0.9728/max 1.0016），与表一致；④frame_ms−Σwall = 12.16/14.50/20.90/13.62ms = 0.4872/0.6514/0.8997/0.5878%，GPU 0.35–0.37%；⑤ON p50 均值 2309.5152、OFF 2347.6943，交错 1.008883/0.943602/均 0.976243；⑥GPU [BENCH-V3-GPU-COUNT] 111/3=37 帧、downloads 37/帧、frames.csv D2H 69,145,600B、p50 195.688（[BENCH-V3-GPU-FRAME]/[BENCH-MED]）；lat_over_v1=0.646 的 bench 公式为 v3.e2e/v1.e2e → 分母是 V1 e2e_p50 302.866（用 V1 frame 272.399 得 0.718）；⑦9 个 typeperf run 的 min/mean/max 与 meta/报告窗口表逐项一致（14.88/20.42/12.49/15.12/16.14/14.96/24.86/19.14/35.53/23.06）；⑧profile_switch.h:18=0、SHA BACC50E5…FCF13A6=step0；当前 OFF bench strings：v3_profile*/[v3-profile]*/MYLIB_V3_PROFILE/__prof/prof_frame_ms/next_profile_frame_seq_ 全 0，V3R1003=5（灵敏度有效）；ON 临时 exe 已删；⑨git HEAD 82e522c1、status 113=111+t5_logs+examples/数据集标注，T5 窗口(13:42–14:20)内除 profile_switch.h(13:56，已复原) 无任何源文件/文档 mtime 变化，include/runtime、src/runtime、v3/processors|train|loss|data、infer_rev.h 的 git diff 为空，ON 运行全 exit=0。

## 未完成项
- T5_evidence.md 文本修订（3 必改 + 6 建议改）
- 『深 V』的 typeperf 逐秒形状分析（只读可补，不需重跑）
- node 0 wall=0.000 的成因确认
- GPU 逐算子表按干净实测帧重算并标注来源

## 遗留风险
- 报告若只改文字，所有数字不变；GPU 占比若换成干净实测帧，数值变为 8.96/6.97/6.90，结论方向不变
- OFF 均值 2347.7 混了两个 OFF 二进制（off_cpu_1/off_gpu_1=3536556A，off_cpu_2/3/off_smoke=99AF2FC8），报告未披露
- 污染窗剔除是『挑臂不挑窗』：on_cpu_2 的 V1 被剔除但其 V3-manual 2184.686（四跑最低）计入 ON 均值，off_cpu_3 的 V3-ONNX 被剔除但其 V3-manual 2444.416（最高）进 pair2；整窗剔除后 ON 均值 2351.1（带外 56.7%）、观察者效应值会变，但结论方向不变
- 若后续翻转 inline_intraop，P≈1.0、c2f 串行、观察者效应必须重测
- node 0 wall=0.000ms 的解释无证据；『深 V』的逐秒形状未取证（typeperf 只取了 min/mean/max）

## 下一步建议
父会话：①采纳质量轮判定 PASS-有条件并派文本修订轮；②裁定方案 §6 前置条件 4 改口径（不补控制台行、不改代码）；③裁定 GPU 占比是否换干净窗数字；随后进入开发手册同步（executor.md/gpu_backend.md/parity.md）。

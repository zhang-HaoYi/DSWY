# T5-profile-evidence-修复轮

生成时间：2026-11-22T06:31:43.887Z
> 会话：s-988d25d5b8

## 本轮目标
按质量轮问题清单修订 T5_evidence.md（3 条必改 + 建议改 4–10），并重算 old/t5_logs/T5_tables/op_table_gpu_manual.csv、op_by_opkey_gpu.csv；仅改这两个文件/两张表，未改源码、开关、CMake、开发手册，未构建、未重跑 bench。

## 变更文件
- old/t5_logs/T5_evidence.md — 头部加修订行（修复轮只改本文件与两张 GPU 表）；§0 注5 改为 518=37×7×2、frame 列 7 值/每帧 74 行；§1 交叉引用改 §7.1、新增『挑臂不挑窗』披露与整窗剔除敏感性（ON 均值 2351.1 ms、带外 56.7%）；§2 新增 OFF 二进制口径（3536556A vs 99AF2FC8）与 pair 剔除口径两条；§3 node 0 删除无证据成因猜测；§4 有效并行度改写为『执行器记账口径下执行链≈单线程』+ inline_intraop=false/intraop_subtask_scope(0)/裁定 C 限定，末尾补逐秒形状段；§5 结论加同限定；§6 on_cpu_3 0.89%→0.90%、补 GPU frame_segments 首现归臂混臂注；§7.1 加 OFF 均值混二进制注；§7.2 表新增 V1 e2e 列并注明 lat_over_v1=v3.e2e/v1.e2e（0.646 分母 302.866，误用 frame 272.399 得 0.718）；§8 改为 DX12 方向门 0.085×、删除『DX12 带内』、注明 1.5–1.0s/3.08s 不适用 DX12；§9 item1 删除池占用断言、item2 GPU 占比改 8.96/6.97/6.90=22.8%（来源 on_gpu_1）；§10.3 改判方案描述偏差、§10.4 帧号口径、§10.5/6 补项；§11 ON run 数 5→6、GPU 表来源同步
- old/t5_logs/T5_tables/op_table_gpu_manual.csv — 重算：仅 on_gpu_1 V3-manual 实测帧 3–5（frame 3,4,5），首行 # source 注释；pct=100*wall_mean/Σwall_mean(37 节点)=185.404 ms；37 行合计 pct=100.000
- old/t5_logs/T5_tables/op_by_opkey_gpu.csv — 同步重算：c2f 40.965%、conv2d 16.158%、detect_head 15.273%、batch_norm 8.9588%、silu 6.9717%、concat 6.8956%、sppf 3.291%、upsample 1.487%；bn+silu+concat=22.826%

## 关键决策
- 必改1 落点 §8：DX12 195.688/2309.5=0.0847→0.085× 满足『不慢于同阶段 CPU』方向门；1.5–1.0 s 是 CPU 阶段带、3.08 s 不是 DX12 基线；CPU 行保留『带外（高出下沿 54%）』
- 必改2 落点 §9 item1/§4/§5/§8：只保留『执行单元核时≈帧时 ⇒ 执行器记账口径下执行链≈单线程』并绑定 inline_intraop 缺省 false ⇒ intraop_subtask_scope(0) ⇒ 算子内并行闸门关；明确本层不能观测算子内部线程、不涉及池占用率（裁定 C）
- 必改3 落点 §7.2：表加 V1 frame/e2e 两列；lat_over_v1=v3.e2e_p50/v1.e2e_p50（V3 e2e==frame），0.646 分母=302.866；frame 分母 0.718 为错误口径，两者不得混比
- 建议4：GPU 占比改用 on_gpu_1 干净实测帧（V3-manual frame 3–5，剔 2 个 warmup；该 run 配置 3 实测帧 × 2 臂），分母=Σwall 185.404 ms，与 CPU 的 frame_p50 分母只作量级比较
- 建议5/6：OFF 均值 2347.7 披露混两个 OFF 二进制（同体积 3,957,760 B）；污染剔除披露『挑臂不挑窗』并给整窗剔除敏感性（2351.1 ms/56.7%、pair1=1.0089）
- 建议7/8/9/10：帧号表述按 37×7×2 修正；§6 0.90%、§11 6 run、§1 交叉引用 §7.1；node 0 成因未取证；逐秒形状只作形状证据、1 s 粒度无法证实/证伪『深 V』

## 验证方式与结果
只读复算全部通过：ON 均值 2309.5152 / OFF 2347.6870；pair 1.008883 / 0.943602 / 均值 0.976243；CPU 带外 53.97%；整窗剔除 ON 2351.12（56.7%）；DX12/CPU 0.0847（11.80×）；on_cpu_3 20.90/2323.14=0.8996%；typeperf 分档 11/305/194/36（546 样本，2.0/55.9/35.5/6.6%）；GPU 干净表 8.9588+6.9717+6.8956=22.826%，37 行 pct 合计 100.000、Σwall 185.404；各 run frame 列 7 值、每帧 74 行、518 行已核；e2e 比值 0.914/0.621/0.646/0.656/0.666/0.594 由 console.log [BENCH-V3-GPU-RATIO] 与 [BENCH-MED] 复现；CPU 表 §3 前几行与 op_table_cpu_manual.csv 一致；D 项行号已 grep 核实（test_v3_profile_layer.cpp:474/:543/:592，profile_layer.cpp:448）。

## 未完成项
- 3 条必改已全部闭环，建议改 4–10 已逐条落实；无遗留文本修改
- 未补 [v3-profile][row]/[frame]/[gate] 控制台行（父会话裁定为方案描述偏差，不补实现、不改代码）
- 未重跑 bench、未构建（本轮约束）

## 遗留风险
- GPU 干净表按 bench 臂序认定 V3-manual=profile frame 1–5（frame 1–2 与 6–7 的 warmup 偏慢形态支持该认定），profile 本身无臂标记；若臂序假设有误，占比会小幅变化（两臂量级相近），结论方向不变
- node 0 wall=0.000 ms 成因仍未取证；『深 V』逐秒形状为 1 s 粒度、未与帧边界对齐，无法证实/证伪
- §6 的 frame_segments_gpu.csv 与表内 GPU 行仍是两臂 10 帧混合均值（脚本首现归臂对 GPU 失效），本轮只加注未重算（不在重算授权内）
- 旧 GPU 混合表已被替换；若父会话/他处文本曾引用旧占比（45.4/8.1/20.0 等），需以本报告 §9/§11 的新数字为准

## 下一步建议
父会话：①确认本修复轮文本修订并安排修复审查轮（或直接采信）；②按裁定修改方案 §6 前置条件 4 的措辞；③随后进入开发手册同步（executor.md / gpu_backend.md / parity.md）。

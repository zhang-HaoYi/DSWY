# T5-manual-sync-质量轮

生成时间：2026-11-22T06:49:26.000Z
> 会话：s-988d25d5b8

## 本轮目标
只读复核 T5 手册同步轮三份 doc（executor.md 新增 §10.1/§10.2+两处时效限定、gpu_backend.md 新增 §9.3+§10 两条、parity.md 新增 §5.1+§8 一段+§10 两条）：数字真源一致性、裁定 C/D 口径合规、两项待裁定不越界、事实出处、与既有内容不矛盾、改动面与可读性。判定 PASS（无阻断缺陷），另记 4 条建议 + 1 条记录性偏差。

## 变更文件
- （无——只读轮：未改任何文件、未构建、未跑 bench；只在 %TEMP% 读日志）

## 关键决策
- 判定=**PASS**（数字、口径、待裁定边界、出处、矛盾面、改动面全部通过；无阻断缺陷）
- 建议 S1：executor.md §10.2「DX12 195.7 ms = CPU 的 0.085×」未内联「跨设备/非同设备加速/非同窗」限定（gpu_backend §9.3 三点限定齐全）——建议补一句或显式指向 §9.3 的限定
- 建议 S2：executor.md §10.1 timeline bullet 只写「恒 []+0 调用者+GPU 侧证据只有 frame_ms/downloads」，缺「不能判断在算还是在等」字样（语义等价、非硬伤）
- 建议 S3：parity.md §5.1「改动面恰 4 文件」照抄方案 §8.1，但 T4 实际改 5 文件——实现轮还同步了 docs/…/core/intraop_scheduler.md §5.1（该文件确有「T4（conv 十六列对齐）变更」段）；建议父会话确认口径后补注（或注明该 4 文件为修复轮口径）
- 建议 S4：gpu_backend §9.3 标题「T3 bench V3 GPU 臂与 T5 单帧取证（2026-11-22，第 3 棒）」把 T3（build/d1v3_logs/t3_final_gpu.out mtime 2026-11-21 20:25、T1-T3 质量轮 2026-11-21）= 第 1 棒批次与 T5（11-22 第 3 棒）合标，建议标题注明批次
- 记录 R1：parity.md §8「通道仍缺的条件」把禁区从「不得改 v1 数值内核或 operators/**」改为「…的数值口径来硬凑」，语义收窄（与 T4 授权的块界改动一致，非越界），但属对既有条文的修改，建议进方案 §7 偏差台账

## 验证方式与结果
方法：逐文件 git diff；数字真源=old/t5_logs/T5_evidence.md、old/t5_logs/runs/{on,off}_gpu_1/console.log、build/d1v3_logs/t3_final_gpu*.out、T4 三个检查点（实现/质量/修复轮）+ 检查点 s-1b1f63cca7__T1-T3-qa-round、方案 §4.1/§6/§8.1；代码侧核 profile_switch.h:18、bench:145/:1690、gpu_executor.h:46、test_v3_profile_layer.cpp:474/:543/:592、executor.h:90-96、run_v3_round_gpu。①数字（抽 26 项全中）：c2f 73.2%/1691.5ms、前三 11.25+10.24+10.09=31.6%、BN 17.9%/412.6ms（5×72-78+2×18）、sppf 4.2%/96.9、detect_head 4.1%/94.9、pool conv2d 0.49%/11.2ms、inline 99.5%（2314.1/2325.3）、有效并行度 0.9957-0.9999、帧分段 99.1-99.5%、观察者效应 1.0089/0.9436/0.9762/6.6%、CPU 2309.5（2184.7-2420.5）带外 54%、V3/V1 0.98-1.03、DX12 195.688/592.134、0.646/0.666/0.914、e2e 302.866 与 frame 272.399→0.718、GPU 37/0/0、32/5（累计 96/15）、downloads 37、H2D 8,410,112/D2H 69,145,600、GPU 未计入 <0.4%（99.6%）、0.35 GB/s、V2 293.258/261.379、T4 54 次/32/16/0.000/非逐位 0/6 形状→9 字形、441/25/81（tail 段块 12-15、81 末块 1 列）、83 松 49 紧、D0F75D01…、三 plan_hash（dc1972e3b1876bbb / bb0067336ec62d80+00d2fec441a14819+nodes=37 / 5952f002b21f1ab6+1d023c569bc19417）、64ABF55B…、160 批次 input_hw=160+gpu_nodes=111/3 帧、200 帧 7400=200×37、518 行=37×7×2、13/6 字段。②口径：全文无「池未被用满/池只用 1 核」断言（仅裁定 C 禁令式引用）；timeline 三处均为「恒 []+0 调用者」（gpu_backend ×2 三要素齐全；executor §10.1 缺第三句→S2）；0.085× 在 gpu_backend 有 ①②③ 三点限定、CPU 带只套 CPU（→S1 仅缺 executor 内联注）。③待裁定：三处均「缺省仍 false、待用户裁定」；executor.h:90-95 = T4 前结论+T4 后 conv 侧障碍已移除+全链路复验未做+待裁定后再改；无「已翻 true/已修复」；executor.h:96 实测仍 false、:93 仍「1~3 ULP」。④出处：[row]/[frame]/[gate] 仅 test_v3_profile_layer.cpp :474/:543/:592（实读三行命中），bench 只有 profile_layer.cpp:448 stderr 行（console.err.log 实测 `[v3-profile] rows=518 frames=14 csv=ok frames_csv=ok json=ok -> v3_profile.json`）；compare_per_node=false 硬编码（bench:1690，缺省 true 见 gpu_executor.h:46）；device="dx12" 自证（on_gpu_1 console.log 第 64/65/71 行逐字命中）；无 GPU⇒SKIP+77 不静默退化 ✓。⑤不矛盾：executor §3.1 与历史 A/B 表原结论+数字全保留、只加时效限定；parity §8 三次观测行与 T4 前归因段原样；gpu §9.1/§11.5 只行尾追加指向 §9.3、未删原文（diff 2 删除均为 1:1 措辞替换）。⑥改动面：三份 doc 于 14:42 定稿，v3/ 其余 md 最新 11-21 15:42，未动；章节序号与 TOC 未变（TOC 只列 h2，新节为 h3）；相对链接 ./parity.md ./executor.md ./gpu_backend.md ../core/intraop_scheduler.md ../operators/conv2d_operator.md ./compile.md ./registry.md 全部存在；doc SHA256：executor 1F763CFD…1A8E3 / gpu 434F38CC…1FCC / parity 44510517…4C05。⑦风格：与既有粗体标签+表+括号溯源一致，无未取证数字，待裁定未写成已决。旁证：本会话窗口内新出现 old/t5_ab_logs/（14:46，ab0_1）属并行进程，非本同步轮；examples/CMakeLists.txt 的 M 为既有改动（Vulkan 补链+数据集标注）。

## 未完成项
- 4 条建议（S1 0.085× 内联限定、S2 timeline 第三句、S3 改动面 5 文件、S4 §9.3 标题批次）未改——本轮只读，由父会话决定是否吸收
- 记录性偏差 R1（parity §8 禁区措辞收窄）未进方案 §7 偏差台账
- 两项用户裁定仍挂账：inline_intraop 缺省是否翻 true；executor.h:90-95「1~3 ULP」是否更新

## 遗留风险
- executor.md §10.2 与 gpu_backend §9.3 对 0.085× 的限定强度不一致，将来单独引用 executor.md 那一句可能被读成同设备加速
- «改动面恰 4 文件» 若被后续轮次当事实复核，会与 T4 实现轮检查点（含 core/intraop_scheduler.md）对不上
- 本轮只审数字与口径，未复跑任何门；T5 报告本身的无干净窗结论仍依赖原 A/B 抽样深度

## 下一步建议
父会话：①按需吸收 S1-S4（都属一句话级；S1/S3 建议吸收）；②R1 记入方案 §7 偏差台账；③两项待用户裁定保持不变、不得由子代理改 executor.h 或 inline_intraop 缺省；④若判 T5 收尾，再走本任务收尾询问。

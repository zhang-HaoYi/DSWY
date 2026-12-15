# T5-manual-sync-gpu-实现轮

生成时间：2026-11-22T06:42:32.480Z
> 会话：s-988d25d5b8

## 本轮目标
开发手册同步（gpu_backend.md）：把 T3 的 bench V3 GPU 臂接线与 T5 的 DX12 单帧取证按既有风格写入 §9.3，并在 §10 补两条待裁定；不改代码/不构建/不跑 bench。

## 变更文件
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:364-402 — 新增 §9.3「T3 bench V3 GPU 臂与 T5 单帧取证（2026-11-22，第 3 棒）」：T3 接线（--device rhi ⇒ GpuExecSession、compare_per_node=false 硬编码、臂名不变、[BENCH-ARM-STATE] device="dx12" 自证、无 GPU ⇒ 77/SKIP 不静默退化）+ T5 实测表（gpu_nodes=37/帧、cpu=0、fallback=0；single/multi=32/5；downloads=37/帧、frame_uploads=0；H2D 8,410,112 B / D2H 69,145,600 B；V3-manual frame p50 195.688 ms 干净窗 / 592.134 ms 污染窗）+ 同窗比值口径（v3manual_lat_over_v1=0.646–0.666、OFF 0.914；公式 v3.e2e/v1.e2e，e2e 与 frame 不得混比）+ 与 V2 两方向 + 跨设备 0.085× + 裁定 D 证据边界（timeline 恒 []）+ 下一步建议（张量驻留/帧末一次取回）+ 160/640 存在性关系
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:415-416 — §10 新增第 8/9 行：GPU 逐节点同步/下载固定开销未用时间轴证实 + downloads 语义需与 T2/§7 对齐；V3 GPU 与 V2 GPU 相对快慢在 3 帧/污染窗下不可判定
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:346 — §9.1「V3 臂恒 CPU」bullet 尾部追加一句「2026-11-22 已关闭（T3 补上 V3 GPU 臂，见 §9.3）；本行保留为 2026-11-21 批次实测记录」，避免与 §9.3 自相矛盾（原记录未删）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:529 — §11.5「V3 GPU 臂缺 ⇒ 挂账第 10 条」追加「2026-11-22 已由 T3 关闭，见 §9.3」

## 关键决策
- §9.1 与 §11.5 的「V3 GPU 臂缺」都是历史批次记录，未删除原文，只在行尾追加关闭说明并指向 §9.3 —— 手册既要保 2026-11-21 批次可追溯，又不能与新增 §9.3 矛盾
- 同窗比值只写 e2e 口径（0.646–0.666），并在正文写明公式 v3.e2e_p50/v1.e2e_p50、e2e!=frame，因 v3manual_lat_over_v1 的分母不是 V1 frame（272.399），混比会得出 0.718 的错误读数
- V2 对比用 [BENCH-MED] 的 frame p50（293.258/261.379 vs 195.688/272.539）而非任何跨臂比值，且明确两条方向并存、样本仅 3 帧 ⇒ 只登记为「不可判定」，不排优劣
- 0.085× 一律写成跨设备比值并同时否认同设备加速与同窗 A/B，防止把 DX12 对 CPU 的比值当加速结论

## 验证方式与结果
只改 1 个文件：git diff --numstat = 44 插入 / 2 删除（2 删除为上述两处 1:1 措辞替换，无内容删除）；未改代码/CMake/其它文档、未构建、未跑 bench。数字逐字来源已核：195.688/592.134/8,410,112/69,145,600/37/32/5/0.646-0.666/0.914/2309.5 取自 old/t5_logs/T5_evidence.md §7.1/§7.2/§8；V2 frame p50 293.258(on_gpu_1) 与 261.379(off_gpu_1)、V3 272.539 取自 old/t5_logs/runs/{on,off}_gpu_1/console.log 的 [BENCH-MED] 行；[BENCH-ARM-STATE] device="dx12"、[BENCH-V3-GPU-CFG] compare_per_node=0、[BENCH-V3-GPU-COUNT] 取自同文件第 64/65/71 行；T3 160 批次（input_hw=160、gpu_nodes=111/3 帧）取自 build/d1v3_logs/t3_final_gpu.out 与 t3_final_gpu_r3.out；gpu_nodes=7400=200×37 取自 docs/compose/checkpoints/s-1b1f63cca7/s-1b1f63cca7__T1-T3-qa-round-质量轮.md:18。复读复核：timeline 一律写「恒 []、0 调用者、不能判断在算还是在等」，无任何「时间轴可用」表述；0.085× 明确标注为跨设备比值、不是同设备加速比也非同窗 A/B，并声明 1.5–1.0 s 是 CPU 阶段带、3.08 s 不是 DX12 基线；未改章节序号与目录（TOC 只列到一级，9.3 为既有 9.1/9.2 同层级追加）；文件行尾仍为纯 LF（532 行，CRLF=0，无混行尾）。

## 未完成项
（无）

## 遗留风险
- §10 第 8 行要求「downloads 的语义是否每节点取回中间张量」再确认 —— 本条是推断未证实项，若 T2 字段语义不同，「中间张量驻留/帧末一次取回」的收益预估需重算
- §9.3 的 160 批次证据来自 build/d1v3_logs（T3 实现轮日志），该目录不进版本库，日志若被清理则行内引用不可复核；关键数字已同时锚在 T5_evidence.md 与检查点文件里
- T5 报告的窗口质量（on_gpu_2 20–48% 背景负载、off_gpu_1 无 profile）只在 3 帧样本上成立，§9.3 已把该条登记为不可判定，后续不得被引作「V3 不慢于 V2」的正面结论

## 下一步建议
质量轮复核 §9.3 的数字与口径（尤其 e2e/frame 不得混比、0.085× 跨设备限定、timeline 不可用），复核 §9.1/§11.5 两处行尾追加是否越界；之后与 executor.md/parity.md 的同步轮合并验收。

# T6-docs-and-batch-质量轮

生成时间：2026-11-22T10:23:05.613Z
> 会话：s-988d25d5b8

## 本轮目标
只读验收 A：docs-final 6 文件（executor.h + 5 手册）的数字/限定/5 文件表/链接/改动面；B：gpu-batch M2 负结果（位级、p50 比值、fp16 flush 归因、RAII、探针残留、默认关闭零变化、文档缺口）。

## 变更文件
- （无）只读轮：未改任何文件、未构建；仅复跑既有 test_gpu_parity_fallback.exe（含 MYLIB_V3_GPU_BATCH=1 变体），日志留在进程输出，不落盘

## 关键决策
- A 判 FAIL（仅文档）：5 文件表与全部核心数字成立，但 parity.md:143 的“文件 2/3/5”与文件 3 的 16/0 证据冲突；190–205 与 AB2 全距不一致。
- B 判 PASS（代码/测试/默认关闭零行为变化）：独立复跑 [BATCH-D1] 全绿；负结果方向可信，但精确倍数与子批读数不具验收强度。

## 验证方式与结果
A: 6 文件 diff 合计 +396/−36 与检查点一致，mtime 17:45–17:50；executor.h 仅注释、bool inline_intraop=false 未动。数字逐字：2309.5→276.224/274.262、0.681/0.703、37→1、69,145,600→4,838,400、2115 行 0 差异、1771.7→17.7、显存 507.15/503.47 与 503.52/503.12；2309.5/1~3 ULP/37 次/帧/0.085× 均带历史或跨设备限定。S3：5 文件表成立（方案 §8.1“恰4文件”漏 intraop_scheduler.md；T4 检查点 7 条=5 文件；intraop_scheduler.md 的 312 行 diff 以 T2/T8 为主，T4 的 §5.1 行+说明段确在第 7 条）。必修：parity.md:143 把文件 3 也写成“diff 远大于 T4 贡献”，但文件 3 现为 16/0，恰等于 T4 修复轮全部贡献。建议修：executor.md:290“约 190–205 ms”仅见于检查点，AB2 实测 i=1 manual 四跑 185.0/199.4/206.2/238.4、中位 202.8，报告无 190–205 区间。轻：mirror_failure_nodes 文档只写“回退前物化失败”，实现三处计入（调 GPU 前保守物化/回退前/收输出）；§8 引“本页 §4 新增 T9_INLINE_INTRAOP_HW”而 §4 未列该 env。B: 日志复算 p50 = off1 213.673/182.934、on1 434.740/424.192、off2 387.223/389.296、on2 738.880/796.668 ⇒ on/off 2.034/2.319（窗口 A）、1.908/2.046（窗口 B）；窗口 CPU 均值 33.3/33.5/33.1/29.9%，off2 p95 2121/2643 ms、on2 2052/2390 ms ⇒ 窗口 B 强干扰，比值只支持“约 2×/方向”。独立复跑 test_gpu_parity_fallback（exe 18:04:37）：[BATCH-D1] fp32 off 37/1/0/0、on 37/1/1/1/0、memcmp=0；fp16 off/on 36/3、on flushes=3、memcmp=0；exit 0 ALL PASSED。fp16 flushes=3 = detect_head 的 3 个输入镜像（批内各 1 次下载；outputs 在 end_batch_submit 之后下载不计 flush）⇒ 非拆批；REPORT.md“2 输入+1 输出”应改为“3 输入”。RAII：run_frame 批创建后所有 return 均为 failure，frame_batch 析构兜底；显式 submit 先清 active；end_batch_submit 提交失败会置 batch_active=false（compute_shader.h:1176-1181）；无 V3R1016/多帧早退注入用例，D4 单帧在 batch env 下 PASS。默认 false：分支仅 batch_effective_ 门控；off 臂 COUNT/LAZY 与 M1 fix_lazy1/2 一致（downloads=10/deferred=360/lazy_mirror=0），[BENCH-V3-GPU-BATCH] calls=0/flushes=0 ⇒ 零行为变化。探针：源码/调试打印零残留（仅 REPORT.md 提 DBG-BATCH）；但 runs/dbg_on|dbg2|dbg3|dbg4 为空目录，子批 157–168 ms 与根因表无原始日志；0.85–0.93× 无直接复算出处（off 表 162–230 ⇒ 0.68–1.04），属探索性推断。文档缺口：V3R1016 未登记；gpu_backend 未记 MYLIB_V3_GPU_BATCH/[BENCH-V3-GPU-BATCH]/batch.flushes/负结果/子批；§9.3/§11.6 仍写“命令批未做”。另：MYLIB_V3_GPU_BATCH=1 下 LAZY-D1/D3 FAIL（hard_failures=2），BATCH-D1 SKIP，测试未隔离该 env。

## 未完成项
- A 文档必修：parity.md:143“文件 2/3/5”→文件 2/5；executor.md:290 的 190–205 改报告口径；mirror_failure_nodes 定义扩到三处（轻）。
- B 报告必修：REPORT.md 的 fp16 flush 归因改为 3 个输入镜像；0.85–0.93× 标注为探针推断（或删去精确比值）。
- B 文档必修：V3R1016 进 executor.h/executor.md §9 错误码表；gpu_backend.md 补 batch 负结果、子批结论、MYLIB_V3_GPU_BATCH/[BENCH-V3-GPU-BATCH]/batch.flushes，并删/改“命令批未做”。

## 遗留风险
- 窗口 B 两臂 p95 均 >2s、off 臂 p50 跨窗 213→387（1.8×）⇒ 2× 只能作方向性结论。
- 子批 K=4 的 157–168 ms/0.85–0.93× 无原始探针日志，且非同一窗口 A/B，不能当验收数据。
- V3R1016（帧末批提交失败）与多帧早退无注入用例；RAII 仅代码走查 + D4 单帧。
- 测试环境隔离：MYLIB_V3_GPU_BATCH=1 时 LAZY-D1/D3 会误 FAIL（BATCH-D1 已 SKIP）。
- 计划 §8.1 仍写“T4 恰 4 文件”，手册已更正但方案未勘误，交接时易再误引。

## 下一步建议
父会话裁定：A 走下一文档轮修 2–3 处；B 的 M2 负结果已可定稿（代码 PASS），文档随下一文档轮补；子批 K=4 若继续需独立设计轮（先保留探针日志、做同窗 A/B 与位级门），V3R1016 补失败注入用例。

# T10-t10-4-benchdoc-实现轮

生成时间：2026-11-21T07:12:49.470Z
> 会话：s-9d0c736af4

## 本轮目标
性能证据回填：把 T10.4 第 3 部分（两干净窗 bench + 显存三路）的实测数字与 V3 GPU 口径限制回填方案 §6/§8/§10 与手册 gpu_backend.md §7/§9.1，并只读取证「V3 探针无帧耗时、bench 的 run_v3_round 恒 CPU」。只改 docs/**，不改源码/CMake。

## 变更文件
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §6 T10.4 标题加「第 1/2/3 部分已完成 2026-11-21」；显存门勾选、GPU 相对门标「部分达成」；新增「第 3 部分已完成」块（作废窗 W1/W1b+重做 2 次、W2/W3 两干净窗 16 行三臂表 fps/e2e_p50/p95（64 格逐格与 summary 交叉核对 0 差）、同窗相对值、退出码、[BENCH-ENV] 两行原文、口径缺口、显存三路原行与 4.2×/3.9×、V3 无 GPU 臂与探针无耗时取证）；§8 追加 3 条口径限制；§10-1/§10-4 状态更新 + 挂账新增 10「bench 补 V3 GPU 臂」/11「[BENCH-ENV] 补电源方案与真实 NVIDIA 驱动」
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — §7 几何行补两帧 15.6 MB、新增 §7.1「显存三路实测落盘」（原行 + 三路表 + 倍率 4.2×/3.9× + peak_bytes=0 红线，合并重复的预算口径段）；§9.1 标题扩为第 1/2/3 部分，运行目录段补 bench_inference_v1v2 同一约束，新增第 3 部分段（命令/作废窗表/两干净窗结论/退出码/[BENCH-ENV] 两行原文/口径缺口）；§10 第 1、4 行状态更新；§11.5 「仍待办」①② 关闭并转挂账
- 只运行既有 exe 取证（t10_3_gpu_exec.exe both，输出 build/t10_4_benchdoc_v3probe.out）；未改源码/CMake/阈值，未改 parity.md

## 关键决策
- 「探针不打印帧耗时」以源码（无 chrono/计时）+ 实跑输出双证据写死，不把 stale exe 的 FAILED 判定当证据
- V3 GPU 口径写死为「bench 给不出 V3 GPU 相对值」，门标部分达成而非勾选，并转挂账而不是改阈值/加门
- 新增锚点一律写全相对路径（裸 :NNN 会被 check_anchors 判 MISMATCH），故第 375/394/355–357 行改用「同文件第 N 行」表述
- checkpoint name 用 t10-4-benchdoc（而非 t10-4-bench），避免覆盖 bench 子代理的 T10-t10-4-bench-实现轮.md 事实源

## 验证方式与结果
"V3 GPU 口径：t10_3_gpu_exec.cpp 无 <chrono>、无 elapsed/计时输出（全量 grep chrono|steady_clock|elapsed|ms 0 命中）；实跑 build\\tests\\Release\\neural_network\\t10_3_gpu_exec.exe both（245 行、exit 2）确认无任何耗时字段；该 exe mtime 2026-11-20 22:18 且按旧 ULP 硬门判 fails=37(ONNX)/34(JSON)（max_abs 全 ≤1e-4、最差 5.0e-5，仅 ulp 832–2848>256）⇒ 数值与判定不作证据，只用「无耗时输出」。bench 硬编码：tests/ai/neural_network/bench_inference_v1v2.cpp:1411 = printf(\"[BENCH-ARM-STATE] ... device=\\\"CPU\\\"\"）；git grep GpuExecSession 在 bench 内 0 命中（exit 1）；V3 执行体为 v3run::Session。锚点：check_anchors.ps1 三页全 PASS —— 方案 SCALE=296 OK=296 MISMATCH=0 NOTFOUND=0 EMPTY=0、gpu_backend SCALE=83 OK=83、parity SCALE=46 OK=46。数字交叉核对：脚本解析 build/t10_4_bench_summary.txt 的 W2/W3 逐臂行，与方案文档 16 行 × 4 列 = 64 个单元格逐一比对 mismatches=0。git status --porcelain 与开工基线同（117 行，两文件均为既有 ?? 未跟踪），除这两份 docs 外无仓库文件被改（mtime 核查：parity.md 仍 13:51:13，未触碰）。"

## 未完成项
- V3 的 GPU 相对 CPU 值仍缺（bench 无 V3 GPU 臂）—— 已挂账 §10-10，需另立方案把 run_v3_round 接 GpuExecSession
- [BENCH-ENV] 仍无电源方案字段、driver 仍取到 DXGI 首适配器（unknown(AMD Radeon(TM) 610M)）—— 挂账 §10-11
- 两干净窗协议细目（时长/重复次数/进程黑名单）仍未定稿（§10-4）

## 遗留风险
- 两干净窗数字的噪声带：V2 real 吞吐 W2 15.6 vs W3 17.9 fps（14%），≥2.5× 门落在 2.29–2.57 之间摆动 —— 文档已如实标「既有 V2 漂移带」，未据此改阈值
- bench 的 V3 臂恒 CPU ⇒ 任何引用本 bench 讲「V3 GPU 快/慢」的说法都会错，手册已在 §9.1 与本轮方案 §8 双处写死限制
- W1b 的「1.8–2.1×」沿用 build/t10_4_bench_env.txt 的表述（该文件为唯一事实源），未另算

## 下一步建议
lead 收口：门「两干净窗 GPU 相对 CPU 指标落盘」按「部分达成」决定是否接受（V1/V2 已落盘、V3 缺臂）；两条新挂账是否立项由用户裁定。若要求 V3 GPU 相对值，需先做「bench 补 V3 GPU 臂」。

# T6-gpu-lazy-mirror-质量轮

生成时间：2026-11-22T09:21:36.105Z
> 会话：s-988d25d5b8

## 本轮目标
只读独立验收 T6 M1 惰性 CPU 镜像（gpu_executor.cpp/.h + test_gpu_parity_fallback.cpp 的 [LAZY-*]）：双态就绪/别名守卫/回退前物化/V3R1015/白名单/计数口径/位级与回归/改动面/性能证据。

## 变更文件
- 未修改任何文件（仅删除了复核时临时生成的 old/t6_gpu_lazy/round.diff，恢复原状）
- 复核范围：src/AI/neural_network/v3/run/gpu_executor.cpp、include/AI/neural_network/v3/run/gpu_executor.h、tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp（append 段）
- 独立重跑（只读测试）：test_gpu_parity_fallback.exe（EXIT=0）、test_v3_acceptance.exe --device dx12（EXIT=0），输出落在 %TEMP%\t6lazy_qa
- 对照旧证据：old/t6_gpu_lazy/runs/{eager*,lazy*,regress}、old/t5_logs/T5_evidence.md、old/t6_gpu_design/GPU_FUSION_DESIGN.md

## 关键决策
- 判定：PASS（代码正确性与位级证据成立，独立性已由重跑加强）；文档/错误码登记不通过，属必修但非代码正确性阻塞
- 白名单审计抽检通过：13 键与注册名一致（含 _channel_slice/_elementwise_add），conv2d/batch_norm/silu/upsample/max_pool2d/detect_head/c2f/concat/sppf/conv_bn_silu/channel_slice 的 GPU 成功路径均不依赖 in.cpu；office D1 lazy_mirror=0 佐证 37 节点无一走保守 eager
- 性能只认比值：0.554–0.566（10 帧档）成立，但窗口受 30–72% CPU 争用（cpu.csv 实测均值 31–47%、eager1 峰值 100%），lazy 绝对 190 ms 仅与 T5 基线 195.7 ms 相当，不能宣称跨窗 1.7× 收益
- bench 可执行文件 mtime 16:56 早于最终源码 17:05（最终 gpu_executor.obj 17:07），性能 A/B 属最终编辑前一版执行器；office 0 回退下预期无差异，但严格口径需重跑

## 验证方式与结果
位级（独立重跑，非仅读日志）：[LAZY-D1] eager gpu_nodes=37/downloads=37/download_bytes=69145600，lazy downloads=1/4838400/deferred=36/lazy_mirror=0，outputs=1 bytes=4838400 memcmp=0；[LAZY-D2] lazy downloads=1/lazy_mirror=1/deferred=2/cpu_nodes=1，lazy_vs_fullcpu 与 lazy_vs_eager 均 memcmp=0；[LAZY-D3] routes pool=dx12 activation=dx12，lazy downloads=2/lazy_mirror=1/deferred=1，memcmp(fullcpu)=0/memcmp(eager)=0；ALL PASSED hard_failures=0，EXIT=0。回归：重跑 acceptance dx12 plan_hash=041c8bda42cf7007、compared=111、max_abs=4.959e-05（门 1e-4）、回退=0、EXIT=0；日志复核 test_gpu_parity_ops（PASS=43/FAIL=0/SKIP=1，ALL PASSED）、test_gpu_parity_fp16（ALL PASSED）、acceptance cpu（ALL PASSED）。plan_hash 六跑一致：eager1/lazy1/eager2/lazy2/eager3_f10/lazy3_f10 的 manual/onnx 共 12 行均 5952f002b21f1ab6 且 equal=1。性能复算（日志 p50）：0.470/0.412、0.462/0.801、0.566/0.554 与报告一致；惰性 3 帧 downloads 合计 3、eager 111，gpu_nodes=111、cpu_nodes=0、fallback=0。计数口径：downloads 定义未变（仍只在 ensure_cpu_mirror 成功后 ++）；download_bytes=g.size_bytes()（fp16 按 packed half 减半，download_from_gpu 不改 dtype）；eager 69145600 B 与 T5_evidence.md:208 / frame_segments_gpu.csv 逐字节一致。改动面：三文件 mtime 16:49:53/17:05:42/17:05:39；无引擎/算子/CMake 改动（>16:40 的 run_yolov8.cpp、model.h 属其它并发轮）。env 未设且 compare_per_node=false 时 lazy（bench/demo 均显式 false）；GpuExecOptions 缺省 compare_per_node=true ⇒ 缺省构造实际仍 eager。

## 未完成项
- 文档同步（必修）：executor.h 错误码表 + executor.md §9 补 V3R1015；gpu_backend.md 新增/补充惰性镜像章节（downloads 口径未变 37→1、eager_downloads/MYLIB_V3_GPU_EAGER、download_bytes/lazy_mirror_downloads/deferred_nodes/mirror_failure_nodes），并修正 §9.1/§11.4 仍写 37/帧的历史口径或标注为历史
- gpu_executor.h 引用的 gpu_backend.md §11.6 不存在（当前文档只到 §11.5）—— 建章节或改引用
- 代码加固（低危）：ensure_cpu_mirror 的幂等早退（cpu_ready && mirror_done）在 owner 校验之前、ensure_input_mirrors 仅凭 cpu_ready 跳过；若槽被 CPU 产出的新 value 覆盖且旧 value 仍被消费，会静默返回新 value 的字节而非 V3R1015（合法计划不可达，但与『owner 不符必响亮失败』的硬声称不符）
- mirror_failure_nodes 实际不可观测：run_frame 失败时 report 不返回，计数只存在于被丢弃的局部 report；设计要求的『单独计数』仅有错误消息可取证（头文件注释已承认，建议写进错误串或删除字段）
- 测试缺口：惰性轨道下的 GPU 失败/异常回退无直接用例（A1/A2/B 用 compare_per_node=true 强制 eager）；D2 只覆盖计划级 CPU 节点。建议补『懒性 + 强制 detect_head GPU 失败』一例
- 观测缺口：设计 §2.3 要求 [BENCH-V3-GPU-FRAME] 增 download_bytes 列，实际 bench 未改（BENCH-V3-GPU-COUNT 旧列未变、无新列）；D1 测试可提供字节证据，P2 补列
- 显存峰值未测（设计 2.3 风险表称『需实测确认』，2.4 验收门不含此条）；惰性不新增持有，预期不变但无实测
- 性能证据重跑：先在最终源码上重建 bench，再做 10 帧 eager→lazy A/B（同窗、只报比值）

## 遗留风险
- 别名守卫的早退顺序：合法计划下 invariant 成立（cpu_ready[s] ⇒ owner[s]==value），但『不合法/多分支别名计划 + CPU 产出覆盖』可静默错值；GpuExecSession 未做 alias 可达性校验（只有 run::Session 有 V3R1014）
- 惰性安全依赖『GPU 链产生方都 set_shape』：pool/upsample/concat 的形状后备在镜像缺席时走 cpu 或失败； audits 的产生方清单未列 conv_bn_silu，且无『形不成 shape 的产生方』用例
- 性能比值受窗口 CPU 争用污染（下载路径 CPU 驱动），不可作为无条件加速比；lazy 绝对帧时未优于 T5 基线
- V3R1015 未登记：新外部错误码只在消息里，工具/文档无法索引
- bench 旧二进制与最终源码的时间差使『性能证据对应当前 HEAD 工作树』不严格成立
- 显存峰值未验证（理论上不新增持有，但 37 槽驻留 + 帧内缓冲生命周期未实测）

## 下一步建议
按修复轮：①补 V3R1015 登记与 gpu_backend.md §11.6/口径同步、修正 §11.6 引用；②owner 校验移到幂等早退之前（并让 ensure_input_mirrors 也校验 owner）；③mirror_failure_nodes 暴露或删除；④bench 在最终源码上重链并重跑 10 帧 A/B（含 download_bytes 列）；⑤补惰性 GPU 失败/异常用例与显存峰值实测；⑥白名单按 M2 再扩（activation 先逐行审计成功路径）。

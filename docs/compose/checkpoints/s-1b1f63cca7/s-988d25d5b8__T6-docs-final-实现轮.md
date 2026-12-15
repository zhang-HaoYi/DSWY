# T6-docs-final-实现轮

生成时间：2026-11-22T09:51:12.513Z
> 会话：s-988d25d5b8

## 本轮目标
把 T6 的实测结果（BN 循环修复 / inline_intraop 640 位级门与 A/B / GPU 惰性 CPU 镜像 / demo latency+异步泵）、新错误码 V3R1015、口径变更与挂账的文档修正一次性落到开发手册与头注释（只改文档与头注释，不改行为代码/缺省/CMake）。

## 变更文件
- include/AI/neural_network/v3/run/executor.h:37-51 — 错误码表补 V3R1015（注明抛出方是 gpu_executor、不混入 gpu_fail_fallback_nodes、失败帧经 last_frame_mirror_failure_nodes() 取证）；:94-118 inline_intraop 注释重写（T4 列单元对齐→160/320/640 两臂 bit_equal=YES diff=0、640 parallel_calls 1~46 全>0、同窗 A/B 中位 0.681/0.703≈−30%、缺省仍 false=用户 2026-11-22 裁定、demo 显式开+latency 形态）。缺省值/结构体零改动。
- docs/开发手册/ai/neural_network/v3/executor.md — §9 补 V3R1015 行；§10.1 timeline 限制补 S2「不能判断在算还是在等」；§10.2 把 2309.5 ms 标为历史 T5 基线、V3/V1 与 0.085× 补时效/跨设备(S1)限定、候选 1/2/3 按 T6 更新；新增 §10.3（BN 修复 276 ms、intraop ~190–205 ms、640 位级门、A/B、demo 裁定、旧→新基线变更登记表五个口径列、⑥未解决项）；§3.1 与 §10 时效限定改为「T6 已补复验，缺省不翻是裁定」；§11 两处 T5 构成加批次注。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — 新建 §11.6 惰性 CPU 镜像（双态就绪/ensure_cpu_mirror/仅 outputs+eager 物化/回退前物化/13 键白名单 activation 保守 eager/downloads 37→1 与 download_bytes 69,145,600→4,838,400/新计数/eager_downloads+MYLIB_V3_GPU_EAGER/D1–D4 位级 memcmp=0/同窗比值 0.62–0.73/显存帧边界采样勘误/6 条局限）；§9.3 标题轮次混写(S4)拆读法、downloads/字节/195.688 标 T5 历史并指向 §11.6、下一步建议标「已由 T6 落地、命令批未做」、证据边界补「submit→wait 次数仍 37」；§11.2/§11.3 downloads 口径标注；§7 增 T6 帧边界采样勘误条；§10 挂账第 8 条部分关闭。
- docs/开发手册/ai/neural_network/v3/parity.md — §5.1 改动面(S3)由「恰 4 文件」更正为 5 文件逐条表（含 intraop_scheduler.md，并说明它是 T4 真改动、但该文件 diff 85/312 行主要来自 T2/T8，故不得用 diffstat 反推）；新增 §5.2 BN 重写位级证据（2115 条 [bn-hash] 排序多重集 0 差异、307/2115 行序不确定、训练态未验）；§8「T4 之后」改为 T6 已验收+两项仍未单独验收（pooling/concat/BN 逐算子、160 空过）；§10 第 2/3/11/12 条按裁定与 T6 结论改写。
- docs/开发手册/ai/neural_network/operators/batch_norm_operator.md — 新增 §5.7「推理归一化循环重写（T6）」：病根 O(C²·H·W)+每元素整数除/取模、改法与算式逐字不变、float_control 仅文件作用域（内联回成员函数会静默失效）、训练态未动、性能表 1771.7→17.7 ms/c2f 帧与 49.2→0.49 ms/单次、带宽 0.054→2.5966 GB/s、帧 2309.5 量级→276 ms、位级 2115 条 0 差异、残余风险 4 条；§4.2 处理流程加指向。
- docs/开发手册/ai/neural_network/v3/demo.md — §1/§3.1/§3 实测/§7.1/§10/§11 按 T6 裁定更新：CPU 臂 latency（max_inflight=1+latest+inline_intraop=true）+ V3CpuPipe 异步泵（主线程只采集/显示、worker 调 Session、丢最旧单槽、结果最新覆盖、框滞后≈1 帧推理耗时）、相机实测显示 25–30 fps vs 推理 ~2.5 fps、有限帧模式语义不变（5/5 交付、校验和 15/15）、D1-v3 的 3 帧在途形态保留为历史。

## 关键决策
（无）

## 验证方式与结果
开工：HEAD=82e522c1、git status --porcelain=132 行；6 个目标文件基线 SHA256 已记录（executor.h 421C6249…、executor.md 1F763CFD…、gpu_backend.md 434F38CC…、parity.md 44510517…、batch_norm_operator.md 08B2EC23…、demo.md E450529E…）。收工：git diff --stat 仅这 6 个文件（+396/−36：executor.md+120、gpu_backend.md+135、parity.md+61、batch_norm_operator.md+44、demo.md+36/−? 、executor.h+36）；未改任何 .cpp/CMake/tests/缺省（executor.h 只改注释，`bool inline_intraop = false` 逐字未动）。自查：V3R1015 在 executor.h 表 + executor.md §9 + gpu_backend §11.6 三处登记；交叉引用有效（executor.md §10.3↔parity §5.2/§8↔batch_norm §5.7↔gpu_backend §11.6↔demo §3.1，gpu_backend §5「用例局限」仍指 parity §12.6）；残留搜索 2309.5 / 37 次/帧 / 1~3 ULP / 0.085× 命中项均已带「历史/T5 基线/改造前/跨设备」限定，无「现状」性旧数字；数字逐字取自 old/t6_bn_logs/REPORT.md、old/t6_ab2_logs/AB2_report.md、old/t6_bit640/bit640_report.md、old/t6_gpu_lazy/REPORT.md + 修复轮日志（fix_eager1/2、fix_lazy1/2 的 vram/downloads 原行）与 %TEMP%/dsh-checkpoints/s-988d25d5b8 的 T6 检查点。未回滚/暂存/清理任何用户改动（dirty 由 132→135：新增 batch_norm_operator.md 的 M，其余为并行轮的既有脏项）。

## 未完成项
- 异步泵/惰性镜像均由并行子代理实现，本会话只同步文档；gpu_executor.{h,cpp}、test_gpu_parity_fallback.cpp、bench_inference_v1v2.cpp 在 17:45–17:47 被并行轮再次改写（非本会话），文档口径需在质量轮对其最终源码复核一次。
- 文档中如实保留了 5 项未取证/未做：融合整网阈值未测、GPU 时间轴 timeline 仍空、mirror_failure_nodes>0 无常驻用例、多 batch(N>1) BN 位级基线未做、inline_intraop 翻缺省的全量回归（用户已裁定不翻）。
- 160 档 intraop 位级通过仍是「空过」（parallel_calls=0），文档已明确不得写成「160 位级已验」。

## 遗留风险
（无）

## 下一步建议
交质量轮：①按最终源码复核 gpu_executor 口径（-LAZY 行字段、白名单 13 键、V3R1015 三条失败点）与文档一致；②复核 §10.3/§11.6 的旧→新表与来源文件逐项可查；③检查 S1/S2/S3/S4 四条是否真的闭合（0.085× 跨设备限定、timeline 不能判断在算还是在等、parity 改动面 5 文件、gpu_backend §9.3 标题轮次拆分）。

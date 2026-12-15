# T-A3-grain-attribute-实现轮

生成时间：2026-11-10T13:42:30.474Z

## 本轮目标
用可证观测面（拒绝原因 × 算子种类的计数矩阵）在真实 office 37 节点图上实测，裁决 reject_reason[grain] 到底由哪些算子产生，而不是靠推理争论；并给出 decisions/帧 的构成。

## 变更文件
- include/AI/neural_network/core/intraop_scheduler.h：intraop_sched_stats 新增 reject_reason_by_kind[9][3] 与 decisions_by_kind[3]（零初始化），附同源累加口径说明
- src/AI/neural_network/core/intraop_scheduler.cpp：sched_state 同步新增两字段；note_locked 在 decisions+=1 同点累加 decisions_by_kind，在 reject_reason[...] +=1 同条件累加矩阵格；run_intraop_decided 的 rejected_degraded 分支同样成对累加；get_intraop_sched_stats 纯拷贝；reset_intraop_sched_stats 一并清零
- examples/yolov8_demo/run_yolov8.cpp：V2 分支新增「决策归属 by_kind」与「reject_by_kind[i]（行和 vs reject_reason[i] 一致性）」打印；V1 分支一行未加
- tests/ai/neural_network/test_parallel_inference.cpp：新增 t15_continuation_reject_attribution（三档：interop=on @96 / interop=off @96 / interop=on @640），打印总量、逐帧增量、by_kind 决策归属、判据输入、拒绝矩阵，并断言矩阵行和恒等于一维账

## 关键决策
- 观测面只加计数、不改任何判据：本次 diff 未触碰 decide_intraop 的任何闸门/阈值，也未触碰 intraop_parallel.cpp（块执行器零 diff）
- 矩阵与一维账在同一处代码同一条件内成对累加（不是旁路推断），因此行和恒等于 reject_reason[r] 可作为「观测面无漏记」的自证判据，并已写成测试断言
- 新增用例跑三档：@96 两档（interop 开/关）用于分离「算子属性」与「线程归属」，@640 一档用于对齐 demo 的 k_input_size 口径 —— 尺寸会整体改变 grain 归属，只跑一档会得出片面结论
- 不用 demo 取数（交互菜单+真相机+GUI，本环境跑不了，且不许改造），改用 t13 已验证的同一份 37 节点配置经 ConfigParser 构造真实图

## 验证方式与结果
定向构建全通过（只 build 了 test_parallel_inference / test_intraop_scheduler / bench_inference_v1v2 / run_yolov8 四个 target，未做全量、未用 --clean-first）。test_parallel_inference 15/15 全绿（含既有 t9 位级对拍 memcmp_fail=0 与新增 t15）。test_intraop_scheduler 9/9 绿（多次运行，1 次命中既有 flaky 并已按要求记录、未改代码）。C1：git diff --numstat 确认 inference_engine.cpp 与 async_inference_engine.cpp 零 diff；t9_v1_v2_outputs_memcmp_identical 全绿 memcmp_fail=0。C2：bench 1825 行 tp_ratio >= 2.5 与 1831 行 lat_ratio <= 1.0 字面量未动（git diff 无相关命中）。时间戳：exe 均新于源（test_parallel_inference.exe 21:34:12 > 源 21:33:18；test_intraop_scheduler.exe 21:27:19 > intraop_scheduler.cpp 21:11:04；run_yolov8.exe 21:24:41 > run_yolov8.cpp 21:11:23；bench_inference_v1v2.exe 21:26:18）。矩阵自证：三档全部「行和 = reject_reason[r] 一致=是」「Σ reject_reason = rejected_calls 一致=是」「Σ decisions_by_kind = decisions 一致=是」。

## 未完成项
（无）

## 遗留风险
- demo 真机日志的 decisions=1404（18/帧）与本轮实测（≈72/帧）不在同一量级：本轮用 yolov8n-office-old_config.json（37 节点、operator_fusion=false、含 8 个 c2f 与 27 个 detect_head 内部 conv），而 demo 实际加载的模型可能走 ONNX 内嵌 mylib_config 回退或 yolov8n-office（该目录无 _config.json）。因此矩阵的算子归类可迁移，但绝对数字不可直接与 demo 的 252 对齐
- unit_cost / speedup / overhead 是滑窗实测值，受机器负载影响（本轮机器不空闲），故 grain 占拒绝总数的比例在 46%~68% 间波动；但「concat 恒为 0」「pooling 恒为 3/帧」这两个结构性结论在所有档、所有重复运行中完全稳定
- test_intraop_scheduler 的 three_ops_bit_exact_through_decision_path 是既有 flaky：本轮多次运行命中 1 次，失败断言固定为 :770 ops.parallel_calls>0 与 :771 ops.peak_blocks>=2（pooling 段并行未触发），与本轮改动无关（块执行器零 diff、位级对拍断言 :834 恒过）

## 下一步建议
若要把「grain 归属」结论从结构性（谁恒为 0 / 谁恒为 3/帧）推进到定量（grain 在各算子间如何分配），需先用 demo 实跑或 ONNX 回退路径确认它到底加载了哪份图；本轮只交付了结构性裁决与可复用的观测面。下一步可考虑修 overhead 拆分（本轮明确不做）。

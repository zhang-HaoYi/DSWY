# T6-demo-intraop-on-实现轮

生成时间：2026-11-22T08:37:51.860Z
> 会话：s-988d25d5b8

## 本轮目标
按用户 2026-11-22 裁定：不翻 SessionOptions::inline_intraop 缺省（保持 false），改由 yolov8 demo 的 CPU 臂显式打开 sopts.inline_intraop = true，并独立验证构建 + 冒烟 + 只看一行代码的改动边界。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:2885-2887 — CPU 臂 v3run::SessionOptions sopts 显式 inline_intraop=true（+3 行：2 行裁定依据注释 + 1 行赋值），唯一改动文件/唯一改动点
- grep 确认 demo 内 SessionOptions 实例只有 1 个（run_yolov8.cpp:2882，位于 run_v3_demo 的 CPU 臂 else 分支）；GPU 臂用 GpuExecOptions（executor.h:106 的同名字段），按裁定未动
- 未改 include/AI/neural_network/v3/run/executor.h 的缺省值（仍 inline_intraop=false，:96）、未改 src 执行器、未改 tests、未改 GPU 臂与其它文件

## 关键决策
- 最小改动落地：只加 demo 侧一行赋值 + 裁定依据注释，缺省语义与全局行为零变化
- 冒烟用 demo 自带 headless CLI（--v3 --frames 3，合成输入、不开相机/窗口），不据 GUI/相机臂

## 验证方式与结果
构建：cmake --build build --config Release --target run_yolov8 成功 → build\bin\Release\yolov8_demo\run_yolov8.exe（仅 C4244 既有警告，均来自 parser/onnx/onnx_proto.h 模板实例化，与本次改动无关）。冒烟1：run_yolov8.exe --help → exit 0，用法含 --v3/--engine/--model/--image/--frames/--conf（无 --device 开关）。冒烟2：run_yolov8.exe --v3 --frames 3 → exit 0；[V3 stats] 交付策略: delivery_policy=latest inline_policy=auto_single_frame inline_intraop=true max_inflight=3；节点/帧统计 submitted=3 completed=3 delivered=3 dropped=0 failed=0，节点块 dispatched=783 completed=783，nodes_inlined=0 inline_waits=0；3 帧帧耗时 1743.44/2349.47/2897.08ms，每帧「帧校验和 vs 台账基线 0x9427604722699381522 … 一致=是」（位级与基线一致）。冒烟3：--v3 --device cpu → exit 2「未知参数: --device」（demo CLI 无 --device，V3 CLI 臂恒为 CPU）。仓库纪律：git status --porcelain 126 行 → 127 行，Compare-Object 仅新增「 M examples/yolov8_demo/run_yolov8.cpp」，已有用户改动全部原样保留；未回滚/暂存/清理。

## 未完成项
- 父会话决定是否让 demo 真正吃到 inline_intraop（例如单帧延迟臂 max_inflight=1，或 inline_policy=always）——否则该开关在本 demo 仅为可证观测（stats 行 inline_intraop=true）
- 无改动前同机基线帧耗时（本会话只新增一行、且 nodes_inlined=0 ⇒ 判定不应有性能位移；未做回滚式 A/B 以遵守不回滚用户改动的约束）

## 遗留风险
- 效果面为空：demo CPU 臂为 max_inflight=3 + policy=latest + inline_policy=auto_single_frame，而 executor.cpp:435-437 决定 inline_mode_ 仅在 (always) 或 (auto_single_frame && max_inflight==1) 时成立 ⇒ 本臂 inline_mode_=false；实测 stats nodes_inlined=0 inline_waits=0，即 inline_intraop=true 在本 demo 分支不产生运行期效果（−30% A/B 需 max_inflight=1 或 inline_policy=always 才可复现）。本次未擅自改在途数/策略（超授权范围），留给父会话裁定
- GPU 臂 GpuExecOptions::inline_intraop 仍为缺省 false（T10.3 未纳入本次裁定）
- 注释引用 T6 门（bit_equal=YES、parallel_calls>0）与同窗 A/B −30% 来自父会话裁定记录，本会话未复跑 T6 测试

## 下一步建议
交父会话：确认 demo 是否需要在单帧延迟臂（max_inflight=1）或 always 策略下才体现该开关效果；若需要，另开最小改动任务。

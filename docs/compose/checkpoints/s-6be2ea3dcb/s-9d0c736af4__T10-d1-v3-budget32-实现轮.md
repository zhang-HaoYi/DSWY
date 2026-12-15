# T10-d1-v3-budget32-实现轮

生成时间：2026-11-21T03:43:45.889Z
> 会话：s-9d0c736af4

## 本轮目标
把 demo V3 编译预算从固定 4 改为运行期池核心线程数（本机 32），同步文档口径并出实测数（plan_hash/单帧/吞吐/新旧预算对比）。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp — 新增 v3_demo_thread_budget()（声明 :1775，定义放文件末尾 :3466 以不打乱既有 file:line 锚点）：取值链 pool.core_threads() → hardware_concurrency() → 4，clamp 1..64；编译处与启动日志改用该值，日志打 budget 实测值 + bitmap 语义 + 同池 core/max；usage/错误消息/基线比对措辞同步
- docs/开发手册/ai/neural_network/v3/demo.md — §2/§3/§3.1（item 3 口径重写）/§4.1/§10（复现口径 + 实测耗时）/§12/§13 同步新口径；demo plan_hash 实测改 3438dcde6ccf0240、041c8bda42cf7007 限定为 tests --threads 4 台账；补 bitmap blocks 语义；修一处 CMake 锚点 :2854→:2867
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §1 G7、§6 D1-v3 item 6/质量门/涉及范围、§9.4 命令② 同步新口径与实测新 plan_hash
- build/qa_perf_budget32/ — 原始日志（demo f1×4、f3×2、tests 采样 CSV、dx12/fp16、json）+ summary.md 汇总

## 关键决策
- 预算取值链 pool.core_threads() → hardware_concurrency() → 4，clamp 1..64（与 clamp_budget 同区间）
- 可复现口径改为「同机同池配置下可复现」；041c8bda42cf7007 降级为 tests --threads 4 台账，demo 不再断言
- 把 helper 定义放文件末尾 + 上置声明，避免 run_yolov8.cpp 行号位移破坏 demo.md/postprocess.md 的 file:line 锚点
- 不重建 tests 时先用旧 exe，但最终为同一口径重建 test_v3_acceptance 后再测

## 验证方式与结果
build：`cmake --build build --config Release --target run_yolov8` 成功（首轮 LNK1104 因并行会话占用 mylib_ai_network.lib，等窗后重试）；`--target test_v3_acceptance` 重建成功。实测（全程 msbuild/cl/link 前后计数 0，Turbo 电源）：demo --frames 1 单帧 3049.74/3050?/3081.04/3083.40/3196.36 ms（4 次中位 3082.22），plan_hash=3438dcde6ccf0240、bitmap_version=0dd58424a8453268、校验和 0x9427604722699381522 一致=是；--frames 3 p50 3653.13/3586.88、p95 4099.62/4022.58；tests 同目标 --threads 4 vs 32（各 5 次 f3 + 1 次 f1）：差值法单帧 3158 vs 3055.5 ms ≈1.03×，双双 ALL PASSED；线程 8/16 亦平；dx12 fp32 gpu_nodes=37/37 max_abs=4.959e-05、fp16 gpu_nodes=36/1 fp16_nodes=37（wall 13.4s 含 111 次逐节点对拍，非纯 GPU 延迟）；锚点 demo.md SCALE=56 OK=56 PASS、方案 SCALE=282 OK=282 PASS。

## 未完成项
- budget 提升后无提速的根因定位（是否 executor 块任务串行/嵌套 intraop 闸限制）未做
- 同窗口 demo budget=4 对照基线缺（需临时控制构建，未做）

## 遗留风险
- 实测显示 budget 4→32 对单帧几乎无提速（≈1.03×），与「conv 被压到 4 路」的预期不符 ⇒ 瓶颈不在 bitmap 列块并行上限，需另找（executor 块任务/intraop 嵌套闸/访存带宽等），本轮不作结论
- 缺少同窗口的 demo budget=4 对照（旧二进制已被覆盖），新旧对比只能用 tests 同目标同输入差值法；历史 demo budget=4 日志（5.2–7.4 s/帧）来自并行构建的忙窗，不可直接比
- 测量 exe 含并行会话未提交改动（rhi/vk/C8 已进库）的效应，非纯本改动差异
- JSON demo 那一次测量收尾时出现 3 个构建进程（t10-4-build），只取 plan_hash 不作耗时
- postprocess.md 锚点现 MISMATCH=12，均为并行会话改动导致的 CMakeLists/registry.h 行号位移，非本次改动引入，未修
- demo exe 为注释级改动前的构建产物（仅注释不同），行为一致

## 下一步建议
交质量轮复核：核对 plan_hash 3438dcde6ccf0240、校验和不变、锚点 PASS、日志目录 build/qa_perf_budget32/；如需追查无提速根因，另开一轮从 executor 块任务并发与 intraop 闸入手。

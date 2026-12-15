# T3-bench-gpu-arm-实现轮

生成时间：2026-11-21T12:27:11.671Z
> 会话：s-1b1f63cca7

## 本轮目标
bench_inference_v1v2 补 V3 GPU 臂：--device rhi 时 V3-manual/V3-ONNX 走 GpuExecSession，给出 V3 的 GPU 相对值（T10 挂账第 10 条），既有断言/阈值一行不动

## 变更文件
- tests/ai/neural_network/bench_inference_v1v2.cpp:82-84 — 新增 #include "AI/neural_network/v3/run/gpu_executor.h"（GpuExecSession 唯一新依赖；该库已由既有 CMake :641-644 链接，零 CMake 改动）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1411-1416/1490 — run_v3_round 增加缺省参数 device_tag="CPU"，[BENCH-ARM-STATE] 与 m.device 改用它（删除行 = 原签名尾行 + 硬编码 "CPU" 两处打印行 + m.device="CPU"，共 4 行，符合 C10 白名单）；所有既有调用点零改动，行为逐字不变
- tests/ai/neural_network/bench_inference_v1v2.cpp:1496-1648（纯新增）— run_v3_round_gpu：upload_weights() 一次 → 轮内预热丢弃 → 每帧 run_frame({inputs})，frame_ms 与 e2e_ms 均为 run_frame 墙钟（顺序单帧无队列，如实同点取样）；累计 gpu_nodes/cpu_nodes/single/multi/downloads/uploads/fallback；打印 [BENCH-V3-GPU-CFG]（选项真值 + compare_per_node）、[BENCH-V3-GPU-FRAME]（前 3 帧）、[BENCH-V3-GPU-COUNT]（总量）；gpu_nodes==0 或 measured==0 ⇒ 置 abort=1 并 m.valid=false（不冒充 GPU 读数）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1669-1800（纯新增）— run_v3_tiers_gpu：GpuExecOptions{compare_per_node=false, fp16=false, fp16_track="A"}；前置探针打印 [BENCH-V3-GPU-PROBE]，available=false ⇒ [SKIP] 无可用 GPU 上下文 + 置 77，绝不静默退化为 CPU 臂；real/latency 两档逐轮：V1 仍走 run_round（CPU 引擎，与 CPU 档同一条路径），V3 两臂各新建 GpuExecSession 走 run_v3_round_gpu；臂名保持 V3-manual / V3-ONNX（设备差异由 device 字段 + CFG/PROBE 行自证）；新增 [BENCH-V3-GPU-RATIO] 打印两臂实测 device 与比值（只报数不改断言）
- tests/ai/neural_network/bench_inference_v1v2.cpp:1807-1812 — run_v3_tiers 内按 args.device_rhi 分支转调 run_v3_tiers_gpu；缺省路径原样
- tests/ai/neural_network/bench_inference_v1v2.cpp:1518-1525/2525-2533 — 新增 g_v3_gpu_abort_code + raise_v3_gpu_abort（优先级 硬失败1 > 跳过77 > 0），main 在 [BENCH-TABLE-END] 之后统一出口，打印 [BENCH-V3-GPU-ABORT] exit=N；缺省 CPU 路径该值恒 0，行为不变
- 未改：tests/ai/neural_network/CMakeLists.txt（既有 :641-644 已链接 mylib_ai_neural_network_v3_executor，GpuExecSession 可直接解析）、不碰 executor.cpp/gpu_executor.cpp/gpu_executor.h/executor.h、不碰 runtime/CMake/cmake/infer_rev.h/v3 其它目录

## 关键决策
- 另开 run_v3_round_gpu 而非把 run_v3_round 参数化：CPU 臂（Session 并行/在途/交付策略）与 GPU 臂（GpuExecSession 顺序单帧）执行体不同，共用一个函数必然要改 CPU 臂语义；另开才能保证 --device cpu 读数与改动前逐字一致（C10 纯追加）
- compare_per_node 显式 false（GpuExecOptions 缺省 true）：缺省会在同一帧再跑一遍纯 CPU 参考，口径被污染成「GPU 帧 + 全 CPU 帧」（T10.4 教训 4.47 s/帧）。实测 37 节点/帧 ≈ 106-170 ms，若为 true 应量级上升到数百 ms 到秒级；CFG/COUNT 两行都打印 compare_per_node=0 供取证
- 臂名不加 (GPU) 后缀：print_round/median_of_rounds/BENCH-V3-RATIO 都按臂名落表，改名会与 CPU 档的行格式产生差异；设备事实由 [BENCH-ARM-STATE] device="dx12" + [BENCH-V3-GPU-PROBE]/CFG/RATIO 三行自证，可读性足够
- GPU 臂拿不到任何 GPU 节点 ⇒ 硬失败 exit 1（不是只告警）：这是 T10「V3 臂恒 CPU」的直接对策；无 GPU 上下文 ⇒ exit 77 + [SKIP] 行（与 asset_skip.h 的 k_skip_return_code 同口径，CTest 记 Skipped 而不是静默 Passed）
- e2e_ms 与 frame_ms 同值如实记录：GPU 臂是顺序单帧、无提交队列，不存在排队时延；伪造一个 e2e 会污染 e2e_p50 口径。CFG 行打印 effective_inflight=1 明示与 CPU 档 real 档 inflight=3 的差异
- V1 对照臂在 GPU 档仍走 run_round（CPU/引擎路径）：保持 V1 口径与 V1/V2 主档完全一致，比值语义 = 「V3 GPU 臂 vs V1 同 --device 档」，跨设备比时须连 device 标签一起读
- GPU 会话每轮新建（不是跨轮复用）：与 CPU 档「每轮新建 Session」同构，避免把上一轮的显存状态带进下一轮；upload_weights 每轮一次（幂等，实测 frame_uploads=0 证明帧内无重复上传）
- abort 码用优先级 setter 而非直接赋值：多图档（office+official）时第一张图的 SKIP 不应覆盖第二张图的硬失败；实测 office 单档本机可用，未触及该分支

## 验证方式与结果
构建：cmake --build build --config Release --target bench_inference_v1v2 成功（两次，警告均为既有的 onnx_proto C4244，与本次改动无关）。实跑证据（build/d1v3_logs/）：CPU 档 t3_final_cpu.out —— [BENCH-ARM-STATE] arm=V3-manual device=\"CPU\"，V3-MED p50 161.074/173.764 ms，BENCH-V3-RATIO 照旧，EXIT=0；GPU 档 t3_final_gpu.out / t3_gpu_arm.out —— [BENCH-V3-GPU-PROBE] available=1 device_summary=\"backend=directx12 adapter=\"NVIDIA GeForce RTX 5060 Laptop GPU\" feature_level=122 (12_2) fp16_native=1 ...\"，[BENCH-ARM-STATE] arm=V3-manual device=\"dx12\"、arm=V3-ONNX device=\"dx12\"，[BENCH-V3-GPU-CFG] compare_per_node=0 fp16=0 effective_inflight=1，[BENCH-V3-GPU-COUNT] frames=3 measured=3 gpu_nodes=111 cpu_nodes=0 single_device_calls=96 multi_device_calls=15 downloads=111 frame_uploads=0 zero_gpu_frames=0 compare_per_node=0（两臂相同，37 节点/帧全部走 dx12，无回退），[BENCH-V3-GPU-RATIO] manual_device=\"dx12\" onnx_device=\"dx12\"，EXIT=0；real 档 t3_gpu_real.out 同样 gpu_nodes=74/2 帧。既有 CTest 两条 smoke 命令实跑 EXIT=0。断言串计数对 HEAD 基线 0 差异（throughput_v2_over_v1 2/2、lat_ratio 5/5、frame_p50_v2_over_v1 1/1、throughput_ratio_v2_over_v1 1/1、BENCH-V3-VERDICT 2/2、BENCH-RATIO 1/1、BENCH-TABLE 3/3、BENCH-VERDICT 5/5）。git status 本人只改 bench_inference_v1v2.cpp 一个文件（CMakeLists.txt / cmake/Variables.cmake 在我开始前已是 M，未触碰）。

## 未完成项
（无）

## 遗留风险
- 窗口质量差：本机同时跑着 intellij(java 3.5GB)、3 个 DeepSeek Harness 进程与其它子代理的构建，同一配置三次 GPU 跑 V3-manual frame_p50 = 106.977 / 294.879 / 168.257 ms（1.7 倍漂移），V1(v3cmp) 同三次 = 146.179 / 147.617 / 242.479 ms。绝对秒数不可用作基线，只能作为「GPU 臂确实跑起来了」的存在性证据；时序结论必须等干净窗或用同进程交错 A/B（本实现已是同进程同轮交替）
- V3-GPU 与 V1 的比值语义跨设备：V1 臂走 run_round（受 --device rhi 影响走 GPU 引擎），V3 臂走 GpuExecSession（不同执行体、不同算子实例）。两者不是同一执行体的 A/B，比值只能当量级参考，不能当「GPU 加速比」结论
- 无 DX12 设备的分支（PROBE available=false ⇒ [SKIP] + exit 77；gpu_nodes==0 ⇒ exit 1 + [BENCH-V3-GPU-ABORT]）本机无法实测：本机 RTX 5060 + feature_level 12_2，正常路径已实测；该分支仅代码走查（GpuDevicePlan.available 的取值点在 gpu_device_plan.cpp:98-99，需 ctx.available() 且 backend==directx12 同时成立）
- --device rhi 且 --assert 长跑时，V3 两臂的 GPU 读数会进入既有 [BENCH-V3-VERDICT] 判据（lat_over_v1 <= 1.0 / tp_over_v1 >= 1.0，原本按 CPU 臂口径写的）。既有阈值按 C10 一行未动，因此该判据在 GPU 档可能报 FAIL —— 这是既有断言的语义边界，留给质量轮/方案裁定，实现轮不擅自改阈值
- GpuExecSession 构造会对 plan 内算子逐个 set_compute_device（gpu_executor.cpp:152-162），本实现的探针会话与逐轮会话共享同一个 V3Bundle::plan ⇒ 算子实例的可变状态（compute_device）在会话间被反复改写。当前是串行使用、无并发，实测两臂各轮 gpu_nodes=37/37/37 稳定；若将来多图档并发跑，会需要独立 plan 副本
- GPU 臂的 real 档未施加背压/在途：顺序单帧，effective_inflight=1 而请求 inflight=3，与 CPU 档 real 档（在途 3 + 背压）不同构；[BENCH-V3-GPU-CFG] 已打印该差异，判读时必须以 effective_inflight 为准

## 下一步建议
质量轮复核要点：(1) git diff --numstat 该文件应为 4 删除行且逐行核对是否为「run_v3_round 原签名尾行 + [BENCH-ARM-STATE] 两行打印 + m.device=\"CPU\"」；(2) --device cpu 与改动前逐字对比 [BENCH-ARM-STATE] device=\"CPU\" 与 V3-MED 行格式；(3) --device rhi 必须出现 [BENCH-V3-GPU-COUNT] gpu_nodes>0 且 compare_per_node=0，且不得出现 arm=V3-manual device=\"CPU\"；(4) 既有断言串基线一致（throughput_v2_over_v1=2、lat_ratio=5、frame_p50_v2_over_v1=1、BENCH-V3-VERDICT=2、BENCH-VERDICT=5，已核 0 差异）；(5) 日志证据在 build/d1v3_logs/t3_*.out；(6) 请复核 --device rhi --assert 下 V3 GPU 读数进入既有 [BENCH-V3-VERDICT] 的口径边界是否需要方案层裁定

# T6-gpu-lazy-mirror-修复轮

生成时间：2026-11-22T09:37:26.108Z
> 会话：s-988d25d5b8

## 本轮目标
按质量轮意见修复 T6 M1 惰性 CPU 镜像的代码 P2（owner 校验前移、mirror_failure_nodes 可观测、惰性 GPU 失败用例）并重链重跑 A/B 与显存峰值，使证据对应当前源码。

## 变更文件
- src/AI/neural_network/v3/run/gpu_executor.cpp — ensure_cpu_mirror 的 owner 校验前移到幂等早退之前（owner 不符先失败 V3R1015，再判 cpu_ready&&mirror_done）；ensure_input_mirrors 去掉「仅凭 cpu_ready 跳过」改为统一经 ensure_cpu_mirror（因此也校验 owner）；新增 Impl 成员 last_mirror_failure_nodes_（run_frame 入口清零、三处镜像失败点同时 ++）；新增 Impl 访问器 last_frame_mirror_failure_nodes()/effective_eager_downloads() 与门面定义
- include/AI/neural_network/v3/run/gpu_executor.h — mirror_failure_nodes 注释改为「成功帧恒 0；失败帧经会话侧出口取」；新增 last_frame_mirror_failure_nodes()（失败帧唯一可读通道，report 不返回）与 effective_eager_downloads()（bench/测试打印实际档位，不重算 env 优先级）
- tests/ai/neural_network/v3/test_gpu_parity_fallback.cpp — append LAZY-D4：注入 InjectedGpuFailureOp（OperatorBase+GpuOperator 多继承，CPU forward 委托真实算子、forward_device/forward_multi_device 必抛）替换 conv2d 实例 ⇒ 路由仍 dx12 ⇒ 惰性轨道真实走 gpu_exception 分支；断言 lazy/eager outputs memcmp=0、vs 全 CPU memcmp=0、mirror_failure_nodes==0（含会话出口）、fallback>0、lazy_mirror_downloads≥1、deferred_nodes≥1、lazy downloads==1、eager deferred==0 且 downloads==gpu_nodes
- tests/ai/neural_network/bench_inference_v1v2.cpp — append 新行 [BENCH-V3-GPU-LAZY]（graph/tier/arm/track/downloads/download_bytes/deferred_nodes/lazy_mirror_downloads/mirror_failure_nodes/vram_peak_used_bytes/vram_total_bytes），既有 [BENCH-V3-GPU-COUNT] 与 [BENCH-V3-GPU-FRAME] 字段/格式一字未动；失败帧新增 [BENCH-V3-GPU-LAZY-FAIL]（仅 mirror_failure_nodes>0 时打印）把被丢弃 report 的计数落盘；新增帧边界显存采样 compute_context::query_vram（计时窗口之外）

## 关键决策
- owner 校验前移：合法计划下 owner[s]==value 恒成立（活值分析保证消费某 value 前其槽不被复用）⇒ 只多一次字符串比较，幂等命中率/下载次数/字节数逐字不变（D1/D2/D3 数值复核证实），属低危加固
- ensure_input_mirrors 不再凭 cpu_ready 提前 continue：跳过就绕开唯一能证「槽里字节属于该 value」的检查；统一经 ensure_cpu_mirror 后 eager 轨道仍 0 次额外下载（D1 eager downloads 仍 37/帧）
- 失败帧 report 按 result 契约不能返回，故用会话侧 last_frame_mirror_failure_nodes() 承接；成功帧与 report.stats.mirror_failure_nodes 同值，bench 用独立新行落盘而不是改写既有 COUNT/FRAME 行
- D4 用多继承代理注入 GPU 异常（不改库、不改编译），因路由判定为 supports_gpu+dynamic_cast<GpuOperator*>，代理两者都给足使该节点仍判 dx12
- 显存峰值用 compute_context::query_vram（DX12 走 DXGI，现有接口），在 run_frame 计时窗口之外采样；口径写明是适配器级 LocalUsage 含其它进程，只在同位置/同窗比较

## 验证方式与结果
开工 git HEAD=82e522c1，git status --porcelain 132 行 / SHA256 f0c8fc60…e9c040；收尾行数同为 132、**status 文本 SHA256 与开工逐字节相同**（新增内容全在已 untracked 的 old/t6_gpu_lazy/ 内），src/include/tests 下 >17:20 被改文件仅上述 4 个。重链（串行定向、Release、未 ALL_BUILD/未 --clean-first/未 -D，无 LNK 错误）：gpu_executor.obj 17:25:50 → 执行器 lib 重链 → bench_inference_v1v2.obj 17:30:49 → bench.exe 17:31:06（晚于 gpu_executor.cpp 17:24:41、.h 17:24:14、bench.cpp 17:30:23；执行器工程内无晚于 bench.exe 的 .obj）→ test_gpu_parity_fallback.exe 17:27:11（晚于 test cpp 17:25:20）→ 另重链 test_v3_acceptance / test_gpu_parity_ops / test_gpu_parity_fp16。A/B 最终 bench 同窗交错 2 对（10 帧，env MYLIB_V3_GPU_EAGER=0/1，每跑独立 cwd old/t6_gpu_lazy/fix_*，typeperf 采窗口）：eager1 manual 227.813/onnx 221.662 → lazy1 151.074/161.504 ⇒ 比值 0.663/0.729；eager2 244.538/213.996 → lazy2 150.759/140.334 ⇒ 0.617/0.656。计数门（每臂 10 帧）：eager downloads=370、download_bytes=691 456 000、deferred=0；lazy downloads=10、download_bytes=48 384 000、deferred=360、lazy_mirror=0、mirror_failure=0；两臂 gpu_nodes=370、cpu_nodes=0、fallback=0、zero_gpu_frames=0、plan_hash=5952f002b21f1ab6 equal=1。窗口质量：四臂 CPU 均值 23.3–25.2%、峰值 33.2–37.9%（另一进程占用，绝对值跨窗不可比，只报比值）。LAZY-D4 PASS：routes pool=dx12 conv=dx12；eager gpu_nodes=1 cpu_nodes=1 downloads=1 deferred=0 exc_fb=1 mirror_fail=0；lazy downloads=1 deferred=1 lazy_mirror=1 exc_fb=1 fallback_total=1 mirror_fail=0；lazy_vs_fullcpu memcmp=0、lazy_vs_eager memcmp=0（576 B），session_last_mirror_fail=0；test 总体 ALL PASSED hard_failures=0 exit 0，D1/D2/D3 数值与改前日志逐字一致（plan_hash=bb0067336ec62d80 未变，eager 37 下载/69 145 600 B、lazy 1/4 838 400 B、deferred=36）。显存峰值（帧边界采样，DX12 DXGI Adapter3 QueryVideoMemoryInfo LOCAL CurrentUsage，适配器级含其它进程）：manual eager 507.15 MB / lazy 503.47 MB（对 1），eager 503.52 / lazy 503.12 MB（对 2）；onnx 臂 735.1/734.7 MB（同一进程内后跑，含前臂残留，跨臂不可比）⇒ 惰性无显存增长（差值 0.08–0.74%，在噪声内），与「中间张量本来已驻留、惰性不新增持有」一致。回归（均最终源码重链）：test_gpu_parity_ops exit 0（PASS=43 FAIL=0 SKIP=1）；test_gpu_parity_fp16 exit 0 ALL PASSED；test_v3_acceptance cpu exit 0（plan_hash=041c8bda42cf7007=台账）；--device dx12 exit 0（gpu_nodes=37、compared=111、max_abs=4.959e-05 < 1e-4、回退=0、ALL PASSED）。plan_hash 三处不变；downloads 语义未变（仍只在 ensure_cpu_mirror 成功后 ++）。

## 未完成项
- 文档同步（另开轮）：executor.h 错误码表补 V3R1015；gpu_backend.md 新增 §11.6（惰性镜像、MYLIB_V3_GPU_EAGER、downloads 口径、download_bytes/lazy_mirror_downloads/deferred_nodes/mirror_failure_nodes、last_frame_mirror_failure_nodes 出口、[BENCH-V3-GPU-LAZY] 行）；修正 §9.1/§11.4 历史 37/帧口径
- mirror_failure_nodes>0 的失败帧仍缺确定性用例（需 D2H 失败注入点），若质量轮要求再评估

## 遗留风险
- mirror_failure_nodes>0 的真实失败帧仍无直接用例：制造它需要 D2H 下载失败或别名覆盖，当前无（也不宜为测试引入）注入点；本轮只证明了出口接线正确（成功帧恒 0、D4 失败路径取到 0）
- A/B 比值 0.62–0.73 只在本窗有效（CPU 均值 23–25%、峰值 38%，机器非静默）；绝对值不可跨窗比较
- 显存为帧边界采样（帧内瞬时峰值不可见），且 DXGI CurrentUsage 是适配器级、含其它进程；onnx 臂因同进程顺序执行含前臂残留，跨臂绝对不可比
- bench 的 vram 采样每帧一次（10 次/臂），对 frame_ms 无影响（采样在计时窗口外），但会给该行引入 ~0 的额外寄存器/分支成本
- 旧风险仍在：V3R1015 未登记错误码表、gpu_backend.md §11.6 不存在（文档同步另开一轮）

## 下一步建议
文档同步轮（错误码表 + gpu_backend.md 口径/§11.6 + bench 新行登记）与质量轮复核；如需更强的镜像失败证据，先设计不侵入库的 D2H 失败注入。

# T6-gpu-lazy-mirror-修复审查轮

生成时间：2026-11-22T09:41:51.297Z
> 会话：s-988d25d5b8

## 本轮目标
只读闭环复核修复轮（gpu-lazy-fix）的 7 项声称：owner 校验顺序、mirror_failure_nodes 可观测性/bench 新行、D4 惰性 GPU 异常用例、重链时间戳、最终 A/B 比值与计数口径、显存、回归；不改文件、不构建。

## 变更文件
- 未修改任何文件；复核范围：gpu_executor.cpp/.h、bench_inference_v1v2.cpp、test_gpu_parity_fallback.cpp（D4 append），old/t6_gpu_lazy/fix_* 与 runs/fix_*/regress_fix 日志
- 独立只读重跑：test_gpu_parity_fallback.exe（EXIT=0，D1–D4 全 PASS），输出在 %TEMP%\t6lazy_qa2
- 交叉核对：上一轮（质量轮）所读源码文本与日志、修复轮检查点、MS DXGI 文档

## 关键决策
- 判定：PASS（修复轮三项代码 P2 全部闭环，位级/性能/回归证据与最终源码时间戳自洽；无新增阻塞项）
- D4 的『真实 GPU 异常』是注入代理 throw（非真实设备异常），但完整走了执行器的 gpu_exception catch→回退前物化镜像→CPU forward 路径，足以覆盖本次修复点的接线；真实 GPU 失败仍由 FALLBACK-B（eager）+ D2/D3 兜底
- 『既有 COUNT/FRAME 一字未动』用文本对照上一轮所读源码确认（bench diff 无法区分前轮改动，但该区无删除行，字段序/格式逐字相同）
- bench.exe 以新增访问器符号链接成功，反证其链的是修复后 gpu_executor.obj；后续 lib/测试重链不改变该结论
- 显存口径注释（含其它进程）为勘误项，不影响『两臂差 0.08–0.74% 在噪声内』的结论

## 验证方式与结果
1) owner 顺序：gpu_executor.cpp:865-874 先校验 fs.owner[s]==value（不符即 V3R1015），再判 cpu_ready&&mirror_done；ensure_input_mirrors:907-917 不再凭 cpu_ready 跳过，统一经 ensure_cpu_mirror。D1 eager downloads=37/69,145,600、lazy=1/4,838,400 与改前逐字一致（下载数未变）。2) 可观测性：last_frame_mirror_failure_nodes() 定义于 :968-970、Impl 访问器 :274；run_frame 入口 :319 清零（先于所有早退）；三处镜像失败点均成对 ++report.stats.mirror_failure_nodes 与 ++last_mirror_failure_nodes_（:474/475、:612/613、:725/726）。bench 新行 [BENCH-V3-GPU-LAZY] 字段序与声称一致（graph tier arm track downloads download_bytes deferred_nodes lazy_mirror_downloads mirror_failure_nodes vram_peak_used_bytes vram_total_bytes）；[BENCH-V3-GPU-LAZY-FAIL] 仅 mirror_fails>0 打印；[BENCH-V3-GPU-COUNT]/[BENCH-V3-GPU-FRAME] 文本与质量轮所读逐字相同，bench diff 无该区删除（4 处删除全在前轮 V1 run_round 区）。3) D4：fix_test/test.log 与独立重跑一致——eager gpu_nodes=1/cpu=1/downloads=1/deferred=0/lazy_mirror=0/exc_fb=1/fail_fb=0/mirror_fail=0；lazy downloads=1/deferred=1/lazy_mirror=1/exc_fb=1/fallback_total=1；lazy_vs_fullcpu memcmp=0、lazy_vs_eager memcmp=0（576 B）；session_last_mirror_fail=0；ALL PASSED EXIT=0。D1–D3 共 16 行，15 行逐字一致；唯一差异是非门控的『参考中位帧时』（216.0/137.1 vs 259.5/156.1）。4) 时间戳：源码 17:24:14(h)/17:24:41(cpp)/17:25:20(test)/17:30:23(bench) 全部早于 bench.exe 17:31:06；gpu_executor.obj 17:25:50、bench_inference_v1v2.obj 17:30:49；test_fallback.exe 17:27:11。执行器 lib 现 mtime 17:35:22（后续测试重链，仍用同一 gpu_executor.obj），且 bench 链接了本轮新增的 effective_eager_downloads()/last_frame_mirror_failure_nodes() 符号 ⇒ 必然含修复后 obj。5) A/B（fix_* 复算）：p50 比值 0.663/0.729（对1）、0.617/0.656（对2）；lazy downloads=10、download_bytes=48,384,000（=4,838,400×10）、deferred=360、lazy_mirror=0、mirror_fail=0；eager downloads=370、download_bytes=691,456,000（=69,145,600×10；单次均 1,868,800 B、37 次/帧）；两臂 gpu_nodes=370、cpu=0、fallback=0、zero_gpu_frames=0；track=eager/lazy 与 env 切换一致；plan_hash=5952f002b21f1ab6 equal=1。窗口 CPU 实测均值 22.4–24.2%、峰值 33.2–37.9%，比值仅本窗有效。6) 显存：manual eager 507.15/503.52 MB vs lazy 503.47/503.12 MB（差 0.73%/0.08%）；ONNX 对为 738.75/735.13 vs 735.07/734.72 MB（差 0.50%/0.05%），同一对内两臂差值逐字节相同（3,682,304 B / 401,408 B）⇒ 差值与惰性无关、属进程/窗口噪声，『惰性无显存增长』成立。口径勘误：bench 注释称『适配器级 LocalUsage（含其它进程）』，MS 文档 IDXGIAdapter3::QueryVideoMemoryInfo 的 CurrentUsage 为『application's current video memory usage』（本进程）；且采样在帧边界（非帧内峰值）。7) 回归 regress_fix：ops 43P/0F/SKIP1、fp16 ALL PASSED、acceptance cpu 041c8bda42cf7007 ALL PASSED、dx12 max_abs=4.959e-05/compared=111/回退=0 ALL PASSED；plan_hash 三处（5952f002b21f1ab6 / bb0067336ec62d80 / 041c8bda42cf7007）不变。改动面：>17:20 仅上述 4 文件；git status 132 行与上一轮同。

## 未完成项
- mirror_failure_nodes>0 的真实失败帧仍无确定性用例（需 D2H 失败/别名覆盖注入点；D4 只证成功帧恒 0 与失败帧出口取到 0）
- 文档另开轮：executor.h 错误码表 + executor.md §9 补 V3R1015；gpu_backend.md 新增 §11.6（惰性镜像、MYLIB_V3_GPU_EAGER、新计数、last_frame_mirror_failure_nodes、[BENCH-V3-GPU-LAZY] 行）并修正 §9.1/§11.4 的 37/帧历史口径
- 勘误：bench 注释把 DXGI CurrentUsage 写成『含其它进程/适配器级』；显存是帧边界采样而非帧内峰值；gpu_executor.h 仍引用不存在的 gpu_backend.md §11.6
- 性能比值 0.62–0.73 仅限本窗（CPU 均值 22–24%、峰值 38%）；绝对值不可跨窗比较

## 遗留风险
- mirror_failure_nodes 的可观测通道本身正确，但正例（>0）未实测；若将来改动 ensure_input_mirrors/ensure_cpu_mirror 的失败分支，回归网络不会报警
- 显存口径注释错误可能导致后续读者误读『含其它进程』；帧边界采样可能低估瞬时峰值（但惰性不新增持有，方向结论稳）
- 性能窗口仍非静默（CPU 均值 22–24%），0.62–0.73 的比值不可外推为绝对加速
- D4 注入代理的 forward 委托真实算子，但其权重/参数来自编译期实例；若未来 conv2d 实例语义变化，D4 的委托可能要同步
- 文档仍未同步：V3R1015 未进错误码表、gpu_backend.md §11.6 不存在、新 bench 行未登记

## 下一步建议
文档同步轮（V3R1015 登记、gpu_backend §11.6、bench 新行/显存口径勘误）；如需更强的镜像失败证据，先设计不侵入库的 D2H 失败注入；其余可进入 M2（命令批）评估。

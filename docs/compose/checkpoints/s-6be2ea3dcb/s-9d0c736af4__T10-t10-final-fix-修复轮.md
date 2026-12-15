# T10-t10-final-fix-修复轮

生成时间：2026-11-21T07:45:35.351Z
> 会话：s-9d0c736af4

## 本轮目标
按 T10 最终质量轮「独立发现」①–④与签字前必补 1–3，把文档口径修到与当前工作树一致（只改 docs/**，不动源码/CMake/头文件）。

## 变更文件
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md — §1 G1 改「35 个 test_gpu_*.cpp（31+第 2 部分 +4）/ ctest -C Release 35 条 33·2（保留第 1 部分 31 条 29·2 批次）」；§1.2 汇总裁定同步 35/33·2；T10.2 证据边界注明「现 35、本批次 31」；§10-1 同步 35/33·2；§10-6 由「8–12 条/提交后自愈」改为「8 条已在 2026-11-21 更新，位移来自 T10.3 的 registry.h +9 与 src/AI/neural_network/CMakeLists.txt +4，后续提交前同步」；T10.2 涉及范围补 src/AI/neural_network/compute/compute_context_vram.cpp（G3 句柄适配 7 行 4+/3−）与 tests/ai/test_gl_command_batch.cpp（G3 调用点）；D1-v3 涉及范围补 docs/开发手册/ai/neural_network/v3/acceptance.md（2 条锚点 → run_yolov8.cpp:1896 / test_v3_acceptance.cpp:824）；G5 由「10 行」改「22 行变更（11+/11−：签名适配+删 host_data 预填+6 处注释改写）」、gl_resources.h 标 2+/2−；§6 第 3 部分 V1 latency e2e_p50 改 0.519–0.625× 并注明 real 档 0.497–0.570× 勿混。
- docs/开发手册/ai/neural_network/v3/postprocess.md — 8 条锚点更新到当前行号：CMakeLists.txt:235→239（md:5、md:439 两处）；registry.h key 204→213、stage 208→217、consumes 210→219、params_schema 200→218、stateful 205→214、entry 203→221（md:90–95）。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md — §7.1 原行块补「[VRAM] 参考（方案审计值，office 640 输入）…单帧 plan 值级峰值≈13,107,200 B；两帧≈26,214,400 B；权重 12,677,104 B」并与探针日志第 36 行逐字一致；块后加「摘录与口径注」：used/pool 两行合并为一行、13.1 MB/26.2 MB 为十进制，4.2×/3.9× 是探针 conv2d 1×3×640×640 几何口径、勿套 office plan 值。
- build/t10_final_fix_anchors.txt — 6 份锚点终态读数（取证，非源码/文档改动）。

## 关键决策
- postprocess.md md:39 的 ProcessorDesc 锚点（写 registry.h:204，现 204 是注释行，实际 struct 在 :212）按「只改这 8 个数字、不动其他锚点」保留未改；checker 因该行含 token「stage」判 OK —— 登记为观察项，候选后续修为 :212。
- 方案 §2 基线表「31 个 test_gpu_*.cpp」属 2026-11-20 历史基线，保留；§1.2 line 66、T10.2 证据边界 line 158、T10.4 第 1 部分 line 220 的 31/29·2 均为批次记录，保留并补「现 35」口径注。

## 验证方式与结果
锚点终态（docs/compose/tools/check_anchors.ps1）：方案 SCALE=298 OK=298 MISMATCH=0 VERDICT=PASS；gpu_backend.md 83/83 PASS；parity.md 46/46 PASS；demo.md 56/56 PASS；acceptance.md 19/19 PASS；postprocess.md SCALE=172 OK=172 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS（原 8 条 MISMATCH 清零）。语义抽查：①35 个 test_gpu_*.cpp 实测 Get-ChildItem=35（tests/ai 5 + neural_network 26 + neural_network/v3 4），build/t10_final_ctest.log=「94% tests passed, 2 tests failed out of 35」「Total Test time 978.06 s」；②8 个新行号被引行逐条核对：registry.h:213 std::string key;/:217 int stage = 0;/:219 consumes/:218 params_schema/:214 stateful/:221 ProcessorFn entry;，CMakeLists.txt:239 mylib_add_library( / :240 NAME ai_neural_network_v3_processors；③三处文件均在当前树且 diff 与描述一致（acceptance.md 2+/2−、compute_context_vram.cpp 4+/3−=7 行、tests/ai/test_gl_command_batch.cpp 4+/3− 的 release(rhi::buffer_handle{std::move(out1.buffer), …})），:1896 为 v3_print_session_stats、:824 为 print_temporal_stats；④G5：git diff --numstat gl_buffer_pool.h=11/11（22 行）、gl_resources.h=2/2；⑤gpu_backend §7.1 参考行与 build/t10_4_bench_vram_probe.out 第 36 行 PowerShell 相等判定 True；⑥比值复算 92.7/148.4=0.625、92.4/148.9=0.621、75.2/145.0=0.519、76.7/144.9=0.529；real 253.3/444.0=0.570…219.8/432.7=0.508。git status --porcelain 仍 117 行（与质量轮前后一致）；本轮 LastWriteTime 只动 3 份文档（plan 15:47、postprocess 15:42、gpu_backend 15:43），acceptance.md 仍为 10:33（D1-v3 会话所改）。

## 未完成项
（无）

## 遗留风险
- gpu_backend.md §7.1 的「原行」块仍是摘录（探针把 used 与 pool 分两行打印，块内合并；plan 行文案也与当前源码略有差异），已加「摘录与口径注」披露，未逐行重排。
- 方案 §6 第 3 部分的显存原行块未同步补「参考」行（本轮范围只到 gpu_backend.md §7.1）；两处文本体例仍不完全一致。

## 下一步建议
交回父会话：4 项修复完成且 6 份锚点全 PASS，可进入签字/提交收尾；只剩非门观察项（md:39 ProcessorDesc 锚点、§2 历史基线 31、§7.1 摘录体例）。

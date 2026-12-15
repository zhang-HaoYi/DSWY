# T10-t10-final-review-质量轮

生成时间：2026-11-21T07:36:06.490Z
> 会话：s-9d0c736af4

## 本轮目标
T10 最终质量轮：对方案 G1–G9、§6 T10.0b/T10.1–T10.4、D1-v3、§10 开放项与挂账逐门独立验收（只读源码/文档/CMake；仅定向构建与实跑取证），给出可交付判定与门表。

## 变更文件
- 无源码/文档/CMake 改动；git status --porcelain 前后均 117 行
- build/t10_final_ctest.log：本轮 35 个 test_gpu_* ctest 原始输出（只读取证）
- 定向构建 8 个 T10 target（test_gpu_parity_ops/_fp16/_fallback、test_gpu_dense_backward_dx12、test_device_caps、test_rhi_fallback_matrix、test_v3_acceptance、run_yolov8）：0 error C/LNK

## 关键决策
（无）

## 验证方式与结果
门表实测（全部本机复跑）：G1 runtime/thread_pool 零 diff（git diff --name-only 无匹配）；test_interpreter_vs_v1 memcmp_fail=0 elems=1312416；ctest -C Release -R "^test_gpu_" = 35 tests / 33 Passed / 2 Failed / 978.06s，失败恰为 #100 test_gpu_batch_norm_fp16（bn_inference_on_vs_cpu_gl，max_ratio=1.39491 超限 500/8192 bound=8.70732e-05）与 #109 test_gpu_cpu_benchmark（GL 训练 28.8791→245.5432），GL renderer=AMD Radeon(TM) 610M，正是 §1.2 两例。G2：git grep "1e-4|5e-3" -- src include = 11 命中（同基线）；parity 4/4 Passed；fp32 worst max_abs=8.345e-07、ulp@5e-2=92；fp16-A 2.096e-3 / fp16-B 2.135e-3；PASS=43 FAIL=0 SKIP=1 N/A=1；回退 12 行全 memcmp=0。G3：git grep -n --untracked "AI/" -- include/rhi src/rhi src/rhi_dx12 src/rhi_opengl src/rhi_vulkan = exit 1 零匹配。G4：vk_device.h 9 处 not_implemented（throw 行 187/191/201/208/212/218/225/231/238）；compute_context.h:78 excluded={vulkan}；test_rhi_fallback_matrix 5 段 25 个 [PASS] ALL PASSED。G5：git diff 仅 include/rhi/opengl/gl_buffer_pool.h（11+/11-，签名适配+删 host_data 预填+6 处注释改写）与 gl_resources.h（2+/2- 注释）；src/rhi_opengl 零改动；test_rhi_buffer_pool 3/3、test_gl_buffer_pool_overflow 5/5、test_dx12_buffer_pool 7/7、test_gl_command_batch 7/8（batch_release_reacquire 既有豁免）；§1.2 措辞为「2026-11-21 首现/未定性」。G6：test_gpu_parity_fp16 PINNED_OK、fp16_native_keys={conv2d,dense}、unsupported={conv_bn_silu}、A/B bit_equal=0（代码亦显式钉轨）；parity.md §12.6 有 7 条已知局限。G7：test_plan_repro 4/4 dc1972e3b1876bbb；demo budget=32/plan_hash=3438dcde6ccf0240/校验和 0x9427604722699381522；test_v3_acceptance --threads 4 = 041c8bda42cf7007 ALL PASSED；frontend parity bb0067336ec62d80、frontend_json 9e329b572655bcbb；canonical_json 无 backend 键（exec_plan.cpp:178-204）。G8：test_device_caps 4/4，[CAP] adapter=NVIDIA GeForce RTX 5060 Laptop GPU feature_level=122(12_2) fp16_native=1(dev=1,compiler=1) compute_queue=1。G9：检查点无全量/--clean-first，均定向 target；本轮定向构建 8 target 0 error C/LNK；W1（电源自切 3 次：13:56:46/14:00:23/14:04:01，14:00:27 cpu2 起点 Silent）与 W1b（热漂移 235.7→312.6ms、6.94→3.28fps）作废证据成立，W2/W3 干净窗（300s 冷却、build_procs=none、电源 100% Turbo、1 次回钉）成立；W2/W3 表 22 格与 t10_4_bench_summary.txt 逐格一致（0 差），比值 2.327/2.294、2.565/2.544、1.524/1.544/1.734/1.820 等一致；显存重跑 --child=vram：16.46→49.34→77.40→77.40 MB、池 0→16.78→41.94→46.14 MB，与 gpu_backend §7.1 逐字一致。T10.4：第 1/2 部分完成，第 3 部分 5 条门中 4 勾选、1 条「部分达成（V3 无 GPU 臂）」如实；§10 挂账 11 条 + GLSL→HLSL 完全挂起在案。D1-v3：配置菜单 9 项（1..9 + 返回）、死代码零命中、CLI 收窄且被删开关/非法参数 exit=2；demo 与 acceptance 数字复跑一致。锚点：方案 296/296、gpu_backend 83/83、parity 46/46、demo 56/56、acceptance 19/19 全 PASS MISMATCH=0；postprocess 172/164 MISMATCH=8 且恰为 registry.h×6（md:90-95）+ src/AI/neural_network/CMakeLists.txt×2（md:5/439），无新增。变更归属：git status 117 行；禁改清单（runtime/**、thread_pool.*、infer_rev.h、v3 train/loss/data/processors、rhi 新增 AI 依赖、顶层 CMake/cmake）零本谱系改动；并行会话文件（T3 Vulkan、T8 continuation、C8）未被算作本轮成果。

## 未完成项
- G1 证据命令仍写 31 条/29 Passed/2 Failed（§1 G1），当前树为 35 条/33 Passed/2 Failed；§6 T10.4 已写 35 条，需把 §1 G1（及 §10-1 的 31 口径）改为 35 或标注「31 条 = 第 1 部分批次，第 2 部分 +4」
- postprocess.md 8 条锚点：§10 挂账 6 写「提交后自愈」不成立（提交不会移动行号），需改为「提交前/后把这 8 条锚点更新到新行号」；且位移来源应精确为 T10.3 的 registry.h +9 与 src/AI/neural_network/CMakeLists.txt +4（同谱系并行会话），而非笼统「并行会话」
- 方案 T10.2/D1-v3 涉及范围补漏：compute_context_vram.cpp（T10.2 G3 的 7 行句柄适配）、tests/ai/test_gl_command_batch.cpp 调用点、acceptance.md（D1-v3 的 2 条锚点）未列入文件清单；G5 的 gl_buffer_pool.h「10 行」实际为 11+/11-（含 6 处注释改写，行为仍如所述）
- 检查点：16 个 T10-* 均含 goal/changes/verification/unfinished/risks，但 T10.4 第 3 部分（bench）与 D1-v3 budget32 只有实现轮、无独立质量/修复/修复审查轮（由本轮补审）；ui-camera-修复轮/修复审查轮、build-修复轮、parity-实现轮 4 个文件为多次追加块（2/2/2/4 个 生成时间 块），宜去重

## 遗留风险
- 两例 GL 失败（test_gpu_batch_norm_fp16 的 bn_inference_on_vs_cpu_gl、test_gpu_cpu_benchmark 的 GL 训练臂）根因仍未定性，按 G5 豁免；若后续确认 11-20 Release 曾通过需另立定性任务
- V3 无 GPU bench 臂（挂账 10）使「两干净窗 GPU 相对 CPU」门只对 V1/V2 成立；本轮复核 V3 臂 RHI/CPU≈0.94–1.01 实为同一 CPU 路径重复测量
- bench 口径缺口（挂账 11）：[BENCH-ENV] 无电源字段、driver 取到 unknown(AMD Radeon 610M) 首适配器，真实 NVIDIA UMD 版本缺失
- 无 DX12 机器 skip(77) 未真机验证；GLSL→HLSL 翻译器完全挂起、attention 4 处与 test_rhi_dx12 2 例维持豁免/缺口
- 显存探针现多打一行「参考（方案审计值，office 640 输入）单帧 13.1 MB/两帧 26.2 MB」，§7.1 的「原行」块未收录；引用的 4.2×/3.9× 是探针 conv2d 1×3×640×640 几何口径，勿直接套 office plan 值

## 下一步建议
用户在签字前先改 3 处文档口径（G1 条数、postprocess 8 锚点+挂账 6 表述、变更清单补漏），其余挂账按 §10-10/11 与明确挂起项另立方案；代码无阻断项，可进入提交/收尾。

# T10-t10-4-build-实现轮

生成时间：2026-11-21T04:12:59.628Z
> 会话：s-9d0c736af4

## 本轮目标
T10.4 第 1 部分：把 §1 G1 的「31 个 test_gpu_*.cpp 全绿」变成可复跑事实——补齐 13 个未构建的 test_gpu_* target，并修三条既有测试缺陷（MaxPool2d Backward 参考 pad 错位、test_gpu_backward 退出期 0xC0000409、test_gpu_backward_routing 孤儿源）。只改 tests/**。

## 变更文件
- tests/ai/test_gpu_backward.cpp — (a) test_maxpool_backward 的 CPU 参考改为与 MAXPOOL_BACKWARD_DX/GL 同口径的 SAME pad（pad=pool_size/2，越界跳过、扫描序 (py,px) 升序、严格大于）；实测 max_diff 1.74e+00 FAIL → 0.00e+00 PASS。 (b) main 开头在创建 compatible_gpu_manager 单例之前先走一次带 `{}` 的 print，强制 MES 占位符解析器表（src/message/format_engine.cpp:163 的静态 map）先于单例构造，使单例 atexit 析构先于消息子系统析构；实测 EXIT 0xC0000409 → EXIT=0。只改测试，未动任何生产代码/着色器。
- tests/ai/neural_network/test_gpu_backward_routing.cpp — 孤儿源补 target 时实测修正 BatchNorm 输入：旧 [1,3,4] 在 BatchNormOperator::forward 的 3D→[C,H,W] 语义下被读成 C=1（num_features=3 不匹配直接失败），改 4D [1,3,2,2]；7/7 PASS、EXIT=0。
- tests/ai/neural_network/CMakeLists.txt — 末尾纯追加 test_gpu_backward_routing target（配方照抄 test_gpu_backward_tensor）；另给 test_gpu_cpu_benchmark / test_gpu_cpu_benchmark_dx12 的 add_test 追加 set_tests_properties(WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} + TIMEOUT 1800)：两 bench 用仓库根相对路径加载 examples/ai_cli/tools/res/datasets/123.ndjson，ctest 缺省 cwd 找不到而硬失败。未改任何断言/阈值。
- tests/ai/CMakeLists.txt — test_gpu_backward_tiling 补 WIN32 dx12 WHOLE_ARCHIVE 链接块（缺它 Release 报 LNK2001 rhi::directx12::register_backend 未解析，与其余 test_gpu_* 同配方）。

## 关键决策
（无）

## 验证方式与结果
缺失清单（构建前 31 个 test_gpu_*.cpp / 30 个 target / 17 个已产出 exe → 13 个缺失）：neural_network 10 个 = batch_norm_inference、bn_batch_crosssample、conv2d_benchmark、cpu_benchmark、cpu_benchmark_dx12、training_e2e、concat_layout、channel_slice、elementwise_add、sppf；tests/ai 3 个 = backward_tiling、data_flow、sppf_conflict；另 test_gpu_backward_routing.cpp 无 target（孤儿）。构建后 31 个 exe 全部产出、ctest 登记 31 条。分批构建：B1(bn_inference/bn_crosssample/concat_layout)=3/3、B2(channel_slice/elementwise_add/sppf)=3/3、B3(conv2d_benchmark/cpu_benchmark/cpu_benchmark_dx12)=3/3、B4(training_e2e + tiling + data_flow + sppf_conflict)：training_e2e OK，tiling 首轮 LNK2001 → 补 dx12 链接后 LNK1181（按规程原命令重试）→ OK，data_flow/sppf_conflict OK；routing 新 target OK。最终 `ctest --test-dir build -C Release -R "^test_gpu_" --output-on-failure`：31 个测试，29 Passed / 2 Failed，Total 920.12 s。失败 2 个均为 GL 侧既有问题（与本轮改动无关）：(1) test_gpu_batch_norm_fp16 的 fp16_bn_gl_fixture.bn_inference_on_vs_cpu_gl：`[bn_inf(GL)] n=8192 max_ratio=1.39491 超限=500`（bound≈8.7e-5，实际误差≈1 个 half ulp），同 target 其余 8 例（含 DX12 原生 fp16）全过；该 exe 是 2026-11-20 20:25 T10.2 构建产物，本轮未改其源码。(2) test_gpu_cpu_benchmark（GL 训练）：loss 第 0 轮 28.879 后跳到 245.57 并平台化 ⇒ 断言 rel<0.5 / gpu.last<gpu.first-1.0 失败；同一断言在 test_gpu_cpu_benchmark_dx12 上通过（367.44 s）。两 bench 的数据集 cwd 问题已修（修前为 `NDJSON 文件不存在` 硬失败；修后 dx12 臂全绿、GL 臂才暴露上述训练发散）。三条缺陷证据：a) MaxPool2d Backward 修前 cpu[0..3]=0.000000 0.045466… / gpu[0..3]=0.045466 0.000000…（整体错位一格，max_diff=1.74e+00），修后 max_diff=0.00e+00 且 >> PASS；b) 修前 EXIT=-1073740791 (0xC0000409)，诊断帧（临时 VEH+PDB，已删除）= compatible_gpu_manager atexit dtor → ~compute_shader_dispatcher → ~dx12_command_pool → print<unsigned __int64>(message_api.h:46) → MES::fmt::replace_placeholders → std::_Xbad_function_call ⇒ terminate；修后 EXIT=0 且退出期 shutdown 日志正常打印；c) 孤儿判定依据：`git log -S test_gpu_backward_routing -- '*CMakeLists.txt'` 零提交、依赖仍在（dag_trainer.cpp 反向路由、GpuOperator::run_gpu_backward/gpu_enabled/set_compute_device、supports_gpu、各算子构造签名）⇒ 有效，已补 target 并跑通 7/7。

## 未完成项
- test_gpu_batch_norm_fp16 的 bn_inf(GL) 仍失败（GL fp16 推理态包络 max_ratio=1.39，500/8192 元素超 bound）；未改任何阈值（属既有断言，需 lead/用户裁定是补一项 GL 中间 x̂ 写端量化项还是按 G5「GL 不接」豁免）。
- test_gpu_cpu_benchmark（GL 训练臂）仍失败：GL 训练 loss 发散到 245.57 平台；DX12 臂同断言通过。属 GL 能力/行为问题（G5 已裁定 GL 不接 T10），非本轮范围。
- T10.4 第 2/3 部分（13 键逐算子对拍 test_gpu_parity_*、GPU bench 两干净窗）未做，按指令不在本轮。
- test_v3_acceptance（D1-v3 目标）不在本门内，未跑。

## 遗留风险
- 退出期 0xC0000409 的根因在库侧形态（~compatible_gpu_manager 的 atexit 析构链经 ~dx12_command_pool → print 打日志，而消息子系统的占位符静态表可能先析构）；本轮只做测试侧顺序修复（先构造消息子系统）。任何其他「裸 main 先建 compatible_gpu_manager 单例、后首次 print」的程序都会踩同型崩溃，建议库侧另行修复（析构路径不打日志或改用 crash-safe 输出）。
- test_gpu_backward.cpp 的修复依赖两处时序/口径假设：消息子系统静态先构造（显式预热）、GPU MaxPool backward 用 SAME pad（已按 shader 源码对齐）。已有注释锚点，但后续若有人删掉预热 print 会复现崩溃。
- 两个 bench 依赖仓库根相对路径数据集 examples/ai_cli/tools/res/datasets/123.ndjson（已用 WORKING_DIRECTORY=${CMAKE_SOURCE_DIR} 固定）；若数据集缺失仍需人工准备。
- test_gpu_cpu_benchmark 单次 509 s、dx12 臂 367 s，全量 ctest 920 s；机器不干净时性能数字只作诊断，不能作为 T10.4 性能门证据（性能证据按 §8 两干净窗另做）。
- 构建期间出现过一次 LNK1181（mylib_ai_network.lib 打不开）——并行会话重建库导致，重试即过；后续批次构建需避开并行构建窗口。

## 下一步建议
1) lead 裁定两个 GL 侧既有失败：(a) test_gpu_batch_norm_fp16 的 bn_inf(GL) 是补「GL 中间 x̂ 写端量化项」到 inference_bounds（最小测试侧修法，需改既有断言模型）还是按 G5 记 GL 豁免；(b) test_gpu_cpu_benchmark 的 GL 训练发散按 GL 能力缺口豁免（DX12 臂已绿）。2) 把「31 目标全构建 + ctest 29/31」写入方案 §1 G1 / §6 T10.4 与 gpu_backend.md §9 取证段（本轮为只改 tests 轮，未动文档）。3) T10.4 第 2/3 部分可开工：13 键逐算子对拍可直接复用本轮已全绿的 13 键 GPU 用例（conv2d/dense/activation/cbs/c2f/sppf/channel_slice/elementwise_add/concat_layout/detect_head/batch_norm/pooling/upsample）作为基线输入；bench 用 test_gpu_cpu_benchmark_dx12 的 cwd 口径（WORKING_DIRECTORY=仓库根）与 [BENCH-ENV] 取证。

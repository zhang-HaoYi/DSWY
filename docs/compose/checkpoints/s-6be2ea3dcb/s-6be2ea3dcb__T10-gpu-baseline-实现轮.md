# T10-gpu-baseline-实现轮

生成时间：2026-11-20T14:49:06.414Z
> 会话：s-6be2ea3dcb

## 本轮目标
为 T10.4 建立 31 个 test_gpu_* 的现状基线：确认 target 归属、定向构建、逐个运行并记录 exit code / PASSED 摘要，区分既有失败与本轮新问题。

## 变更文件
- 无文件变更（仅构建产物，未改源码/文档/CMakeLists）

## 关键决策
- 31 个源文件中 test_gpu_backward_routing.cpp 无 CMake target：基线按 30 个 target 计，该孤儿源单独标注
- 构建按 target 定向，不触碰 ALL_BUILD/--clean-first；两次批次均因单 target LTCG 链接 ≈53s 而在时间上限被截断，剩余 13 个如实记为『本轮未建成』而非编译失败
- test_gpu_backward 判为崩溃（0xC0000409）而非 FAILED：它跑完全部断言后进程被 fail-fast，且 stderr 有数值 Mismatch，属需修项

## 验证方式与结果
【清单】glob tests/**/test_gpu_*.cpp = 31 个（tests/ai 5 个 + tests/ai/neural_network 26 个）。CMake 侧 add_executable NAME test_gpu_* = 30 个（nn 25 + ai 5）；test_gpu_backward_routing.cpp 在全部 tests/**/CMakeLists.txt 中无匹配 → 孤儿源文件、无 target（31 源 = 30 target + 1 孤儿）。
【构建】cmake --build build --config Release --parallel 16 --target <30 个>（VS 18 2026 多配置，Release；solution 为 build/mylib.slnx）。
- 批 1（30 target 全列，480s 上限）：建成 9 个（activation/dx12_cbs_silu/pooling/pooling_general/pooling_backward/upsample/detect_head/dense/batch_norm），到上限被截断，单 target ≈53s（LTCG 重启动链接占主要时间），无编译错误。
- 批 2（补 16 个，210s 上限）：再建成 3 个（test_gpu_forward、test_gpu_backward、test_gpu_c2f），其余 13 个未及构建（非编译失败，是时间上限截断）。
- 无 LNK1104/LNK1181，无 target 编译失败。
【运行】直接跑 exe（Release，90s/用例超时），无 DX12 skip 情况（本机 RTX 5060 + DX12 可用，日志 Backend: DirectX12）：
activation 0/3 PASSED；dx12_cbs_silu 0/1；pooling 0/4；pooling_general 0/20；pooling_backward 0/24；upsample 0/14；detect_head 0/10；dense 0/2；batch_norm 0/9；batch_norm_fp16 0/9；conv2d 0/4；conv2d_gemm 0/7；batch_recording 0/7；backward_tensor 0/18；forward 0/6；c2f 0/28；
test_gpu_backward exit=-1073740791(0xC0000409 STATUS_STACK_BUFFER_OVERRUN/fail-fast)，stdout 末行 "All tests completed. Backend: DirectX12"，stderr 有 "Mismatch at index 0: 0 vs 0.0454656 (diff=0.0454656)"。
【既有失败证据】build/tests/rhi/Testing/Temporary/LastTest.log（11-15）：test_rhi_dx12 Test Failed，原因着色器编译失败 error X3000（路径 `E:\???\` 中文目录编码问题），与本轮 31 项 gpu 用例无直接重叠，仅提示 DX12 着色器编译在本仓库中文路径下有隐患。build/tests 下无 gpu 用例的历史 LastTest.log。

## 未完成项
- 补建 13 个未建成 target（batch_norm_inference, bn_batch_crosssample, conv2d_benchmark, cpu_benchmark, cpu_benchmark_dx12, training_e2e, concat_layout, channel_slice, elementwise_add, sppf, backward_tiling, data_flow, sppf_conflict）并逐个运行
- 定位 test_gpu_backward 0xC0000409 与 stderr Mismatch（index 0: 0 vs 0.0454656）
- 决定 test_gpu_backward_routing.cpp 是否补 target 或删除

## 遗留风险
- 并行会话正在改 CMakeLists.txt/cmake/Variables.cmake（git 工作树脏），本基线的 d9425474+脏树状态会漂移
- 6 个 exe（batch_norm_fp16/conv2d/conv2d_gemm/batch_recording/backward_tensor + 其它 20:2x 产物）为并行会话 20:2x 产出，库在本轮已重链但 exe 未重建，属陈旧链接
- 13 个目标未建成，其可跑性未知；GPU 用例全集基准尚不完整

## 下一步建议
父会话据本表决定 T10.4 排序：先补 13 个未建成 target 的构建（建议按 3–4 个一批，每批 ≤8 分钟），修 test_gpu_backward 崩溃后，再谈 GPU 用例全集门槛。

# T10-t10-4-build-质量轮

生成时间：2026-11-21T04:45:18.146Z
> 会话：s-9d0c736af4

## 本轮目标
只读复核 T10.4 第 1 部分（13 个未构建 target 补齐构建 + 1 个孤儿 target + 三缺陷 + CMake 配方）、demo 预算 4→32、文档回填三块改动；独立复跑 ctest/demo/acceptance/两缺陷用例/锚点，核对方案与 gpu_backend 数字，给出通过与否。

## 变更文件
- E:/文档/work_space/C++/My_lib/build/qa_t10_4_q1_ctest.log — 本轮全量 ctest 原始输出（只读取证，build/ 已忽略）
- E:/文档/work_space/C++/My_lib/build/qa_t10_4_q1_backward.log / qa_t10_4_q1_routing.log / qa_t10_4_q1_demo_f1.log / qa_t10_4_q1_acc_t*_f*.log — 复跑取证日志（只读轮未改源码/文档/CMake）

## 关键决策
- postprocess.md 的 12 条 MISMATCH 中 4 条（tests/ai/neural_network/CMakeLists.txt:2561/:2580/:2599/:2623）是本轮 +13 行（两 bench set_tests_properties）造成，不是并行会话；checkpoint 归因错误，应改锚点为 :2574/:2593/:2612/:2636
- GL 豁免的「既有」不成立：11-20 的 9/9 台账未写 -C Release（VS 多配置缺省可能跑 Debug），没有 Release fp16 GL 例通过/失败的时间戳日志；§1 G1/§1.2 的「既有」措辞需改为「2026-11-21 首现、根因未定性」，或补 GL 设备与日期的可判定证据
- 方案 §6/手册 §9.1 的「补齐 13 个缺失 target」措辞与「30→31 target」矛盾：13 个 target 在 HEAD 已定义（只是无 Release exe），应写「13 个未构建 target 的构建 + 1 个新增孤儿 target」

## 验证方式与结果
1) ctest -N=31；全量 ctest -R ^test_gpu_ = 31 跑、29 Passed/2 Failed、Total 908.61 s（文档 920.12 s，差 1.25%，来自 GL bench 494.75 vs 509 s）；失败恰为 #100 test_gpu_batch_norm_fp16（9 例 8 过，bn_inference_on_vs_cpu_gl max_ratio=1.39491 超限=500/8192 bound=8.70732e-05，GL renderer=AMD Radeon(TM) 610M）与 #109 test_gpu_cpu_benchmark（GL 训练 epoch0 28.879129→epoch1 245.569809→last 245.543198 平台化；:283 rel<0.5 与 :286 gpu.last<gpu.first-1.0 双失败），DX12 臂 #110 369.92 s 全绿。2) 三缺陷：Rebuild 后 test_gpu_backward.exe MaxPool2d Backward backend=DirectX12 max_diff=0.00e+00 PASS、EXIT=0；routing 7/7 PASS、EXIT=0，git log -S test_gpu_backward_routing -- '*CMakeLists.txt' 零提交；pool_backward_{dx,gl}.h 最后改动 81d5e15e(2026-08-23)、git status 未改，SAME pad 参考与 DX/GL shader 公式逐字一致；0xC0000409 修法在测试 main 预热 print、库侧未改，风险已挂账方案 §10-7。3) 预算：重建 run_yolov8 后 demo --frames 1 ⇒ budget=32(core=32 max=64)、plan_hash=3438dcde6ccf0240、bitmap_version=0dd58424a8453268、校验和 0x9427604722699381522 一致=是、帧 3055.76 ms、EXIT=0；test_v3_acceptance --entry onnx --threads 4 ⇒ 041c8bda42cf7007 ALL PASSED failures=0，--threads 32 ⇒ 3438dcde6ccf0240 ALL PASSED；3 次 f3 中位 t4=9535 ms vs t32=9345 ms（1.020×），与 summary 的 1.03× 同量级（无实质提速）。4) 锚点：方案 287/287 PASS、gpu_backend 81/81 PASS、demo 56/56 PASS、postprocess 160/172 MISMATCH=12。5) 范围：本轮仅 tests 两文件+两 CMakeLists+run_yolov8+两份文档；CMake diff 为 8/0 与 95/0（零删除）；11:00 后仓库内仅这些文件 mtime 变化；未碰 rhi/vk/runtime/thread_pool/v3 生产码/infer_rev.h/顶层 CMake（mtime 均早于 11-21 11:00）。

## 未完成项
- postprocess.md:439 四个 tests CMakeLists 锚点改 2574/2593/2612/2636（只读轮未改，交 lead）
- fp16 GL 例「既有」证据补/改措辞（方案 §1 G1:35、§1.2:61、§1.2 尾:64；gpu_backend §9.1:297-299）
- 「13 个缺失 target」措辞（方案 §6:213、gpu_backend §9.1:291）
- T10.4 第 2/3 部分（13 键逐算子对拍、两干净窗 bench、无 DISABLED/容差泄漏）未做，质量门未勾选

## 遗留风险
- fp16 GL 例 11-20 9/9 台账与 11-21 Release 失败并存；GL 相关源码 mtime 均在 11-20 20:47 前，若 11-20 跑的确是 Release，则存在并行未提交改动或 GL 设备差异导致的回归，未定性前不能写成「既有」
- 文档时间数字 920.12/509/367.44 与本轮 908.61/494.75/369.92 属环境波动，非事实冲突；后续引用建议标批次
- 0.42 s/帧来源为 ui-camera 检查点（临时目录），140 GFLOPS 基线无源码出处；仅作诊断，不进性能门
- 本轮全量 ctest 用重建前 exe；12:13 对 tests CMakeLists/routing 的末次编辑已通过定向重建+复跑（7/7、EXIT=0、ctest -N=31）消化，无残留 stale exe

## 下一步建议
lead 先做三个小修：①postprocess.md 四锚点 +13；②fp16 GL 豁免改为「首现/未定性」并记 GL renderer=AMD 610M（或补 11-20 Release 日志）；③「13 个缺失 target」措辞。修完即可把 T10.4 第 1 部分判为通过并开第 2 部分：13 键逐算子对拍以本轮已全绿的 13 键 GPU 用例为基线输入，bench 用本轮的 WORKING_DIRECTORY=仓库根口径 + [BENCH-ENV]。

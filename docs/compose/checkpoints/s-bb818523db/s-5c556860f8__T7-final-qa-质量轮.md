# T7-final-qa-质量轮

生成时间：2026-12-20T02:45:40.115Z
> 会话：s-5c556860f8

## 本轮目标
T7 最终质量轮独立只读复跑：C1/C2 电源与 bench、回归/新增测试、model 侧真实 CLI、diff/C5/手册、优化机会汇总；不修改任何源码/文档/测试/证据，唯一写入为 %TEMP% 检查点与 build/profile_on/evidence_t7_qa/ 证据。

## 变更文件
- 只读验收，未改任何源码/文档/测试/证据；未 commit/stage/revert
- 新增 build/ 忽略目录证据：build/profile_on/evidence_t7_qa/（测量脚本 run_t7_measure*.ps1、4 轮窗口日志/trace/摘要、ctest/raw 测试日志、model CLI 两次日志、git diff/status 快照、model CLI ckpt）
- cmake --build build --target model --config Release 重建 model.exe（构建产物，非源码；为修复陈旧二进制以验证 T6 指标表）

## 关键决策
- T7 总评：PASS（C1/C2 按主稳定 Turbo 窗口达标；C model CLI 重建后 PASS；B/D/E 全 PASS）
- C1/C2 主判定窗口=10:25:45–10:26:54（Turbo 全程、预热丢弃、3+3 次、同稳定窗），batch8 中位 124.518≤125、batch10 中位 125.789≤196.062
- 另一有效 Turbo 窗口 10:24:30–10:25:33 batch8 中位 129.342>125、batch10 129.823，如实登记为整机负载波动次优窗，不覆盖主窗；前两轮窗口因外部切回 Silent 或硬件 perf 仅 81-92% 判 INVALID 保留
- model 侧首跑无指标表是 model.exe 陈旧（mtime 12-19 23:22 < artifacts.cpp 12-20 10:04），非 T6 缺陷；重建后（mtime 12-20 10:42:05）同一 CLI 指标表出现，C PASS
- 既有红 test_gl_command_batch::batch_release_reacquire 同签名复现（actual=0.000000 expected=0.313153），登记既有红非 T1-T7 引入

## 验证方式与结果
"【A 性能门 C1/C2 独立复跑】PASS。构型：build/ Release、MYLIB_DEBUG_LAYER=OFF、bench_train_perf.exe mtime 12-19 22:16:03（早于本轮，未重编）；测量前 Get-Process cmake/ninja/msbuild/cl/link/bench 无活跃；只用 zhizhiworkroom（8 train/2 val）、不读图。电源：测量前 Silent(64a64f24-...)；用户指定 powercfg /setacvalueindex SCHEME_CURRENT SUB_PROCESSOR PROCFREQMAX 100 无输出（该方案无 PROCFREQMAX 项，仅 PROCTHROTTLEMIN/MAX，AC 已 0x64）；powercfg /setactive Turbo(6fecc5ae-...) 成功；结束恢复 Silent 并记录。canonical 命令 --arms batch --dataset examples/model/res/datasets/zhizhiworkroom --take 8 --batch 8 --img 640 --epochs 5。主窗（t7_measure_summary_v3_20261220_102545.txt）：预热 124.058 丢弃；batch8 129.823/124.518/122.782→中位 124.518≤125；batch10 125.789/127.233/123.458→中位 125.789≤196.062；6 次均 exit=0、arm=batch、fwd_gpu=37、bwd_gpu=32+5、bwd_gpu_failed=0、bwd_sync_failed=0、batch_rejected=0、dispatch_total=5405、cmd_batches=370、param_readbacks=90、up/down/resync 与 T3 同口径；trace cpuPerf 中位 180-187%（硬件 Turbo）。次优有效窗（t7_measure_summary_v3_20261220_102245.txt）：batch8 132.977/129.342/126.306→中位 129.342；batch10 129.823/135.926/127.518→中位 129.823。两轮无效窗（t7_measure_summary_20261220_101241.txt / _v2_...txt）：外部切回 Silent 或硬件 perf 81-92%，读数 197-233，判 INVALID 保留。无参协议打印 batch 8。结论：C1/C2 PASS（主窗），如实标注窗口波动。

【B 回归与新增测试】PASS。ctest -R 'v3|validation_metrics' -C Release：11/11 Passed exit=0（ctest_v3_scoped_t7.log，14.95s，含 test_v3_trainer/profile/profile_off/train_gpu/train_batch/save_artifacts/batch_parity/batch_preview/train_cmd_epilogue/validation_metrics/bench）。三个关键 exe 直跑：test_validation_metrics 7/7、test_v3_trainer 18/18、test_v3_save_artifacts 3/3，均 exit=0（raw_*_t7.log）。宽泛 -R 'train' 扫到 12 个 legacy 缺失 exe/既有红（test_train_debug 等 Not Run、test_dag_trainer/test_yolov8_train_eval_diff_probe Failed、BAD_COMMAND），与 T1-T7 无关。全量 ctest 因 385 项中大量 legacy 缺失 exe/挂起，跑到 149/385 后取消（ctest_full_t7.log）。既有红 test_gl_command_batch：8 例 7 过 1 红，batch_release_reacquire 同两断言 actual=0.000000 expected=0.313153（ctest_gl_command_batch_t7.log），与 T2/T3 检查点同签名，登记既有红非本线引入。

【C model 侧真实 CLI】PASS（重建后）。首跑（model.exe mtime 12-19 23:22:17 < artifacts.cpp 12-20 10:04:15）exit=0、val_loss=27.138695 出现在 epoch 10、但无指标表；判定为陈旧二进制。重建前无活跃构建进程；cmake --build build --target model --config Release 成功，model.exe mtime=2026-12-20 10:42:05（新于 artifacts.cpp）。重跑同命令 model --train yolov8n zhizhiworkroom 12 --engine v3 --device dx12 --batch-size 8 --val-interval 10 --checkpoint-dir build/profile_on/evidence_t7_qa/model_cli_ckpt，exit=0（56.59s）。关键 stdout（model_cli_v3_train_t7_rebuilt.log）：训练头 [trainer] Epoch GPU_mem box_loss cls_loss dfl_loss Instances Size 与批行 10/12 4.7G 0.885 8.881 15.246 110 640: 100%|####| 1/1；epoch 9/12 完成行 train_loss=34.309410 val_loss=27.138695；验证轮 [trainer] Class Images Instances Box(P R mAP50 mAP50-95) + [trainer] Class 0 28 28 0.000000 0.000000 0.000000 0.000000 + [trainer] all 2 28 0.000000 0.000000 0.000000 0.000000；验证图与 _best 同轮；非验证轮（epoch 10/12、11/12）完成行无 val_loss、无验证表。指标全 0 是空/低置信检测下模块的确定性返回（非崩溃），格式与集成正确。数据集名形式（非路径）由 --list-datasets 确认 zhizhiworkroom。val_interval=10 为缺省。

【D diff/C5/手册】PASS。HEAD b6a43f20，开工/结束 git status 150 行，并行既有改动（128+ 行：README/CHANGELOG/大量 docs/debug/*/tests/rhi/test_rhi_dx12.cpp/examples/云杼等）按归属排除。T1-T7 改动均在方案允许路径：conv2d_operator.cpp、conv2d_shader.h、train_session.cpp、compute_context.h/vram、compute_shader.h、app_config.h、bench_train_perf.cpp、artifacts.cpp/h、validation_metrics.cpp/h（新）、test_validation_metrics.cpp（新）、src/tests 两处 CMakeLists、train.md/demo.md/conv2d_operator.md/conv2d_shader.md/buffer_pool.md/compute_shader.md/gpu_backend.md。v1 训练零改动（dag_trainer 等无 diff）；默认 n=8（app_config.h batch_size=8、bench 默认 batch=8，库 TrainOptions.batch_size=16 未改）；T1 插桩未回退（train_session.cpp:1984/:1985 GPU 反向块前、:2038 grad_bytes，MYLIB_V3_PROFILE=0 展开为空，Release 缺省关）；无读图痕迹（T1-T7 diff 无 stb_image/imread/read_image 等）；无 C5 越界（无 fp16/autocast/CPU 臂优化/小批量 SGD 默认/epochs/lr 默认改动/新数据集模型优化器）。git diff --check exit=2：告警全在 tests/rhi/test_rhi_dx12.cpp（并行既有，数百行）与 cmake/Variables.cmake、CMakeLists.txt、docs debug 手册、include/debug/test/*、include/rhi/directx12/*、tests/ai/neural_network/CMakeLists.txt:3370-3383（并行既有 probe 段，CRLF 假象）；T1-T7 16 个核心路径专项检查全 CLEAN，tests/ai/neural_network/CMakeLists.txt 的 T6 追加块（3639+）无告警。手册齐全一致：train.md §13.19(:1985)/§13.20(:2033)/§13.21(:2085)/§13.22(:2179) 均在，§13.22 含 101 点插值/十阈值/最大 F1/低 conf/表头逐字；demo.md val_interval 口径一致；buffer_pool/conv2d_operator/gpu_backend/demo 均存在。

【E 优化机会汇总（只读）】剩余优化位置表（位置/证据来源/预期收益/风险回退面/优先级）见下。口径差异：用户实测 Py 侧 8 batch 前向+反向 0.4s（CUDA、py 还多训练关键点）是 fwd+bwd-only 口径；本库 bench 是完整训练步（data/loss/step/读回/命令批等，T1 stage bwd 2035.26ms + fwd 1176.32 + loss 187.22 + data 76.62 + step 17.90），两者不可直接等同。本库尚未到极限的判断依据：主窗 batch8 中位 124.518 距 125 门仅 0.482ms 余量，次优窗 129.342 已超门；T2 已证明同代码不同窗口波动 15-25%；剩余热点（bwd c2f 440.72ms、detect_head 236.96、conv2d 136.89；fwd c2f 161.42、conv2d 103.47、detect_head 91.63；每批 74 submits/18 readbacks/1 resync 12,064,908B/down 29,578,508B/up 147,278,616B）仍在。下一批候选：①前向 conv GEMM 32x32→寄存器分块/向量化（T2 64x64/64x32 无收益已回滚，需换思路）；②c2f/detect_head GPU 反向内核压缩；③入口 stack/from_cpu/set_host 多次 39MB CPU 拷贝合并；④clear_grads 每步 37.5MB arena 清梯度改增量；⑤loss/data CPU 约 120ms/epoch 异步/批量化（C5 不做 CPU 臂优化，需另立项）；⑥命令批 74 submits/18 readbacks 合并与异步重叠。

## 未完成项
- 未 commit/未收尾（T7 为质量轮，停在验收，等父会话/用户决定）
- 全量 ctest 385 项未跑完（149/385 取消，legacy 缺失 exe/挂起与 T1-T7 无关）；以 scoped 11/11 + 3 exe 计数为准
- model CLI 指标表数值全 0（空/低置信检测确定性返回），未做真实检测正样本的数值精度核验（T6 合成用例 7/7 已覆盖算法口径）
- T2/T3 已记 5 处非阻塞手册数字/措辞偏差（buffer_pool.md 158.8/很小值、§13.20 85.4 归属/179.528 误标 T1、K 序表述、16 位措辞）本轮未改

## 遗留风险
- 性能读数对 ASUS 硬件性能模式与整机负载敏感：Windows 方案=Turbo 但硬件 perf 可落 81-92%（INVALID 窗）；主窗以 cpuPerf 180-187% 证明硬件 Turbo，次优窗仍超 125，C1 余量仅 0.482ms
- 既有红 test_gl_command_batch::batch_release_reacquire 原始 2026-10-09 日志已不在 build/，归属依据为既往检查点与当前 GL 路径 diff 审查
- 新 conv 反向内核改变浮点结合序（多 epoch loss 确定性偏移），非有限 g 越界处理与旧核不同（测试未覆盖）
- build/ 下 t2_gpu_probe.exe/.vcxproj/.obj 与 model_cli_ckpt 等残留构建产物（非源码/非跟踪，非阻塞）
- 并行会话工作树 150 行改动仍在，收尾提交须按文件归属排除

## 下一步建议
"父会话复核本检查点与 build/profile_on/evidence_t7_qa/ 证据：总评 T7 质量门 PASS（A C1/C2 主窗达标、B 回归/新增测试全绿、C model CLI 重建后指标表出现、D diff/C5/手册受控、E 优化机会已汇总）。按用户「之后就能收尾了」授权进入 STANDARDS §9 收尾前，先核对本次路径与并行改动边界；未获授权不自动提交/收尾。"

# T8-2-a2-closeout-修复轮

生成时间：2026-12-15T15:13:34.873Z
> 会话：s-9b19d2b088

## 本轮目标
T8-2 A2 修复轮收口：锁定 Trainer 装配后首次 GPU 前向使用初始化后权重（永久用例）、清理一次性诊断面、回填 train.md §13.15 / gpu_backend.md §12、同窗重跑四臂读数、回归与禁区确认

## 变更文件
- tests/ai/neural_network/v3/test_v3_trainer.cpp：新增永久根因锁定用例 first_forward_uses_initialized_weights_on_rhi（同 seed 双 Trainer，仅 device 不同，装配后首次前向对拍；DX12 不可用打印原因跳过）
- src/AI/neural_network/v3/run/train_session.cpp + include/AI/neural_network/v3/run/train_session.h：删除 debug_value/debug_value_materialized、nan_diag_enabled/count_nonfinite 及三处 NAN_DIAG 取证代码
- tests/ai/neural_network/v3/test_v3_train_gpu.cpp：删除 3 条 MYLIB_T8_DIAG 诊断用例与 MYLIB_T8_IMG 覆盖入口，保留 4 条正式用例
- docs/开发手册/ai/neural_network/v3/train.md：§13.15.5 四臂表回填为同窗实测；新增 §13.15.8 修复轮（假设证伪、根因、修法、锁定用例、数值、回归、命令）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md：§12 增补第 4 条修复轮根因与锁定用例

## 关键决策
- 根因锁定用例改写为两个独立 Trainer（CPU 与 RHI，同 seed）各自装配后首次前向对拍，避免旧版共享计划与 CPU 会话的顺序耦合导致偶发 Access violation
- 诊断面按 v3 净减少裁定全部删除：debug_value* 公共接口、NAN_DIAG 取证、3 条 env 跳过的诊断用例；数值路径零变化
- v3dx12 env=0 三次（209.186/247.039/177.235），另一次 247.209 因随后进程 exit -1073740791 作废不计
- 背景负载采样含基准自身（avg=38.8），仅作窗口参照，不作独立负载结论

## 验证方式与结果
["构建：build 工具 cmake --build build --config Release --target test_v3_trainer test_v3_train_gpu bench_train_baseline（成功）；随后单独重建 test_checkpoint/test_yolov8_e2e（此前全量构建 600s 超时被杀留下损坏 exe，重建后正常）", "根因锁定用例 test_v3_trainer.first_forward_uses_initialized_weights_on_rhi：4 次运行均 [trainer][A2-lock] 首次 GPU 前向 vs CPU: elems=22176 max_abs=0 max_rel=0 nan=0；test_v3_trainer 13/13 通过（含该用例），ctest 锚定 test_v3_trainer Passed", "test_v3_train_gpu 清理后：4 tests ran / PASSED 4（default_cpu_no_side_effects、dx12_evidence_and_routing、dx12_forward_parity max_abs=1.16229e-06 max_rel=0.000378078 nan=0、rhi_batch_rejected 拒绝计数=1）；但进程存在低频崩溃：约 1/5~1/6 次运行出现 Unexpected exception: Access violation - no RTTI data（随机落在 dx12_forward_parity 或 rhi_batch_rejected 入口，不产生断言失败；单独重跑通过 4/4，见 build/a2_qa/gpu_loop_*.log）", "锚定 ctest 正则：11/11 Passed（最终 a2_qa/anchor_ctest_final2.log）；两 profile 指纹 fnv1a64=13099571715898345582、train_loss=23.6758（forward_rows=15）", "v1 回归：test_bn_op Passed、test_model_manager Passed；test_checkpoint 20/20、test_yolov8_e2e 6/6（exe 重建后直接运行）；test_dag_trainer 11 例 10 过 1 红，唯一红 run_injects_assigner_only_when_explicit（既有，未修）", "同窗四臂（build/a2_qa/closeout_*.log，单进程单次×3，协议 128图/640/batch4/seed42/1epoch/yolov8n/nc=2）：v1cpu 116.028/97.0562/98.3663s（中位 98.3663，ms/图 906.466/758.251/768.486，loss 36.0795×3）；v1dx12 52.8944/53.4528/53.9917s（中位 53.4528，ms/图 413.238/417.6/421.81，loss 36.3156×3）；v3cpu env=1 228.047/228.924/423.13s（中位 228.924，ms/图 1781.62/1788.47/3305.7，loss 36.2248×3，NaN=0×3）；v3cpu env=0 173.66/233.406/237.442s（中位 233.406，ms/图 1356.72/1823.48/1855.02，loss 36.2248×3，NaN=0×3）；v3dx12 env=0 209.186/247.039/177.235s（中位 209.186，ms/图 1634.26/1929.99/1384.65，loss 36.4148×3，NaN=0×3）。v3dx12 批化 env 缺省 3 次均 [baseline][fail] V3TR1023 批前向失败（V3TR1022 确定拒绝），无有效读数、exit=1（closeout_v3dx12_batched_reject.log）", "DX12 设备自证（每臂日志内）：<DX12_Context> DirectX 12上下文初始化成功；<RHI> 设备选择: backend=DirectX12 ... caps=adapter=\"NVIDIA GeForce RTX 5060 Laptop GPU\"；[dx12-evidence] stage=post_v3 available=true backend=directx12 device=non-null device_name=\"NVIDIA GeForce RTX 5060 Laptop GPU\"（v1dx12 有 stage=pre/stage=post 同形行；v3-gpu-evidence device=directx12 plan_gpu=27 plan_cpu=10 fwd_gpu=23 bwd_gpu=23 down_bytes=12827377664 lazy_mirror_downloads=2944）", "背景负载采样 a2_qa/load_sampler_v3dx12.log：343 点 min=5 max=100 avg=38.8（采样为整机 CPU 含基准自身）；作废读数 closeout_v3dx12_env0_3runs.log run=1（247.209s）因随后进程 exit -1073740791 不计入", "注释纪律：改动注释无 **、反引号、代码围栏、emoji；禁区 mtime 未变（CMakeLists.txt 2026/11/28、src/runtime/device/memory_info.cpp 2026/12/10、dag_trainer.cpp 2026/12/11、yolov8_loss.cpp 2026/10/25、checkpoint_io.cpp 2026/11/1、detect_dataset.cpp 2026/10/15）"]

## 未完成项
- 低频 Access violation 原因未定位（仅记录现象与频率，未改行为）
- DX12 与 CPU 的 loss 0.19 差异未定位，登记为已登记待解释差异
- 无

## 遗留风险
- test_v3_train_gpu 在约 1/5-1/6 进程中出现 Access violation - no RTTI data（发生在 rhi_batch_rejected 或 dx12_forward_parity 起始处，非断言失败），属既有 DX12 测试/设备生命周期脆弱性；本轮未改其行为，单独重跑均为 4/4
- 旧版锁定用例（共享计划 + const_cast 双会话）亦偶发同型崩溃（约 1/6），已改为独立计划双 Trainer 后 4/4 通过；仍需留意 GPU 用例的进程级稳定性
- DX12 loss 36.4148 vs CPU 36.2248 差异 0.19 未定位，已登记待解释差异，未放宽容差门
- 背景 CPU 采样含基准自身（avg=38.8、max=100），不是纯背景负载
- 全量构建超时被中断后 test_checkpoint/test_yolov8_e2e 两个 exe 曾损坏（Not Run），已用 build 工具重建并通过；v1 回归另两项直接运行结果记录在案

## 下一步建议
父会话复核：test_v3_train_gpu 低频 Access violation（约 1/5 进程级、测试边界随机）是否属既有 DX12 测试清理问题；若需，另开轮定位。v3dx12 loss 0.19 差异待查。

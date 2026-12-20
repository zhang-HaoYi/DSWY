# T5-v3-output-val-实现轮

生成时间：2026-12-19T14:18:09.097Z
> 会话：s-a6dd9fc60f

## 本轮目标
v3 训练输出 YOLO 风格化 + val_interval/val_loss 修复

## 变更文件
- include/AI/neural_network/v3/train/train_plan.h — TrainOptions 增加 val_interval=1（0 关闭、仅 (epoch+1)%val_interval==0 的 1-based 轮次验证）
- include/AI/neural_network/v3/train/trainer.h — EpochStats.val_available；trainlog 显示辅助声明/实现入口（LossBreakdown/parse_loss_window/progress_bar/format_duration/format_epoch_header/BatchLine/format_batch_line）
- src/AI/neural_network/v3/train/trainer.cpp — 验证条件门控（evaluate_val && val_interval>0 && due && val_indices 非空）；epoch 头行 + 每批 YOLOv8 风格行；v1 Yolov8Loss 批次窗口只读解析、每批清窗、epoch 加权运行均值；GT 实例数逐样本/批化双路径；GPU_mem query_vram（CPU/不可用 = ---）；log_every=0 不产头/批行；保留 epoch 完成行与批节拍证据行
- include/.../artifacts.h + src/.../artifacts.cpp — ArtifactsOptions.val_interval=1；验证图/指标仅在到期轮；best 仅 val_available&&has_val 用 val_loss，未到期不更新，无 val 划分/验证关闭保留 train_loss 回退
- examples/model/train/train_v3.cpp — cfg.val_interval/app_cfg 映射、evaluate_val=val_interval>0、art_opts.val_interval 透传
- tests/ai/neural_network/v3/test_v3_trainer.cpp — 新增 5 用例（interval=3 的 7 epoch 只有 epoch2/5 有 val_loss；interval=0 关闭；库侧缺省 1；解析/格式化辅助；log_every 门控含 log_every=0 无批行）
- tests/ai/neural_network/v3/test_v3_save_artifacts.cpp — stub_dataset 支持 val 划分；新增 validation_interval_gates_images_and_best（非到期轮无验证图且 _best 字节不变）
- docs/开发手册/ai/neural_network/v3/train.md — 独占核对/修复 §13.20 四项（16 位措辞→优化后 bench 输出；n00 forward 85.4 归属改为 on_agg_opt1 n36 detect_head 85.473 + 同窗 n00 39.221 + T1 ON 89.433；179.528 标注为 T2 17:20 开工基线、T1 权威 186.7255→196.062；1844/1893 历史 batch=10 注记）；§13.5 验证口径同步；§13.8 用例数 18；新增 §13.21 输出格式/val_interval/val_loss/Artifacts 门控/T6 入口/测试与 bench 读数
- docs/开发手册/ai/neural_network/v3/demo.md — v3 映射表 val_interval 行、验证图/best 门控说明、历史日志格式注记

## 关键决策
（无）

## 验证方式与结果
Release + MYLIB_DEBUG_LAYER=OFF；最终代码重建 test_v3_trainer/test_v3_save_artifacts/bench_train_perf/model 成功。13 项 v3 训练 CTest 独立复跑 13/13 通过（14.44s）：test_train_plan、test_train_session、test_train_loss_bridge、test_v3_trainer、test_trainer_onnx_export、test_v3_train_profile、test_v3_train_profile_off、test_v3_train_gpu、test_v3_train_batch、test_v3_save_artifacts、test_v3_batch_parity、test_v3_batch_preview、test_v3_train_cmd_epilogue。新用例读数：7 epoch/interval=3 仅 epoch 2/5 has_val=1、val_loss=22.6826/15.4486、val_samples=2，其余 has_val=0；interval=0 全 has_val=0/val_available=0；库侧缺省 1 每轮有 val；trainlog 批行输出 [trainer] 1/1 --- 0.734 3.207 14.081 4 64: 33%|###-------| 1/3 [00:00<00:00, 0.00s/it]，log_every=0 头行 0/批行 0；Artifacts interval=2：epoch1/3 无验证图且 _best 不存在/字节不变，epoch2/4 写验证图。最终干净 OFF bench（Turbo，zhizhiworkroom take=8/img=640/epochs=5，日志 %TEMP%\t5_bench_output\final_batch8_{1,2,3}.log、final_batch10_1.log）：batch8 median 114.071/116.771/115.654（三次中位 115.654 ≤125，C1 达标），batch10 median 116.535 ≤196.062（T1 权威 186.7255×1.05，C2 达标）；loss 轨迹 47.2747/42.3025/41.3352/38.5183/34.4005 与 T2 一致；测量前无活跃 cmake/ninja/cl/link/bench，存在空闲 MSBuild nodeReuse 工作节点（3s CPU 增量 0）。

## 未完成项
- src/AI/neural_network/v3/run/train_session.cpp:364 旧注释“=0 或很小值（保持后端缺省）”与修正后的 buffer_pool 手册不符；该文件不在 T5 写集（且被并行会话接触），本轮仅注释级遗留未改
- 本轮未做 model 侧真实 CLI 训练实跑（zhizhiworkroom 验证间隔/val_loss/输出格式的真实可见性留待 T7 质量轮或后续验证）
- T6 验证指标表（P/R/mAP50/mAP50-95）未实现；已留 EpochStats.has_val/val_loss/val_samples/val_available 与 Artifacts 到期门 + write_validation_image 的 targets/detections 入口

## 遗留风险
- 报告设备 GPU_mem 依赖 compute_context::query_vram；CPU/未初始化统一显示 ---，DX12/GL/VK 由 query_vram 分派，未在本机单独验证 GL/VK 显示
- best 在验证启用但首个验证轮前不产出 _best.onnx（按“未到期不更新 best”口径）；调用方若需首轮即产 best 须将 val_interval 设为 1
- 批行为库侧 print 行日志，无 tqdm live \r 刷新；log_every>1 时每个 log 点打印 epoch 运行均值（覆盖所有批）
- bench 读数受整机热/背景负载影响（本次 3 次 batch8 112.4–118.8 ms/图）；测量窗口与电源方案已记录
- MSBuild nodeReuse 空闲工作节点在测量时仍存在（CPU 增量 0），已如实记录

## 下一步建议
T6：在 Artifacts 验证轮（stats.has_val && val_available）复用检测 targets/detections 或新解码数据，库侧 print 输出逐类+all 的 P/R/mAP50/mAP50-95 表；仅验证轮输出，不改变验证图/现有指标口径与训练数值；补合成用例与 train.md 同步。之后 T7 独立质量轮复跑 C1/C2、回归与 model 侧真实输出。

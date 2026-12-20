# T13-fp16-route-a-实现轮

生成时间：2026-12-20T10:34:34.964Z
> 会话：s-74b49e076e

## 本轮目标
接通 v3 训练 fp16 路线 A（存储 fp16 + 计算 fp32）：TrainOptions autocast/loss_scale、Trainer/TrainSession 整 run precision_scope 与路线 A 钉住、upload_grad 按 active_dtype、复用 GradScaler（缩放/解除/丢步）、examples/model 真实映射、bench _fp16 臂、测试与手册同步；库侧缺省保持 fp32。

## 变更文件
- include/AI/neural_network/v3/train/train_plan.h：TrainOptions 新增 autocast=false、loss_scale_init=0、loss_scale_growth_interval=0（0→GradScaler 默认 65536/2000，与 v1 同义，不进 plan hash）
- include/AI/neural_network/compute/compute_context.h：precision_scope 改为保存/恢复进入前 fp16_storage_（嵌套安全；activate=false 仍不置位 no-op）
- src/AI/neural_network/v3/train/trainer.h + trainer.cpp：init 在 set_device 前建立整 run precision_scope 并钉 rhi::fp16_legacy_fp32=true（路线 A），析构 RAII 恢复；新增 autocast_active/loss_scale_enabled/loss_scale/skipped_steps；dPred 注入前 ×S，step 前 unscale_and_check，非有限丢步（不 step/不增 steps_/参数不变/不重传），OFF 轨短路；CPU autocast 告警 no-op
- include/AI/neural_network/v3/run/train_session.h + train_session.cpp：upload_grad 的 GPU 梯度缓冲按 active_dtype() 分配（OFF fp32 逐位不变；ON fp16 packed，upload 边界转换）；注释更新为 T13 精度由上层 scope 持有
- examples/model/app_config.h：新增 loss_scale_init/loss_scale_growth_interval 字段（0/0）；examples/model/train/train_v3.cpp：把 app_cfg.autocast/loss_scale 真实映射到 v3 TrainOptions 并打印路线 A/CPU no-op 日志（app_config.cpp 未改）
- tests/ai/neural_network/v3/test_v3_train_fp16.cpp（新增）+ tests/ai/neural_network/CMakeLists.txt：4 个用例（scope 嵌套、CPU 逐位 no-op、DX12 路线 A 钉住+单 epoch 对拍、GradScaler 增长/丢步），注册 test_v3_train_fp16
- tests/ai/neural_network/v3/bench_train_perf.cpp：臂名支持 _fp16 后缀（batch_fp16/persample_fp16/cpu_fp16），summary 增加 autocast/loss_scale_enabled/loss_scale/skipped_steps；同进程双 arm 作为 autocast A/B 口径
- docs/开发手册/ai/neural_network/v3/train.md：新增 §13.23 T13 设计/读数/轨迹/测试/风险；§13.13.6 历史 fp16 不做条目改为指向 T13。gpu_backend.md §12 新增第 8 条；demo.md 映射表新增 autocast/loss_scale 两行

## 关键决策
- 精度作用域由 Trainer 整 run 持有（覆盖 set_device 权重预热、前向、反向、sync_params_to_gpu、验证），T13 训练只走路线 A：rhi::fp16_legacy_fp32=true 钉住，析构恢复；不改变 v1 与 v3 推理默认行为
- bench A/B 用 `--arms batch,batch_fp16` 同进程顺序双 arm（epoch0 各自丢弃，各 arm epoch1–4 中位）；autocast 是运行级配置，不用 --ab-env 逐 epoch 翻转
- GradScaler 缩放点=dPred 注入前（逐样本/批化两条路径），解除点=optimizer.step 前；非有限→清零+减半+丢本步，语义与 v1 对齐；库层 autocast=false 或缺省时 scaler 未启用、整段短路
- 库侧缺省 autocast=false 保持 fp32 默认；examples app_config.autocast=true 真实映射并由 V3 消费（默认引擎 V1 不受影响）；CPU no-op 告警
- 为可验证性保留 loss_scale_init 测试入口（构造/容差对拍用 1/2；丢步用 2^24）；新增 v3 状态只读访问器

## 验证方式与结果
【构建】build 工具成功构建 test_v3_train_fp16/bench_train_perf/model，以及 test_v3_trainer/test_train_session/test_v3_train_gpu/test_v3_train_batch/test_v3_batch_parity/test_v3_train_cmd_epilogue/test_v3_batch_preview/test_grad_scaler/test_fp16_convert/test_gpu_parity_fp16/test_gpu_parity_ops/test_gpu_parity_fallback/test_yolov8_fp16_e2e/test_fp16_ops/test_gpu_batch_norm_fp16/test_dag_trainer/test_gpu_training_e2e/test_op_parity_operators/test_op_parity_fusion。一次构建超时中断造成 test_gpu_parity_ops.exe 截断（2MB），已重建并复跑通过。
【干净 batch8 3 次中位】Release、MYLIB_DEBUG_LAYER=OFF、Turbo 6fecc5ae、DX12、zhizhiworkroom take=8/batch=8/img=640/yolov8n/epochs=5、无 val/预览，命令 bench_train_perf --dataset examples/model/res/datasets/zhizhiworkroom --take 8 --batch 8 --img 640 --epochs 5 --arms batch,batch_fp16（同进程 batch→batch_fp16，每 arm epoch0 丢弃，epoch1–4 取中位）：run1 fp32=125.121 / fp16=341.942；run2 117.195 / 341.793；run3 121.883 / 365.043；3 次中位 fp32=121.883、fp16=341.942（fp16/fp32=2.81×）。每次 fp16 arm autocast=1、loss_scale_enabled=1、loss_scale=65536、skipped_steps=0、fwd_gpu=37、bwd_gpu=32+5、0 CPU 回退、dispatch_total=3835；fp32 dispatch_total=4860。13-epoch 同进程 A/B：fp32 median=127.887、fp16 median=345.420（2.70×），dispatch 12636 vs 9971，skipped=0。
【环境】三次运行窗口 18:30–18:32：电源 Turbo 6fecc5ae；CPU % Processor Performance 166–178；GPU RTX 5060 Laptop 8GB，SM 时钟采样 2422–2467MHz、显存 12101MHz、util 61–77%、温度 63–68°C、power 29–93W；无 cmake/MSBuild/cl/link/ninja 活跃构建，无其他 bench/test 进程；LM Studio 空闲（2 进程，约 1.9GB）。跨窗口绝对读数不纯归因。
【loss 轨迹（13-epoch）】fp32 47.2747/42.3025/41.3352/38.4803/34.9219/33.5804/31.2849/28.6327/27.2321/23.8791/20.0614/16.4374/13.3282；fp16 46.1486/43.3818/40.9295/36.8399/36.7446/34.7058/30.7734/27.2986/26.6615/24.9933/19.8784/17.1334/13.6066；按 T2 先例登记确定性轨迹偏移，不作多 epoch 容差门；skipped=0，非丢步引起。
【测试】test_v3_train_fp16 4/4（scope 嵌套；CPU no-op loss 6/6 与 20 参数张量逐位 diff=0；DX12 batch loss max_abs=8.997e-3/max_rel=3.13e-4、params max_abs=2.379e-5（近零元素 max_rel=0.106、ref_scale=4.6）、0 NaN、fwd_gpu=5/bwd_gpu=4+1、路线 A 钉住且析构恢复；scaler S 1→2；S=2^24 丢步 nanGrad=567/skipped=1/steps=0/参数逐位不变/S→2^23）。exit=0：test_v3_train_gpu 5/5、test_v3_batch_parity 3/3、test_gpu_parity_fp16 ALL PASSED、test_gpu_parity_ops PASS=44 FAIL=0 SKIP=0 N/A=1（回退12行 FAIL=0）、test_gpu_parity_fallback ALL PASSED、test_yolov8_fp16_e2e 2/2、test_v3_trainer 18/18、test_train_session 5/5、test_v3_train_batch 7/7、test_v3_train_cmd_epilogue 2/2、test_v3_batch_preview 8/8、test_grad_scaler 6/6、test_fp16_convert 8/8、test_gpu_training_e2e 1/1、test_op_parity_operators rows=15 cases=93 failed=0、test_op_parity_fusion rows=9 cases=15 failed=0。exit=1 既有/边界：test_dag_trainer 10/11（既有红 run_injects_assigner_only_when_explicit）；test_gpu_batch_norm_fp16 8/9（GL bn_inference_on_vs_cpu_gl，1 half-ULP 边界，gpu_backend.md §9.1 已登记）；test_fp16_ops 32/33（GL upsample_backward_on_vs_cpu worst_tol_ratio=1.01152 稳定复现，DX12 全过；本轮未改 upsample/BN 算子）。examples 映射冒烟：model --train t13-v3-smoke 123 1 --device dx12 --engine v3 --batch-size 1 --lr 0.02 --log-every 1 exit=0，日志 [v3] 混合精度 autocast=开启：路线 A（存储 fp16 + 计算 fp32）；loss_scale_init=0.000000, growth_interval=0，train_loss=28.887331。
【diff】git diff --check 对 T13 全部文件 exit=0；diff 范围：train_plan.h、compute_context.h、trainer.h/trainer.cpp、train_session.h/train_session.cpp、app_config.h、train_v3.cpp、bench_train_perf.cpp、test_v3_train_fp16.cpp（新）、tests/ai/neural_network/CMakeLists.txt、train.md/gpu_backend.md/demo.md。未改 v1 训练、数据集、CPU loss/data、算子；并行未提交改动保持不动。

## 未完成项
- E1 ≤100 ms 必达未达成；T13 路线 A 纯接线 fp16 反而约 2.7–3.0× 慢于 fp32（fp32 3 次中位 121.883，fp16 341.942），原因是现有 fp32-only 快路（conv bwd GEMM/c2f/detect_head 融合/BN fast 等）在 fp16 下回退旧核；native half/补 fp16 快路属 T14
- GradScaler 状态（S/healthy）未写入 v3 checkpoint（v1 同款：续训按配置重新初始化）；app_config 新增 loss_scale 字段无 UI/CLI 入口，仅库侧透传
- 未重建/未复跑的部分 v3 测试：test_train_plan、test_train_loss_bridge、test_v3_train_profile(_off)、test_v3_save_artifacts、test_trainer_onnx_export 等（不在本轮回归重点列表，但受 v3 train 库头变更影响，质量轮建议补跑）
- test_fp16_ops 的 GL upsample 边界失败与 test_gpu_batch_norm_fp16 的 GL BN 边界失败未修（非 T13 改动算子；需质量轮确认既有归属）；test_dag_trainer 既有红未修
- examples/model 冒烟台产物落在 build/bin/Release/model/res/models/t13-v3-smoke（工作区外构建目录），未清理；未打 git add/commit/checkout/reset/clean

## 遗留风险
- T13 默认示例 V3（app_config.autocast=true）将真实走 fp16 路线 A，在 T14 前可能显著慢于 fp32；库侧 TrainOptions 缺省 false 不受影响；是否调整示例缺省需父会话裁定
- 多 epoch loss 轨迹确定性偏移（13-epoch fp32 末值 13.3282 vs fp16 13.6066；中途相对差可到 5%+），非语义改动，但需 T18 对拍/登记口径
- precision_scope 嵌套语义从无条件复位 false 改为保存/恢复；v1 既有单层 scope 与 v3 推理顶测通过，但嵌套场景需质量轮复核
- fp16 路线 A 下 `upload_grad` 按 active_dtype 分配；若调用方在 Trainer scope 外直接使用 fp16 存储（如测试/探针），需自行持 scope 或仍为 fp32（当前测试均按显式 scope/路线）
- GL 侧既有 1 half-ULP 边界失败（BN/upsample）会污染本机回归结论；DX12 侧相关测试全过
- 工作区并行 OpenGL/RHI 改动仍在；本轮构建时一次超时导致 test_gpu_parity_ops 截断，已重建修复；后续并行重建可能再次影响测试产物，需按帧/时间窗口甄别
- 功耗/窗口敏感：本轮 fp32 121.9–125.1 ms/图落在可接受窗口；此前 18:09 曾有 CPU perf≈81% 的 240–260ms 无效窗，读数须按同窗 A/B 归因

## 下一步建议
质量轮（只读）建议：①复核 diff 与源语义（TrainOptions 字段、precision_scope 嵌套、Trainer scope/路线 A pin、upload_grad active_dtype、GradScaler 两条路径缩放/解除/丢步、examples 映射与 CPU no-op）；②独立重建并复跑 test_v3_train_fp16 与回归重点列表（含未跑 v3 测试），复核 GL 边界失败是否既有；③独立复跑干净 batch8 3 次中位与 13-epoch A/B，记录环境与窗口，确认 T13 性能结论（预计 fp16 显著慢，E1 留给 T14）；④复核手册 §13.23/§12 第 8 条/demo 映射与 diff 范围、git diff --check；⑤检查是否需要在 T14 前把示例 V3 autocast 缺省改回 false（当前按 UI 映射 true，库缺省 false）。父会话按用户 18:40 移交要求收口。

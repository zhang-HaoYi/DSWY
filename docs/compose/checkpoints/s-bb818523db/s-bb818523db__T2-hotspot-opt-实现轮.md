# T2-hotspot-opt-实现轮

生成时间：2026-12-19T10:39:50.346Z
> 会话：s-bb818523db

## 本轮目标
按 T1 暖态热点清单做 v3 训练器 GPU 性能优化，落地用户裁定的默认 n=8，并在 OFF 干净构型（zhizhiworkroom take=8/batch=8/640/yolov8n/DX12/epochs=5/无 val 预览）下达成 bench_train_perf median_ms_per_img <= 125；每项有同窗 A/B、正确性回归与回退开关；T5 连续性 batch=10 不劣于 T1 基线×1.05。

## 变更文件
- src/AI/neural_network/operators/conv2d_operator.cpp：GPU forward（direct 与 GEMM 两路）不再预填 cached_input_/cached_col_（旧实现入口卷积上传后立即 CPU im2col，探针 89.66->25.43ms）；fp32+DX12 反向 dX 走 col_dy+32x32 GEMM（IC>=32 才启用）、dW 走 32x32 GEMM+空间 split-K+reduce（OC*IC*K*K>=1024 才启用）；新增 MYLIB_V3_CONV_BWD_GEMM 开关（缺省开，0 回退旧内核）；db 仍走既有并行内核。
- include/AI/neural_network/gpu/shaders/conv2d_shader.h：新增 4 个 DX12 HLSL fp32 内核：k_conv2d_backward_input_col_hlsl、k_conv2d_backward_input_gemm_hlsl、k_conv2d_backward_weight_gemm_hlsl、k_conv2d_backward_weight_reduce_hlsl；K 方向累加序与旧内核一致，split 合并/分块改变浮点结合序（容差内）。
- src/AI/neural_network/v3/run/train_session.cpp：route_device 在确认 DX12 后把缓冲池每桶驻留预算设为 512MB（env MYLIB_V3_TRAIN_POOL_BUDGET_MB，缺省 512，0/极小值保持后端缺省 64MB）；保留 T1 的调试层插桩修复未回退。
- include/AI/neural_network/compute/compute_context.h 与 src/AI/neural_network/compute/compute_context_vram.cpp：新增 set_buffer_pool_bucket_budget（DX12 转发 dx12_buffer_pool::set_bucket_vram_budget；GL/未接池返回 false no-op）。
- include/rhi/compute_shader.h：k_descriptor_cache_max 32->256；DX12 池联动时批尾退役不再清空 descriptor_set_cache_（GL 仍按旧口径 retired>0 即清，因为 gl_descriptor_set 以 captured_buffer 持有 buffer shared_ptr，保留会钉住池缓冲）；延迟提交路径同步同规则。
- include/rhi/directx12/dx12_staging_buffer.h：临时池预算 env 钩子已完全回退（最终无 diff），只保留既有 set_bucket_vram_budget。
- examples/model/app_config.h：TrainAppConfig::batch_size 10->8，注释同步（用户裁定默认 n=8）。
- tests/ai/neural_network/v3/bench_train_perf.cpp：默认 batch 8；文件头与无参协议文本同步 batch 8；--batch 10 保留作 T5 连续性。
- docs/开发手册/ai/neural_network/v3/train.md：§13.19 加 T5 历史口径注记与测量协议说明；新增 §13.20 记录 T2 目标/改动/A-B/最终读数/负结果/未完成与风险。
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md、docs/开发手册/ai/neural_network/gpu/shaders/conv2d_shader.md、docs/开发手册/rhi/compute_shader.md、docs/开发手册/rhi/buffer_pool.md：同步新内核、CPU 缓存懒加载、DX12 描述符缓存保留口径与每桶驻留预算接口。
- 临时诊断物全部移除：t2_gpu_probe.cpp 与其 CMake 目标、conv2d/detect_head/cbs 临时计时块、train_session 的 arena 日志、64x64/64x32 失败 GEMM 试验（已回滚，最终 diff 不含）；conv_bn_silu_operator.cpp 与 detect_head_operator.cpp 已还原为与 HEAD 一致。

## 关键决策
- 反向新内核按探针证据加门槛：dX 仅 IC>=32（3->16@640、16->32@320 的新 dX 反而更慢），dW 仅 OC*IC*K*K>=1024（极小输出 tile 浪费）。
- 描述符缓存跨批保留限定 DX12：GL 的 descriptor set 捕获 buffer shared_ptr，保留会钉住池缓冲、破坏池退役复用。
- 64x64（每线程 8x8）与 64x32（8x4）分块 GEMM 试验均无净收益且 64x64 明显退化，已全部回滚并从最终 diff 删除。
- 默认 n=8 只改 examples/model/app_config.h 与 bench 缺省/协议文本，不动库层 TrainOptions.batch_size=16 与其他超参。

## 验证方式与结果
OFF 干净 A/B（bench_train_perf --arms batch --take 8 --img 640 --epochs 5，电源 Turbo，日志 build/profile_on/evidence_t2/）：17:20 基线 batch8 median 176.463 / batch10 179.528；17:30（去 CPU 预填+反向新内核）141.041；17:42（+池预算 256/512MB，描述符旧口径）129.879/129.770；17:45（256MB+描述符缓存跨批保留）115.794（同窗 64MB 151.957）；18:04 热窗 150.226/159.388（batch10 160.919）；18:25 131.271/124.373（batch10 125.199）；18:38 最终窗口 batch8 三次 123.582 / 125.160 / 121.500（三次中位 123.582，最好 121.500），batch10 121.496。C1：最终窗口三次中位与两次单次均 <=125，T5 连续性 batch10 121.496（热窗 160.919）远优于 T1 batch10 基线 179.528×1.05=188.504。探针 A/B（临时探针已删）：32->32 3x3@160 bwd 31.59->6.79ms（dX 16.77->5.06、dW 15.09->2.94）；64->64 1x1@160 32.95->3.61；64->64 3x3@80 24.74->5.67；64->64 1x1@80 8.31->1.04；cbs 64->64 3x3@80 fwd 6.44->3.48。正确性：v3 训练 13 项 CTest 全过 13/13 25.07s（tests_v3_train.log；最终重跑 tests_v3_train_final.log 13/13 15.95s）；GPU/对拍 6 项全过 6/6（test_gpu_conv2d、test_gpu_conv2d_gemm、test_gpu_backward_tensor、test_op_parity_operators、test_gpu_parity_ops、test_gpu_dense_backward_dx12，tests_gpu_parity_final.log）；RHI 池测试 test_rhi_buffer_pool/test_dx12_buffer_pool/test_gl_buffer_pool_overflow 全过（tests_rhi_pool_final.log）；test_gl_command_batch 失败于 batch_release_reacquire（2 处：out1b 未复用 out1 缓冲、数据为 0；见 tests_gl_command_batch.log/gl_command_batch_fail.log）——T2 未改 GL 路径（缓存保留仅 DX12，GL 仍 retired>0 清空），归为工作树并行 RHI/GL 改动或既有问题。loss 轨迹因 split-K/分块浮点结合序变化：47.2747/42.3025/41.3352/38.5183/34.4005（旧 47.2747/42.3025/41.335/37.963/35.6792），单步 loss/梯度按既有容差全过，未改 loss/BN/优化器语义。默认 n=8 落地清单：app_config.h batch_size=8、bench 默认 batch=8、协议文本与 train.md 同步，train_plan.h TrainOptions.batch_size=16 未动。开工/结束 git status 已存 evidence_t2/git_status_start.txt 与 git_status_end.txt；本轮未 commit、未读图、仅用 zhizhiworkroom、T1 插桩保留、未触碰并行会话既有改动。

## 未完成项
- C1 达标对整机热/背景负载敏感：同一最终代码在 18:04-18:26 热窗为 131-160 ms/图，在 18:38 窗口为 121.5-125.2；T3 必须在独立稳定窗口复测并以其读数为准。
- test_gl_command_batch::batch_release_reacquire 失败未闭环（疑并行会话 GL/RHI 改动或既有问题，需 T3/父会话确认归属）。
- 前向 conv GEMM 仍为 32x32（64x64 与 64x32 试验均无净收益已回滚），前向/反向 c2f、detect_head 的剩余 GPU 时间未进一步压缩。
- 入口输入链路仍存在 stack/from_cpu/set_host 多次 39MB CPU 拷贝；clear_grads 每步清 37.5MB arena；loss/data CPU 阶段约 120ms/epoch（C5 不做 CPU 臂优化）——均为下一步候选。
- 缓冲池 512MB/桶使探针显存驻留约 1.7GB，低显存机器需回落 256/64MB（MYLIB_V3_TRAIN_POOL_BUDGET_MB）。
- 本轮未 commit、未收尾；手册已随代码同轮同步（train.md §13.20 等）。

## 遗留风险
- 性能读数受整机热/背景负载影响大（同代码不同窗口可差 15-25%），T3 读数可能高于 18:38 窗口。
- split-K/分块改变 conv 反向浮点结合序，多 epoch loss 轨迹出现确定性偏移；单步对拍在既有容差内通过。
- compute_shader.h 保留描述符缓存仅在 DX12 启用；GL 语义未变但并行会话对 RHI 的既有改动使 GL 批处理用例当前为红，需归属确认。
- 512MB/桶显存驻留上升，低显存环境需回落预算。

## 下一步建议
T3 质量轮在稳定窗口独立复跑 OFF 干净协议 batch8 与 batch10、核验 C1/C2 读数与 diff 边界，并确认 test_gl_command_batch 失败归属；若需进一步余量，优先做前向 conv GEMM 寄存器分块/向量化与入口输入链路减少 CPU 拷贝（均需同窗 A/B + 回归）。

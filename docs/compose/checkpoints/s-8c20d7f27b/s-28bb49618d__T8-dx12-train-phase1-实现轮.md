# T8-dx12-train-phase1-实现轮

生成时间：2026-12-13T10:01:00.097Z
> 会话：s-28bb49618d

## 本轮目标
T8 第一期：给 v3 训练执行体接 DX12 —— 设备选项与证据行、前向逐节点 GPU 路由（含回退计数）、反向走算子级 GPU 反向 + CPU 边界、optimizer step 后参数重传、独立 GPU 诊断产物、真网 ≥1 epoch 同窗三臂读数；并先清 T7 遗留的 8 条文档/注释精度项。本阶段不做 fp16。

## 变更文件
- include/AI/neural_network/v3/run/train_session.h（299 行，本轮 +103/-0）：新增 TrainNodeDevice / TrainGpuStats（20 字段 + summary()）、错误码 V3TR1016/V3TR1017、set_device()/device()/gpu_active()/gpu_stats()/node_devices()/sync_params_to_gpu()/set_gpu_diag_csv()/write_gpu_diag_csv()、析构；私有成员 route_dx12_/route_reason_/gpu_slots_/node_devices_/gpu_stats_/传输基线，新增 route_device/upload_weights_once/materialize_cpu_mirror/run_forward_node_gpu/note_gpu_transfers
- src/AI/neural_network/v3/run/train_session.cpp（1135 行，本轮 +528/-0）：设备建立与逐节点路由（自建判据，不引跨库依赖）、权重一次驻留、参数重传、CPU 镜像物化、GPU 前向单节点（forward_device/forward_multi_device + 异常/失败/内部 CPU 三档记账）、反向 GPU 分支（run_gpu_backward + flush_param_grads + 三档回退 + sync 失败跳过）、逐样本计数重置、独立 CSV 写出
- include/AI/neural_network/v3/train/trainer.h（336 行，本轮 +9）：TrainerOptions.gpu_diag_csv、Trainer::gpu_stats()/device()
- src/AI/neural_network/v3/train/trainer.cpp（1252 行，本轮 +43/-6）：移除「只支持 CPU」拒绝改为枚举校验；set_device + [gpu-evidence] 两条证据行；每个 optimizer step 后 sync_params_to_gpu；gpu_stats() 实现
- src/AI/neural_network/operators/batch_norm_operator.cpp（1360 行，本轮注释 +7/-2）：T7 非阻塞项 —— 反向注释改为「统计段改前即单趟 O(E)，只有 dx 段是 C×E」；[bn-hash] 2D 输入打印 [N,C,0,0] 的显示口径注记
- tests/ai/neural_network/v3/test_v3_train_gpu.cpp（新，407 行）：3 例 —— CPU 缺省零副作用+两次前向逐位相同 / 设备证据+逐节点路由覆盖+每个 CPU 节点非空原因+CSV 非空 / 前向 CPU-vs-DX12 parity（max_abs、max_rel、NaN 硬门）
- tests/ai/neural_network/CMakeLists.txt（3457 行，末尾纯追加 27 行）：注册 test_v3_train_gpu（照 test_train_session 配方，WHOLE_ARCHIVE rhi + vulkan 补链 + TIMEOUT 600）
- tests/ai/neural_network/v3/bench_train_baseline.cpp（815 行，本轮 +34）：新增 v3dx12 臂（设备前置同 v1dx12、打印 [v3-gpu-evidence] 与前后证据行、诊断产物写 build\t8_gpu\），make_v3_opts 增加 device/diag 参数
- tests/ai/neural_network/v3/test_v3_trainer.cpp（既有用例口径变更，+17/-6）：error_paths 里的 device=RHI 档由「必须报 kErrTrainerConfig」改为「装配成功或给 V3TR 设备错误、绝不静默降级」
- docs/开发手册/ai/neural_network/v3/train.md（1116 行，本轮 +105/-9，含新增 §13.13）：8 条精度项 + T8 一期整节（证据行、路由计数、前向 parity、同窗三臂表、未完成项、回归）
- docs/开发手册/ai/neural_network/operators/batch_norm_operator.md（466 行，本轮 +12/-3）：§4.3 与 §5.8 的「两段都是 C×E」改正 + train_loss「逐位相同」改为「打印 6 位一致 + 求和序推导」并写明证据强度
- build/t8_gpu/（新目录留档）：v3dx12_run1.log、v3dx12_bwd_off_run1.log、v3cpu_run1.log、test_v3_train_gpu.log、v3_train_gpu_bench_v3dx12.csv、v3_train_gpu_test.csv、bn_head.cpp（改前 BN 反向的 git 副本，供注释核对）

## 关键决策
- 设备选项落点：复用 TrainOptions::device（已有字段，缺省 CPU），执行体侧新增 TrainSession::set_device；TrainerOptions 只加 gpu_diag_csv。CPU 缺省路径的首要判断恒为 gpu_active_（false 时不查 compute_context），故零副作用。
- 设备初始化照 v1 训练体（force_register_all → 已初始化则复用 → initialize(directx12) → 硬校验 backend 真为 directx12），失败给 V3TR1016；补上 v1 dag_trainer.cpp:707「只看枚举、设备没建就静默落 CPU」的洞。
- 前向路由自建判据（编译期后端 dx12 + supports_gpu + 是多继承 GpuOperator），形制照 gpu_executor/compile::build_gpu_device_plan，但不引 v3 执行器库 —— 训练库自 T1 起不新增跨库 DEPENDS。
- GPU 前向成功后立即下载一份 CPU 镜像写回值槽（eager 边界，等价 gpu_executor 的 eager 轨道），GPU 槽保留共享缓冲供后层零传输；CPU 产出的节点清掉该槽 GPU 缓冲（别名守卫），图输入的 GPU 槽每次前向失效。
- 反向形态照 v1 的旧通道 run_gpu_backward（CPU 边界）：多输入节点、无 backward_gpu_impl 的算子、env 关闭档都明确记账后走 CPU；GPU 反向成功后立刻 flush_param_grads_to_parameters（本类不用命令批，故合法），失败则 clear_pending_param_grads 再回退 CPU，回退前调 sync_cpu_backward_cache_from_gpu，sync 失败按 v1 同语义跳过该节点并计数。
- 参数重传：每 optimizer step 后调 session.sync_params_to_gpu()，内部逐 dx12 节点 warm_prologue_params（v1 同款 ensure_params_on_gpu + Parameter::version 判定，未变 0 字节），字节数取 compute 侧 gpu_bytes_up 增量。
- 调试层：不改训练 profile 的三份产物与 schema，另出独立 v3_train_gpu.csv（kind,node,name,op_key,exec_backend,reason + 20 个 stat 行），由 TrainerOptions::gpu_diag_csv 显式开启。
- 新增 MYLIB_V3_TRAIN_GPU_BWD（缺省开，只认 0/1）：置 0 时反向整段回 CPU 边界，用于归因 A/B；它把「loss 异常」定位到了 CPU 边界这条链，而不是 GPU 反向核。
- 既有用例 test_v3_trainer 的 device=RHI 断言必须改：那条断言编码的正是 T8 一期要解除的限制；改为新口径并在手册登记，不是放宽门。
- 本阶段反向 GPU 未收口 ⇒ 按任务约定的失败处理：交付前向侧可用 + 反向仍 CPU 的形态并写清未完成项，而不是为「看起来完成」硬凑。

## 验证方式与结果
"CPU 位级：test_v3_train_profile 与 _off 均打印 outputs fnv1a64=13099571715898345582 train_loss=23.6758（= 改前基线，两份指纹相同）。锚定 10/10 Passed（4.27 s 首跑含 test_v3_trainer 红，改用例后 3.79 s 全绿）。v1 冻结：test_checkpoint / test_yolov8_e2e / test_model_manager 全 Passed；test_dag_trainer 11 tests ran / 10 passed / 1 failed，红例仍是既有的 run_injects_assigner_only_when_explicit（无新增红）；numstat 精确 include/…/dag_trainer.h 7/1、src/…/dag_trainer.cpp 29/22。推理台账：test_plan_repro 4/4 Passed、plan_hash=dc1972e3b1876bbb（未漂移）。新增 test_v3_train_gpu 3/3 Passed。禁区：顶层 CMakeLists.txt mtime 2026/11/28 10:26、cmake/ 与 src/runtime/device|include/runtime/device 的脏项 mtime 2026/12/6~12/10（均早于本轮 17:27 起点）⇒ 本轮零改动；v3 推理 plan_hash 未动。GPU 证据行（逐字摘录）：[dx12-evidence] stage=pre_v3 available=true backend=directx12 device=non-null info_ok=true device_name=\"NVIDIA GeForce RTX 5060 Laptop GPU\" cached_device_name=\"NVIDIA GeForce RTX 5060 Laptop GPU\" feature_level=122 compute_queue=1 ssbo=1099511627775；[gpu-evidence] backend=directx12 device=non-null device_name=\"NVIDIA GeForce RTX 5060 Laptop GPU\" plan_gpu_nodes=37 plan_cpu_nodes=0。路由/回退计数（真网 1 epoch，逐字）：[v3-gpu-evidence] device=directx12 requested=RHI plan_gpu=37 plan_cpu=0 fwd_gpu=37 fwd_plan_cpu=0 fwd_operator_cpu=0 fwd_gpu_failed=0 bwd_gpu=23 bwd_cpu=14 bwd_no_gpu_impl=5 bwd_plan_cpu=0 bwd_gpu_failed=9 bwd_sync_failed=0 up_bytes=6768266904 down_bytes=35245424640 param_resync=32/386102016B。同窗三臂（协议 128 图/640/batch4/seed42/1 epoch/yolov8n/nc=2，各 1 次）：v3 CPU 195.645 s / 1528.47 ms·图 / loss 36.2248 / 无 NaN 告警；v3 DX12 195.636 s / 1528.40 ms·图 / loss 91.1043 / c2f sanitize_grad 409600 NaN；v3 DX12 + MYLIB_V3_TRAIN_GPU_BWD=0 200.354 s / 1565.27 / loss 92.0197 / 8 次 NaN 告警。v1 DX12 51.1 s 为 T6 既有不同窗口读数，不可相减。前向 parity（test_v3_train_gpu.dx12_forward_parity，64 画布/37 节点同 640）：det 输出 5544 元素、max_abs=1.05798e-06、max_rel=0.00039041、nan=0、shape_mismatch=0。调试层产物：build/t8_gpu/v3_train_gpu_bench_v3dx12.csv（3653 B）与 v3_train_gpu_test.csv（2540 B）非空。构建纪律：每轮 Get-Process msbuild,cl,link,cmake 先查 0；期间两次 LNK1104（rhi_dx12.lib / runtime_memory.lib+registry.lib）在同 build 目录并发构建（cmake 17:44:58、MSBuild 17:45:17、link 17:45:21）时发生，等串行窗口后原命令重试成功。"

## 未完成项
- 【主阻塞】反向「算子级 GPU 反向 + CPU 边界」在复合算子上数值错误：c2f×8 + sppf×1 无 backward_gpu_impl → sync_cpu_backward_cache_from_gpu 报成功但 CPU backward 拿到不可用缓存 ⇒ 梯度含 NaN（c2f sanitize_grad 告警 204800/409600 个）与 loss 91.10/92.02（CPU 36.2248）。关掉 GPU 反向（MYLIB_V3_TRAIN_GPU_BWD=0）后仍 92.02 ⇒ 偏差在「GPU 前向 + CPU 反向」这条链的 CPU 反向缓存重建，不在 GPU 反向核。
- 因此本阶段 DX12 训练不可用于生产，也没有任何可宣称的加速（v3 DX12 195.636 s vs v3 CPU 195.645 s，差 9 ms 属噪声）。
- 逐节点 eager CPU 镜像导致 35.25 GB/epoch 的 D2H；惰性镜像 + 边界按需物化未做（与上一条同一片区域）。
- fp16 autocast 与命令批（每帧一次批）按任务约定不做；调试层 GPU 侧时间轴（rhi::debug::perf_timeline）未挂到训练路径，产物只到路由+计数+字节粒度。
- 训练 profile 真网路径（test_v3_train_profile --real-dataset）本轮只跑过 CPU 档，GPU 档的 profile 产物未生成（用独立 CSV 代替）。

## 遗留风险
- 【必须向上游报告的操作事故】本轮用 pwsh 的 Get-Content|Set-Content -NoNewline 批量改 tests/ai/neural_network/v3/bench_train_baseline.cpp 时把该文件的新行全部抹掉（文件未跟踪、git 无基线、无备份）。已按当时上下文中的完整文本逐行重建（815 行，含本轮 v3dx12 臂），重建后编译通过、probe 与 v3cpu/v3dx12 三臂读数与协议行逐字正常（v3cpu loss=36.2248 与历史一致）。残留风险：注释的换行位置可能与原文有细微差异（空行/续行），逻辑与协议参数无改动。
- test_v3_trainer 的 device=RHI 档口径已改（原断言「必须报配置错」）。若质量轮按「用例不许改」审，需以本检查点与 train.md §13.13.7 为准：该断言编码的正是 T8 一期要解除的限制。
- v3 DX12 的 loss 偏差具体落在哪一层缓存尚未定位（BN 的 ensure_cpu_backward_cache_from_gpu_stats / conv2d 的 sync / c2f 自身 sync 三者之一或组合）；在定位前不要把这套执行体接进任何生产入口（examples/model 的 v3 训练仍走 CPU）。
- bench 的 v3dx12 臂把诊断 CSV 固定写 build\t8_gpu\v3_train_gpu_bench_v3dx12.csv 且同臂覆盖；若多轮并行跑同一臂，后一轮覆盖前一轮。
- 同窗三臂各只有 1 次读数、且窗口内其他进程负载未做 2 s 采样 ⇒ 绝对值只能同窗成对比较，不可与 §13.11/§13.12 的 152.4/155.8/193.4 s 相减。
- 同 build 目录并发构建本轮命中 2 次 LNK1104（他人会话）；后续轮次务必先查进程再构建，避免删/覆盖他人产物。

## 下一步建议
下一轮（T8 第二期）建议顺序：①先给「GPU 前向 → CPU 反向」这条链做逐层对拍用例（同权重同输入，CPU 前向的 BN cached_xhat_/inv_std_/conv2d cached_input_ 与 GPU 前向后经 sync 重建的值逐元素比 max_abs），定位是哪一层缓存错；②修法候选 A = 复合算子（c2f/sppf/detect_head）改走 backward_gpu_tensor 常驻反向（v1 训练实际走的就是这条，需要 GPU 梯度路由器 + ElementwiseAddOperator::add_gpu 累加，属大改）；候选 B = 只保留 conv2d/bn/silu/upsample/pooling 的算子级 GPU 反向、复合算子整段退回 CPU 前向（即把 c2f/sppf/detect_head 从路由表里排除），先拿到「部分 GPU」的可用形态；③前向改惰性 CPU 镜像（只在 CPU 消费者/损失/反向边界按需物化），把 35.25 GB/epoch 的 D2H 降下来；④上述任一收敛后再接 fp16 与命令批；⑤每条都要带同窗三臂读数与回退计数，且不得宣称未取证的加速。

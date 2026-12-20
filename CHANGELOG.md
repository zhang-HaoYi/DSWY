# My_lib 变更日志

本文档记录 My_lib 项目的重要变更和里程碑。

**最新版本**: 1.14.35（已同步构建侧 `cmake/Variables.cmake` 与 `include/version.hpp`）
**更新日期**: 2026-12-19（最新 Unreleased 条目；版本权威值取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`，仍为 1.14.35，本次未升号）
**条目口径**：本文件为变更事实的唯一详载源（STANDARDS §9）；CONTEXT 只存进行时状态，README 只存对外摘要。

## [Unreleased] - 2026-12-20（v3 训练器专项三：性能线 + 模型侧输出/验证线 T1–T7）

> 方案 `docs/compose/plans/2026-12-19-v3训练器专项三-性能线10图1s.md`（接续谱系 s-bb818523db / s-a6dd9fc60f / s-5c556860f8，检查点载体 `docs/compose/checkpoints/s-bb818523db/`）。用户裁定原话：「你先拿性能线把，开调试层，tests内或者开发手册里有写。」「由于多数训练集图片违规，使用zhizhiworkroom训练集。」「另外，由于n=10为做优化，以后默认n=8。」（更正「未做，打错了，是未做优化」→ n=10 未做优化，以后默认 n=8）；「修正，另外，加一个model侧，v3执行器的一个输出优化（应该是库代码）... 就yolov8在py侧训练输出的格式转化为本库的print形式。」「另外，v3在model侧有一个问题，即val的验证间隔...v3一个epoch验证一次且没有计算val_loss的值。」「靠近，不是照搬，因为现有的输出看不出什么」「之后就能收尾了，记得总结一下还能优化的位置（py侧8batch一个前向加反向为0.4s，cuda版本，实际测出来的且py测还多训练关键点，这说明我们的dx12还没到极限甚至是中位数）」。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(v3/train) · 检测评估指标表（T6）**：新增 `validation_metrics.{h,cpp}`（按图按类 IoU 贪心匹配、AP 101 点插值、IoU 0.5:0.05:0.95 十阈值、P/R 取最大 F1、低 conf 0.001 解码、空集确定返回 0、all=逐类算术均值）；`Artifacts` 在验证轮经库侧 `print` 输出 `[trainer] Class Images Instances Box(P R mAP50 mAP50-95)` 逐类+all 行，`val_loss` 同轮可见；新增 `test_validation_metrics.cpp` 7 合成用例；手册 §13.22。
- **feat(v3/train) · val_interval 与 val_loss（T5）**：库侧 `TrainOptions.val_interval`（缺省 1，0 关闭，1-based 到期轮验证）；model 缺省 10 显式映射，仅到期轮 `evaluate_val` 并计算/显示 `val_loss`；`EpochStats.val_available`、`ArtifactsOptions.val_interval`；验证图/快照仅到期轮，best 只在 `val_available&&has_val` 用 val_loss、未到期不更新、无 val 划分回退 train_loss。

### 🔧 Changed
- **perf(v3/train) · 性能线（T1–T3）**：T1 调试层取证（唯一入口 `-DMYLIB_DEBUG_LAYER=ON`，开态只归因）；T2 conv2d GPU 反向 GEMM（MYLIB_V3_CONV_BWD_GEMM 缺省开）、前向去 CPU 预填、512MB/桶池预算、DX12 描述符缓存 32→256 跨批保留；默认 n=8（app_config.h、bench 缺省、协议说明）。T3 最终质量轮。
- **style(v3/train) · 输出靠近 YOLOv8（T5）**：库侧 `[trainer]` epoch 头行 + 每批行（Epoch/GPU_mem/box_loss/cls_loss/dfl_loss/Instances/Size + 进度/速率），box/cls/dfl 从 `Yolov8Loss.format_loss_batch()` 只读解析，GPU_mem 走 `query_vram`，Instances 双路径 GT 计数；`log_every=0` 不产头/批行。
- **docs · 手册勘误**：T4 四份文档（buffer_pool/conv2d_operator/conv2d_shader/gpu_backend）+ T5 train.md §13.20–13.21、demo.md + T6 §13.22。

### 🐞 Fixed
- **fix(v3/train) · val_interval 被忽略（T5）**：v3 原先每 epoch 验证一次且不计算 val_loss；现按 1-based 到期间隔验证并输出 val_loss，非验证轮不与 train_loss 混比更新 best。

### 📊 验证
- C1/C2（T7 独立复跑，Turbo 主稳定窗 10:25:45–10:26:54，预热丢弃、3+3 次）：batch8 中位 **124.518 ms/图 ≤125**；batch10 中位 125.789 ≤196.062；6 次 exit=0。次优有效窗 batch8 129.342 如实登记（整机负载波动，C1 余量仅 0.482ms）。
- 回归：ctest -R 'v3|validation_metrics' 11/11；test_validation_metrics 7/7、test_v3_trainer 18/18、test_v3_save_artifacts 3/3 全绿。既有红 test_gl_command_batch::batch_release_reacquire 同签名复现，登记既有红非本线引入。
- model 侧真实 CLI（zhizhiworkroom，val_interval=10，12 epoch）：重建后 epoch 10 出现 `[trainer] Class Images Instances Box(P R mAP50 mAP50-95)` 逐类+all + val_loss=27.138695 + 验证图 + _best；非验证轮无表/val_loss。首跑无表系 model.exe 陈旧（mtime 早于 artifacts.cpp），重建后 PASS。

### 📌 挂账 / 注意
- v1 训练零改动、默认 n=8、T1 插桩 OFF 空展开、无读图、无 C5 越界；并行既有改动未触碰。
- 剩余优化位置（T7 汇总，只读）：c2f 反向 440.72ms / detect_head 反向 236.96ms（P0）；前向 conv GEMM 仍 32×32、入口 39MB CPU 拷贝、clear_grads 37.5MB、loss/data CPU≈120ms/epoch（P1/P2）。Py 侧「8 batch 前向+反向 0.4s（CUDA，py 还多训练关键点）」是 fwd+bwd-only 口径，本库 bench 为完整训练步，两者不可直接等同。
- 全量 ctest 385 项因 legacy 缺失 exe/挂起跑至 149/385 取消，以 scoped 11/11 + 三 exe 计数为准。

---

## [Unreleased] - 2026-12-19（v3 执行器 GPU 批处理加速与批次预览 T1–T6，T1–T6 质量轮通过、最终质量轮通过）

> 方案 `docs/compose/plans/2026-12-18-v3执行器GPU批处理加速与批次预览.md`（T1 首跑审计与基线 → T2 落盘对齐 → T3 批处理打通 → T3.5 启动崩溃修复 → T4 批次预览 → T5 训练提速 → T6 文档收口；路线 1 A 段串行，T1–T6 各自实现轮+质量轮通过，最终质量轮通过（2026-12-19，独立子代理，读数见验证段））。用户裁定原话：C4「3x是预期，2x为必须完成，<1s为最终方向，使劲往上靠」；数据集「后续数据集使用zhizhiworkroom」；缺省档「C：接 GPU 批前向/批反向（推荐）」；BN「接受标准 mini-batch BN（推荐）」；退出段「退出段 0xC0000005 为预存，成因复杂但无害。」；电源「由于电源策略改变，计时阶段会出现相同频次的时间膨胀，不计为性能退化」；C10 禁读图（范围「4 123」与 puss-anime，其他数据集正常）。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(AI/neural_network/v3/train) · 全套训练产物落盘（T2）**：新增库侧 `v3::train::Artifacts`（include/AI/neural_network/v3/train/artifacts.h、src/AI/neural_network/v3/train/artifacts.cpp），训练收尾落盘恰为 `class_name.txt` + `<name>.onnx` + `<name>_best.onnx` + `<name>_final.onnx` + `validation/epoch_N/val_epoch_N.png` + `visualization/{loss_curve,lr_curve,pr_curve,f1_curve}.{csv,png}` + `confusion_matrix.png` + `summary.png`；曲线与混淆矩阵复用 CV 分支 `CV::plot` / v1 `TrainingVisualizer` 封装，不新写绘图；`_config.json` 永不写（v1 专属，用户裁定）；主产物导出失败确定性 `V3TR1027`（保留底层 `V3C*` 细节），`_best`/`_final` 失败记 `_err` 日志不中断收尾；新增 `test_v3_save_artifacts` 2 用例钉住产物清单/CSV 读数/失败路径。
- **feat(AI/neural_network/v3/train) · 批次训练图像预览（T4）**：复用 `data::batch_visualizer`（`to_batch_inputs` / `to_batch_targets` / `draw_batch_preview`）在每批取材后把原图 + GT 框画进独立窗口「训练样本」（`cv::imshow`，与 v1 DAGTrainer 同款）；开关接 `visualize` / `visualize_every`（与菜单项16 同款链路，库侧缺省关、model 侧 vis 缺省开），`visualize_every>1` 按 N 批取模降频；预览数据取 CPU 侧批数据、零 GPU readback、关态零开销；无 OpenCV/无头环境软失败。修复轮：`Trainer::~Trainer()` 在触发过预览时 `cv::destroyAllWindows()` 收口窗口，解决带预览训练退出段 0xC0000409（调试器栈取证根因：退出期 HighGUI 销毁残留窗口经本机第三方消息钩子抛异常逃出窗口回调；普通运行修复后 10/10 exit 0）。新增 `test_v3_batch_preview` 8 用例（含 `trainer_destroy_closes_window`）。
- **feat(AI/neural_network/v3) · DX12 批处理打通 + 对拍（T3）**：移除 `examples/model/train/train_v3.cpp` 强制关批与 `TrainSession` 的 `V3TR1030` 两道拒绝门（`forward_batch` 入口与 `run_forward_node_batched` 守卫），RHI 批化按批节拍执行并逐节点记 `backend=cpu, reason=batch_rhi`；新增 `test_v3_batch_parity` 3 用例（CPU 批 vs 逐样本紧容差 1e-5；RHI 批 vs 逐样本跨设备相对 5e-2；RHI 批 vs CPU 批跨设备相对 5e-2）。
- **feat(AI/neural_network/v3) · GPU 批前向/批反向接线 + 算子内核提速（T5）**：缺省 `MYLIB_V3_TRAIN_BATCH_GPU=1` 时 `run_forward_node_batched_gpu` 整批 B=n 调 `forward_device` / `forward_multi_device`，`backward_batched` 调 `backward_gpu_tensor` / `backward_gpu_multi_tensor`，输入梯度 GPU 侧累加、参数梯度 pending 批尾 `finish_gpu_pending` 读回；BN 按用户裁定标准 mini-batch 统计；GPU 未接住节点回落 CPU 批/回放并记 `batch_rhi`。开关缺省：`MYLIB_V3_TRAIN_BATCH_GPU`、`MYLIB_V3_TRAIN_CMD_BATCH`、`MYLIB_V3_TRAIN_GRAD_EPILOGUE`、`MYLIB_V3_CONV_BWD_PARALLEL`、`MYLIB_V3_BN_FAST` 均开，`MYLIB_V3_CONV_GEMM8`=0，`MYLIB_V3_TRAIN_NODE_TIMING`=0。内核：conv2d fp32 前向 32×32 分块（每线程 4×4 输出）、反向 dW 组归约限 WN=OC*IC*K*K≤1024 + db 并行（空间分段+二段归约版弃用）、dX 预计算快速路径；BN 训练态 fp32 前向/反向空间并行（仅 T=EC/C≥4096 生效）。新增 `bench_train_perf`（无参打印固定协议）与 `test_v3_train_cmd_epilogue` 2 用例。
- **feat(tests) · 登记**：`tests/ai/neural_network/CMakeLists.txt` 末尾纯追加 `test_v3_save_artifacts` / `test_v3_batch_parity` / `test_v3_batch_preview` / `test_v3_train_cmd_epilogue` / `bench_train_perf` 登记块（C1 预授权，只追加不改既有行）。

### 🐞 Fixed
- **fix(AI/neural_network/v3/run) · 启动期 0xC0000409（T3.5）**：根因 `TrainSession::route_device` 逐算子循环按 `nodes.size()` 索引 `plan.operators` 越界读（训练计划 nodes 含无算子实例的损失节点，实测 nodes=38/ops=37），越界堆字节被 `dynamic_cast` 打成 `std::__non_rtti_object` 访问违例 → `std::terminate` → 0xC0000409；修复为 `src/AI/neural_network/v3/run/train_session.cpp` route_device 循环加 `i < plan_.plan.operators.size()` 边界守卫；修复后 `model.exe --train yolov8n puss-anime 1 --engine v3` 连续 10 次 exit=0。
- **fix(AI/neural_network/v3/train) · 带预览训练退出段 0xC0000409（T4 修复轮）**：见 Added 预览条（Trainer 析构销毁预览窗口，窗口存在是退出崩溃的必要条件；与 T3.5 启动段不同位点）。
- **fix(AI/neural_network/v3/run) · 回退档 `MYLIB_V3_TRAIN_BATCH_GPU=0` 的 V3TR1029**：GPU 批关闭时把栈化输入镜像的新鲜度置位，T3 CPU 批回退路径可用（质量轮冒烟 1391.23 ms/图）。

### 🔧 Changed
- **T1 首跑审计与基线（不改码）**：定案训练产物现场清单与 ONNX 缺失事实；原始基线（缺省 batch=10/640/DX12、逐样本 GPU 档、puss-anime 261 图）462–478 ms/图，并完成阶段/逐节点归因；据此报用户敲定 C4 目标（用户原「~1s/批」为体感口径，作废）。
- **手册收口（T6）**：`docs/开发手册/ai/neural_network/v3/train.md` §13.19 补 `MYLIB_V3_BN_FAST` 开关行、T5 质量轮独立读数（180.10/180.50 ms/图）与电源方案口径（实现轮 Silent、质量轮 Turbo，按用户裁定不判退化）；§13.16/§13.15.1/§13.15.9 标注 T3/T5 口径更替（GPU 批接线、BN mini-batch 语义、对拍容差与 `last_batch_gpu_fwd_cpu` 含义），新增「T5 更新」段；`gpu_backend.md` §12 为历史裁定加注 T3/T5 更替、§12.7 补 `MYLIB_V3_BN_FAST` 与质量轮读数；`executor.md` §10.4 注明 GPU 批不改批节拍/节点行数口径；代码注释同步（`conv2d_operator.cpp` 缺省并行口径、`train_session.h` 对拍措辞与 RHI 臂口径、`train_session.cpp` T3 批节拍注释），均为注释级、无行为改动。
- **根文档**：CHANGELOG 增本条（Added/Fixed/Changed/验证/挂账）；CONTEXT 同步活跃方向、里程碑与已知问题；README 仅更新日期指针（§9.2），无正文改动。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35；README/CONTEXT/CHANGELOG 顶部三处一致。

### 📊 验证
- **T5 质量轮（独立子代理，2026-12-19）**：构建 model + 14 测试 + bench_train_perf 共 16 目标通过；14 项回归全绿；独立 bench 缺省 batch 档 median 180.099 / 180.497 ms/图（zhizhiworkroom take=8、batch=10、640、DX12、epochs=5；相对 T1 基线 462–478 ms/图 ≈2.56–2.65×，达 ≥2× 硬线、未达 3× 预期 157 ms/图、未进 <1s/批）；persample 355.748 ms/图（同窗 batch/persample=1.98×）；回退档 `MYLIB_V3_TRAIN_BATCH_GPU=0` 1391.23 ms/图；C1/C10/§7 合规；fwd_gpu=37、bwd_gpu=32+5、fwd/bwd_batch_cpu=0。
- **T6 收口（2026-12-19）**：仅文档/注释改动；CTest `-C Release` 复跑本专项相关 18 项全绿（`test_v3_batch_parity` / `test_v3_save_artifacts` / `test_v3_batch_preview` / `test_v3_train_cmd_epilogue` / `bench_train_perf`（无参打印协议） + `test_v3_train_gpu` / `test_v3_train_batch` / `test_v3_trainer` / `test_train_plan` / `test_train_session` / `test_train_loss_bridge` / `test_gpu_parity_ops` / `test_op_parity_operators` / `test_op_parity_fusion` / `test_gpu_dense_backward_dx12` / `test_trainer_onnx_export` / `test_v3_train_profile` / `test_v3_train_profile_off`，18/18 Passed，16.63 s；二进制为 T5 终验重建版，注释改动未重建）；文档事实/默认值/开关名与代码 diff 核对；仓库内链接与版本指针三处一致。
- **T1–T4 质量轮**：各自实现轮+质量轮通过（T2 产物清单/CSV/失败路径断言；T3 批节拍与对拍；T3.5 连续 10 次启动成功；T4 修复轮+审查轮带预览短训练 exit 0 连续 10/10、8 用例）；最终质量轮见下。
- **最终质量轮（独立子代理，2026-12-19）**：聚合构建 examples 0 error、model 与 18 个受影响测试及 bench_train_perf 0 error（test_ai 聚合既有失败非本专项）；全量 CTest 本专项 18/18 Passed（既有失败/挂起项已归因，非本专项）；独立 bench 缺省 batch 档 median 178.724 ms/图（zhizhiworkroom take=8、batch=10、640、DX12、epochs=5；相对 T1 基线 462–478 ≈2.59–2.67×，达 ≥2× 硬线、未达 3× 与 <1s/批）；persample 345.434 ms/图（同窗 batch/persample=1.93×）；缺省档走 GPU 批（fwd_gpu=37、fwd_batch_cpu=0、bwd_gpu=32+5、bwd_batch_cpu=0）；T2 短训练 3 次 exit 0、产物恰 15 件无 _config.json；T3/T4/T3.5 回归全绿；C1/C10/§7 合规；判定通过。

### 📌 挂账 / 注意
- **3× 预期未达**：当前 180.10–187.12 ms/图（≈2.47–2.65× T1 基线），距 157 ms/图仍有差距；可继续方向：c2f/detect_head 等算子内核、GPU 批路径 BN 统计/命令批合并与损失输出下载削减。
- **最终质量轮已完成（2026-12-19）**：全量/聚合构建 + 全量 CTest + 独立 bench/对拍/落盘断言已跑，本专项 18/18 绿；既有 test_ai 失败与全量 CTest 失败/挂起项已归因非本专项；3× 预期仍未达（178.72 vs ≤157），留挂账。
- **BN mini-batch 语义**：GPU 批路径含 BN 节点按整批 n 样本统计（用户裁定），batch 与逐样本训练轨迹不同（epoch-0 loss n=8 47.2747 vs 逐样本 46.9285，约 +0.7%），对拍按跨设备 5e-2；对拍主用例无 BN 节点，BN 语义主要由手册与用户裁定钉住。
- **退出段 0xC0000005**：调试器下偶见（`model.exe` 静态析构段，读地址 -1），用户裁定「退出段 0xC0000005 为预存，成因复杂但无害。」，不作否决项。
- **电源策略口径**：实现轮 Silent、质量轮 Turbo 的跨窗口读数按用户裁定不计为性能退化；性能判定用同次运行相对值/相对基线倍数，读数须注明窗口与电源方案。
- **既有基线红/并行会话项**：`test_trainer`（register_backend LNK2001 族）、`test_dag_trainer`（既有断言红）、`test_pose_e2e`（SKIP 语义）等既有登记不作本专项红；并行会话文件（`cmake/Variables.cmake`、根 `CMakeLists.txt`、`compute_shader.h`、`docs/开发手册/debug/**`、`docs/开发手册/rhi/debug/**`、`docs/compose/checkpoints/s-feec21ec2f/` 等）未触碰。
- **`MYLIB_V3_TRAIN_BATCH_GPU=0` 回退档**性能受窗口负载影响大（1391–2471 ms/图），仅作 A/B 能力保留，不可作默认。

---

## [Unreleased] - 2026-12-18（CV/RHI 截图函数重写与 present 钩子联合开发 + examples/model 实时截图流图像口集成，质量轮通过）

> 方案 `docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md`（T1 CV 截图重写 → T2 RHI present 钩子 → T3 联合聚合库 → 最终质量轮）与 `docs/compose/plans/2026-12-18-model推理侧实时截图流图像口集成.md`（T4）+ OpenCV 宏判定修复轮/宏=0 门控互补修复轮与修复审查轮。任务范围：CV 侧旧 DXGI ScreenCapture 整体重写为系统 API（GDI/GDI+/BitBlt）六 scheme 统一 API、rhi 侧 present 帧抓取钩子独立子库、CV+rhi 联合聚合库（同一 API 六 scheme 切换）、examples/model 推理侧新增实时截图流输入源（与相机/视频三源互斥）。**版本未升号**（`cmake/Variables.cmake` 的 MYLIB_VERSION 仍 1.14.35，README/CHANGELOG/CONTEXT 顶部一致）。

### ✨ Added
- **feat(CV/capture/screenshot) · 系统截图重写（T1）**：新增 `mylib_cv_screenshot`（STATIC）：`capture_scheme` 六值枚举 `gdi / gdi_plus / bitblt / dx12 / opengl / vulkan`（系统三值独立实现）+ `capture_scope`（全屏 / 指定窗口句柄，与 scheme 正交，窗口抓取直接 PrintWindow/窗口 DC BitBlt 不先全屏再裁剪）；输出 `cv::Mat`（CV_8UC3 BGR，BGRA→BGR 转换）；GDI+ `GdiplusStartup/Shutdown` RAII；PrintWindow 黑屏检测返回 `io_error` 软失败；Linux/非 WIN32 全部 scheme 返回 unsupported（不引 X11）；`grab_screenshot` / `grab_screenshot_async`（`runtime::get_pool().is_initialized()` 守卫、不自行 init、帧缓冲经 `MemoryToken + BufferPool`）；scheme 经 `runtime::registry::TypeRegistry` 注册无参工厂分派（键 `screenshot.` 前缀，`strategy_registry::register_strategy(overwrite)` 可覆盖，修复轮改为真实 `create_typed` 调用）。迁移 `src/AI/agent/perception_cv.cpp` 到新 API 并清零旧 ScreenCapture 源码/注释引用；删除 `include/CV/capture/screen_capture.h`、`src/CV/capture/screen_capture.cpp` 旧 DXGI 实现。
- **feat(rhi/hook) · present 抓帧钩子（T2）**：新增 `mylib_rhi_hook`（STATIC，不依赖 CV/OpenCV）：复用 rhi 既有 `backend_type / context / device / swapchain / backend_registry` 与原子槽范式（`std::atomic<std::shared_ptr>` 快照槽，默认未安装=透明、显式安装）；DX12 在 present 前 CopyTextureRegion→READBACK→Map（屏障成对还原、RowPitch 跨 padding 拷贝）、GL `glReadPixels`、VK 接口预留软失败；输出原始像素 + 宽高 + backend_type + 帧号 + 缓冲所有权（`runtime` 线程池 + `BufferPool`/`MemoryToken`）；`RHI_HOOK_ENABLE` 派生自 `mylib/debug_profile.h`（外部 `#define` 触发 `#error`、0/1 自检），关闭态整头为空。
- **feat(CV/capture/screenshot_hook) · 联合聚合库（T3）**：新增 `mylib_cv_screenshot_hook`（STATIC）：聚合链接 `mylib_cv_screenshot` + `mylib_rhi_hook`，自身只做覆盖工厂安装 + context 注入 + 像素转 `cv::Mat` 薄桥接（C9）；同一 `grab_screenshot` API 六 scheme 切换，系统三值保留 T1 内置；`install_rhi_overrides` 经 `TypeRegistry`（overwrite）覆盖 dx12/opengl/vulkan 三键、`set_active_context` 进程级 `rhi::context*` 注入槽、`grab_screenshot_with_context`；三目标均显式链 `mylib_runtime / mylib_runtime_memory / mylib_runtime_registry`，登记根伞状 `mylib` 与 `cmake/InstallRules.cmake` 的 `MYLIB_ALL_TARGETS`。
- **feat(examples/model) · 推理侧实时截图流（T4）**：`app_config` 新增截图流字段（`screenshot_scheme / screenshot_window_handle / screenshot_window_title / screenshot_chosen`）与三源互斥统一辅助 `input_source()` / `validate_mutex()` / `select_input_source()`（`ModelInputSource::{camera,video,screenshot}`）；推理配置菜单扩为 **11 项**（新增 10. 视频源、11. 实时截图流），新增二级「实时截图流配置」界面（三级：六 scheme 截图函数子菜单 + 经 `WindowManager::enum_visible_windows` 枚举并按可打印字符过滤的目标窗口列表，选中直接用 `hwnd` 不按标题回查；推理引擎在上级共用）；V3 `fetch_frame` 与 V1/V2 循环取帧均加截图分支（`CV::capture::screenshot_hook::grab_screenshot`，`IsWindow` 句柄守卫、失败按读帧失败口径），显示缩放覆盖截图流、`key_delay` 固定 40ms、ESC 退出；同一 `cv::Mat` 走现有 letterbox→Tensor→submit / `submit_frame`，推理后端零改动；CLI 新增 `--screenshot-window` / `--screenshot-scheme` 与 `config.run` 键 `screenshot_window` / `screenshot_scheme`，`--screenshot-window`/`--video`/`--camera` 三选一互斥（冲突/非法 scheme/找不到窗口标题均参数错误退出码 2）；`examples/model/CMakeLists.txt` 追加 `$<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_cv_screenshot_hook>`。
- **docs · 开发手册建册**：`docs/开发手册/cv/capture/screenshot.md`、`screenshot_hook.md`、`docs/开发手册/rhi/hook/rhi_hook.md`（engine 样式：目录/文件清单/API/行为/最小示例/易错点），更新 `docs/开发手册/cv/README.md`、`docs/开发手册/rhi/README.md`、`include/CV/README.md`、`docs/开发手册/ai/neural_network/v3/demo.md`（§3/§17 补 11 项菜单、三源互斥、二级配置与 CLI 口径）。
- **tests**：新增 `tests/cv/capture/test_cv_screenshot.cpp`、`test_cv_screenshot_hook.cpp`、`tests/rhi/hook/test_rhi_hook.cpp`（debug::test + CTest，覆盖六 scheme 枚举/分派、覆盖工厂、范围透传、rhi 钩子透明与假钩子转换链路）。

### 🐞 Fixed
- **fix(CV/OpenCV 软失败) · 存在性判断宏改值判断 + 两 TU 互补门控**：`include/CV/capture/screenshot/screenshot.h`（`#ifdef`→`#if MYLIB_CV_HAS_OPENCV`）、`src/CV/capture/screenshot_hook/screenshot_hook.cpp`（`#ifndef`→`#if !MYLIB_CV_HAS_OPENCV`）；`screenshot_windows.cpp` 门控改 `#if defined(_WIN32) && MYLIB_CV_HAS_OPENCV`、`screenshot_unsupported.cpp` 改 `#if !defined(_WIN32) || !MYLIB_CV_HAS_OPENCV`（德摩根互补，符号集恒完整、无 LNK2019；无 OpenCV 构型可整树构建）。

### 🔧 Changed
- **旧实现删除与消费者迁移**：`src/CV/CMakeLists.txt` 删旧 `capture/screen_capture.cpp`、新增三目标子目录；`src/rhi/CMakeLists.txt` 增 `add_subdirectory(hook)`；`src/AI/agent/CMakeLists.txt` 改链 `mylib_cv_screenshot`；`include/AI/agent/perception.hpp`、`examples/智能体陪伴/CMakeLists.txt` 注释同步新 API。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35；README/CONTEXT/CHANGELOG 顶部三处一致。

### 📊 验证
- **T1–T3 与最终质量轮（独立子代理，2026-12-18）**：Debug（`MYLIB_DEBUG_LAYER=ON`→`RHI_HOOK_ENABLE=1`）/Release（`OFF`→`0`）两构型隔离树全量构建三目标 + 三测试通过（`mylib_cv_screenshot / mylib_rhi_hook / mylib_cv_screenshot_hook` + `test_cv_screenshot / test_rhi_hook / test_cv_screenshot_hook`），CTest 3/3 Passed，直跑 9/9 + 6/6 + 8/8（Release 1/1 + 7/7，假钩子用例按门控不编入）；数据提取对照验收基线、跨模块对比、C1–C16 逐条核对全过；Debug 真实 GDI 全屏抓屏落盘 `test_cv_screenshot_full.bmp`（1920x1080、6220854 B）；rhi_hook 源码零 CV/OpenCV 依赖；`install(EXPORT)` 含三目标。
- **T4 质量轮（独立子代理，2026-12-18）**：C1–C7 逐条通过；独立 Release/Debug 构建 model.exe 链接成功；CLI 冒烟覆盖三源两两冲突与三源并存均 exit 2、非法 scheme exit 2、不存在窗口标题 exit 2、`--config` 摘要/互斥/非法 scheme；TUI fallback 管道驱动覆盖 11 项菜单、二级/三级界面路径、六 scheme 列表、可打印标题过滤与选中、相机两项禁用不可绕过；V3 截图流用户人工验收「v3人工验收正常」；V1/V2 走 `yolov8n-office-old` 实跑进入截图流循环（V1 性能窗口 7 帧 / 5.2 FPS、V2 正常进入循环无 ERROR）。
- **OpenCV 宏=1/宏=0 双构型**（修复轮 + 修复审查轮）：`build-fix-macro1-gate` 与 `build-fix-macro0-gate` 隔离树三目标全量编译链接通过、宏=1 三测试 CTest 3/3 Passed；宏=0 下 `mylib_cv_screenshot.lib` 恰含 6 个公开符号、TU 级 `dumpbin /SYMBOLS` 证明 windows=0/unsupported=6、强制宏=1 反向 windows=6/unsupported=0，符号互补无重复。

### 📌 挂账 / 注意
- **context 注入为裸指针槽**：`CV::capture::screenshot_hook` 的进程级 `rhi::context*` 注入槽（`set_active_context`）为原子裸指针，生命周期依赖调用方保证（`grab_screenshot_with_context` 之外须先注入有效 context）；可改强引用快照槽留作后续。
- **真机 GPU DX12/GL 抓帧未独立验证**：本环境无 GPU 真上下文；rhi scheme 路径由假钩子测试（2x1 BGRA→BGR 链路）+ 代码审阅 + 软失败分支覆盖，不构成真机端到端证据。
- **OpenCV 缺失构型运行期测试未跑**：`CMAKE_DISABLE_FIND_PACKAGE_OpenCV=TRUE` 下 tests/cv 的截图测试目标不生成，软失败承诺由宏=0 全量构建 + 符号互补 + TU 级编译佐证。
- **WHOLE_ARCHIVE 补链清单随拓扑维护**：`tests/cv/CMakeLists.txt` 按条件补链 `mylib_rhi_opengl/dx12/vulkan`（与 tests/rhi 先例同款），新增 rhi 后端注册时须同步。
- **interactive_menu 既有缺陷（非本次改动）**：raw 模式数字键 `'0'` 使 `selected_index_ = -1` 并访问 `items_[-1]`（`include/UI/Terminal/control/interactive_menu.h`，另行挂账）。
- **纯空白标题仍会显示（可选 nit）**：`std::isprint(' ')=true`，目标窗口列表对纯空格标题不过滤；空标题/纯控制字符已排除；中文标题按 ≥0x80 多字节视为可打印（否则中文窗口被单字节 isprint 全部滤掉）。
- **Debug 构型运行期既有 0xC0000005**：vcpkg debug DLL/环境问题（旧 Debug exe 同样），不归因本次。
- **V1/V2 走 `yolov8n-office-old`**：模型资产差异（V1/V2 内置配置路径），非缺陷。
- **005xc 退出阶段偶发**：属线程池与日志模块退出竞态，按用户裁定不归因本次变更、不声称规避、对逻辑无影响。
- **并行改动边界**：工作区基线既有 105 项并行改动未触碰；根文档 CHANGELOG 含并行注记（T3.5 修复行），本次仅暂存本次新增片段；`examples/model/train/train_v3.cpp/.h` 为基线并行改动未纳入本次提交。

---

## [Unreleased] - 2026-12-18（根文档按 STANDARDS §9 编排整改：越界内容压缩 + 死链清零 + 历史补录迁入）

> 任务来源：按根目录编排手册 `STANDARDS.md` 调整 README 等根目录 md 文档。用户裁定：「严格按 §9 压缩」（README 当前要点/项目里程碑压为一句话摘要 + CHANGELOG 链接；CONTEXT 里程碑表压为「阶段+状态+一句话要点」，完整叙述只留 CHANGELOG）与「删除三节」（CONTEXT 技术架构/关键文件/开发环境，模块清单权威在 README）。未升号（仍 1.14.35）。

### ✨ Added
- **docs(CHANGELOG) · 历史补录 3 组**：① 2026-09-13 AI 模块 Phase 1 调研（H1/H3/H4/H5/T2-VRAM/HLSL cbuffer/算子 DX12 分支/benchmark，指向 `docs/compose/reports/2025-07-13-ai-module-phase1-report.md`）；② 2026-10-24 engine 模型层「模型类+分发器」T1–T7 + 云杼「模型预览」T8（原仅存于 CONTEXT 里程碑表，grep 确认无覆盖）；③ 早期里程碑迁入（1.14.10 GPU 路由、GL 加速链 T13–T16、32 字节对齐、GL Forward/Backward GPU 常驻、Runtime 内存池+线程池统一、YOLOv8 线程架构重构、DAG workspace 重构、测试目录重组 117 文件、统一错误处理迁移、AI 客户端框架 v2 等）——按 git 提交日期归位；被压缩前逐条核对无信息丢失（1.14.12–16 已有「里程碑概括」段覆盖，未重复迁入）。

### 🐞 Fixed
- **docs(README) · 死链 41 处清零**：`docs/ai/client`、`docs/ai/network`（章节名同步为实有 8 章）、`docs/debug`、`docs/ui/window_ui` 四组链接改指 `docs/开发手册/` 实际路径（ai/client 补 09 章，debug 与 Window 改按实有文件分册）；`docs/development/parser/` 与 `include/argparse/README.md` 改指 `docs/开发手册/parser/`；`window_ui_code_review_2026-06-16` 与 `sidebar_dock_design` 并入 `docs/window_ui_dev_log.md`；LICENSE 与 `../../python` 三工具脚本改纯文本（核查脚本已不在该目录）。
- **docs(README) · 测试输出路径改 §4.5 口径**：`tests/release/<模块>/` 平铺 → `build/tests/<Release|Debug>/<主分支>/`（历史输出仅存量容忍），项目结构树同步。
- **docs(CONTEXT) · 死链 2 处清零 + 过时表述修正**：两死链改指 `docs/window_ui_dev_log.md`；「STANDARDS.md 未纳入版本控制」经 `git ls-files` 复核已过时，移入已修。

### 🔧 Changed
- **docs(README) · 压缩与职责归位**：「当前要点」与「项目里程碑」两节整节移除（用户裁定职责越界——变更流水归 CHANGELOG、活跃方向/里程碑归 CONTEXT；头部改为纯指针，rhi 模块行两处引用改指 CHANGELOG）；「示例程序」补 15 个交付示例总览（原仅列 4 个）。
- **docs(CONTEXT) · 压缩**：「当前状态·活跃方向」15 项压为现在时短句；「当前里程碑」92 行压为「阶段+状态+一句话要点」；「神经网络分支架构审查」压为摘要 + CHANGELOG 1.14.25 链接；删除「技术架构」「关键文件」「开发环境」三节（§9.1 划归 README 职责，避免重复记载）。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35，README/CONTEXT/CHANGELOG 三处一致。

### 📊 验证
- 死链复扫：README 0（原 41）、CONTEXT 0（原 2）；体量：README 759 行 ≤2000、CONTEXT 230 行 ≤600 且单格最大 875 字符 ≤4000、本条目 <120 行、STANDARDS 315 行 ≤500；版本指针三处 1.14.35 一致。
- 压缩前逐项核对 CHANGELOG 覆盖：2026-09-22 之后各行均有对应条目；无覆盖的 3 组先行迁入后再压缩，无信息丢失。

### 📌 挂账 / 注意
- `DX12_已知缺损问题.md` 不属 §9 四文档框架（被多份方案引用为历史依据），本轮未改动。
- 本轮为纯文档改动，未做构建与 ctest；已按用户要求提交并推送（仅 README/CONTEXT/CHANGELOG 三文件，不裹带工作区其他改动）。

---

## [Unreleased] - 2026-12-17（neural_network v3 执行器 train 变体生产化：T1–T8 + T8-2/T8-3/T8-4/T8-6/T8-7/T8-5，最终质量轮通过）

> 方案 `docs/compose/plans/2026-12-12-v3执行器train变体生产化.md`（谱系 s-8c20d7f27b → s-2b3994ab7c → s-28bb49618d → s-a23aabef5c → s-06e35418ca → s-9b19d2b088 → s-0f13596f53 → s-8487d5610a → s-c79a09fc51，路线 1 串行；A 段 T1–T8 + T8 轮次插入的 T8-2/T8-3/T8-4/T8-6/T8-7/T8-5，最终质量轮独立验收通过）。关键用户裁定：「v3不需要完全对齐v1，要的是训练效果对齐，v3允许使用贴合自身的设计完成训练变体的上下，否则可能让结构臃肿」；denom 按样本「走方案1。这不是代价，是库bug或性能热点」；T8-3 GPU 常驻边界选「B：前向+反向都常驻」、消峰对象「每节点 D2H/H2D 物化尖峰」；T8-4 CPU 侧「方案2」+ 纠正「接受 v1 性能下降 ？wait？这个不是提速任务吗？」（v1 不得变慢，v3 必须提速）；T8-6「分支索引含有 avx2/512 的自动索引能力（根据runtime返回的cpu能力探测），所以为复用库的avx2/512的自动索引能力做向量化加速」（不得硬编码 AVX2）；T8-7 父会话报告 v3 不初始化 CPUDispatch 缺口后用户「继续」；T8-5「model的dx12 v3执行器训练什么时候能启用？」。版本未升号（权威值 `cmake/Variables.cmake` 仍为 1.14.35）。

### ✨ Added
- **feat(AI/neural_network/v3) · 生产训练执行体与训练循环（T1–T3）**：新增 `TrainSession`（前向按依赖就绪集用 runtime 池调度、反向按 plan.backward_order、逐节点 intraop 并行、显式禁用 conv2d 块内核并写明理由；错误走 mylib::result 错误码）；`LossBridge` 复用 v1 `Yolov8Loss`（CIoU+BCE+DFL）、CQGLW-TAA 分配器、`DetectDataset` 目标编码与 denom 协议（后按用户裁定 denom_scope 由 batch 改 sample：单次前向出 loss+梯度，不再两遍）；`Trainer` 提供 epoch/batch/LR/优化器/梯度裁剪/验证/检查点/fit 生产 API，模型加载与导出 ONNX 原生（v3 弃用 `_config.json`，JSON 仅训练期网络配置）。
- **feat(AI/neural_network/v3/frontend/onnx) · ONNX 原生导出与反哺（T4）**：v3 训练产物 `<name>.onnx` + `class_name.txt`（ONNX-only，无 `_config.json`）；标准域导出 custom_nodes=0（c2f/sppf/detect_head 展开标准子图）；v3 推理 ONNX 优先加载路径；v3 内置 ONNX 规则只认 Ultralytics 导出形态（自建最小标准域会按规则拒绝），不宣称可加载任意外部标准 ONNX、不经 v1 识别器桥接。
- **feat(examples/model) · 训练引擎 v1|v3 并排（T5/T5-C）+ v3 训练 DX12 放开（T8-5）**：训练界面新增 v1|v3 引擎枚举/子菜单/状态行/单一路由分发，v3 路径产 ONNX-only、v1 三件套冻结保留；T8-5 `resolve_train_device` 把 gpu_backend 真实映射到 TrainOptions.device（CPU→CPU、DX12→RHI），OpenGL 启动前 LOG_ERROR 明确拒绝、不静默改跑 CPU，设备建立失败返回 V3TR1028 且不静默回退 CPU；device=RHI 时 RAII 临时置 `MYLIB_V3_TRAIN_BATCH=0` 并在退出恢复（V3TR1030 库语义未改）；CLI `--engine v1|v3` 与 `train.engine` 配置键（缺省 V1）。
- **feat(AI/neural_network/v3/profile) · 训练调试层接线（T6）**：训练四阶段（forward/loss/backward/optimizer）+ 逐节点 wall_ms/并发度/反向梯度字节/阶段总时长打点；`MYLIB_V3_PROFILE` 联动 RHI_DEBUG_ENABLE，关闭态零开销、on/off 逐位相同，训练产物走独立文件/版本段，不动推理 13 字段冻结 schema。
- **feat(AI/neural_network/v3/run) · 批维栈化 A1（T8-2）**：CPU 批化前向/反向，支持集按 n 参数化（矩阵覆盖 n∈{1,2,3,4,8}，前向+反向），BN 保持逐样本统计（不跨样本）、loss 逐样本、梯度按批归约；V3TR1030（device=RHI + 批化 n>1 拒绝）保持。
- **feat(AI/neural_network/v3/run) · DX12 GPU 训练一期（T8）+ GPU 常驻前向+反向（T8-3）**：GPU 路由 plan_gpu=37/plan_cpu=0、fwd_gpu=37；反向常驻（backward_gpu_resident：gpu_grads_ + 权威位互斥 + GPU 侧 ElementwiseAdd::add_gpu 累加，参数梯度批尾 flush_param_grads_to_parameters），复合算子 c2f/sppf/detect_head 与多输入 concat 重新上 GPU；每节点 D2H/H2D 物化消峰（数据集 123 单图 up_bytes 66,129,152→59,268,324、down_bytes 100,213,888→14,290,508、lazy_mirror_downloads 23→1、gpu_grad_add=6/dl=0/ul=1/param_flush=37）；GPU 反向失败按确定性原因记账回退 CPU（bwd_reason/note_gpu_fallback，不静默），`MYLIB_V3_TRAIN_GPU_BWD=0` 保留为 A/B 诊断档。
- **feat(AI/neural_network/operators) · CPU 算子热点消峰（T8-4）**：BN 训练统计循环改「通道→样本→空间」连续遍历（消 (idx/spatial)%C 整数除/取模，逐通道求和顺序不变、位级不变）；conv2d 单线程前向 im2col 直写 `cached_col_`（删 col_buf 临时分配与整块 memcpy）；detect_head 新增 `MYLIB_DH_PROFILE=1` 门控纯观测探针（未设零开销）；silu 仅评估注释（exp 近似回退，行为零变化）。
- **feat(AI/neural_network/core) · SIMD 自动分派审计与对齐（T8-6）+ v3 训练入口使能 CPUDispatch（T8-7）**：审计 v3 全量 88 cpp/h + core + operators（v3 直接 SIMD 命中 0；core/gemm.h 微核经 CPUDispatch::best_gemm_impl 运行期路由合规；core/cpu_dispatch.cpp exp_neg_clamp 运行时路由合规）；新增 `BnNormImpl` / `bn_norm_impl_to_string` / `bn_normalize_affine_resolve_impl` / `bn_normalize_affine`（AUTO）/ `bn_normalize_affine_with_impl`（显式），AVX-512 16 宽 / AVX2 8 宽 / 标量三内核（mul/sub 分离不用 FMA、float_control precise、非对齐 load/store、未初始化/不支持/空参回退标量）；BN 归一化删除硬编码 AVX2 改调自动分派内核；`Trainer::init`/`TrainSession::init` 顶部（张量分配前）调用 `CPUDispatch::init()`，修复 v3 进程 gemm AUTO 落 NAIVE、exp_neg_clamp 与 BN 内核回退标量。
- **feat(tests) · 用例与持久探针**：新增/扩展 `test_train_session`（含 `initializes_cpu_dispatch_for_v3_training`）、`test_v3_train_loss_bridge`、`test_v3_trainer`、`test_v3_train_batch`、`test_v3_train_gpu`（37/37 路由、常驻反向计数、V3TR1030 断言）、`test_trainer_onnx_export`（最终质量轮补 `save_onnx_weight_name_mismatch_is_deterministic`：权重名不匹配 ⇒ V3TR1027 ONNX 导出失败（V3C1032 导出失败：节点 n00 缺权重包）、不落盘，3/3）；`test_bn_op` 新增 `training_4d_forward_parity`/`training_4d_backward_multi_step` 与 BnNormImpl 选路/三路位级对拍/空参数防御用例（11/11）；`test_conv2d_op` 修复历史编译失败并新增 `cached_col_reused_slot_full_overwrite`（5/5）；持久探针 `tests/ai/neural_network/v3/probe/train_profile_probe.cpp`（EXCLUDE_FROM_ALL，COMPILE_DEFS MYLIB_V3_PROFILE=1）。

### 🐞 Fixed
- **fix(AI/neural_network/operators/batch_norm) · 硬编码 AVX2 归一化（用户否定形态）**：删除 `bn_normalize_affine_loop` 中编译期门控、无运行期能力检查的 `_mm256_*` 内联与 `<immintrin.h>`，改调 `core::bn_normalize_affine`（运行时按 CPUDispatch 能力选 AVX-512 16 宽 / AVX2 8 宽 / 标量，同算式同阶、三条路逐元素位级一致；测试含 special values 与多 shape）。
- **fix(AI/neural_network/v3/train) · v3 训练进程 CPUDispatch 从未初始化**：全树唯一 `CPUDispatch::init()` 原在 v1 `RuntimeScheduler::init`（仅 dag_builder 调用），v3 进程 gemm() AUTO 落 NAIVE、exp_neg_clamp 与 bn_normalize_affine 回退标量；T8-7 在 v3 训练入口 init 后本机日志出现 `<CPUDispatch> 最佳 GEMM 实现: AVX-512, 对齐: 64 字节`，v3cpu 128 协议同窗 -50.3%（T8-7 窗口）。
- **fix(tests/ai/neural_network/test_conv2d_op) · 历史编译失败**：`std::vector` 赋 `aligned_vector`、访问 Conv2dOperator protected 成员、缺 GL/DX12 WHOLE_ARCHIVE 链接修复（改为 `values().assign`、公共 getter、补链接），恢复该测试目标回归。
- **fix(examples/model/train) · v3 训练设备硬编码 CPU**：原 train_v3.cpp:120 硬编码 device=CPU、:149-152 只 LOG_WARN 后仍按 CPU 跑；T8-5 改为按 gpu_backend 真实映射并处理不支持后端（OpenGL 拒绝、V3TR1028 不静默回退）。
- **fix(examples/model/cli) · v3+DX12 非交互验证入口**：`--train` 下暴露 `--engine <v1|v3>` 并新增 `train.engine` 配置键（缺省仍 V1）。

### 🔧 Changed
- **基线重标定（T8-7）**：v3cpu 训练 loss 36.2248→**36.747**（GEMM NAIVE→AVX-512 求和序变化；与 T7 §13.12.4 历史单变量实验 36.747 一致；相对 v1cpu 36.0795 为 +1.85%，仍在 2% 容差内）；训练 profile 指纹 13099571715898345582→**11893204974600576721**（on/off 逐位相同）；`train_loss=23.6758` 不变；旧指纹/旧 loss 已在方案 §7、train.md §13.15.14 与检查点归档。
- **T8-3 路由口径变更**：撤销 `is_composite_cpu_boundary` / `multi_input_cpu_boundary` 排除（复合算子与多输入 concat 重新上 GPU）；共享算子零改动、v1 代码零改动；V3TR1030 保持。
- **训练效果（3 epoch，T8-7 记录）**：v3cpu 36.747→16.0947→15.0744、v3dx12 36.8122→16.1575→14.6473，两臂 nan=0、exit 0。
- **手册同步**：v3/train.md（§13.15.11–§13.15.14 及 T8-4 小节）、v3/gpu_backend.md、v3/executor.md、v3/demo.md、core/cpu_dispatch.md（§3.2/§4.4–4.7/§5.4–5.6 与审计清单）、operators/{batch_norm_operator.md,conv2d_operator.md,detect_head_operator.md,silu_operator.md}；历史读数保留、新值追加。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35，README/CONTEXT/CHANGELOG 顶部三处一致。

### ✅ 验证
- **最终质量轮（独立子代理 s-c79a09fc51，2026-12-17）**：本任务库/测试/bench/model 目标全量重建成功；锚定 12 目标（11 锚定 + test_v3_train_gpu）ctest 10/12，2 个失败均既有 AV flake（`test_v3_trainer.error_paths_are_deterministic`、`test_v3_train_gpu.rhi_batch_rejected`），直跑分别 13/13、4/4；v1+新目标 15 项 14 过，唯一失败为既有 `test_dag_trainer` 1 红（`run_injects_assigner_only_when_explicit`）；额外 18 个 v3 测试全过；`test_trainer_onnx_export` 3/3（含新权重名不匹配用例，实测 `V3TR1027 ONNX 导出失败（V3C1032 导出失败：节点 n00 缺权重包）`、不落盘）；`test_bn_op` 11/11（三路位级 memcmp=0）、`test_conv2d_op` 5/5；两 profile 目标直跑 exit 0，指纹 11893204974600576721、train_loss=23.6758、日志含 `<CPUDispatch>` AVX-512/64B（当前 MYLIB_DEBUG_LAYER=OFF 为 off 态、无产物，`forward_rows=15` 未在 ON 态复核）。
- **v1 冻结与范围**：本任务工作树对 v1 冻结路径（`training/dag_trainer.*`、`loss/yolov8_loss.*`、`versioning/checkpoint_io.*`、`data/detect_dataset.*`）、v3 推理 Session/Interpreter/executor 与 runtime diff 为空；顶层 CMakeLists/cmake 改动来自并行会话；新增注释 token 扫描 0 命中（BnNormImpl 枚举值 PascalCase 沿用 GemmImpl 历史风格为非阻塞观察）。
- **128 协议同窗，最终质量轮 r1（2026-12-17 22:5x，old=pre-T8-4 二进制，load 8–26%，无活跃构建，每臂 1 对，MYLIB_V3_TRAIN_BATCH=0）**：v1cpu 93.7866→85.3384s（−9.0%，loss 36.0795 不变）；v1dx12 51.525→54.3603s（+5.5%，落在历史 51–61s 散度内，单对不能排除小幅回退）；v3cpu 185.615→121.252s（**−34.7%**，loss 36.2248→36.747）；v3dx12 114.121→190.531s（两者 37/37 路由与全部计数逐项相同，old 自身亦 2 倍于历史同二进制 57s ⇒ 判本窗环境/GPU 状态污染，不作代码回归证据）；全部 exit 0，DX12 设备日志齐全（`<DX12_Context>`、backend=directx12、adapter RTX 5060）；r2b 窗口 old v1cpu 311.03s/new 346.90s（load 30–73%）污染作废。
- **T8-7 窗口同窗 old(T8-6 收口)/new(T8-7)**：v1cpu −1.86%、v1dx12 −1.00%、v3cpu **−50.3%**（old 中位 168.45s → new 中位 83.75s，loss 36.2248→36.747）、v3dx12 −0.07%；**T8-6 窗口**：v1cpu +1.07%（范围重叠、噪声内，受并行会话提交的 detect_dataset/ndjson/debug 改动混淆）、v1dx12 +0.05%、v3cpu −3.3%。
- **T8-4 位级/语义证据**：BN 前向哈希 old/new 各 57 条 0 差异；数据集 123 单图 CPU/DX12 探针 old/new 交替（CPU 6 对、DX12 5 对）全部 exit 0、loss=28.8791、nan=0、DX12 设备日志 10/10 齐全（epoch_s 差距 +0.81%/+0.77% 在噪声内）；`[dh-prof]` 3 次读数（fwd cls 46–70ms、reg 48–84ms、pack 0.14–0.21ms；bwd split 0.65–0.73ms、branch 294–317ms、sum 1.0–1.7ms）；conv2d cached_col 全量覆盖与 detect_head 探针零行为影响已由测试/指纹覆盖。
- **demo（examples/model 独立实跑）**：v3 CPU（`--train 123`，1 轮）exit 0、loss 28.879131、custom_nodes=0、产物仅 `class_name.txt` + `t8qa-v3-cpu.onnx`（无 `_config.json`）、v3 推理 `--run` 加载 exit 0（入口=onnx、源图 281/281/0、IR nodes=37、nodes_bound=23、3/3 帧）；v3+DX12 前 11 次启动期崩溃 exit -1073740791、第 12 次成功（loss 28.879126、设备日志齐、产物可被 v3 推理加载）；OpenGL exit 0 仅 LOG_ERROR 确定性拒绝、不建产物目录；v1 缺省路径 exit 0 三件套正常；数据集 4 batch=2 强制逐样本成功（batches=1 nb=2 loss=29.712435，未触发 V3TR1030）；非法 engine exit 2。
- **锚定/历史回归**：T8-3 自跑锚定 11/11、test_v3_trainer 13/13、test_v3_train_batch 7/7、test_v3_train_gpu 4/4（AV flake 入库登记）；T8-4 锚定 12 目标 12/12；v1 回归 test_checkpoint 20/20、test_yolov8_e2e 6/6、test_model_manager 17/17、test_bn_op、test_op_parity_fusion、test_gemm 全过，test_dag_trainer 10/11（既有红）。

### 📌 挂账 / 注意
- **v1dx12 未完全排除小幅回退**：最终质量轮同窗单对 +5.5%（51.53→54.36s，历史 51–61s 散度内；T8-6 +0.05%、T8-7 −1.00%），需干净窗口 ≥3 对同窗复核后确认（用户裁定 v1 不得变慢）。
- **v3dx12 性能待干净窗口复核**：最终质量轮窗口 old 114.12/new 190.53s，两者路由/计数逐项相同且 old 亦 2 倍历史 57s ⇒ 环境/GPU 污染、本窗不可用；128 协议有效同窗每臂仅 1 对，未达 C6 ≥3 次重复/中位/散度。
- **demo v3+DX12 启动期崩溃高频**：exit -1073740791，最终质量轮 11/12 次失败（第 12 次成功，成功次 loss/产物/推理均正常；T8-5 记录约 1/4–1/5），属历史登记 flake（T8-3/T8-7 同类），影响交付路径可用性；**已修复（T3.5）**：根因是 `TrainSession::route_device` 逐算子下发设备循环按 `nodes.size()` 索引 `plan.operators` 越界读（训练计划 nodes 含无算子实例的损失节点，实测 nodes=38/ops=37），越界堆字节被 `dynamic_cast` 打成 `std::__non_rtti_object` 访问违例、未捕获 → `std::terminate` → 0xC0000409；修复处 `src/AI/neural_network/v3/run/train_session.cpp` route_device 循环加 operators 边界守卫，验证见 train.md §13.17。
- **数据集 123 单图 train_profile_probe old/new 与 ON 态 profile 未独立重取**：探针开态需全局 `MYLIB_DEBUG_LAYER=ON` 重编整树，会污染并行会话构建；`forward_rows=15` 与 profile 产物 schema 未在 ON 态复核。替代证据：三路位级内核测试、128 协议 loss、两 profile 指纹、bench 日志 CPUDispatch AVX-512。
- **3 epoch 曲线在最终质量轮未独立复跑**：按用户 23:25 截止指示中止；沿用 T8-7 记录（v3cpu 36.747→16.0947→15.0744、v3dx12 36.8122→16.1575→14.6473，nan=0）。
- **GPU 反向失败回退 CPU 分支仅代码审查**、无实机注入测试（既有遗留）。
- **test_operator_registry 链接失败 LNK2001 GLEW×8**（历史测试链接配置，非本任务改动），其后 3 个周边目标（test_operators/test_neural_network_core/test_onnx）未重建运行。
- **v3 推理执行器仍未 init CPUDispatch**（C8 范围外，仅登记；训练入口已 init）；`include/AI/neural_network/core/fp16.h` F16C 快路径仅编译期门控（头注称 CPUID 校验但代码无运行期校验），非 AVX2/AVX-512 分派范畴，本轮不改、建议后续给 CPUDispatch 增 has_f16c 并门控。
- **BnNormImpl 枚举值 PascalCase** 沿用相邻 GemmImpl 历史风格，未按 STANDARDS §1.1 蛇形小写（非阻塞观察）。
- **收尾仅暂存本任务路径**：并行会话的 debug/rhi/data/examples 数据集标注/CMakeLists/cmake Variables 等改动不在本提交；移交载体更新按惯例不在功能提交内（finalize 后删除）。

---

## [Unreleased] - 2026-12-17（DSWY 系列图片路径 basename 回退修复，T7 完成）

> 方案 `docs/compose/plans/2026-12-17-DSWY系列图片路径basename回退修复.md`（会话 s-fe4c688a60 接续，路线 2 独立闭环；T7 实现轮 → 全量质量轮 → 修复轮 → 修复审查轮）。用户裁定：「这是DSWY系列数据集，图片是平铺在image里的，不分train文件夹，按照json里的字段区分图片类型」；「DSWY系列不读train/img (220).jpg，类似的目录仅读取img (220).jpg，图片平铺在image下，按照json字段区分类型」；「实际上，ndjson的缓存也属于DSWY系列，同样做一个不读train/img (220).jpg，类似的目录仅读取img (220).jpg」；「写端一并修」。根因：读端 detect_dataset.cpp 图片路径逐字拼接 images_dir_/file_name，file_name 带 ndjson 历史遗留的 "train/" 前缀而磁盘 images/ 平铺 → exists 失败 → 占位图。

### 🐞 Fixed
- **fix(AI/neural_network/data) · 读端 basename 回退（M1）**：`detect_dataset.cpp` `load_and_letterbox` 改为回退式拼接——先 `images_dir_/file_name` 原样，exists 失败回退 `images_dir_/basename(file_name)`（命中打 INFO 日志），两级都失败才走既有 `generate_placeholder` 占位分支；合法嵌套布局（images/train/xxx 真实存在）原样优先不回归。`DswyDataset` 继承 DetectDataset 复用同一 `load_and_letterbox`，dswy 直读链与 model 侧 type=ndjson 缓存链均自动获益，无需额外改动。
- **fix(examples/数据集标注) · 写端去硬编码 train/ 前缀与 split 写真实值（M3）**：`dataset_io.cpp` 写回 `img["file_name"]` 去掉 "train/" 硬编码前缀（写回 `im.file` 本身、平铺口径），`split` 写 `im.split` 真实值（空时回退 "train" 缺省）；`annotation.h` 的 `image_record` 新增缺省 "train" 的 `split` 字段，`import.cpp` 导入期读取源 `images[].split` 真实保留，`export.cpp` 注释同步；帧条目 file_name=所属视频 file_name 的协议语义不变。
- **fix(AI/neural_network/data) · ndjson 转换链平铺口径（M5，用户追加裁定）**：`include/AI/neural_network/data/ndjson_converter.h` `parse_image` 解析 file 字段后恒取 basename（转换产物 `images[].file_name` 恒纯文件名），`download_images_to_dir` 落盘 `images_dir/filename(file_name)` 恒平铺不建子目录；`build_coco_json` 函数体零改动；旧缓存（带 train/ 前缀的 instances.json）不迁移、由读端 M1 回退兼容（手册 FAQ 已登记）。`parse_image`/`download_images_to_dir`/`build_coco_json` 因测试直调提为 public，`convert_bbox`/`write_file` 等其余成员保持 private（最小暴露面）。
- **fix(tests) · 测试钉住**：`tests/ai/neural_network/test_dataset.cpp` 新增 6 用例（train/ 前缀+images/ 平铺回退命中真图、真实嵌套不回归、空格括号名 "img (220).bmp" 直接命中、parse_image 恒 basename、build_coco_json file_name 平铺、download_images_to_dir 落盘恒平铺——预置平铺文件断言 ok_count==1 且不建 images/train）；`tests/dataset_annotator/test_dataset_annotator_io.cpp` 新增 3 用例（写回无前缀且与磁盘平铺一致、split 真实值保留写回、帧条目语义不误伤）。全部用自建 1×1 BMP/JSON 夹具，不读任何真实图片。
- **docs(开发手册) · 手册镜像同步**：`docs/开发手册/ai/neural_network/data/detect_dataset.md` §5.4 判定顺序改回退式（原样→basename 回退→占位）；`ndjson_converter.md` §3.3/§5.3/§5.5/§5.6 + FAQ（file_name 恒 basename、file 字段剥离、下载平铺、旧缓存不迁移）；`examples/数据集标注/README.md` 导入规则与写回口径同步。

### ✅ 验证
- T7 全量质量轮（只读独立复跑）：构建 `test_dataset`/`test_dswy_dataset`/`test_dataset_annotator_io`/`test_dataset_annotator_rescan`/`dataset_annotator` 与 `examples` 聚合目标全部成功（0 error）；`test_dataset` 23 ran/22 passed（唯一失败 `detect_dataset_multibox_target_shape` 为挂账存量红，非本轮引入，不涉改动路径）；`test_dswy_dataset` 5/5、`test_dataset_annotator_io` 10/10、`test_dataset_annotator_rescan` 9/9；ctest 4 目标 3 Passed/1 Failed（即存量红）。
- 质量轮结论：未通过（M5 下载用例 `ndjson_download_target_stays_flat` 原 url 空导致空转假通过；`ndjson_converter.h` `public:` 段无收口导致 `convert_bbox`/`write_file` 连带公开）→ 修复轮两项最小修复 → 修复审查轮通过（只读复核：断言可区分改前 0/改后 1、`ok_count==1`；仅 parse_image/download_images_to_dir/build_coco_json 为 public，convert_bbox/write_file 恢复 private，注释一致；复跑 test_dataset 23/22、test_dswy_dataset 5/5；git diff 净改动仅两文件）。
- 范围核对：T7 共 11 个路径（detect_dataset.cpp、examples/数据集标注/src/{dataset_io.cpp,annotation.h,import.cpp,export.cpp}、ndjson_converter.h、test_dataset.cpp、test_dataset_annotator_io.cpp、手册×2、examples/数据集标注/README.md）；`dswy_validator`/`dswy_codec`/`ndjson_converter.cpp`/`src/ai_network` 零改动；并行会话 debug/AI-v3 改动未混入；未读真实图片；未升号（权威版本仍 1.14.35）。

### 📌 挂账 / 注意
- ndjson 转换产物契约变化：新转换数据集 `file_name` 恒 basename；旧缓存不迁移、靠读端回退兼容。若同一数据集同时存在 `images/train/a.jpg` 与 `images/a.jpg`，转换后统一指向平铺 `a.jpg`（平铺口径下该歧义由用户裁定接受）。
- `image_record` 新增 split 字段缺省 "train"：从头标注/源缺 split 时写回 train，与改前硬编码行为逐字等价；M1 回退命中会打 INFO 日志（日志量随样本数增加）。
- 帧条目用例绕过 importer 直接构造 project，未覆盖 `import.cpp` 对带子目录 videoname 的既有 basename 化（既有遗留问题，非 T7 引入，另案）。
- 读端回退仅测试 `/` 分隔符单级前缀；Windows 反斜杠/多级前缀未单独断言（实现用 find_last_of 兼容）。
- 收尾提交不在本轮做（父会话收尾阶段执行）：严格只暂存 T7 的 11 个路径，勿混入并行会话 debug/AI-v3 改动与其余预存/未跟踪文件。

---

## [Unreleased] - 2026-12-17（标注软件增量：目录补扫新增项 + 滚动条反哺，T5–T6 完成）

> 方案 `docs/compose/plans/2026-12-17-标注软件增量-目录补扫新增项与滚动条反哺.md`（会话 s-98f7ff4ba8，路线 1）。用户原话：「在image下扫到的图片与视频，如果在标注文件内找到了该图片的标注，在左侧的图像列表栏显示为绿色（当前逻辑就是），但缺陷：程序不找image中新增的，没有标注的图片，新逻辑要找到它们，显示为列表栏处名称为白色，其他的格式同理」；后裁定「白色就指现在这个浅灰，不改颜色」；「滑块问题 走反哺路径」。

### ✨ Added
- **feat(examples/数据集标注) · 打开数据集后按 image_dir 增量补扫**：磁盘存在但标注 images[]/videos[] 无条目的图片与视频补入左侧列表（空 boxes、显示浅灰、与从头标注未标注项同口径），不动已有标注项；find_image_media 整串精确 + basename 兜底去重，重复打开不重复添加。覆盖 dswy / legacy COCO / 私有工作文件三格式（annotation.cpp rescan_image_dir，app.cpp 三公共路径调用）。视频作为独立普通列表条目进入，不写 videos[]/不设帧字段。
- **feat(examples/数据集标注) · UI 可见文案改名**：开始页/菜单/状态提示/canvas 点工具提示中的 COCO-Pose JSON → DSWY（用户 sdjw 系笔误，按协议真名）；内部 importer/exporter id、类名、注释与技术文档表述保持不变。
- **refactor(UI/Window/scroll_list) · 滚动条反哺（库内通用控件）**：mouse_motion 补 is_dragging_scrollbar_ 拖动更新（参照 tree_view/sidebar，delta 算 offset 并 clamp、拖动优先、指针移出控件仍更新）；mouse_down 按 thumb 判定滑块/轨道翻页；滑块绘制与命中区统一为 10px（消除原 4px 绘制 vs 12px 命中不一致）。补 tests/ui/test_scroll_list_scrollbar 7 用例与开发手册 §5/§8 同步。property_grid 独立滚动条实现评估后不强制同步。

### ✅ 验证
- T5：ctest -R test_dataset_annotator 2/2（rescan 9/9 + io 8 回归绿）；app.cpp:1522-1523 着色三元式 git diff 无变化（SHA BF848517…B79D40B）。
- T6：test_scroll_list_scrollbar 7/7、test_declarative_basic/test_property_grid 全绿；examples 聚合除 dataset_annotator 曾受并行进程占用外全绿（用户裁定「僵尸进程，杀了就好」，清理后重链成功落盘）；scroll_list.h SHA 893249FB…→FE931E4F…。
- 最终质量轮全量覆盖 T5+T6：DSWY + io + rescan + scrollbar ctest 5/5 全绿，上一轮 DSWY 交付（HEAD 2b89a46e）共存无回归。

### 📌 挂账 / 注意
- **test_html_semantic 2 个 JS 绑定用例失败**（js_binding_wires_events_and_values / js_binding_eval_empty_and_failure）：独立复跑 14/16，git diff 该文件仅 SDL_MAIN_HANDLED 守卫，判定非本轮引入、非阻断；补扫新增项 width/height=0、basename 去重极端场景已由各轮判定可接受。

---

## [Unreleased] - 2026-12-17（DSWY 数据 JSON 协议与两期改造：协议核心 + 一期原地保存 + 二期 dswy 直读，T1–T4 完成）

> 方案 `docs/compose/plans/2026-12-17-DSWY数据JSON协议与两期改造(原地保存+dswy直读).md`（会话 s-98f7ff4ba8，路线 1 串行）与协议真源 `docs/compose/plans/2026-12-16-dswy-data-json-protocol.md`。裁定 R1–R11：DSWY 统一 v 口径 0=不存在/1=遮挡/2=准确（与官方 COCO 一致）；一期「打开即修改现有数据集」，所有保存（含静默自动保存）原地写回被打开数据集自身、结构保真——legacy 写 legacy、DSWY 写 DSWY、v 不翻转；用户原话「『原 coco-pose-json 改名为 DSWY』只是指的命名字，落盘还是 instances.json，格式不变」，即改名仅为协议/称呼命名，磁盘仍写回原 instances.json、不改文件名/扩展名；新建数据集首次弹窗定路径写 DSWY、之后原地。二期新增 type=dswy 直读，旧 ndjson→instances.json 缓存链、coco 工厂、type 默认值零改动（R11）；「同名 dswy = ndjson 缓存」按平铺布局（xxx.ndjson ↔ res/datasets/xxx/、stem 相同）判定，命中直读跳过转换/下载，优先级低于既有 instances.json。

### ✨ Added
- **feat(parser/dswy) · T1 协议核心**：新增 `include/parser/dswy/` 与 `src/parser/dswy/` 四模块——`dswy_data`（§5 各表结构、segmentation polygon|RLE 双形态、visibility 枚举、未知字段 extra 透传）、`dswy_codec`（复用 parser::json::json_value + file::read_text/write_text 的 load_string/load_file/to_string/save_file/mark_dswy，auto_detect legacy 分支），`dswy_validator`（V1–V12 逐条可判定，V12 提示级）、`dswy_flags`（1↔2 机械翻转、0 不变、双向无损）；无第三方 JSON 依赖。新增 `tests/parser/test_dswy.cpp`（42 用例，debug::test）与 CTest 目标 test_dswy。
- **feat(examples/数据集标注) · T2 一期原地保存与 DSWY 写盘**：project 增 `source_path/source_is_legacy/source_v_accurate`；新增 `dataset_io.h/.cpp` 写盘适配层（复用 export.cpp 实例表序列化 + T1 dswy_codec 落地协议标识）；打开 A 后所有保存写回 A 自身、不再写 res/temp，结构保真（legacy 无 protocol、v 不翻转；DSWY 保留 protocol）；新建首次定路径写 DSWY 后原地；face-dataset2 detect 集可打开；videos[]/帧即图片字段落地。新增 `tests/dataset_annotator/test_dataset_annotator_io.cpp`（7 用例）与 CTest 目标 test_dataset_annotator_io。
- **feat(AI/neural_network) · T3 二期 dswy 直读与同名缓存**：新增 `DswyDataset`（继承 DetectDataset 复用 [N,5] 保护构造与坐标映射）与 `type=dswy` 工厂（`create_dswy_dataset`）；ndjson 工厂在缓存判定处新增 R10 增量分支——instances.json 不存在时查同 stem 平铺缓存目录内 DSWY（校验 info.protocol==DSWY_data_json）直读、跳过转换/下载；消费所属/通识关键点与视频帧条目，v=2 不降级。`include/AI/neural_network/core/config.h` type 注释扩为 ndjson/coco/dswy，默认值仍 ndjson。新增 `tests/ai/neural_network/test_dswy_dataset.cpp`（5 用例）。
- **docs(开发手册) · 手册镜像同步**：新增 `docs/开发手册/parser/dswy/` 5 页（README + 4 分册）并更新 `parser/README.md` 索引；新增 `docs/开发手册/ai/neural_network/data/dswy_dataset.md`，同步 `dataset_registry.md`/`ndjson_converter.md`/`detect_dataset.md`/`ai/neural_network/README.md`；`examples/数据集标注/README.md` 同步一期口径。均按 engine 样式，手册↔源码同轮同步。

### 🐞 Fixed
- **fix(文档) · T4 dswy_dataset 手册类别名口径订正**：T3 质量轮回读发现 `src/AI/neural_network/data/dswy_dataset.cpp:150-154` 未调用 fill_class_names、class_names 为空；手册 §4.3/§5.1/§7 原「与既有加载链完全同构」易误读为已填类别名，现按源码如实说明 DswyDataset 的 class_names() 为空向量、不要求 C9 类别名、调用方回退显示 cls 数值，NDJSON/COCO 两路仍按 DetectDataset 既有逻辑填充（不改源码、不改协议设计）。

### 📊 验证
- T1 质量轮 PASS（独立复跑）：`test_dswy` exe 42/42、ctest 1/1；§10 最小示例往返、A2 legacy 不翻转、V1–V11 每条正反例、A4 双翻转还原、无第三方 JSON 依赖全验。
- T2 修复审查轮闭环 PASS：test_dataset_annotator_io 7/7、ctest 2/2（含 T1）；物理落盘证据确认写回原 instances.json、无改名产物、无 res/temp；从头标注路径未改（C1）。
- T3 质量轮 PASS：test_dswy_dataset 5/5、ctest 2/2；同名缓存命中/instances.json 优先/legacy 候选拒绝三行日志实证；R11 零改动经 git diff 逐函数核对（create/create_coco_dataset 函数体零改动，ndjson 工厂仅前置增量分支，config.h 默认仍 ndjson）。
- T4 聚合回归（STANDARDS §4.6）：`cmake --build build --target test_ai examples --config Release` 实跑，退出码 1——失败集中在 2026-08/09 的存量腐化 `tests/ai` 测试（aligned_allocator 类型不匹配 C2440/C2664、RHI register_backend 未解析 LNK2001、C2872 debug 歧义、load_from_ndjson 旧签名 C2664），失败源文件最后改动均久远且 git 无本次改动；按 §4.6「久远腐化可摘除、近期改动须查明」判为存量腐化，本任务不擅自摘除，交质量轮判定。库侧目标（mylib_parser/mylib_ai_network 等）与已构建测试目标（test_ndjson、test_all_gpu 等）正常产出；用户已自行重跑编译，最新结果以用户为准。

### 📌 挂账 / 注意
- **存量红 test_dataset 陈旧断言**：`detect_dataset_multibox_target_shape` 期望 class_id=2，但基线 densify_class_ids 把 {1,2} 稠密化为 {0,1}；T3 对 detect_dataset.cpp 仅作函数可见性提升、函数体逐字等价（git diff 已核），非本任务引入，未改既有测试（见 T3 实现/质量轮检查点）。
- **test_overfit_single_image CTest 工作目录失败**：从项目根运行 1/1 PASSED（首 loss 0.567520 → 末 loss 0.000009），CTest 下因工作目录为 build、相对资产路径找不到而失败，属既有路径假设问题；WIN32 dx12 补链属 CMake 层存量缺陷修复（未改测试源码）。
- 视频逐帧解码库内无 API（ffmpeg 仅 CLI），videos[]/帧即图片仅协议字段落地，真实解码依赖外部媒体层，按方案风险缓解不作阻断。
- DswyDataset 的 class_names() 为空（见上 Fixed），所属点 type_id 固定 -1（无类型登记）；同名 DSWY 候选文件名固定 dataset.dswy.json / <stem>.dswy.json / annotations/<stem>.dswy.json。
- 收尾提交不在本轮做（用户授权后由父会话执行）：严格只暂存基线之外本任务路径，勿混入并行会话 debug 改动与其余预存/未跟踪文件；会话 s-191055e0d5 的并行 debug 计划文件（现名 `docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md`）全程未触碰。
- 版本未升号：权威值 `cmake/Variables.cmake` 的 MYLIB_VERSION 仍为 1.14.35，README/CONTEXT/CHANGELOG 顶部三处一致。

## [Unreleased] - 2026-12-13（核显性能基线与效果取证专项：P0 三行自检 → P1 工具链 → P2 基线 → P3 字段改名 + 效果取证）

> 方案 `docs/compose/plans/2026-12-06-双目深度-GPU-匹配算法重写(Census-+-Hamming-+-SAD-精化).md` §10（接续会话 s-6958ffe04b）。用户裁定原话「性能呢？当前gl挂载在核显上，性能与效果现在还是挂账」+ scope_perf「完整工具链+基线」+ match_field「改为 match=（推荐）」+ 崩溃归因「gl退出时会崩溃，但这是库的历史包袱了……不要错误归因」。Census 调参继续暂停（标定 dy 未达标），本专项只取基线/取证。

### ✨ Added
- **perf(CV/stereo) · P0 三行自检（硬门 PASS）**：%TEMP% 一次性探针（EnumProcessModules 取实际加载 ICD）一次打出三行——GL_RENDERER=AMD Radeon(TM) 610M、LDS=65536 B（GL_MAX_COMPUTE_SHARED_MEMORY_SIZE=0x8262）、ICD=OPENGL32.dll + atio6axx.dll（AMD DriverStore）。每轮采集前后复检，全部通过；未落 5060。
- **perf(CV/stereo) · P1 工具链与采集**：Release 构建 stereo_camera_node + test_cv_stereo_camera；采集脚本（selfcheck 前后夹持 + NODE STDOUT tee + ≥300 帧门槛判定）落 %TEMP%\igpu_perf\，工作区零证据落盘（C-P7）。
- **perf(CV/stereo) · P2 基线（AMD Radeon(TM) 610M / LDS=65536 / SAD 口径，Census 因 610M 驱动 abort 永久降级、census=0.00ms）**：3 个合格轮（test_cv_stereo_camera.exe，≥300 帧）合并 44 个 [depth-timing] 窗口——匹配中位 472.46 ms / P95 516.07 ms，合计中位 474.92 ms / P95 519.00 ms；深度单帧 ~475 ms ⇒ ~2.1 fps（采集流 27–31 fps）。对照目标：单帧 ≤14 ms、合计 ≤25 ms、≥25 fps **全部未达标**（如实记录）；对照 2026-12-06 历史 SAD 基线（匹配中位 920.57 ms / 合计中位 921.79 ms）**−51.3%/−51.5%**（同 SAD 路径，非 Census 性能）。证据 %TEMP%\igpu_perf\p2\p2_analysis_report.txt。
- **feat(CV/stereo) · P3 [depth-timing] 字段改名（match_field 用户裁定）**：`src/CV/camera/stereo_camera.cpp` 日志格式「匹配={:.2f}ms」→「match={:.2f}ms」（帧/census/滤波/合计四字段不动）；手册 `docs/开发手册/cv/camera/stereo_camera.md` :735 与 :1005 同步并标注改名时点。纯日志字段改名，不动算法；tests/ grep「匹配=」零命中，无测试消费旧字段。
- **perf(CV/stereo) · P3 效果取证（口径如实：设备 1280×720 单目、标定=库默认名义值未修、未校正原图、SAD 路径）**：① ORB dy 基线——ORB（2000 特征）KNN+Lowe 0.75（与 include/CV/algo/orb.h 的 orb_match_good 同型口径）对真机左右图匹配 8 帧 313 对，|y_L−y_R| **中位数 6.0 px**（均值 65.3 px；<0.5 px 占比 1.3%）——为「未修标定」基线证据，**非达标宣称**（用户判据理想 <0.5 px、>1 px 先修标定；与 12-10 实测 +6.967 px 同量级互相印证）；② valid 比例——CPU SGBM 复算（参数=库默认 96/9/5/100/32）169 帧，valid（d>0）比例**中位 46.77%**（min 45.12% / max 48.08%）；③ 伪彩图——1%/99% 百分位 + JET + 无效置黑（depth_to_colormap 同口径）3 张 PNG + 原始视差 3 张落 %TEMP%\igpu_perf\p3\。取证工具/证据仅写 %TEMP%（C-P7）。

### 🐞 Fixed
- **fix(CV/stereo) · GL error 滞留误归属修复（P0 阶段）**：dispatch 前残留的 GL 错误标志被误归属到当次 dispatch——begin 段首排空 GL 错误队列后再进入打点，GL error（0x1280/0x0500）归因恢复准确；此前把退出阶段 GL 资源销毁崩溃误当性能阻塞的归因按用户裁定作废（历史包袱，不归因不改）。

### 📊 验证
- P0 三行自检 PASS（每轮采集前后复检一致，GL_RENDERER=AMD Radeon(TM) 610M 恒定）；P2 三轮 ≥300 帧合格（13/15/16 窗口）。
- match= 改名 Release 构建 stereo_camera_node 成功；ctest 回归 test_cv_stereo_calibration / test_cv_stereo_rectify / test_cv_realsense_camera 绿（本轮收尾复跑，结果见下轮 checkpoint）。
- git status 前后 hash 一致（除 stereo_camera.cpp / stereo_camera.md / CHANGELOG / CONTEXT / README 外零新增工作区文件）；587 条用户并行脏改零触碰，无 git checkout/restore/reset。

### 📌 挂账 / 注意
- **真机 dy<0.5 px 未达标**：P3 实测中位 6.0 px（未校正原图口径）再证标定未修前调参无意义；修标定=棋盘格采集/标定工具（下一轮）。
- **Q 重投影换算**：另立专项（沿 T-C 挂账）。
- **Census 610M abort 子进程探针动态回退**：用户裁定「新开吧，暂时不管了」——新开会话另议；现维持按 device_name 预检永久降级 SAD。
- 性能目标（≤14/≤25/≥25fps）未达标为如实结论：SAD 路径 472 ms/帧，Census 降级是主因之一（610M 驱动 abort），标定 dy 未修前调参暂停维持。



> 方案 `docs/compose/plans/2026-12-06-双目深度-GPU-匹配算法重写(Census-+-Hamming-+-SAD-精化).md` §9（接续会话 s-6958ffe04b）。用户裁定原话「标定升为最高优先级，暂停调参」，判据 `|y_L - y_R|` 中位数 < 0.5 px；2026-12-10 实测 dy 中位数 +6.967 px（判据 14 倍），根因是全仓 `stereoRectify` / `initUndistortRectifyMap` / `remap` 零命中、原始灰度直喂 SGBM。本轮只做数据结构 + 校正集成 + 手册同步，Census 聚合窗/speckle/margin 调参继续暂停。

### ✨ Added
- **feat(CV/stereo) · T-C1 标定数据结构扩展**：`include/CV/camera/stereo_camera.h` 的 `stereo_calibration` 新增 `left_distortion` / `right_distortion`（`cv::Vec<float,5>`，顺序 `[k1,k2,p1,p2,k3]`，全零=无畸变）、外参 `R`（`Matx33f=I`）/ `T`（`Vec3f=(B,0,0)`，米）、校正输出 `R1/R2`（=I）/ `P1/P2`（`Matx<float,3,4>` 全零）/ `Q`（`Matx44f` 全零，米制）、`rectified`（false）与 `valid_rectify()=valid()&&rectified`。默认仍是「无畸变 + R=I + T=(B,0,0) + 非 rectify」，旧行为逐像素不变；`valid()` 函数体与 `disparity_to_meters` / `DepthUnit` 逐字未动（C1）。
- **feat(CV/stereo) · public static `build_rectify_maps`**：七参数主重载（标定 + 期望尺寸 + 左右四张 map + 可选回填 out）与五参数便利重载；由 `cv::stereoRectify` + 左右 `cv::initUndistortRectifyMap` 产出 `CV_32FC1` map，尺寸硬门（内参尺寸必须等于目标尺寸），OpenCV 异常 / 空输出 / 尺寸不符一律返回 false；成功时把标定整体拷入 out 再填 R1/R2/P1/P2/Q 并置 `rectified=true`。供 `set_calibration` 与单测共用，不构造相机、不开 GL。
- **feat(CV/stereo) · T-C2 库内 rectify/remap 集成**：`set_calibration` 在 `m_calibration_mutex` 同一临界区内算 map 并整体替换标定与四张 map（与深度线程取快照原子对应），填入 R1/R2/P1/P2/Q、置 `rectified=true`；尺寸不匹配或计算失败置 `rectified=false` + 释放 map，锁外打 `MES::_war`。`depth_compute_once` 在灰度转换后、匹配分叉前单点 `cv::remap`（`INTER_LINEAR`，目标为局部 `Mat`，不取池块），`match_left/right` 指向校正图或原图供 CPU/GPU 共用；`!valid_rectify()` 时完全跳过（默认零额外开销、逐像素容差 0）。米制换算仍走 `disparity_to_meters`，未重复。
- **feat(tests) · 两个 debug::test 目标**：`tests/cv/test_cv_stereo_calibration.cpp`（默认字段全口径、valid()/valid_rectify() 语义、6 条既有 disparity 断言回归）与 `tests/cv/test_cv_stereo_rectify.cpp`（默认恒等逐像素保真、畸变/外参非恒等、尺寸不匹配拒绝、俯仰外参下真实 map 垂直对齐 + 恒等 map 反证、旋转外参结构可用），均经 `mylib_add_simple_test` 注册 CTest。
- **docs(开发手册) · T-C3 同步**：`docs/开发手册/cv/camera/stereo_camera.md` §3.4 补新字段表（类型/默认值/单位/语义/顺序）、§4 补 `build_rectify_maps` / `valid_rectify`、§5.3 补「灰度后单点 rectify/remap、CPU/GPU 共用、默认跳过」、Q17 改为「Q 由 set_calibration 填入，但仍不做 Q 重投影换算」、§8 更新挂账；`docs/开发手册/cv/gpu/shaders/stereo_depth_shader.md` 更正「着色器输入是已校正灰度图」为「库提供 rectify 通路，着色器本身不感知校正」。

### 🐞 Fixed
- **fix(CV/stereo) · T-C2 垂直对齐用例空转（质量轮 F1）**：原 `rectified_map_aligns_vertical_offset` 对常量图 remap 后只断言尺寸/单点非 NaN，map 退化为恒等也会全过。改为俯仰外参 `rot_x(0.06)` + 逐行灰阶合成左右图（右图按真实 map 中心 dy=60 平移），15 采样点断言真实 map `max_real_diff<=2`，并用测试侧恒等 map 反证 `min_identity_diff>20`（实测 21–22）钉死区分力；修复审查轮确认闭环且其余 8 条 PASS 零回归。

### 📊 验证
- T-C1 质量轮（7/7 PASS）：新测试 exe 6 tests ran / 6 PASSED exit 0；`ctest -R "test_cv_stereo_calibration|test_cv_realsense_camera"` 2/2 Passed；git diff 确认 `camera_base.h` 与 `disparity_to_meters` 零改动，未碰受保护文件 `tests/cv/test_cv_stereo_camera.cpp`。
- T-C2 实现+质量+修复+修复审查全链：新测试 exe 6/6 PASSED exit 0；`ctest --test-dir build -C Debug -R "test_cv_stereo_rectify|test_cv_stereo_calibration|test_cv_realsense_camera"` 3/3 Passed（#315/#316/#317）exit 0；C-C1 默认无畸变 R=I 下 remap 逐像素相等（diff_pixels==0，容差 0），6 条 disparity 断言随 realsense 目标回归绿；C-C3 全 `src/CV/camera` 仅 `depth_compute_once` 一处 remap，C-C4 `stereoRectify`/`initUndistortRectifyMap` 仅 `build_rectify_maps`（由 `set_calibration` 调用），无逐帧重算。
- T-C3 文档同步回读源码核对：`stereo_camera.h:106-159` 字段与签名、`:280/:291` 两个重载、`stereo_camera.cpp:583-646` map 构建、`:648-702` set_calibration、`:861-885` 单点 remap 逐项对齐；未改任何 `.h/.cpp`/测试代码，未跑构建（文档任务）。

### 📌 挂账 / 注意
- **真机 dy < 0.5 px 未验证**：用户 scope / tool_scope 裁定「本轮不写采集/标定工具、不做真机验证」，挂账待现场采集；方案 §9 抬头实测 dy +6.97 px 为根因证据，非达标结论。
- **Q 重投影换算未做**：Q 现由 `set_calibration` 填入 `stereo_calibration::Q`，但旋转外参下的 Q 重投影点云另立专项，本模块仍走 `include/engine/core/depth_backproject.h`（compat 裁定「保持公式不变」）。
- **采集/标定工具未写**：下一轮立项；本轮只做库内通路。
- 工作区 580+ 用户并行脏改全程零触碰：无 `git checkout/restore/reset`，未改 `tests/cv/test_cv_stereo_camera.cpp` 与 `examples/Robot Control/logs`；证据/日志仅写 `%TEMP%\dsh-checkpoints\s-6958ffe04b\`。

## [Unreleased] - 2026-12-11（根文档职责规范与版本对齐）

> 任务来源：规范 README/CONTEXT/STANDARDS/CHANGELOG 四文档的任务属性，按职责与近期提交修正内容，并在 STANDARDS 写下每个文件的职责范围。

### ✨ Added
- **docs(STANDARDS) · §9 根文档职责范围**：新增四文档职责总表（README 入口 / CHANGELOG 变更流水唯一详载源 / CONTEXT 工作态上下文 / STANDARDS 规范）、边界细则（版本三处一致、里程碑分工、引用有效性、体量上限、维护时机），并同步进 §7 提交自查清单与顶部关联入口。STANDARDS 由 273→ 315 行。
- **docs(CHANGELOG) · 补录 12-03 CV RealSense 条目**：`84113e31`+`502434af` 已提交但未记账，现补入（RealSenseCamera / depth_colormap / 米制基础设施 / StereoCamera 米制改造 / vcpkg 声明）。
- **docs(CHANGELOG) · 迁入4条 README 唯一副本**：推理并行 T5/T7 批、线程池 SMT 静态归因、推理 V1/V2 并行线 T4a–T4d、ONNX 协议线 T1–T3+T0——原仅存于 README「当前要点」，按 §9 归位到唯一详载源，并修正 11 月条目倒序。

### 🐞 Fixed
- **fix(yolov8-pose) · 红点追踪暗背景漏检（B1）**：白顶帽平台度判据 th7/th31 物理含义写反——MORPH_TOPHAT=src-opening，背景越暗大核 opening 越贴黑背景、th31 越大，该比值实为「局部背景有多亮」而非峰尖锐度，压暗背景时把真光斑拒掉。移除该比值门，只保留与背景解耦的绝对峰值门 th7>=40；新增 LASER_CANDIDATE_CAP=100 限制按红晕降序入顶帽的候选数，封住顶帽成本随候选数无界的标度风险；改正头注中「与照度正交」「只有 k=7 干净」等与实测不符的描述。独立修复审查 PASS：背景 18/18、暗核 8/8、5 基线逐位 du/dv=+0.000000、三误检 None、205406 真斑、640x480 最差 p5=3.10ms<=5.8ms、94 帧真实相机零新增误检。162745/162755 两类暗光/亮背景极限漏检按用户裁定记为已知边界不改。
- **fix(yolov8-pose) · 帧延迟随时间累积**：`node_main.py` 收帧队列 `_frame_q` 原为无界 `queue.Queue()`，收流线程每配对一帧即 put，下游慢时旧帧无限积压、帧越来越旧，端到端延迟从亚实时单调爬到 1s+。改为 `maxsize=1` 有界队列，入队前排空旧帧只保留最新帧（drop-oldest），新增弃旧帧计数供 describe() 观察；延迟有上限、下游慢时偶发跳帧，符合实时追踪优先。上游 C++ 采集/组播已证伪积雪（最新帧覆盖+定时跳拍不补+重组超时丢弃）。用户实机确认延迟问题解决。
- **docs · 死链修正**：README/CONTEXT 引用已被 `729ef158` 删除的 `docs/compose/checkpoints/s-44fa8b5bcb/`，改链到台账固化提交 `e94bbc6f`。
- **docs(README) · 规范冲突修正**：“全中文注释和命名”旧表述与 STANDARDS §1 相左，改为以 STANDARDS 为权威的条款索引表（本次用户明确确认）。

### 📊 验证
- 版本以 **1.14.35** 为权威，同步 `cmake/Variables.cmake`（1.0.0→1.14.35）与 `include/version.hpp`（1.7.4→1.14.35）；version.hpp 经 grep 确认无仓内引用点，零连带影响（各模块 `MYLIB_MODULE_REGISTER(...,"1.0.0")` 与 examples `project(... VERSION 1.0.0)` 为模块自身版本，不受库版本联动影响）。
- 压缩后：README 172838→ 99k 字节（−42%），“当前要点”远期条目压为标题+核心摘要+指向 CHANGELOG（近期 11-21 起与灵枢保留）；CONTEXT 两巨型单元格 6485→1101 字符。所有被 stub 条目逐条核对 CHANGELOG 有对应日期块，无信息丢失；新写仓库内链接（方案/手册/README）均验证存在。

### 📌 挂账 / 注意
- **STANDARDS.md 仍未纳入 git 跟踪**（`git ls-files` 不可见），待用户授权 `git add`。
- 未做全量构建与 ctest 验证（本轮仅文档与两个版本常量改动）；CMake 版本号变更需下次 configure 才会刷新产物 VERSION 元数据。

## [Unreleased] - 2026-12-09（Robot Control 相机→yolov8-pose 链路提效 + py 红点追踪，T1–T15/还债/T5 全过）

> 方案 `docs/compose/plans/2026-12-08-Robot-Control-相机到yolov8-pose组播链路提效与日志治理.md`。根因定量：image 每帧 921600 B / 674 片，674 次 sendto = 67 ms（publish 97.6%），SO_SNDBUF/订阅扇出均否证。端到端 image 25–27 fps 用户实机确认。

### ✨ Added
- **feat(Robot Control) · T15 image JPEG q90 压缩**：`image_msg` 增 codec 字段（0=raw/1=jpeg）、payload 头 5→6 u32、相机 `cv::imencode` q90、python `imdecode` 按 codec 分支；640×480 分辨率与深度逐像素对齐不变，674→约 30–74 片，MLFG 分片协议本体（C2）零改动。
- **feat(Robot Control) · T12 camera_fps_probe 独立 fps 探针**：只订阅 image/depth 两路统计 fps/seq 单调性/字节数，request.json 链式拉起 realsense --quiet；seqOk 同话题单调性判定（修全局 seq 误报）。
- **feat(Robot Control) · T8 启动提速**：探测④ `uv pip list` 输出复用比对 requirements + `uv pip check` 预检 + `--reinstall-deps` 强制重装（不引入包级指纹/代际）；ready 窗口 1500→200 ms。
- **feat(Robot Control) · T9 子进程日志可见性**：`--log-dir <目录>` 句柄重定向落文件（默认 CREATE_NEW_CONSOLE 独立窗口不回归）。
- **feat(yolov8-pose) · py 红点（激光光点）追踪**：`src/laser_detector.py` LAB a 通道阈值 + 开运算 + 连通域（相对面积/跨度 + 填充率，跨分辨率自适应，抗过曝抗阳光大红域）；"口"字靶框绘制；rtv2.0 帧行新增 `l:{p:[u,v],k:[x,y,z]}` 每帧发布，k 复用 depth3d._proto_pt 口径。
- **feat(tests) · set_multicast_interface 单测**：`tests/message/test_udp_mcast_transport.cpp` 5 用例，回归 fragment 127 / message_node 21 全绿。

### 🐞 Fixed
- **fix(Robot Control) · T13 去自订阅累赘**：永久移除相机内 4 个 probe_* 自订阅 + 3 个 discovery socket，RX 取证改 transport stats + 外部探针；depth/image 由 `image_rate_hz` 同频（默认 27，`--rate` 别名）。
- **fix(T11) · 失效注释订正**：`udp_mcast_transport.cpp` SO_SNDBUF 注释从「缓冲装不下逐片阻塞」改为「耗时与订阅方数量正相关、扇出复制为主因」。
- **fix(yolov8-pose) · 红点打偏**：绝对面积/跨度上限误滤含光晕真光斑，改相对比例 + 填充率后原图质心 (72.5,131.9)→(157.8,129.7) 命中真光斑。

## [Unreleased] - 2026-12-08（examples/灵枢 专项二 T1–T10：外部内存调控 · /lingshu/v1 API · --run 改 v1 客户端 · 流式/超时反哺 · --noui）

> 方案 `docs/compose/plans/2026-12-06-2026-12-06-灵枢专项二-外部内存调控-v1-API-流式反哺与noui.md`。路线 1（T1/T2/T10 共享网络与运行库，须全量回归）+ 路线 2（T3/T4/T5/T6/T7/T8 各自闭环），T9 手册同步 + 全量回归收尾。本条目由 T9 手册同步第二遍追加，只记本专项变更，不改写上方既有条目。

### ✨ Added

- **feat(network/api) · T1 `http_server` 流式响应反哺（C13）**：`include/network/api/http_server.hpp` / `src/network/api/http_server.cpp` 增 `stream_route(...)`——handler 可增量写出 SSE 帧（自定义 Content-Type、不强制 Content-Length），底层走 `platform` 的 `send_socket`；既有 `http_handler_fn` / `route` / `send_response` 行为零修改。`tests/network/test_http_server_stream` 与灵枢 `/lingshu/v1/{chat/completions,completions}` 均建在其上。
- **feat(examples/灵枢) · T3 外部内存调控 + 任务 token 协议**：新模块 `examples/灵枢/src/resource/external_memory_client.*`；`POST /api/resource/external/register`（Bearer ctl token 上报 `base_url` + 回调 token，进程内存态、重启失效）；acquire 打包 vram/ram/kv/weights/上下文预算 + 任务 token 上传外部、release 上传撤销；外部已注册时旁路内部预算且 **fail-closed**（不可达/拒绝/超时/响应非法一律拒绝加载，绝不降级）；任务 token（`uid::generate_sk_token` 生成、外部只许原样回显）与 ctl token 严格独立（C11）。
- **feat(examples/灵枢) · T4 KV/上下文预算上限**：新 config 键 `kv_cache_budget_bytes` / `context_budget_tokens`（入写入白名单）；`predict_requirement` 统一走 `effective_context_tokens` 口径——超 KV 预算硬拒绝、超上下文预算先钳制再算 KV；`build_server_extra_args` 的 `--ctx-size` 与预算一致。
- **feat(examples/灵枢) · T5 `/lingshu/v1/*` OpenAI 兼容 API**：新模块 `examples/灵枢/src/v1/`，`GET /lingshu/v1/models` + 4 POST（`chat/completions`、`completions` 真流式；`responses`、`embeddings` JSON 透传）；`v1_auth` 键（默认 0 匿名、1 需 `Bearer <ctl token>`，只作用于本前缀，既有端点零修改）；jit 按需加载（闸门 acquire → LlamaServer 拉起 → RunRegistry 登记 `v1-jit-session`，失败回滚不留幽灵记账）、`model_ttl` 空闲卸载（PID 身份确认，C6 不按端口杀）、`cache_ttl` 非流式缓存（请求体哈希，流式不缓存）、请求级 `jit`/`cache_ttl` 覆盖；`ToolCallDetector` 工具调用接缝（命中抑制调用片段、另起一行加粗提示）。
- **feat(examples/灵枢) · T6 `--run` 改后端 v1 API 客户端 + history 前端维护**：`roles/role_run.cpp`、`roles/run_chat.cpp` 重构——不再自拉 llama-server、不登记 RunRegistry、不走资源闸门、不装外部钩子（所有权裁定：这些全归常驻后端）；改为 `ctl_usable` 探活复用（缺失则 `spawn_self_server` 重入 `--server` + `wait_until_ready`）→ `POST /lingshu/v1/chat/completions` 经 `make_stream_socket_transport` 真流式（C8 禁 http_client，结束只依 SSE 事件边界、不等 EOF）→ `classify_sse_payload` 把后端错误载荷（JSON 字符串/带 `error` 对象/裸文本）按 `[本轮失败]` 报出；history 仍是前端 `vector<HistoryTurn>` 滑窗（C12，`cil_max_history` 默认 8 语义不变，失败轮不进历史）；ctl 会话令牌经 `lingshu.ctl` 分发（`v1_auth=1` 取不到明确报错退 3、不绕过）；收尾只停本会话自启的后端（`POST /admin/shutdown` + 轮询 `/health` 与 `v1-jit-session` 条目清空），复用实例保持运行，绝不按端口扫杀（C6）。配套 `tests/ling_shu/test_lingshu_run_api.cpp`（生产循环 → 真实后端 v1 路由 → 进程内 llama 桩）与进程级 llama 桩 fixture。
- **feat(examples/灵枢) · T7 `--noui/--no_ui/--no-ui` 三别名**：`CliOptions.no_ui` 统一映射，只修饰无参启动器 UI 门（`enter_ui_placeholder` 前置判断），不是启动模式、不参与互斥矩阵、可与任意模式并存；无 UI 编译下零副作用；帮助文本列出三别名。
- **feat(examples/灵枢) · T8 `POST /api/resource/unload` 外部回调卸载**：Bearer ctl token + 任务 token（`external_task_token` 优先、`run_token` 回退）→ RunRegistry 双查询 → PID 身份确认（确认失败不杀）→ `terminate_pid` → 用命中条目自身的 token 清册 → `release_external_token` 撤销外部预算；全链按 token 定位，无端口扫描路径（C6）。
- **docs(开发手册) · T9 手册同步（两遍）**：`docs/开发手册/examples/灵枢/` 新增 `external_memory.md`、`v1_api.md` 两分册；同步 `config.md`（T3/T4/T5 键表与白名单展示口径）、`commands.md`（`--show` 新字段与 `run_plan` 纯函数）、`roles.md`（§5 按 T6 重写为「后端复用/拉起 → `/lingshu/v1` 真流式客户端 → 自启后端收尾停机」）、`server.md`（12 端点清单 + ctl token 分发 + 启动期外部钩子安装 + 线程池 4/8 与流式专用线程）、`frontend.md`（新增 §4 `--run`：流式读法、错误载荷分类、history 滑窗）、`cli.md`（`cmd_run`/三别名/`--port` 互斥与「T6 解析行为零变化」事实）、两份 README（分册索引登记新页、启动模式与 `--run` 联动复核、设计意图不变声明）。

### 🐞 Fixed

- **fix(资源探测) · T2 GPU/显存探测修复 + 公共能力抽取**：把 `examples/ai_cli/src/server/sysinfo.cpp` 的 nvidia-smi 显式候选路径 + DriverStore 递归搜索 + CIM `Win32_VideoController` 回退抽为公共能力（`src/runtime/device/gpu_discovery.cpp`、`nvidia_smi_probe.cpp`、`gpu_info.cpp`），`examples/灵枢/src/resource/resource_gate.cpp` 的 `probe_resources_once` 改用同一实现（`#include "runtime/device/gpu_discovery.hpp"`），ai_cli 侧行为等价。
- **fix(network) · T10 网络层超时分离反哺**：`include/network/types.hpp` 的 `socket_config` 拆 `recv_timeout_ms` / `send_timeout_ms`（默认 0 回落 `timeout_ms`，旧「同时设收发」语义兼容）；`tcp_client` 增可携带 `socket_config` 的构造函数 `explicit tcp_client(const socket_config&)`；`src/network/core/http_connection.cpp` 真正注入 sock_config（连接取 `connect_timeout_ms`、收取 `read_timeout_ms`、发送取 `write_timeout_ms`——此前建了却从未注入）；`receive_data` 收超时映射 `platform_error::connection_timeout` 带明确错误串。红线：不得把 connect 超时当 recv/send 默认，以免切断 llama SSE 长连接（`stream_socket_transport` 走裸 socket + 自建 timeval，与本改动解耦并回归）。
- **fix(communication/core) · Windows `comm::shell()` 引号剥除修复（灵枢显存探测根因）**：`src/communication/core/shell.cpp` Windows 分支旧拼接 `"<powershell>" /c "<cmd>"` 以引号开头交给 `_popen` → CRT 原样交给 `cmd.exe /c`，cmd 的 `/c` 首引号剥除规则破坏内层结构 → **命令根本没执行**（stdout 恒空、stderr 报 `The directory name is invalid.`），Windows 上所有 `comm::shell()` 调用方取不到数据，灵枢显存探测因此 `device_count=0`（用户实机反馈「拿不到显卡数据」）。修复为 shell.cpp:15-22 Windows 分支把整串最外层再包一对引号（`""<powershell>" /c "<cmd>""`），Linux 分支行为不变、`shell_w()` 未改；修复后与原正确形态逐字节等价，既有调用方从「恒空」变「有数据」，属纯增益。真机（混合架构 AMD 610M + RTX 5060 Laptop）`ling_shu --server` 的 `/api/resource/query` 返回 `degraded:false`（由 true 变 false），闸门自报「可用 8151 MiB」，CIM 回退不再触发；未引入第三方依赖（`lfreist-hwinfo` 记为备选观察项，方案 C1「零外部依赖」不变）。配套 `tests/runtime/test_gpu_discovery.cpp` 追加 4 用例（坏候选回退 DriverStore / 真机 smi CSV 解析 / 真机 CIM 回退解析 / shell 捕获断言），共 8 用例全绿。

### 📊 验证

- T6（实现轮检查点 `T6-run-api-client-实现轮.md`）：`build/t6` 的 `ctest -C Release -R lingshu` → `100% tests passed, 0 tests failed out of 22`、`Total Test time (real) = 19.16 sec`；进程级端到端在独立端口 38765/38771 走通「拉起后端 → 两轮流式 → 退出」，收尾无残进程、8765 保护区未触碰、`run_registry.json` 清空；真机 llama 因缺 ggml/llama/mtmd DLL（0xC0000135）不可行，以进程级 llama 桩 + 自动化测试替代（方案允许）。
- T9 手册同步两遍：本条目随第二遍追加；手册一致性质量轮与 T9 新鲜终验均已执行并**通过**（2026-12-09，0 阻断 / 5 非阻断），T9 质量门第 3 条闭环。验收基线为用户裁定的「本专项改动集 CTest + examples 聚合编译」而非全仓全量（用户原话「禁止全量，且编写规范里写的是example需要验证编译」）。
- T9 回归三件套（回归实现轮实测，`build/t9`，2026-12-09）：
  - **CTest（本专项改动集对应目标）**：`ctest -C Release -R "test_lingshu_|test_http_server_stream|test_ssl_frame_log|test_network_timeout_split|test_httplib_direct"` → `100% tests passed, 0 tests failed out of 26`（tests/ling_shu 22 项 + tests/network 4 项），`Total Test time (real) = 20.06 sec`，无 Failed、无 Not Run。全仓 1755 个注册测试未做全量运行（用户裁定「禁止全量」），未构建的其余测试不在本轮结论内。
  - **examples 聚合构建（STANDARDS §4.6）**：`cmake --build build/t9 --config Release --target examples` 增量复跑，失败目标恒为 `docker-helper` 与 `my-cloud-server` 两个 `LNK1181: 无法打开输入文件 mylib_thread.lib`——即本条目下方既有基线腐化（HEAD 69a84936 既存、与本任务无关、另案处理），非本专项引入；其余全部示例目标（含 `ling_shu`、网关、Robot Control、yolov8_demo、ai_cli、手机管理、脚本管理器、数据集标注等）编译链接通过，灵枢零编译回归。
  - **`--run` 端到端（独立端口 38811，非 8765）**：fixture 桩 `test_lingshu_fake_llama_fixture.exe` 复制为 `<exe>/bin/llama-server.exe`，模型 `models/T6Demo/T6Model/t6-model.gguf`（8 MiB 占位），`config.json` `v1_auth=1`，stdin 两轮 + `exit`；命令 `ling_shu.exe --run T6Demo/T6Model --port 38811` → **退出码 0、7.58 s**，stdout 链路完整：「[后端] 灵枢后端已就绪（本会话拉起）：第 2/100 次探测就绪」→「灵枢会话已就绪 … 后端：http://127.0.0.1:38811（POST /lingshu/v1/chat/completions 真流式）」→ 两轮 `>>> ` 流式回复 →「[停机] 本会话拉起的灵枢后端已退出（llama 与注册表条目已清理）」→「[退出] … 本会话拉起的后端已停机」，stderr 空（无 `[本轮失败]`）；后端日志见 5 个 `/lingshu/v1/*` 路由注册与 jit 拉起 `bin\llama-server.exe --host 127.0.0.1 --port 8081`；收尾零残进程（ling_shu/llama-server 进程数 0）、38811/8081 无监听、`lingshu.ctl` 不存在、`run_registry.json` 为 `{"entries":[]}`，**8765 全程 PRE/POST 均无监听（保护区未触碰）**。真机 llama 仍缺 ggml/llama/mtmd DLL（0xC0000135），沿用桩替代口径。
- T9 终验（新鲜质量轮，2026-12-09，**通过**：0 阻断 / 5 非阻断；与上方回归轮并存，两组数字各自标注轮次）：
  - **CTest（本专项改动集，`build/t9` 目标级重建后）**：`100% tests passed, 0 tests failed out of 26`，**两轮 35.48s / 23.69s**（回归轮旧 exe 早于 shell.cpp 修改，其耗时证据在终验中弃用）。
  - **定向回归**：`build/t2` 六目标 **6/6，7.74s**；`test_gpu_discovery` **8/8**。
  - **examples 聚合（STANDARDS §4.6）**：仍仅 `docker-helper` 与 `my-cloud-server` 两个既有 `LNK1181`（mylib_thread.lib，HEAD 69a84936 基线腐化），**零新增失败**。
  - **`--run` 端到端（独立端口 38825，非 8765）**：**退出码 0 / 8669 ms / 零残进程**，8765 全程未碰。

### 📌 挂账 / 注意

- 后端**带载** `/admin/shutdown` 停机在关监听前停滞约 4.5–6 分钟（非本专项任务代码，位于 `role_server` 退出链与库 `http_server::stop`；空载 0.9s、`--run` 自启自停路径 8s 内完整收尾不受影响）——建议另立缺陷任务。
- `default_identity_verifier` 仅 `pid_alive`，PID 复用误杀窗口仍在（沿用 T8 裁定未修）。
- `roles/job_object_guard.*` 与 `RunRegistry::prune_dead_entries` 在 T6 后已无生产调用点（对象移交后端，实现与单测保留，见手册 `roles.md` §5.4）。
- `--run` 与后端同控制台时 Ctrl+C 会同时命中后端 `console_handler`（既有行为，T6 未改）；`v1_auth=1` 时若 `lingshu.ctl` 被外部删除，`--run` 明确报错退 3（不绕过鉴权）。
- **挂账（专项二 T2 轮记录，用户裁定另立缺陷任务）**：① 公共模块 `active_connections` 下溢/连接任务重复执行导致 `test_http_server_stream` 约 4% 概率判红；② `tcp_server::stop()` 不等在飞连接任务；③ message/线程池退出链竞态；④ 流式 worker 尾部无完成信号。
- **观察项**：CIM 回退在混合架构下把核显+独显 AdapterRAM 相加且 32 位截断（本机只得 4608），仅在 nvidia-smi 主路径失效时暴露。

## [Unreleased] - 2026-12-07（Robot Control 专项 2.5：python 侧 yolov8-pose 魔改模型联动，T1–T5 全过）

> 路线 1：T1/T2/T3 前驱质量轮结论采信；T4 质量轮发现致命启动崩溃 → 修复 → 修复审查通过；T5 最终全量质量轮通过（带 3 项非阻塞遗留）。方案 `docs/compose/plans/2026-12-06-Robot-Control-python侧yolov8-pose魔改模型联动.md`。看门狗用户裁定 23:10（覆盖方案 23:20），提前全过进收尾未移交。

### ✨ Added

- **feat(examples/Robot Control Python Node) · 交付物集与两 python 节点**：新建 `examples/Robot Control Python Node/{python_sidecar,yolov8-pose}/`；`python_sidecar` 5 文件自 `examples/python_sidecar` 迁入；`yolov8-pose` 从 `E:\文档\work_space\python\除草机-框选-关键点模型` 最小复制本地改版 yolo 包（third_party/ultralytics 350 文件、src 7 py、infer/realtime、configs、runs/2026-11-90 权重）并新增 `node_main.py`。`examples/Robot Control/CMakeLists.txt` 复制块改源路径、新增 yolov8-pose GLOB 逐文件复制（滤 `__pycache__`）与 UV 整目录复制（源缺失 STATUS 跳过）。
- **feat(examples/Robot Control + config) · camera_info 内参话题**：`config/robot_control.json` 登记 `camera_info=/robot_control/camera_info`，`src/app_config.h` 增 `topic_camera_info`，`realsense_camera_node.cpp` 与 `stereo_camera_node.cpp` 各 1Hz 发布 13 字段 JSON 内参（fx/fy/cx/cy/w/h/stride/align/unit/max_range/baseline/camera/stamp）。realsense D435i 实机 1Hz 五发、内参与 `[intrinsics]` 日志同源（fx=603.406/cx=328.139）。
- **feat(src/communication/python/uv.cpp + src/AI/tool/venv.cpp) · uv 查找链 exe 旁候选**：新增 `get_executable_path().parent_path()/bin/UV/uv.exe` 探测置于 `Get-Command` 之前；命令拼接加引号（`& 'path' cmd`，空格路径必需）；不修环境变量尾部 LF 根因（CHANGELOG 挂账保留）。
- **feat(yolov8-pose/node_main.py) · 官方 python 节点接入**：MLFG 32B 大端头重组（magic 0x4D4C4647、FNV-1a、CRC32、500ms 超时、16MB/32 槽）、camera_info HTTP 8898 注册心跳与内参缓存、depth 权威尺寸按 camera_info w/h 比例换算的 3D 门控（拿不到内参回退 2D）、复用 realtime 全管线、rtv2.0 经 POST /msg 发布、cv2 双窗口。

### 🐞 Fixed

- **fix(yolov8-pose/node_main.py) · MulticastFrameSource 上下文管理协议（T4 质量轮致命缺陷）**：`realtime.py:1571/1649` 无条件调用 `source.__enter__`/`__exit__`，而帧源类只有 `start()`/`stop()` 且 try 只捕获 `RealtimeError`，AttributeError 穿透致节点启动即崩、零帧可读。补 `__enter__`（start+return self）/`__exit__`（stop、不吞异常），对齐 realtime.py:496-501 协议，修复审查通过。

### 📊 验证

- 构建：Release 三目标全成功（rocore/realsense_camera_node/stereo_camera_node），POST_BUILD 复制 7 块；node_main.py 源==包 SHA256 一致（修复已同步）。
- T2 缺口：PATH 失明探针（PATH 仅 System32、Get-Command uv NOT FOUND）命中 exe 旁 bin/UV/uv.exe 输出 uv 0.7.6；`test_python.exe` EXIT=0；§4.1 裁定平台专有+外部环境依赖适用豁免。
- Python 单元 6/6 PASS（MLFG 重组/CRC 丢弃/500ms 超时/相机比例换算/深度 resize/stride 不盲信）；装包后 5 模块导入链 IMPORT_OK、真实 torch2.9.1+cu128 CUDA 前向 (17,8400) PASS。
- e2e：`rocore --run yolov8-pose --smoke120` EXIT=0、uv 四段探测全 PASS、node READY>1500ms、GUI backend=rhi/opengl 1280x800 fps60.4；进程内真实帧源组播分片重组+内参比例换算分段证据 PASS。基线 diff 干净、STANDARDS §7 全过。

### 📌 挂账 / 注意

- `test_python.cpp:41` 仍只测 PATH 分支，源码树未固化 sidecar 断言（临时 PATH 失明探针 + e2e 已覆盖，建议性非阻塞）。
- `examples` 聚合目标 docker-helper / my-cloud-server 链接缺 `mylib_thread.lib`——HEAD 69a84936 既存基线腐化（两 CMakeLists 无 git 改动、全仓无该 lib），与本任务无关，另案处理。
- cv2 双窗口画面与 rtv2.0 POST /msg payload 因 node 独立控制台 stdout 未捕获未直接取证（按方案 §2 分段证据降级，不判失败）。
- 首跑依赖 40 包含 torch+cu128 已由 e2e uv 安装完成，后续会话复用 `package/.venv/python-3.12`；8898 端口被并行会话占用时 camera_info 注册失败会回退 2D（本轮注册 200 正常）。

## [Unreleased] - 2026-12-06（CV 双目深度边缘保持滤波专项 4 期 T1：深度单帧打点 + 无效哨兵统一）

> 4 期 T1 只做两件事：**(A)** 让「深度单帧耗时」从完全不可见变成可测——`depth_compute_once` 加四段 `steady_clock` 计时并每 30 帧打一条 `<StereoCamera> [depth-timing]`；**(B)** 修复 CPU 路径视差无效哨兵与 GPU 不一致的既有缺陷。方案 `docs/compose/plans/2026-12-06-cv-stereo-depth-edge-preserving-filter.md`。T1 的首要价值是把方案的 C4「速度衰退 ≤20%」从不可验证变成可验证。

### ✨ Added

- **feat(include/CV/camera) · `stereo_depth_filter.h` 视差域哨兵统一**：新增 header-only 头文件，导出 `CV::kDisparityInvalid`（`-1000.0f`，与 GPU 着色器 `k_disp_invalid` 同值）与 `CV::normalize_disparity_sentinel(cv::Mat& disparity, int min_disparity)`。判据是 `<= min_disparity - 1`（**不是** `<= 0`，因为 `min_disparity` 允许为负），命中即就地写 `kDisparityInvalid`；对空图与非 `CV_32FC1` 输入直接返回；幂等，重复调用不改变已归一化的图。inline 放头里是为了无设备单测与 T2 滤波复用。
- **feat(src/CV/camera) · `depth_compute_once` 深度单帧四段打点**：`src/CV/camera/stereo_camera.cpp` 用 `std::chrono::steady_clock::now()` 取①帧开始、②匹配前、③匹配后、④滤波后（本轮取米制换算后 / swap 前）四个时间点，用 `std::chrono::duration<double, std::milli>`（**不用** `duration_cast<milliseconds>`，整毫秒截断在毫秒级滤波上会失真）累积到四个新成员，每 30 帧打一条 `MES::_inf`：`<StereoCamera> [depth-timing] 帧=120 匹配=18.42ms 滤波=0.00ms 合计=23.29ms`。计时成员仅深度线程读写，未加锁、未新增拷贝、未改变控制流。`include/CV/camera/stereo_camera.h` 私有区新增 `m_depth_frame_seq` / `m_depth_match_ms_sum` / `m_depth_filter_ms_sum` / `m_depth_total_ms_sum`。
- **test(tests/cv) · `test_cv_stereo_depth`**：新增 `tests/cv/test_cv_stereo_depth.cpp`，两个用例——`sentinel_unified`（哨兵常量值、`min_disparity=0` 与 `min_disparity=-8` 两档判据、多行多列逐像素、`CV_16SC1` 与空图不崩）与 `sentinel_is_idempotent`（归一化两次 `cv::norm(...) == 0`，并先断言首次确实改变了值）。注册 `mylib_add_simple_test(test_cv_stereo_depth CV debug_test)`，不链 GLEW/rhi。

### 🐞 Fixed

- **fix(src/CV/camera) · CPU 路径视差无效像素 `-1.0` → `-1000.0`（行为修复）**：`stereo_depth_cpu` 输出直接来自 `cv::StereoSGBM::compute`，其原生无效约定是 `minDisparity - 1`（默认 `min_disparity = 0` 时即 `-1`），`convertTo(CV_32F, 1.0/16.0)` 后仍是 `-1.0f`；而 GPU 路径用 `k_disp_invalid = -1000.0`。后果是 CPU 回退时 `-1.0` 被消费方当成合法视差 `-1 px`（米制模式下被 `disparity_to_meters` 的 `d <= 0` 吃掉所以无害，视差模式下是真错判）。现于 `convertTo` 之后调用 `normalize_disparity_sentinel(disparity, q.min_disparity)` 统一口径。**对 T2 是硬前置**：导向滤波对有效像素做加权统计，不统一哨兵的话 CPU 的 `-1.0` 会作为合法视差参与 `boxFilter` 均值，把整片无效区污染成 -1 附近的伪值。

### 📊 验证

- Debug + Release 双配置 `cmake --build build --config <cfg> --target mylib_CV test_cv_stereo_depth` 均 exit 0。
- `test_cv_stereo_depth` Debug 与 Release 均 `2 tests ran / PASSED 2`，exit 0。
- 既有红线回归全绿：`test_cv_depth_colormap` 17/17、`test_cv_realsense_camera` 1/1（真机在线）、`test_depth_backproject_cv` 5/5，exit 0。
- 真机基线（`stereo_camera_node.exe --duration 150`，Release，1280×720，GPU 路径）：5 条 `[depth-timing]`，匹配中位 920.57 ms / P95 1103.41 ms，合计中位 921.79 ms / P95 1106.30 ms；同 run fps 27.1、深度计算 150 帧、z_min 0.6316 m。证据 `examples/Robot Control/logs/run4_t1_05_probe_150s.log` 与统计 `run4_t1_07_baseline_stats.log`。

### 📌 挂账 / 注意

- 质量门要求真机 ≥300 帧基线，但实测深度线程仅约 1.0 帧/秒（GPU SGBM 单帧 880–1260 ms），300 帧需约 300 秒满载，会明显拖慢用户机器（330 秒那轮因用户反馈卡顿被中途终止）。本轮实际达成 150 帧，**未达 300 帧**，按不伪造原则如实标注，待后续补采。
- `[depth-timing]` 的「滤波」字段在 T1 阶段尚无滤波实现，实际测的是打点④之前的米制换算全图遍历（约 0.5–2.1 ms），T2 插入导向滤波后才真正承载滤波耗时。
- 实测深度单帧约 900 ms 与采集 fps 27.1 严重失配（约 27 倍），说明深度线程远跟不上采集——这是既有性能事实，非本轮引入，作为后续 A/B 的对照基准。

## [Unreleased] - 2026-12-06（Robot Control 专项 3 期：--run 多包与 --cmd / --help 双形态 / 双目与 RealSense 两个深度相机包）

> Robot Control 3 期三块内容收口：**(A)** `--run` 多包链式启动 + 跨根共享依赖去重 + `--cmd` 传参；**(B)** `--help` 自身用法全表 + `--help <包>` 管道转发包用法；**(C)** 并列新增 `stereo_camera_node`（双目）与 `realsense_camera_node`（RealSense 深度）两个深度相机官方包，内置包 3→5。路线 1 严格串行 T1（run-multi-cmd）→ T2（help-forward）→ T3（camera-packages）→ T4 最终质量轮（只读全量验收），每任务实现轮 + 质量轮闭环；全部改动收敛在 `examples/Robot Control/**`，库零改动（C2），D2 `request.json` 七字段定稿不动（C1）。T4 真机取证证明双目相机已接入且门②③④⑤⑥ 与门⑮ 全部通过，取代 2026-12-05「未接入 → 记未验证」口径（D15 不造假、不 mock）。方案 `docs/compose/plans/2026-12-01-robot-control-phase3-run-multi-help-stereo-node.md`。

### ✨ Added

- **feat(examples/Robot Control) · `--run` 多包链式与 `--cmd` 传参**：`--run <包1> [<包2> …]` 第 1 个 token 为根包，其后不以 `--` 开头的 token 依次追加为新根包（遇其他 `--` 开头参数结束 run 子句，控制权交回主循环）；`launch_one` 增 `extra_args` 插槽，`--cmd <值>` 取下一个 token 整体、按空白拆词后追加到**最近追加的根包** entry argv（exe 与 python 同构，只绑显式根包、依赖包永不注入）；多根共享同一个已展开集合实现**跨根去重**（首见启动一次），重复列根打 `[run] WARN 重复根包，首见生效（跳过重复项）` 后跳过；每包启动前打 `[run] 命令行 [<包名>]: <最终 argv>` 作构造证据；多根时主界面模型改取**首个 CLI 根包**的 `models[0]`（R7）；argv 包名/命令值按进程 ANSI 代码页读入后统一归一 UTF-8（否则非 ASCII 包名在窄串→宽字符处 abort）。
- **feat(examples/Robot Control) · `--help` 双形态**：`rocore.exe --help` 打印自身用法全表（全部既有 flag + 多包 `--run`/`--cmd` 新语法 + 示例）后退出码 0，**不建窗、不进 GUI、零子进程**；`rocore.exe --help <包名>` 走 D8 包名校验 → 包目录定位 → D2 `request.json` 校验 → entry 解析，再以**匿名管道捕获** entry 自身 `--help` 的 stdout/stderr 原样回传后早退，退出码随 entry（转发超时则杀进程，C5 例外路径）；优先级 `--help` > `--list` > `--run`；`sim_robot_node` 与 `tools/ext_node_demo.cpp` 各补 `--help`（打印参数表 exit 0，未知参数行为不变）。
- **feat(examples/Robot Control) · `stereo_camera_node` 双目相机包（新增）**：单进程 3 个 `node_handle`（depth / cloud / rgb）共享一台双目相机（HBVCAM-W2280U3-2，`init(0, left_right, 1280x720, 30)`，不用短路重载以避开其默认 640×480），发 `/robot_control/depth`、`/robot_control/pointcloud`、`/robot_control/image_stereo` 三话题；**D12 零换算**——库标定直出米制，启动断言 `depth_unit()==CV::DepthUnit::meters` 否则报错退出 1，节点内不做任何视差换算，`--fx/--fy/--cx/--cy/--baseline` 只组装 `stereo_calibration` 经 `set_calibration` 覆盖（覆盖来源逐次打日志）；cloud 由米制深度经 `engine::core::backproject_depth` 反投影并做**光学系→机体系转轴 `xyz=(z,-x,-y)`**（修复「点云以原点为中心向上」）；image 取左目原帧，示例侧 `byte_writer::raw` 新载荷；默认 stride 降采样 + 节流防分片洪泛（D11）。
- **feat(examples/Robot Control) · `realsense_camera_node` 深度相机包（新增）**：同构单进程 3 `node_handle`，`#include CV/camera/realsense_camera.h`（PIMPL 零 SDK 头泄漏）链 `mylib_CV`，发 depth/cloud/彩色 `image_realsense` 三话题，**不发红外两路**（D16）；depth 直出米制（`align_to_color` 默认开、无效 `0.0f`、判据 `z>0`）；**D14 init 失败非零退出 + 整链 failfast 中止**（无设备 / `--device` 越界 / 序列号不存在 / init·start 失败 / 单位非米 / 内参无效 → `[ERR]` + `return 1`，`--run` 侧 `ready 判定 [失败] exit_code=1` → 不建窗、不进 GUI、无残留）；两相机包在 `examples/Robot Control/CMakeLists.txt` 各自**独立小门禁**（缺依赖只 `message(WARNING)`，不把 `mylib_CV`/OpenCV 加进主门禁 R10）。
- **docs(examples/Robot Control) · README 同步**：§1/§1.1/§2 CLI 参数表/§2.1 多根 `--run` 与 `--cmd` 规则表/§2.1.3 `--help` 双形态/§5.3 双目包/§5.4 RealSense 包/§8 证据索引逐节同步 3 期口径。

### 🐞 Fixed

- **fix(examples/Robot Control) · 两相机包 DLL 部署（R9 / O1 / O2）**：`CMakeLists.txt` 部署 foreach 原先对 `stereo_camera_node` 与 `realsense_camera_node` **两个** target 都复制 `realsense2.dll`/`realsense2d.dll` 且从不复制其 `lz4`/`lz4d` 依赖——`stereo_camera_node.exe` 导入表对 `realsense2` 引用数为 0（纯冗余，12-03 遗留惰性文件），且两包内 release 变体因缺 `lz4.dll` 加载失败（`err=126`）。改为按包限定复制面：`stereo_camera_node` 不再复制 realsense2 任何变体；`realsense_camera_node` 复制 realsense2 两变体并**成对复制各自的 lz4 依赖**（`realsense2.dll`↔`lz4.dll`、`realsense2d.dll`↔`lz4d.dll`），任一变体存在即连同其 lz4 一起落地，不再出现「DLL 在位却因缺 lz4 加载失败」。实跑核对：`build/bin/{Debug,Release}/Robot Control/package/stereo_camera_node/` 内 realsense/lz4 计数 0，`.../realsense_camera_node/` 内 4 个文件齐全。
- **test(tests/ui) · `test_window_ui` 补 interactive 标签**：`test_window_ui` 是**引导式人工验收程序**（开屏导航 + 数字键跳转，30 项验收靠人看窗口按键判定），无头运行必挂（实测 `0xC0000005` 访问冲突，退出码 `-1073741819`），却注册在默认 CTest 集里污染全量结论。照 `tests/cv/CMakeLists.txt:42-45` 既有范式补 `DISABLED TRUE` + `LABELS "interactive"`：从默认集摘出、仍可 `ctest -N -L interactive` 列出（带 `(Disabled)` 标记），目标照常构建、手动验收方式不变。排查确认 `tests/ui` 下仅此一个「既建窗口又注册 `add_test`」的目标（`window_ui_demo` 与 `test_sdl2_destructor_safety` 本就不注册测试）。

### 📊 验证

- Debug + Release 双配置 `robot_control`（含 `sim_robot_node`/`ext_node_demo`/两相机包）构建 exit 0；`--list` 恰 5 包（字典序 `ext_node_demo` / `python_sidecar` / `realsense_camera_node` / `sim_robot_node` / `stereo_camera_node`）；5 个内置包 `--help <包>` 逐包 exit 0 且输出各自用法。
- T1：多包链式 + 跨根去重（ext 只启动一次）、`--cmd "--duration 3"` 完整命令行回显 + 进程到时消失、交错 `--cmd` 两包各收各参、重复根包 WARN、三个失败用例 exit 1 无残留、单包 `--run` 回归 exit 0。
- T2：`--help` 自身全表 exit 0 不建窗；sim/ext/python 三包转发 exit 0；包名不存在/无效/非法 exit 1；与 `--list`/`--run` 同传优先级有实跑证据；entry 失败退出码透传、转发超时杀进程。
- T3：`stereo_camera_node` 真机门②③④⑤⑥ 与门⑮ 全 PASS（三话题 RX 增长 depth 14→33→54→63、cloud 18→40→63→75；`[calib] fx=1000 fy=1000 cx=640 cy=360 baseline=0.0600m` + `[unit]` 断言通过 + 抽样 `u=120 v=0 z=0.6316m d=fx·B/z=95.00px`；cloud 样本 i=0/621/1155 零 MISMATCH；左目 image 11 帧 2022 分片、像素 FNV-1a32 与 TX hash 全等；`--cmd "--baseline 65 --rate 5"` 覆盖生效；关窗回收 1 子进程无残留）；`realsense_camera_node` 真机门⑧⑨⑩⑪⑫ 全 PASS（depth 25→47→72→94、cloud 25→47→71→92、image 5→9→15→19；`--device 9` 越界 exit 1 且整链中止）。
- 证据 `examples/Robot Control/logs/run3_t1_*.log`、`run3_t2_*.log`、`run3_t3_*.log`、`run3_t4_*.log`（总索引 `run3_t4_70_gate2_retest_index.log`：T1 7 条 / T2 5 条 / T3 16 条逐门 PASS）。
- 收尾修复轮实跑：`cmake --build build --config Debug|Release --target robot_control` 双配置 exit 0；`... --target stereo_camera_node realsense_camera_node` 双配置 exit 0（POST_BUILD 逐条打印 `复制 realsense 运行时 DLL 到包目录: …` 四个文件）；聚焦回归 `ctest --test-dir build -C Debug -R "(ui|message|engine|runtime)" --timeout 240` 25 个测试中 `test_window_ui` 已按预期报 `(Disabled)` 不参与，`test_ui_canvas_bridge` / `test_engine_runtime` 等通过；`test_message_comprehensive` 在 240 s 与 900 s 两次窗口下均 Timeout（该用例单跑耗时本已超窗，与本次改动无关，见挂账）。

### 📌 挂账 / 注意

- 两相机包内参/基线为**规格书估值**（R3，FOV 100° 与 EFL 推算矛盾未解），须标定后方可用于精度评估，**不作精度门**。
- `image_stereo` 1280×720 单帧 2,764,820 B → 2022 分片，库侧整帧重组窗口 `include/message/node/fragment_codec.h:74 kReassemblyTimeoutMs = 500` 小于实测分片到达跨度（min/med/max = 1124.7/1427.6/2364.8 ms），节点侧默认 `image-rate 5` 下 `reassembled=0 timeout=39`；降 `--image-rate 2` 时出现 `reassembled=2`。分片全部到达、CRC 全对、像素与 TX 一致，属**库传输侧特性**，C2 禁改库，仅记录口径。
- 证据采集脚本 `Start-Process -RedirectStandardError` 在 stderr 为空时留 0 字节 `.log.err` 杂散文件（本批 15 个），属采集副产物，非仓库代码问题。
- `tests/message/test_message_comprehensive` 单测耗时已超出常规窗口（240 s 窗口下 4 分钟仍未结束，放宽到 900 s 依旧 Timeout，末段日志停在 TCP/HTTP 客户端断开回收循环，无崩溃迹象），属该用例自身规模问题，与本轮文档/清理改动无关，未在 3 期范围内处理。
- **uv 自动发现缺陷（用户实测 bug，已挂账）**：`rocore --run python_sidecar` 报 `<Python_UV> uv路径不存在且无法自动发现` + `[run] env 探测1 uv 可调用: FAIL | PATH 未发现 uv 且未 python::set_uv_path` → `启动失败 [python_sidecar]: uv 不可用（env 探测① FAIL，PATH 未发现 uv 且未 python::set_uv_path）；不尝试创建 venv`，退出码非 0。**用户反馈新开终端手工 `uv` 正常，但 rocore 仍找不到**。已排除：注册表 `HKCU\Environment` 的 `Path` 为 `ExpandString`、281 字符、含 6 个 `%`（`%Environment%;%My_Lib%;%MCP%` 三对嵌套）、无 CR/LF；`Environment` 变量 242 字符、无 CR/LF、含干净条目 `E:\Environment\cmd\UV`（21 字符，无尾部控制符）；`E:\Environment\cmd\UV\uv.exe` 存在（51966464 B）且 `uv help` 含库内写死的特征串 `An extremely fast Python package manager.`（命中=True）；`powershell.exe /c` 与 `-Command`/`-NoProfile -Command` 在干净 PATH 下行为一致（三者均 exit 0 返回同一路径），排除「`/c` 不生效」假设。**未排除（用户指向的下一处）：折叠变量条目** —— `Path` 用 `%Environment%;%My_Lib%;%MCP%` 三处嵌套，`Environment` 自身 9 段、`My_Lib` 3 段、`MCP` 全文，嵌套展开的边界条件（尤其展开后条目间分隔符、嵌套值内部末尾空项）尚未验证。旁证：本会话在 **explorer 直接派生的新进程**里 `where uv` 成功返回 `E:\Environment\cmd\UV\uv.exe`，而 **harness 进程链（explorer → DeepSeek Harness.exe ×3 → pwsh.exe）内存中的 `Environment` 变量为 250 字符、带 8 个 LF**，展开后 PATH 出现 `E:\Environment\cmd\UV\n` 等尾部带 LF 的条目；隔离实验证明**仅「条目尾部 LF」会让 `Get-Command` 完全失明**（干净项成功、尾部加 LF 失败、前缀加 LF 仍成功），与注册表内容不符，故污染来自进程环境继承链而非注册表本身。已定位的**设计缺陷**（与本次现象是否同因未定，但确定该修）：`src/communication/python/uv.cpp:36-49` `auto_discover_uv()` 只有一句 `Get-Command uv`，**无任何回退候选**，PATH 一坏即彻底失败；`:18-33` `set_uv_path` 不校验路径存在/是文件就无条件赋值再回滚；`:60` `std::string cmd_str = g_uv_path.string() + " " + cmd;` 命令拼接未加引号（路径含空格即碎，实测 `powershell.exe /c "C:\...\uv space test\uv.exe --version"` 报 not recognized）；`src/communication/core/shell.cpp:9-50` `shell()` 只收 stdout、丢弃 stderr、不返回退出码，导致失败原因不可见。建议修法（留给后续）：exe 旁候选（`<exe_dir>/bin/UV/uv.exe` 与 `<exe_dir>/res/bin/UV/uv.exe`，照 `examples/手机管理/phone_pipe.hpp:204-227` 范式）+ 环境变量 `UV_HOME`/`UV_INSTALL_DIR` 探测（注意本机 `UV_HOME=E:\Environment\python\UV` 是缓存目录、**不含 uv.exe**，不可盲信）+ PATH 逐项枚举兜底（自己遍历并逐项 trim 去 CR/LF/空格，不依赖 `Get-Command`，参考 `src/communication/git/git_config.cpp:56-96`）+ 路径存在性校验 + 命令改用 `& '<path>' <args>` 单引号形式（实测含空格路径 exit 0）+ 新增带 stderr/exit_code 的内部 shell 变体；示例侧 `examples/Robot Control/CMakeLists.txt` 还需补 `res/bin/UV` → 输出目录 `bin/UV` 的复制（照 `examples/手机管理/CMakeLists.txt:66-83`），使用户即使 PATH 全坏也有 exe 旁 uv 可用。用户裁定本轮不深挖，转双目相机流程。

## [Unreleased] - 2026-12-06（灵枢 --run 端点修复 + 自维护上下文前端化 + llama 进程清理，T10/T11/T10b 全过）

> 接续会话（谱系 s-6fff76e699 → s-089de0adee → s-74fbbda8f6 → s-d1cd67ea36 → s-a7073299c8）。用户人工验收 `--run lmstudio-community/Qwen3-4B-Thinking-2507-GGUF` 输入「你好」输出整段「ATEDS-1000B-1220 型号编号是什么意思」EEworld 转载文章（根因实证：`/completion` 原始续写端点不套对话模板 + 无 history + reasoning_format=none）。T10/T11/T10b 三任务路线 1 串行，每任务实现轮+质量轮（T11 含修复轮+修复审查轮）闭环，最终全量质量轮 A–E 全过。方案 `docs/compose/plans/2026-12-04-examples-灵枢-search-run-show-增强与模型运行底座.md`（§7 台账补 3 条）。

### ✨ Added / Fixed

- **fix(examples/灵枢) · --run 对话端点**：请求路径 `/completion` → `/v1/chat/completions`，请求体改 messages 数组 + `chat_template_kwargs.enable_thinking=false`；SSE delta 解析从 `{"content":...}` 改为 `choices[0].delta.content` + `reasoning_content`（思考折叠不污染正文）；同步测试桩/e2e/手册口径。
- **feat(examples/灵枢) · 自维护上下文前端化（用户裁定）**：多轮 history 只存前端 CLI 内存（不进 --server 后端常驻进程，C1）；轮次与字节预算合并为单键 `cil_max_history`（默认 8，为后续 UI 多对话窗预留），预算 = `context_length`（--set 值，缺省 gguf 最大上下文，再缺省 4096）× 1.5 字节/token，满后滑窗丢最旧整轮。
- **fix(examples/灵枢) · 后端退出 llama 常驻（用户报 bug）**：本次自启 llama-server 纳入 Windows Job Object（KILL_ON_JOB_CLOSE，复用 examples/Robot Control 既有模式 + LlamaServer::native_process_handle() 规避 PID 复用竞态），强杀时 OS 自动收割；启动期 `prune_dead_entries` 清死条目（只删表不 kill）；正常退出链与 --server 停机链未动。

### 📊 验证

- 全链编译成功（`ling_shu` + 全部 `test_lingshu_*` + 聚合目标 `test_ling_shu`）；`ctest --test-dir build -C Release -R '^test_lingshu'` **14/14 Passed**；最终质量轮 A–E 全过、git status SHA256 开工=收工零新增改动。
- 既有失败面不碰：`test_debug_test_sample`（Release 必失败）、`--target examples` 两处 LNK1181。

### 📌 挂账 / 注意

- 非阻塞遗留（均已如实标注）：`enable_thinking=false` 未实机验证；强杀收割真机人工验收未做；`context_length=4096` 显式设置与缺省不可区分；1.5 字节/token 为估算系数；`--show` 键表硬编码需手动同步。
- 纪律：工作树有大量用户并行改动，仅暂存本次路径；8765/8081/8082 用户自有 llama 实例保护区未动。

## [Unreleased] - 2026-12-04（灵枢全量重构：单 exe 多角色前后端分离 + 魔搭模型管理 + llama 本地构建 + 手册同轮）

> examples/灵枢 旧「AI 聊天客户端」约 3100 行全删重建（方案 C7）：单 exe 多角色（前端启动器 / --server 后端常驻 / 6 业务命令 HTTP 转发 / --stop 本地停机 / --help 静态帮助，9 种启动模式 + --stop），前后端经 127.0.0.1 本地 HTTP 三端点（/health、/api/command Bearer、/admin/shutdown）+ exe 旁 lingshu.ctl（独占创建/PID 校验/退出清理，单实例只观测不杀）协作（网关先例同构）。T1–T9 路线 1 串行（T1/T2 解耦并行），各任务实现轮+质量轮闭环，T7/T9 质量轮均 PASS。comm 反哺两独立目标：mylib_communication_git（GitClient clone/pull/version，argv 化 + 依赖注入 + 12 值 GitError）与 mylib_communication_llama（LlamaServer 生命周期 + LlamaApi HTTP 封装 + HttpTransport 可注入，13 值 LlamaError，不依赖 httplib/network）。T9 用户裁定：业务命令默认人读排版（固定模板展示层）、模型目录两层扫描（一层旧形态 + 两层 发布者/模型，LM Studio 同构，--install 两层落盘）、--server 侧 30s 快照增量扫描（--list 读缓存 from_cache）、config.json 首次运行自动生成（推翻 T4 缺省不生成；已有文件哪怕损坏不自动重写）、键白名单 port/models_dir（models 别名归一；未知键报错退 1）。--stop 为用户裁定追加（推翻原方案 §3「不加 --stop」），并入 T7 质量轮验收。llama 链路：%TEMP%/lingshu/llama.cpp 判定表安装（--update pull/clone+构建；无 update 且 bin/ 无产物走本地源码构建/清理重 clone/缺失 clone；bin/ 有产物零 git/cmake 返回已装）、GPU 开关探测（CUDA→-DGGML_CUDA=ON、ROCm→-DGGML_HIP=ON）、产物整批拷 exe 旁 bin/（按 build/bin/Release → build/Release → build/bin → build 根顺序取命中目录，待拷清单 = llama-server.exe + 该目录运行时 DLL（llama*/ggml*/mtmd*，含 llama-server-impl.dll）+ 可选 VC 运行库（只从 redist/seed 或 VCToolsRedistDir 取，绝不用 System32），按小写文件名去重后逐个 cmake -E copy_if_different）。下载完整性按方案 0.4 三层策略在灵枢应用层规避（库 chunked/4096 缺陷本体不修）：流式下载 + chunked 应用侧增量解码 + 字节数/SHA-256 断言删残。SSL 帧日志降噪（T6）：network::http::ssl_frame_log 开关（默认关闭）+ NETWORK_SSL_FRAME_LOG 懒求值宏，消除高频收发逐帧写盘洪峰。手册同轮：新建 docs/开发手册/examples/灵枢/（总览+8 分册）与 docs/开发手册/communication/llama/（3 册），修正 communication/git/ 6 页（旧蛇形假设名按现码 GitClient 等大驼峰类名重写），network/09 SSL 门控小节核对一致。方案 `docs/compose/plans/2026-12-02-2026-12-02-examples-灵枢-全量重构-前后端分离与llama模型管理.md`。

### ✨ Added

- **feat(examples/灵枢) · 单 exe 多角色重构**：命令矩阵 9 种启动模式 + --stop（互斥规则与退出码 0/1/2/3 解析期判定，examples/灵枢/src/cli/）；前端探活→ProcessPipe 重入 --server（detach + 50×100ms 就绪轮询）→ UI=ON 占位接口 / OFF 退出（LINGSHU_BUILD_UI 默认 OFF）；后端常驻三端点 + lingshu.ctl + 优雅停机（唯一退出链：置位标志→http_server.stop()）；业务命令前端转发（C1：前端无业务逻辑，grep 检查面）+ 人读排版打印。
- **feat(communication/git) · 反哺入库**：include/communication/git/ 四头 + detail 二头、src 同构实现、目标 mylib_communication_git（PUBLIC 依赖 communication+message）；GitClient clone/pull/version（argv 化、位置参数前插 --、前置校验省子进程）、依赖注入 detail::CommandRunner、错误模型 GitResult<T>+GitError（12 值）；库级测试 tests/communication/git/test_git.cpp。
- **feat(communication/llama) · 反哺入库**：LlamaServer（start/wait_ready/stop、状态机 idle/running/stopping/stopped/failed、优雅停机+强制兜底）+ LlamaApi（health/wait_ready/props_json/complete + get/post 扩展点）+ HttpTransport 抽象与默认 socket 传输；目标 mylib_communication_llama（仅依赖 communication，独立可构建）；库级测试 tests/communication/llama/test_llama.cpp（--fixture-server 自包含夹具）。
- **feat(examples/灵枢) · 魔搭模型管理**：免鉴权公开 API 纯 C++（搜索 PUT /api/v1/dolphin/models、详情/文件清单/下载含 LFS 302 追重定向）；下载完整性三层策略（0.4）：http_client::download 流式 + chunked 应用侧增量状态机解码 + Content-Length 字节数断言与魔搭 Sha256 逐文件复核，失败删残回滚；模型目录两层扫描与两层落盘（models_dir/<发布者>/<模型名>）。
- **feat(examples/灵枢) · llama 本地构建链路**：--install llama 判定表（纯函数 decide_llama_install 五分支）；detect_gpu_stack 探测（CUDA/ROCm 优先级）→ cmake 追加 GGML_CUDA/GGML_HIP 开关；版本推断 git describe（回退 CMakeLists VERSION）；--show 出 llama_run_config（not_installed/source_only/built 三态 + suggested_args）。
- **feat(examples/灵枢) · 定期增量扫描（T9）**：--server 常驻侧 ModelCache 30s 快照比对（路径+mtime+子项计数），无变动不重扫，--list 读缓存（data.from_cache=true），直连场景退化现扫现答。
- **feat(network) · SSL 帧日志降噪（T6）**：include/network/core/http_connection.hpp 新增 network::http::ssl_frame_log 开关（is_enabled/set_enabled，默认关闭）+ NETWORK_SSL_FRAME_LOG 懒求值宏；三条逐帧 _log 日志默认不写盘，错误分支保留 _err；单测 tests/network/test_ssl_frame_log.cpp。
- **docs · 手册全套同轮**：新建 docs/开发手册/examples/灵枢/（README 总览含最小开始 + cli/roles/config/commands/model_scope/llama_repo/server/frontend 八分册，engine 样式、路径自仓库根）；新建 docs/开发手册/communication/llama/（README + llama_server + llama_api）；communication/git/ 6 页按现码重写（GitClient/GitResult/GitConfig 等大驼峰类名，补实现落地后的处理流程，删「实现待落地」待确认项）；communication/README.md 索引同步（git 状态改已落地、登记 llama 子模块与依赖树）。

### 📝 Changed

- **feat(examples/灵枢) · config 口径（T9 裁定）**：config.json 首次运行自动生成（--server 启动路径 + 业务命令路径触发 ensure_default_config；--help/无参探活不落盘；已有文件哪怕损坏不自动重写）；键白名单 port/models_dir，models 为读取别名同义互认、写入归一 models_dir，未知键报错退 1；端口三档 ctl > config > 默认 8765（单独 --port 退 2）；config 内路径 JSON 双反斜杠转义，建议经 --set 写入。
- **docs(examples) · CMake 注释同步**：examples/CMakeLists.txt 灵枢条目注释由旧 code.html 描述改为现架构一句话（仅注释行）。

### 📊 验证

- T1–T9 每任务实现轮 + 独立质量轮闭环（T7/T9 质量轮 PASS；A 段最终质量轮由父会话另轮执行）；灵枢单测 6 目标注册 CTest（test_lingshu_config/inventory/reply_format/model_scope/llama_repo/frontend），反哺库测 test_git / test_llama 自包含夹具全绿。
- 9 种启动模式 + --stop 冒烟符合命令矩阵与互斥规则（含 --stop 探活命中停机退 0、后端未起退 3）；T7 端到端闭环经父会话实测通过（独立端口验证，用户自有后端实例 8765 未动）。
- 手册与代码同轮：手册页命令矩阵/退出码/config 口径/判定表均对照现码核对（以代码为准）。

### 📌 挂账 / 注意

- A 段最终质量轮（全量覆盖 T1–T9）未在本轮范围，由父会话排程；本会话为 T8 文档手册同步（只改文档与 CMake 注释行，零代码逻辑改动）。
- UI 为占位接口（examples/灵枢/src/ui/ui_placeholder.cpp），本体待下阶段声明式 UI 接入；LINGSHU_BUILD_UI 两配置编译绿为既有质量门。
- 灵枢产物按整批口径拷 exe 旁 bin/：llama-server.exe + 构建树运行时 DLL（llama*/ggml*/mtmd*，含 llama-server-impl.dll）+ 可选 VC 运行库，按小写文件名去重逐个 copy_if_different，成功项记入 copied_artifacts（方案 §7 台账 279 行裁定），后续文档勿再写「未拷贝」。

## [Unreleased] - 2026-12-03（CV RealSense 深度相机 + 双目米制深度 + 深度伪彩渲染）

> 提交 `84113e31`（实装，48 files）+ `502434af`（vcpkg.json 补 `realsense2` 依赖声明）。本轮补录：该批已提交但当时未入 CHANGELOG。

### ✨ Added

- **feat(CV) · RealSenseCamera**：`include/CV/camera/realsense_camera.h` PIMPL 实装，公有头零 librealsense 泄漏；四路流 color BGR8 / depth Z16 / IR1 Y8 / IR2 Y8，640×480@30，深度出 `CV_32FC1` 米制（无效 `0.0f`），`align_to_color` 默认开；无 SDK 时 stub TU 顶替实装 TU。
- **feat(CV) · 深度伪彩渲染**：`include/CV/camera/depth_colormap.h` 百分位直方图法，返回 `mylib::result<DepthRange, cv_error>`；固定量程压空时回退百分位区间而非整帧拒绘。
- **feat(CV) · 米制基础设施**：`CameraBase` 新增 `CV::CameraIntrinsics` / `CV::DepthUnit` / `CV::disparity_to_meters`，与 `protected virtual on_preview()`（默认行为逐字等于原 imshow 块）。
- **feat(engine) · 内参互转**：`engine/core/depth_backproject_cv.h` 以 `__has_include` 守卫提供 `to_engine_intrinsics` / `to_cv_intrinsics`（逐字段拷贝），engine 仍零依赖 CV。
- **test(CV) · 三目标入库**：`test_cv_realsense_camera`（无设备软跳过）、`test_cv_depth_colormap` 17 用例、`test_depth_backproject_cv` 5 用例；双目测试改米制口径。
- **docs · 手册三新页**：`realsense_camera.md` / `depth_colormap.md` / `depth_backproject_cv.md`，同步 `cv/README` 四表与 `camera_base` / `stereo_camera` 两页。

### 🐞 Fixed / Changed

- **feat(CV) · StereoCamera 米制改造**：新增 `stereo_calibration`（`CameraIntrinsics` + `baseline_m`，缺省按 HBVCAM-W2280U3-2 规格推算 fx=fy=1000 / cx=640 / cy=360 / 1280×720 / 0.06 m，**名义值非实测**）；`depth_compute_once` 内按 `Z=fx*B/d` 换算（无效 `0.0f`）；内参传全 0 可退回视差口径（无效 `-1000.0f`），新 `depth_unit()` 查单位。
- **chore(deps) · vcpkg 声明补齐**：`vcpkg.json` 补 `realsense2`；构建侧 `CONFIG QUIET` 探测 + `MYLIB_HAS_REALSENSE` 宏驱动实装/stub 互斥条件源。
- **test(CV) · 腐化隔离**：交互式 demo 标 `DISABLED` + `LABELS interactive` 摘出默认 CTest 集。

### 📌 挂账 / 注意

- 真机未验证：四路流协商、align 是否保留 IR 帧、`depth_scale` 实测值、双目内参为名义值待实测标定。

## [Unreleased] - 2026-12-02（rhi 调试层复活与日志减负）

> `include/rhi/debug/` 死代码整层复活并接线：单一开关 `RHI_DEBUG_ENABLE`（宏层 `rhi_debug_config.h` 永编译，15 个重头整头 `#if` 包裹，关闭态零成本已证）+ 中立主开关 `include/mylib/debug_profile.h`（`RHI_DEBUG_ENABLE`/`MYLIB_V3_PROFILE` 联动，改一处两层同开，rhi 零 AI 依赖）；DX12 四热路径头 88 处逐 dispatch/submit `print` 改懒求值 `RHI_TRACE`（关闭态 0 行/秒，对照改造前 ~9k 行/s、~0.5 MB/s）；`context_factory::create` 收敛点接线 debug 包装，启用态程序退出打印报告（直接 I/O 绕开 message）；测试债清理（删 4 个腐化纯打印目标 + `test_rhi` 转为 27 目标聚合构建目标，STANDARDS §4.2/§4.6）+ 新增 `test_rhi_debug_layer`；日志打印开销度量 272.2 µs/次（合成口径，历史日志字节率交叉闭环）。R0–R4 每任务实现轮+质量轮 + 最终质量轮全过（首轮 FAIL 阻塞 B1 经修复轮+修复审查轮改判 PASS）。方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md`。

### ✨ Added

- **feat(rhi/debug) · 调试层复活**：宏层 `rhi_debug_config.h` 新建（`RHI_DEBUG_ENABLE` 唯一定义点 + `debug_level`/`should_log`/`RHI_TRACE` 懒求值宏 + trace 计数设施）；`debug_macros.h` 实体迁入宏层仅留兼容 include；11 个既有重头（profiler/statistics/frame_history/debug_device/debug_resource/debug_layer/resource_viewer/buffer_inspector/texture_preview/metrics_timer/gpu_timer）整头 `#if RHI_DEBUG_ENABLE` 包裹修腐化；新增 `debug_exit_report.h`（退出报告，直接 I/O）与 `debug_hook.h`（包装槽）；中立主开关 `include/mylib/debug_profile.h`（`MYLIB_V3_PROFILE`/`MYLIB_DEBUG_PROFILE` 定义点，AI 侧 `profile_switch.h` 改为只 include 它）。
- **feat(rhi) · context_factory 接线**：`include/rhi/context.h` 引入 `debug_hook.h` 包装槽，`create()` 收敛点按 `RHI_DEBUG_ENABLE` 包 `debug_context`；包装默认透明保 C4/C7（active device 恒指 inner）。
- **feat(rhi/dx12) · 热路径减负**：`dx12_command.h`/`dx12_command_queue.h`/`dx12_staging_buffer.h`/`dx12_descriptor_set.h` 88 处逐 dispatch/submit `print(MES::_log)` 改 `RHI_TRACE`（懒求值，关闭态 0 行/秒、无字符串拼接）。
- **test(rhi) · 测试债清理与聚合目标**：删 `test_rhi`/`test_rhi_opengl`/`test_rhi_web`/`test_hlsl_compile` 4 个腐化纯打印目标（mtime 2026-08-17，符合 §4.6 摘除前提）；`test_rhi` 目标名腾出改作聚合构建目标（`_RHI_ALL_TEST_TARGETS` 按创建点收集，27 目标两态全量构建全绿）；新增 `test_rhi_debug_layer`（假 context 验证包装转发与两态存在性）；`test_gl_bind_state`/`test_rhi_fp16_ext_probe` 5 处 `debug::test::` 改 `::debug::test::` 根限定修 C2872。

### 📊 验证

- 聚合 `test_rhi` 27 目标两态全量构建 errors=0/warnings=0；`test_rhi_debug_layer` 两态真跑 exit 0；运行级联动探针 8/8 PASS（C7 真机 RTX 5060 成立）；C4 同构比对 PASS（22/23 ctest，唯一失败与基线逐字一致）；C1/C2/C5/C6 终验全 0。
- 开销度量：合成负载 6 窗口交错，none 4–5 µs vs verbose 7.75–8.85 s，**272.2 µs/次输出**（3 万次/8.167 s，质量轮重算值）；历史训练日志 92.8 MB / 997,635 行 / ≈0.5 MB/s 与计数器估算闭环误差 <8%；计数器自身 ≈55–90 ns/次单列（C9 达标）。

## [Unreleased] - 2026-12-01（Robot Control 专项 2 期：STL 入库 / python 环境预检 / 包进程独立控制台 / 模型跟随根包）

> 四项整改收口：engine 模型层纳入 STL（枚举/路由/两代同头/21 用例/手册四份）、python 包启动四段只读预检与损坏重建（零库改动）、包进程 CREATE_NEW_CONSOLE 独立控制台 + 1500ms 存活判定（--ready-ms 可覆盖）、主界面模型跟随 --run 根包（modelDispatcher 统一 stl/obj/gltf/glb/pmx 单色加载 + CMake 样本复制 + 正式补链 mylib_engine）。路线 1 串行 T3→T4 + T5 最终质量轮**通过**（T1/T2 前驱实现轮经 T5 统一复核）；Debug+Release 构建 exit 0、test_model_dispatcher 21/21、C1 白名单基线零消失、C3 通信库零改动。方案 `docs/compose/plans/2026-11-30-robot-control-phase2-package-env-console-model.md`。

### ✨ Added

- **feat(engine/asset/model) · STL 升格正式格式**：`model_format.h` 枚举末位追加 `modelFormat::stl`（既有值不变）；`stl_model.h` 两代同头——兼容层 `stl_model` 接口零变化 + `stlDocument`（SoA position/normal/indices）/`parse_stl`/`stlModel final : public model`（byte_size 按容器 size×sizeof）；新增 `src/engine/asset/model/stl_model.cpp` 编入 `mylib_engine`（不再 header-only）；`model_dispatcher.cpp` 路由 + acquire/unload 两处枚举上限同步；`test_model_dispatcher` 新增 2 例（19→21 全绿，自有样本 tests/engine/res/models/robot.stl）。
- **feat(examples/Robot Control) · python 环境预检**：`package_manager.h` ensure_python_env 重写为四段只读探测（uv 可调用 / venv python 可执行 / 版本匹配 request.python / uv pip list --python 退出码）前置任何创建；全 PASS→REUSE、目录在但任一 FAIL→CORRUPT 清空重建（删前校验路径）、uv 不可用中止不创建。
- **feat(examples/Robot Control) · 包进程独立控制台与存活判定**：`launch_one` 加 CREATE_NEW_CONSOLE（与 CREATE_SUSPENDED 并存，先 AssignProcessToJobObject 后 ResumeThread）；启动判定三段口径（WaitForSingleObject ready_ms：超时=READY / 提前退出=GetExitCodeProcess 判失败中止整链 / 0=skipped）；`main.cpp` 新增 `--ready-ms`（默认 1500，负数归 0）。
- **feat(examples/Robot Control) · 模型跟随根包与多格式加载**：launcher 暴露 root_package_info，main.cpp 取 models[0] 相对包目录解析（未声明/丢失回退 assets/robot.stl，日志「模型来源/路径/格式」三字段）；scene_view 持 modelDispatcher、build_mesh_from_model 统一五格式合并单色 mesh_layer、release 在 destroy/abandon/析构三处配对；CMake 从 tests/engine/res/models 复制样本到 assets/models/ 与包内 models/（中文路径 pmx 实测复制成功）；sim 声明 models/robot.stl、python_sidecar 改声明 cup.pmx；robot_control/sim_robot_node 补链 mylib_engine。
- **docs(examples/Robot Control) · README 同步**：§2.1.1 四段预检口径、§2.1.2 独立控制台与三段判定、§6 模型跟随根包语义与格式清单/单色限制。

### 📊 验证

- Debug + Release 构建 exit 0（正式补链后干净源码树重建不再 LNK2019）；`test_model_dispatcher` 21/21（Debug 实跑 EXIT=0）。
- 端到端取证：--run 独立控制台窗口×2 + ready 判定行；failfast 用例（entry=立即退出程序）exit 1 无残留；--ready-ms 0=skipped / 3000 实测间距 3009ms；关窗后子进程与窗口全部消失；--list 三包回归。
- 模型切换：sim=stl 72 面 / python_sidecar=pmx 391 面（四段探测 REUSE + 截图）/ obj 13 面 / gltf 1 面 / glb 1 面（自有样本组装未联网）；--smoke 无借出告警（acquire/release 配对）。
- C1 白名单快照锚定比对（207→214 条）基线零消失零越界；C3：git diff 对 include/src/communication 为空。证据 `examples/Robot Control/logs/run2_t2_*.log`、`run2_t3_*.log`、`run2_t4_*.log`。

## [Unreleased] - 2026-11-30（手机管理 phone：tests adb_demo 迁出为示例交付物）

> 摘除 `tests/communication/adb`（adb_demo.cpp / adb_stream_viewer.cpp / adb_decode_pipe.hpp），交付示例 `examples/手机管理`，主程序 `phone`（target `phone`，输出 `build/bin/<CFG>/手机管理/phone.exe`）。原 `--list`/`--showscreen`/`--help` 能力保留；新增 `--show <分辨率>` 显示尺寸链条；依赖可执行文件查找顺序改为「显式参数 > 程序位置/bin/<名称> > res/bin/<名称> > 环境变量 > PATH」；修复网络连接下屏幕方向探针不可用。

### ✨ Added

- **feat(examples/手机管理) · 主程序 phone**：`main.cpp`（CLI/主循环/显示）+ `phone_pipe.hpp`（依赖查找、显示几何探针、ffmpeg 解码管线、子进程三管道）。`--show <serial> [codec]` 等价 `--showscreen`；`--show 720p|1080p|<宽>:<高>` 为显示尺寸链条，接在显示命令之后（顺序无关），帧解码后等比缩放到该尺寸再显示，采集尺寸不变。
- **feat(examples/手机管理) · 依赖查找顺序**：显式 `--adb`/`--ffmpeg` > 程序位置（`file::get_executable_path()`）/bin/ADB|FFMPEG/<exe> > 程序位置/res/bin/<名称>/<exe> > `MYLIB_ADB_PATH`/`MYLIB_FFMPEG_PATH` > PATH；构建后把 `res/bin/ADB`、`res/bin/FFMPEG` 复制到程序目录 `bin/<名称>`，开箱即用。
- **feat(examples/手机管理) · 控制台编码走 message**：`MES::get_console().set_console_utf8()` + `print(MES::_inf, ...)`；中文输出与含中文的路径不再乱码（裸 `std::cout` 中文在 Windows 控制台按 GBK 解释）。中文选项名 `--分辨率` 同时接受 UTF-8 与系统 ANSI 两种 argv 编码。

### 🐞 Fixed

- **fix(手机管理) · 网络连接下屏幕方向探针不可用**：`dumpsys window displays` 在部分 ROM 上非零退出，此前该失败被判为会话故障 → 关会话 + 退避重开 → 探针长期失效。现在设备侧非零退出只记错误并立即走多源回退（`dumpsys window displays` → `wm size` + `dumpsys input(SurfaceOrientation)` → 保留上次已知几何），仅会话级故障（进程退出/ack 超时）才重开；serial 含 `:` 的网络设备 ack 超时 4s→8s。摘要新增 `geometry_fallbacks`/`geometry_command_errors`/`geometry_source`。
- **fix(手机管理) · 路径编码**：`path.string()` 在 Windows 给 ANSI 字节，改为显式 UTF-8 转换（`path_to_utf8`/`path_from_utf8`，UTF-8 严格解码失败回退 ANSI，与库侧 adb 路径解析同口径）。

### 🔥 Removed

- **chore(tests) · 摘除 adb 演示程序**：删除 `tests/communication/adb/`（adb_demo.cpp、adb_stream_viewer.cpp、adb_decode_pipe.hpp、CMakeLists.txt）与 `tests/communication/CMakeLists.txt` 中的 `add_subdirectory(adb)`。

### 📊 验证

- `cmake --build build --config Release --target phone` exit 0；`phone --help` exit 0。
- `phone --list` 命中「程序目录 bin/ADB/adb.exe」分支并正常列设备；`--adb <不存在>` 按显式路径直接报错不回退；`--show <serial>` 与 `--showscreen <serial> --show 1080p` 顺序无关、显示尺寸识别为 `720p/1080p/1000:600`；中文 `--分辨率` 生效。

## [Unreleased] - 2026-11-29（Robot Control 包管理启动器 --list/--run + 3D 视图修正）

> rocore.exe 包管理启动器：`--list` 枚举 exe 旁 package/ 有效包（request.json D2 schema 校验）；`--run <包名>` 按 type 拉起 exe/python 包（python 型自动创建/复用 `package/.venv/python-<版本>` 并按 requirements 幂等装依赖）、链式 packages[] 声明序 DFS 子先父后、环即中止、任一步失败整体中止不进 GUI、全部子进程随 rocore 退出回收（Job Object KILL_ON_JOB_CLOSE）。sim/ext 构建输出改位 `package/<包名>/`，python_sidecar 构建成包。路线 1 串行 T1–T3、T5 每任务实现轮+只读质量轮 + T4 最终质量轮**通过**（Debug+Release 双口径、全证据复跑、C1 归因闭合）；零库改动。方案 `docs/compose/plans/2026-11-29-robot-control-package-launcher.md`。

### ✨ Added

- **feat(examples/Robot Control) · 包管理 CLI**：`main.cpp` 增 `--list`（包名行恰 3 口径）与 `--run <包名>`；`src/package_manager.h` 新增（D2 schema 校验+枚举、包名校验拒路径分隔符与 ..、链式展开声明序 DFS/in_stack 环检测/子先父后、models 缺失仅告警、package_launcher：CREATE_SUSPENDED→AssignProcessToJobObject→ResumeThread、exe/python 双路、venv 复用或 uv 创建（库 venv_create 失败回退 python::uv 单引号形态，venv_check 判定，未改库）、requirements 每次幂等安装失败即中止、reap 幂等回收）。
- **build(examples) · 输出改位**：sim/ext RUNTIME_OUTPUT_DIRECTORY → `bin/<cfg>/Robot Control/package/<包名>/`（config/MSVC/vcpkg DLL 随 TARGET_FILE_DIR 跟随）；POST_BUILD 复制 request.json 与 python_sidecar 五文件 + D10 `models/robot.stl`。
- **feat(examples) · 3D 视图修正**（`src/view/scene_view.h`）：默认机位改高于地面小角度俯视（俯角≈17°，pitch 负值=本场景俯视的坐标系约定注释）、地面网格透明灰 `grid_color={0.55,0.55,0.55,0.40}`、X/Y/Z 三正半轴突出（Z 轴按图层开关门控补画）；`five_zone_ui.h` View Settings 标签同步。

### 📊 验证

- Debug 与 Release 三 target 构建 exit 0，双配置 `--smoke 60` exit 0。
- --list exit 0 包名行恰 3、11 例坏包全排除、package 缺失空输出；--run 链式先 ext 后 sim + 心跳互通；venv 首跑创建/二跑复用（mtime 逐毫秒一致）；失败中止四例+环检测 exit 1、不建窗、无残留；生命周期 0.5s×14 采样子进程全回收；models 缺失恰 1 告警继续。
- 证据 `examples/Robot Control/logs/`（pkglist_t1 + run_t2_00..11 + t5_* 共 19 份）；3D 默认视角截图 `logs/t5_default_view.png` 目视核验俯视。

## [Unreleased] - 2026-11-29（Robot Control 机器人控制系统主程序）

> 仿 ROS 新示例 `examples/Robot Control/`：三 exe——主程序 `rocore.exe`（target `robot_control`，rhi 后端 gl 路径，仿 rviz 五区布局 + 双侧页签 + Displays 属性树 + 中央 3D/地图渲染视图 + 视图取点 + 内嵌终端 + 快捷指令）、`sim_robot_node.exe`（10 话题周期发布演示跨进程组播接入）、`ext_node_demo.exe`（第三方节点接入验收物）。跨进程全走 message::node UDP 组播，JSON 常规载荷 + 模板类型化二进制分片重组（32 B 头、kMaxFragmentBody=1368）。路线 1 串行 T1–T6 每任务实现轮+只读质量轮（含修复/修复审查）全闭环，T7 最终质量轮**通过**；另立 ui_rhi 渲染器缺陷独立任务（路线 2）实现→质量(未过)→修复→修复审查全闭环。方案 `docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md`。

### ✨ Added

- **feat(examples) · Robot Control 主程序**（`examples/Robot Control/`）：五区布局对照参考截图、双侧页签、property-grid 装配 Displays 树、orbit 相机 + 网格/地图伪彩/TF/路径/激光/STL 机器人/costmap 图层、三类取点工具（map 坐标系、平面求交 ≤1e-3 m、状态栏 `Frame: map X/Y/Z/W` 格式）、内嵌终端与快捷指令（[TX]/[RX] §4.10 日志格式双侧真下发）；`config/robot_control.json` 全字段配置；`tools/ext_node_demo.cpp` 独立验收物（只依赖 message+parser）。产物名 `rocore.exe`（用户裁定覆盖 C6 中文 OUTPUT_NAME 先例）。
- **feat(ui) · 反哺**：property-grid 属性表格控件（行内 checkbox/dropdown/spinbox/color/label + 层级树 + 底部按钮组）、地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族、视图交互取点工具状态机、label.h `apply_label_theme()` 白底缺陷入库修复（保持 label 透明）。
- **feat(engine) · 反哺**：orbit 相机控制器、深度→点云反投影（相机内参）、STL 模型加载（`engine/asset/model/`）。
- **feat(runtime) · 反哺**：`periodic_timer` 定时采样抽象（独立线程 + 绝对时刻调度不累积漂移、跳过错拍、stop 幂等 join）。
- **feat(message) · 反哺**：`fragment_codec`（32 B 分片头 / FNV-1a topic 哈希 / 乱序归位 / 500 ms 超时 / 16 MB 缓冲淘汰 / 分类计数）、`udp_mcast_transport` 组播载荷收发、`typed_payload` + `typed_endpoint`（payload_traits<T> 双轨编译期定轨）、transport.h 增量二进制通道（三既有实现零改动）、node_handle `advertise_typed`/`subscribe_typed`/`enable_udp_mcast`。
- **fix(ui/rhi) · 渲染器独立任务**：scissor 记录期生效（攒批 flush 套裁剪根因，移除 property_grid/dropdown 3 处 T4 绕过）、SDF 覆盖率方向 GLSL/HLSL 双份修正、圆角几何重写 5 瓦片 + 4 个 1/4 圆盘、`draw_shadow` 只画外侧环带；按钮对比度 4.4:1→10.8:1、工具栏深色带转面板色（像素定量，证据 `examples/Robot Control/logs/uirhi/` SHA256 清单）。

### 📊 验证

- Debug + Release 双口径三进程实跑：退出码 0、组播 peer、`[RX] … node=ext_node_demo` 外部接入佐证、取点 `err=0.000e+00`（限 1e-3）、[TX]/[RX] 返航点与快捷指令双侧逐条对上。
- §4.4 性能预算：fps 窗口化 Release 57.8/65.8、内存峰值 206–247 MB、单帧 120016 B/88 片（≤128 KB/96）、scan ≈10 Hz、丢弃率联合读 oversize/version/crc/malformed 全 0。
- 手册↔源码 §4.6 全量 13 对头↔手册双向核对 + README 登记行全量命中；聚焦 ctest 29 项 22 过（7 失败全为已知基线/flaky；`--timeout 240 -E comprehensive`，未跑 test_message_comprehensive）。
- ui_rhi 新增回归测试 2/2 真跑（GL 真上下文）；92→96 片口径小批更正后 `sim_robot_node` 实跑新字符串逐字输出、`120016B/88 frags` 与历史日志同值。

## [Unreleased] - 2026-11-29（tests · adb 综合 demo 与路径编码健壮化）

### ✨ Added

- **feat(tests) · adb 综合 demo**（`tests/communication/adb/adb_demo.cpp`，目标 `adb_demo`，输出 `build/tests/<CONFIG>/communication/adb/`）：`--list` 列设备（serial/state/model/transport）、`--help` 命令表与示例、`--showscreen <serial> [codec]` 实时显示；通用 `--adb <path>` / `--duration-sec <n>`；退出码 0/1/2；不进 ctest。
- **feat(tests) · 共享解码管线**（`tests/communication/adb/adb_decode_pipe.hpp`）：从观看程序抽出 CreateProcessW 三管道、ffmpeg 定位与 rawvideo 切帧、控制台 UTF-8 代码页；viewer 改用共享头（-616 行），CLI 与统计语义不变。
- **feat(communication/adb) · 路径编码健壮化**（`detail/path_text.hpp`）：UTF-8 严格解码 → CP_ACP 显式回退 → 空路径，全链 try/catch；`adb_config`/`adb_session` 解析失败归一 `adb_path_invalid`/`invalid_argument`，不再因编码抛 `filesystem_error` 终止（此前在 `setlocale(LC_ALL,"zh_CN.UTF-8")` 下非 ASCII adb 路径直接 0xC0000409 且无输出）。

### 📝 Changed

- **fix(tests) · 显示几何轮询**：后台旋转检测改为一条常驻 adb shell（`detail::adb_transport::open_shell` + `shell_session::run_batch` 的 ack 协议），轮询路径的 adb 进程 spawn 从约 1 次/秒降到 1 次/会话（15 s 实测 12→1 行），断线按 1/2/4/5 s 退避重开，退出时 close + join 不残留。
- **fix(tests) · 采集尺寸与旋转自适应**：demo/viewer 按设备显示几何取同朝向等比尺寸（竖 720x1280 / 横 1280x720），旋转时重启采集 + 重建解码管线 + 窗口按帧比例缩放；PNG 走 `screencap -p` 原生分辨率。修复「16:9 内容被 9:16 信箱化缩小」。
- **fix(communication/adb) · push/pull/install 本地路径编码**：本地侧归一化后转回 UTF-8 再进 argv（ACP 中文路径不再变 U+FFFD），远端路径逐字不变；错误消息中的本地路径统一 UTF-8。

### 📊 验证

- 构建 `mylib_communication_adb` / `test_adb` / `adb_demo` / `adb_stream_viewer` 全 exit 0。
- 离线 `test_adb.exe`：130 tests / 130 PASSED / 7 SKIPPED / exit 0（×2）。
- 竖/横屏 demo 帧 720x1280 / 1280x720，非黑占比 100%，中途旋转 `size_restarts` 递增且统计累计不归零。
- 中文 adb 路径（`%TEMP%\adb中文\adb.exe`）`--adb` / `MYLIB_ADB_PATH` / `--showscreen` 全 exit 0；ACP 中文本地文件 push→pull 字节一致。
- 设备（模拟器 127.0.0.1:16480）：130 ran / 128 PASSED / 2 FAILED（静态画面下 screenrecord 帧数/IDR 期望，环境依赖，与本次改动无关）。
## [Unreleased] - 2026-11-29（communication/adb 推翻重写：screenrecord 推流 / 触控 / UI 树）

> adb 分支整体推翻重写：删除 `include/adb` + `src/adb`（旧命名空间 `adb::`、目标 `mylib_adb`），新建 `include/communication/adb` + `src/communication/adb`，命名空间 `comm::adb`（实现细节 `comm::adb::detail`），CMake 目标 `mylib_communication_adb`（`mylib_add_library`，DEPENDS communication/runtime）。三层：上层门面（adb_client/adb_session/screen_stream/touch_input/ui_inspector）→ 中层协议（envelope/NAL/screenrecord_backend/stream_state/touch_*/ui_xml）→ 下层传输（ProcessPipe argv 化）。路线 1 串行 T1–T8，每任务实现轮 + 独立只读质量轮（含修复轮/修复审查轮）+ T8 全量最终质量轮**通过**；另立项 T6B（communication core 日志降噪，C12 例外）与 T8 修复轮（P2-1/2/3 + 补测）。方案 `docs/compose/plans/2026-11-28-communication-adb-rewrite.md`。

### ✨ Added

- **feat(communication/adb) · 屏幕流**：screenrecord 常驻推流，能力探测 h265→h264→PNG 三级回退；envelope 17B 小端头（version 低 4 位=1、高 4 位 codec/restart/keyframe + seq u32 + ts u64 微秒 + length u32）+ CRC32C 校验 + 8MiB 上限 + 逐字节重同步；`--time-limit 0` 仅 help 明示时使用，否则 170s 主动重启 + 看门狗；重启 seq/ts 单调、首帧 RESTART、参数集重发；专用泵线程 + BufferPool/MemoryToken + 有界环形缓冲，回调经 runtime 线程池（未初始化退回专用线程）。
- **feat(communication/adb) · 触控**：单指 down/move/up，MOVE 合并批量下发；sendevent 探针三关 + 自适应 batch/ack 超时，连续失败自动降级 `input tap/swipe/motionevent`；失败强制抬起（BTN_TOUCH 0 / tracking -1 / SYN）；坐标映射含 rotation。
- **feat(communication/adb) · UI 树**：uiautomator dump → 自包含 XML 解析（实体/自闭合/注释/脏前缀/CRLF/行列错误/节点 10 万与深度 200 上限）→ 节点树；find_by_text/resource_id/class；预清理失败 fail-closed，不会读到上一轮残留文件。
- **feat(communication/adb) · 门面与命令直传**：adb_client（路径绑定 显式 > MYLIB_ADB_PATH > PATH、devices -l、connect/disconnect/auto_connect/verify_device）、adb_session（状态机、shell/exec_out/exec_in argv 化 + 64KiB 上限 + 控制字符拒绝 + 设备侧 POSIX 单引号转义、push/pull/install、raw 双开关 + 审计）；serial 白名单正则；触控继承会话的显式 adb 路径。
- **feat(tests) · 完整测试套件**：`tests/communication/test_adb.cpp` 重写为 debug::test 多套件（离线门禁 + 设备门控，`MYLIB_ADB_TEST_DEVICE` / `MYLIB_ADB_PATH`；真机另需 `MYLIB_ADB_TEST_REAL_DEVICE=1`，且按套件白名单只放行视频推流类，C15）；`tests/communication/adb/` 人工判据观看程序（ffmpeg / cv::imdecode 连续解码 + codec/seq/fps/restarts/drops/bytes 统计，输出 `build/tests/<CONFIG>/communication/adb/`，不进 ctest）。
- **feat(core) · ProcessPipe 读循环日志降噪（T6B）**：数据事件 `[DBG]` 收进默认关闭的 `MYLIB_PIPE_TRACE` 开关 + stdout/stderr 各 ≥1s 时间窗限流（附「省略=N」计数）；200s 屏幕流日志从 501.5 MiB / 5,227,840 行降到 72.2 KiB / 736 行（约 7100×），读/回调/缓冲/错误路径零改动，`<adb>` 状态行不减少。

### 🔥 Removed

- **refactor(adb) · 删除旧分支**：`include/adb/`（3 文件）与 `src/adb/`（4 文件）整体删除，不保留转发头与 `adb::` 兼容别名；移除 `MYLIB_ADB_WITH_OPENCV` 宏、OpenCV 依赖与 `ScreenCap` 的 cv::Mat 路径（库本体不解码，OpenCV 只留在测试观看程序）。根 README 模块表/依赖表/目录树同步。

### 📊 验证

- 构建 `mylib_communication_adb` / `test_adb` / `adb_stream_viewer` 三条 Release 目标 exit 0。
- 离线 `test_adb.exe`：127 tests / PASSED 127 / SKIPPED 7 / exit 0（多次稳定）。
- 模拟器（127.0.0.1:16480，Android 15/SDK35）：127/127 PASSED，`device_touch_smoke` 连绿，启动打印 `serial=… mode=SIMULATOR`。
- 真机（078BD08041A00540，Xiaomi 15）：C15 视频推流验证——h264 60s 3,277 帧 / 53.25fps / 0 重启；auto 200s 11,857 帧 / 58.85fps / restarts=0 / drops=0；`mode=REAL` 下触控/UI/门面套件全部 SKIP，无非视频用例执行。设备 h265 不支持（`Unknown format 'h265'`），自动回退 h264，如实记录。
- 观看程序长跑：模拟器 200s 4,145 帧 / 4,079 解码 / 0 重启；T6B 后 200s 4,589 帧 / 22.71fps / 0 重启 / drops=0；真机静态屏首跑 decoded=0（屏幕无内容更新）记为待复核，活动画面 200s 正常解码 11,832 帧。
## [Unreleased] - 2026-11-26（网关主程序：单 exe 网关示例）

> 新示例 `examples/网关/`：单 exe 网关（12 TU，target `gateway`）——双角色启动编排、静态网页托管、sk-35 token 全量治理鉴权、双目录 manifest 插件扫描与 `GET /api/plugins` 分层、接管网址前缀反向代理。路线 1 串行 T1–T6，每任务实现轮+只读质量轮（含修复轮/修复审查轮）全闭环；最终质量轮**通过**（上一轮「通过（有条件）」的 6 项全部闭环）。方案 `docs/compose/plans/2026-11-24-2026-11-24-网关主程序-网页托管-token鉴权与插件注册.md`。

### ✨ Added

- **feat(examples) · 网关主程序**（`examples/网关/网关主程序/`，12 TU）：探活启动器（/health 应答→「网关服务正确」优雅退出；无应答→拉起自身 `--server` 常驻，C3 三连发仅 1 监听、CTRL_BREAK 退出码 0）；静态托管（`path_text.hpp` 唯一路径编码入口 + sanitize 单一真源、穿越 6 变体恒 403、C7 缺 index 降级）；token 鉴权（PBKDF2-HMAC-SHA256 120000 迭代、JSON 台账原子写、随机会话 cookie + Bearer 双轨、限流 429 + Retry-After、审计 JSONL token 掩码、首启 admin bootstrap、台账损坏 503 降级不覆盖）；插件系统（双目录 manifest 扫描、重名以 插件/ 为准、`GET /api/plugins` anon 401 / user 简版 6 字段 / admin 全量 10 字段、接管前缀反代剥离 Authorization/Cookie/Proxy-Authorization 三凭证头、>4096B chunked →502 `plugin_chunked_incomplete` 显式失败）；网页体系（index 壳 + 6 views + partials，`js/views.js` 的 `window.GatewayViews` 钩子解决 innerHTML 注入内联 script 不执行）
- **feat(id) · sk-32 安全随机 token**（`include/id/uid.hpp` + `src/id/uid.cpp` + `include/id/README.md`）：`uid::generate_sk_token` / `is_valid_sk_token` / `sk_token_equal`（CSPRNG、0x21-0x7E 全区间均匀、常量时间比较；总长 35 = `sk-` + 32 随机体，用户 2026-11-25 裁定）
- **feat(build) · examples 构建接入**：`examples/CMakeLists.txt` +`add_subdirectory(网关)`；网关 CMakeLists 成对调用 `mylib_set_platform_definitions` + `mylib_set_platform_compile_options`（/W3 + `_CRT_SECURE_NO_WARNINGS`，examples 首例）

### 📝 Changed

- **docs(network) · 开发手册 4 页按实际代码修正**：07_api_http_client 补 §[S10]「响应体读取限制（chunked 不支持）」；08_api_http_server §[S10] 补 `method::get` 通配任意方法 + `route_match_type::prefix` 裸前缀不带段边界两条关键语义；09_api_http_core 重写 http_parser 为无状态静态类（7 个 static 方法）+ request/response 字段名（method_/url_/reason_phrase/body_binary）+ [S6] 示例改静态调用；12_error_handling 重写 http_exception 真签名 `(message, error_code=0)`（删虚构的 status_code()/response_body() 访问器）+ 补 7 个异常子类（error_code 1-7）

### 📊 验证

- /W3 全量构建 12 TU **0 错**、网关源码 **0 警告**（仅 2 条库头 `argparse.hpp:471/:54` C4101 遗留，需库侧修；`server.cpp` 的 C4996 已改 `_sopen_s` 真替代消除）
- 功能回归 **31/31 PASS**（T4 鉴权 13 + T5 反代/状态码回写 15 + T3 静态/穿越 5，穿越用原始 TCP socket 逐字请求复测）；最终质量轮 T1/T2/T3/T4/T5 全量实测证据见检查点（T1 token 24/24 断言、T2 双角色+信号、T4 38 项、T5 25 项、网页 56/56）
- 真实浏览器验收 **27/27 PASS**（Edge headless + CDP 零依赖测试台；含 HttpOnly cookie 不可见、user 访问管理台 403、控制台 0 JS 错误、0 个 U+FFFD）
- 手册示例试编译运行全过（cl /W3 /MD /DMYLIB_STATIC：7 子类 error_code 断言 + parser 字段 static_assert）
- `README.md`（examples/网关）629 行 12 节 + **59 条挂账台账**（§10，13 待裁定 / 18 已处置 / 18 已修 / 10 未覆盖）

### 📌 挂账 / 注意

- 59 条挂账见 `examples/网关/README.md` §10。重点待裁定：#2 开发手册无 id/uid 专页；#7 启动器退出窗口库自身 `|INF|` 行；#12 `admin_endpoints` 列了未实现的 `/admin/audit`（实测 404）；⑦ `uid.hpp:75` 回退措辞与 `uid.cpp:275` static_assert 冲突（README 已改口径、.hpp 未动）
- 库反哺线索（建议单独上报修库）：`http_client` 不支持 chunked（只按 Content-Length 读、只读首个 4096 缓冲，>4KB chunked 插件响应当前 502 显式失败规避）；`http_parser.hpp:5` 文件头「支持 chunked」过度声称（仅流式重载 de-chunk）；argparse.hpp 两条 C4101
- 未覆盖：Linux/POSIX 构建与信号路径、并发压测、跨浏览器（仅 Edge/Chromium）、0xC0000409 根因未查实（移除 locale::global 后中文 exe 目录 5/5 不崩但未定位）、HEAD 请求不剥离响应体（库行为）
- 构建注意：构建前须杀净网关进程（否则 LNK1104）；exe 外拷需带 vcpkg applocal 部署的 libcrypto/libssl DLL；勿加 `$<TARGET_RUNTIME_DLLS>`（展开为空会构建失败）

## [Unreleased] - 2026-11-21（DX12 二期推理 GPU + DEMO-UI 终端入口，可交付）

> T10 二期把 V3 推理接到 DX12 真实 GPU 并补齐对拍/bench/显存口径：T10.2 rhi 通用增强（设备能力查询面 + `buffer_handle` 去 AI 依赖 + C9 逐候选回退）、T10.3 V3 GPU 执行器（单帧；编译期后端字段不入 `plan_hash`）、T10.4 13 键 × {GPU, 回退} 逐算子对拍 + 两干净窗 bench + 显存三路、D1-v3 demo 回归「真 demo」（配置面 9 项、V3 接真实相机 + 3 帧在途、原 demo 测试职能迁至 `tests/`）。最终质量轮与修复审查轮独立复核后签字 **可交付**；遗留项全部按方案 §10 挂账，未新增门、未改阈值。

### ✨ Added

- **feat(rhi) · T10.2 设备能力查询面**（`include/rhi/device.h` + `src/rhi_*`）：`device_info` 追加 `backend` / `feature_level(_name)` / `fp16_device_support` / `fp16_shader_compiler_available` / `fp16_native_available` / `compute_queue_count` 等结构化字段（位置与语义向后兼容），新增 `supports_capability(key)` 可扩展能力键；`buffer_pool` 与调用方改按 `rhi::buffer_handle` 收发、头文件不再 include AI `gpu_backend.h`（AI 侧在 `compute_context_vram.cpp` / `gpu_backend.cpp` 做句柄适配）
- **fix(rhi) · C9 逐候选回退语义**（`include/rhi/context.h`）：删除开发期「vk 已注册但失败不回退、原样抛错」特判，候选循环统一 `create`/`initialize` try/catch、失败记 reason 后 `continue`；AI 路径仍显式排除 vk，图形工厂 auto 顺序保持 vk 位
- **feat(v3) · T10.3 单帧 GPU 执行器**（`v3/compile/gpu_device_plan.*` + `v3/run/gpu_executor.*` + `exec_plan.h`/`registry.h` 后端字段）：按编译期后端字段产出 `gpu_nodes`/`cpu_nodes`/`multi_nodes` 计划，DX12 不可用时整计划回退 CPU（`gpu_plan_fallback=1`）；后端字段**不进 `canonical_json`/`plan_hash`**；逐节点回退给确定性原因
- **test(v3) · T10.4 13 键 GPU 对拍 + 回退 + fp16 双轨**（`tests/ai/neural_network/v3/test_gpu_parity_*.cpp`、`test_gpu_dense_backward_dx12.cpp`、共享真源 `t10_parity_keys.h`）：13 键 × {fp32, fp16-A, fp16-B} 逐行报告（双参考列）+ 每键 12 行回退档 + fp16 钉轨/分类计数 + dense 反向 64 轮长期回归；`test_v3_acceptance` 承接原 demo 测试职能（`EXCLUDE_FROM_ALL`，probe 风格手工跑）
- **feat(demo) · D1-v3 真 demo**（`examples/yolov8_demo/run_yolov8.cpp`）：V3 接真实相机、流水线级 3 帧在途（队列 3、丢最旧）、GPU 臂执行 inflight=1（启动日志固定打印该事实）；配置面 9 项；`--frames/--conf` 改严格数值解析（非法 ⇒ EXIT=2），测试开关迁至 tests 目标并明确报错指向
- **docs · 方案/手册**：新增方案 `docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md`；v3 手册 `demo.md`/`postprocess.md`/`acceptance.md`/`parity.md`/`gpu_backend.md` + rhi `device.md` 等同步（锚点回核 PASS）

### 📊 验证

- `ctest -C Release -R "^test_gpu_"` = **35 条 / 33 Passed / 2 Failed**（两例均 GL 侧、2026-11-21 全量 ctest 首现、根因未定性，按方案 §1.2 豁免；DX12 臂全绿）
- 13 键对拍 **4/4 Passed**、13.45 s（首跑）/ 13.71 s（修复后复跑）；`probe_key_set=13 tested=12 skipped=0 na=1 union=13`、双向集合断言 `missing=0 extra=0 => SAME`；表行 `PASS=43 FAIL=0 SKIP=1 N/A=1`、回退 12 行全 `memcmp=0`
- 数值：fp32 worst `max_abs=8.345e-7`（dense@(4,256)）、良态 `max_ulp=92`；fp16-A worst 2.096e-3、fp16-B worst 2.135e-3（≤5e-3）；`fp16_native_keys={conv2d,dense}`、`fp16_unsupported_keys={conv_bn_silu}`；dense 反向 64 轮 `|last-first|=0`、`∇x bit_same_as_first=64/64`
- plan_hash 台账：demo `budget=32` ⇒ `994217e5d4df800d`（T9 融合缺省开后重录；本 T10 交付时为 `3438dcde6ccf0240`）；`test_v3_acceptance --threads 4` ⇒ `f8efbc7059e7284a`（T9 起；本 T10 交付时为 `041c8bda42cf7007`）（ALL PASSED）；合成图基线 `dc1972e3b1876bbb` 4/4（**未变**）
- 两干净窗 W2/W3（电源 100% Turbo、`build_procs=none`、300 s 冷却）：V1/V2 GPU 相对 CPU 已落盘（V1 real 1.52–1.82×、V1 latency `e2e_p50` 0.519–0.625×、V2 real 0.54–0.70×）；V3 臂恒 CPU（bench 未接 `GpuExecSession`）
- 显存三路：`before 16.46 MB → frame1 49.34 MB(+32.88) → frame2 77.40 MB(+28.06) → release 77.40 MB 不回落`；池 `bytes=46.14 MB`；几何单帧 ≈7.8 MB ⇒ **4.2× / 3.9×**；`plan.memory.peak_bytes=0` 不可作口径
- 锚点回核：方案 298/298、`gpu_backend.md` 83/83、`parity.md` 46/46、`demo.md` 56/56、`acceptance.md` 19/19、`postprocess.md` 172/172 `MISMATCH=0`

### 📌 挂账 / 注意

- 挂账 9/10/11：GL 两例失败根因定性（`test_gpu_batch_norm_fp16` 的 `bn_inference_on_vs_cpu_gl`、`test_gpu_cpu_benchmark` 的 GL 训练臂，按 §1.2 豁免）；bench 补 V3 GPU 臂（`run_v3_round` 接 `GpuExecSession`）；`[BENCH-ENV]` 补电源方案与真实 NVIDIA UMD 版本（现 `driver` 回退到 DXGI 首适配器）
- 无 DX12 机器 skip(77) 分支已实现、**未真机验证**；GLSL→HLSL 翻译器缺陷（`dx12_shader.h` 的 `[numthreads]` 就地替换）**完全挂起、近期不碰**，`test_rhi_dx12` 2 例与 `attention` 4 处维持既有豁免/缺口
- T10.3 只交付单帧 GPU 执行器 ⇒ demo GPU 臂执行级 inflight=1（每帧 GPU 槽/算子实例克隆超出 T10 范围）；GL 能力三条缺口补齐前不进 T10 交付面
- 两干净窗协议细目（时长/重复次数/进程黑名单）仍未定稿；`postprocess.md` 的 `ProcessorDesc` 锚点精度项与方案 D1-v3 质量门的历史句为可选清理项（非阻断）

## [Unreleased] - 2026-11-07（推理并行长程任务 T5 收尾批 + T7 批，提交 `3029a6d4` + `11dc0205`）

> 补录：本批已提交但当时仅记于 README「当前要点」，现迁入唯一详载源。基于 `00c88734` 两笔提交——`3029a6d4`（T5 收尾批 11 路径）+ `11dc0205`（T7 批 9 路径）。

- **接续基线**：基于 `00c88734` 的两笔提交——`3029a6d4`（T5 收尾批，11 路径）+ `11dc0205`（T7 批，9 路径）。
- **T5 收尾批（`3029a6d4`，11 路径）**：① C3 断言按 R15③/R17④ 收口结果级（recognizer 只留 NaN 门、bench parity 改 boxes_equal 结果级，tp/lat/R10/R11 阈值全未动）；② 归因发现 bench `--device rhi` **从未接线**（历史「DX12 读数」实为 CPU @640，2307ms≈CPU 2637ms；用户观察 0.2s/框=DX12 真值、24fps=相机刷新）→ 接线落地（两臂 set_device(RHI)+逐臂 device 自证+设备不一致即测量无效门）；③ v2_interop=0 归因=official 图近链式无 fan-out 的计数口径，非故障；④ compute_shader.h 退出期 0xC0000005 修复（根因 MSVC 主线程 thread_local 析构早于 atexit → ~compute_context→shutdown→local_binding_table().erase 访死表；析构路径 shutdown(false) 不取本线程 TLS、表存储原样零泄漏、不自制线程池不碰 runtime；7 场景 exit 0、RHI VERDICT 正常产出）；⑤ 手册 D1–D12 清扫（行号 26+3 处、buffer_pool epoch 章、dx12_context T5 三处、C3 口径句；strict 引用 102→137 全过 0 残留）——全部经修复审查轮闭环。
- **T7 批（`11dc0205`，9 路径）**：① run_yolov8 菜单第 9 项可选 InferRev V1/V2（缺省 V1、rev 只经引擎初始化参数、C2 零键零宏）、DemoAsyncLayer 适配（V2 走 AsyncParallelEngine、无运动补偿 WARN、V2×GL 显式拒绝）、滚动性能统计（rev 标签+平均/最新帧耗时+等效 FPS）；V1 路径逐字不变（diff 恰 2 处机械替换）；② 用户实跑：V2 ≈447–504ms/5–9FPS、V1 ≈299ms/5.5FPS，观感「3 帧流畅→大卡顿」；③ 载体错峰派发修复（根因：AsyncParallelEngine 3 执行槽 0 排队缓冲令牌环，相机节拍下相位聚簇、3 连发+296–401ms 空窗、73% 丢弃；修复=派发间隔下限滚动 EMA(service)/max_inflight + bootstrap 450ms 先验 + 条件变量事件驱动；探针 max gap 433→189–289ms、间隔≈150ms、C4 全不变量保持、test_async_parallel 9/9 含新 T9 时间线用例）；④ 吞吐稳态 −2~4%（≤0.25fps）用户裁定**有条件接受**不回滚、bootstrap 先验保留；2 minor（async_parallel_engine.md:18 TOC 锚、§8 措辞）留档不修。
- **挂起/遗留台账（照登）**：性能模块（bench 2.5× 正式复测）挂起由 T7 承接（方案 R18/R19）；C1 遥测=结构性证明；640 采样不跑；ctest 维持对应集；−5.1% 挂起；红名单（基线 4 复现+test_onnx_standard_export 绿+新红 test_rhi_dx12 HLSL X3000/test_gpu_cpu_benchmark NDJSON 留档不修、**test_ultralytics_recognizer raw_diff 因 C3 收口转绿**、3 个编译失败旧目标只报告不修）；C3 遗留两项（confidence 单列探针、gemm 余数 FMA 化）留专项；F1/F2/F3（T7 质量轮备注）留档；真实负载 V2 时间线取证未做（用户实跑验证由用户执行）。
- **最终验证门（2026-11-07 收尾轮，错峰派发 `11dc0205` 后补跑）**：两组定向 ctest 全绿——RHI/GPU 6 目标（test_v2_dx12_parallel / test_gpu_detect_head / test_gpu_batch_recording / test_rhi_deferred_submit_dx12 / test_rhi_deferred_submit_gl / test_dx12_buffer_pool）**6/6 Passed**；推理 9 目标（test_ultralytics_recognizer / test_parallel_inference / test_async_inference / test_async_parallel / test_intra_op_parallel / test_intraop_scheduler / test_inference / bench_inference_v1v2_smoke / bench_inference_v1v2_real_smoke）**9/9 Passed**，合计 15/15、0 失败。

## [Unreleased] - 2026-11-07（线程池 SMT 并行效率与尾部衰减静态归因，静态定稿）

> 补录：纯静态归因、零代码改动、不构建不跑 ctest；方案 `docs/compose/plans/2026-11-06-线程池-SMT-并行效率与尾部衰减静态归因.md`。

- **交付**：`docs/compose/plans/2026-11-06-线程池-SMT-并行效率与尾部衰减静态归因.md` —— T1–T5 每任务实现轮+质量轮、最终质量轮全过；§2.1 实采基线 + 附录 A–E；三量分列（SMT 效率 / p95-p99 尾部 / 臂间 −5.1%），**纯静态归因、零代码改动、不构建不跑 ctest**。
- **2026-11-07 bench 实采**（AMD Ryzen 9 9955HX 16C32T，空机窗口，`bench_thread_pool.exe` 未重建，HEAD `d3315a63`）：32T 扩展比 **18.22** = **113.8% 物理核 / 56.9% 每线程**（δ≈0.76）、平均并发度 **30.05/32**、前 16 任务落 16 个互异物理核 + 17–32 为 SMT 兄弟；5 轮满载无停摆、仅最后 ~1–2 ms 衰减；off 臂并行墙钟不劣于 on（配对 +0.51% 噪声内）——32T 损失来自兄弟统一降速（核当量≈1.14），非慢块拖尾/主 LP 空转；−5.1% 归窗口/布局待复采。

## [Unreleased] - 2026-11-04（runtime 线程池全大核计算位图 + 物理核优先定向投递）

> runtime 线程池从「全 LP 均分 + 共享队列」升级为「全大核计算位图 + 物理核优先定向投递 + 亲和性绑定」，并补 runtime/device 硬件能力查询：新增 `runtime::device::cpu_topology`（LP→物理核、处理器组、NUMA、`EfficiencyClass`、异构判定、`logical_thread_count()` 单源头）；线程池公开只读 `compute_bitmap`（`lp_class` + `lp_order`，16C32T = 0,2,…,30,1,3,…,31）、`init` 末尾 `enable_affinity=true`、主核心上限夹紧 + 核心线程单 LP 绑定 + 单线程失败重试 3 次后整机回退；任务投递改三态单原子槽分层定向（`core_load==0 → ==1 → 溢出/扩容`），旧共享队列路径完整保留为退化；每任务日志默认关闭。本机 16C32T 同二进制 ABBA 10 对配对**无劣化项**，前 16 任务落 16 个不同物理核（off 为 6）。提交 `98a5c65`（19 files，+7731/−154，本地未 push）。

### ✨ Added

- **feat(runtime-device) · `cpu_topology` 硬件能力查询**（新增 `include/runtime/device/cpu_topology.hpp` + `src/runtime/device/cpu_topology.cpp`）：LP→物理核映射、处理器组、NUMA 节点、`EfficiencyClass`、异构判定；`logical_thread_count()` 收敛为单源头（Windows `GetLogicalProcessorInformationEx`）；顺修 Linux `physical_cores` 恒 1 的解析 bug，`cpu_info` 接入
- **feat(runtime) · 计算位图 + 物理核优先序 + 亲和性绑定**（`thread_pool.hpp` / `thread_pool.cpp`）：公开只读 `compute_bitmap`（`lp_class` 异构字段 + `lp_order` 物理核优先序，16C32T 实测 0,2,…,30,1,3,…,31）；`init` 末尾默认 `enable_affinity=true`，主核心上限按计算位图夹紧、`max` 按夹紧后 core 推导；核心线程经 `SetThreadGroupAffinity` 单 LP 绑定
- **feat(runtime) · 两处退化路径**：① 单线程绑定失败重试 3 次后触发**整机回退**（位图清零 + 已绑定线程复位全核），不因亲和性拒服务；② 亲和性不可用/被禁时任务投递退回**旧共享队列路径**，旧路径完整保留（原子计数与唤醒语义逐位不变）
- **feat(runtime) · 三态单原子任务槽分层定向投递**：按 `core_load==0 → ==1 → 溢出/扩容` 三态分层，空闲物理核优先接收，忙核与超出计算位图的提交走扩容/溢出
- **feat(runtime) · 每任务日志默认关闭**：原逐任务日志改由 `MYLIB_THREAD_POOL_LOG` 门控，默认零日志开销
- **bench(runtime) · `bench_thread_pool`**（`tests/runtime/bench_thread_pool.cpp`）：四场景（仅提交吞吐 / 提交延迟 / 并行墙钟 / 物理核落点）+ 停摆探针 + 同二进制 **ABBA 配对**（同进程 on/off 交替，消除跨 exe 漂移）
- **test(runtime) · 4 项测试**：新增 `test_cpu_topology` / `test_thread_pool_affinity` / `test_thread_pool_dispatch`，并修复 `test_runtime_integration`
- **docs · 手册同步**：`docs/开发手册/runtime/03_api_thread_pool.md` 重写、`05_api_device.md` 补拓扑、`01_architecture_and_design.md` 架构接线、`runtime/README.md` 升 v1.2.0、`thread/03_api_thread_pool.md` 加迁移横幅

### 📊 验证

- 10 个相关目标构建 **exit 0**；ctest **9/9 passed** = `test_thread` / `test_thread_pool` / `test_thread_pool_lightweight` / `test_thread_pool_affinity` / `test_thread_pool_dispatch` / `test_cpu_topology` / `test_device` / `test_runtime` / `test_runtime_integration`
- 本机 AMD Ryzen 9 9955HX（16C32T）：`lp_order` = 0,2,…,30,1,3,…,31；提交序前 16 任务落 **16 个不同物理核**、17–32 为 SMT 兄弟；32 任务闭环 **tier1=16 / tier2=16 / overflow=0**；忙池 1e6 提交 **84.8–91.3 ns/任务**
- 同二进制 ABBA 10 对配对差：①仅提交吞吐 **+5.57%**、①端到端 **+3.33%**、②提交延迟 **−5.27%**（on 更优）、③并行墙钟 **+2.53%**（门限 4.70%，剔除异态对后 +2.67%/门限 2.94%）、④前 16 任务不同物理核 **16 vs 6** —— **无劣化项**
- 真并发关闭：6 线程持续提交 + 关池 **20/20 绿**

### 📌 挂账 / 注意

- **最终质量轮经用户裁定跳过**，以相关目标构建 + ctest 替代；同日**未做全量构建**（仅相关目标）
- T0 基线冻结遗留：LAN-1（~30ms 慢轮）未闭合；LAN-2/3/4/6/7/8 口径与探针分辨力待办
- 验证面：**非 Windows / >64 LP / 异构机均未验证**（本机为单组 16C32T 同构 AMD）
- 已知边界：`temp_workers_` 只增不减；`dispatch_stats()` 为诊断 API 非稳定契约；`MYLIB_POOL_FORCE_TOPOLOGY` / `MYLIB_POOL_FORCE_BIND_FAIL` 为仅测试钩子

## [Unreleased] - 2026-11-02~05（推理 V1/V2 并行线 T4a–T4d：V2 并行引擎 + 算子内并行决策器 + V1 缺省接入）

> 补录：已提交 `138923de`→`8b90b68e` 共 6 条；CPU @160 V2/V1 吞吐 2.883×。README 原「当前要点」为唯一副本，现迁入本文件。

- **T4a V1 定锚 + V2 并行引擎（`138923de`）**：V1 按行为锚定定为语义基线，三处强制同步锚点不动（逐算子 submit_and_wait、逐次 get_as_cpu 读回、调用线程内解码）；新增 `IInferenceEngine` 抽象 + `InferRev` 工厂（rev 只经引擎初始化参数传入、缺省 V1，不入 NetworkConfig/配置文件/CMake 宏）+ **V2 `ParallelInferenceEngine`**（单引擎单算子集单权重，帧间流水线推进，每算子使用守卫 + 输出句柄交接，帧内 inter-op + 每帧一次批提交）+ **`AsyncParallelEngine` 异步在途层**（缺省 3 帧在途、可配、保序交付、满队列丢最旧并计 dropped；V2 声明并发预测走专用帧线程，V1 压回池任务单发）+ 基准 `bench_inference_v1v2`（同进程两臂、打印适配器与 DX 调试层状态）。
- **T4b 算子内多线程内核（`911b6717`）**：`core/intraop_parallel` 块执行器 + conv2d/pooling/concat 三算子分块并行内核（并发安全靠每算子使用守卫），起步用静态阈值（conv2d 256 列 / pooling 2048 元素 / concat 16384 元素）。
- **T4c 并行宽度决策器（`eb0b85f8`）**：新增 `core/intraop_scheduler`（decide/run/note 三件套）统一取代三处静态阈值——四滑窗负载、每块最少工作量（grain）、单线程探针 + 实测加速比闸门（kMinSpeedup=1.25）、冷启动保护、关闭态每 256 次再探索；V2 引擎注入帧上下文（在途帧 + 就绪节点）；拒绝分支连 gemm_mt 一起关。
- **T4d V1 缺省接入 + 池内闸门修正（`6d17b484` + `8b90b68e`）**：V1 生产 predict 路径缺省吃算子内并行（入口设线程局部 hint=hardware_concurrency、宽度由决策器裁剪，`inference_engine.cpp` 仅 2 hunk 6+/6−、总行数 610 不变、三锚点逐行不动），同步/异步两路径实测吃到（新增 T8/T9/T6 用例）；修复批把池内第一道闸回原单线程路径（`nominal_width_context` 不得绕过负载/grain/加速比闸门，池内并行执行不可用即回原串行路径），2 个测试断言跟随意图改写、6 篇手册同步。范围边界：predict_batch / predict_batch_with_config / detect 不在 hint 作用域内，仍为旧行为。
- **一致性口径（C3 结果级收口）**：V1/V2 判「框集合一致 + box/conf ≤1e-5」（实测 box 最大差 ≤1.788e-07、@320 逐位对拍 memcmp 0.000）；真实图原始张量差 1.6~5.5e-5 定性为两臂块划分不一致时 gemm N 余数标量路径（两次舍入）与微核 FMA 链（一次收缩）的固有 ULP 差（两臂等宽恒 0.000e+00、`MYLIB_GEMM_MT=0` 读数不变）；用户裁定不改 gemm，缺陷已登记 CONTEXT 已知问题。
- **关键实测**（AMD Ryzen 9 9955HX 16C32T，CPU 档，真实 yolov8n，2026-11-02）：@160 在途 3 real 档 V1 5.97 fps → V2 17.23 fps = **2.883×**（≥2.5 目标，逐轮 2.882/2.881/2.885；官方直出 2.878×、@640 2.486×）；单帧 @160 在途 1：V1 167.08 ms → V2 174.13 ms（V2 慢 4.2%，`--intraop 1` 复测 1.001，差额全部来自算子内并行的池提交开销）；CPU 绝对性能属既定（@640 约 2637 ms/帧）。
- **测试与手册**：新增 `test_parallel_inference` 9 + `test_async_parallel` 8 + `test_intra_op_parallel` 5 + `test_intraop_scheduler` 9 + `test_async_inference` 15（原 14 + T4d 1），V1 既有 `test_inference` 17 断言不放宽；手册同步 `docs/开发手册/ai/neural_network/`（inference 四篇、core 三篇、operators 三篇、runtime 两篇）。
- **挂账**：2.5× 与单帧延迟的正式验收留最终质量轮（DX12 主战场，须同调试层状态两臂）；@160 real 档 V1 修后背靠背 A/B 吞吐 0.949（−5.1%）挂起（p50 +1.27% 带内、latency 档与 @320 四项全带内），用户裁定不再复采、留最终质量轮或专项处置；T5（DX12 调试层探测 + 同状态两臂断言）未实施，T6（GL 显存口径/池加锁/V2 显式退化）挂起；全量最终质量轮未做。

## [Unreleased] - 2026-11-01~02（ONNX 协议线 T1–T3 + T0 收尾：自描述 / 双形态导出 / ultralytics 标准图直读）

> 补录：`70174d23`→`aa37e587` 共 12 条合入。README 原「当前要点」为唯一副本，现迁入本文件。

- **T1 自描述补全与库内重建（`70174d23` + `d432617d` + `80da40bf`）**：新增 `versioning/onnx/onnx_selfdesc`（属性映射表覆盖 builtin_registry 全部可导出算子、属性采集以活算子为准、图输入输出维度逐节点传播）+ `onnx_network_config::load_network_config_from_onnx()`（demo 内联重建逻辑下沉为库内公共入口，单 onnx 不再依赖外部 `_config.json`）；`save_onnx` 逐节点写 attribute、graph.input/output 带 dims 与 elem_type、metadata 补 `mylib_graph_form`/`mylib_attr_schema` 等键；顺修 parser FLOAT 属性 wire type（旧实现按 1 判定会静默丢弃标准 FLOAT 属性）并把 attribute_type 枚举对齐官方 onnx.proto 数值；新增 `test_onnx_format` 7 用例 + `test_checkpoint` 2 用例。
- **T2 标准算子图双形态导出（`5fd9bc26` + `681dfd3a`）**：新增 `versioning/onnx/graph_ir`（标准算子图 IR + 内部⇄标准算子映射表 + BN 恒等化/权重重排/DFL 锚点共享件）与 `standard_exporter`（c2f/sppf/detect_head/conv_bn_silu 展开标准子图），`checkpoint_io::save_onnx` 双形态出口：融合图逐字节不变、标准图另落 `<base>_standard.onnx`（metadata `mylib_standard_form` 交叉引用）；detect_head 按官方语义展开后与仓内真实 yolov8n.onnx 节点直方图逐项相等，参数量 3,173,088 = 源 3,151,904 + 恒等 BN 21,184；`test_onnx_standard_export` 6 用例。
- **T3 ultralytics 识别器（`814eb313`）**：新增 `versioning/onnx/ultralytics_recognizer`，按映射表反向识别 c2f/sppf/detect_head/conv_bn_silu/concat/upsample，标准图直读进内部融合 DAG（BN 恒等化、DFL 表达识别后丢弃、bottom-up 跳连由图边还原、卷积 OIHW→[O,I*K*K]）；公共入口 `load_ultralytics_onnx` / `apply_recognized_weights` / `save_recognized_onnx`，失败给 9 态 `recognizer_status` + 未识别节点清单，不静默降级；`test_ultralytics_recognizer` 5 用例（真实 yolov8n.onnx 直读→建网→predict 出框，与离线脚本产物两臂 raw/逐框 ≤1e-5）。
- **T0 收尾与资产口径（`8ed44e81` / `aa37e587` / `fddef520`→`5cf9bedb`）**：yolov8 demo 官方 onnx 直读回退入库并修临时文件三隐患；测试资产缺失统一 CTest `SKIP_RETURN_CODE` 绿灯 + `MYLIB_REQUIRE_ASSETS` 严格模式；真实模型资产口径对齐（yolov8n-office-old 配对产物为回归对照档、office 官方直出为主档）。
- **手册**：新增 `versioning/onnx/{onnx_selfdesc,onnx_network_config,onnx_recognizer}.md`，`versioning/checkpoint_io.md`/`onnx_export.md`/`ultralytics_model_loading.md`（§10 库内直读）同步，ai README 索引重盘。

## [Unreleased] - 2026-10-31（智能体预设框架 AI/agent T1–T9 收口）

> 新子模块 `AI/agent`（静态库 `mylib_ai_agent`）：自流转长跑智能体预设框架——预设装载 → 确定性上下文装配 → 主 LLM 调用（指数退避）→ 标记协议为主 / JSON 封底的双协议输出解析 → 内嵌/脚本工具执行 → 原始事实与记忆摘要**双通道回灌** → 无条件轮转，唯一退出 = 宿主 `stop()`（轮次边界）或模型侧硬错故障停；配套 `AI::tool` 的 `EmbeddedTool` C++ 内嵌工具通道（五个内置工具）、感知纯抽象 + 单文件 CV 隔离、`examples/智能体陪伴/` 控制台 demo、32 用例测试集与全套开发手册。T1–T8 每任务「实现轮 + 只读质量轮」全 PASS，T9 实现轮 PASS；**两级质量轮（T9 + 最终）经用户裁定（2026-10-31）免做**，以文档更新直接收尾。

### ✨ Added

- **feat(ai-agent) · 自流转长跑智能体预设框架**（新增 `include/AI/agent/` 六头 + `src/AI/agent/` 七源，静态库 `mylib_ai_agent`，命名空间 `AI::agent`）：预设装载（exe 目录 `config/character setting.md` + `rule.md` + `example.md`，缺失兜底）→ 上下文装配（渲染逐字节确定性、工具文本按名排序）→ 主 LLM 调用（失败指数退避）→ 双协议输出解析（标记协议为主、JSON 封底、皆败按空输出续转）→ 内嵌/脚本工具执行（内嵌优先、`_war` 提示）→ [工具结果]/[外援回复] 原始事实与 [记忆] 摘要双通道回灌 → 无条件轮转；唯一退出 = 宿主 `stop()`（轮次边界生效）或模型侧硬错故障停（LLM 退避耗尽 / 空摘要重试 3 次耗尽）；单工作线程 + 无界输入队列；主/外援双 `llm_client` 实例（外援可空，未配置一次性 `_war`）；工具块一次流转上限 2、超限强制收束；sleep 内嵌工具自控速（上限钳制）
- **feat(ai-tool) · 内嵌工具扩展通道**（`include/AI/tool/embedded_tool.hpp` + `tool_executor.{hpp,cpp}` 扩展）：`EmbeddedTool` C++ 内嵌工具与脚本工具并列、同返回形状；`ToolExecutor` 只读清单访问器 + 接受已初始化列表的构造重载（框架构造期 `init_tool_list` 恰一次、全程不重扫）；**脚本工具路径零行为变更**；五个内嵌工具 `user_profile` / `task_list` / `focus_window` / `screen_capture` / `sleep`；感知走 `screen_grabber` / `foreground_prober` 纯抽象，默认适配器单文件 `perception_cv.cpp` 隔离 CV 依赖（focus 默认空 + 一次性 `_war`），screen_capture 图像经 image part 传输、base64 不进文本
- **feat(examples) · 智能体陪伴控制台 demo**（新增 `examples/智能体陪伴/`，`MYLIB_BUILD_EXAMPLES` 默认 ON）：stdin 插话、每轮回调打印
- **build · T8 构建接入**：`src/AI/agent/CMakeLists.txt`（条件依赖 CV）+ 根伞状目标 `mylib` 补 `mylib_ai_agent`（顺带补 `mylib_ai_tool`）+ `cmake/InstallRules.cmake` 导出集 + `mylib_modules.h` 登记
- **test(ai-agent) · 32 用例**（新增 `tests/ai/agent/`：`test_ai_agent` 31 + `test_ai_agent_bridge` 1，FakeClient 注入驱动 agent_loop）：渲染确定性 / 脏输出矩阵 / 工具块上限 / 摘要重试→故障停 / 双通道同渲染 / 记忆滚动 / stop 边界 / 桥接文件唯一性 / min_interval 与 sleep 夹取 / 外援语义 / bat 脚本工具端到端 / 图像 part
- **docs · 手册全套**：新增 `docs/开发手册/ai/agent/` 八份（README、01_architecture、preset、context_builder、output_parser、perception、embedded_tools、agent，按 ui/Window 八节结构）+ `docs/开发手册/ai/tool/03_embedded_tools.md`，并同步 `ai/tool` 架构与 README 两处

### 📊 验证

- T1–T8 每任务「实现轮 + 只读质量轮」**全 PASS**；T9 实现轮 PASS（库源码零改动，改动仅 `tests/ai/agent/*` 七个新文件 + `tests/ai/CMakeLists.txt` 的 `add_subdirectory(agent)`）
- 实测 `test_ai_agent` **[PASSED] 31**、`test_ai_agent_bridge` **[PASSED] 1**；回归 `test_ai_tool` **[PASSED] 10**、`test_ai_tool_init` **[PASSED] 5**；`mylib_ai_agent` 编译通过
- **两级质量轮（T9 + 最终）经用户裁定（2026-10-31）免做**——父会话通道确认，以本段文档更新直接收尾

### 📌 挂账 / 注意

- T9 三条未完成项：① py 格式脚本工具 agent 端到端未跑（`init_tool_list` 对 py 要建 venv + pip，重且可能联网；执行链路由 bat 用例端到端覆盖）；② sleep 默认上限 60000 未做 60 秒实测（改用注入 cap=100 验证夹取语义与回报值）；③ 默认 focus_window 适配器一次性 `_war` 未单测（用例统一注入 fake prober）
- 另有一份内容级 P2 台账（T4–T7 手册措辞、`examples/智能体陪伴` `clip()` substr 按字节截断破坏 UTF-8、mylib_office 残留三处）留后续批次处理

## [Unreleased] - 2026-10-25（CQGLW_TAA behavior_rev 版本锚 + 配置键表归位）

> 给「没说的地方用哪套默认」钉版本号：新增 `behavior_rev`（缺省 `"V1"` = 2026-10-19 R-Geo 定稿默认，冻结）；同批把 24+1 键权威表从 `yolov8_loss.cpp` 硬编码数组归位到分配器类内（裁决 E4：rev 需要一个属于自己的键表当落点）；**显式 V1 臂直建**（V1 位级守护从等价推断升级为直接金标臂）。**行为零变化**（15 套件 263/263 绿 = 基线 248 + 键表归位 12 + 显式臂 3，FNV/hex 金标原值未重标）。

### ✨ Added

- **feat(ai) · `behavior_rev` 默认值版本锚**（`cqglw_taa_assigner.{h,cpp}`）：值域只收 `"V1"`/`"V2"`、缺键 = V1、非法（"v1"/"V3"/空串/类型不符）拒收保 V1 不 panic；优先级链 cfg.assigner_params > TrainConfig 显式 > JSON loss.params 显式键 > **rev 展开** > 模块内建默认（显式键永远赢）；**播种只在键显式出现时发生**（缺键路径与本键引入前逐位相同，保住「缺键不动原值」既有契约）；V2 为占位记录、与 V1 逐值相同（E3：当前代码下两 rev 行为逐位相同，测试钉死）；serialize 回环写出（V2 模型存盘不丢版本）。只对 cqglw_taa 生效——task_aligned 键表无此键 ⇒ 静默忽略不半生效
- **refactor(ai) · 键表归位 C1**（`assigner.h` + `cqglw_taa_assigner.h` + `task_aligned_assigner.{h,cpp}` + `yolov8_loss.{cpp,h}`）：`AssignerBase` 增 `config_keys()` 自述接口（缺省空表，既有派生类零改动）；cqglw **25 键** / task_aligned **4 键**权威表 `kKeySpecs`（键序 = serialize 输出序，存量键逐字节兼容；doc 列供手册核对）；loss 删除 `assigner_keys[]`（29 键）与 `k_map_only_keys[]`（24 键）两个硬编码数组，setup 重排为「先创建分配器 → 按 `config_keys()` 过滤累积 → 5 个 loss 侧键读回 → configure」（告警文本与失败分支逐字不变），serialize 遍历键表用 `map_only` 决定取值来源；loss 侧 5 键（cls_monitor_interval/pos_cls_denom/neg_cls_denom/denom_scope/size_weighted_loss）仍由 loss 显式处理
- **feat(config) · 预设显式钉 V1**（`yolov8_presets.h` 共享尾宏，两版共用一份改一处）：`"behavior_rev": "V1"` 语义锚点 + 注释（改默认值前先确认验收结论属于哪个 rev）；零行为（V1 展开值 = 内建默认，位级等价）
- **test(ai) · +12 守卫用例**（`test_assigner.cpp` 40→48、`test_yolov8_config.cpp` 8→12；未新建测试目标、未动 CMake、既有探针零改动）：键表形状/顺序钉死、task_aligned 键表恰 4 键、缺省 ≡ 显式 V1、V2 占位 ≡ V1（参数面 + 6 轮 assign 结果/状态逐位）、显式覆盖优先、非法 rev 拒收、播种语义双向（显式 rev 覆盖陈旧成员 / 无 rev 键跨 configure 调用存活）、**office 真实夹具**（yolov8n-office 空 params → 全 V1 + 一轮 assign 逐位一致）、behavior_rev 序列化回环逐字节 + 缺省反向钉子、task_aligned 静默忽略（不序列化）、预设钉 V1 守护
- **test(ai) · +3 显式 V1 臂直建**（2026-10-25 补齐，`test_batch_grad_scale.cpp` 4→5、`test_yolov8_loss.cpp` 34→36；仅新增用例、既有代码零 diff）：`bs1_golden_checksum_explicit_v1`（loss.params 显式写 `behavior_rev="V1"` 后 FNV 同 `0xf14b8c5450fc0b08`）+ `r6_neg_w1_bitwise_unchanged_explicit_v1`（四 hex 同值）+ `neg_cls_denom_three_states_explicit_v1`（0 态四 hex 同值）——把「V1 位级守护」从等价推断升级为直接金标臂
- **docs · 手册五本 + 项目记录两份**：`cqglw_taa_assigner.md`（§1/§3 计数、§4.2 键表 + behavior_rev 行、§4.3 访问器、**新增 §5.9**「behavior_rev：默认值版本锚」含 V1 展开清单与优先级链、§8.4 加 rev 入口句、§8.5 键计数 24→25 / 29→30、**新增 §8.7** 验证基线，**显式臂轮补记 §8.7**）；`yolov8_loss.md`（§3.2 白名单口径改写为「按 `config_keys()` 权威表过滤」+ 25/30/9 键计数 + 行为差异角落注记、serialize 段与 FAQ 同步）；`assigner.md`（§3 类型表 + **§3.3 AssignerKeySpec**、**§4.4 config_keys** 接口契约、§5.1 错误码表）；`ultralytics_model_loading.md` **新增 §7「外部模型的配置约定」**（旧 §7/§8 顺延为 §8/§9：外部空 `loss.params` ⇒ 缺省 V1；推理不构造 loss ⇒ 升级库不影响纯推理；续训会 ⇒ 复现历史行为补显式 rev）；`yolov8_presets.md`（JSON 摘录同步 + behavior_rev 行 + 键表口径改「权威表在 `kKeySpecs`」）；项目记录两份 = CHANGELOG 本段 + CONTEXT 里程碑行

### 📊 验证

- 15 套件 **263/263 全绿** = §8.1 基线 248 + 键表归位轮 12 + 显式臂轮 3；本轮改动 `test_batch_grad_scale` 4→5、`test_yolov8_loss` 34→36，键表归位轮已改 `test_assigner` 48 / `test_yolov8_config` 12，其余 11 套件与基线逐项一致（55/15/10/9/3/6/38/2/11/7/6）
- FNV 主金标 `0xf14b8c5450fc0b08` 未漂移（缺省臂 + 显式 V1 臂双断言同值；mse_bs1 臂 `0x2d49d79615b0ae3d` 同绿 = 哈希机器旁证）；§8.3 四 hex 原样通过**未重标**（缺省臂 + 显式 V1 臂双断言同值）
- **探针源码零改动**（13 个非宿主套件原文件直接编译运行）；显式臂只进 `test_batch_grad_scale.cpp` / `test_yolov8_loss.cpp`（仅新增用例、既有代码零 diff）

### 📌 挂账 / 注意

- V2 是**空占位**（未测试，与 V1 逐值相同）：等实验定型改值时必须同步改手册 §5.9 清单、§8.4 与预设置
- A1（λ=0 时不存 score_ema）未裁决未做；A2 记忆逐出仍 `erase(begin())` 任意淘汰——按用户口径两不动
- 键表归位后与旧行为有差异的两个角落（分配行为均零差异）：①「从未创建过分配器 + assigner_type 非法」的错误配置场景不再累积分配器键；② **task_aligned 臂 serialize 回显面收窄**——混杂配置（task_aligned + cqglw 专用键）的回环 JSON 不再回显 cqglw 专用键（按 4 键表过滤，更贴 E5/E7；configure 本就忽略未知键故分配零差异）

## [Unreleased] - 2026-10-25（CQGLW_TAA 诊断插桩外提：零行为重构）

> 把 `CqglwTaaAssigner::assign()` 内 5 处诊断插桩（约 400 行，含 106 行 MONITOR 输出块）外提为 cpp 内私有 `DiagCtx`；分配算法、配置键、状态机语句时序、日志文本**一字未动**。目的：降低该组件的外部认知负荷（读一条 soft 公式要先跨过 30 行诊断累加；新增一个观测字段要改 4 处）。

### ✨ Changed

- **refactor(ai) · `DiagCtx` 上下文**（`src/AI/neural_network/training/cqglw_taa_assigner.cpp` + 头文件一行 `struct DiagCtx;` 前向声明）：`begin()`（① 阶段切换沿 / ② 心跳计数 / ⑤ MONITOR 节流 + ⑤b 预分配）、`note_pos()` / `note_fallback()`（②b 废框普查 + ⑤b 聚合）、`observe_boost()`（④ 顶升观察）、`report_fallback()`（③ 兜底日志）、`report()`（②b 整百心跳 + ⑤c MONITOR 输出）。assign() 主体只留 6 个调用点，**907 行 → 526 行**（-42%），DiagCtx 独立 390 行
- **docs · 手册三处**（`docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md`）：§5.6 改为**状态与记忆时序速查表**（6 项状态 × 作用域/写入点/读取点/时间关系 + 三条硬性约定），单步行为不再需要跨步推理；§5.8 补 DiagCtx 调用点表与**对外契约**（文本逐字节 / 打印顺序 / 计数器语义 / 时序）；新增 §8.6 记录本次验证基线

### 📊 验证

- 15 套件 **248/248 全绿**，与手册 §8.1 逐项一致（40/55/15/10/9/3/6/38/34/4/2/11/8/7 + e2e 6）
- FNV 主金标 `0xf14b8c5450fc0b08` 未漂移；§8.3 四个 hex 金标原样通过（**未重标**）
- **探针源码零改动**（churn / size_select / cand_pool / soft_probe 等原文件直接编译运行）
- MONITOR 格式串外提前后逐行比对一致（唯一差异是参数表达式 `ema_` → `self->ema_`）

### 📌 挂账 / 注意

- `test_yolov8_e2e` 退出阶段偶发 AV（线程池 × 日志管理已知竞态，**用例全绿之后**才崩）——退出码不作判据，只看 `[  PASSED  ]`
- 记忆逐出仍是 `mem_store_.erase(begin())` 任意淘汰（容量 1024，数据集 ≪ 容量时不可达）——按用户口径本轮不动，后续单独议
- 24 键默认组合对旧路径 1 金标的遮蔽效应（§8.4 靠显式关开关复原）——本轮不涉，`behavior_rev` 设想未落地

## [Unreleased] - 2026-10-24（engine 模型层「模型类+分发器」T1–T7 + 云杼「模型预览」示例 T8，未提交；2026-12-18 迁入）

> 原仅存于 CONTEXT 里程碑表，按 STANDARDS §9 迁入唯一详载源。

### ✨ Added
- **模型层（`engine/asset/model/`，18 文件=6 头/6 源/6 手册同构，零 rhi 依赖 D11）**：`modelFormat`（含 pmx/D13）、`model` 基类（非拷贝非移动）、自研解析器 glTF2.0/GLB（JSON 走自研 parser，D12）/OBJ（三角化+负索引）/PMX2.0/2.1（UTF-16LE↔UTF-8 统一转码 D16、r1 子集=头/顶点/面/材质/纹理路径、骨骼等 `_count` 留接口）、pmx 目录=模型组（D14）；`modelDispatcher` 懒加载共享缓存（key=规范化路径+格式、单锁双查、借出计数+LRU+预算 enforce 两检查点、失效口径/配对契约、错误六级短路、弱一致 stats、异常不外泄）；`rhi/asset` 三头 deprecated 标注（仅加注零逻辑）；构建 SOURCES+parser 依赖（D12 授权）；`test_model_dispatcher` 17 用例（13 基线逐字+4 pmx 增补）+ fixture 入库（cube.obj/minimal.gltf+bin + PMX 组，.gitignore `res/` 例外）；计划 `docs/compose/plans/2026-10-23-engine-model-dispatch.md` 四轮修订 D1–D16+第五轮澄清。
- **T8 示例（`examples/云杼/模型预览/`，计划 `2026-10-24-t8-model-preview.md`）**：终端 UI（mylib_ui_terminal 零重库）扫描 exe 旁 res/models、后端菜单 auto/dx12/gl（映射 backend_type+候选序回退，P3 经 q7 裁定）、SDL2 窗口八步直绘（照 ui_canvas_bridge 母本+深度 attachment）、mesh_converter 四形态转换（SoA→交错 vertex）。

### 📊 验证
- 每子任务实现轮→独立质量轮，q1–q6+qf1+q7 八轮全过 0 阻塞；ctest tests/engine 7/7 含 test_model_dispatcher 17/17 真跑；模型预览 smoke 3 后端×4 形态 12/12。

### 📌 挂账 / 注意
- 已知边界（用户裁定）：DX12 直绘无深度遮挡（r1 降级、完整遮挡选 gl）、gltf 节点矩阵不应用、材质/纹理不上；PMX bit13/2.1 软体无真样本（降级路径已验证优雅）；release O(n) 反查；组扫描非递归（用户确认）；计划文件未入库（用户裁定）。

---

## [Unreleased] - 2026-10-23（游戏引擎 r5 ECS 组件全阶段 r5.1–r5.4，未提交）

> 本段汇总游戏引擎基建 **r5「ECS 组件」**（承接 r1 坐标 / r2 宿主 / r3 承接桥 / r4 注册表+主循环，用户批准范围：实体/存储/视图/系统调度四层全做 + 注册表接线 + 文档收口）：Archetype/Chunk 数据层、`view_of` 查询层、系统稳定序调度、`engine.ecs_world` 实例型注册表条目与五本 ECS 开发手册。纯 CPU、无新增 DEPENDS；**不建 `ecs.h` 聚合头**。最终质量门 **PASS-with-risks**（交付面无阻断；风险仅证据面：全量 251 未跑、历史检查点缺失）。**游戏引擎基建 r1–r5 全阶段收口**。

### ✨ Added

- **feat(engine/ecs) · 实体/存储/视图/系统/世界门面**（新增 `include/engine/ecs/{entity,storage,view,system,world}.h` + `src/engine/ecs/{storage,view,system,world}.cpp`，编入 `mylib_engine`）：
  - `entity{index, generation}` + `k_null_entity`：index 0 保留、代数防悬挂、全序比较
  - `storage`：组件类型 ID/操作表（type-erased construct/move/destroy）、升序签名与哈希、512 行 SoA chunk、archetype 桶链、签名→桶映射；add/remove 即迁移（尾行 swap-remove 回填；失败目标行回滚完备、源行 moved-from），空桶保留
  - `view`：`view_of<Ts...>` 签名包含匹配、匹配桶按签名升序（确定性遍历序）、`tuple<entity, Ts*...>` 裸值产出、空查询退化；`exclude`/`any` 仅前向声明（实例化即编译失败）
  - `system`：`systemInfo{name, order}` + `systemTable`（重名 `already_exists`、空 fn `invalid_argument`、稳定序插入、按序**串行**执行）；read/write 为注释占位
  - `world`：唯一对外主入口（实体生命周期/组件增删查/查询/系统/观测面）+ `bind_loop` 打通 `engineLoop`；非拷贝非移动、外部串行、不加锁
- **feat(engine/core) · 注册表条目 `engine.ecs_world`**（`include/engine/core/engine_registry.h` + `src/engine/engine_registry.cpp`）：`register_engine_ecs_types()` 由恒成功占位改为 `register_once<engine::ecs::world>(kEcsWorldEntry)`——幂等不覆盖、`engine.` 前缀与 `register_engine_types()` 三分组总入口结构零变化；`create_typed<world>` 每次创建**独立世界**（实例隔离），与 `contextHostSubsystem` 同一静态门面语义明确区分
- **test(engine) · `test_ecs` 8 金标**（`tests/engine/test_ecs.cpp`，真空 0/8）：① 实体生命周期/代数防悬挂（invalid 1→9）② 组件迁移与回填（migration 4→12）③ 桶分组（migration 1..7）④ 多组件视图（集合逐名相等/匹配桶 2/4/1/2/3）⑤ 10 万实体冒烟（archetype 4 / migration 150000）⑥ 系统稳定序（`{a,c,d,b}`）⑦ loop 帧打通（`run(3)` / 计数 3）⑧ `engine.ecs_world` 幂等 + names 恰 +1 + 实例隔离 + 未登记名 `not_found`
- **build · 引擎构建接入**：`src/engine/CMakeLists.txt` 源列表 +4（`ecs/storage.cpp` `system.cpp` `view.cpp` `world.cpp`，纯 CPU 无门禁）；`tests/engine/CMakeLists.txt` 无条件建 `test_ecs`，第 ⑧ 例触达 `engine_registry.o`，桥接源在场时按 `test_engine_runtime` 先例条件携带 ui/SDL/GL 链接面（partial-UI 构型链接限制已在手册 §5.3/§9 披露）
- **docs · ECS 手册五本 + 分支 README 收口**：新增 `docs/开发手册/engine/ecs/{entity,storage,view,system,world}.md`（七章式），更新 `engine/README.md`（§1/§2.1/§2.2/§2.3/§4.9/§5/§6/§7/§9）与 `core/engine_registry.md`（条目清单/分组拓扑/实例隔离/测试清单）；文件↔手册严格同构（5 头 / 4 cpp / 5 手册）

### 📊 验证

- 定向构建 engine 6 目标 **EXITCODE=0**（27s）；`mylib_engine` + `test_ecs` / `test_engine_runtime` / `test_coordinate` / `test_context_spike` / `test_context_host` / `test_ui_canvas_bridge` 全部产出
- ctest `tests/engine` **6/6 全过**：`test_coordinate(12) | test_context_spike(5) | test_context_host(9) | test_ui_canvas_bridge(3) | test_engine_runtime(9) | test_ecs(8)`（含 r1–r4 全量回归）
- `test_ecs` 直跑 **8/8 PASSED**、真空 **0/8**（纯 CPU 无环境依赖，用例真跑）；ctest 编号 **#251**、总量 **251**

### 📌 挂账 / 注意

- **未提交**——r5 全部交付在工作树；根 README/CONTEXT/CHANGELOG 于收尾工序同步更新
- ① runtime `TypeRegistry` 无类型指纹、同名类型冲突靠 `engine.` 前缀规避（runtime 改动另轮）；② world 实体/组件变更**外部串行**、`bind_loop` 每 world 至多一次且 world 须比 loop 长寿、执行期禁 `register_system`；③ `exclude`/`any` 仅前向声明占位，并行 system 调度/空桶回收/场景树迁移留后续轮次
- 全量 ctest 251 未作为本任务门禁执行：仓内并行 AI/UI 废弃 test 目标存在预存编译/链接失败（按用户「用完即弃」口径属预期），engine 6/6 为本任务有效实测面

## [Unreleased] - 2026-10-22（CPU 混合精度扩展 + CPU 反向/流水优化：P0→P3-B 八刀闭环，未提交）

> 在 GPU 侧 fp16/fp32 混合精度（P0–P6）已闭环的前提下，把混合精度延伸到 **CPU 残余热路径**，并对 **CPU 反向段** 与 **批内/批间流水** 做重叠优化（方案 `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md`，接续 `2026-10-21-cpu-mixed-precision-handoff-r2.md`）。八刀 **P0 重测归因 → P1-A 旧通道收口 → P1-B merge in-place → P2-A GEMM 行块并行 → P2-D CPU 反向 half 缓存 → P2-E GEMM half 操作数 → P3-A 批预取双缓冲 → P3-B 批内 TAA 前半流水**，全部四轮质量闭环；P1-C/P2-B/P2-C/P3-C 按 P0 归因除名（回退台账 0 / `opt_step`≤0.2%Σ / `cpu_taa_loss`≤2.7%Σ）。精度开关一律复用既有 `TrainConfig::autocast`（C1b 零新增配置键），`autocast=0` OFF 轨位级保旧（C1）。最终全量质量轮验收 **PASS**（未提交）。

### ✨ Added

- **feat(nn/training) · P1-A 旧通道收口 / 梯度不出 GPU**（`dag_trainer.cpp` 反向循环）：`run_gpu_backward` 旧通道（P0 锚 871ms / 16.9%Σ）收口，梯度常驻 GPU、不再下载回 CPU 合并。
- **feat(nn) · P1-B merge in-place**（`tensor` + merge 点）：反向梯度合并去深拷贝 / 原地化。
- **feat(nn/core) · P2-A GEMM 行块并行 `gemm_mt`**（`core/gemm.{h,cpp}` + CPUDispatch）：行块线程池并行、与单线程逐 token 位级等价（gemm.md §5.5）；env `MYLIB_GEMM_MT` 故障回退；池嵌套 `in_pool_task()` 降级。
- **feat(nn/operators) · P2-D CPU 反向 half 缓存**（`conv2d_operator.{h,cpp}`）：ON 轨（`fp16_storage()`=`autocast` 门控）`cached_col_` 打包 packed half 字后**真释放** fp32，backward 从 words unpack 回 fp32 计算（存储 half、计算 fp32，路线 A 同构 C4）；`cached_input_`/`dy` 恒 fp32。新测试 `test_conv2d_half_cache` 4/4（F16C≡标量位级、dW 紧容差包络）。
- **feat(nn/core) · P2-E GEMM half 操作数 `gemm_f16`/`gemm_mt_f16`**（`core/gemm.{h,cpp}` + conv2d dW 接线）：B 侧 IEEE binary16 行主序、A/C 恒 fp32；**本机无 AVX512-FP16** ⇒ 走 F16C/`vcvtph2ps` 流式转换 + fp32 FMA 唯一合法分支；native 与 unpack+fp32 **位级一致**（max_diff=0）。新测试 `test_gemm_f16` 5/5（γ_K 双精度金标紧包络）。
- **feat(nn/training) · P3-A 批预取双缓冲 `BatchPrefetcher`**（`dag_trainer.{h,cpp}`）：单影子槽双缓冲，批 N 计算期工作线程预取批 N+1 整批堆叠段（`stack_batch_core` 单源位级同源）；env `MYLIB_BATCH_PREFETCH` 故障回退。新测试 `test_batch_prefetch` 6/6。
- **feat(nn/training) · P3-B 批内 TAA 前半流水（选型 A 仅清洗段池化）**（`dag_trainer.cpp` loss 环）：`cpu_taa_loss` 无状态清洗段（isfinite + ×1/nb）池化流水，与主线程 compute/assign 重叠；assign/compute/gradient/Σ 累加保持主线程串行（C6 红线）；env `MYLIB_TAA_PIPELINE` 故障回退。新测试 `test_taa_pipeline` 5 组。
- **feat(nn/tests) · CPUID 探针 `cpu_fp16_probe`**（P0）：探测 AVX512F / **AVX512_FP16** / F16C / AVX2 / FMA + xcr0；AVX512_FP16 判据位修正为 leaf7 EDX.23。

### 🔄 Changed

- CPU 反向由「旧通道下载回 CPU 合并」收口为梯度常驻 GPU；conv2d 反向内存面下降（`cached_col_` 驻留 4E_col→2E_col；P2-E native 档 backward 瞬态 4E_col+4E_col→2E_col half colT）。
- env 故障回退键统一「精确匹配 `{0,off,OFF}`」口径（`MYLIB_GEMM_MT` / `MYLIB_BATCH_PREFETCH` / `MYLIB_TAA_PIPELINE`），仅故障回退面、不进 `TrainConfig` 公共面（C1b）。

### 📊 验证

- **最终全量质量轮 PASS**：ctest **18/18 全绿**（15+ 任务套件含 FNV/hex 双金标）；全量构建预存失败面 **65 目标**分组定性全为预存/环境/并发（A≈39 rhi `register_backend` 缺 dx12 补链 / B GLEW 4 / C error C20 20 / D main·SDL_main 5 / E ansi_optimizer 3 / F TypeRegistry·`ensure_built_in_registered` 1 / G LNK1181 mylib_thread 2），**本任务引入=0**（符号级+文件级双证，18 核心 exe 全建成）。
- **OFF 轨位级证据链（C1）**：P2-D/P2-E/P3-A/P3-B 四刀对 `autocast=0` 轨零行为变化；e2e 位级锚 P3-A `24.881001`、P3-B sample `24.881001` / two_pass `24.821482`（ON==OFF）。
- **关键事实更正**：**AVX512-FP16 本机=0**——探针原读 EBX.23=OSPKE 位误读；真判据 leaf7 EDX.23=0 + VFMADD231PH 执行 0xC000001D #UD 双阻断实证；全链更正 7 处+1 尾点（probe / gemm.h / gemm.cpp / gemm.md §5.6 / rebaseline §6 / 方案书 / 第一份 handoff / fp16.md）。
- P3-B 先测量后动手：无状态段实测仅占 `cpu_taa_loss` 环 0.5–3.5% ⇒ 证据化**低收益**结论（如实记录，不夸大）。

### 📌 挂账 / 注意

- **未提交**：八刀全部改动在工作树，待用户审阅后提交；工作树并行混有并发 ECS 任务线改动，提交按文件归属切分（`tests/ai/neural_network/CMakeLists.txt` 注意 N-2 行尾翻转）。
- **GPU 性能臂（C9）未跑**（本机无 GPU 显示环境）：P2-D/P2-E/P3-A 分段键性能对比待真机。
- **P2-E 吞吐挂账**：原生 `_mm512_madd_ph` 路线待硬件（真 FP16 机器）+ 工具链双具备后在 `gemm_f16_native_available` 同分派点挂回（契约不动，判据位用 EDX.23）。
- **e2e 0xC0000005**（线程池×日志析构）间歇挂账，多轮未复现。

## [Unreleased] - 2026-10-20（游戏引擎 r4 runtime 接线与文档收尾）

> 本段汇总游戏引擎基建 **r4「runtime 接线」**（未提交，r3 ui 画布承接之后第四轮，用户批准范围：①引擎子系统统一走 TypeRegistry 注册；②线程池/内存池接入引擎主循环；③文档收尾）：`engine::core::register_engine_types()` 幂等权威入口把引擎子系统登记进全局共享表 `runtime::registry::type_registry_index()`，`engine::core::engineLoop` 引擎主循环脚手架把每帧更新与资源加载统一走 runtime 线程池 + 「engine」内存令牌记账。质量门 PASS-with-fixes（1×P1 宿主认领归属 + 5×P2）→ 修复轮 6 项全闭环；ctest `tests/engine` **5/5 全过**（含 r1–r3 回归）。**游戏引擎基建 r1–r4 全阶段收口**：r1 坐标层（2026-10-17）→ r2 上下文宿主层（2026-10-18）→ r3 ui 画布承接（2026-10-19）→ r4 runtime 接线与文档收尾（2026-10-20），四轮全部完成、文档同步收尾。

### ✨ Added

- **feat(engine/core) · 引擎子系统注册表接线 `engine_registry`**（`include/engine/core/engine_registry.h` + `src/engine/engine_registry.cpp`，编入 `mylib_engine`）：
  - `register_engine_types()` 一站式幂等权威入口（宿主 + 渲染管线 + ECS 预留三分组，任一组失败即停、分组内已幂等重跑安全），把引擎条目登记进全局共享表 `runtime::registry::type_registry_index()`
  - 条目 `engine.context_host`：`contextHostSubsystem` 包装静态门面 `contextHost`（r2 本体不可构造 ⇒ 登记可构造视图，生命周期 + 查询 + 观测/判别面 **12/12 方法全量委托**、签名逐字对齐 `context_host.h`、零自有状态、析构无副作用）
  - 条目 `engine.ui_canvas_bridge`：`uiCanvasBridge` 本体（可默认构造 ⇒ `create_typed` 创建即得「未 create」初始态）；`MYLIB_ENGINE_HAS_UI_BRIDGE` 宏门禁（`src/engine/CMakeLists.txt` 在 `SDL2::SDL2` 在场时 PUBLIC 定义），无 SDL2 构建不编入桥接源 ⇒ 条目不登记
  - `coordinate.h`（r1）无状态留白不注册（纯头常量/函数无可判定实例语义，注释载明理由）；`register_engine_ecs_types()` 恒成功占位 = 后续 ECS 扩展点（`engine.ecs_*`，不造假条目）；`engine.` 点分前缀 = 全局表命名空间防撞
  - 幂等口径：`register_once` 辅助把 `already_exists` 归一为幂等成功（不覆盖既有条目）；类型指纹缺失如实挂账（runtime TypeRegistry 只存 creator_fn、无类型指纹，「同名不同类型」本层不可识别，由 `engine.` 前缀规避）；`has_engine_type` 薄封装 `type_registry_index().has()`
- **feat(engine/core) · 引擎主循环脚手架 `engine_loop`**（`include/engine/core/engine_loop.h` + `src/engine/engine_loop.cpp`，编入 `mylib_engine`）：
  - `start/stop` 幂等（【重要】外部串行口径注释：二者自身无并发保护，并发责任在调用方，同 `contextHost activate` 口径）；start：线程池未初始化才 `init`（进程他方先拉起则复用、绝不重复 init）、引擎令牌已存在则复用不覆盖预算、可选 `activate_host` 激活 r2 宿主；**宿主认领归属（P1）**：激活前先判 `contextHost::is_active()`，他方已激活则不认领、`stop` 不动他方宿主，认领在案才对称回收
  - `register_update` / `clear_updates` / `update_count`（`update_mutex_` 保护注册表）；`update()` = 快照 → 全部回调并行 `submit` 进线程池 → 帧末逐 `task_token` 收齐（单回调异常不中断收割、首个异常计本帧失败、**成功才推进 `frame_index`**）；`run(n)` 连跑；`frame_index()` 单调递增、stop 不复位
  - `load_async(fn)` 模板：任意加载器进线程池返回 `task_token`（未 start/池不可用返回 `not_initialized`，不抛）
  - `load_asset_async(size, loader)`：调用线程先经 `Runtime::token("engine")` 内存池**真实分配**（预算不足即时失败）→ 工作线程 loader 填充 → `{data,size}` 经 token 交还、调用方 `engine_deallocate` 归还（异常当场归还，不留悬空活跃分配）
  - 生命周期边界如实：**不 shut_down 全局单例线程池**（只清自家状态，池为进程级共享）；**不擅自调 `Runtime::init`**（非幂等会清整个令牌表，注释载明）；引擎令牌只经 `Runtime::create_token` 单独创建
- **test(engine) · `test_engine_runtime` 9 用例**（`tests/engine/test_engine_runtime.cpp` + `tests/engine/CMakeLists.txt` 新目标）：注册幂等不覆盖（**计数 creator 钉死** already_exists 路径，names 判等区分不了覆盖/保留）、条目创建与 names、宿主条目激活/回收与观测面委托断言、渲染条目初始态（无 SDL2 构建编译期跳过）、8 回调并行 ≥2 线程、load_async 结果取回、内存 token 分配→0x5A 写入→读回/超预算拒绝、线程池两态生命周期（已 init 不重复 init / shut_down 后按新配置拉起 / stop 不关池）、宿主认领正反路径
- **build · `src/engine/CMakeLists.txt`**：+2 源（`engine_registry.cpp` `engine_loop.cpp`）、`DEPENDS` +`runtime`、桥接门禁宏 `MYLIB_ENGINE_HAS_UI_BRIDGE`（PUBLIC 仅传播宏本身，SDL 链接面仍归测试目标携带）；**`tests/engine/CMakeLists.txt`**：新目标 `test_engine_runtime`，创建条件与补链条件对齐（SDL2+ui 后端+OpenGL/GLEW 不齐则 WARNING 跳过，目标创建 = 补链条件自洽）、触达注册表条目按 `test_ui_canvas_bridge` 先例携带 ui/SDL/GL 链接面
- **docs · 开发手册收尾（r1–r4 文档同步）**：新增 `docs/开发手册/engine/core/engine_registry.md` 与 `core/engine_loop.md`（定位/引入依赖/概念模型/API/行为详解/测试清单/常见问题），更新 `engine/README.md`（导航、适用范围 r1–r4、速查、依赖树、约定、建议）

### 📊 验证

- 质量门 **PASS-with-fixes**（1×P1 宿主认领归属 + 5×P2）→ 修复轮 6 项全闭环
- ctest `tests/engine` **5/5 全过**：`test_coordinate(12) | test_context_spike(5) | test_context_host(9) | test_ui_canvas_bridge(3) | test_engine_runtime(9)`（含 r1–r3 全量回归）
- `test_engine_runtime` 真空 0/9（宿主被 `MYLIB_RHI_CONTEXT_HOST` 强制回滚/无 SDL2 时用例记「真空跑」，main 末尾自描述汇总行；纯 CPU 路径真跑不真空）

### 📌 挂账 / 注意

- **r4 = runtime 接线与文档收尾完成 ⇒ 游戏引擎基建 r1–r4 全阶段收口**（r1 2026-10-17 坐标层 → r2 2026-10-18 上下文宿主层 → r3 2026-10-19 ui 画布承接 → r4 2026-10-20 本条）
- ① runtime `TypeRegistry` 无类型指纹、同名类型冲突靠 `engine.` 前缀规避（runtime 改动另轮）；② `engineLoop` start/stop 外部串行口径；③ `transform_node` 反向 yaw 已知偏差（r1 记录，留待适配层）；④ 后续 ECS 走 `register_engine_ecs_types()` 扩展点（恒成功占位，不造假条目）
- **未提交**——r4 全部改动在工作树，待用户审阅后提交；工作树并行混有用户在途改动（docs/开发手册/parser、ai、include/AI、tests/ai 等）——提交按文件归属切分

## [Unreleased] - 2026-10-20（run_yolov8 推理延迟优化：letterbox 移入 worker + 运动补偿）

> 针对 run_yolov8 实时推理「画面流畅但框延迟偏大」（用户实测延迟在推理环节）的两项优化，全部压进 `AsyncInferenceEngine`：**R4** 把 letterbox 像素变换从主线程移入 worker（主线程只提交裸帧），**R3** 在取结果侧按检测框速度 × 实测延迟做线性外推（运动补偿），抵消感知滞后。运动补偿带开关，demo 终端配置菜单二级项配置、默认开。流程：实现轮 → 用户真机实测 P0 崩溃（一出框即崩）→ 同轮定根修复 → 质量门 PASS-with-fixes（2×P1+3×P2）→ 修复轮 → 独立复审 PASS。

### ✨ Added

- **feat(nn/inference) · `submit_frame` 裸帧提交**（`async_inference_engine.{h,cpp}`）：主线程交 BGR 像素指针即返（拷贝入队），worker 内 `letterbox_bgr_to_nchw` → Tensor → predict；letterbox 画布边长从接管引擎 `postprocess_config()` 推导（要求 input_h==input_w>0，不满足拒入队 + 一次性 `_war`，读画布持 `config_mutex_` 独立锁域防与热更新竞争）；letterbox/predict 失败均转 ok=false 结果；`submit(Tensor)` 旧语义/计数零变化，两形态可混用
- **feat(nn/data) · `compute_letterbox_meta` 纯算术助手**（`letterbox.h/.cpp`）：画布映射 meta 单一事实源，`letterbox_bgr_to_nchw` 内部改调此函数回填 meta（数值位级不变，采样/填充循环零改动）；demo 主循环用它推导画框映射
- **feat(nn/inference) · 运动补偿 `motion_compensator`**（命名空间级可单测组件）：取结果侧（try/wait 共用 `take_result_locked_`，在 `result_mutex_` 下）按速度×延迟外推框——同 class IoU 贪心匹配（阈值 0.3）+ 速度 EMA（α=0.5，框中心 2 分量平移模型）+ 轨迹 TTL=2 + 延迟钳 0.25s + 单轴位移钳 0.5×边长 + 逐边钳 [0,1]；失败结果不碰轨迹、成功空结果清轨迹、开关关=位级不变；`Options::motion_compensation` **默认开**（用户要求）；`Stats::motion_compensated` 计数；仅处理 detections[0]（batch=1 语义）
- **feat(demo) · run_yolov8 运动补偿开关**：`RunAppConfig::motion_compensation`（默认 true）+ 配置菜单编号 8 二级子菜单（照混合精度样式）；主循环改 `submit_frame` + `compute_letterbox_meta`，启动日志打印开关状态
- **test(nn) · `test_async_inference` 14 用例**（`tests/ai/neural_network/test_async_inference.cpp` + CMake 注册，链接配方对齐 `test_inference`）：meta 单源位级一致（多组尺寸含非方图）/ 裸帧 vs Tensor 路径位级一致 / 补偿关=直接 predict 位级一致 / 补偿开合成序列全分支（方向/EMA/位移钳/TTL/latency 钳/空结果清轨迹/失败不碰）/ **P0 崩溃现场回归（空轨迹+首帧非空）** + 混合帧 aging 只作用旧轨迹 / submit_frame 守卫

### 🔄 Changed

- 取结果路径由两处重复实现收敛为共用 `take_result_locked_`；结果槽 take 后显式 `reset()`（旧版 moved-from 仍 engaged 致 `dropped_output` 虚高，顺带修正为符合头注语义）
- demo 推理循环：主线程热路径去掉 letterbox 像素变换（~640×640×3 逐像素 BGR→RGB+NCHW 转换移入 worker），与采集/绘制重叠

### 📊 验证

- **P0 真机取证**：首版运动补偿用户实测「一旦开始出框程序直接崩溃」——根因 = `motion_compensator::process` TTL 老化循环在 push 新轨迹**之后**按变更后 `tracks_.size()` 索引 push **前**按旧尺寸分配的 `track_matched`（`vector<bool>` 位压缩近空分配）→ 首帧出框旧轨迹数 0 即越界 UB；修为「先 age 旧未匹配 → erase 超 TTL → 再 push 新轨迹」（新建轨迹 age 恒 0），standalone 先复现（exit 0xC0000019）后修复转绿
- 质量门独立审查 PASS-with-fixes（2×P1+3×P2）：P1-① latency 钳制测试改宽框获区分力（删钳制必红）、P1-② `submit_frame` 画布读改持 `config_mutex_` 消数据竞争；修复轮六项全修，独立复审 PASS（复核锁序无嵌套死锁、断言算术手推全对）
- `test_async_inference` **14/14 绿**；`test_inference` 回归 **17/17 绿**（尾部 0xC0000005 退出 AV 为已知挂账非本回归）；`run_yolov8` Release 构建通过

### 📌 挂账 / 注意

- 运动补偿未覆盖多目标交叉换位（IoU 贪心固有局限，实时 demo 可接受）；速度 EMA 首帧 α 折半（vel=α·raw_v）为规格行为
- 外推参数（IoU 0.3 / α 0.5 / TTL 2 / 延迟钳 0.25s / 位移钳 0.5×边长）为 `motion_compensator::config` 具名常量，真机手感过冲/抖动可调
- 工作树并行混有 CQGLW R-Geo / engine 等在途改动——提交按文件归属切分

## [Unreleased] - 2026-10-19（CQGLW_TAA R-Geo：w_geo 压入选样与阶段B conf 顶升）

> 本段汇总 CQGLW_TAA 分配器 **R-Geo 差分**（R1 5 键+选样 w_geo^γ → R2 阶段B soft 双路径+路径1 折损豁免）：针对「软目标教出来的置信度天花板」（推理 conf 0.33~0.66 = 校准到 `t=soft×w`）的结构性修复。设计审查结论：阶段 A soft≤IoU 是压废框的有意设计；阶段 B soft=1 顶升是配套逃逸口但条件苛刻（三条件链 + 每 GT 仅 1 锚满值 + align_ratio 多锚稀释）。R-Geo 用中心距几何权重 w_geo 同时改善 A 选样与 B 顶升。两轮「实现者→静态质量门」+ 全量质量门 15 套件 248 用例绿，无真 bug。

### ✨ Added

- **feat(nn) · R-Geo 5 配置键**（`cqglw_taa_assigner.{h,cpp}` + `yolov8_loss.cpp` 白名单 24→**29 键**）：
  - `select_w_geo_gamma`（默认 **1.0**=线性乘开，0=关闭位级保旧）——选样键再乘 `w_geo^γ`；A/B 两阶段 order/iou 两分支对称；γ=0 调用点早退热路径零运算
  - `w_geo_boost_enable`（默认 true）/ `w_geo_boost_min`（默认 0.8）/ `w_geo_boost_qmin`（默认 0.1）——阶段 B soft=1 的 w_geo 门三件套（R2 消费）
  - `boost_no_align_dilute`（默认 true）——路径 1（q_ema≥gtmin）去 align_ratio 折损（R2 消费）
  - ⚠️ **`select_w_geo_gamma` 缺省 1.0=开**（与 `size_select_gamma` 缺省 0 先例相反）——缺省即改选样排序，属有意行为变更
- **feat(nn) · 阶段 B soft 双路径 + 路径 1 折损豁免**（R2）：
  - 路径 1（原）：`q_ema ≥ gtmin` → soft=1，且 `boost_no_align_dilute` 开时 **w=w_geo**（去 align_ratio 折损，多锚可达 t=w_geo≈0.75-1.0）
  - 路径 2（新）：`w_geo_boost_enable ∧ w_geo≥boost_min ∧ q≥qmin` → soft=1，但 w 保持 `w_geo×align_ratio` 折损——qmin=0.1 要求正样本历史防纯新面孔噪声顶升
  - 风险规避：折损豁免只给路径 1（防多锚满值→共享特征抬升→废框塌陷变慢）；路径 2 顶升面受 boost_min=0.8 收紧
  - 顶升观察日志经局部 lambda `phase_b_soft` 与主路径单源收敛（防两处逻辑漂移）

### 🔄 Changed

- 选样键（A=score_ema / B=q_align）缺省再乘 `w_geo^1.0`——居中锚优先入选、偏心废框更难进 topk；阶段 A 专职压废框语义不变（soft 公式零改动），好框靠惯性不致过低
- loss 白名单 `assigner_keys` 24→29 键、`k_map_only_keys` 19→24 键（+5 R-Geo 键）；serialize 回环同步
- 手册 `cqglw_taa_assigner.md`：键表 +5、阶段 B 双路径 §5.4、**基线固化节**（FNV/hex 新旧值与旁证）

### 📊 验证

- 静态质量门两轮：R1 21 项 PASS（零 P0/P1）、R2 20 项 PASS（零 P0/P1）
- **全量质量门 15 套件 248 用例全绿**（Release）：targeted 55 / size_select 9 / cand_pool 3 / multigt_dose 15+11 / loss_targeted 38 / batch_grad_scale 4 / soft_probe 2 / assign_state 6 / config 8 / assigner 40 / yolov8_loss 34 / ciou_probe 7 / churn 10 / e2e 6
- **FNV 主金标未漂移**：`test_cqglw_taa_size_select_probe` FNV 与 `test_batch_grad_scale` FNV `0xf14b8c5450fc0b08` 原值（γ=0 臂位级保旧仍成立）
- **hex 金标重标 4 处**（`test_yolov8_loss`，选样序变更非公式错）：`r6_neg_w1` total `41CB4D89→41C81F2E`、gv[43] `3CA0D257→3C51A0B2`；`neg_cls_denom_three_states` t_zero `41BE7475→41BB3824`、g_zero[1] `3B471CCE→3C51A0B2`；旁证 gv[0]/num_pos 不变
- 5 处测试适配预期行为变更（显式开关隔离路径 1 金标 / 探针复刻补 w_geo^γ）
- 构建顺带：3 目标补链 dx12（RHI 符号面）、`async_inference_engine.cpp` 预存编译错误小修

### 📌 挂账 / 注意

- **未提交**——R1+R2+质量门适配均在工作树，待用户审阅后提交
- R2 路径 2 默认开对旧 soft 路径 1 金标有遮蔽效应——后续新增 soft 金标须显式 `w_geo_boost_enable=false` 保覆盖
- 相邻文档白名单计数漂移：`yolov8_loss.md`/`README.md`/`yolov8_presets.md` 仍记 24（19+5），正确口径现为 **29 键 = 24 分配器 + 5 loss 侧**（本轮已改 README 主段，其余待同步）
- 训练验收待用户：R-Geo 默认开下 apple/zhizhi 实训的 conf 分布与废框塌陷速度

## [Unreleased] - 2026-10-19（游戏引擎 r3 ui 画布承接通路）

> 本段汇总游戏引擎基建 **r3「ui 画布承接通路」**（未提交，r2 上下文宿主层之后第三轮）：引擎绘制经 ui 库自绘画布（canvas 控件，模式 A `set_paint`）承接、由 ui 提交直出——交付物 = 一个不断变换颜色的渐变色三角形，呈现时长 91 帧 × 60ms 驻留 ≈ 5.5 秒（GL 与 DX12 两路对齐；用户要求「太短看不清」后由 8 帧无驻留加长）。r1 坐标层✓、r2 上下文宿主层✓、r3 ui 画布承接✓（后注：r4 已于 2026-10-20 完成，见上方 r4 条目——游戏引擎基建 r1–r4 全阶段收口）。

### ✨ Added

- **feat(engine/core) · ui 画布承接桥 `uiCanvasBridge`**（`include/engine/core/ui_canvas_bridge.h` + `src/engine/ui_canvas_bridge.cpp`，编入静态库 `mylib_engine`，需 SDL2 门禁）：
  - **PIMPL 轻头**：SDL/GL/UI 重头仅实现 TU（.cpp）引入，对外头只带 `mylib::result` 与标准库 ⇒ 测试 TU 不含任何 SDL/GL/UI 头、保持普通 `int main`（不链 SDL2main 入口替换）
  - **承接链路（create 八步）**：`sdl2::window` 原生窗口 RAII → `create_opengl_adapter` / `create_dx12_adapter`（`owns_window=false`）→ `window_manager::register_window` → scene 补尺寸 + `on_enter` → 挂 canvas（全窗口 bounds）→ 取 rhi device（GL = 适配器 gl_context 自建轻量 device；DX12 = `get_active_device`）→ 一次建好 rhi 管线资源 → `set_paint` 装模式 A 回调（回调内立即经 rhi 录制三角形并 `submit_and_wait`）
  - **承接成立关键**：canvas 模式 A 不向 ui 批次塞顶点、场景内无其它控件 ⇒ ui 批恒空 ⇒ `end_frame` 早退、不清屏、不覆盖引擎绘制
  - **观测面 `canvasBridgeStats`**（camelCase 对齐 engine 类型口径）：`created / is_gl / width / height / frame_count / draw_count / error_count`；GL 首末帧截屏 RGBA8（y=0 底行）+ 自写 24bpp BMP 落盘；`native_context()` 供 r2 宿主 `is_hosted` 判定
  - **呈现驻留 `dwell_ms`**：每帧 present 后 sleep 加长画面在屏可见时长（渲染本身不加速/减速）
- **test(engine) · `test_ui_canvas_bridge` 3 用例**（`tests/engine/test_ui_canvas_bridge.cpp` + `tests/engine/CMakeLists.txt` 新增目标，风格与既有一致）：门禁 = SDL2 + `mylib_ui_rhi`/`mylib_ui_sdl2`/`mylib_ui_core` 目标 + OpenGL/GLEW 齐备；链接配方对齐 tests/ui（`$<LINK_LIBRARY:WHOLE_ARCHIVE,...>` 整库链 ui 后端保静态注册器 + SDL2_image/ttf 兼容式目标名回退）；exe 统一输出 `build/tests/{Release,Debug}/engine/`
- **build · `src/engine/CMakeLists.txt` SDL2 门禁 + 条件编译（r3 必需改动）**：`find_package(SDL2 QUIET)`，`SDL2::SDL2` 在场才把 `ui_canvas_bridge.cpp` 编入 `mylib_engine`，缺失告警降级不阻断 r2 目标；SDL2 仅 PRIVATE 注入头路径、不进链接接口（避免把 SDL 拖进 coordinate/spike/host 消费者）
- **chore**：`.gitignore` 加 `tests/**/ui_canvas_bridge_shots/`（截图产物防入库）

### 📊 验证

- ctest `tests/engine` **4/4 全过**：coordinate 12 + spike 5 + host 9 + **bridge 3**
- **用例① 链路建立 + r2 宿主衔接如实断言**：宿主激活期建桥 → `is_hosted()==false`（ui 窗口适配器内部直造 rhi 上下文、不经 `context_factory` 钩子 ⇒「注入同一物理 device」的宿主红利不适用——**事实断言，非缺陷**）+ 共存观测 `coexist_warning_count==0`、线程违规 0 + 关窗后宿主物理池归零
- **用例② GL 真验证**：91 帧无错误 + `glReadPixels` 像素断言（三角形顶点/质心非背景 `(16,16,16)`、三顶点区互相异色 = 渐变、首末帧同点色差 >40 = 逐帧变色；实测 A'=(187,33,34) 红 / B'=(34,187,34) 绿 / C'=(34,33,187) 蓝、首→末 A' 色差 **290.6**）+ 首/末帧 BMP 截图落 `build/tests/engine/ui_canvas_bridge_shots/`
- **用例③ DX12 链路冒烟**：能创建、帧循环跑完（呈现时长已对齐 GL 91 帧 × 60ms）
- **质量门两轮修复**：根因 = VAO 顶点属性配置先于 VBO 绑定，`glVertexAttribPointer` 在调用时刻把残留 `GL_ARRAY_BUFFER` 固化进 VAO ⇒ `glDrawArrays` 读垃圾数据、三角形**静默不上屏**（GL 无任何报错）；修为「先建 vbuf → 绑定 → 配置属性 → 解绑」。另修：create 失败按 message 区分环境/代码类（代码类判 FAIL 不掩盖）、DX12 submit 全败留痕跳过语义、shutdown 释放 GL 对象前后 `make_current`/`done_current`、SDL2_image/ttf 链接口径对齐 tests/ui、每帧 `glReadPixels` 降为仅首末帧、`canvasBridgeStats` 命名 camelCase
- **DX12 定性更正（用户复核裁定，以此为准）**：此前测试与文档把 DX12「渲染内容不可见」判为【预存失败/历史遗留】——**经用户复核确认系早期测试写法有误，DX12 管线实际正常（目测管线正常）**。按裁定**不改代码**：测试中的【预存失败】留痕口径保持现状，文档相关定性一律按本条更正（详见 `docs/开发手册/engine/core/ui_canvas_bridge.md` §6）

### 📌 挂账 / 注意

- **r4 = runtime 接线与文档收尾已于 2026-10-20 完成**（后注：见上方 r4 条目——r1/r2/r3/r4 全部完成）
- 测试与桥接头注释中的【预存失败】字样属历史留痕，按用户裁定不改代码——引用定性时以上方更正为准
- 工作树并行混有 AI（neural_network 等）在途改动——提交按文件归属切分

## [Unreleased] - 2026-10-18（BN running 统计全链修复：导出推理「全 100% 废框」病根闭环）

> 病根三重盲区：① GPU(GL/DX12) 训练分支从不更新 BN running 统计（EMA 只在 CPU 前向）；② 融合拓扑（conv_bn_silu/C2f/SPPF）下 ONNX 保存/加载不携带统计；③ 训练侧验证从不切 eval（全吃 batch 统计）⇒ 只有 run_yolov8 真 eval 暴露：running=初值 0/1 → 激活失归一化 → logit 饱和 → **全部 1.00 置信度废框**。四轮修复（R1–R2 实现+质量门 FAIL(P0)→修复→复审 PASS；R3 多 BN 持久化→复审 PASS；R4 val 切 eval 口径，质量门按用户裁定剥离）。**用户真机验收**：face 数据集重训 50ep 导出 run_yolov8——无杂框、位置尺寸正确、conf 0.33~0.66，全 1.00 病消失。

### ✨ Added

- **feat(nn) · GPU 训练 BN running EMA**（`batch_norm_operator.{h,cpp}`）：
  - GPU 训练分支成功末尾置 `pending_running_stats_`；批录制中只挂起（批内零 GPU→CPU 同步），非批录制立即读回
  - 统计（2×C fp32）搭既有梯度读回通道：grad epilogue 三步 `collect_pending_param_grads`（入列 gpu_stats_mean_/var_）→ multi 下载 → `finish_pending_param_grads` 恰一次宿主侧 EMA——与 CPU `forward` 逐位同式 `(1-m)·r+m·batch`；eval 不更新；GPU→CPU 回退不双更新；复合算子（CBS/C2f/SPPF/DetectHead）经递归钩子全覆盖
  - 两状态 bool 放私有段尾部（降 ODR 混链面）；`clear_pending_param_grads` 特意不清统计 pending；顺带存量修复：2D `[N,C]` 输入 `spatial=0` 整数除零
- **feat(nn) · ONNX BN running 多 BN 持久化**（`checkpoint_io.cpp`）：
  - 新命名 `op_{i}_bn_{k}_running_mean/_var`（k=`collect_bn_in_tree` DFS 首次命中序，save/load 共用同一函数钉死序号）；树内 n≥1 全套写出——顶层 BN / conv_bn_silu / **C2f·SPPF 多 BN** 一并覆盖
  - load 纯增量三级语义：新名优先（缺 k/越界/无 BN 防御报错，长度校验用各内部 BN 自身 gamma）→ 旧名 `op_{i}_running_*` 只读回兼容（n=1 回填/n>1 报错）→ 两缺静默（与 HEAD 逐位同，官方 yolov8n 零影响）；param 回填循环/格式嗅探/JSON·YAML 分支零触碰
- **feat(nn) · 训练侧验证切 eval 口径**（`dag_trainer.cpp`）：
  - `eval_training_guard`（RAII）套 `evaluate_loss` / `run_inference_vis_`：进验证全算子 `set_training(false)`（running 统计=生产推理口径），析构恢复 true；`inference_mode_`（no_grad）职责不变；训练前向路径零触碰（FNV 金标原值）
  - 注释登记暖机效应：小数据集 running 以 momentum=0.1 洗掉 0/1 初值需数十轮，早期 epoch val 数字仍可能偏怪——BN 标准语义、随训练收敛、不加开关（YAGNI）
- **test**：`test_checkpoint` 15→18（CBS 往返/C2f 4-BN 正向往返/旧名回兼容/旧名+多 BN 报错/缺 k 报错/两缺静默；tear_down 清理 `tmp_ckpt*`）；`test_gpu_batch_norm` +4（手工 EMA 金标 + 批 epilogue 三步模拟，GL/DX12 双后端真跑）；`test_dag_trainer` +1 守卫断言（`seq=FTFT eval_fwd=4 train_fwd=16`）；`test_bn_op` 存量三债修复（GLEW 补链 + 2D 除零 + `backward_gradients` 期望 sum→mean 对齐官方 BN）

### 🔄 Changed

- `save_onnx` 顶层 BN 旧名写入改为新名 `op_{i}_bn_{0}_running_*`（旧名仅 load 只读兼容）
- `train_eval_diff` 探针：val 窗口按「改前/改后双基线 + ±0.9 + 归因注释」重标（10-05 先例）；修正「生产评估从不 set_training(false)」失真叙述

### 📊 验证

- 金标不移动：`test_batch_grad_scale` 4/4（FNV `0xf14b8c5450fc0b08` 原值）、`test_yolov8_e2e` 6/6——train 模式前向数值逐位不变的实证
- 全量回归（Release 亲跑，两轮质量门独立复跑一致）：test_checkpoint 18/18、test_gpu_batch_norm 9/9（GL+DX12 EMA 对手工金标 diff=0）、test_bn_op 6/6、test_conv_bn_silu_fusion 3/3、test_dag_trainer 11/11、test_yolov8_e2e 6/6、test_onnx 4/4（官方资产）
- val_loss 口径切换曲线形状（te_diff 探针 12 点留档）：改前起伏无序（26→22→回弹→21），改后 e15 峰后单调收敛 ~22.7——「running 暖机 + eval 同口径」的标准 BN val 形状
- **用户真机验收**：重编译重训后导出推理「泛化了，没有杂框，位置大小都对，conf 0.33~0.66」——推理侧与训练侧首次同口径诚实输出

### 📌 挂账 / 注意

- **已训旧模型不可救**：其 running 全程 0/1（修复前训练），须重训才能获得有效统计
- 小数据集早期 val 偏怪属暖机（momentum=0.1），看中后期 val 点
- P2-2：`finish_pending_param_grads` 的 ready 依赖调用方真执行 collect→下载→finish 顺序（注释已钉，新调用方须守约）
- CQGLW 软目标 conf 天花板审查（0.33~0.66 = 校准到 `t=soft×w`）——用户自办；相关文件地图已交付
- 工作树并行混有 engine r2 / async_inference / 用户新改 CMakeLists/Variables.cmake/train_yolov8.cpp——提交按文件归属切分；头文件类布局变更两轮，发布前须整库重编

## [Unreleased] - 2026-10-18（未 GPU 化算子常驻反向全线补齐 + 缺口补全 + demo 混合精度开关）

> 本段汇总「找出未 gpu 化的算子 → 按优先级逐个补 GPU 常驻（gpu 能力对齐 CPU）」全任务：R1 Activation → R2 Dense → R3 ChannelSlice → R4 Concat（含 trainer 多输出接线）→ R5 ElementwiseAdd → R6 LayoutAdaptor → R7 DetectHead → R8 Attention 全链；R-Q 综合质量轮（全链路接线 + fp16/32 混合态审计）；缺口补全 T2 Layout fp16 变体 / T3 Detect 4 尺度 / T4 Attention fp16+dropout GPU。每轮均走「实现者→质量门→（修复轮）→复审」流程。收尾：run_yolov8 终端 UI 混合精度开关（缺省开启）。

### ✨ Added

- **feat(ai/nn) · 单输入算子 GPU 常驻反向 `backward_gpu_tensor`**（R1/R2/R3/R6/R8）：
  - **R1 Activation**（relu/sigmoid/leaky_relu/tanh）：五守卫链 + `sync_cpu_backward_cache_from_gpu`（对齐 silu 四步）+ `backward_gpu_impl` 薄包装（核代码唯一于张量通道）；修旧通道「cached_input_ 空仍上传空镜像→垃圾计算」
  - **R2 Dense**：常驻反向（ensure_params_on_gpu 零重传 + dW/db 恒 fp32 pending + dX 不下载）+ 薄包装；对齐 Conv2d pending 生命周期
  - **R3 ChannelSlice**：对向 push 互换复用前向 shader（`[1]=grad宽/[2]=cached_src/[4]=dst_off/[5]=src_off` 四槽互换），零新 shader；不依赖 gpu_input_cache_（forward_device 自实现、缓存恒空）
  - **R6 LayoutAdaptor**：对向 shader 复用（i2s 反向=seq_to_image 核）+ 守卫 4b（H/W≤0 拦 CPU seq→image 前向残留的除零 UB）+ GPU 前向写 shape-only 占位 `cached_input_`（修 CPU 回退 hard-fail P1）
  - **R8 Attention** 全链：9 kernel（QKV 复用 dense GEMM + scores/softmax/context + 反向 dA/dV/dS/dQ/dK/scatter）+ 4 参数 pending + sync 重建中间缓存；QKV 布局 `[q|k|v]` 三段 E、scale 仅 dS 处乘一次
- **feat(ai/nn) · 多输入算子 GPU 常驻多输出反向 `backward_gpu_multi_tensor`**（R4/R5/R7 + trainer 接线）：
  - **基类新虚接口** `GpuOperator::backward_gpu_multi_tensor`（默认 unavailable→回退 CPU backward_multi）
  - **R4 Concat**：四反向 shader（assemble 精确逆 + fp16 原子半字）+ trainer `bwd_gpu_multi` 块（梯度解析①②/写回三态/`store_gpu_authoritative` X1 成对/`gpu_multi_done` 单闸防双重累加/失败 clear_pending）+ 新归因键 `bwd_gpu_multi`
  - **R5 ElementwiseAdd**：零 dispatch 共享缓冲（`share_buffer`×2）——GPU 侧梯度全函数式（add_gpu 分配新缓冲、shader 只读输入）安全性经独立 grep 论证
  - **R7 DetectHead**：`k_detect_disassemble` 四 shader（与 assemble 逐 token 逆、双射免预清零）+ BranchComposite 逆序链式反向 + 三阶段（拆分→ns 对链→add_gpu 求和）
- **feat(ai/nn) · 缺口补全**：
  - **T2 Layout fp16**：四 packed 变体 + pick_shader 接线（前/反向删 fp16 拒绝）——消除 layout 节点 fp16 轨驻留断裂
  - **T3 Detect 4 尺度**：disassemble 绑定面 8→9 头槽（u7/u8 补 cls3/reg3 + scale==3 分支），守卫 1..4，ns≤3 零行为变化
  - **T4 Attention fp16+dropout**：9 kernel fp16 packed 路线 A（累加全 float、写回 packed 原子）+ dense 复用 fp16 轴 + 训练态 dropout CPU 生成掩码（同 RNG 序列位级对拍）+ GPU mask_mul（前向 A_drop/反向 dA⊙mask）
- **feat(yolov8_demo) · run_yolov8 混合精度开关**（终端 UI，缺省开启）：
  - `RunAppConfig::mixed_precision=true`；配置菜单新增「混合精度 (Mixed Precision)」子菜单（开/关，与 train_yolov8 同款 interactive_menu）
  - `run_inference` 内 `compute::precision_scope` RAII 包住整个推理会话（含异步 worker）；CPU 设备 no-op 告警

### 🔄 Changed

- **refactor(ai/nn) · 旧通道薄包装化**：R1 Activation / R2 Dense 的 `backward_gpu_impl` 改为「上传 dy→调张量核→下载 dX」薄包装，核代码唯一实现于 `backward_gpu_tensor`
- **refactor(ai/nn) · R7 内联 dctx_scatter 迁命名 kernel**（`k_attn_bwd_dctx_scatter_*` 四变体）

### 📊 验证

- 每轮 `mylib_ai_neural_network` Release 构建 0 error；run_yolov8 链接产出含「Mixed Precision」字符串
- 质量门（11 轮）：R1 FAIL(P1 sync)→修复→PASS；R2 FAIL(手册 P1)→修复→PASS；R3/R5/R7/R8(代码)/T2/T3 首轮 PASS；R4 PASS+4×P2→修复→PASS；R6 FAIL(P0 H/W)→修复→PASS；R-Q PASS-with-notes(P1)→修复→PASS；T4 FAIL(手册§5.5)→一行修复
- R-Q 综合审计结论：trainer 单/多输入接线闭环、P2 混合态守卫齐全、参数梯度 fp32 铁律双处显式、OFF 轨 C1 零行为变化成立

### 📌 挂账 / 注意

- dV 在 dropout 下用纯 A（CPU/GPU 共享存量偏差，非本轮引入；如修须双侧同改）
- DetectHead forward 侧无 `n_scales>4` 拒绝（≥5 尺度 assemble 早退静默垃圾——既存前向缺口，反向已正确拒绝 >4）
- shader 手册 `layout_adaptor_shader.md` / `detect_assemble_shader.md` 未同步新增 fp16/disassemble 常量
- `test_attention_operator` 链接需 GLEW 补链（attention GPU 化引入 compute_context 符号，tests 按「用完即弃」口径未动）
- 工作树并行混有 engine r2 / async_inference / ONNX A+D 改动——提交按文件归属切分

## [Unreleased] - 2026-10-18（异步推理流水线）

> 本段汇总 YOLOv8 实时推理 demo 的**异步重叠流水线**：单 worker 串行 `predict` + 有界输入队列（深度 2、DropOldest），采集/letterbox/绘制与推理重叠。实现→质量门 FAIL（P0 结果/帧永久错配 + P1 渲染节流）→修复轮（frame_id 对齐）→复审 PASS→真机「框被刷没了」回归（提交侧过度清 pending）→按用户裁定改为**最新框表模式**（不做帧配对，框滞后约一个推理周期换流畅显示）。训练器推理侧零接触。

### ✨ Added

- **feat(ai/nn) · `AsyncInferenceEngine`**（`include/AI/neural_network/inference/async_inference_engine.h` + `src/.../async_inference_engine.cpp`）：
  - 接管已构建完成的 `InferenceEngine`（所有权移交），专用工作线程串行执行 `predict`（`TensorRouter` 裸 map 无锁，禁止并发）
  - 输入侧有界 FIFO（默认深度 2，队满丢最旧 DropOldest）：吸收推理耗时抖动；`submit(Tensor, frame_id=0)` 返回丢弃数
  - 结果槽单槽最新覆盖 + `AsyncResult{result, frame_id}` 包装（不改公共 `InferenceResult`）；`try_take_result`/`wait_take_result`
  - `update_postprocess_config` 帧间热更新（pending 快照，worker 帧前应用）；`stats()` 原子计数；`stop()` 幂等
  - worker 内 `predict` try/catch 兜底（异常转 `ok=false`，防 terminate）
  - GL 线程亲和：worker 启动时 `compute_context::make_current_on_thread()` 切绑
- **feat(rhi) · `context::make_current_on_thread()` 虚接口**（`include/rhi/context.h` 默认 `return true` 纯加法；`gl_context.h` override `glfwMakeContextCurrent`；`compute_context.h` 转发）——跨线程消费 GL 上下文的最小公有面
- **fix(rhi) · `backend_registry.h` 补 `#include <vector>`**（此前靠传递包含掩盖）

### 🔄 Changed

- **refactor(yolov8_demo) · `run_yolov8.cpp` 推理循环改异步最新框表模式**：
  - 引擎 `unique_ptr` 移交 `AsyncInferenceEngine`；主循环 letterbox → `submit` → `try_take_result` 覆盖 `last_detections` → 每迭代在**当前帧**上绘制 → `imshow`（画面永不因等待推理冻结）
  - 语义：成功空结果立刻清框（诚实）；失败结果保留上一份框表；固定分辨率下 letterbox meta 每帧相同，归一化框用当前 meta 映射
  - 中间版本曾用 `pending_frames` + frame_id 逐帧配对（绘制在配对原帧上）——持续过载下提交侧过度清 pending 导致结果永远对不上 front、检测框永画不上；按用户裁定删除配对，接受框滞后 ~40ms 换流畅

### 📊 验证

- `run_yolov8.exe` Release 构建 0 error（多轮）
- 质量门：初审 FAIL（P0 配对错位 + P1 渲染节流）→ 修复轮 → 复审 PASS（id 链闭合、锁/回归全过）
- 用户真机验收：「效果很好」（最新框表模式）
- 硬约束核验：`InferenceEngine`/`dag_trainer`/`evaluate_loss`/`run_inference_vis_` 零改动；RHI 虚方法纯加法

### 📌 挂账 / 注意

- `submit` 的 `frame_id`/`AsyncResult` 保留（引擎 API 完整），demo 最新框表模式不消费——后续若做「框钉帧」显示可直接启用
- 吞吐硬上限：推理 ≥40ms vs 采集 33ms 时输入队列稳态满、DropOldest 持续丢帧——预期语义，降推理耗时或降采集 fps 才能消
- 相机层覆盖式缓存（`CameraBase` 后台线程）本身也丢中间帧，与本改动无关
- 质量门 P2 残留（最新框表模式下已不适用）：`dropped>0` 时 pending 弹出过宽——配对删除后该路径不存在

## [Unreleased] - 2026-10-18（游戏引擎 r2 上下文宿主层）

> 本段汇总游戏引擎基建 **r2「rhi 上下文宿主层」**（未提交，r1 世界坐标层之后第二轮）：物理上下文池 + 逻辑上下文引用计数 + rhi 工厂透明接入——现有上下文接口签名零变化，外部调用一行不改即享宿主红利；spike 实测固化共享模型。r3（ui 画布承接通路）、r4（runtime 接线与文档收尾）仍待实施（后注：r3 已于 2026-10-19、r4 已于 2026-10-20 先后完成，见对应条目——游戏引擎基建 r1–r4 全阶段收口）。

### ✨ Added

- **feat(engine/core) · 上下文宿主 `contextHost`**（`include/engine/core/context_host.h` + `src/engine/context_host.cpp`，新静态库 target `mylib_engine`）：
  - **物理上下文池**：GL 同适配器 share group（组内纹理/程序/缓冲共享）、DX12 按适配器 LUID 归并单 device（判据 `GetAdapterLuid`）——多逻辑上下文共享一份物理 GPU 资源
  - **逻辑上下文引用计数**：物理条目在最后一个逻辑上下文 shutdown/析构时才销毁，乱序析构不悬空（`m_joined`/`m_physical_id` 原子化）
  - **GL 线程独占纪律**：绑定线程登记，他线程抢占返回 false 并累计 `gl_thread_violation_count`（不静默窃取），`release_gl_claim` 显式交接
  - **coexist 共存告警**：宿主激活期观测到未走宿主的 GL 上下文即计数 + WAR（`coexist_warning_count`，只观测不阻断）
- **feat(rhi) · 透明接入钩子（纯新增，现有上下文接口签名零变化）**：`include/rhi/context.h` 纯新增 `context_provider` 槽（`atomic<shared_ptr>` 快照，质量门 P1-①）+ `context_factory::create` 4 行空判分支——槽未激活 = 旧路径逐位一致；宿主不接管的后端回退 registry；调用方一行不改。**回滚开关**：`MYLIB_RHI_CONTEXT_HOST=0/off/false/no` 拒绝激活（部署级回滚）+ `deactivate()` 运行时回滚（已创建上下文不受影响）
- **test(engine) · 三测试目标**：`test_coordinate` 12 用例 + `test_context_spike` 5 实测探针 + `test_context_host` 9 用例

### 📊 验证

- ctest `tests/engine` 3/3 全过（坐标 12 + spike 5 + 宿主 9，宿主含槽并发回归、宿主提交通道压测、回滚两态、DX12 双交换链防御）；rhi 冒烟 `test_rhi_register_fallback` / `test_rhi_opengl` 通过；质量门 PASS-with-fixes 已修（槽原子化、glfwTerminate 共存路径防御与告警、失败路径悬空停放方案、`m_joined`/`m_physical_id` 原子化）

## [Unreleased] - 2026-10-17（T7 DX12 池 LRU）

> 本段汇总 GPU 负载与显存优化序列 **T7：DX12 缓冲池 2 幂分桶 + LRU 驻留上限 + OOM 跨桶救援**（用户授权高优先级立修：n 系列模型训练显存贴边崩溃）。实现→质量门 FAIL（P0 OOM 同桶 no-op、P1 跨调度器悬垂）→修复轮→复审 PASS。未与 ONNX A+D / 算子并行改动混提。

### ✨ Added

- **feat(rhi/dx12) · T7 DX12 缓冲池驻留上限 + LRU + OOM 救援**（`include/rhi/directx12/dx12_staging_buffer.h`）：
  - **2 幂分桶**：`bucket_key` 最小 1KB，同 GL 口径；替换旧「精确尺寸 4 字节对齐」——高形状多样性下同桶复用，治唯一尺寸堆积
  - **LRU 驻留预算**：默认 `k_bucket_vram_budget=64MB/桶`（`set_bucket_vram_budget` 可调）、`max_resident = max(2, budget/key)`；`m_use_seq`/`m_last_use` 在复用/新建/归还三处 `touch`；`retire_until` 超 cap 物理 delete 最久未用 free（device 缓冲无 `release_storage` 语义，析构释放 ID3D12Resource）；pending 永不驱逐
  - **空闲对象总数上限** `k_max_total_free=2048`，超限走 `evict_global_lru` 跨桶补驱逐
  - **OOM 跨桶救援**：新建失败 → `emergency_evict_bucket` 按全局 LRU 清**全部桶** free 至释放≥请求桶大小 → 重试一次 → 仍失败返回空 buffer（不抛穿公共 API）；`delete_free_at` 为池内唯一物理 delete 收敛点
  - **拷贝夹取 P0**：`copy_from_upload`/`copy_to_readback` 拷贝范围 `min(m_size, 外部暂存 Width)`——2 幂放大 DEFAULT 后，512 对齐暂存按逻辑 size 分配时旧 `CopyBufferRegion(num=m_size)` 源越界 → DEVICE_REMOVED
  - **stats** 追加 `evicted=N`
- **feat(rhi) · 池纪元 generation 入描述符缓存**（`buffer_pool.h` 非虚 `generation()` + `compute_shader.h` 第 4 回调）：物理 delete 推进纪元；指纹混入 + `key_matches` 比对；共池双调度器任一端驱逐后另一端 miss 重建（防同址假命中绑悬垂 VA）；6 处 `set_pool_linkage` 接线（forward/backward/NN compute_context/gpu_backend GL+DX12/test）；GL 池恒 0 零行为变化
- **test · `test_dx12_buffer_pool` 7 用例**：既有 4 + `power_of_two_bucket_sharing` / `lru_evict_over_budget` / `oom_rescue_evicts_free`（真跨桶）

### 📊 验证

- `test_dx12_buffer_pool` **7/7**（RTX 5060 真机）
- `test_gpu_c2f` **28/28**（GL+DX12，含 1536B 非 2 幂逻辑尺寸=夹取 e2e 探针）
- `test_gl_command_batch --dx12` **7/8**（唯一失败=`batch_release_reacquire` 预存，非 T7）
- FORCE/SKIP 描述符缓存反证链在纪元键下仍成立
- DX12 30 轮 benchmark 末轮 loss **5.3660 = T6 锚 5.366019** 逐位（数值零回归）
- 质量门：首轮 FAIL（P0 OOM 同桶 no-op、P1 悬垂窗口）→修复轮→复审 **PASS**

### 📌 挂账 / 注意

- `emergency_evict_bucket` 函数名仍带 `_bucket`，语义已是跨桶全局 LRU（命名陈旧，可选改名）
- 新增 `set_pool_linkage` 调用方**必须传第 4 回调** `pool->generation()`，漏接=该端恒 0（失去跨池防线但不崩溃）
- 后续任何给池加尺寸放大/销毁路径的改动须复查 `copy_from_upload`/`copy_to_readback` 夹取与 `delete_free_at` 收敛点

## [Unreleased] - 2026-10-17（fp16 收口）

> 本段汇总 fp16/fp32 混合精度 **P5 性能验收 + P6 阶段 B（路线 B 原生 half 计算）R1–R3**。上游：方案书 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`；P0–P4 见 2026-10-12~15 段与交接文档。每轮「实现者→质量门」子代理流程，最终全 PASS。

### ✨ Added

- **feat(rhi) · P6-R1 基建**：`include/rhi/fp16_env.h`（`RHI_FP16_LEGACY_FP32` env + 进程内可变全局、native 可用性缓存位与惰性探测钩子）；`dx12_shader.h` DXC 编译分支（name 含 `_fp16_native` ⇒ cs_6_2 `-enable-16bit-types`，LoadLibrary 三段搜索 dxcompiler/dxil，失败响亮抛错不静默回 fxc）；`Platform.cmake` dxcompiler 链接声明；`tests/rhi/test_rhi_fp16_ext_probe` 扩展矩阵探针。真机矩阵（RTX 5060）：`GL_NV_gpu_shader5=1`、EXT_float16/AMD=0、DXC available=1
- **feat(nn/gpu) · P6-R2 原生 half 计算变体（half 乘 + float 累加，C4）**：conv2d 直接核 forward / im2col+GEMM / dense forward 共 7 份 `_fp16_native` 着色器（GLSL `GL_NV_gpu_shader5` + HLSL `float16_t`）；存储仍 packed half 与路线 A 同构；调用点接线 `conv2d_operator`/`dense_operator`；DX12 **DXIL 容器反射 fallback**（`dx12_pipeline.h`，D3DReflect 不支持 DXIL 实测 E_INVALIDARG）；`debug::test` runner `std::exception` 分支补 `tear_down()`（修夹具异常泄漏 compute_context）
- **feat(nn/gpu) · pick_shader native 轴**：`fp16_select.h` 四参 `native_glsl/native_hlsl` 缺省 nullptr；门 = 源非空 ∧ 非 LEGACY ∧ 后端可用 ⇒ name=`base+"_fp16_native"`，否则回路线 A `_fp16`；`fp16=false` 短路在前（OFF 轨零探测零波及）
- **test · P6-R3 三臂性能 A/B**：`test_fp16_perf_ab` 扩 OFF/路线A（LEGACY pin）/路线B（native）同进程交错；报告 `p6_perf_ab_dx12.md`

### 📊 验收数字（DX12 / RTX 5060 / apple batch8 / reps=2）

- **e2e 三闸（native 路径，ε 未动）**：ⓐ max_rel=0.143 < ε₁=0.539；ⓑ cum=0.027 < ε₂=0.157；ⓒ N/A；地板 D0=0；比路线 A 校准值余量更大
- **三臂性能**：显存 OFF 6814→A/B 3430 MB（**−49.7%**）；IO/步 623→316 MB（**−49.3%**）；步耗时 6.00→5.90（A）→**5.45 s**（B，vs A **−7.6%**、vs OFF **−9.2%**）；`t4_dh_branch_bwd` B vs A **−21.3%**、`bwd_gpu_core` −6.0%
- **距 1.6s 仍差 ~3.45s**：用户任务管理器取证（3D 尖峰+长间隙、瞬时利用率 1%、专用显存 4.1GB 平台）证实瓶颈=**CPU 反向段/等待**，非 GPU 算力；下一段主路=detect_head 反向 GPU 化或 CPU/GPU 流水重叠（已派生会话，不在本段实施）
- **OFF 轨**：`test_fp16_ops` 33/33（28 既有+native 对拍 5）、`test_gpu_c2f` 28/28（ON 臂 LEGACY pin 回路线 A，c2f param 对 native 前向 +25% 敏感已归因）、`test_batch_grad_scale` 4/4 + FNV `0xf14b8c5450fc0b08`；LEGACY 位级反证 5 臂 mismatch=0
- **P5 路线 A 验收**：用户裁决通过（显存 −49.7% / IO −49.3% / 步耗时 ≈持平属预期）；权威报告备份 `p5_perf_ab_dx12_final_reps2_20261015.md`

### 📌 挂账

- c2f（复合算子）native 全链包络待 §9.2② 标定（现测试 pin 路线 A；生产/demo 默认 native 已由 e2e 三闸把关）
- GL EXT_float16/AMD 变体后补；Radeon 610M 臂未实测（预期降级路线 A）
- dense DX12 仍排除（GLSL 翻译不识 NV 扩展，既有口径）；`mylib_link_directx` 零调用死代码（DXC 运行时靠三级 LoadLibrary）

## [Unreleased] - 2026-10-17（engine）

> 本段汇总游戏引擎基建 r1「世界坐标层」（未提交，游戏引擎大前期基建 r1/r4 中的第一轮）。r2=引擎 rhi 上下文宿主层、r3=ui 画布承接通路、r4=runtime 接线与文档收尾，方案均已批准、尚未实施（后注：r2 于 2026-10-18、r3 于 2026-10-19、r4 于 2026-10-20 先后完成，见对应条目——游戏引擎基建 r1–r4 全阶段收口）。

### ✨ Added

- **feat(engine/core) · 游戏引擎基建 r1「世界坐标层」（`include/engine/core/coordinate.h`，namespace `engine::core`，未提交）**：
  - **权威坐标约定**（全引擎唯一口径）：右手系、+Y 上、+Z 朝屏幕外（相机默认 -Z）、单位米、右手定则、欧拉角 YXZ 内禀顺序
  - **数学库（手写，无全局 GLM 宏）**：`clip_space{opengl,directx12}` 手写 perspective/ortho（GL 深度 -1→1 / DX12 0→1）、`look_at`、`euler_yxz_to_matrix`、`unproject` / `unproject_screen` / `screen_to_ray` 系列
  - **测试**：新增 `tests/engine/`（`test_coordinate.cpp` 12 用例全过 + CMakeLists，glm 缺失时 WARNING 跳过），`tests/CMakeLists.txt` +1 行挂载
  - **已知偏差**：`rhi/scene/transform_node.h` 的 `set_rotation_euler` 用反向 yaw（游戏惯例），与右手定则相反——r1 未改 rhi，留待后续适配层处理

## [Unreleased] - 2026-10-16

> 本段汇总「GPU 负载与显存优化任务序列」T1–T6 全流程（基线→归因→优化→评估→闭环）与 ONNX 保存格式审查。8 笔提交（`e5aae40a` 基线 checkpoint → `0e43793b` T1 探针 → `534ad53b` T2-D 归因 → `34fd1bc0` T2-A 延迟等待 → `c4c7bead` T3 选型 → `3aaf7de7` T3-R0.5 → `a51f946a`/`ec76551b`/`ebece03a` T4 三轮 → `8428ca52` T5 → `baa585fe` T6）。每轮均经「实现者→质量门（→修复轮）」子代理流程；loss 位级等价锚（GL 5.233958 / DX12 5.366019，30 轮逐位）贯穿全程。档案：`docs/compose/plans/2026-10-15-gpu-load-vram-baseline.md`。

### ✨ Added

- **feat(nn/train) · T1 显存水位探针三件套**：`TrainConfig::on_epoch_end` 观测钩子（缺省 nullptr 零语义）+ `compute_context::buffer_pool()` 访问器 + `tests/ai/neural_network/test_vram_pool_baseline`（GL/DX12 各 30 轮逐 epoch 打 `[vram-baseline]` 行：水位/池统计/分段/fence/权传计数）
- **feat(nn/train) · T2-D 未计时段归因（黑箱 61.9%/67.8%→0.1%）**：11 个独占口径分段键（`fwd_overhead`/`bwd_cpu_compute`/`bwd_old_channel` 等，旧 7 键位置零移动）+ 探针 `[vram-attr]` remainder 收口行；主去向锁定 `bwd_cpu_compute`（CPU 反向 18-19s/30 轮）
- **feat(rhi) · T2-A 批延迟等待基建**：`end_batch_submit_deferred()`/`wait_deferred(token)` 双后端真延迟（DX12 按 fence 值精确等待 + GL glFenceSync/glClientWaitSync），旧 `end_batch_submit` 语义逐位不变；`tests/rhi/test_rhi_deferred_submit` 3 用例双后端绿；修复轮加固 GL 超时重试契约（成功才消费句柄）
- **perf(rhi/opengl) · T3-R0.5 多缓冲读回批量化**：GL 未覆写 `download_buffers_from_gpu` 致静默退化基类逐缓冲 glFinish；新增覆写（循环前一次 barrier+glFinish）⇒ `grad_epilogue` 517→267ms（−48%）
- **perf(nn/ops) · T4 detect_head 反向 6 链线程池并行**：R0 按算子分桶（detect_head 占桶 99%≈35% 总墙钟）→ R1 内部四阶段打点（branch_bwd 占 99.5%、6 链独立、GEMM 单线程无超订阅）→ R2 三段式并行（串行 split → `submit×6`+`task_token::get` 屏障 → 逐尺度串行 sum 原序装配）；**branch_bwd GL/DX12 各 −60%**，30 轮 loss 逐位全等，兜底=链数≤1/池未初始化/TLS 重入走原串行
- **feat(runtime) · thread_pool submit 加固**：入队后扩容段 try/catch 降级（线程创建失败回滚计数、仅 _war 不外抛）——防按 submitted 计数收割的调用方漏孤儿任务（T4 质量门查获，`submit_lightweight` 同构）
- **feat(rhi/nn) · T5 批尾与拆批归因仪器**：`rhi::fence_wait_us/ms(kind)` 按 batch_tail/transfer/other 计耗时（次数口径零改动）+ `split_<site>` 站点计时 + `[t5r0-attr]/[t5r0-fence]` 收口行
- **feat(nn/train) · T6 周期事件四细键 + `test_epoch_event_cost`**：`epoch_ckpt_save/val/best_export/vis` 嵌套键；事件强制全开实测 2.3–2.8s/轮（**JSON 检查点 97.62MiB/文件为单项病灶**，ckpt_total 3.07GB/30 轮）；batch 摊薄曲线（ms/样本：GL 851→727@bs2→716@bs4；DX12 842→682→597）

### 🔍 Audited

- **审查 · ONNX 保存格式（用户命题「顺序展开无 DAG 信息」）**：定性为真——① 图线性链（input[0] 恒前序输出、concat/detect 父边丢失、**真 DAG 边=0**、零 attribute，字节级实证）；② NetworkConfig 不可从 ONNX 推导（三种检查点格式均只存权重，外部 `_config.json` 是唯一结构载体）；标准的是格式不是图保真。推荐 **方案 A（`mylib_config` 键入 metadata_props，仓内 `yolov8_onnx_io` 已有先例，体积 ~1%）+ D（附带修多输入父边）**，B（graph 全承载）/C（容器）不推荐。报告：`docs/compose/plans/2026-10-16-onnx-save-format-audit.md`

### 📊 验证

- 全程 loss 位级锚：GL `28.884293→5.233958` / DX12 `→5.366019`（30 行 avg_loss 逐位比对，R1→R2→T5→T6 均 0 diff）；fence_wait_batch_tail=368、weight_reupload=3600、remainder≈0.1% 恒等
- 关键回归：test_dag_trainer 9/9、test_gpu_detect_head 10/10、test_gl_command_batch 双后端 7/8（batch_release_reacquire 预存）、test_rhi_deferred_submit 3/3、test_vram_pool_baseline 4/4、test_epoch_event_cost 4/4、test_thread_pool_lightweight 6/6

### 📌 闭环裁定

- T7–T12（DX12 池上限/权重复用/步末释放激活/预算生效/低风险回收/验收对比跑）经用户裁定**归档挂账**（后续为长跑与稳定优化向，加速收益有限），方案全量入基线档案；T13（真流水）/T16（detect 反向 GPU 化）维持 blocked 待立项
- 配置层建议（不改码）：检查点只导 onnx 或降频（消 ~60% 导出耗时）；val_interval≥5；batch 甜点 GL=bs2、DX12 可试 bs4（BN 语义变化需另验收敛）
- 环境规则入项目记忆：GPU 偏好**禁止永久写注册表**（临时写→跑→finally 删）；GPU 墙钟对比先核对日志「渲染器」行（ICD 随活动显示漂移）

## [Unreleased] - 2026-10-14

### ✨ Added

- **feat(rhi/opengl) · GL 上下文创建失败诊断增强（GLFW 错误回调 + 虚拟屏提示）**：
  - 背景：远程控制（UU远程等）会话中，活动桌面切到虚拟显示适配器（无 OpenGL ICD），`glfwCreateWindow` 静默返回 null，日志仅有「创建GLFW窗口失败」无法定位
  - `gl_context.h` 新增 `glfw_error_callback`（记录最后错误码与描述），在 `glfwInit` 前注册，窗口创建失败时输出完整 GLFW 错误
  - 当错误码为 `GLFW_API_UNAVAILABLE`(65542)/`GLFW_PLATFORM_UNAVAILABLE`(65550) 时，额外输出「如为虚拟屏，请切换至物理显示器使用」提示
  - 仅新增诊断日志，真空跑/回退行为零改动；DX12 实测不受影响（D3D12CreateDevice 与桌面适配器无关，含 WARP 兜底），无需同款提示
- **feat(ai/neural_network) · 推理/数据/模型管理五项补强（r1）**：
  - **A-DAG 权重加载**：`InferenceEngine::load()` 新增 DAG 分支——`dag_state_` 存在时 `CheckpointIO::load_into(path, dag->operators)`（DAG 检查点可加载），线性链行为不变；`save()` 仍仅线性链（注释已澄清）
  - **D-letterbox 公共化**：新增 `include/AI/neural_network/data/letterbox.h` + `src/AI/neural_network/data/letterbox.cpp`，导出 `letterbox_bgr_to_nchw(bgr, w, h, img_size, letterbox_meta&)`（与原 DetectDataset 私有实现逐位一致）与逆变换 `unletterbox`/`map_box_back`；`DetectDataset::load_and_letterbox` 改为复用之；`src/AI/neural_network/CMakeLists.txt` 显式列表追加 `data/letterbox.cpp`
  - **E-类别标签**：`DetectDataset::class_names()` 访问器（NDJSON/COCO 两路、稠密 id 对齐）+ `Dataset` 基类虚函数默认空表；`examples/yolov8_demo/train_yolov8.cpp` 训练启动后把类别名写 `checkpoint_dir/class_name.txt`（逐行、id 升序）；`ModelManager::load_class_names(model_name)` 加载侧读取，缺文件回退空表→调用方显示 `cls<id>` 数值
  - **F-模型扫描**：`ModelManager::list_models()` 识别 `<name>_best.onnx`/`_final.onnx`（json/bin 同理），优先级 **_best > 无后缀 > _final**（path/file_size/file_name 体现）；新增 `resolve_model_file()`；`ModelInfo::file_name` 新字段
  - 质量门：test_checkpoint **9/9**、test_inference **17/17**
- **chore(runtime) · thread_pool 析构期日志抑制**：`suppress_log_` atomic 降低析构期日志噪音（已知 0xC0000005 未因此消除，已在 CONTEXT.md 挂账）
- **perf(cv/camera) · `CV::enumerate_cameras()` 相机探测提速**：
  - 背景：原实现逐索引 `cv::VideoCapture(index, CAP_ANY)` 串行探测且**漏调 `ensure_msmf_fast_open()`**（每个索引都走 MSMF 21s/设备级慢路径）；读帧未接 `cv::Exception`（流死掉时 terminate 崩进程）；单索引卡死会无限阻塞整个枚举
  - 探测前调用 `camera_backend::ensure_msmf_fast_open()`，消除 MSMF 慢路径
  - MF 预筛（`count_video_inputs_win_mf`，毫秒级、无句柄打开）数出系统视频输入设备数 n，探测上界收缩为 `min(max_probe, n+1)`（+1 余量防 MF/DSHOW 计数差异）——不存在的索引不再逐个走秒级枚举
  - 后端候选复用 `camera_backend::backend_candidates()`（Windows 下 DSHOW 优先数百 ms、CAP_ANY 兜底），探测**不再 set 分辨率**（避免流重协商，stereo 真机教训）
  - 单索引探测包 detach 线程 + shared promise 实现 3s 超时保险（`k_probe_timeout_ms`）——超时 `_war` 告警后跳过该索引；**禁用 `std::async`**（其 future 析构会阻塞等待任务完成，超时保护失效）
  - 构造/读帧全程接 `cv::Exception`，lambda 主体整体兜底 catch，杜绝异常逃逸出线程入口触发 `std::terminate`
  - 回滚开关 `CV::k_use_fast_probe`（非 constexpr，可运行时/调试器翻转，置 false 仅关闭 MF 预筛，其余安全增强仍生效）
  - 语义不变：接口签名、打开即记录、读不出帧仍记录并 `_war`、失败静默不刷屏、static 缓存 + mutex、`refresh` 强制重探，全部保留；`src/CV/CMakeLists.txt` WIN32 补链 `mfplat mfuuid mf`（`MFEnumDeviceSources` 在 `mf.lib`）
  - **真机验证**：用户实测「快多了」（原串行逐索引秒级探测 → 现毫秒级）

## [Unreleased] - 2026-10-12

> 本段汇总「ONNX 标准化收尾 + BN running 统计持久化 + YOLOv8 预设官方参数化」全流程：3 条已提交（`3a2321b9` 标准 ONNX 保存/加载、`c280f05d` test_onnx 真实模型校验、`0827d918` parse_from_file 宽路径）+ 两轮未提交改动（BN running stats 仅 ONNX 持久化；预设官方化/SMALL 改名/金标改绑）。R1/R2 各经「实现者→质量门→修复轮→复审」子代理流程，最终均 PASS。

### ✨ Added

- **feat(ai) · CheckpointIO ONNX 持久化 BN running 统计（仅 ONNX，JSON/YAML 分支零改动）**：
  - 背景：`BatchNormOperator` 的 `running_mean_/running_var_` 非 Parameter（parameters() 只含 gamma/beta），旧 ONNX 导出完全丢失推理统计 ⇒ 跨进程加载后 BN 用错统计、输出偏差（「学不动」嫌疑项之一）
  - `save_onnx` 对每个 BN 算子追加 `op_{i}_running_mean` / `op_{i}_running_var` initializer（dims={channels}、raw_data memcpy、**不挂节点 input**——不破坏 `input[k≥1]` 参数回填校验）
  - `load_onnx_into`：两者皆缺→静默跳过（旧 ONNX 兼容）；仅一个→serialization_error 中文报错；都在→元素数==channels 校验（取 gamma 长度）→ `set_running()` 回填，set 失败转 serialization_error 不吞
  - test_checkpoint 新增 3 用例（roundtrip 值比对 + input 未污染断言 / missing_skips 保默认 0/1 / partial_fails 错误码），**9/9 通过**；质量门 10 项清单 PASS
- **feat(ai/neural_network) · YOLOv8 预设官方参数化 + SMALL 改名，共享子串去重**：
  - `YOLOV8N_JSON` 改官方 Ultralytics yolov8n 参数：通道 [16,32,64,128,256]（原窄版 [4,8,16,32,64]）、c2f n 按 depth 0.33 折算 **[1,2,2,1]+[1,1,1,1]**（原 8×n=2，经仓内 `yolov8n.onnx` Conv 序列交叉验证；c2f n=1 无拦截已实跑）、detect in [64,128,256]；实测参数量 **2,457,507（nc=1）**（detect 头为本库浅版 2×1×1/尺度，非官方 6 层塔，故非宣传 3.2M）
  - `YOLOV8_SMALL_JSON` = 原内容原样保留（**215,331 分毫未差**），内部 name→"small"
  - **去重方案**：version+loss(8 键)+connections(42 条) 抽 `MYLIB_YOLOV8_SHARED_TAIL` 宏字面量，编译期相邻字面量拼接、定义即用即 `#undef`，类型保持 `inline constexpr char[]` ⇒ 全仓 35 处调用点零改动；键级 diff 核验**零丢失**（特殊配置 shortcut×8/reg_max=16/num_classes=auto/loss 全系数两版全保留）
  - demo `MODEL_PRESETS` 两行：`yolov8n`（官方 ~2.5M）+ `yolov8small`（~0.2M 最快）；选择逻辑按表泛化无写死索引；JSON 检查点加载走 `network_config_path` 分支绕过预设表，旧检查点不受影响
- **test · 金标改绑 SMALL + 预存红基线重采**：
  - `test_cqglw_taa_size_select_probe::size_select_fnv_golden_bs1` 与 `test_batch_grad_scale::bs1_golden_checksum` 的检测臂预设改绑 `YOLOV8_SMALL_JSON`（金标采集基线=窄通道=现 SMALL）
  - `test_batch_grad_scale` 金标 `0x7eef06dda455951e`（窄通道时代值，HEAD 起预存红）重采为 **`0xf14b8c5450fc0b08`**（seed=42 固定可复现，与 size_select 探针金标三方逐位一致）；mse 臂 `0x2d49d79615b0ae3d` 未动
  - `test_dag_trainer`/`test_yolov8_e2e` 按符号面补链口径补 `mylib_rhi_dx12`（2026-10-10 RHI 宏遗留 LNK2001 既知问题，非功能改动）

### 🔧 Fixed

- **fix(parser) · parse_from_file 改 file 模块宽路径（`0827d918`）**：MSVC 窄字符 ifstream 按本机 ANSI 页（ACP=936）解释 UTF-8 中文路径致 `E:/文档/...` 打开失败；改 `mylib::file::read_bytes(sf::u8path)` 宽路径读取（UTF-8 转换 try/catch 防非法字节路径崩溃），parser CMake `DEPENDS file`（file→message 无环）。test_onnx 4/4（含真实 yolov8n 用例）

### 📊 验证

- 测试矩阵：test_checkpoint 9/9、test_onnx 4/4（262 节点/127 initializer/DFL=0..15 锚点/拓扑前向完整）、test_yolov8_config 8/8、test_yolov8_e2e 6/6、test_dag_trainer 8/8、test_cqglw_taa_size_select_probe 9/9、test_batch_grad_scale 4/4（金标两次复跑同值）
- 质量门：R1 PASS（10 项，1 非阻塞建议）；R2 FAIL（1 项 test_batch_grad_scale 漏改绑）→ 修复轮 → 复审 PASS

## [Unreleased] - 2026-10-11

> 本段汇总 YOLOv8 多图泛化排查「尺寸因子压入 CQGLW_TAA 选样键」全流程（R0 候选池取证 → R1 `size_select_gamma` 实现，提交 `43237790`）+ 后续性能/复用取证（零代码改动）。两轮「实现者→质量门」子代理流程全过（R0 质量门 PASS 零 P0/P1；R1 质量门 10 项清单 PASS 零 P0/P1）。

### ✨ Added

- **feat(ai) · R0 候选池面积比零成本探针（`test_cqglw_taa_cand_pool_probe`，2 用例，只读零行为改动）**：
  - 回答「密集小 GT 候选池里是否存在面积比合理的锚」——三臂合成 pred（pathological/mixed/ideal，各 8400 真实 stride 锚心 × apple 密集图 25 GT）+ **三臂 × 阶段A/B 复刻 vs 真实 `assign()` 逐锚 owner 位级交叉核对（6 组硬断言零失配）**
  - 结论 **VERDICT=partial/yes/yes**：候选池成员资格 S1(center-in-GT ∧ IoU>0 ∧ min_pos_iou) **完全不看尺寸**，选样键只作用于 S4 Top-K 排序；键乘子设计 topk 恒取满 min(13,|S3|) 不产生兜底饥饿链（75 行 fb=0）；病态臂下最小 GT（diag 40.8px）池 18 锚全 ratio=12、0 合理锚 ⇒ **4/5 小 GT 可修、最小 GT 归档模型/数据层**；γ=1.0 对 ratio≈4 池全灭 ⇒ 实验臂以 0.5 起步
  - 附带结构数字：该图 5 小 GT S1 锚心数 18/54/39/54/27；w_geo 是权重非筛选步骤（勘误任务书）
- **feat(ai) · R1 `size_select_gamma` 尺寸因子压入 CQGLW_TAA 选样键（提交 `43237790`，缺省 0 位级保旧）**：
  - **设计**：阶段A 选样键 `score_ema × f` / 阶段B `q_align × f`，`f=min(1,(gt_area/pred_area)^γ)`；order/iou 两 conflict 分支 × 阶段A/B 四象限全覆盖（`cqglw_taa_assigner.cpp` 键乘点 ~:468/:502）；**只改 S4 排序键、键乘子语义不改成员资格**（不碰 w_geo/soft/兜底/记忆/负样本/min_pos_iou/A2 λ/分配节拍）
  - `size_select_factor`（~:216-224）：abs 面积、退化框 f=1、`r≥1` 早返；γ<0/NaN 拒收保 0；γ=0 调用点守卫早退（零 pow、键表达式与改前逐字同式）
  - 配置通路：loss 白名单 23→**24 键**（19 分配器键）透传 + `k_map_only_keys` serialize 回环；presets **不预置**（缺省不配=0），实验臂经预设 JSON `loss.params` 加 `"size_select_gamma":0/0.5/1.0`
  - 新探针 `test_cqglw_taa_size_select_probe` **9 用例**：缺省/负值/NaN 守卫、γ=0 双臂位级互等 + FNV、阶段A/B 单调键序翻转、topk 可复现、兜底不变、serialize 逐字节回环、×min_pos_iou/×A2 交互烟雾
  - 验收：10 套件 **241 用例全绿**（targeted 54 / assigner 40 / dose 15 / assign_state 6 / cand_pool 2 / loss_targeted 38 / config 8 / yolov8_loss 34 / size_weighted 5 / 新探针 9）；γ=0 缺省位级保旧（FNV + assign 逐位）
- **test · CMake 符号面补链**：R0/R1 两轮共 8 个既有目标 + 2 个新探针按「RHI 全局存在性宏」口径仅 WIN32 补链 `mylib_rhi_dx12`（修 WHOLE_ARCHIVE opengl 缺 dx12 的存量 LNK2001；补链口径与 tests/rhi 一致，纯增行零行为变化）

### 🔍 Investigated

- **perf 诊断 · 键选复用 vs 重算（质量门取证，零代码改动）**：
  - `size_select_factor` 为**逐候选完全重算**（pred_area/gt_area 无跨 GT/跨候选复用、pow 每候选一次、r≥1 早返实测拦 25.4%）——但微基准（round-robin 交错协议）γ 臂差异 −1.1%~+0.9% 全在噪声内，γ>0 全开仅 assign 的 0.3~0.8%、γ=0 守卫 0.006%
  - **真实调用量**（apple train 实测）：候选池 mean 2984/assign（median 2607、max 8253）、batch=20 双重锁死（NumElements 24,576,000=20×3×640×640 + 「batch 26/26」行）⇒ 59,680 次 f/步 ⇒ **复用上界 ≤0.43ms/步 vs 300ms 缺口 ≤0.15%——救不回**；现状全树无配置启用 γ>0，复用收益=0
  - **复用机会逐成分判定**：`gt_area_j` hoist 到 j 循环头=唯一零风险纯赚项；`pred_area_i` 单独数组**负收益**（pred_boxes 每步新解码不可跨 assign 缓存；assign 内跨 GT 冗余仅 1.6%、63% 单 GT 图零冗余），唯一可行=与 step1 `compute_iou` 已算面积管道共享（口径 `abs(w)·abs(h)` vs `max(w·h,1e-9)` 需裁定）；`pow` 可按 γ∈{0.5,1.0} 特判 sqrt/min 全免；键基底与 sort 无冗余。**裁决：不动代码**
  - **3.9→4.2 s/step 速度回退取证**（CQGLW 心跳 + validation 目录时间戳双口径）：旧 exe 3.88–3.89 s/step（90 轮平稳）vs 新 exe（17:23 构建）4.13–4.20 s/step（稳定窗精确 21.0s/100assign）——配置全同（batch/数据集/后端/γ 均 0），**回退为跨 exe 阶跃、组内恒定**，三类日志事件同步均匀降 ~10%（放慢摊在整个步上）；两 exe 间生产提交仅 `f9e3907e`（RHI 注册显式化）+ `43237790`（R1）+ 2 docs ⇒ **与 size_select_factor 无关**，待二分定位
  - 教训：微基准须 round-robin 交错协议（分臂独立预热臂序/热漂移噪声达 ±18%，淹没 1% 级差异）

### ⚠️ 已知遗留

- **FNV 金标 `0x7eef06dda455951e` 预存失效（非 R1 引入，stash 双向取证）**：HEAD（未含 R1）detect_bs1 实测 `0xf14b8c5450fc0b08`（n=215331；mse 臂 `0x2d49d79615b0ae3d` 照常绿）——`test_batch_grad_scale` 自 2026-10-10 RHI 注册显式化起 LNK2001 不可构建、基线未复跑；补链后 `bs1_golden_checksum` 由「链接失败」变「运行红」，**基线归因/更新待独立裁决**；新探针 T3 已改断「双臂互等 + HEAD 实测值」并留取证注释
- **300ms/步速度回退根因未定位**：下一步=分别单独构建 `f9e3907e` 与 `43237790` 二分 A/B；建议给 `dag_trainer.cpp:1747` 批行耗时补落盘（现 `_inf` 不落盘，3.9/4.2 仅存在于控制台）取逐步级证据；**分段证据前不做任何 f 侧改造**
- 最小 GT（diag 40.8px）候选池 0 合理锚 ⇒ taa 层无解，归档「模型/数据层待办」（分辨率/增广/FPN）

### 🧪 Validated

- **实训 · zhizhiworkroom 纯小密 GT 数据集泛化正常（2026-10-11 晚，模型 `res/models/zhizhi`）**：
  - **数据集画像**：10 图（split train 8 / val 2）、138 框、单类；**GT/img mean 13.8（min 10 / max 17）= 密**；**全部 GT area=145px²、diag=17.1px，100% <50px = 纯小**（统一尺寸，比 apple 的「最小 GT 类」更极端——apple 小 GT 仅占 1.6% 且与大 GT 混杂）
  - **结果**：100 轮训练（20:49→20:53），best/final 双保存（`zhizhi_best.onnx`/`zhizhi_final.onnx`，DAGTrainer 两次保存语义正常产出）、每 10 轮 val 可视化（epoch_10…100，s8/s9 即两张未见图）齐全；PR 曲线低阈值段 **P≈0.92 / R≈0.74**，高阈值（≥0.64）段 **P=1.0 / R≈0.69**；**8 训练图 + 2 未见图泛化正常（用户目视判定）**
  - **对照意义**：apple 多图不泛化的「大框包全部」在**纯小密、无大 GT 混杂**的分布下未出现 ⇒ 佐证 apple 根因与**尺度混杂分布**强相关（大框候选/大 GT 同池竞争），而非「多图」本身或「小 GT 天然不可学」；与 R0 探针边界判断自洽（zhizhi 模型能输出合理小框 ⇒ 池内有合理锚 ⇒ taa 层选样有对象）
  - **取证限制（如实记录）**：本次训练的 `size_select_gamma` 实验臂配置**不可考**——配置经 `_inf` 只上控制台不落盘（已知缺陷），日志无痕；本条**不构成 R1 键的训练验收**（验收仍待带配置转储的对照跑）。速度回退二分不受影响（本跑 8 图/100 轮，无 s/it 对比价值）

## [Unreleased] - 2026-10-10

> 本段汇总 RHI 注册机制显式化改造（2026-10-10，未提交改动）。核心：后端注册从「静态自动注册对象的构造时机」收敛为「显式注册入口 + instance() 首用防御兜底」，根治静态注册实例被链接器剥离的已知事故。已过两轮质量门（第二轮 PASS：ODR 宏一致性、递归死锁、宏与目标存在条件一致性三项专项均 PASS）。

### ✨ Added

- **feat(rhi) · RHI 后端注册机制显式化（唯一显式入口 + 防御兜底 + 全局存在性宏，2026-10-10）**：
  - **唯一显式注册入口**：`rhi::force_register_all()`（`include/rhi/force_register_all.h`，签名不变）实现改为显式调用各后端注册纯函数 `opengl::register_backend()` / `directx12::register_backend()`（分别在 `src/rhi_opengl/gl_backend_register.cpp`、`src/rhi_dx12/dx12_backend_register.cpp`），**不再依赖静态自动注册对象的构造时机**（静态对象曾被链接器剥离——已知事故的根治）
  - **防御性兜底**：`backend_registry::instance()` 首用时调用新增的 `ensure_backends_registered()`（`include/rhi/backend_registry.h`），防御性补齐全部「本构建已包含后端」的注册——调用方忘记 `force_register_all` 也不会踩剥离空洞。三重并发保护（atomic 快路径 + thread_local 同线程重入放行 + mutex 跨线程串行 + RAII 异常复位）
  - **幂等**：`register_backend` 改 emplace——重复注册不重复插入、不告警刷屏，与防御路径可任意次序混用
  - **删除静态自动注册实例**：gl/dx12_backend_register.cpp 的静态实例、opengl_backend.h/dx12_backend.h 匿名 namespace 静态实例全部移除，「先调用后可用」语义统一；`force_register()` 保留为兼容转发（旧调用方如 tests/rhi 不受影响）；`backend_auto_register` 类保留但标 `@deprecated`
  - **全局存在性宏**：顶层 CMakeLists.txt 在 `add_subdirectory(src)` 前定义 `MYLIB_RHI_HAS_OPENGL`（OpenGL+GLEW 找到时）/ `MYLIB_RHI_HAS_DX12`（WIN32），与 src/rhi_opengl、src/rhi_dx12 目标存在条件严格一致。**宏=本构建是否包含该后端（非按目标传播，保证全部 TU 定义一致、无 ODR 分裂）**
  - **拓扑（防循环依赖，合库前保持）**：「声明在头（前向声明 register_backend）、实现随库（后端 .cpp）、最终 exe 解析」——mylib_rhi 不新增对后端库的 CMake 链接依赖
  - **符号面补链口径**：全局宏下，触达 `backend_registry::instance()` / `context_factory::create` 的 TU 会引用本构建全部已构建后端的 register_backend 符号 ⇒ 该 exe 须链接全部已构建后端。已补链：`tests/rhi/CMakeLists.txt`（统一 foreach 补链段）、`tests/cv/CMakeLists.txt`（stereo demo 补 dx12，原「不链 dx12」注释已更新）
  - **双口径（验收二选一的裁定）**：**兜底方案**——链了已构建后端即注册可用（新测试 `tests/rhi/test_rhi_register_fallback.cpp` 验证：普通链接无 WHOLE_ARCHIVE、全程不调 force_register_all，create 成功）；未构建/未注册类型（如 vulkan）create() 抛明确 `rhi_error("未注册的渲染后端类型...")`，不静默空注册
- **验收（2026-10-10）**：
  - tests/rhi：19 目标 Release 构建全过；CTest 16/17 过——唯一失败 `test_rhi_dx12` 的 2 个子测试 = **存量 GLSL→HLSL 翻译器 X3000 问题**（用户确认已挂起、短期不更新、范围外；注册机制本身工作正常，4/6 子测试过）
  - tests/cv：3 个相机 demo（interpolation/upscale/stereo_camera）Release 构建过（存在即过，不跑硬件 demo）
  - tests/ui：18/24 Release 构建过（时间戳新）；6 个失败为**存量坏测试**（test_declarative_basic/test_html_semantic/test_window_ui_declarative 缺 main；test_terminal_list_view/spinner/tree_view 漏链 ui_terminal——用户已定性 tests「用完即弃」，范围外）
  - examples：yolov8_train、ling_shu、example_dageng_sword_formation Release 全过
- **已知波及面（必须记录）**：全局宏使 tests/ai、tests/mycloud 等**验收范围外**目录中「触达 instance() 但未链全后端」的目标新增 LNK2001（实测 test_ai_network、test_shader_individual、test_gpu_backward_tiling；tests/ai/neural_network 约 25 个 WHOLE_ARCHIVE opengl 无 dx12 目标推测同理）——按用户「tests 用完即弃」口径不修，后续若需恢复这些测试，按「符号面补链口径」（见 tests/rhi/CMakeLists.txt 注释段）统一补链两后端即可

## [Unreleased] - 2026-10-10

> 本段汇总 RHI 计算热路径性能优化第二差分（`7071816d`，还原点 `89ba6b41`）。改动 5 文件 + 1 测试：`include/rhi/command_queue.h`、`include/rhi/compute_shader.h`、`include/rhi/directx12/dx12_command.h`、`include/rhi/directx12/dx12_descriptor_set.h`、`src/CV/gpu/gpu_backend.cpp`（仅陈旧注释更新）、`tests/ai/test_gl_command_batch.cpp`（新增反证探针）。硬约束 G1-G7：对外公有虚接口零变化、GL 行为不变优先、不破坏 RHI 抽象、`push_constant_1_N`/批模式安全规则/DX12 三队列与 transfer_fence/GL 单上下文规则全部不动。

### 🔧 Changed

- **perf(rhi) · RHI 计算热路径性能优化第二差分（2026-10-10，提交 7071816d，还原点 89ba6b41）**：
  - **V4 批队列与命令快照去深拷贝**：gl_submitter 内部 `priority_queue`→按 (priority 升序, batch_id 升序) 全序维护的 `std::deque`（有序插入 insert_batch_locked + move-front 出队，出队零深拷贝、出队序与旧比较器逐位一致）；`recorded_command::name` 仅 Debug 构建保留（`#ifndef NDEBUG`，Release 省逐条字符串拷贝）；record_* push_back 改 move；compute_shader 批快照改「每录制段一次分配的共享 `batch_dispatch_context`」——命令体只存 shared_ptr ctx + uint32 条目索引（旧实现每 dispatch ≥3 次 vector 深拷贝 + std::function 堆分配 + 出队整批深拷贝），pc/barrier 目标/保活 owners/narrow/dims/set/管线 move 进 entries；ctx 在 begin_batch / end_batch 段末（含 flush）/shutdown 释放；end_batch submit 改 `std::move`。
  - **V5 描述符指纹**：长串键（两 vector 全拷贝 + std::sort + 十余次 to_string 拼接）→ 64 位 FNV-1a 指纹（按 binding 序、零 string 构造）定位 `unordered_map<uint64_t, vector<entry>>` 桶 + **桶内完整键逐字段二次比对**（快照 shader_id/bindings/writes；writes 含 resource 指针 + discriminant：buffer→字节数、texture→原生句柄）；指纹故意不含 discriminant ⇒ 地址复用致指纹恒同时由完整键拦下；新键接受集合是旧字符串键的**子集**（更严不放宽）；小 N 索引插入排序（栈上 64 项，超限退堆）替代 vector 全拷贝；反证注入进程级开关 `rhi::desc_cache_force_hash_collision`（`RHI_DESC_CACHE_FORCE_HASH_COLLISION=1` 全指纹恒同，模拟地址复用最坏碰撞）与 `rhi::desc_cache_skip_bucket_compare`（`RHI_DESC_CACHE_NO_BUCKET_COMPARE=1` 跳过桶内比对），可运行时直接赋值。
  - **V6 DX12 屏障聚合与视图缓存**：`dx12_command_buffer::uav_barrier` 聚合——同录制段按资源去重收集（复用 T1 同段去重思路），`flush_uav_barriers()` 一次 `ResourceBarrier(N)`；flush 点覆盖全部资源访问录制方法（begin/end/resource_barrier/transition×3/draw×2/dispatch/copy×3/clear×3/render_pass×2/staging×4/transition_texture×3/texture_uav_barrier）及 `get_command_list()`（防裸列表录制越过聚合屏障）；回退开关 `dx12_batch_uav_barriers`（`RHI_DX12_LEGACY_PER_BARRIERS=1` 逐条立即发射，供 A/B）；dispatcher 侧同帧屏障集合与计数不变（uav_barrier_count 恒 24292）。UAV 描述符视图按堆槽位缓存 (资源, 尺寸/格式, raw)：绑定变化触发整段重建时未变槽跳过 `CreateUnorderedAccessView`，非 UAV 视图创建即作废对应槽（视图内容只依赖资源描述、与 binding 序号无关）。
  - **V7 set_shader 热路径**：先用 32 字节栈缓冲取源码头构造 cache_key（与旧 `substr(0,32)` 逐字节一致）查着色器缓存；命中只更新轻量字段（name/entry_point/local_size/push_constants/push_constant_data_/shader_cache_key_），KB 级 shader_source 全量复制仅发生在未命中编译时；新成员 `shader_cache_key_` 承载描述符缓存 shader_id。
  - **验收 · 编译**：7 目标全过（test_gl_command_batch / test_gpu_c2f / test_dx12_buffer_pool / test_rhi_dx12 / test_gpu_cpu_benchmark / test_gpu_cpu_benchmark_dx12 / test_command_queue）。
  - **验收 · 数值对拍（与 T1 后基线逐项一致）**：test_gpu_c2f 22/22（loss 轨迹 max_diff=0、各项 max_diff 与基线逐字相同）；test_gl_command_batch 7/8 双后端（GL 与 DX12 均为新增探针 `desc_cache_collision_probe` 绿 + `batch_release_reacquire` 预存失败不变）；test_rhi_dx12 4/6（vector_add/grayscale_conversion 为 HLSL X3000 预存失败，与基线同）；test_dx12_buffer_pool、test_command_queue 全过；GL benchmark loss 34.1510→16.8302、DX12 34.1510→15.2377、dispatch 22380/32790/43200/34989/45399、uav_barrier 24292、desc_cache clear=277 keep=1、infer max_diff=0.000000 全部与基线相同（仅耗时随并行负载波动，按 T1 纪律不下性能结论）。
  - **验收 · 反证门（探针 desc_cache_collision_probe 三臂）**：默认 7/8 绿；臂A `FORCE=1`（全指纹恒同）探针 1/1 绿 ⇒ 桶内完整键比对拦下强制碰撞错命中；臂B `FORCE=1+SKIP=1` 探针 1/1 绿且断言错命中形态（输出缓冲 h2 保持 -2 哨兵未被写、h1 被第 2 个 dispatch 错误覆盖为 in*3）⇒ 错命中可复现——两臂对照即完整反证链。探针哨兵已显式 upload_to_gpu（否则 GPU 侧初始零使「未被写」判定失真）。
  - **验收 · 屏障 A/B**：`RHI_DX12_LEGACY_PER_BARRIERS=1`（逐条）vs 默认（聚合）：bench_dx12 的 loss/dispatch/uav 计数/desc_cache/infer max_diff 全部相同，test_gl_command_batch --dx12 均 7/8 ⇒ 批量与逐条数值一致。
  - **质量门**：子代理审查 PASS（G1-G4 逐条核对通过：diff 中零 virtual/override 变更、GL 可观察行为等价、无后端类型泄漏、G4 四项未触碰）；1×P1（日志变量 moved-from）+ 5×P2（完整键写入序与比对序一致化 / batch_ctx 段末 reset / get_command_list 先 flush / 槽位残余风险注记 / gpu_backend.cpp 陈旧注释更新）全部修复并重跑全量门禁绿。
  - **已知遗留**（沿袭上一差分）：`test_gl_command_batch.batch_release_reacquire` 预存失败待查；`<Conv2d> [DIAG]` 7050 条/次属算子层日志门控（范围外）。本差分新增注记：同址+同尺寸 buffer 地址复用（buffer 基类无原生句柄接口）仍依赖池退役清缓存纪律（P2-1）兜底，V5/V6 代码注释已注记。

## [Unreleased] - 2026-10-09

> 本段汇总 RHI 计算热路径性能优化第一差分（`b577afc6`，还原点 `4fe28c99`）。仅改两文件：`include/rhi/compute_shader.h`、`include/rhi/opengl/gl_command.h`。硬约束 G1-G7：对外虚接口零变化、GL 行为不变优先（收窄必带回退开关）、不破坏 RHI 抽象、`push_constant_1_N`/批模式/DX12 三队列/GL 单上下文规则不动。

### 🔧 Changed

- **perf(rhi) · 计算热路径第一差分——V1 日志门控 / V2 错误探测收敛 / V3 屏障窄化去重（`b577afc6`）**：
  - **V1 日志门控**：`compute_shader.h` 全部 [DIAG]/[DEBUG]/绑定日志（含 `std::to_string` 串拼接）移入既有成员开关 `enable_debug_log`（默认 false）；`gl_command.h` 中 gl_command_buffer ctor/dtor/begin/end 与 dispatch() 的 glDispatchCompute 日志移入新 `namespace rhi::opengl` 开关 `gl_dispatch_debug_log`（环境变量 `RHI_GL_DISPATCH_DEBUG_LOG=1` 可开）；`_err`/`_war` 错误路径日志一律不动
  - **V2 错误探测收敛**：dispatch() 默认不再逐 dispatch 前后 `glGetError`，`dims_text` 移入错误分支（原先无条件拼接）；改为 end()「绑定段末/批尾」统一探测一次（while 排空错误队列逐条 `gl_record_error_text` 转译，含 max_groups 诊断只查一次），`take_last_error`→`result.error_message` 链路不变；开关 `gl_dispatch_full_error_check`（`RHI_GL_FULL_ERROR_CHECK=1`）恢复逐 dispatch 前后全查诊断模式
  - **V3 屏障窄化+去重**：uav_barrier 掩码由 `GL_ALL_BARRIER_BITS` 窄化为 `GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT`；开关 `gl_uav_barrier_all_bits`（`RHI_GL_LEGACY_ALL_BARRIERS=1`）回退 ALL 且关闭去重。新增私有 `issue_memory_barrier()`：自上次屏障以来无写命令且上次掩码覆盖本次掩码 → 跳过（同段去重），dispatch/draw/draw_indexed/copy_buffer/copy_buffer_to_texture/clear_color/clear_depth_stencil 置写脏标记 `m_write_since_barrier_`；单算子路径每 dispatch 3-7 次 glMemoryBarrier 合并为 1 次；`resource_barrier()` 同步接入去重（掩码保持 ALL）；`compute_shader.h` 批路径 L746「GL: uav_barrier 是空操作」陈旧注释修正为与实现一致
  - **验收 · 编译**：5 验收目标全过（test_gpu_cpu_benchmark / _dx12 / test_gpu_c2f / test_gl_command_batch / test_gl_bind_state）
  - **验收 · GL A/B**：train GPU 12437→8371ms（-32.8%），推理融合开 7039→3350ms（-52%）、关 7624→3148ms（-59%）；dispatch 数 22380/32790/43200 持平
  - **验收 · DX12 A/B**：train 时间比 1.22x 持平、推理 13967→4255 / 10755→4442ms（共享层日志门控惠及）、max_diff=0、dispatch 持平——不回归
  - **验收 · 数值对拍**：test_gpu_c2f 22/22（loss diff=0 逐位）、test_gl_bind_state 4/4、test_gl_command_batch 6/7（失败项 batch_release_reacquire 为改前预存失败，基线/改后/反证三方一致）
  - **验收 · 反证门**：`RHI_GL_LEGACY_ALL_BARRIERS=1` + `RHI_GL_FULL_ERROR_CHECK=1` 下 c2f 22/22 diff=0、批测试 6/7——与窄化路径数值一致
  - **验收 · 热路径零日志抽查（默认配置）**：两文件相关日志全 0（[DIAG]/[DEBUG]/绑定/glDispatchCompute/命令缓冲生命周期）；范围外遗留 `<Conv2d> [DIAG]` 7050 条/次运行属算子层（`src/AI/neural_network/operators/conv2d_operator.cpp`），不在本差分范围
  - **已知遗留**：test_gl_command_batch.batch_release_reacquire 预存失败（非本差分引入）

## [Unreleased] - 2026-10-09

> 本段汇总双目深度相机收尾（第八程）及此前欠账的三条 CV 提交：R1 启动提速 + R2 深度质量（`9dbe1287`）、R2.3 视差轴代价平滑（`b0dddeee`）、DSHOW MJPG 请求时机修复（`418619ec`）、时域 EMA 平滑 + 纹理常驻复用（`2867b774`）。改动全部限于 CV 模块双目深度路径（`stereo_camera.{h,cpp}` / `stereo_depth_shader.h` / `gl_shader.h` / `test_cv_stereo_camera.cpp`）；随后追加相机打开提速推广两条（`3b718119` 双目 demo 深度默认参数、`84b2e1a3` 打开提速/验收/兜底推广到 RgbCamera，新增 header-only `camera_backend_utils.h`）。

### ✨ Added

- **feat(cv) · 双目打开提速/验收/兜底逻辑推广到 RgbCamera（`84b2e1a3`，质量门 10 项全 PASS，`test_cv_camera_upscale` / `test_cv_camera_interpolation` 编译通过）**：
  - **新建 `include/CV/camera/camera_backend_utils.h`**（命名空间 `CV::camera_backend`，header-only inline）承载权威实现：`ensure_msmf_fast_open`（`_putenv` 关 MSMF 硬件变换，变量名必须含 `HW_`、须在任何 `VideoCapture` 前执行）、后端候选序列 Windows `{CAP_DSHOW, CAP_ANY}`、DSHOW 请求 MJPG FOURCC（唯一一次 set，失败由验收把关）、探测帧 + 验收帧 `cv::Exception` 捕获（防 terminate）、6 帧丢 2 预热实测 fps=`4/(t5-t1)`、**0.8×请求帧率验收门**、协商成功候选记兜底 + `enforce_fps=false` 重开兜底、全败 err 日志 + `cap.reset()` + false
  - **`RgbCamera::init` 消费该工具**：原 `VideoCapture(device_id)` CAP_ANY 裸开（MSMF 慢路径 ~21s）改为候选 + 验收 + 兜底；仍不 set 分辨率/帧率（行为兼容）；成功日志含后端名 + 实测 fps；顺手修 `m_frame_interval` 除零隐患（原 `1000/fps`，现 fps<=0 按 30）
  - **`stereo_camera.cpp` / `camera_base.h` 零改动**（真机三轮回归稳定代码），stereo 本地同源实现保留，两处语义一致性经质量门对照确认
- **feat(cv) · 双目 demo 深度默认参数改为 u=0/s=100/lr=1（`3b718119`）**：`tests/cv/test_cv_stereo_camera.cpp` init 后显式 `set_depth_params` 覆盖库默认 u=5（启动即真机 A/B 最佳视觉状态：关唯一性检验、散斑开、左右一致性开）；步骤编号顺延（主循环 7/收尾 8/统计 9）
- **feat(cv) · R1 启动提速 + R2 深度质量——真机三轮回归修复后检查点（`9dbe1287`）**：
  - **R1 启动**：后端候选序列 `{CAP_DSHOW, CAP_ANY}`（Windows，逐候选走「打开 → 分辨率协商 → 探测帧验证 → 实测帧率验收」完整流程，第一个通过者胜出；全败回退最后一个协商成功的候选 = CAP_ANY 兜底旧基线）；**实测帧率验收门**——共读 6 帧、前 2 帧曝光/自动参数预热丢弃，实测 fps ≥ 0.8×请求帧率才算可用（`k_fps_probe_frames=6` / `k_fps_warmup_frames=2` / `k_fps_accept_ratio=0.8`，DSHOW 打开快但高分辨率拼接流常落低帧率模式，须以实测帧率把关）；MJPG 请求 + FOURCC 出局诊断日志；单维度 set 优先（省一次流重启）；MSMF 提速环境变量纠正为 `OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0`；GPU 管线预热移到深度线程锁外 + 五步进度日志 + 异常转 CPU 回退（修初始化异常导致的 `std::terminate` 崩溃）
  - **R2.1 深度质量**：唯一性检验两遍法精确实现——Pass A 滚动窗口求平滑最优、Pass B 同构遍历排除最优邻域取次优（`ratio<=0` 整遍跳过不白算）；视差轴 1-2-1 平滑域判定 + 着色器内亚像素插值（平滑曲线三点二次拟合，delta clamp ±0.5）；`filterSpeckles` 定点往返（`maxDiff×DISP_SCALE`）；无效哨兵由 -1.0 改 **-1000**（原值会与 `min_disparity<=-1` 的合法视差撞值）
  - **R2.2 左右一致性检验**：三段 dispatch——正向匹配 → 反向（交换左右目、视差域取负镜像）→ `k_stereo_combine_glsl` GPU 上合成，逐段 image barrier；修 combine 着色器局部变量遮蔽 image uniform（**NVIDIA C1115 真机崩溃根因**）；修 `gl_shader.h` log_length=0 时 `std::string(nullptr)` UB（`include/rhi/opengl/gl_shader.h`）
- **feat(cv) · R2.3 视差轴代价平滑——真机 A/B 确诊后重构匹配段（`b0dddeee`，质量门 20 万组随机仿真零偏差）**：真机 A/B 三结论——唯一性作用在原始 SAD 曲线上过严（u=0 优于 u=10）、LR 容差 1.5 偏紧、GPU 近距颗粒感强于 CPU SGBM（缺代价聚合）。重构：主着色器 Pass A/B 滚动三元组 **1-2-1 平滑**（每步只新算 1 次 SAD、总量仍 2N），端点半窗 0.75/0.25 显式评估；唯一性/次优判定移到平滑域；亚像素基于平滑曲线局部重算；默认 `uniqueness_ratio` **10→5**、`k_lr_tol` 1.5→2.0；新增 `lr_check` 诊断开关 + demo 热键四路 A/B + OSD；匹配窗口闭区间修复（原声明 9×9 块实际采 8×8——`[-half,half]` 闭区间按 `block_size/2` 取 half，奇数块恰为 block×block）
- **feat(cv) · 时域 EMA 平滑 + 纹理常驻复用——毛刺与帧率双收尾（`2867b774`，质量门 8 项全 PASS，`test_cv_stereo_camera` 一次编译通过）**：
  - **第 4 段 dispatch `k_stereo_ema_glsl`**：`final = 0.6·cur + 0.4·hist`，ping-pong 双 r32f 纹理（`m_ema_tex_a/b`）轮换历史使「上一帧输出」可作本帧输入；cur/hist 任一无效（-999 阈值）直接取 cur、不拿旧值填洞；`|Δ|>4.0` 直接采纳 cur 防运动遮挡边界拖影；**α=0.6 与跳变阈值 4.0 固化在着色器内**（`k_ema_alpha`/`k_ema_max_jump`），无新增公有参数
  - **7 张深度纹理常驻复用**（`ensure_depth_textures`）：左右灰度 r8 ×2 + 正向/反向/合成视差 r32f ×3 + EMA ping-pong ×2；尺寸不变时零 `create_texture`，消除原先每帧 5 张 GL 纹理建/销开销（主循环 14FPS 的瓶颈项）；重建时 ema_a/b 上传 **-1000 哨兵**保证首帧按「无历史」分支正确起步
  - **管线结构**：`ensure_gpu_pipeline` 步 6 编译 EMA 调度器（**第三个 dispatcher** `m_ema_dispatcher`，进度日志 1/6~6/6）；`shutdown_gpu_pipeline` 按 dispatcher → 纹理 → device → context 顺序释放；**readback 源改为 EMA 输出，readback 成功后才翻转 flip**（失败帧历史保持有效不被污染）

### 🔧 Changed

- **fix(cv) · DSHOW MJPG 请求移到分辨率协商之后（`418619ec`）**：真机确证相机支持 MJPEG，但「先 FOURCC 后 set(W/H)」会被分辨率协商重置回 YUY2（5fps）——现改为分辨率协商后切 FOURCC，并保证其为最后一次 set；切格式若重置分辨率则重协商 + 再切一次。生效后 DSHOW 以秒级启动 + 满帧率胜出，跳过 MSMF 慢路径（打开常需 1~3 秒）

## [Unreleased] - 2026-10-07

> 本段汇总 DAGTrainer 模型保存逻辑重构 + YOLOv8 训练 demo 模型名与预设解耦两项改动（已实现并通过编译）。

### 🔧 Changed

- **feat(nn) · DAGTrainer 模型保存「两次保存」重构（`src/AI/neural_network/training/dag_trainer.cpp`）**：删除训练循环内每个 epoch 的无条件模型导出（原 L1795-1806），消除「保存次数随轮次重复」的问题；改为与 `src/ai_network/api/full_trainer.cpp` 既有约定一致的两次保存语义——`{model_name}_best.{ext}`（最优模型）：基准 metric = 该轮 val_loss（有验证结果时），否则回退训练 avg_loss（val_interval=0 或 val 评估失败/集为空时），metric 创新低即用当前权重覆盖导出（不持有权重副本），受 `cfg.export_cfg.enabled` 门控；`{model_name}_final.{ext}`（最后模型）：训练结束时导出一次（原 export_on_finish 导出点）。best 导出失败仅 `print(MES::_err)` 告警不中断训练——中断会使已完成 epoch 作废，后续更低 metric 轮次仍可覆盖出正确 best。

### 🐛 Fixed

- **fix(examples) · YOLOv8 训练 demo 模型名与预设解耦（`examples/yolov8_demo/train_yolov8.cpp`）**：修 bug——此前选网络预设会顺带覆盖 `app_cfg.model_name`（输出模型名），用户自定义名被冲掉；且 `start_training` 预设匹配失败回退时也会改写 model_name。现在 model_name 是独立的输出名称（决定 `res/models/<model_name>/` 目录与导出文件名），预设（MODEL_PRESETS）只决定网络结构。新增 `TrainAppConfig::selected_preset_name` 记录显式选择，`start_training` 预设解析优先级 = 显式选择（selected_preset_name）> 按 model_name 匹配（旧行为兼容）> 默认预设回退；所有回退不改写 model_name。

## [Unreleased] - 2026-10-06

> 本段汇总「多图不学」排查第二程全周期（2026-10-05 夜 ~ 10-06，提交 dd2c6699 → f578f8bd 共 10 条）。定责链结论：**batch 无罪、分配器无罪、loss 归一化「批内相对剥夺」定罪（候选根因 P1）**；修复=阶段① `denom_scope` 批级共享分母两遍协议（缺省 sample 位级保旧），因果实训 A/B 待跑。

### ✨ Added

- **feat(nn) · `denom_scope` 批级共享分母两遍协议（阶段①，`f578f8bd`，质量门 9 项全过 P0 空 + 父侧亲跑 11+37+4+34 全绿）**：白名单第 19 键 `denom_scope=sample|batch`，缺省 sample **位级保旧**（`test_batch_grad_scale` FNV 基线 + `test_yolov8_loss` 34 hex 基线铁证）；batch 口径=**同一分母量跨批求和**（box/dfl÷Σwsum、动态 cls÷Σmax(num_pos,1)，÷na/固定值等非动态键语义不变）——消灭「每样本私有分母 → 同批内 nGT=5 图每锚梯度弱 5×」的批内相对剥夺（官方 ultralytics v8DetectionLoss 为批级共享分母 target_scores_sum，jsDelivr 镜像在线取源核实）。**硬约束（红线 ADR）：任何只读预跑收集 Σ 都是错的——CQGLW 状态随 assign 顺序推进，浅拷贝预跑破坏魔改语义；唯一合法=pass1 compute 真实 assign 写多槽收 Σ → pass2 gradient 消费槽，每样本每步恰 1 次 assign**（assign_invoke_count 差分断言钉死）。eval 恒 sample 口径（探针 val_loss 窗口不断）；分配器文件零改动；Trainer detect 分支按 scope 分岔（loss 标量取 pass1、×1/nb 批均值不动）。遗留：空 target 样本 compute 早退不入 Σ、assign 落 pass2（次数不变式成立但状态序有偏，中风险待补测）；batch 口径下显示 loss 用样本分母/梯度用批分母为注释备案的有意分叉；官方质量口径 Σ(soft×w) 留作后续校准选项（阶段③ D_t 臂已验证同样平坦）
- **test(nn) · `test_yolov8_loss_multigt_dose`（10→11 例，`6f23c9af` + 阶段③ `600f050c` + 阶段①真臂）**：隔离解析梯度按锚归属分组，nGT=1/2/3/5/7 剂量轴 × 四档配置 A/B——**定罪实测**：box/cls_pos per_anchor=1/nGT 图级守恒、cls_neg 缺省图级亦 1/nGT（culprit=动态 ÷max(num_pos,1)）、÷na 档全平（1.0000/1.0062，微差=负锚池收缩 8400−13n）；**阶段③ batch 臂分析性重标**：混批按 D_w=195 / D_t=131.4644 / 官方式负锚三档重标全 FLAT（每锚比 0.99999999、私有对照反向金标恰 7.0000）——金标 ①~⑰ 共 17 处手算，含 D_t 跨尺度 topk 截断勘误（4+4+5/8，质量门独立重排候选验证非凑绿）；阶段①真臂 flat=1.00000000 与分析金标逐位对拍
- **test(nn) · `test_assigner_multigt_dose`（12→15 例，`bd351eca` + P1 检出力修复轮 `ea2d6a8d`，复审四类突变全红 P1 关闭）**：CQGLW_TAA vs 纯官方 task_aligned 同输入对拍，分离大框/小框/簇内顺序/状态机轨迹/真实几何五场景——**每 GT 监督质量 M_gt 剂量曲线两臂全平（nGT 1→7 恒 11.0500）**、30 轮训练轨迹三 GT 同步收敛**无旋转饥饿**（q_align 记忆反压换人 12|3|10 < 官方 21|11|23）⇒ **单次 assign 层无多 GT 缺陷**；修复轮补 S1 异质 IoU per-GT soft、S2 异尺寸 w_geo、C 场景 sel_iou 归属、S3 非对称饥饿四断言（全局 best/首 GT 对角线/错归属/劣 GT 掉出四类突变必红）
- **test(nn) · `test_yolov8_train_attrib_probe`（`6e4f5982`）**：T2 数据管线定责探针——TrainAttribDataset 覆写 val split= train_vis 80 + val 75（train/test 透传不污染训练），忠实 demo 默认 DX12 100ep/val_samples=4，[VAL-VIS] idx 归侧判读 A/B；驱动了本次定责链的完整训练观测
- **test(nn) · batch4 测试三件套 + DX12 BN 定案（前程积压 `dd2c6699`/`17212c0e`/`2a29d7c0`/`1985dad1`）**：`test_batch4_operator_targeted` 9/9（conv2d/detect_head 前后向逐位、BN 金标 7.75e-7、c2f 重复样本等价+梯度求和）+ `test_gpu_bn_batch_crosssample`（混样本变化 max_diff=0.75478 与 CPU 逐值相同——**「DX12 BN 训练态退化」假设排除**）

### 🔍 Diagnostics · 「多图不学」定责链

- **定责矩阵（apple-forked 741 图，100ep 完整跑 40 观测）**：nGT=1 → IoU 均 0.764（17/19≥0.5，train/val 双侧）；nGT=2-4 → 0.222（部分学会）；nGT≥5 → 0.048 **全灭**——按每图框数分层的剂量效应，**batch 嫌疑出局**（batch16 单框照样 0.76+，原「单图过拟合完美 vs 多图不学」前提中 batch=1 与单框图混杂）；框数有独立杀伤（nGT=2 大框 412-452px 也只 0.30-0.44，小目标是混杂放大器：9+框中位 81px vs 单框 482px）
- **批内 IO 警告定性（补充线索闭环）**：`|WAR| 批内IO可见化` 首次必现于首验证、与 batch 无关——`evaluate_loss` 逐样本 → `forward_impl_`（dag_trainer.cpp:1868）裸 `begin_batch` 无 Prologue → 输入图批内上传 + epoch 尾 optimizer.step 置版本致验证首访 `ensure_params_on_gpu` 批内重传（conv_1 448B）；**验证路径结构签名、非「多图不学」区分信号**（学习/不学习 run 均打）；配套取证发现 `print.cpp:805` 在 `log_enable=false` 时 `_war/_err/_inf` 只上控制台不落盘（日志目录全 |LOG| 佐证）；`forward_impl_` 补 Prologue 方案仍待裁决
- **pos=13×nGT 口径澄清**：`topk_=13` 每 GT 各发 13 正锚的规格（头注「单 GT 恰读 13」），100ep 零零正样本告警/零兜底/零 assign 失败——「多 GT 争抢 13」假设否定；**观测缺陷**：批次日志只显示最后一个样本的 pos（yolov8_loss.cpp:741 自认），pos 恒为 13×末样本 GT 数
- **官方源码对照（GitHub ultralytics@main，jsDelivr 镜像；raw/github 直连 Transport error）**：`utils/loss.py` v8DetectionLoss 批级共享分母三式 + `utils/tal.py` 官方 TAL 要点（class 默认 topk=13 但 loss 传 tal_topk=10、soft=per-GT 归一 align×max_overlap 一次成型、冲突锚归最高 IoU、align 用 CIoU clamp≥0、候选小框边长下限 stride_val=16、新 topk2）——本仓头注「官方值13」仅对 class 默认成立

### 🔧 Changed · Tests

- **白名单 18→19 键计数同步**：`test_yolov8_loss_targeted` +8（纯计数/注释）、`test_yolov8_pos_denom_fix_probe`/`test_yolov8_cls_decouple_probe` 各 ±4（纯注释）——无语义扩散（质量门逐行核）

---

## [Unreleased] - 2026-10-05

> 本段汇总 nn 线「CQGLW_TAA + Yolov8Loss 全面针对性测试」任务全周期（2026-10-04 ~ 10-05，对应提交 f2f4ad29 → b3ab3826 共 16 条，此前积压未记）。

### 🐛 Fixed

- **reg 梯度链四处系统性错误（P0 级，多图打不中可能主因之一；`488b745b`，质量门 8 处独立手算 PASS）**：
  - **修复1 · ltrb→cxcywh 反向链符号错**（`bbox_ltrb_to_cxcywh_backward`）：绝对像素约定下 `d_l = +0.5·d_cx − d_w`（旧 `−0.5` 致 d_cx 项反号——e2e 梯度方向反的主因）；d_r/d_b 原本正确；注释统一为绝对像素约定（调用点 decode 依据）
  - **修复2 · d_dec 的 stride 乘除倒置**：`d_dec = −stride·d_abs`（旧写成 ÷stride，stride=16 差 **256×**——量级悬殊主因）；四分量按 decode 公式逐分量重推
  - **修复3 · ciou_grad IoU 分项三重缺陷**：①活跃条件用错（外接矩形 min 条件误用于交集 max，`p_x1>t_x1` 才是交集活跃方向）②缺 `(union+inter)` 因子 ③缺 `∂p_area/∂X`（corner 参数化 ±ph/±pw）——部分重叠几何 1e-2 级错，整段按商法则全式重写
  - **修复4 · shape 项系数少 2×**：`∂v/∂pw` 系数 4/π²→**8/π²**（v=(4/π²)θ² 真值导数）；**alpha−iou 耦合项 `-v·giou_dw/denom²` 推导确认漏计并补上**
  - **重要勘误**：「仅极端几何触发」不成立——常规几何 box-only 臂同型分歧 1.49e-2 恰落在旧 A 组正锚容差 1.5e-2 带内（**容差掩盖**），A 组旧「匹配 1e-3 级」口径失真；`yolov8_loss.cpp:261`「移植自旧分支生产验证」注释已如实化——**规则：金标只能是官方源码或手算，「移植自旧分支」不作金标**
  - **验收**：探针 box-only 分歧 1.49e-2/2.26e-3 → **2.1e-5/5.5e-5**（收敛 FD 噪声底）；六套件 178/178；hex 梯度基线零变更（r6 场景 nc=1，gv[0]/gv[43] 均在 cls 通道，结构解释成立）
- **clamped 分支前后向绑定（值/梯度不同源，P1；`170c1e4d`）**：官方 ultralytics DFLoss **clamp-then-CE 照算**（在线核实源码）——本仓前向 `:828` 跳过 clamped DFL 项、反向 `:1242-1251` 追加 `dfl_weight·d_dec` 每 bin 常数（E5 恒等指纹 max=0 证其与前向任何项不同源），两处均为自定义偏离。修复：前向删 skip 统一照算 CE（`dfl_true_grad` 对边界目标天然退化 CE(边界 bin)）、反向删线性 else 统一走 CE 梯度——前后向绑定缺一不可。严重性经 Adam `m/√v` 论证升 P1（持续常数分量被放缩成 O(lr) 每步位移且前向 loss 不反映，结构性偏置）。验收：clamped 场景 ΣCE 手算 10.4935 对拍、对拍收敛 5.7e-4；五套件 175/175 零翻红
- **neg_cls_denom 三态键修 negMax 卡门（`954c691f` + 质量门修复轮 `2053acd4`）**：训练中 negMax 恒 ≥0.5 → CQGLW 永不进阶段B；根因=91a1dcb7 pos 缺省改÷num_pos 后正负不对称（正锚放大 ≈646×、负锚仍÷na）。新增白名单第 18 键三态：缺省(-1)→动态 `÷max(num_pos,1)`（与 pos 对称）、0→回退÷na（旧行为逐位复现）、>0→固定、负值拒收保缺省；compute_loss_impl 与 with_grad 两路逐位同口径（R6 约定）。用户实测确认：**÷na 训练质量不如新键值**。质量门 2 P1 修复轮：级联仿真重定位为门机制冒烟（0 态对照实证同样开门，共享 bias 均匀平移下无区分力）+ num_pos=18 动态分母区分力钉子（缺省≡固定 num_pos、≠固定 13）
- **serialize_config 配置回环语义 + read_float int 分支（`1c707f7a`，质量门 PASS）**：①`read_float` 补 int 第三跳（旧 int 字面量被静默吞，与同文件 pos/monitor 读回三处口径对齐）；②serialize 定位=**配置回环**（用户定稿）——白名单 18 键 + `cls_loss_on_negatives`/`block_order`/`assigner_type` 3 运行键全部补齐（成员键恒输出含缺省、map 键有才写），checkpoint 恢复不再静默丢分母键；B4 回环验证 serialize→parse→setup→二次 serialize 逐字节一致

### ✨ Added

- **Yolov8Loss 针对性测试 `test_yolov8_loss_targeted`（37 例，`22ce017c` + P2 修复轮 `5ce5c7aa`，质量门 PASS·金标 12 处独立手算）**：A 梯度对拍 10（中央差分 vs 解析：单/多GT/零正/负only、分母四臂、block_order 双臂、cqglw 阶段A/B、三子项隔离、neg_cls_denom 三态）/ B 解析金标 4（DFL 三分布、归一化→像素、权重线性性、format+serialize）/ C setup 守卫 6 / D R2a-R2b 缓存生命周期 3 / E eval 只读 2 / F 异常计数 3 / G 边界 4 / **专项 5（指纹五字段灵敏度矩阵、同图跨步记忆累积、真实 ndjson 双图、batch>1 模拟 trainer pred_slice 跨样本复用、clamped 官方语义金标钉）**——用户点名缺口全补：cls/l/t/r/b 逐字段变异均验证换仓红绿、invoke 逐对 1,2,3,4 排除跨样本假命中
- **CQGLW_TAA 针对性测试 `test_cqglw_taa_targeted`（49 例，`33e0ca22` + 修复轮 `8e39397a`）**：A 数值金标 10 / B 状态机时序 7 / C 配置守卫 9 / D 记忆身份 8 / E 输入防御 9 / F 多GT 6；质量门金标 15+ 处独立手算全过
- **CIoU 取证探针 `test_yolov8_ciou_probe`（7 例，`724fc709` → 转正挂 CMake）**：两问题独立取证（clamped 结论 C、问题二四处根因）+ 修复后转为回归基线——分项 FD 对拍 ≤1e-4、box-only e2e 臂 ≤1.5e-4/6.5e-5（修后实测 ×3 标定），落地「分项 FD 对拍 + 链段逐跳闭合」双层验收 ADR 教训
- **监控与消融探针三件（10-04，`f2f4ad29`/`cb7c22b7`/`854e3c6e`）**：`monitor_interval` 分配聚合监控（默认关）+ `cls_monitor_interval` 逐锚 conf/t 插桩（默认关）+ t_monitor/train_eval_diff/clsneg 双/三臂消融探针——定责 ÷na 稀释正锚梯度为主因、t 分层为辅；`pos_cls_denom` 键拆分 cls 双变量（R1 主因修复）+ 150ep 三臂验证
- **检查点携带训练元数据 `{epoch, avg_loss}`（`91a1dcb7`）**；同提交 pos_cls_denom 缺省改÷max(num_pos,1)（2026-10-04 用户决策）

### 🔧 Changed · Tests

- **R3 全量回归（`49a29abe`）：18+4 套件 240 用例内容全绿**。修复测试侧 12 项：GLEW 补链 12 目标（`compute_context_vram` 引 GLEW 既有接线缺失，这批目标此前根本编译不过，含质量门登记的 test_config_parser/test_yolov8_config）；`ensure_built_in_registered` 补 3 处（detection_loss/inference/e2e——注册收敛后测试缺触发致 build_dag 静默失败）；e2e+config 对齐「只用 n」架构（37 算子/42 连接/yolov8n 临时配置，s/m/l/x 预设系用户裁决故意删除）；3 处已裁决语义变化的基线归因更新（pos_denom 探针 A/D 等价断言、te-diff 轨迹窗口 e15/e25、batch_grad detect 哈希）；两探针头注释 18 键/缺省分母旧口径；`.gitignore` 补 `log_*.txt`
- **A 组正锚容差逐臂重标（问题二修复配套，用户裁决法）**：紧容差诊断跑逐超限归因——task_aligned 1.5e-2→**7.5e-3（收紧）**、cqglw 阶段A 6e-2→8.5e-2、阶段B 1.5e-1→2.8e-1（×2 安全系数，stop-grad 结构差实测 4.19e-2/1.37e-1）、负锚档不动；无法解释超限=零（无第五处 bug）；rel 档全不动保 2× 因子错误检出力。已知提示：A7/A8 放宽后检出力下降（box 链严格门由探针 4 断言 + A9 隔离臂承担），建议后续补无 stop-grad 隔离严格档

### 🔍 Diagnostics

- **退出阶段间歇 AV（0xC0000005）取证定位（e2e/inference/new_test 间歇尾崩，VEH 留存 `test_yolov8_e2e.cpp`）**：负载复现 3/3 + llvm-symbolizer 符号化 PDB 崩溃帧铁证——`thread_pool::worker_loop → print → LogFileManager::add_log → initialize → archive_all_logs_on_startup → archive_log_by_type → AV`。**根因=程序尾部线程池 worker 未先于日志模块停止，主线程静态析构进行中 worker 仍调用 print，访问已析构的 LogFileManager**。内容无害（测试结果先输出）、干净跑低频、高负载必现；根因在库侧（runtime 线程池 / message 日志析构顺序），**修复与否待用户裁决**（候选：线程池析构先 join worker / LogFileManager 析构置 alive 标志丢弃晚到日志）

---

## [Unreleased] - 2026-10-04

### ⚡ Performance

- **R16 插帧质量补偿：warp 空洞标记 + 空洞填充归一混合 + 边缘感知软切换**：
  - **warp 软有效性标记**（motion_compensate_shader.h，GLSL+HLSL，恒开启）：双线性 4 邻域 clamp 前在图内计数 n，输出 alpha=n·255/4——遮挡/出界区软空洞标记（rgb 仍为 clamp 后插值），rgba8 通道语义扩展
  - **空洞填充**：config 新增 `hole_filling`（默认 true）——frame_blend / frame_blend_occlusion 追加 push constant，混合权重乘采样有效性后归一化（单侧空洞自动由另一侧填充），双侧空洞（sum<1e-3）回退原样混合；顺带修复 occlusion 分支 vis 全零时 w 归一 NaN 隐患
  - **边缘感知软切换**：config 新增 `edge_aware_blend`（默认 true，仅遮挡 blend）——两补偿帧色差 `d=|c1−c2|/255` 经 smoothstep(0.10, 0.25) 得 conf，`color=mix(dominant, mixed, conf)`：平滑区归一混合、跨物体边缘区（色差大）偏向 vis 胜者避免混色，中间过渡
  - **红线**：两开关关闭时输出与改动前逐位一致（frame_blend 关闭分支不读 alpha、occlusion 关闭分支运算顺序回退旧序）；独立 blend_frames/motion_compensate API 传 false 行为不变；生效范围=合并插帧 GL/DX12
  - **质量门**：PASS（warp alpha 下游消费点全核、push constant 四方一致、红线逐 token 对照）；两测试目标 Release 编译 0 error

- **R15 光流链路 FP16 化 + 单算路径 GPU 内金字塔（减内存/带宽/同步）**：
  - **RHI 层格式补齐**：`rhi` types/gl_utils/dx12_utils/dx12_texture_staging 新增 `r16g16_float` 映射（GL_RG16F/GL_RG/GL_HALF_FLOAT、DXGI_FORMAT_R16G16_FLOAT、format_bytes=4）
  - **流链路 rg32f→rg16f 全链切换**：着色器 14 处 GLSL 声明（refine 初值、upsample 2×/scale、median、consistency、blend_occlusion vis）+ gpu_backend.cpp 21 处 staging 格式；shader 内累加（SAD/中值/一致性 err）保持 FP32；半精度尾数 10bit 对 ±128px 位移误差 <0.01px；R16G16_FLOAT UAV load 与原 rg32f 同属 TypedUAVLoadAdditionalFormats 门控，零新增回归面
  - **CPU 边界半精度转换**：bit 级 half↔float 工具（RNE，denormal/inf/NaN 全处理）+ 转换点配对（GL/DX12 上传 half ×5、读回 float ×2）；合并插帧路径流全程 GPU 内零转换；公共 API 语义不变（CV_32FC2）
  - **DX12 单算路径层间 GPU 上采样**：compute_optical_flow_dx12_impl 重构四段结构（顶层 full-search → 逐层 upsample+refine 批 GPU 内流转 → L0 一次回读），消除 2×(levels−1) 次 CPU 回读+resize+上传；新槽位 44/48+l/52+l（16..63 空闲带），LRU 总键 55<64；GL 单算路径保持 CPU 上采样
  - **质量门**：1 个 P0（float→half denormal 分支移位数错，5e-6→NaN/3e-5→-3167px 垃圾值污染 warp）→ 修复轮（shift=14−e + RNE 进位边界 + isContinuous 防御）→ 复审 PASS（独立重推公式 + round-trip 实测表）；两测试目标 Release 编译 0 error

---

## [Unreleased] - 2026-10-04

### ⚡ Performance

- **R14 光流插帧减计算量（DX12 合并插帧 + 全路径 shader 优化）**：
  - **SAD 早退**：`shaders/optical_flow_shader.h` 四份 shader（full-search/refine × GLSL/HLSL）`block_sad()` 增加 `sad_limit` 参数，累加中 `sad >= limit` 立即返回（返回值 ≥ 当前 min_sad，严格 `<` 比较下 argmin 逐位等价）；主循环传当前 min_sad，亚像素拟合段传 1e10 不早退
  - **block_size 参数化**：`interpolation_config.h` 新增 `block_size`（默认 8，clamp [4,16] 偶数），GL/DX12 单算与合并路径 6 处硬编码调用点全部下传
  - **refine 静态像素跳过**：config 新增 `refine_static_skip`（默认 true），refine shader 追加 push constant（GLSL 1_9 / cbuffer 末位），|init.x|+|init.y|<0.25 时直接输出初值跳过 25 次块 SAD 与拟合
  - **低分辨率反向流**：config 新增 `low_res_backward`（默认 true，仅 DX12 合并插帧 multi_level 生效）——反向流只在金字塔最粗层 full-search，省掉反向链 (levels−1) 个 upsample 批 + (levels−1) 个 refine 批，新增 1 个反向整图 upsample 批（新槽位 164/165）；apply_median 时反向整图流复用 median 算子；一致性/warp 反向分支输入随之切换
  - **倍率自适应 upsample 变体**：`shaders/flow_upsample_shader.h` 新增 `k_flow_upsample_scale_glsl/_hlsl`（采样 `s=(coord+0.5)·src/dst−0.5` 中心对齐双线性、幅值 ×(dst/src) 逐维缩放），专供反向整图批（levels≥3 时 4×/8× 正确）；原 2× 算子逐位不变；新增 `m_flow_upsample_scale_dispatcher`
  - **质量门**：1 个 P0（levels≥3 反向 upsample 复用 2× 算子坐标/幅值错倍）→ 修复轮（独立倍率算子）→ 复审 PASS；两测试目标 Release 编译 0 error

---

## [Unreleased] - 2026-10-02

### ✨ Added

- **R10 遮挡感知混合（DX12 合并多帧插帧，消除运动边缘拖尾伪影「面条」）**：
  - **新增着色器 ×2**（GLSL+HLSL 双变体）：`shaders/flow_consistency_shader.h`（前后向流一致性检测——沿前向流投影再沿后向流折返得往返误差，单 dispatch 一次产出正反两张 r32_float 可见性图）；`shaders/frame_blend_occlusion_shader.h`（5 绑定：双补偿帧 + 双 vis + 输出，不再读光流场；权重 w1=(1−t)·vis1、w2=t·vis2 归一化，sum<1e-4 回退固定权重 (1−t, t)，vis 在 coord 直读）
  - **R10b 勘误（用户实测反馈：运动边缘碎片化/果冻化）**：①可见性由二值硬阈值改为**软坡度线性衰减** `vis=clamp((k_vis_err_high−err)/(k_vis_err_high−k_vis_err_low),0,1)`（`k_vis_err_low`=0.5、`k_vis_err_high`=2.0——err<0.5 全可靠、>2.0 全不可靠、中间线性过渡，消除边缘逐帧 0/1 跳变的果冻感）；②blend 的 vis 读取由经 warp 目标点双线性间接采样改为 **coord 直读**（warp 用 coord 处的流，可靠度同定义于 coord；间接采样边缘错位 1~2px 致门控与内容错配 → 碎片化）；③blend 着色器不再读光流场，绑定 7→5（C++ 侧 `bindings_5`，每 pass 5 view，reserve=5×帧数）
  - **管线**：⑦½ 一致性批插在 median 批（R8）后、warp 批前，levels==3 合并路径同步次数 10→11；⑨ blend 批按 `config.occlusion_aware` 分支（遮挡 blend 读 vis 为跨批依赖，批间 end 同步保障）；新增 dispatcher `m_flow_consistency_dispatcher` / `m_blend_occlusion_dispatcher`
  - **门控**：`interpolation_config.h` 新增 `occlusion_aware` 字段（默认 true）&& DX12 `m_dx12_uav_load_additional_formats`——关闭或设备不支持时与 R9 行为完全一致（零新增开销）；GL 路径忽略该字段、行为不变
  - **缓存槽位**：`make_layer_slot` 的 kind 位段（4 位段 × 2 位）已满（kind=4 与 direction 碰撞），新增独立可见性段 `make_vis_slot(dir)` = 160/161，最大并存键 32 < LRU 容量 64
  - **质量门**：1 个 P0（GLSL image 函数参数带格式限定符——格式限定符仅合法于 layout() 内；GL 后端急切编译全部着色器，单处 GLSL 语法错误导致 OpenGL 后端 initialize 整体失败）→ 修复轮 → 复审 PASS；`test_cv_camera_interpolation` 编译 0 error（三条教训已登记 ADR）
- **R11 SAD 抛物线拟合亚像素光流（消除运动边缘碎片化）**：整数格点光流使双向 warp 边缘错位 ±0.5px，遮挡门控切换时运动边缘碎片化——`shaders/optical_flow_shader.h` 四个着色器（full-search/refine × GLSL/HLSL）：内联 SAD 重构为共享 `block_sad()`（语义逐位一致），argmin 后对 x/y 两轴独立抛物线拟合——`denom=sad_m−2·sad0+sad_p`，`denom>k_sad_parabola_epsilon`（1e-3）时 `delta=clamp(0.5·(sad_m−sad_p)/denom,−0.5,0.5)`，否则 0；±1 邻域越界先 clamp 回搜索范围再算 SAD（边界退化为有界单侧外推，无 NaN）；输出流=(整数 argmin+delta)。配置 `interpolation_config.h` 新增 `flow_subpixel`（默认 true），经 push constant（GLSL 1_8 / HLSL cbuffer 末位 int）传入两着色器，关闭时跳过 4 次额外 SAD、行为与 R10 完全一致；调用点 6 处全部传 `config.flow_subpixel`（GL 单帧×2、DX12 单帧×2、DX12 合并×2），GL/DX12 行为一致；下游兼容（flow_upsample 双线性、flow_median 分数中值、R10 一致性软坡度对分数流天然兼容，零改动）。质量门 PASS（零问题）；编译 0 error
- **R12 warp 符号方向修复（Fixed · P0 语义缺陷，根因级；R8~R11 的中值滤波/相邻对/遮挡门控/亚像素均为症状治疗，未触及病根）**：光流为前向流（GPU block_sad 与 CPU Farneback 均满足 flow(x)≈curr(x+f(x))），gather 反向重构正确采样点应为 s=x−t·F_fwd(x)；而 warp 原语（`motion_compensate_shader.h`，公共 API）实现为 `target=coord+flow·ratio`（加号），插帧调用点传正 ratio ⇒ warp(prev) 内容沿运动反向偏移 2t·d、warp(curr) 偏移 2(1−t)·d，t=0.5 时两副本相距 2d 且随 t 发散 → 面条/碎片化（静态区域 d=0 恒等不受影响，画面整体可用、仅运动内容出鬼影，长期未被发现）。**修复（调用点传负 ratio，公共原语语义不动）**，GPU 侧受影响调用点 7 处 + CPU 侧 2 处：DX12 合并插帧 2 处（−t / −(1−t)）、GL 单帧插帧 1 处、levels==4 回退与其他后端路径 4 处、CPU 路径 `frame_interpolation.cpp` 2 处（另 DX12 单帧 API 转发合并 impl 自动修复）。质量门 PASS；CPU 流方向核实：`cv::calcOpticalFlowFarneback(prev, curr)` 为前向约定，取负正确（frame_interpolation.cpp:41-50）
- **R13 levels==4 泛化 + vis 空间中值（快速移动边缘碎片化收尾）**：R12 修符号后慢动作已好，快速移动仍有边缘碎片化——两机制：①levels=3 全分辨率有效搜索 ±64px，快速位移撞上限；②遮挡带加宽时 vis 图逐像素跳变致 blend 权重碎片切换。**改动 1（levels==4 泛化）**：`generate_interpolated_frames_dx12_impl` 数组/循环/拒绝阈值泛化到 4 层——顶层 1/8 分辨率 full-search ±16 ⇒ 全分辨率有效 ±128px；单帧入口门控同步 ≤4；`make_pyramid_levels` 既有 clamp[1,4] 与小图降层保护（k_flow_min_level_dim=32）复用；demo `test_cv_camera_interpolation.cpp` pyramid_levels 3→4。**改动 2（vis 空间稳定）**：`flow_consistency_shader` 输出改单张 rg32f（x=vis_fwd/y=vis_bwd）；新增 ⑦¾ vis 中值批——复用 `flow_median` 着色器（rg32f 二维向量场语义泛化，x/y 分量独立 3×3 中值）对 vis 图做空间中值，消除遮挡边界逐像素权重碎片切换；blend occlusion 读中值后 vis（绑定 5→4）。批序列：基准 12 段（levels==4 occlusion=false）+ occlusion ⑦½⑦¾ 共 14；并存缓存键 38<64（槽位 160=vis 原始/161=vis 中值）。质量门 PASS（批数注释自洽、槽位无碰撞、vis 状态闭环 ✓）；编译 0 error
- **CV GPU 后端 4 轮强化（`src/CV/gpu/gpu_backend.cpp` + `include/CV/gpu/`，R1–R4）**：
  - **R1 DX12 补全**：`compute_optical_flow` / `motion_compensate` / `blend_frames` 新增 DX12 实现（此前仅 upscale 有 DX12 路径），提取公共脚手架 `Dx12ComputeFramework`（RAII，三段式提交：① 上传+UAV 过渡→提交等待 ② dispatch ③ 输入 staging 归位 COMMON + 读回拷贝→提交等待后读回）；修复两个继承缺陷——dispatch_global 非批模式自建命令缓冲立即执行，与上传混录同一段会先 dispatch 后上传（读回垃圾），输入纹理 storage_image 按 UAV 语义绑定，上传后须保持 UAV 状态而非 SRV（debug layer 报状态不匹配）。DX12 下 `generate_interpolated_frame` 插帧链路首次可用
  - **R2 大图切分保护**：5 个 compute 着色器（lanczos_upscale / optical_flow / motion_compensate / frame_blend / cas_sharpen）GLSL+HLSL 新增 `tile_offset` / `tile_end` 参数，整图纹理常驻 + 按 tile（保守上限 2048，设备上报 `max_compute_work_group_count` 非零时再按 组数×本地组 收紧）多次 dispatch；GL 补齐 `GL_MAX_TEXTURE_SIZE` 查询，超纹理上限（共用 16384 / GL 实测值）仍硬拒绝回退 CPU（tile 切分不解决纹理创建上限）。**同时修复存量 P0**：GL 路径 `set_uniform_int` 在 RHI 中只写不读、GLSL 命名 uniform 从未生效——全部改为 `push_constant_1_N` 约定（float 以 uint32 位表示传入，全 int），与 AI 模块约定一致，GL/DX12 共用 `make_xxx_push_constants`（与 HLSL cbuffer b0 布局严格一致）
  - **R3 性能优化（对接 RHI 大更新）**：GL 四 impl 迁移到 RHI 纹理（`create_texture` + `upload_data` + `bind_storage_image` + `readback_pixels`，废弃手工 glGenTextures/glBindImageTexture）；新增 `gpu_texture_cache`（GL 纹理 + DX12 staging 双 LRU，容量 8，键 `w|h|format|slot` 64 位编码——GL 槽位=绑定点（0/1 通用，光流 refine 另用 2/3），DX12 槽位=绑定点<<1|读回位）；DX12 command pool 成员复用（命令缓冲仍每次新建，D3D12 要求录制态干净）；`generate_interpolated_frame` GL 路径批处理（warp×2 录入 `begin_batch`/`end_batch_submit`，同步 5→4 次；DX12 因批内 image UAV barrier 缺失保持逐级同步）；激活闲置 `m_cas_dispatcher`，新增 `GpuBackend::cas_sharpen` / `ComputeManager::cas_sharpen` / `gpu.h` 对外入口（sharpness∈[0,2]、contrast∈[0,1] 夹取对齐 CPU，GPU 路径失败返回空 Mat 无 CPU 回退）
  - **R4 金字塔光流**：`interpolation::config` 新增 `pyramid_levels`（默认 2，clamp[1,4]，最粗层 <32px 自动减层）；新增 `k_optical_flow_refine_glsl/hlsl`（初值=上层 flow CPU resize×2，±2 像素局部搜索取 SAD 最小）；顶层复用 full-search；`pyramid_levels==1` 行为与旧版完全一致；DX12 检测 `TypedUAVLoadAdditionalFormats`（initialize 检测一次并缓存），不支持时自动回退 levels=1 并 `_war` 告警（refine 层对 initial_flow 的 R32G32_FLOAT UAV load 非保证行为）
- **CV 实时相机 demo ×2（`tests/cv/`，交互式 GUI，需摄像头硬件）**：
  - **`test_cv_camera_interpolation.cpp`**：`RgbCamera` 实时采集 + `CV::gpu::interpolate_frames(prev, curr, 3)` 插帧（factor=3，相邻帧间生成 2 张中间帧，帧率 3 倍），双窗口对比（原始帧 / 插帧）；帧缓存无新帧时跳过插帧（等新帧间隙仅响应 ESC），ESC 退出，退出时汇总平均处理帧率
  - **`test_cv_camera_upscale.cpp`**：实时采集 + `CV::gpu::upscale_by_ratio(frame, 2.0f)` 超分（scale=2.0），双窗口对比（原始 / 超分 2x），FPS 统计，退出时另打印首帧分辨率信息（原始 → 放大后）
  - **共同逻辑**：启动时经 `tests/cv/camera_probe.h` 薄转发库内置 `CV::enumerate_cameras`（探测 id 0~4，含读帧校验）列出可用相机，无相机打印提示后正常退出；默认第一台，argv[1] 可指定相机 id；GPU 初始化失败自动 CPU 回退并 `_war` 提示
  - **链接**：`tests/cv/CMakeLists.txt` 两个 demo 目标补链 `GLEW::GLEW` + `OpenGL::GL`（demo 经 gpu.h 引用 ComputeManager，拉入库内 gpu_backend.obj，其直接引用 GL 符号而 mylib_CV 未链 GLEW；tests/ai 有先例）
- **gpu.h 死头修复（`include/CV/gpu/gpu.h`，重要）**：该 header-only 便捷入口层此前从未被任何编译单元包含，API 迁移后陈旧失效——本轮修复三处：① `#include gpu_backend.h` → `gpu_backend_decl.h`（原路径命中 gpu_backend.h 的 header-only 死分支，inline 方法与库内 gpu_backend.obj 重复定义必 LNK2005）；② `interpolate_fixed` → `interpolate`（该函数已演化为 `result<vector<Mat>>` 重载）；③ `cas_sharpen` 转发恢复。两个 demo 目标编译作为可编译性验证（gpu.h 的 inline 函数首次全部实例化）。**教训（ADR 已登记）**：公共头变更的验证标准必须是「至少一个 TU 真实 include 并编译」——宿主库目标（mylib_CV）不含 gpu.h，此前四轮质量门均以 mylib_CV 编译通过作为验证，形成结构性盲区
- **RHI 后端显式注册（`GpuBackend::initialize`，重要）**：CV GPU 此前从未触发 RHI 后端注册——静态库链接时 `backend_auto_register` 静态实例可能被链接器裁剪，`is_backend_registered` 查询全部失败 ⇒ `select_backend` 返回 none ⇒ GPU 初始化静默失败（demo 全走 CPU，GPU 路径未生效）。修复：`GpuBackend::initialize`（所有 CV GPU 路径的统一入口，AI 侧 `full_trainer.h` 同类先例）开头调用 `rhi::force_register_all()`（幂等，重复注册被忽略，调用方无需感知注册细节）；`tests/cv/CMakeLists.txt` 两个 demo 补链 `$<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>` / `mylib_rhi_dx12`（force_register 定义在后端实现单元，普通静态链接被裁剪为 LNK2019，与 tests/ai 先例一致）
- **DX12 光流金字塔顶层输出 staging 类型修复（实机首测暴露）**：金字塔层级循环中 `bind2_staging` 的读回位误传 `refine`——顶层 full-search（`refine=false`）时创建了 **upload 类型 staging**（无 `m_readback_buffer`）并被用作光流输出下载目标 ⇒ `download_from_gpu` 告警「下载资源未就绪」、拷贝未录制 ⇒ `映射回读缓冲区失败`（每层一次，CPU 回退兜底）。修复：读回位改为 `!refine`（full-search 输出 = slot 5 readback，refine 初值流 = slot 4 upload，refine 输出 = slot 7 readback，各层尺寸不同键不冲突）；已核查其余 DX12 impl 的 readback 位与用途一致、retire 条件不受影响。GL 路径纹理无 upload/readback 类型之分，未受影响
- **R7 残影排查 + 多中间帧光流复用（实机反馈：果冻感已消、残影严重、插帧 7FPS）**：
  - **残影根因排查**：6 项逐项核对（upsample×2 / warp 正反 time_ratio / blend 权重 / 正反向光流绑定 / refine 初值传递 / CPU 语义对照）GPU 链路全部无误；真正根因在 demo 显示层——只发布最后一张中间帧，7FPS 下反复刷新同一张滞后帧。修复：中间帧 FIFO 轮流显示（每张至少一帧）+ 队列上限 4 丢最旧（显示停顿后不滞后）
  - **多帧光流复用**：`interpolate_frames(factor)` 原实现循环 factor-1 次调单帧链路（每次重算光流金字塔，18 次同步）；新增 `GpuBackend/ComputeManager::generate_interpolated_frames(prev, curr, factor, config)`——DX12 合并 impl 光流链算一次，warp 批 2N dispatch + blend 批 N dispatch 按 time_ratio 复用，**9 次同步产出 factor-1 帧**（同步次数与单帧相同）；`gpu.h` 的 `interpolate_frames` 改调多帧版（失败回退 CPU），对外签名不变；GL 路径暂循环单帧（注释说明）
  - **遗留**：块匹配光流整数位移（block 8）的 warped 帧块状伪影需亚像素细化才能进一步消除，属算法精度项后续轮处理
- **R8 光流中值滤波（实机反馈：边缘抖动仍明显）**：确认 warp 已是后向扭曲+双线性（motion_compensate_shader.h 无需动），边缘抖动根因=光流场整数量化+每像素独立 SAD 的孤立噪点。新增 `flow_median_shader.h`（GLSL+HLSL，rg32f 3×3 邻域 x/y 分量独立插入排序取中值，edge-preserving），插在光流链后 warp 前（仅 L0 最终层一次，正反 2 dispatch 同批，levels 全路径生效，同步 9→10）；DX12 median 读 rg32f 依赖 TypedUAVLoadAdditionalFormats，按 apply_median 门控（不支持则跳过滤波直读原流）；GL+DX12 双路径接入。残余 ±0.5px 量化抖动属块匹配本质，彻底消除需 SAD 抛物线亚像素拟合，后续按需处理
- **R9 帧队列相邻对 + 中间纹理入缓存（实机反馈：14.3FPS 边缘抖动，用户诊断"插帧两帧相隔太远强行光流"）**：
  - **根因确认（用户洞察正确）**：工作线程"取最新帧对"使 prev/curr 实际间隔 2-3 个相机帧（~87-120ms 位移），超出光流 ±16px 搜索设计假设（按相邻帧 33ms 位移）→ 光流错误 → 边缘抖动，且 time_ratio 时间轴错乱。修复：demo 改共享 FIFO 帧队列（上限 8 丢最旧），工作线程取**头部相邻对**消费（恢复 33ms 相邻位移），取对前积压清到剩最新一对（跳帧语义，显示仍偏新）
  - **中间纹理入缓存**：LRU 容量 8→64（全库共享余量）；缓存键 slot 位宽 4→8 位（format 移 bit8），新增逐层段 `64+level*16+dir*8+kind*2` 与逐帧段 `128+i*8+kind*4+dir` 独立编码（levels=3/N=4 最大并存 30 键），插帧中间纹理全部走缓存复用，消除每帧 ~14-22 次 CreateCommittedResource 堆分配；⑩段统一状态闭环（全部缓存纹理末态归位 COMMON，下帧 UAV 过渡 StateBefore 成立）；N>4 逐帧输出退局部持有兜底
  - **质量门查获 P0**：GL 路径 9 处按值接 `unique_ptr&` 返回值（C2280，增量编译假象掩盖）——干净重编译验证修复
- **R5 DX12 插帧合并提交（`src/CV/gpu/gpu_backend.cpp`）**：实机测试发现插帧处理超采集间隔（果冻感）。新增 `generate_interpolated_frame_dx12_impl` 合并提交：新增 `flow_upsample_shader.h`（GLSL+HLSL，rg32f 双线性×2 上采样初值流，层间不再回 CPU resize）→ RHI 批模式分组合并（正/反向光流无依赖合批、warp×2 合批）→ 同步 21→7 次（levels==2）
  - **质量门查出 P0 并修复（关键陷阱）**：批内多 pass 的 texture view 若为局部对象，pass1 析构后 pass2 新建恰好同地址（`make_unique` 堆 LIFO），而 RHI 描述符缓存指纹用 view 对象指针 ⇒ 反向 pass 错误复用正向 pass 描述符集（反向纹理永不写入，静默垃圾）。修复：批内多 pass view 创建即入 `view_keepalive` 容器保活至批尾（`run_batch` 内，析构晚于 `end_batch_submit` 的 `submit_and_wait`）；插帧中间纹理 8 个改为局部持有不走缓存（LRU 容量 8 不够，避免驱逐悬垂）
- **R6 levels==3 泛化 + demo 异步显示流水线**：实测 R5 后仍 ~10fps，主因 levels=2 顶层 320×240 全搜索 ±16 穷举 ≈ 540 亿次 SAD 运算（算法量级）。合并实现泛化支持 levels==3（顶层 160×120，运算量降 30 倍）：① 上传 → ② full-search（L2 正反）→ ③~⑥ [upsample 批 + refine 批]×2 → ⑦ warp → ⑧ blend → ⑨ 读回 = 9 次同步；levels≤2/1 回归不变；demo 显式 `pyramid_levels=3`（库默认 2 不动）
  - **demo（`tests/cv/test_cv_camera_interpolation.cpp`）异步显示流水线**：工作线程（条件变量等新帧 → 取最新帧对 → 锁外插帧 → 发布结果，覆盖式丢帧不排队），主循环只显示最近完成结果不被插帧阻塞（果冻感直接解药）；`imshow` 仅主线程；FPS 拆「采集显示 / 插帧完成」两个统计

---

## [Unreleased] - 2026-10-01

### ✨ Added

- **CV 着色器存放重构 + 双目相机 StereoCamera（提交 `61cdbae5`）**：
  - **着色器拆分**：`include/CV/gpu/compute_shaders.h`（原 470 行单一着色器大文件）拆分为 `include/CV/gpu/shaders/` 每着色器一文件（`lanczos_upscale` / `cas_sharpen` / `optical_flow` / `motion_compensate` / `frame_blend`，各含 GLSL+HLSL 双变体，`k_` 前缀常量，`namespace CV::gpu::shaders`，AI 神经网络模块风格文档头）；`compute_shaders.h` 保留为门面（`gpu_backend_type` 枚举 + `get_xxx_shader` 选择器转发）⇒ `src/CV/gpu/gpu_backend.cpp` 零改动
  - **双目相机**：`include/CV/camera/stereo_camera.h` + `src/CV/camera/stereo_camera.cpp`（已登记 `src/CV/CMakeLists.txt`），`StereoCamera : public CV::CameraBase`：
    - **布局**：`stereo_layout{automatic, top_bottom, left_right, dual_device}`；init 按 2× 单目分辨率打开设备并读回实际分辨率自动判定拼接方向；显式 layout 强制校验；`dual_device` 仅预留接口
    - **采集**：采集循环拆分拼接帧为左右目（成对缓存单 mutex，无撕裂）；`get_left_image` / `get_right_image` / `get_depth_image` 三种取图接口
    - **深度**：自持专用深度计算线程（条件变量唤醒，GL 上下文线程独占）：GPU 路径 RHI OpenGL compute（着色器 `include/CV/gpu/shaders/stereo_depth_shader.h`，SAD 块匹配，tile 16×16 + 共享内存，block_size≤16、视差范围≤96，`push_constant_1_N` 全 int）；GL 不可用或 dispatch 失败自动回退 `cv::StereoSGBM`（CPU），失败日志仅首次打印；DX12 路径预留分支待实现
    - **内存**：runtime 内存池（BufferPool + MemoryToken）用于左右拆分与深度中间缓冲，对外交付 cv::Mat 拷贝
    - **参数**：`stereo_depth_params` 可 `set_depth_params` 动态调整（加锁快照），`block_size<3` 自动钳到 3
  - **质量**：MSVC `cl /Zs /std:c++20` 语法验证通过；经两轮质量门审查（第一轮 3 阻断已修复）
- **CV 相机枚举辅助函数（提交 `e112f398`）**：`CV::enumerate_cameras(max_probe=10, refresh=false)`（[camera_base.h](include/CV/camera/camera_base.h)）——探测索引 0..max_probe-1（`cv::VideoCapture` 打开判定 + 读帧探测，分辨率钳 640x480），结果入函数内 static 缓存（mutex 保护）返回只读引用，`refresh=true` 强制重探；虚拟设备 isOpened 但无帧仍记录并 `_war` 提示；注释说明阻塞时长与引用失效风险

---

## [Unreleased] - 2026-09-28

### ✨ Added

- **CV 绘图子模块 `CV::plot` + `CV::io::save_image` 落盘补全**：
  - **plot**：`include/CV/plot/plot.h` + `src/CV/plot/plot.cpp`（已在 `cv.h` 注册）；纯面向过程 4 个自由函数 `draw_line_chart` / `draw_confusion_matrix` / `draw_dataset_distribution` / `draw_charts`（`std::variant` 混合多图拼版，`cols<=0` 自动 `ceil(sqrt(n))` 网格），POD 配置（`line_series` / `line_chart` / `confusion_matrix_chart` / `distribution_chart` / `plot_config`）
  - **自动推导**（用户只传数据）：轴范围 5% padding（min==max 时 ±1）、nice 刻度 `{1,2,5}×10^n`（4~8 个）、10 色调色板按子图内序号取色、≥2 序列自动图例、点数≤50 画点、混淆矩阵蓝白渐变（强度>0.5 反白）、分布图自动统计计数 + 柱顶标数
  - **save_image 补全**（原为未实现占位）：引入官方 `stb_image_write.h` v1.16（`include/` 根）；按扩展名分发 png/jpg(quality=95)/bmp；BGR/BGRA→RGB/RGBA 转换；自动建父目录
  - **错误处理**：全走 `mylib::result<cv::Mat, cv_error>` / `mylib::result<bool, cv_error>`；中文标签（Hershey 无字体渲染）`_war` 提示并以序号降级
  - **修复**：`plot.cpp draw_text_rotated` ROI 越界 bug（先与画布求交再平移局部坐标切片）
  - **测试**：`tests/cv/test_cv_plot.cpp` 19 用例全通过（含 save_image 落盘、错误分支、越界回归）

- **R5 · 阶段A soft 线性下限（方案甲）+ 附带（提交 `e491ed4b`）**：
  - **本体**：阶段A soft 改 `max(pow(iou/iou_best, soft_gamma) × iou_best, soft_floor × iou)`，新键 `soft_floor` 默认 0.5（[0,1] 合法、`0`=关闭逐位退化 R4、<0/>1 拒收）——修 R4「conf 最佳锚 t 被分层压死 → 100 轮好框消失」；主导权交叉点 `r = floor^(1/(γ-1)) ≈ 0.8706`
  - **附带**：顶升观察日志补 `cx/cy/iou`；阶段A 心跳补 `ema/neg/thr` 诊断字段
  - **测试**：`test_assigner` 29→34；hex 基线 `0x41B8CA1C` 不动（后续 R6 再 34→37）
  - **手算勘误记录**：`(0.9/0.95)^6×0.95 = 0.686811`（非 0.686377）；`(0.8/0.95)^6×0.95 = 0.338783`

- **归因实验（B1/B2b，配置驱动，预设键切换）**：
  - **B1**（`top_boost_negmax=-1` 纯阶段A）：废框 170 轮压到 0.1，但好框 conf 阴跌止不住 ⇒ 阶段B 为废框平台（260 轮卡 0.29）主因、顶升为好框保框必需
  - **B2b**（`beta` 6→2）：negMax 从停滞变持续下降（279 轮 0.29、趋势 400 轮内 <0.25）、好框 0.95 稳 ⇒ **换人托底假说成立**（阶段B align 选样 β 锐化频繁换人 → 高 conf 前正样本转负托底 negMax）
  - **中途证伪记录**：「正样本总质量 Σt → 负样本平衡点」模型被 B1 证伪（阶段A Σt 更高反而压得动）

- **R6 · align EMA 滑窗 + q_ema 加权负样本（质量门 PASS + 训练验收）**：
  - **A · `align_ema`**（λ 默认 0.9，[0,1) 合法、`0`=关闭）：per-anchor `q_align_` 对齐记忆（align 算完后/选样前更新，候选 `λ·old+(1−λ)·代表 align`、非候选衰减，两阶段都积累、空 GT 路径同款），阶段B **选样键由本轮 align 改为 `q_align`**；w/soft 仍用本轮 align 不变
  - **C-soft · `falloff_boost`**（k 默认 5.0，≥1 合法、`1`=关闭）：非正样本 `target_weights = 1+(k−1)×q_ema`（q_ema 更新前取值、空 GT 不填）；loss 两路径（`compute_loss_impl`/`with_grad`）负样本值 ×w 且 **with_grad 梯度 ×w**；**`÷na` 全局分母与正样本链不动**（局部权重，区别于历史「全局改 na 灭框」实验）
  - **白名单 11→13 键**；`test_assigner` 34→37、`test_yolov8_loss` 25→27、`test_dag_trainer` 8；hex 不动；零 warning
  - **beta=2 预设定稿（B2b 转正）**：模块默认 β 仍 6（配置驱动），预设 `loss.params` 覆盖为 2
  - **训练验收**：280 轮废框全部抑制（B2b 同轮次 0.29）、好框 0.91 稳不崩；门开瞬时回升为 soft/w 公式切换的一次性瞬态
  - **旧用例适配**：`test_assigner` 用例 2d 显式传 `soft_floor=0.0`——其主题即 R4 纯幂律，`0`=关闭为规格语义

### ⚠️ 已知问题

- **日志系统两缺陷（新登记，未修）**：
  - ① `print.cpp add_log` 队列满 `pop()` 丢最旧行——万行/秒吞吐下一次性日志（如「阶段切换首次」「顶升观察」）会丢；R4 修了「写失败不丢」但未修**溢出丢弃**
  - ② `LogFileManager::clean_old_archives` 把分段 `log_*.log` 当归档按 `max_archive_count` 删除（与归档名形态撞车）

## [Unreleased] - 2026-09-26

### ✨ Added

- **TAA 还原 + CQGLW_TAA 两阶段分配器（新默认）**：
  - **R1 · TAA 还原**：`task_aligned_assigner` 删除「预测框中心∈GT」硬门控、`min_iou`、`center_weight` 三键，回退为纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化）；`yolov8_loss` 删除 top_boost 状态机与 `num_pos==0` 贪心兜底，但**保留通用 w 消费钩子**（`t = soft×w`、box/DFL×w、分母 `num_pos → Σw`；task_aligned 恒不填 `target_weights` ⇒ w≡1 逐位官方）；质量门修复：best_align/best_iou 仅统计 in_gt 候选
  - **R2 · CQGLW_TAA 新默认分配器**（`cqglw_taa_assigner.{h,cpp}`，注册于 builtin_registry）：两阶段状态机——阶段A 按 GT 类置信度选 Top-K（废框进得来）+ CIoU 中心距几何门控 `w_geo = clamp(1 − ρ²/gt_diag², 0, 1)`（分母 = GT 自身对角线；stop-gradient；ρ 走 `core::ciou_center_dist2`（`include/AI/neural_network/core/ciou_geometry.h`）与 ciou_forward/ciou_grad 单一事实源）；negMax EMA（一步滞后、初值 1.0 = 门关）< 0.5 后进阶段B：按 `align = score^α·IoU^β` 选样 + 对齐度损失加权 + per-anchor **q_ema 持续质量记忆**顶升 `soft_B = min(1, q_ema/gtmin)`（先算 soft 后更新记忆、非正样本 β 衰减——防顶废框/顶框飘逸）；`num_pos==0` 贪心兜底 soft=w=1；诊断插桩全 `_log` 落盘
  - **配置驱动穿透**：`assigner_type` 与白名单键跨 setup **累积**（`setup_assigner_type_` / `setup_assigner_params_`，缺键保留旧值）；`TrainConfig` 四字段 optional（`assigner` / `top_boost_negmax` / `ema` / `gtmin`）+ 后加 `boost_ema` / `soft_gamma`——**空 = 不注入**；优先级 `cfg.assigner_params` > TrainConfig 显式 > 网络 JSON `loss.params` > 模块内建默认；白名单 **10 键**（R5/R6 后 13 键）；死字段 `bool top_boost` 已删；默认分配器三处切 `cqglw_taa`（TrainConfig.assigner / loss setup / YOLOV8N_JSON 预设）
  - **R3 · 拆泵与观测落盘**：阶段A soft 曾用 `score/best`（置信度泵，实测正样本均 t=0.879、negMax 300+ 轮才 <0.5）→ 改 `soft=iou` 拆泵；阶段B 顶升改 q_ema 记忆
  - **R4 · 质量分层**：阶段A soft 再改 **质量分层** `soft = pow(iou/iou_best, soft_gamma) × iou_best`（`soft_gamma` 默认 6.0，正样本均 t 降到 0.328，塌陷提速、EMA 门历史首次打开 ema=0.4885）
  - **共享几何源**：`include/AI/neural_network/core/ciou_geometry.h` 提供 `ciou_center_dist2`，与 ciou_forward/ciou_grad 同源，消除 ρ² 计算重复
  - **测试**：`test_assigner` 29、`test_yolov8_loss` 25、`test_dag_trainer` 8；task_aligned hex 基线 `total=0x41B8CA1C box=0x3F551B71 dfl=0x41300FC2`

- **R4 · `print.cpp` 日志 size 分割死锁修复**：
  - **问题**：持 `file_mutex_` 重入归档，49 次全失败从不分段
  - **修法**：检查不持写锁、先 flush 后分割、写失败不丢条；小阈值实测 3000/3000 行不丢
  - **R4 训练验收发现的新问题 → R5 方案甲（已于 2026-09-28 段实施）**：分层把「conf 最佳锚」（val 可见框来源，iou 低于 per-GT best）的 t 压到 ≈0.304 → 100 轮跌破检测线 0.25 好框消失、坏框上位

### ⚠️ Removed

- **TAA 还原移除项（由 cqglw_taa 承接或随还原移除）**：
  - `center_weight` 三键（`center_weight` / `center_sigma` / `center_weight_min`）与 `AssignerResult.target_weights` 的 task_aligned 填充——权重钩子保留，task_aligned 恒 w≡1
  - `min_iou` 键与「预测框中心∈GT」硬门控
  - `top_boost` 三键中 loss 侧的 `bool top_boost` 状态机与 `TrainConfig` 同名 bool 字段——门控语义并入 cqglw_taa（negMax EMA 降阈），键名 `top_boost_negmax` / `top_boost_ema` / `top_boost_gtmin` 沿用为白名单键
  - `yolov8_loss` 内 `num_pos==0` 贪心兜底——由 cqglw_taa 的 `greedy_fallback` 承接

## [Unreleased] - 2026-09-22

> ⚠️ 本段所述 center_weight / top_boost / min_iou / 预测框中心门控已于 2026-09-26 还原移除或由 cqglw_taa 取代，仅作历史记录（见上段）。

### 要点

- **YOLOv8 训练 TAA 中心距离权重（可选，默认关闭）**：对 TAA topk 正样本按距 GT 中心远近制衡，`w = clamp(exp(-d²/2σ²), w_min, 1)`；**分配结果不变，权重只调制损失**（box/DFL 损失与梯度 ×w、正类 soft 标签 `t=soft×w`、分母 `num_pos→Σw`）；`AssignerResult` 新增 `target_weights` 字段（空 = 未启用）；CPU 向量化内核 `exp_neg_clamp`（AVX-512F/AVX2/标量三级路由）+ `center_weight_shader.h`（GLSL+HLSL，尚无调度方）；配置文本链路补全（parser 接受 JSON 布尔、`read_float/read_int/read_bool` 增加 double 回退）
- **top_boost 最佳锚点开顶（默认开启）**：修「负样本废框全抑制后（negMax≈0）完美预测框置信度仍降」——soft×w 天花板使最佳正样本 target<1、`÷na` BCE 成唯一剩余梯度。negMax 的 EMA（α=0.9）低于 0.5 时，每 GT 对齐度最高的正样本正类 target 提为 1.0；EMA 门控防多图反弹振荡/诈0误开门；`test_yolov8_loss` 20/20 → 22/22
- **R1–R6 空闲机墙钟验收**：DX12 bs=1 3.1→0.5s（目标 ≤1.5 ✅）、bs=16 5.1→3.8s（目标 ≤4.5 ✅）；GL bs=1 0.7s 持平、bs=16 9.3→10s（+0.7s，接近噪声待复测）；合入 `257fb47a`（R1）→ `d0a78277`（R2/R3/R5/R8）→ `e5f0c258`（R4/R6）；R7 未做
- **R1 · RHI P0 · DX12 传输同步**：三段 CPU wait → 队列侧 fence 衔接（专用 `m_transfer_fence` + `submit_transfer_three_phase`，阶段间 GPU `queue->Wait`、CPU 仅终点阻塞一次；开关 `k_use_transfer_queue_wait` 可回退）；`fence_wait` 3092→1276（↓58.7%）
- **GPU 常驻训练性能优化 P0–N3**：硬约束 C1 设备一致性 + C2 最小上下载；三段式训练步、参数梯度批尾读回、DX12 批量上传窗口、upsample/Detect 半 GPU、关批 drain + Epilogue multi 下载、UAV barrier 缩窄；`fence_wait` 23732→3092、`batch_split` 300→150；DX12 绝对秒数 N1–N3 后未再进一步 ⇒ 剩余嫌疑转向 RHI 基层同步/命令提交模型（只读排查）；方案 `docs/compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md`
- **D5 已修：DX12 池化反向 gather 化 + 门禁开闸**：`pooling_shader.h` 四个反向着色器由「散射 + CAS 原子加」改 gather 式（每输入一线程、无原子），MaxPool 覆盖窗口重扫 first-max（与 CPU `val > max_val` 逐位一致含 ties）；宿主 `dispatch` 改 `bc*in_h*in_w`、`dx` 改结构化视图；门禁 `pooling_gpu_backward_trusted_on_active_backend()` 改恒真。D5 根因（CAS 重试环 `out original` 误判 ⇒ 精确 2×）随原子路径移除。实测 `test_gpu_pooling_backward` 24/24（DX12 重叠 MaxPool max_diff=0）
- **SPPF GPU 反向子链顺序颠倒 + 编排算子漏下发设备 + DX12 TEMP-PROBE 清理**：① `SPPFOperator::backward_gpu_tensor` 的 `cv1/cv2_chain` 数组写 `{silu,bn,conv}` 却倒走 ⇒ 实际 conv→bn→silu，BN 收 `4*oc` 梯度报形状不匹配；改正序与 CPU/C2f 一致。② `forward_device` 漏 `push_device(slice_op_/add_op_)` ⇒ 反向累加静默走 CPU；补齐。③ DX12 TEMP-PROBE 清理（删 InfoQueue 全量 `|ERR|` 转储、调试层恢复仅 `_DEBUG`、buffer `InitialState` 改 `COMMON`）。GPU 相关 22 项测试全绿
- **YOLOv8 单图 87% 废框排查（长跑实证 + 冻结项）**：`format_loss` 增加只读诊断 `pos`/`negHi`/`negMax`；87% 框实为高置信负样本（`negMax≈0.87`）；单图 500 epoch 计划、epoch 300 已 `negHi=0`、`negMax=0.256`——不改 `÷na`/负样本 BCE/soft 公式也能压掉。**冻结项（勿再动）**：cls 单独 `÷tss`、关闭 `cls_loss_on_negatives`、box/DFL×soft、去掉 DFL clamp 线性旁路（均曾导致零框或真框消失）
- **AI Tool 模块**（`AI/tool/`）：外部 Python 工具的发现、环境准备、执行框架（扫描 `res/tools/` → 获取元信息 → 自动 venv + 依赖 → `ToolExecutor::execute()` 返回 JSON）；`python/venv.hpp` 新增无状态多环境 API（`venv_env`/`venv_check`/`venv_create`/`venv_install_deps`/`venv_run`，旧全局单例 API 保留向后兼容）；`comm::shell_w` 宽字符执行（修 PowerShell 引号嵌套 + 中文路径崩溃）；`python::uv()` 自动发现（`Get-Command uv`）
- **GL 绑定镜像隐式路径脱节修复（P5 实现 `c2fc3ec2`）**：`gl_bind_state.h` 自述不变式「所有绑定都登记到镜像」被两条不经 `gl_bind_cached` 的隐式绑定路径（`gl_texture` 构造函数与 `upload_data` 裸绑/裸解绑）违反 ⇒ 镜像停留旧句柄 ⇒ 后继 `gl_bind_cached` 误判命中跳过 `glBindTexture`（静默错值）。修法：新增 `gl_bind_key`/`gl_bind_state_set`/`gl_bind_state_erase_key`/`gl_current_texture_unit`；`gl_resources.h` 绑端 erase、解绑端 set(0)（两端都做——之间存在抛异常点）；只修单条目而非全量失效（避免 UI 热路径性能退化）。**口径**：本项只证明机制可达（探针为构造场景），未找到生产链实际错值证据 ⇒ 一律按「潜伏」陈述；原登记「8 处绕过路径」经重测实为 1 处活跃 + 零生产调用者 + 结构安全，不得写成「修了 8 处」。新增探针 `tests/rhi/test_gl_bind_state.cpp`（三态：未修 0/4 → 修后 4/4 → 反例恰好 4 红）。残留未修：`gl_texture::bind(unit)` 自身不登记镜像（依赖调用点顺序）、镜像无 context epoch、`gl_descriptor_set.h` 反向缺口
- **灵枢 UI/流式增强**：「思考」开关 + 流式输出（`stream_callbacks` 增量回调、SSE `chat_stream`、仅真实回复落盘）；UI 库 `control::model` 裁剪矩形（`set_clip_rect`/`clear_clip_rect`）+ `scene.on_wheel` 滚轮兜底；消息区滚动 + 思考折叠；`window_manager` 创建窗口前 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`（修 Windows 候选窗不显示）；LLM 后端惰性构建；HTTP 复用死连接修复（`http_client` 新增 `release_conn()`，LLM 客户端关闭 keep_alive）

---

## [1.14.34] - 2026-09-18

### 池化反向全链路（P3 实现 `29b00426` + 修复轮 `6510b342`）

**本体（`29b00426`）**：
- GLSL 反向核改核心 `atomicCompSwap` CAS 循环（原裸 `atomicAdd(float)` 在本机驱动三浮点原子扩展实测均不可用，编译失败）
- GPU 前向补齐输出几何（D2）：`forward_device` 在 `run_gpu_forward` 之前用新增 `derive_out_hw()` 写 `out_h_/out_w_`——此前 fresh 实例恒为 0 ⇒ 反向 dispatch 0 组（返回 success 的全零梯度）/ AvgPool 整数除零
- GPU 前向后 CPU 反向缓存失效（D3）：GPU 成功分支清空 `cached_input_`（MaxPool 另清 argmax 索引），`backward()` 门禁收紧 ⇒「GPU 前向 → 取回缓存 → CPU 反向」对 MaxPool 响亮失败、对 AvgPool 可用且正确（语义不对称已核实）
- 新增 `MaxPoolOperator::backward_gpu_tensor` / `AvgPoolOperator::backward_gpu_tensor`（梯度进、dX 出、全程不出 GPU）

**修复轮（`6510b342`）**：
- B（guard-only）MaxPool 反向补「驻留输出缓存同源」守卫（`gpu_output_cache_` 元素数 ≠ `bc*oh*ow` ⇒ `failure(unavailable)`；防陈旧 y 定位 argmax ⇒ success + 全零 dX；AvgPool 反向核不绑 y ⇒ 守卫只适用 MaxPool）
- D（M-6）通用池化前向核「窗口内零个有效元素」与 CPU 参考对齐（Avg `0/0=NaN`、Max `-FLT_MAX` → 均改 `0.0f`；Max 分支不可达 ⇒ 对称修正、零覆盖）
- C（D4）HLSL 池化反向 CAS 三参 → 四参（`(dest, compare=旧值, value=新值, out 原值)`，与 GLSL `atomicCompSwap` 参数序对齐；编译阻塞解除但**数值仍不对** ⇒ 新登记 D5，不得读作「DX12 池化反向已可用」）
- A 诚实性修正（更正「两侧语义现已同构」过宽表述、台账口径、删恒真空断言、GL 扩展探针加 `is_initialized()` 前置校验）

**验证**：`test_gpu_pooling_backward` 15/15、`test_gpu_pooling` 4/4、`test_gpu_backward_tensor` 18/18、`test_gpu_c2f` 22/22（loss 轨迹 max_diff 逐位不变）、`test_gpu_concat_layout` 16/16。

**D5 登记（根因口径，P3 勘误轮更正）**：DX12 池化反向编译已通、数值仍错（真机 max_diff 0.993/0.110778，`gpu_maxabs` 恰为 2 倍）。已排除：值路径损坏（同一 UAV 视图 Load/Store 往返正确）、重复派发/线程体重复执行；未判别：CAS intrinsic 在本仓 UAV 描述符下的行为 ⇒ 缺陷只可表述为「**定位于 CAS 原子路径**」。「修复方向在 RHI 侧、不在 shader 文本内」已被证伪（shader-only 变更在零写竞争几何下数值正确，但不能推广到一般重叠窗口）。⇒ **（✅ 已修 2026-09-22：gather 化 + 门禁开闸，见 [Unreleased] - 2026-09-22）**

---

## [1.14.33] - 2026-09-18

### 灵枢 · AI 桌面助手 — 后端服务 + 模型选择器 + 对话持久化 + Bug 修复

**新增功能**：
- AI 后端服务接入：`llm_chat_service` 实现 `chat_service` 接口，接入 `AI::llm` 多后端框架（OpenAI / Anthropic / MiMo / LMStudio），替换 stub 占位
- 模型选择器（向上弹出滚动列表 + "连接新 API" 入口）；API 配置弹窗与持久化（`api.config`）；对话持久化（`chat_history.json`）；对话文件保存（`res/message/chat/` 按会话分文件）
- 消息气泡动画（思考中指示器）；Ctrl+V 粘贴；IME 中文输入

**Bug 修复**：气泡白条（label 背景色 `alpha=1`）、气泡跨视图隐藏、弹窗启动误显示/定位、`stoi` 崩溃保护、**API 认证缺失**（`llm_http_client` 新增 `set_default_header()`，各后端按 Bearer / x-api-key 设置认证头）、对话路由到 stub。

**库级修复**：`llm_http_client` 暴露自定义请求头能力；`sdl2_event_converter` 补 `convert_sdl_modifiers()`（修 Ctrl/Shift/Alt 修饰键丢失）；`chat_service` 接口新增 `set_api_config()` 虚方法。

---

## [1.14.32] - 2026-09-17

### 修复 Concat GPU 前向的「非拼接维度」与「形状×元素数」一致性缺口（违约形状曾越界读且静默返回 success）

- **根因（两扇门，同属「越界读 + 返回 success」伤害类）**：`ConcatOperator::forward_multi_device` 宿主侧只按各输入 `shape[dim_]` 收集 `dim_sizes`，而 GPU 核定位源元素用的 `prefix`/`suffix`/输出尺寸一律取自 `inputs[0]` ⇒ ① 非拼接维度不一致时越界读；② 形状×元素数不一致时同形越界（声明形状自洽的输入在 `has_shape()` 分支直接 `continue`，绕过唯一能发现不一致的元素数反推分支；全库无任何位置强制 `prod(shape_) == element_count_`）。两者都返回 success、输出仍在 GPU，而 CPU 前向同形下响亮拒绝 ⇒ GPU 比 CPU 更宽松。
  - ⚠️ **口径（不得写成已证缺陷）**：本项属 **guard-only（防护性）**——全库 `set_shape()` 35 处调用点逻辑自洽、未找到 shape↔count 不一致的生产者；修的是「同一伤害类的另外两扇门」，不是已发生的越界事故。`prod == 0` 安全性依据是**读界论证**（核内可读下标上界恒为 `prod(shp)-1`）。
- **修法（单一出口）**：`dim_sizes` 收集循环内补守卫——形状来源统一为 `gpu.shape()` → 否则 `cpu.shape()`；rank 不等 / 任一非拼接维不等 / `prod(有效形状) != element_count()` 一律 `return cpu_fallback()`，与「非全 GPU」共用唯一出口；`cpu_fallback` lambda、shader、push constant 一行未改。
- **验收**：`test_gpu_concat_layout` 16/16（修复前红 `ok=1 took_shader=1`、修复后绿 `ok=0 took_shader=0`；两次独立反例实验各恰好 1 条红 + 逐字节还原）；`test_gpu_c2f` 22/22；基线未移动（逐位不变）。
- **残留（未修，已登记）**：**R-1【Important】`cpu_fallback` 本体对 shape↔count 不一致是盲的**（无 cpu 镜像时补 0 ⇒ 返回「形状自洽的零填充 success」）——建议下载分支重建 `Tensor(shape)` 前校验 `host_data().size() == prod(shape)`，与 P1-R 同源宜合并评估；M-2…M-8 若干 Minor（死条件防御、用例 DRY、无 GL 机器真空跑 PASS 高估覆盖、未加 DX12 版用例等）。

---

## [1.14.31] - 2026-09-17

### 修复 BatchNorm 训练态 GPU 前向不清自身 CPU 反向缓存（第 2 个 batch 起的静默陈旧梯度）

- **根因**：训练态 BN 的 GPU 前向是唯一「不写自身 CPU 反向缓存」的前向形态（有意避免批量录制批内强制 GPU→CPU 同步），而 `sync_cpu_backward_cache_from_gpu()` 快速路径与 `backward()` 惰性取回入口都以「`cached_xhat_` 非空」早退 ⇒ 判据退化为一次性闩锁 ⇒ 第 2 个 batch 起沿用第 1 个 batch 输入算出的 x̂/inv_std/统计量、却对本轮 dy 求导（**静默陈旧梯度**；正向输出仍对，缺陷只在「GPU 前向 → 回退 CPU 反向」链上）。conv2d / silu / C2f 早已是「每轮前向重置」契约，BN 是遗漏项。
- **修法**：训练态 `forward_gpu_impl` 在两次 dispatch 都成功后清空 `cached_xhat_`/`cached_inv_std_`/`cached_batch_mean_`/`cached_batch_var_`（失败路径不清——失败会回退 CPU 前向，保留上一轮缓存才可用）；只失效 CPU 缓存、不动 `gpu_*` 驻留缓冲 ⇒ GPU 反向零传输复用不受影响。
- **验收**：新增 GL/DX12「同一实例两轮不同输入」用例 + `test_gpu_c2f` 两轮用例第 2 轮换 seed（修复前红 `0.799752`/`0.787148`，阈值 `1e-3f`）；`test_gpu_batch_norm` 5/5、`test_gpu_c2f` 22/22、`test_dag_trainer` 6/6、`test_optimizer` 9/9；基线未移动（逐位相同）。
- **残留（未修，已登记）**：I-2【Important】`gpu_bwd_buffers_valid_` 只置真、从无复位（P2 的镜像；可达性为未做运行时复现的推断）；无 DX12 设备时新用例恒真空跑 PASS 而非 SKIP；窄场景语义由「陈旧缓存错值」变为「形状校验失败 + 下游 `_war` + `continue` 静默丢弃该算子反向」——方向正确但属行为迁移，日志判读须区分「静默丢梯度」与「静默错值」。

---

## [1.14.30] - 2026-09-17

### AI Client 全量重构

- **Changed**：删除 Ollama 后端；LM Studio 改用原生 API（`/v1/models`、`/v1/load`、`/v1/unload`，不再继承 openai_client）；`llm_http_client` 从 cpp-httplib 切换到项目自有 `network::api::http_client`；所有后端支持 `list_models()` 动态拉取模型列表；`client_pool` 接入 `runtime::thread_pool`、`llm_http_client` 接入 `MemoryToken`、`factory` 接入 `runtime::registry`
- **Added**：`llm_model_info` 统一模型信息结构（含 `from_openai_json` / `from_lmstudio_json` / `from_anthropic_json` 解析器）；`llm_sse_parser` 模块（chunked transfer decoding + SSE 事件分发，自动识别 OpenAI/Anthropic/MiMo 格式）；`lmstudio_backend.h`（支持模型加载/卸载/GPU 层数配置）；配置文件 `lmstudio` 区块；环境变量 `LLM_LMSTUDIO_BASE_URL`
- **Removed**：Ollama 后端；cpp-httplib 依赖（AI client 模块内）

---

## [1.14.29] - 2026-09-17

### 大庚剑阵：挂载手势识别按钮 + ORB 后规则检索引擎

- **手势规则检索引擎**（`gesture_rule`/`gesture_result`/`gesture_rule_engine`，匿名命名空间）：ORB 关键点分布 → 手势模糊匹配——① 响应值中位数过滤背景噪声；② 粗网格密度聚类圈出手部区域；③ 特征提取：指簇数量 / 横向散布 / 紧凑度；④ 规则表模糊打分（指簇 50% + 散布 25% + 紧凑度 25%，阈值 0.55）；⑤ 滞回防抖：连续 5 帧一致才提交、丢失 20 帧内保持上次结果
- **手势表**：握拳→SHIELD、摇滚→DAGENG、枪指/剑指→DRAGON、张掌→LOTUS（对齐原 three.js 原型的 MediaPipe 手势表）
- 「摄像机」按钮右侧新增挂载按钮（复用单实例相机逻辑，卸载后相机保留）；`sword_painter` 新增 `set_gesture_active`/`set_gesture_mode`/`on_gesture_target`，手势激活时优先于鼠标控制；主循环重构：帧获取与 ORB 检测只做一次（预览与手势引擎共用）
- 新增示例文档 `examples/大庚剑阵/README.md`

---

## [1.14.28] - 2026-09-17

### 新增 examples/灵枢 · AI 桌面助手示例 + 修复 scene 焦点释放缺失

- **灵枢示例**：WindowUI 控件层复刻 `code.html` 设计稿（软件名纠正为「灵枢」）。五视图（对话/任务/Claw/技能/知识库）+ 顶部导航 + 自绘标题栏；自定义「灵枢 Light」米色主题；数据全部经 `ling_shu::api.h` 五个服务接口（stub 占位），【AI 接入点】标注推理接入位置
- **库修复**（`include/UI/Window/scene.h`）：`handle_event` 在 `mouse_button_down` 时对未命中的聚焦控件调用 `set_focused(false)`——此前仅 TAB 导航会失焦，text_input 点击其它控件后焦点高亮永不退出
- **踩坑记录**：① `scene::on_enter()` 忘记调用 → 场景 inactive → 窗口空白（window_ui 手册已有记载，实战再次验证）；② `color::transparent()` 作按钮 normal_bg 会被回退为主题强调色，表现为控件空闲"黄色高亮"，应使用具体颜色
- **补充修复**：窗口 resize 重排改用 `scene::add_declarative_relayout`（ui_context 的 window_resize 事件监听实测不触发重排）；任务工作区标签纳入 relayout 定位

---

## [1.14.27] - 2026-09-16

### 修复 Concat 全 GPU 输入时前向静默算错值（两处根因）+ 宿主 silent-drop 收敛到单一回退出口

- **根因（旧 kernel 两处错，GLSL/HLSL 各一份）**：① **写侧枚举错**——输出线性下标按「每个输入占一段连续 `gid`」枚举（等价布局 `[i][p][c_i][s]`），而 CPU 参考是 `[p][c][s]` ⇒ `prefix > 1` 时后段从未被写入（`prefix == 1` 时两布局同形，故长期未暴露）；② **读侧索引错** `row * prefix + col`。⚠️ 历史上记的「应为 `row * suffix + col`」只在 `prefix == 1` 时成立，照改只会修一半。
- **修法**：按 CPU `[p][c][s]` 语义重写两份 kernel（`src = (p*ds_i + (c-cum_i))*suffix + s`）。修复轮追加（质量门复审十条）：宿主 `dim_sizes` 不自洽收敛到单一 CPU 回退出口（旧 `all_gpu = false; break;` 是门禁后的死赋值 ⇒ 缺 shape/host 的输入被静默丢弃）；push constant `[2]` 由死槽位 `prefix` 改放 `total_dim`；GL/HLSL 变体拆名（缓存键只认 `name`，同名会静默复用另一后端管线）；空转既有用例补 `else` 分支、`DEBUG_EXPECT_LT` 硬化。
- **可复现证据口径**：只用 `first_mismatch`（36/36/3/1）与 `prefix == 1` 的 `max_diff = 105`；`prefix > 1` 的 max_diff 读回的是未初始化缓冲残留，不可复现、不得再引用。
- **实测**：`test_gpu_concat_layout` 14/14（含 3 输入全 GPU 生产同形 + DX12/HLSL 真跑）、`test_gpu_c2f` 22/22、`test_gpu_training_e2e` 1/1。
- **基线移动（重要教训）**：GL `13.8194 → 14.7069`、DX12 `15.1286 → 15.2509`（CPU `14.4215` 不变）⇒ **GL 改前「更低」是静默错值下的假象，不是更优**。不得把「DX12 与 CPU 差距变大」写成「更正确」的证据；本轮不下性能结论（计时受并发负载污染，仅取数值）。

---

## [1.14.26] - 2026-09-16

### 修复 `Optimizer::add_parameters` 清空语义（此前训练只有拓扑序末位算子在学）

- **根因**：`add_parameters` 首行即 `params_.clear(); state_.clear();`，而 `DAGTrainer` / `Trainer` 都在算子上循环调用 ⇒ 循环结束后 `params_` 只剩拓扑序末位算子的参数（YOLOv8 上即 backbone/neck 全不学习、几乎只有 DETECT 头在拟合）。
- **修法**：改为**累加注册**语义（删 `clear()` 两行，契约写进 `optimizer.h`）；两个调用点零改动即被一并修好；未新增 `reset_parameters()`（grep 复核无调用方依赖清空语义 ⇒ YAGNI）。
- **验收（原判据已证伪，改用两条）**：原判据「`test_gpu_training_e2e` 的 loss 必须随轮次变化」零区分力——该图链拓扑末位是带参的 `dense2`，修复前后 loss 本来就在动。改用：① 算子级直接断言（同一 Optimizer 两次 `add_parameters` ⇒ 两个参数都更新）；② 无参末端图的端到端旁证（纯 CPU `dense1→relu1`，修复前 loss 与权重双逐位不变）。`test_optimizer` 9/9、`test_dag_trainer` 6/6。
- **基线移动（重要）**：`test_gpu_training_e2e` `0.00450787 → 0.00451149`；三后端 benchmark 末轮由「三后端同值 14.2169」变为 CPU `14.4215` / GL `13.8194` / DX12 `15.1286` ⇒ 旧基线数值与「三后端同值」旁证一并失效。
- **副作用三件套（作用域由「末位算子」扩到「全部参数」）**：`max_grad_norm` 现由全网梯度范数计算裁剪比例；`weight_decay` 覆盖面扩大；Adam/AdamW 的 `st.t`/`m`/`v` 作用于全部参数。⚠️「`max_grad_norm` 此前几乎不触发」属未验证推断，不得当作已证事实引用。
- **对下一位排查者的提示**：本项目仍挂着未结的「GPU 多图大 batch 收敛震荡」——梯度裁剪与权重衰减的作用域恰在同一窗口发生变化，勿把该窗口前后的数值/收敛差异全部归因于 GPU 链路。

---

## [1.14.25] - 2026-09-15

### 神经网络分支架构审查 + 下一步路线图

- **架构审查**（仅 `AI/neural_network/` 分支，旧 `AI/network/` 已停止维护）：当前定位**单任务 CNN DAG 训练框架**（YOLOv8 目标检测）。已完善：DAG 构建 + 算子注册表 + CompositeOperator + GPU/CPU 混合数据流 + GPU 常驻前向/反向 + 训练流水线 + 静默回退可见化。MoE 0%、多任务学习 0%、混合架构（CNN+Transformer）~25%（布局抽象 + 适配器骨架已就位，缺 LayerNorm/FFN/PE/Dropout/Residual，Attention 无 GPU 实现）。
- **下一步路线图**（优先级：混合 > 多任务 > MoE）：P1 混合架构完善（Transformer 组件 → TransformerBlock 复合算子 → Attention GPU 加速）；P2 多任务学习（多 loss + 多 head + 任务权重 → 多梯度回传 + 辅助监督点）；P3 MoE 架构（Expert/Gating/TopK Router → Load Balancing Loss）。

---

## [1.14.24] - 2026-09-15

### C2f 复合算子 GPU 前向+反向 + DAGTrainer 反向设备感知路径 + 静默回退可见化

- **新增两个配置驱动 GPU 原语**：`_channel_slice`（通道区间拷贝）与 `_elementwise_add`（逐元素加，非有限值置 0），经 registry 注册、`create_sub` 构造，不加入 `subs_`（避免污染 `parameters()`/`init_params`/`sync` 遍历语义）
- **`GpuOperator` 新增 `backward_gpu_tensor`**（GPU 张量进出，梯度不出 GPU）：conv2d / batch_norm / silu 已实现；`C2fOperator` 改为 `CompositeOperator + gpu::GpuOperator` 多继承，实现 GPU 驻留前向与反向（全链子算子委托，唯一 CPU 边界是参数梯度）
- **`DAGTrainer::backward_once` 新增 GPU 常驻反向路径**（设备一致性契约）：上游梯度优先复用 GPU 零传输 + `TensorRouter` 单一权威机制防静默丢梯度（新增 `erase_cpu`——GPU 权威写回必须让 CPU 侧失效，否则 `get_as_cpu` 优先命中残留旧值 ⇒ 静默少累加/丢梯度）
- **静默回退可见化（S7）**：`gpu_path_telemetry` 按 (算子, 类别) 去重、首次 `_war` 打印 + 其后仅在 2 的幂次提示；埋点 5 类（conv2d/batch_norm/silu 的 `forward_device` 回退、`C2fOperator` 内部 `if (!want_gpu)` 回退盲区、框架层）；控制流零改动，计数可被测试断言
- **验证**：`test_gpu_c2f` 12 → 22 用例全绿（含 fan-out DAG 门禁）；GL benchmark GPU 真实 dispatch 11190→20910（+87%，用计数而非计时证明新路径确实被走到）；CPU 30 轮 loss 与改动前逐位相同（零回归）
- **验收口径修订（重要教训）**：原记「1.14.20 训练 CPU/DX12 loss 均 22.8506→14.2169」曾被当作 GPU 链路通过的依据——**两端 4 位小数完全相同恰是 GPU 未有效参与的旁证**，不再作为证据；改用「GPU 利用率 / dispatch 计数上升 + 端到端优于 CPU + loss 稳定下降」口径
- **本轮实测发现的两个既有缺陷**：① `Optimizer::add_parameters` 清空语义（✅ 1.14.26 已修）；② Concat 全 GPU 输入前向静默错值（✅ 1.14.27 已修）

---

## [1.14.23] - 2026-09-15

### CV ORB 封装优化重构

- 新增 `OrbDetector` 复用实例类（内部复用 `cv::ORB` 与灰度 Mat 缓冲，逐帧零重建）；`OrbConfig` 参数穿透与低纹理调优（`fast_threshold` 默认 20→10、`score_type`、`uniform_grid` 网格分桶均匀筛选替代全局 NMS）
- 可选 CLAHE 预处理与 LSD 线特征（默认关闭零开销，`OrbResult.line_segments`）；`detect_and_compute` / `detect` 新增 mask；新增 `orb_match_flann`（FLANN+LSH，KNN k=2 + Lowe ratio test）
- 日志去重避免逐帧刷盘；便捷自由函数保留原签名向后兼容；`test_cv_orb` 扩充合成低纹理基准、匹配一致性与复用实例稳定性验证

---

## [1.14.22] - 2026-09-13

### CV 模块全量重构（CV_frame → CV）

**重构目标**：将 `CV_frame` 从 header-only + 命名混乱 + 裸指针状态重构为统一命名规范、头源分离、`result<T,E>` 错误处理、RAII 内存安全的规范化子库。

- **模块结构（13 个 Task）**：入口 `CV/cv.h`、错误码 `CV/error.h`（`cv_error` 枚举）、Concepts（ReadableImage/ContiguousImage/GpuImage/CvMatAdapter）、Scaling（Lanczos+CAS）、Interpolation（光流法）、Hash（aHash/dHash/pHash/颜色直方图+数据库）、GPU（RHI OpenGL/DX12）、Camera（RgbCamera）、Capture（DXGI Desktop Duplication+ComPtr RAII）、Algo（Felzenszwalb 分割 + ORB）、IO（stb_image）
- **关键变更**：命名规范（类名 CamelCase、函数 snake_case、成员 `m_` 前缀）；所有公共 API 返回 `mylib::result<T, cv_error>` 不抛异常；双层 API（Mat 层 + Concept 泛型层）；头源分离；裸 `new/delete` → `unique_ptr`、COM 裸指针 → `ComPtr<T>` RAII；删除旧 `CV_frame` 整目录 + yolo + stb_image_frame（净减少 ~7000 行）
- **测试**：16 用例 100% PASS

---

## [1.14.21] - 2026-09-13

### WindowUI 原生控件扩充 + 事件链路修复 + 大庚剑阵原生 UI 重做

- **新增 `control::color_picker`**（HSV 色相环+SV 方块+预览条，`on_change` 实时回调，`hsv_to_rgb` 静态工具，源自大庚剑阵手绘调色盘下沉）与 **`control::image_popup`**（弹出式图片窗口，图片等比缩放 fit 居中，尺寸变化才重建纹理否则整块 `update_data`，仅隐藏可复用）；均注册进 `scene.h` 工厂与 `control_type` 枚举
- **修复标题栏吞左键抬起事件**（内容区按钮 `on_click` 永远无法触发的根因）——现仅在标题栏实际参与交互时消费
- **修复 label 默认不透明背景**（`a==0` 透明哨兵不被回填）；canvas 默认不消费鼠标事件（避免吞点击遮挡同 scene 其他控件）；标题栏 —/□/× 符号线宽 2→3（GL 后端下 1~2px 图元因半像素对齐丢失，见反模式 23）
- **大庚剑阵**：HUD 全部改用原生控件（手绘 overlay 层删除）；新增「摄像机」按钮——设备扫描（异步线程池）→ `CV::RGB_Camera` 采集 → `image_popup` 实时预览
- 文档：05 手册新增 §27/§28、08 反模式新增 §22/§23

---

## [1.14.20] - 2026-09-13

### 神经网络 DX12 批处理悬垂缓冲崩溃修复（Access violation - no RTTI data!）

- **现象**：`test_gpu_cpu_benchmark_dx12` 训练与推理两端均在批尾提交处崩溃，实为 MSVC `std::__non_rtti_object`（`dynamic_cast` 作用在已析构对象上），并非空指针解引用
- **根因（实证定位）**：批处理录制模式下 `record_batch_dispatch()` 把 `bound_storage_buffers_`（**裸 `buffer*`**）快照进延迟执行的 lambda；而神经网络分支的 GPU 缓冲直接创建（**不经任何缓冲池**）、由算子局部 `GpuTensor` 的 `shared_ptr` 独占；算子返回后缓冲对象即被销毁，批尾执行 lambda 时 `uav_barrier` 内部的 `dynamic_cast` 打到悬垂内存 → 抛异常；又因 `ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外而逃逸整个前向。定位证据：`uav_barrier enter buf=…` 后立即崩溃，同地址更早已出现 `DX12_Staging_Buffer DESTROY`
- **修复**（`include/rhi/compute_shader.h`，+15/-1）：新增 `bound_storage_buffer_owners_`（`std::vector<std::shared_ptr<buffer>>`），`bind_buffer()` 的 shared_ptr 重载登记强引用，`record_batch_dispatch()` 快照并捕获进批 lambda，使被引用的 storage buffer 存活至本批执行结束
- **约束**：仅 `shared_ptr` 绑定具备共享所有权可保活；经 `unique_ptr` 绑定者其批内生命周期仍须调用方自行保证
- **可考量（未改动）**：① `ensure_descriptor_set()` 在 `try` 之外；② 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`，与 GL 侧"池化 + 延迟退役"模型不对称——这是本次悬垂问题得以出现的结构性背景，也是后续对齐方向

---

## [历史补录] - 2026-09-13（AI 模块 Phase 1 调研与 DX12 路径启用差距分析，2026-12-18 迁入）

> 原仅存于 README「AI 模块 Phase 1 调研与 DX12 路径启用」与 CONTEXT，按 STANDARDS §9 迁入唯一详载源。详细报告 `docs/compose/reports/2025-07-13-ai-module-phase1-report.md`；其中 DX12 批处理悬垂缓冲崩溃已同日根因修复并记入 [1.14.20]。

### ✨ Added
- **调研范围**：新神经网络分支内存泄漏排查 + 旧分支显存管理迁移评估 + DX12 路径启用差距分析。
- **已完成修复（8 项）**：H1 `compute_context` 析构释放 `vram_mon_` 裸指针泄漏；H3 `TensorRouter::store_compute()` 移除双重 CPU 数据存储（内存减半）；H4 Conv2d GPU backward 复用 forward 权重缓存（消除冗余上传）；H5 Conv2d CPU backward 预分配临时缓冲（减少峰值内存）；T2-VRAM `compute_context_vram.cpp` 接入 DX12 VRAM 查询 + `vram_info.usage_pct`；HLSL cbuffer 22 个 shader 统一 `register(b0)` + 16 字节对齐填充；全部算子补 DX12 后端 shader 选择逻辑；新建 `test_gpu_cpu_benchmark_dx12.cpp`。

### 📌 挂账 / 注意
- 可考量（本次未改动，候选后续项）：`ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，构造期异常会中断整个前向而非降级为 `result.error_message`；神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`，与 GL 侧「池化 + 延迟退役」模型不对称——悬垂问题得以出现的结构性背景）。

---

## [1.14.19] - 2026-09-12

### 神经网络显存监控 + RHI GL 错误捕获链路 + batch=16 大图回归

- `compute_context` 接入显存监控（`query_vram()`，GPU 专属编译单元——仅该 TU 引入重量级 GL 头；GL NVX 扩展 → DXGI 回退，DX12 挂起返回不可用）；大缓冲（≥64MB）分配 `_log` 写盘、分配失败 `_war` 告警显存水位
- RHI GL 错误捕获链路：`gl_command` dispatch 前后错误转译（错误路径附带各维工作组上限诊断）、`gl_descriptor_set` 绑定前置校验，经 `take_last_error()` 传播至 `result.error_message`
- 新增回归测试 `yolo_first_layer_batch16_tile`：核显 GPU 前向成功 + CPU 抽样对拍一致——确认 batch=16 大图崩溃已由 1.14.18 切分保护修复

---

## [1.14.18] - 2026-09-12

### 神经网络 GPU 大图切分保护（设备限制感知）

- RHI `device_info` 新增 `max_compute_work_group_count[3]` 与 `max_storage_buffer_size`（GL 真实查询、DX12 暂填保守默认，真实查询挂起待办）；`compute_context` 新增 `device_limits()` / `max_tile_elements()`（16M 元素兜底）
- conv2d GEMM 路径大图保护：col 缓冲从全量一次性分配改为单 tile 复用分配；切分预算按设备限制推导；dispatch 组数按 `max_compute_work_group_count` 夹紧。目标：修复 YOLOv8 batch=16 大图 GL 下 `0x1281`（GL_INVALID_VALUE）嫌疑
- im2col/GEMM shader col 索引改块内局部 stride；`CompositeOperator::subs_` 访问权限放宽为 protected（供复合算子子链 GPU 委托访问）

---

## [1.14.17] - 2026-09-12

### 神经网络 GPU 权重驻留缓存（DAG 路径零重传）

- **Parameter 版本号**（`version()` / `touch()`，优化器 `dec_inplace` 递增，作为 GPU 权重缓存置脏信号）+ conv2d（direct+GEMM）/dense `ensure_params_on_gpu()` 权重驻留：版本未变零重传，含 `invalidate_gpu_param_cache()` 置脏入口
- **BatchNorm 训练态零下载**：GPU 训练前向不再强制下载 mean/var/x̂（消除批量录制批内同步点）；统计驻留 GPU 成员缓冲，GPU backward 绑定复用零重传（⚠️ 该节「CPU 反向缓存惰性下载一次」的旧口径已在 1.14.31 更正为「每轮前向失效 + 回退时惰性取回一次」）
- **修复 Dense GPU backward 既有缺陷**（GPU 前向 from_gpu 链路未填充 `cached_input_` 导致必败回退 CPU 读空缓存报"梯度形状不匹配"）：backward 优先复用前向 GPU 输入缓存 + `sync_cpu_backward_cache_from_gpu()` 惰性重建 CPU 缓存
- **SPPF 整链 GPU 驻留前向**（`forward_device` 逐子算子委托 + 分支驻留零传输；⚠️ 当时因内部 MaxPool 门禁仅认 `(2,2,0)` 而实践上是死代码，P4（`d33fa98b`，2026-09-18）门禁放宽为恒真 + 非 2x2 走通用核后该链转活）

---

## 1.14.11 – 1.14.16（2026-08-24 ~ 08-25，里程碑概括）

- **[1.14.16] 训练集 Batch 预览优化**：新增 `core::image_save_router::draw_batch_preview()` 动态网格布局（`ceil(sqrt(N))²` 紧凑排列到 640×640 窗口，标注框跟随绘制）；预览从训练前一次性执行改为每 batch 加载后刷新
- **[1.14.15] YOLOv8 GPU 多图 batch>1 训练诊断与修复**：根因两层——① 批量命令处理下 activation/bn 反向 shader 录制未同步执行（梯度断链）；② DETECT head 前向输出"scale 外层"与 per_sample 均分"sample 外层"假设冲突（样本错位）。修复：反向 dispatcher 补 `flush_batch_if_active()`、ReLU6→官方普通 ReLU（7 处）、conv2d backward batch>1 鲁棒性、NaN 防御（先 sanitize 再裁剪）、学习率缩放改用户配置、DETECT 组装引入 `per_sample_detect(batch_size)` 按样本收集。新增 `test_yolov8_batch_nan`。⚠️ 已知局限：多图大 batch 仍震荡（4 图样本方差大），与 CPU 收敛差距待全量 237 图验证；`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处过时 "ReLU6" 注释
- **[1.14.14] ai_cli 训练参数页原生控件重写**：参数列表/操作按钮改库原生控件（完整鼠标支持）；`interactive_menu` 替换手写鼠标定位；移除 `num_classes` 参数；修复持久化配置空字符串覆盖新默认值；Emoji 字符（`▶`）在控制台字体下按钮文字消失的教训
- **[1.14.13] ai_cli / 终端 UI 修复**：`text_input` 右键粘贴改流式解码 + 容量截断（防超长剪贴板阻塞输入线程）；⚠ 中文输入法(IME)在 raw 输入模式下会拦截标点键致程序卡死，暂以 UI 红字警示规避
- **[1.14.12] ai_cli 前端终端 UI 交互优化**：主界面新增「视觉检测 / LLM 对话 / TTS 合成」入口；训练状态页重构为四象限终端 UI（系统资源/网络进度/实时日志）；训练日志库内解析（`[PID] |INF|` 输出并入状态库）

---

## [1.14.11] - 2026-08-24

### DX12 计算 buffer 原生化 + 独立有界暂存池 + 反向路径 X3000 修复

- **DX12 计算 buffer 改 DX 原生形态**：新增 `staging_buffer_type::device`（仅 DEFAULT-heap 显存一份）——旧 `bidirectional` 每个 buffer 一次性提交 3 份资源、白搭 2 倍系统内存，训练伊始即触发 `READBACK E_OUTOFMEMORY`
- **独立有界暂存池**（`dx12_transfer_staging_pool`）：UPLOAD/READBACK 单角色、常驻映射（零 map/unmap）、按尺寸分桶（512 对齐）复用；池满策略：软上限 256MB 超限释放最大空闲桶，全在途则返空（优雅降级）；互斥锁并发安全
- **传输改走暂存池**：`dx12_device` 上传/读回惰性取/还池暂存，保持 RHI v1.4.0 三队列两段式
- **修复生产反向路径 X3000**：batched 反向 3 处 conv2d_backward getter 漏传 `backend_type_`，DX12 误拿 GLSL 进翻译器报 X3000；补参改走 `*_dx.h` 健全 HLSL
- 真机（RTX 5060）验证：训练启动不再 `E_OUTOFMEMORY` 且反向正常

---

## [RHI v1.3.0] - 2026-08-24

### DX12 基础组件补齐 + 异构交火（rhi/directx12）

- **`dx12_shader_reflection.h`（新增）**：独立着色器反射封装（D3DReflect + ID3D11ShaderReflection），产出统一 `shader_reflection_data`；对齐 `gl_shader_reflector`
- **`dx12_vram_monitor.h`（新增）**：DXGI `IDXGIAdapter3::QueryVideoMemoryInfo` 显存监视，对齐 `gl_vram_monitor` 接口
- **`dx12_command_pool` 多分配器改造**：每个 command_buffer 独占 `ID3D12CommandAllocator`（消除多帧并行录制时共享 allocator 的 Reset 冲突），析构归还池内复用
- **DX12 异构交火增强**：按「厂商+设备ID」分组检测异构设备组、跨设备共享资源与 fence、按显存占比负载分配；GL 端维持单显卡占位
- 验证：`test_rhi_dx12` 反射用例通过（4/6，另 2 例为既有 GLSL→HLSL 翻译器缺陷 X3000）；`test_dx12_buffer_pool` 4/4

---

## [RHI v1.4.0] - 2026-08-24

### command_queue 抽象化 + DX12 三硬件队列重叠（L2-A）

- **`rhi::command_queue` 抽象接口化**：从纯 CPU 优先级队列升级为「提交一批命令并交由后端执行」抽象接口；新增 `submitter`（提交通道）概念，链式持有 submitter 并按 active backend 自动路由；纯 CPU 排队逻辑沉入 `gl_submitter` 软实现
- `command_queue_type{graphics,compute,copy}`（GL 三枚举值多对一软映射）；`dx12_context` 创建 DIRECT/COMPUTE/COPY 三硬件队列 + 独立 fence；上传/读回走 COPY 队列（两段式：DIRECT 转状态 + COPY 仅 CopyBufferRegion）；`dx12_submitter::submit_transfer_compute_readback` fence 跨队列衔接
- **修复 COPY 列表内 TRANSITION 屏障非法致 DEVICE_REMOVED**（test_copy_isolate 隔离实验铁证）
- 验证：test_command_queue_triple 3/3、test_all_gpu --dx12/--opengl 双臂 16/16

---

## [历史补录] - 2026-06 ~ 2026-08-23（早期里程碑，2026-12-18 迁入）

> 原仅存于 README「项目里程碑」与 CONTEXT 里程碑表远期行（其历史版本段已裁剪），按 STANDARDS §9 迁入唯一详载源。日期以 git 提交为准；未注明确日期者为更早工作（2026 上半年～07）。

### ✨ Added
- **YOLOv8 GPU 路由完善（1.14.10，2026-08-23，`22269ab3`）**：DETECT 头权重 GPU 常驻缓存 + 特征图惰性读回 + CONCAT CPU 回退去重下载（L2-B）。
- **GL 加速链优化（11 任务计划，2026-08-19~21）**：T13 真 GEMM（im2col+tile shader、小特征图直卷路径、统一 16M 分块调度器，`6c2a79da`）；T14 Buffer 池（2 幂分桶 + 提交序号退役）；T15 Descriptor 池（绑定镜像缓存 + 指纹复用）；T16 命令批处理；P0 修批处理空批次 flush 丢 recorder 状态（SPPF 多次 download 后 UPSAMPLE/CONCAT dispatch 静默丢弃 → head 全零 → loss 恒定，`bb68a44b`），GL loss 22.30→7.30；08-21 修复系列闭合（GEMM_ONLY 索引、host_data 惰性镜像、C2F 权重缓存失效、churn 泄漏、RHI 显存溢出、健康统计融合，`6011ad57`/`4390c7aa`；当时记于 CHANGELOG 1.13.12/1.13.15，现随早期版本段裁剪迁此）。
- **AI 网络 32 字节内存对齐重构（2026-08-17，`f7b92e76`/`eb22e0a9`）**：`aligned_allocator`（MSVC/POSIX）+ 全面 `aligned_vector` 替换 + GEMM/im2col AVX 路径运行时 32 字节对齐检测回退兜底（解 AVX 对齐崩溃）；2026-08-30 补运行时动态对齐分配器 + Tensor 全面 `aligned_vector`（`2be6873f`）。
- **GL Forward GPU 常驻路径（2026-08-17，`c6bad9aa`）**：`forward_gpu_sequential`——CONV 走 GPU GEMM + CPU BN/Activation（避免 fused shader 跳过 bn→forward 导致 backward crash），非 CONV 层走 GPU dispatch；已修 6 个 crash 根因；性能问题：CPU 20.7s vs GL 33.4s（C2F 每 conv 多一轮 download+CPU BN+upload）；GL loss 收敛差距 <3%。
- **RHI-GL AI 网络 Backward GPU 加速（2026-08-17~19）**：`gpu_backward_dispatcher` 全 backward 操作 GPU 加速 + TDR 防护（16M 元素/块分块）；`gpu_backend`→`gpu_device_manager`；GL uniform 命名约束 `push_constant_1_N`（`shader_registry.h` 与开发手册 06 章记录）。
- **Runtime 内存池 + 线程池统一架构（2026-07-27~30）**：三层内存分配器 MemoryToken（预算控制/扩容/嵌套）→ MemoryAllocator → BufferPool/Arena/TypedPool；thread 接口向后兼容；20+ 测试（C2F BufferPool 集成/重构/线程安全 `9936bbfc`→`fe3b5e7c`；MemoryToken 扩容 + 子令牌归还 `a94210fe`）。
- **YOLOv8 线程架构重构 / Thread 线程池优化 / AI 模块关键 Bug 修复（2026-07-21，`e7595d3c`）**：单调度器 + 算子内并行（forward_batch、backward_dag 三阶段）；核心线程状态位图 + 智能临时线程 + ASan 验证；修 bias Broadcasting 错误（`bias[i]` 非 `bias[j]`）+ col_buffer 预分配。
- **DAG workspace 重构 + backward 全链路修复（2026-07-31，`6ea347ad`）**：prepare_fn 状态分离到 workspace；DETECT backward 计算 C2f 维度输入梯度 + workspace 重建 feature maps；修 bottleneck 残差梯度丢失、C2F merge 布局、route_gradient 梯度覆盖、submit_lightweight 并发竞争（08-20~21 续修：`saved_layer_outputs_` 预分配+索引赋值、backward_dag CONV/SPPF 零拷贝读取、废弃 workspace 字段清理）。
- **测试目录系统化重组（2026-08-22，`5701528a`/`1b8b1e5b`）**：117 个测试文件按模块分目录（`tests/ai`、`message`、`runtime`、`network`、`communication`、`parser`、`ui`、`rhi`、`cv`、`mycloud`、`core`、`misc`）；各模块独立 CMakeLists + `test_ai` 聚合目标 + 输出统一 `tests/release/<模块>/`（⚠ 该输出路径口径已由 STANDARDS §4.5 更新为 `build/tests/<Release|Debug>/<主分支>/`）。
- **统一错误处理迁移（2026-07-02~03）**：config / network/platform / ai_network / AI/client / communication 陆续接入 `mylib::result<T, E>`，ADL 中文错误描述；全量迁移完成文档同轮入库。
- **AI 客户端框架 v2（2026-06~07）**：5 后端统一 HTTPS、SSE 解析、LRU 缓存、并发池。
- **GPU 反向传播（早期，日期不详）**：7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试。
- **配置驱动数据加载 + 统一推理契约（早期，日期不详）**：DatasetConfig 并入 NetworkConfig.dataset；数据集注册（`[type]`+fallback 回退）；统一 InferenceResult + 可插拔 PostProcessor 解码器。
- **YOLOv8 功能完善（早期，日期不详）**：真实数据集训练、推理接口、GPU 后端。
- **其他早期里程碑**：DX12 缓冲池落地（不照搬 GL 模型，按后端自身语义统一接口）；UI 统一控件树 + 终端 HTML 解析；ai-cli 前后端分离 + Training API；Network SSL/TLS；Docker IPC（Linux 完整、Windows 空桩）；JSON 本地化 + QuickJS-ng（71 项测试）；argparse 迁移（30 项）；debug::test 框架（51 个测试迁移）；GPU 后端全量测试（test_all_gpu 16 项双后端）；Window UI 审查修复 P0-P3 共 20+ 项（布局引擎、Sidebar、控件重构）；终端 UI 重构（代码量 −53%，Canvas 差异渲染）；Message Node 第三方库剥离（14 项）；RHI WebUI 后端重写（WebGL 2.0 命令翻译）；CV C++20 Concepts + 图像哈希子模块；CV 绘图子模块 + save_image 落盘。

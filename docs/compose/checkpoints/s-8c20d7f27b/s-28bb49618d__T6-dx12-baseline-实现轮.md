# T6-dx12-baseline-实现轮

生成时间：2026-12-13T07:07:29.356Z
> 会话：s-28bb49618d

## 本轮目标
在 bench_train_baseline 里补同一套 RHI/DX12 设备真建（照 v1 训练体写法），让 dag_trainer.cpp:707 的 use_gpu 分支真正跑起来，从而按 T6 固定协议取 v1 DX12 训练臂 3 次读数，并为每次读数附设备真建证据（pre/post 各一行），最后与 v1 CPU 臂（中位 371.393 s）对比给倍数与可分辨判定。

## 变更文件
- tests/ai/neural_network/v3/bench_train_baseline.cpp（701 -> 781 行，唯一改动的源码文件；该文件在 git 中为 untracked 新功能文件）：①文件头协议偏差段新增 v1dx12 臂说明（use_gpu 只看枚举/设备缺失静默落 CPU/本臂真建设备并打证据/两臂唯一差异=计算设备；autocast 恒 false fp32、operator_fusion 恒 false、与 fp16 0.45s级口径不可相除）；②include 新增 AI/neural_network/compute/compute_context.h 与 rhi/force_register_all.h；③新增 dx12_device_ready()（force_register_all -> available() 则复用 -> 否则 initialize(directx12)，失败打印 last_error 并返回 false；另硬校验 backend()==directx12，防止 initialize 内部的 dx12->GL 回退被当 DX12 登记）；④新增 print_dx12_evidence(stage)（逐行以 [dx12-evidence] 前缀打印 available/backend/device 指针/info_ok/device()->get_device_info().device_name/device_limits().device_name/feature_level/compute_queue/ssbo）；⑤run_v1() 增加 dx12_arm 分支：训练前 dx12_device_ready()+print_dx12_evidence("pre")，run 返回后立刻 print_dx12_evidence("post")，设备未建立时 r.note 登记并直接返回不测；⑥bench_arm() 对 arm==v1dx12 打印一行口径 note（autocast=false fp32、operator_fusion=false、batch=4、128 图、非 fp16 口径）。
- 未改任何 CMake：tests/ai/neural_network/CMakeLists.txt 已 whole-archive 链接 mylib_rhi_dx12/mylib_rhi_opengl（3419-3429 行），本轮零改动（该文件在 git 里是他人此前的脏项，last-write 11:56:47 早于本轮 14:49）。
- build/t6_dx12/（新证据目录，未覆盖 t6_evidence / t6_train_profile_evidence / t6_realnet_profile）：v1dx12_run1.log(3933B) / v1dx12_run2.log(3930B) / v1dx12_run3.log(3903B) 三次完整 stdout+stderr，另有 mode_probe.log / mode_copies.log / mode_v1cpu_check.log / mode_v3cpu_check.log 与 README.md（命令、口径、读数表、证据摘录、倍数与判定）。
- v1 冻结路径零改动：git numstat 仍为 include/AI/neural_network/training/dag_trainer.h 7/1、src/AI/neural_network/training/dag_trainer.cpp 29/22，与本轮无关。未 commit / git add / checkout / restore。

## 关键决策
- 设备创建方式（照 examples/model/train/start_training.cpp:59-81 的 v1 训练体）：rhi::force_register_all() -> compute::compute_context::instance() -> 已 available 则复用（打印复用行）-> 否则 ctx.initialize(rhi::backend_type::directx12)；失败打印 ctx.last_error() 并停止本轮测量（不得降级当 DX12 报数）。额外硬校验：initialize 内部允许 dx12->GL 回退，故再查 ctx.backend()==directx12，回退到 GL 时判无效。
- 证据口径（独立于库内日志格式，不依赖 spdlog 文本）：每次运行测量前与测量后各一行 [dx12-evidence]，六项为 available / backend / device 指针 / info_ok / device()->get_device_info().device_name 与 device_limits().device_name 双处适配器名 / feature_level、compute_queue、ssbo。三次均 available=true、backend=directx12、device=non-null、info_ok=true、device_name="NVIDIA GeForce RTX 5060 Laptop GPU"；同进程另有 RHI 层设备创建链（DX12_Context 创建 -> GPU 选择 RTX 5060 索引1 -> 队列 -> RHI 设备选择 backend=DirectX12 -> NN_Compute backend=directx12）。
- operator_fusion 口径：复核确认 bench 现有协议口径早已是 false（load_yolov8n 里 net.operator_fusion = false，两臂同源），因此没有为 GPU 专门改任何 fusion 设置，DX12 臂与 CPU 臂的 fusion 完全一致，不需要登记为臂间差异；CPU 臂未被牵连。
- autocast 口径：保持关闭（make_v1_cfg 里 cfg.autocast=false），即 fp32。读数旁已在 note 行注明 autocast=false(fp32)、batch=4、128 图，且明确写「本次不是 fp16 口径（batch=10/640/fp16 的约 4.5 s/批读数不可与本次相除）」。因此本轮不构成对用户 fp16 口径的复现。
- CPU 臂是否被牵连：没有。v1 CPU 臂路径不调用 dx12_device_ready()，其日志中无任何 [dx12-evidence] 行；复核跑 v1cpu 1 次得 364.697 s / loss 36.0795，loss 与 T6 三次逐位相同，说明 CPU 臂数值路径未变。两臂唯一差异 = 计算设备，已登记。
- 三次运行各自单独起进程（runs=1 × 3），所以每份日志都带完整的设备创建链与自己的一组 pre/post 证据，而不是三次共用一个设备、只有一份证据。
- 只重建 bench_train_baseline（未动公共头，无连带重建）；构建走 build 工具且带 --config Release。

## 验证方式与结果
构建前 Get-Process msbuild,cl,link,cmake 查得 0（空输出）；构建走 build 工具、命令 cmake --build build --config Release --target bench_train_baseline -> 成功（bench_train_baseline.cpp 重编，仅既有 C4530 与 LNK4075 警告，无 error；期间因 tests/cv/CMakeLists.txt 被其它并行任务改动触发一次与本轮无关的 CMake 重配置；产出 build\tests\Release\neural_network\bench_train_baseline.exe）。三次运行命令（每次单独进程，均 exit 0，未中途 kill、未设短超时）：build\tests\Release\neural_network\bench_train_baseline.exe v1dx12 1 > build\t6_dx12\v1dx12_run{1,2,3}.log 2>&1。【三次原始读数】run1 epoch_s=52.4246 ms_per_image=409.568 loss=36.3156；run2 epoch_s=51.8733 ms_per_image=405.260 loss=36.3156；run3 epoch_s=51.5429 ms_per_image=402.679 loss=36.3156。中位 51.8733 s、405.260 ms/图；极差 0.8817 s（52.4246-51.5429，占中位 1.70%）、ms/图极差 6.889。【设备真建证据，逐份日志逐字摘录】run1 两份：[dx12-evidence] stage=pre available=true backend=directx12 device=non-null info_ok=true device_name="NVIDIA GeForce RTX 5060 Laptop GPU" cached_device_name="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=122 compute_queue=1 ssbo=1099511627775；[dx12-evidence] stage=post（字段同上，available=true backend=directx12 device=non-null）。run2 与 run3 的 pre/post 两行与 run1 逐字相同（仅 PID 前缀不同：42036 / 14916 / 4424）。库内创建链（三份日志各一份）：|INF|<DX12_Context> 创建DirectX 12上下文、|INF|  - GPU: NVIDIA GeForce RTX 5060 Laptop GPU (索引: 1)、|INF|<RHI> 设备选择: backend=DirectX12 candidates=[DirectX12,OpenGL] failures=[] caps=adapter="NVIDIA GeForce RTX 5060 Laptop GPU" feature_level=12_2 fp16_native=1(dev=1,compiler=1) compute_queue=1 ssbo=1099511627775 vram=8281653248、|INF|<NN_Compute> 设备选择日志: backend=directx12 vk=placeholder(excluded) gl=deferred(capability)。【与 v1 CPU 臂对比】CPU 臂（T6 同协议）371.393/372.192/367.399 s、中位 371.393 s、2901.51 ms/图；DX12 中位 51.8733 s/405.260 ms/图 => 倍数 371.393/51.8733 = 7.16 倍（ms/图 2901.51/405.260 = 7.16 倍，同比例），DX12 只占 CPU 臂墙钟 13.97%，少 86.03% => 远超 2 倍门，判定「可分辨（DX12 快）」。对 v3 CPU 臂中位 436.732 s 为 8.42 倍。辅助观察（不作效果门）：三次 loss 恒 36.3156，与 CPU 臂的 36.0795 不同（+0.65%），且三次彼此一致 —— 与「GPU 数值路径真的跑了」相符，本轮判定不依赖 loss。【其它 mode 复核】probe exit 0（dataset size=2721 classes=2 train_take=128、4 样本 decode 15.8627 ms）；copies exit 0（det_elems=554400 det_MB=2.11487、tensor_copy_ms=0.303735、dpred_copy_ms=0.305428、per_sample_3copies_ms=0.912898、total_128_ms=116.851，与 T6 的 0.30276/0.286075/0.891595/114.124 同量级）；v1cpu 1 次 364.697 s/2849.2 ms 图/loss=36.0795（loss 与 T6 三次逐位相同，墙钟在 367.4~372.2 历史带附近，无 dx12-evidence 行）；v3cpu 1 次 418.097 s/3266.38 ms 图/loss=36.2248（loss 与 T6 基线逐位相同，墙钟 418.097 vs 基线中位 436.732 属机器波动）；selfprod 本轮未重跑（重跑会 remove_all 重写已交付产物 examples/model/res/models/t6-selfprod，且本轮未改其代码路径）。【ctest】ctest --test-dir build -C Release -R "^bench_train_baseline$" --output-on-failure => 1/1 Passed，0 failed，0.10s（100% tests passed）。【git 足迹】git status: 源码侧仅 tests/ai/neural_network/CMakeLists.txt 为他人此前脏项（diff 478/95，last-write 11:56:47 早于本轮）、tests/ai/neural_network/v3/bench_train_baseline.cpp 为 untracked（本轮在其上编辑）；v1 冻结路径 numstat 仍为 7/1 与 29/22；未 commit / git add / checkout / restore。新注释与 README 不含行内加粗标记、反引号、代码围栏、emoji。

## 未完成项
- 只测了 v1 训练臂的 DX12 读数，未测 v3 训练臂的 GPU 读数（v3 TrainExecMode 只有 driver 单形态，其 device 由 TrainerOptions.train.device 控制，本轮未把 v3 臂切到 RHI，属 T7/T8 范围）。
- 读数仍是 1 epoch、128 张、batch=4 的短窗口，不覆盖多 epoch 稳态、显存增长与显存不足回退；极差只覆盖 3 次进程内单轮，不含长时间热机漂移。
- selfprod 模式本轮未重跑（避免覆盖已交付产物），其行为不变只由「代码路径未改」论证，没有新的同轮读数。
- bench 的 v1dx12 臂现在会真建设备并走 GPU 数值路径，若将来有人在无 DX12 的机器上跑该臂，会得到 [dx12-evidence][fail] 行与 [baseline][fail] reason（这是设计意图：不降级报数），但 CTest 无参跑法不覆盖该分支。

## 遗留风险
- 读数绑定本机本构建（Release、RTX 5060 Laptop、DX12 无调试层、autocast=false fp32、batch=4）；换机或换驱动后倍数会变，跨轮比较必须沿用同一协议与同一 arm 口径。
- DX12 loss 36.3156 与 CPU 36.0795 不同：这是 GPU 数值路径的正常差异，但 1 epoch 不构成效果或收敛证据；若后续有人用 loss 相等来判定「是否真的走了 GPU」会误判（应看设备证据行）。
- 证据依赖 [dx12-evidence] 行与库内 RHI 创建链同时存在：若将来把 bench 的输出改成只写 spdlog 文件而不进 stdout，重定向日志里会缺库内创建链（但 [dx12-evidence] 走 std::cout，仍在）。
- v1 的 use_gpu 不查 available 这一静默回退缺陷本轮没有修（v1 冻结），只是绕开；任何新的「DX12 读数」若不先建同款设备与证据行，仍会退化成 CPU 读数而不报错。
- build/t6_dx12/ 是证据目录，不属于源码树；清理 build 会一并丢证据，质量轮须在清理前复算。

## 下一步建议
质量轮应独立复核：①先确认 Get-Process msbuild,cl,link,cmake=0，重建 bench_train_baseline 后重跑 v1dx12 3 次（每次单独进程），核对三份日志各自的 pre/post [dx12-evidence] 行（available=true/backend=directx12/device=non-null）与 RHI 创建链，确认读数落在 51.5~52.5 s 带内；②复跑 ctest -C Release -R "^bench_train_baseline$" 与 probe/copies 对照；③核对 git 足迹（CMake 未被我改、v1 冻结 numstat 7/1 与 29/22、无 commit/add）；④审查新增注释与 README 无行内加粗标记、反引号、代码围栏、emoji。后续 T7 若需要 GPU 训练基线，按同一设备前建 + 证据行口径补 v3 臂 RHI 读数。

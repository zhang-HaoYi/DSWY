# T9-detect-head-bwd-质量轮

生成时间：2026-12-20T09:48:21.455Z
> 会话：s-74b49e076e

## 本轮目标
T9 只读质量轮：按方案 T9 质量门独立验收 detect_head 反向 1×1 dW GEMM 与阶段优化；独立复跑干净 batch8、同窗 A/B、dispatch 计数、回归测试、源码/数值语义/diff 范围/手册同步；记录用户 2026-12-20 新裁定（≤100 必达、v3 未接 fp16）与 100 差距；不改任何生产源码/测试/文档/方案。

## 变更文件
- 未修改任何生产源码/测试/文档/方案；只读复核。
- 证据目录 %TEMP%\t9_qa_20261220\：clean_batch8_run1..3.log（窗1）、clean2_batch8_run1..3.log（窗2）、clean3_batch8_run1..3.log（窗3，构建污染）、clean4_batch8_run1..3.log（窗4，保留的 17:13 构建 bench 副本）、ab_trio_final/quad_final/single_DX/single_DW/single_FUSE/single_ADD.log（同窗 A/B）、loss_default/all_off/dw_off/fuse_off/dx_off/add_on.log（6-epoch 轨迹与开关隔离）、reg_*.log + reg_summary.csv（23 项回归）、smi_clean_run.log / diag*.log；保留的 T9 构建副本 bin_t9_1726\（bench SHA256 9E3EC9B386222EB2…，17:13:03；test_v3_train_gpu 等 4 个测试 exe）。
- 检查点写入 %TEMP%\dsh-checkpoints\s-74b49e076e\T9-detect-head-bwd-质量轮.md。

## 关键决策
- 总体 FAIL（仅门2a 绝对性能项）：独立干净 batch8 中位 127.315 / 130.342 / 129.103 ms/图（窗3 136.857 因并行构建污染不作门）未复现实现轮 109.963，高于 T8 QA 116.790 与 ≤125 硬线；D1 ≤115 与新 ≤100 必达均未达。
- T9 改动本身同窗有效：三开关组 off 127.639 → on 121.754（−4.6%）；FUSE 单项 −5.4%；DX/DW/ADD 单项噪声级。1×1 dW 门槛旁路单项在本轮无显著时间收益（+0.5%），T9 时间收益主要来自 DWDB_FUSE；核心项的 A/B 证据强度有限。
- dispatch 计数与实现轮/T8 基线完全一致：默认 972/epoch、全关 1055/epoch、DX 关 +24、DW 关 0、FUSE 关 +62、ADD 开 −2。
- 门1 PASS；门2a FAIL、门2b PASS；门3 PASS；门4 PASS。
- 数值：单步 192 参数张量 max_abs=1.91852e-7（5e-2 容差内，DX12）；多 epoch 同 epoch 相对差 0.099%/1.516%/1.861%（<5e-2），前 3 轮相同，DX/ADD 轨迹与默认逐字相同、DW/FUSE 各自改变结合序，符合 T2 既定约定；实现轮「34.9219 vs 32.9668」系跨 epoch 比较，应更正为 ep4 34.9219 vs 34.4005。
- 源码级门槛/开关/回退/融合语义/DDX 回退/阶段 C 条件/节点级命令批覆盖均核实通过；8 头缓冲复用为方案允许的降级项；阶段 B 链合并提交确由节点级批覆盖（train_session.cpp:2726/2630），无需代码改动。
- 回归 23 项：22 项 exit=0，test_dag_trainer 10/11 既有红（同测试同值）；DX12 覆盖来自 test_v3_train_gpu/test_v3_batch_parity/test_gpu_parity_ops/test_gpu_c2f DX12 fixture；test_gpu_conv2d/gemm/backward_tensor/training_e2e/elementwise_add 本环境走 OpenGL。
- diff 8 文件、git diff --check exit=0、无 v1/数据集/CPU loss/data/BN/优化器/缺省超参越界；train.md 工作区 diff 含 T8 未提交段（基线，不计 T9）。
- 用户 2026-12-20 新裁定必须在后续闭环：≤100 ms/图为必达（原 115 保持）；v3 开发初期未接 fp16 而库支持 fp16 计算与存储，理论上可获 1/3–1/5 耗时下降。方案 §10 D1 与手册仍写 ≤100 冲刺，与最新裁定不一致，需父会话更新。

## 验证方式与结果
【结论】T9 质量轮总体 FAIL——仅性能门「干净 OFF batch8 中位继续下降」未通过独立复测；门1/门3/门4 与「检测头相关对拍/测试全绿」子项 PASS。同窗 A/B 方向为正（三开关组 −4.6%），T9 代码改动本身有效；绝对读数受当前机器/会话窗口影响，实现轮自述 109.963 未复现。

【环境】Turbo 方案 6fecc5ae；Release、MYLIB_DEBUG_LAYER=OFF（CMakeCache 核实）；GPU NVIDIA RTX 5060 Laptop 8GB、DX12 feature_level 12_2、驱动 32.0.16.2140；CPU AMD Ryzen 9 9955HX 32 线程。窗1/2/4 期间无 cmake/MSBuild/cl/link/ninja 活跃、无其他 bench/test 进程（窗3 末尾有并行构建启动，判污染）；CPU 负载 9–14%、%Processor Performance 165–194%；GPU 温度 54–68°C、SM 时钟 225–2107 MHz 波动、util 0–52%、power 6–80W、P0–P8；nvidia-smi 实测可用（C:\Windows\System32\DriverStore\FileRepository\nvami.inf_amd64_6c2ea99cbe00fc47\nvidia-smi.exe，非 PATH）；LM Studio llama-server 已加载但空闲；GPU compute 引擎计数器采样恒 0（不可用作判据）。质量轮期间并行 OpenGL 会话持续编辑 include/rhi（gl_submit_executor.h 17:33、device.h/resources.h 17:36、gl_command.h 17:38–17:44、compute_shader.h 17:42–17:43）并在 17:44:40–17:45:58 构建 RHI 测试目标（build/tests/Release/rhi/*）；T9 相关 exe 未被覆盖，bench 仍为 17:13:03（与 bench 源 17:13:03/各 T9 源 16:36–17:11 相符；test_v3_train_gpu.exe 17:13:35 > 测试源 16:42:52）。窗3 末尾检测到构建进程，判污染不用于门。窗1/2/4 前后均 0 构建/0 其他 bench/test 进程。窗4 使用 %TEMP% 保留的 17:13 构建副本运行（cwd=工作区根），结果与工作区 exe 同构。

【独立干净 batch8（默认=DX/DW/FUSE 开、ADD 关；--arms batch --take 8 --batch 8 --img 640 --epochs 5；MYLIB_V3_TRAIN_BATCH 与 4 开关均 unset）】每次为 epoch1–4 中位，每次 dispatch_total=4860（972/epoch）、up_bytes=515,878,356、down_bytes=147,892,540、bwd_gpu=32+5、bwd_gpu_failed=0、loss=47.2747/42.3025/41.3352/38.4803/34.9219。窗1（17:33–17:35）：126.401/131.977/127.315 → 中位 127.315；窗2（17:42–17:44）：125.820/130.705/130.342 → 中位 130.342；窗4（17:46–17:47，17:44 并行构建完成后空闲、保留 T9 bench 副本）：133.063/124.751/129.103 → 中位 129.103。窗3（17:44–17:45，构建污染）：136.024/142.800/136.857 → 136.857，不作门。对比 T8 质量轮独立 116.790、T8 实现轮 116.173 与本轮 T9 实现轮自述 109.963：本轮独立读数均更高且 >125 硬线；≤115、≤100 均未达。单次诊断 run 曾得 123.115/123.816（同窗，非 3 次协议，仅参考）。补充 6-epoch 独立 run（非 5-epoch 门协议，窗口内）：default 128.180、all_off 123.384、dw_off 120.447、fuse_off 121.996、dx_off 119.973、add_on 121.559（各进程 epoch1–5 中位）。

【同窗 A/B（--arms batch --epochs 13 --ab-env，epoch0 丢弃、n_each=6；17:36–17:41，窗1 环境，无构建）】三开关组 DX,DW,FUSE：off 127.639 / on 121.754（−4.6%）；四开关组（含 ADD=1）：off 128.200 / on 122.061（−4.8%）；逐开关（其余保持缺省）：DX off 123.582 / on 123.287（−0.2%）、DW off 123.457 / on 124.118（+0.5%）、FUSE off 131.717 / on 124.612（−5.4%）、ADD off 126.567 / on 126.580（+0.01%）。结论：DX/DW/FUSE 缺省开有同窗整组正证据（整组 −4.6%、FUSE 单项 −5.4%）；ADD 缺省关与「未能证明开不劣」一致（本轮中性、实现轮两窗 ±0.6%）；1×1 dW 门槛旁路单项为噪声级，T9 时间收益主要来自 DWDB_FUSE，不能把 −4.6% 归给核心 1×1 dW 项。

【dispatch 计数独立核对（由 A/B 进程 dispatch_total 反推，和与逐 epoch 交替一致）】默认（DX/DW/FUSE 开、ADD 关）972/epoch（窗1 每次 4860=5×972；6-epoch default 5832=6×972）；四开关全 0 = 1055/epoch（6-epoch all_off 6330=6×1055，与 T8 基线 5275/5=1055 一致）；三开关组 13217=7×1055+6×972；四开关组 13205=7×1055+6×970（ADD 开 = 970/epoch，−2）；DX 关 12804=7×996+6×972（+24）；DW 关 12636=13×972（0）；FUSE 关 13070=7×1034+6×972（+62）。与实现轮自述完全一致。

【源码级核验】① 1×1 dW 门槛：conv2d_operator.cpp:1693–1695 use_dw_gemm = use_gemm_bwd && (OC*KK>=1024 || (k==1 && conv_bwd_1x1_dw_enabled()))；非 1×1 仍守原门槛；回退开关在位（0 回退 WN≤1024 组归约/逐元素核）。② 1×1 dX 直达：conditions = use_gemm_bwd && IC>=32 && k==1 && S==1 && P==0 && 开关 && ceil(B*H*W/32) ≤ device_limits().max_compute_work_group_count[1]；N 维工作组分块超限时回退 col+GEMM；grid gx=ceil(IC/32)*8、gy=ceil(N/32)*8 与 dispatch_global 的 from_global 语义（除以 local_size 8）相符；shader 行/列映射、K 升序与 col+GEMM 一致。③ 开关读取：conv2d 三个 helper 在 backward_gpu_tensor 内每次调用 getenv，仅精确 "0" 关；ADD 在阶段 C 每次调用 getenv，仅精确 "1" 开（detect_head_operator.cpp:272–275）。④ dW/db 融合：weight_gemm shader 在 A 载入循环对每线程 4 行累加 dy（仅 k∈[kbeg,kend)），K 循环后复用 sA 做 lx 模 8 的部分和收口、仅 GroupID.y==0 写 db；splits==1 直写 gpu_db，splits>1 写 db partial 后同 reduce dispatch 按 split 升序收口；u3 在 db_mode=0 时绑定合法占位缓冲且 shader 不写；db_mode 由 C++ 按 db_fuse/splits 计算。语义为浮点结合序变化，无漏写/越界。reduce 仅当 splits>1 分发，db_count=OC，且 wn=OC*KK≥OC 覆盖。⑤ ADD 融合：条件 DX12+fp32+n_inputs 1..4+cls/reg 等长+缓冲在；in-place cls+=reg、result move cls 并对每尺度 set_shape；u0..u7 绑定与 shader cnt/off 判定一致；未用尺度不触碰。⑥ 阶段 B「链合并提交」：train_session.cpp:2726 open_gpu_command_batch() 在本节点反向调用（含 backward_gpu_multi_tensor）之前、2630 settle_gpu_node_batch() 在节点后关批；detect_head 阶段 A/B/C 同一命令批，无额外提交可合；不跨节点（D3 不重试）。8 头梯度缓冲复用未实施属方案允许的「辅项按读数取舍」，defer 理由沿用 T8 「allocate 0.001–0.002ms/次、走 buffer_pool」；本轮未独立测该 alloc 收益。

【数值语义】单步：test_v3_train_gpu::t9_conv_bwd_env_parity（DX12、backend=DirectX12、RTX 5060）四开关全开 vs 全关，192 参数张量 max_abs=1.91852e-07、max_rel=1.19856e-06、ref_scale=0.621439、nan_on=nan_off=0；测试阈值 5e-2*(1+ref_scale)=0.0811，既有 GPU 跨设备相对容差 5e-2，PASS。多 epoch（6-epoch 独立复跑，确定性、跨 run 一致）：default 47.2747/42.3025/41.3352/38.4803/34.9219/33.5804；all_off 47.2747/42.3025/41.3352/38.5183/34.4005/32.9668；同 epoch 差：ep3 0.0380（0.099%）、ep4 0.5214（1.516%）、ep5 0.6136（1.861%），ep0–2 相同；均 <5e-2 相对。实现轮检查点「34.9219 vs 32.9668」是把 default ep4 与 all_off ep5 比较（跨 epoch/轮数），非同一 epoch；同一 epoch 正确对照为 ep4 34.9219 vs 34.4005（1.52%）。隔离证据：dx_off 与 add_on 的轨迹与 default 逐字相同（说明 1×1 dX 直达与阶段 C 融合加在该路径上等价），dw_off（…38.5188/35.0816/34.1856）与 fuse_off（…38.518/34.9274/33.0943）各自偏移，证明 DW/FUSE 改变结合序。既定约定：train.md §T2 记录「单步按既有容差、多 epoch 轨迹确定性偏移登记」；T9 满足单步容差与轨迹登记，但检查点「多 epoch…在既有容差内（对拍证据如上）」措辞不精确（对拍证据是单步；轨迹按 T2 先例登记且相对差 <2%），建议改写。

【回归（exe 直跑，cwd=工作区根；日志 %TEMP%\\t9_qa_20261220\\reg_*.log；命令 build\\tests\\Release\\neural_network\\<exe>；T9 环境变量均 unset）】exit=0：test_v3_train_gpu 5/5（DX12；T9 用例运行并打印上述数值）、test_v3_trainer 18/18、test_v3_train_batch 7/7、test_v3_batch_parity 3/3（DX12；RHI 批 vs 逐样本 loss |diff|=0、梯度 max_abs=1.85668e-4、ref_scale=66.274；vs CPU 批 max_abs=1.86406e-4）、test_op_parity_operators（rows=15 cases=93 failed=0）、test_op_parity_fusion（rows=9 cases=15 failed=0）、test_gpu_parity_ops（DX12，PASS=44 FAIL=0 SKIP=0 N/A=1，回退档 12 行 FAIL=0）、test_gpu_training_e2e 1/1（OpenGL）、test_gpu_conv2d 4/4（OpenGL/AMD Radeon 610M）、test_gpu_conv2d_gemm 7/7（OpenGL）、test_detect_head 20/20、test_gpu_c2f 28/28（含 gpu_c2f_dx12_fixture *_hlsl 全部通过；该 exe 还含 GL fixture）、test_gpu_elementwise_add 10/10（OpenGL）、test_gpu_backward_tensor 18/18（OpenGL）、test_train_session 5/5、test_v3_train_cmd_epilogue 2/2、test_yolov8_batch_train 1/1、test_conv2d_op 5/5、test_conv_bn_silu_fusion 3/3、test_gpu_parity_fp16 ALL PASSED、test_gpu_parity_fallback ALL PASSED、test_v3_batch_preview 8/8。exit=1：test_dag_trainer 10/11，失败用例 run_injects_assigner_only_when_explicit，X=26.0384 Z=26.7288 Y=25.986，与既有红同测试同值，非 T9 引入。ctest 未运行（写 build/Testing 受限），exe 直跑替代。DX12 覆盖来源：test_v3_train_gpu（新 T9 用例）、test_v3_batch_parity、test_gpu_parity_ops、test_gpu_c2f 的 DX12 fixture；test_gpu_conv2d/gemm/backward_tensor/training_e2e/elementwise_add 实际走 OpenGL，不覆盖 T9 DX12 新内核。注意 t9 对拍测试 kNc=2（cls 尾 64→2、OC*KK=128<1024，仍触发 1×1 dW 门槛旁路），nc=1 的 64→1 由 bench（dataset classes=1）的 dispatch/loss 运行覆盖。

【diff 范围】T9 8 文件（git numstat）：conv2d_operator.cpp +172/-55、detect_head_operator.cpp +129/-10、conv2d_shader.h +152/-11、detect_assemble_shader.h +64/-0、test_v3_train_gpu.cpp +105/-0、conv2d_operator.md +32/-0、detect_head_operator.md +10/-1、train.md +29/-1；git diff --check 这 8 文件 exit=0；无 T9 未跟踪新文件（工作区 untracked 的 fill_zero_shader.h 属 T8、include/rhi/opengl/gl_submit_executor.h 属并行会话）。train.md 工作区 diff 同时含 T8 未提交的开关行/段与 ab-env 协议段（T8 基线，不计 T9）；T9 自有内容为 4 条 T9 开关行 + MYLIB_DH_PROFILE 行 + T9 段。未触碰 v1 文件、数据集、CPU loss/data、BN/优化器语义、缺省超参；未改示例默认 n=8；无 D3 禁区（conv 前向分块/跨节点合批）重试。手册：conv2d_operator.md §4.5 + §5.8、detect_head_operator.md §5.5/§8、train.md §13.19 四条开关行 + MYLIB_DH_PROFILE + T9 段已同步，内容与源码/实测一致（例外见风险：ADD 注释、开关表行数、≤100 口径）。

【T9 质量门逐条】门1「1×1 dW 路径有 A/B 读数与门槛条件的源码级说明；回退开关在位」= PASS（A/B：三开关组 −4.6%、DW 单项 +0.5% 噪声；门槛源码已说明；回退开关在位）。门2a「干净 OFF batch8 中位继续下降」= FAIL（独立窗 127.315/130.342/129.103，均 > T8 QA 116.790 与 125 硬线；109.963 未复现；同窗 A/B on<off −4.6% 为正，但绝对未降）。门2b「检测头相关对拍/测试全绿」= PASS。门3「不改损失/梯度语义、diff 无越界；手册同步」= PASS（单步容差内；多 epoch 按 T2 先例登记且 <2%；diff 8 文件无越界；手册同步；3 处文字/口径待父会话更新）。门4「检查点含完成/未完成/风险/下一步」= PASS（实现轮检查点具备，本检查点补充质量轮）。总体 FAIL（仅门2a）。

## 未完成项
- 性能门：干净 batch8 绝对中位未复现下降（本轮 127–130 vs T8 116.790、>125）；D1 ≤115、新 ≤100 必达均未达；需在真正空闲窗复测或按同窗 A/B 裁定。
- 8 头梯度缓冲复用未实施（方案允许的降级项，本轮未独立测其收益）；阶段 B 链合并提交已确认由节点级批覆盖，无需代码改动。
- T9 质量轮只验证 17:13–17:26 构建的 T9 代码；并行 OpenGL/RHI 会话改动未纳入，且其 17:44 后的重建产物未用于本轮 T9 结论。
- 源注释/手册 3 处文字与方案 ≤100 口径未修（只读纪律）。

## 遗留风险
- 性能窗口高度敏感：本轮 clean 窗 127.3/130.3/129.1，实现轮自述 109.963 仅 17:15 单窗（其自身另有 118–120 窗与 239–263 无效窗）；质量轮期间并行 OpenGL 会话编辑 include/rhi 并构建 RHI 测试目标。若父会话裁定本轮窗口为同频次膨胀窗，可按同窗 A/B（−4.6%）改判方向性 PASS；否则 T9 性能门需在真正空闲窗复测/定位。
- 100 必达差距：当前独立读数 ~129、实现轮自述 109.963，距 100 约 29ms（22%）/10ms（9%）。下一步按用户 fp16 指示：v3 TrainOptions 无 autocast 字段、train_session.cpp:28 明确「不做 fp16 autocast」；库侧已有 v1 TrainConfig::autocast、GpuExecOptions::fp16、precision_scope、fp16_select、rhi/fp16_env、device_info fp16 探测；examples/model app_config.h autocast=true（demo）但 v3 训练入口未接线。需在 v3 TrainSession/Trainer 接 fp16，并注意 T8/T9 的快速路径（c2f split 融合、conv 1×1 dX/dW/db 融合、ADD 融合）均 fp32 专用，fp16 上线会绕过或需补变体，且 fp16 对 loss 容差/BN 语义需另立对拍。
- 硬件矩阵探测接口：仓库内无 WMMA/tensor-core/cooperative-matrix 代码或探测；现有硬件探测为 rhi::device_info（adapter/feature_level/fp16_device_support/fp16_shader_compiler_available/fp16_native_available/compute_queue/ssbo/vram）与 compute_context::device_limits().max_compute_work_group_count[3]/max_tile_elements；DX12 native fp16 另有 probe_dx12_native_fp16() 与 RHI_FP16_LEGACY_FP32 回退。若进入硬件矩阵加速阶段，需新增矩阵单元能力探测接口（当前只有 fp16 原生能力探测）。
- 共享算子影响 v1 GPU 训练：v1 DAGTrainer 同样调用 Conv2dOperator::backward_gpu_tensor（dag_trainer.cpp:1506），T9 的 DW/FUSE 默认开会在 v1 GPU 训练中改变浮点结合序（与 T2 先例同类，v1 文件/CPU 路径未改）。若要求 v1 GPU 位级不变，需要为 v1 钉住这些开关（当前无该机制）。
- 测试严谨性：t9_conv_bwd_env_parity 阈值 5e-2*(1+ref_scale)≈0.081（ref_scale=0.62），比既有 5e-2 相对尺度松；注释称 1e-3 下限但未实现；测试用 kNc=2，nc=1 的 64→1 cls 尾仅由 bench 覆盖。建议收紧阈值并补 nc=1/64→1 专项。
- 手册/注释小问题：detect_head_operator.cpp:1153 注释仍写 ADD「缺省开」（代码/手册缺省关）；train.md T9 段写「新增 4 行」实为 4 开关 + MYLIB_DH_PROFILE 共 5 行；方案 §10 D1 与手册仍把 ≤100 写冲刺（用户最新已改必达）。只读轮未修。
- 并行 RHI 改动后重建风险：include/rhi/compute_shader.h 等已被并行会话修改并重建 RHI 测试目标；本轮用 17:13 构建的 bench 副本（SHA256 9E3EC9B3…），未含并行 RHI 新改动。父会话若重建 bench/test，须在并行会话收尾后复跑 T9 相关用例，勿把并行 OpenGL 临时错误计为 T9 缺陷。
- ctest 未运行（build/Testing 写受限），exe 直跑替代；test_dag_trainer 既有红未修（非 T9）。

## 下一步建议
父会话裁定：①是否将本轮 127–130 窗口判为同频次膨胀窗并改按同窗 A/B（三开关组 −4.6%、FUSE −5.4%）接受 T9 方向性 PASS；若否，T9 性能门需在无并行会话/无后台负载的空闲窗复测（保留的 bench 副本在 %TEMP%\\t9_qa_20261220\\bin_t9_1726\\，或并行会话收尾后重编）。②按用户 2026-12-20 裁定更新方案 §10 D1 与手册：≤100 ms/图为必达（115 保持、125 不回退），并登记 fp16 接入为 100 的主路线。③在 T10 之前决定 fp16 接线范围（v3 TrainOptions/TrainSession 接 autocast / GpuExecOptions::fp16 / precision_scope），同步规划 T8/T9 fp32 专用快速路径的 fp16 变体或回退，以及硬件矩阵能力探测接口。④提交前修正 3 处文字（ADD 注释缺省、开关表行数、测试阈值注释/下限）并隔离并行会话改动。T12 必须用空闲窗前 3 次中位重测 ≤100/≤115/≤125。

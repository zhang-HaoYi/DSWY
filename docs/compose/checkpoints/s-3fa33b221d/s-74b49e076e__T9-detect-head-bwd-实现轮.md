# T9-detect-head-bwd-实现轮

生成时间：2026-12-20T09:29:00.986Z
> 会话：s-74b49e076e

## 本轮目标
T9 detect_head 反向 1x1 dW GEMM 与阶段优化（P0）：按 T8 归因（单 dispatch 0.3–1.3ms 在 RHI 描述符集创建/录制）减少 dispatch 数。核心：conv2d 1x1 dW 绕过 OC*IC*K*K>=1024 门槛走 GEMM（非 1x1 守原门槛）；同时实现 1x1 dX 免 col 物化直达 GEMM（同一「1x1 无 im2col」思路，T8 证据下最大 dispatch 项）、dW GEMM 链内融合 db（省独立 db dispatch）；辅项阶段 C 融合加（1 dispatch、就地写回 cls 头 dx，省 ns 次分配）、探针扩展、A/B 对拍用例。每项 env 开关 + batch8 同窗 A/B + C4 对拍；不改 loss/梯度/BN/优化器语义，不碰 v1/数据集/CPU 计算臂，不提交 git。

## 变更文件
- src/AI/neural_network/operators/conv2d_operator.cpp：新增 MYLIB_V3_CONV_BWD_1X1_DX（缺省开，k=1,S=1,P=0,IC>=32 且 N 工作组分块不超限时 dX 走直达 GEMM，免 col_dy dispatch 与缓冲；0 回退 col+GEMM）、MYLIB_V3_CONV_BWD_1X1_DW（缺省开，k=1 绕过 OC*IC*K*K>=1024 门槛，走 split-K GEMM+reduce；非 1x1 仍守门槛；0 回退组归约/逐元素）、MYLIB_V3_CONV_BWD_DWDB_FUSE（缺省开，dW GEMM 链顺带产出 db，splits==1 直写、splits>1 由 reduce 同 dispatch 收口，省 Step 3 db dispatch；0 回退 256 线程组归约 db 核）；三开关每调用 getenv、仅精确 0 关。
- include/AI/neural_network/gpu/shaders/conv2d_shader.h：新增 k_conv2d_backward_input_gemm_1x1_hlsl（1x1 直达 dX，读 W[OC][IC] 转置 + 直接读 dy，累加序与 col+GEMM 逐位一致）；扩展 k_conv2d_backward_weight_gemm_hlsl（u3=db、push[13]=db_mode 0/1/2，A 载入时按 split 累加 dy 行和，K 循环后复用 sA 做组内归约，仅 y==0 列块写）；扩展 k_conv2d_backward_weight_reduce_hlsl（push[3]=db_count，同一 dispatch 同时按 split 升序收口 dW 与 db）。
- src/AI/neural_network/operators/detect_head_operator.cpp：新增 MYLIB_DH_BWD_ADD_FUSED（缺省关、仅精确 1 开）阶段 C 融合加：DX12+fp32+1..4 尺度+cls/reg dx 等长时一次 dispatch 覆盖 ns 尺度就地写回 cls 头 dx，result 复用（省 ns 次分配与 ns-1 次 dispatch）；条件不满足/未开回退逐尺度 add_gpu 新分配路径。另扩展 MYLIB_DH_PROFILE 输出 [dh-prof] bwd_gpu disasm/branch/sum + fused_add + disp A/B/C（纯只读，未设 env 不读时钟不打印）。
- include/AI/neural_network/gpu/shaders/detect_assemble_shader.h：新增 k_detect_bwd_add_fused_hlsl（u0..u7=cls0,reg0..cls3,reg3；push total/ns/off0..3/cnt0..3；就地 cls+=reg）。
- tests/ai/neural_network/v3/test_v3_train_gpu.cpp：新增 t9_conv_bwd_env_parity（同计划/权重/输入/dPred，四开关全开 vs 全关，192 参数张量对比）。
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md：§4.5 T9 摘要 + 新增 §5.8（开关表、门槛源码级说明、归因/A-B/干净读数、风险回退）。
- docs/开发手册/ai/neural_network/operators/detect_head_operator.md：§5.5 阶段 C 行更新 + 「T9 阶段 C 融合加」子节（缺省关理由）；§8 补 [dh-prof] bwd_gpu 行。
- docs/开发手册/ai/neural_network/v3/train.md：§13.19 开关表新增 4+1 行（三 conv 开关、MYLIB_DH_BWD_ADD_FUSED、MYLIB_DH_PROFILE）；表后新增 T9 段（改动范围、归因、A/B、干净读数、数值/回归、降级项）。

## 关键决策
- T9 核心以「减少 dispatch 数」落地：除方案指定的 1x1 dW 门槛旁路外，实现 1x1 dX 免 col 物化直达 GEMM（-24/epoch）与 dW GEMM 链内融合 db（-62/epoch），均在同一 conv2d_operator.cpp/conv2d_shader.h 范围并有回退开关
- 1x1 dW 门槛旁路（DW）在 dispatch 数上中性（cls 尾从「组归约 dW 1 + 独立 db 1」改为「GEMM 1 + reduce(融合 db) 1」），收益在 GPU 侧；A/B 两窗均 on 略快（−1.6%/−1.5%），缺省 ON
- DX/DW/FUSE 缺省 ON（同窗 A/B 不劣）；MYLIB_DH_BWD_ADD_FUSED 缺省改 OFF（A/B +0.13%/−0.6% 两窗方向不一致，按 T8 SANITIZE 先例），=1 显式开启
- 阶段 B 链合并提交判定已由节点级命令批覆盖（TrainSession::settle_gpu_node_batch 单节点一命令批，detect_head 反向阶段 A/B/C 同一批录制），无额外提交可合；D3 的跨节点整段合批不再试
- 8 头梯度缓冲复用判定不实施（T8 归因：allocate_gpu_tensor 段中位 0.001–0.002ms/次且走 buffer_pool，收益上限低于一次 dispatch；需增 DetectHeadOperator 成员状态，超本轮文件范围），作为降级项登记
- 1x1 dX 只在 fp32+DX12+IC>=32+k=1,S=1,P=0 生效，N 维工作组分块超设备上限自动回退 col+GEMM；其余全部保持旧内核，未引入 fp16 新变体
- 数值对拍口径：dX 直达与阶段 C 融合逐位等价；dW 1x1 与 db 融合结合序变化在既有 GPU 跨设备容差内，多 epoch loss 轨迹确定性偏移已登记

## 验证方式与结果
【构建/环境】Release build/、MYLIB_DEBUG_LAYER=OFF；最终 bench_train_perf.exe 17:13:03、test_v3_train_gpu 17:13:35、其余测试 17:17–17:24，均新于最终源文件（detect_head_operator.cpp 17:11:49）。最终源码构建前检查无活跃 cmake/msbuild/cl/link；构建中曾遇一次并行会话重建 rhi_opengl 导致 LNK1356（mylib_rhi_opengl.lib 短暂缺失），等待后重试成功，未改 ACL/构建目录。git HEAD 在本轮期间由 6ca69d82 前进到 5c24e9c8（并行会话 RHI 提交），T9 改动仍未提交、git diff --check T9 文件 exit=0。

【归因】T8 结论沿用：反向主成本是每 dispatch 的 RHI 描述符集创建/录制；T9 核心是减 dispatch。T9 探针（MYLIB_DH_PROFILE=1，batch8，默认构型）：[dh-prof] bwd_gpu disasm=10.573 branch=228.839 sum=2.575 fused_add=0 disp=1/114/3（detect_head GPU 反向节点 118 dispatch；stage B 114）。同进程 batch8 --epochs 3 的 dispatch_total：最终默认（DX/DW/FUSE 开，ADD 关）2916/3=972/epoch，四开关全 0 3165/3=1055/epoch（=T8 基线 5275/5）⇒ 默认 −83/epoch。单开关（其余开时）：DX=0 +24、DW=0 0、FUSE=0 +62、ADD=0 +2（/epoch）。

【A/B（同窗 epoch 配对，bench_train_perf --arms batch --epochs 13 --ab-env NAME，epoch0 丢弃，n_each=6；Turbo 6fecc5ae、无并行构建）】最终构建三开关组 DX,DW,FUSE：off 116.938 / on 114.419 ms/图（−2.2%；窗口 CPU perf 152–164%）；四开关组（含 ADD=1）off 122.861 / on 119.610（−2.6%）；逐开关：DX 124.562→123.325（−1.0%）、DW 125.007→123.030（−1.6%）、FUSE 125.843→120.961（−3.9%）、ADD 124.304→124.471（+0.13% 噪声）；另一窗：DX 112.254→112.347（+0.08%）、DW 206.240→203.120（−1.5%）、FUSE 226.541→217.286（−4.1%）、ADD 205.364→204.161（−0.6%，perf 回落窗，取同窗相对）。缺省极性：DX/DW/FUSE 保留开；ADD 两窗方向不一致、不能证明缺省开不劣 ⇒ 按 T8 SANITIZE 先例改缺省 0、=1 显式开启。

【干净默认 batch8（--arms batch --take 8 --batch 8 --img 640 --epochs 5，Turbo）】有效主窗（CPU perf 采样 162.1/164.6/165.1%，无并行构建；LM Studio UI 空闲、GPU compute 计数器无其他计算进程）：3 次 run 中位 = 110.531 / 109.849 / 109.963 ms/图 ⇒ 三次中位 109.963 ms/图（≤115 D1、≤125 C1；≤100 冲刺未达）；每次 dispatch_total=4860（972/epoch）、up_bytes=515,878,356、down_bytes=147,892,540、bwd_gpu=32+5、bwd_gpu_failed=0、loss 轨迹 47.2747/42.3025/41.3352/38.4803/34.9219。另两窗（perf 150–177%，有后台/会话负载）run 中位 119.156 / 118.435（各次 115.8–120.7），记录为窗口抖动；一窗 perf 80–101% 时 263.205/242.375/239.568（判 INVALID，不作门，与 T7 无效窗同因）。

【测试（最终构建，exe 直跑，日志 %TEMP%\\t9_evidence\\final_test_*.log）】test_v3_train_gpu 5/5（新增 t9_conv_bwd_env_parity：192 张量 max_abs=1.91852e-07、max_rel=1.19856e-06、nan=0）、test_v3_trainer 18/18、test_v3_train_batch 7/7、test_v3_batch_parity 3/3（RHI vs CPU max_abs=1.86406e-4、ref_scale=66.274）、test_op_parity_operators 5/5（rows=15 cases=93 failed=0）、test_op_parity_fusion 7/7（cases=15 failed=0）、test_gpu_parity_ops ALL PASSED（PARITY-SUM PASS=44 FAIL=0 SKIP=0 N/A=1；回退档 12 行 FAIL=0）、test_gpu_training_e2e 1/1、test_gpu_conv2d 4/4（该 exe 显式初始化 opengl）、test_gpu_conv2d_gemm 7/7（GL）、test_detect_head 20/20、test_gpu_backward_tensor 18/18（GL）、test_train_session 5/5、test_v3_train_cmd_epilogue 2/2、test_gpu_c2f 28/28（DX12）、test_gpu_elementwise_add 10/10、test_yolov8_batch_train 1/1、test_conv2d_op 5/5、test_conv_bn_silu_fusion 3/3、test_gpu_parity_fp16 ALL PASSED、test_gpu_parity_fallback ALL PASSED、test_v3_batch_preview 8/8；全 T9 开关置 0 复跑 test_v3_train_gpu 5/5、test_v3_batch_parity 3/3、test_gpu_c2f 28/28、test_gpu_parity_ops ALL PASSED、test_v3_trainer 18/18。test_dag_trainer 既有红（10/11，run_injects_assigner_only_when_explicit）未跑/未修（T7/HEAD 既有）。ctest 未用（exe 直跑）。

【数值语义】dX 1x1 直达（col 对 1x1 仅重排、累加序相同）与阶段 C 融合加（单次 fp32 加法）逐位等价；dW 1x1（组归约→split-K GEMM）与 db 融合（par 树形归约→split/lx 序）改变浮点结合序，多 epoch loss 轨迹确定性偏移：全关 47.2747/42.3025/41.3352/38.5183/34.4005/32.9668，全开 47.2747/42.3025/41.3352/38.4803/34.9219/33.5804；在既有容差内（对拍证据如上）。

【diff 范围】T9 仅 8 个文件：src/AI/neural_network/operators/{conv2d_operator,detect_head_operator}.cpp、include/AI/neural_network/gpu/shaders/{conv2d_shader,detect_assemble_shader}.h、tests/ai/neural_network/v3/test_v3_train_gpu.cpp、docs/开发手册/ai/neural_network/operators/{conv2d_operator,detect_head_operator}.md、docs/开发手册/ai/neural_network/v3/train.md（与 T8 共享文件，仅追加 T9 段）；未改 v1/数据集/CPU loss/data/BN/优化器语义、未改缺省 n=8；bench_train_perf.cpp 的改动属 T8 未触碰；工作区其他并行改动未触碰；git diff --check（T9 文件）exit=0。

## 未完成项
- D1 必达 ≤115 在本轮有效主窗达成（三次中位 109.963），但仅一个有效窗口；其余窗口 118–120、无效窗 239–263（perf 80–101%），最终 D1/T12 需独立同窗复测；≤100 冲刺未达
- 8 头梯度缓冲复用未实施（降级项，理由见 decisions/手册）
- 阶段 B 链合并提交未做代码改动（判定已由节点级命令批覆盖）
- test_dag_trainer 既有红（10/11，run_injects_assigner_only_when_explicit）未修（T7/HEAD 既有、非 T9 范围）
- ctest 未运行（exe 直跑替代）
- test_gpu_conv2d/test_gpu_conv2d_gemm/test_gpu_backward_tensor/test_gpu_training_e2e 在本环境走 OpenGL（不覆盖 DX12 新内核）；DX12 覆盖来自 test_v3_train_gpu/test_v3_batch_parity/test_gpu_c2f/test_gpu_parity_ops
- 并行会话在 build/ 并发构建导致一次 LNK1356（rhi_opengl.lib 短暂缺失），已重试成功；后续仍需构建前查空闲
- 本检查点不自动提交、不 finalize；等待父会话派只读质量轮

## 遗留风险
- 性能窗口敏感：CPU perf 156–177% 时读数 110–120ms/图，perf 80–101% 时 239–263ms/图；T9 的有效主窗（perf 162–165%）读数 109.963 与两个较差有效窗（118–119）并存，跨窗绝对比较不作纯归因；同窗 A/B（−2.2%）为准
- MYLIB_V3_CONV_BWD_1X1_DW 与 DWDB_FUSE 改变浮点结合序，多 epoch loss 轨迹相对全关确定性偏移（已登记，既有容差内）；若上游要求位级 loss 轨迹需把两开关缺省置 0
- ADD_FUSED 缺省关：其 shader 仅在 =1 时启用，默认路径不覆盖该 shader（已由 test_v3_train_gpu::t9_conv_bwd_env_parity 的 =1 臂覆盖一次）；未来若启用需再跑同窗 A/B
- db 融合复用 sA 共享内存并在 K 循环后做组内归约；若未来改 sA 用途/屏障策略需复核；该段仅在 db_mode!=0 执行
- 1x1 dX 绑定 W[OC][IC] 原生布局，权重布局若变更需同步复核；当前 ensure_params_on_gpu 固定 image 布局
- 并行会话持续改 build/ 与源码（本轮 HEAD 前进两次、一次 LNK1356）；bench/测试 exe 编入并行未提交 RHI/debug/data 改动，跨窗/跨提交漂移会使读数失效
- bench exe 的 final valid window 未记录 nvidia-smi（本机命令不可用）；只记录 CPU perf 采样与无 GPU compute 计数器占用

## 下一步建议
等待父会话派 T9 只读质量轮：独立复跑 clean batch8 ×3（建议先确认 CPU perf≥~150% 且无并行构建/后台负载；主窗读数 109.963）、同窗 A/B（三开关组 off/on、逐开关）、检测头/conv2d 对拍与 v3 回归、diff/手册/开关缺省核对（ADD 缺省 0 的 A/B 证据）、1×1 门槛说明审查；随后进入 T10（入口/会话层纯拷贝消除），T11 条件进入，T12 最终质量轮做 D1 三读数与 batch10 连续性对照。质量轮可复核：若 ADD 在更大 n 证明不劣可再改缺省开；若窗口再遇 perf 80–92% 应判 INVALID 等窗口。

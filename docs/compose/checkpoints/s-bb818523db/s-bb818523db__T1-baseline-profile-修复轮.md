# T1-baseline-profile-修复轮

生成时间：2026-12-19T09:08:09.802Z
> 会话：s-bb818523db

## 本轮目标
修复 T1 质量轮 FAIL 项：①用修复后的探针在暖态（预热 1 轮+3 次独立进程同窗）重取 zhizhiworkroom n=8 ON profile 并按中位重算 stages/Top/残差/固定计数；②在 train_session.cpp 调试层插桩窄例外内把 backward_batched 节点 span 前移到 GPU 反向块之前并计入 GPU gouts 梯度字节，使 backward 节点 wall/grad_bytes 可读；③更正 det D2H/dPred 字节口径；④补命令回显、git_status_start、窗口/电源/GPU 信息；⑤按暖态证据重排 T2 清单。不做任何 T2 优化。

## 变更文件
- src/AI/neural_network/v3/run/train_session.cpp — 唯一受控源码改动（+38/-3）：新增仅 MYLIB_V3_PROFILE=1 生效的局部宏 V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS（OFF 展开 ((void)0)）；backward_batched 的 V3TPROF_NODE_DECL/V3TPROF_GRAD_BYTES_DECL 由原 GPU 反向块之后前移到块前（现 L1970-1971），NODE_END 保留节点末尾（L2278）；GPU 成功路径在 gouts 被消费前按 GpuTensor::size_bytes() 累计 grad_bytes（L2024），CPU/回退路径保留原 gin 累加（L2277）；插桩点后 15 条提前 return 全部补 NODE_END（脚本核对缺失 0）。不改数值/控制流/语义。
- build/profile_on/evidence_repair/ — 新增 T1 修复轮证据目录（未覆盖原 build/profile_on/evidence/）：warmup.log/run1-3.log、{warmup,run1,run2,run3}_zhizhi_n8/{v3_train_profile.csv,stages.csv,json,v3_train_gpu.csv}、off_batch8_repair.log、off_batch10_repair.log、analysis.txt、analyze.ps1、commands.txt、window_info.txt、git_status_start.txt、git_status_end.txt、train_session_repair.diff、verification.txt、T1_readout_repair.md。
- 未修改 include/、examples/、tests/、docs/ 或其它生产源码；未改 T1 原始证据；未 commit；未读图；未改方案。

## 关键决策
- 暖态取证：先独立进程预热 1 次丢弃首跑，再 3 次独立进程同窗测量（17:01:17-17:01:48），逐次列出并用三次中位归因；不采用 T1 首跑 4.79 s/18.05% 数。
- backward 节点插桩修正采用 train_session.cpp 内局部宏 V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS 计 GpuTensor::size_bytes()，避免改 train_profile.h（超出窄例外）；OFF 展开 ((void)0) 不改行为。
- GPU 成功路径按 gouts 计字节、gin 为空，故末尾对 gin 的累加不重复；仅 gouts.size()==node.inputs.size() 的成功分支计数，回退 CPU 时仍由 gin 计数。
- 字节口径按源码重算：det/D2H 与 dPred=4,368,000 floats=17,472,000 B/批；download 29,578,508=17,472,000+12,064,908(grad)+41,600(BN)；原 T1 的 29,578,508B det D2H 与 5,644,800 floats 判错。
- OFF 基线仍以 T1 的 OFF 证据为准，同时用重建后的 bench 同窗复测作行为回归/量级对照，不把 ON 开态数当 OFF 性能。
- T2 优先级按暖态证据重排：backward c2f/detect_head/conv2d 为前三，forward 热核其次，会话层固定开销降级；每项保留 env A/B 与 C4 数值对拍。

## 验证方式与结果
1) ON 构建：cmake --build build/profile_on --config Release --target train_profile_probe，exit 0（train_session.cpp 重编译链接；CMakeCache MYLIB_DEBUG_LAYER:BOOL=ON）；探针 stdout 首行 compile-time MYLIB_V3_PROFILE=1 MYLIB_DEBUG_PROFILE=1 RHI_DEBUG_ENABLE=1。2) ON 暖态：warmup（丢弃）+ run1/run2/run3 均 exit 0；每次 2 批、148 节点行=2×(37 fwd+37 bwd)；n=8、nan=0；epoch1=1477.37/1503.59/1463.79 ms（中位 1477.37），残差=5.08%/5.87%/5.20%（中位 5.20%）；backward 74 行(2 epoch) grad_bytes 全非零（每 epoch 37/37，epoch1 总量 602,931,200 B，2 epoch 总量 1,205,862,400 B）；backward 节点 wall 可读（run1 epoch1 0.2993–236.9603 ms，n36 detect_head=236.9603 ms）。3) OFF 重建与复测：cmake --build build --config Release --target bench_train_perf exit 0（CMake 因并行会话改 tests CMakeLists 自动 reconfigure；仅既有 C4530/C4240/LNK4075 警告）；batch=8 中位 182.191 ms/图（T1 基线 184.199）、batch=10 中位 186.726（T1 基线 190.637），计数与 T1 完全一致（dispatch 4655、cmd 370、readbacks 90、resync 5/60,324,540B、down 147,892,540B、gpu_grad_add 6、param_flush 37），无回归。4) git：git diff 仅 train_session.cpp 为本轮改动；git diff --check 该文件通过；git status start/end Compare-Object 差异 0 行；t1_evidence_tmp 等根 scratch 不存在；未 commit。

## 未完成项
- stages.csv 无 epoch 维：stage 行只能给 2 epoch 汇总；epoch1 仅能从节点行得 fwd/bwd 节点合计与按公式估计的残差（epoch1 估计中位 78.05 ms），非独立打点的 epoch1 stage。
- 残差 191.42 ms/2 epoch（5.20%）内未打点项（sync_params_to_gpu、inject_dpred、NaN 扫描、zero_grad、scheduler、批次簿记）未逐项 A/B；stage 内节点外 gap（2 epoch fwd 约 66.46 ms、bwd 约 56.42 ms）未细分。
- backward 节点 span 含 GPU 反向 + accumulate + 节点 close，尚不能从本次数据拆成纯内核 vs 提交/收口；小节点读数（fwd silu≈0.38 ms/节点、bwd silu≈2.17 ms/节点）仅支持固定开销较小。
- 正常运行 bwd_cpu=0、bwd_batch_cpu=0：CPU/回退路径的 gin grad_bytes 与 15 条提前 return 的 NODE_END 仅代码核对，未运行时触发。
- 本轮未跑 CTest（T1 修复轮范围仅取证/插桩）；T2/T3 需跑 v3 训练回归。
- T2 优化一项未做；默认 n=8（app_config.h/bench 默认/手册）未改；未 commit、未收尾。

## 遗留风险
- ON 数据含调试层插桩开销、且为暖态；仅用于归因，不能作 OFF 性能门。
- stages.csv 无 epoch 维，epoch1 残差为按非节点 stage 总量/2 的估计，逐次 77.76/78.05/84.63 ms，可能受 epoch0/1 分布影响。
- backward 节点 wall 包含节点级命令批 close/accumulate，c2f 单节点 30-87 ms 中仍可能混有分配/收口/首用开销；T2 需逐项 A/B 再动内核。
- 暖态三次仍有小幅波动（epoch1 ±1.4%，残差 5.08-5.87%）；已列逐次值并以中位归因。
- 本轮窄例外仅 train_session.cpp；本地局部宏是新增调试层名称，需质量轮确认仍属插桩窄例外；OFF 目标已编译运行验证为空展开。
- 并行会话在 include/src/examples/tests/docs 有大量既有工作树改动（git status 128 行），T2 开工须按基线核对；本轮未触碰。
- CPU/回退 grad_bytes 与提前 return NODE_END 未运行时触发（本轮全 GPU bwd），仅代码核对。
- 驱动版本本次由 WMI 取得 32.0.16.2140；nvidia-smi 不可用，未记录 GPU 实时功耗/温度。

## 下一步建议
T2 按暖态证据优先级开工：1) backward GPU c2f（epoch1 440.72 ms，backward 50.5%，~29.8% epoch1 wall；8 节点 n06=86.60/n10=80.35/n14=64.57/n25=53.36/n22=44.62/n35=40.33/n30=37.78/n18=32.06 ms）；2) backward detect_head n36=236.96 ms（27.1% bwd，grad 22,937,600 B）；3) backward conv2d=136.89 ms（15.7% bwd，n03=32.42 ms，grad 52,428,800 B）；4) forward c2f=161.42、conv2d=103.47、detect_head=91.63 ms（合计 24.1% epoch1 wall）；5) 会话层固定开销（74 submits/18 readbacks/批、12,064,908B 参数重传、29,578,508B download 含 det D2H 17,472,000B+grad 12,064,908B+BN 41,600B；残差 5.20%+stage gap 约 3.3%）——已降级，先逐项量化、禁止跨节点整段合批；6) CPU loss 187.22 ms/2 epoch（~5.1% wall）等小项；7) 必做 C2 默认 n=8（examples/model/app_config.h、bench_train_perf.cpp、手册），保留 --batch 10/take 8 对照。每项先同窗 A/B + 正确性对拍 + env 开关回退。

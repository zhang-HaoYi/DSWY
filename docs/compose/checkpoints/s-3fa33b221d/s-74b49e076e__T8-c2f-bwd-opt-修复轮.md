# T8-c2f-bwd-opt-修复轮

生成时间：2026-12-20T08:18:45.724Z
> 会话：s-74b49e076e

## 本轮目标
只闭合 T8 质量轮指出的问题：补 batch8 端到端同窗配对 A/B 并裁定四开关缺省极性；修 A/B 口径与手册；评估/闭合 ④ sanitize 与链尾 add 融合、① 中间梯度驻留；去掉 add_gpu 缺省计时开销；把位级证据改为真实 GPU 证据；登记 test_dag_trainer 既有红；复跑 16 项回归并干净窗口重测 batch8。

## 变更文件
- src/AI/neural_network/operators/c2f_operator.cpp：MYLIB_V3_C2F_BWD_SANITIZE 极性改为缺省关、仅精确 "1" 开（其余 RESIDENT/ADD_INPLACE/SLICE_FIXED 仍缺省开、"0" 关）；更新开关注释说明 ④ 的极性理由；未改 c2f 反向数值/编排逻辑。
- include/AI/neural_network/operators/c2f_operator.h：驻留槽注释更正为「缺省开；MYLIB_V3_C2F_BWD_RESIDENT=0 关」（仅注释）。
- src/AI/neural_network/operators/elementwise_add_operator.cpp：非 dst 版 add_gpu(a,b) 的 alloc 段改为仅 TRACE=3 才调用 steady_clock（缺省无时钟/U耗时）；dst 重载计时仍仅 TRACE=3；每调用 getenv 的开关/探针纪律保持不变。
- tests/ai/neural_network/v3/bench_train_perf.cpp：--ab-env 支持逗号分隔多 env；非 breakdown 下新增按 epoch 奇偶配对（epoch0 丢弃；[bench-ab] 打印 off/on 的 ms_per_img 中位；CPU 臂不参与）；breakdown 仍为逐样本档（MYLIB_V3_TRAIN_BATCH=0，n_each=11）；更新文件头/参数注释。
- docs/开发手册/ai/neural_network/operators/c2f_operator.md：§5.5 更新 SANITIZE 缺省=0、四个开关的 batch8 同窗 A/B 与干净 batch8 读数、真实 GPU 位级证据（删除 test_dag_trainer 作为位级证据并说明其为 T8 前既有红）、④/① 降级项与理由、TRACE 仅在 =3 时计时。
- docs/开发手册/ai/neural_network/v3/train.md：§13.19 T8 表 5 行标注 breakdown 为逐样本（n_each=11）口径、补 batch8 同窗 A/B 证据、SANITIZE 缺省改 0、TRACE 计时口径；表后新增 T8 极性/A/B/降级/回归说明（含 test_dag_trainer 既有红登记）。

## 关键决策
- 四开关缺省极性：RESIDENT/ADD_INPLACE/SLICE_FIXED 保留 ON（batch8 A/B 分别 −1.4%/−3.3%/−2.7%）；SANITIZE 改 OFF（batch8 门协议无法证明缺省开不劣，D1 中间态优先；env=1 显式可开）。
- batch8 端到端配对 A/B 采用 bench_train_perf 非 breakdown 的按 epoch 奇偶配对（epoch0 丢弃，CSV env 列表）；--breakdown --ab-env 保持逐样本归因（MYLIB_V3_TRAIN_BATCH=0，n_each=11），两者口径已在手册区分。
- ④ sanitize 与链尾 add 融合判为降级项（cv1 逆序链尾是 conv2d backward，无 elementwise add 可融合；再融合门槛跨 T8 且改 NaN 语义）。
- ① 子链中间梯度驻留判为降级项（已由 buffer_pool::acquire 池化；allocate 段中位 0.001–0.002ms，无收益空间）。
- 位级等价证据改用真实 GPU：bench ON/OFF 5 epoch loss 逐位一致 + 15 项 GPU/对拍测试 exit=0；删去 test_dag_trainer 作为 T8 GPU 证据并标注其既有红。

## 验证方式与结果
构建：构建前查无活跃 cmake/MSBuild/cl/link；并行会话 16:05 起在同一个 build/ 跑 test_overfit_single_image 导致两次 LNK1104（mylib_ai_neural_network.lib、mylib_network.lib 被占用，命令仍为 cmake --build build --config Release --target ...）；等待其结束后重跑同一命令成功，bench_train_perf.exe 16:06:32、16 个测试 exe 16:06:59–16:13:37 全部重建。\n\nbatch8 端到端 A/B（新能力：bench_train_perf --arms batch --epochs 13 --ab-env NAME[,NAME...]；按 epoch 奇偶配对，epoch0 丢弃，n_each=6；环境：Turbo 6fecc5ae、无并行构建、GPU 0%/74MiB、CPU load 2–8%，2026-12-20 16:14）：\n- 四开关整组：off 每轮 [124.012,121.509,115.145,119.904,114.504,119.568] 中位 119.736；on 每轮 [114.471,114.264,120.304,115.370,122.912,118.027] 中位 116.699（−2.5%）。\n- RESIDENT：off [114.911,120.895,118.982,114.580,116.851,112.578] 中位 115.881；on [114.340,116.915,114.229,112.693,113.159,126.880] 中位 114.285（−1.4%）。\n- ADD_INPLACE：off [120.291,116.049,120.032,114.877,117.516,117.549] 中位 117.532；on [113.323,113.790,122.917,113.265,113.547,122.687] 中位 113.668（−3.3%）。\n- SLICE_FIXED：off [114.073,117.931,119.828,123.727,115.691,121.883] 中位 118.880；on [113.405,114.019,115.831,123.813,121.881,115.568] 中位 115.700（−2.7%）。\n- SANITIZE：off [114.620,123.922,115.208,113.444,115.437,116.854] 中位 115.323；on [115.580,121.237,113.521,113.915,119.573,117.248] 中位 116.414（+0.9%，噪声；该开关只在每个 C2fOperator 一次的首建生效、落在 epoch0，epoch0 后两臂走同一代码路径，batch8 门协议无法证明缺省开不劣 ⇒ 按 D1/指令改缺省 OFF）。一次性收益计数：up_bytes 392,998,356（开）vs 515,878,356（关），约 122.88MB 上传被 8 个 C2f 实例批内清零取代。\n- 前一同窗（16:00 旧极性二进制、显式 env）整组 off 127.217 / on 124.929（−1.8%），逐开关 ON 中位均 ≤ OFF（RESIDENT 124.192 vs 127.045、ADD_INPLACE 122.013 vs 124.650、SLICE_FIXED 123.155 vs 126.144、SANITIZE 124.911→125.412 噪声）。\n- 协议口径复核：--breakdown --ab-env CSV 路径 exit=0，off bwd 304.968 / on 278.98 ms，bwd_dispatches 555 vs 529，n_each=11；该路径仍强制 MYLIB_V3_TRAIN_BATCH=0（逐样本），仅归因、不作 batch8 门。\n\n干净 batch8（默认构型 = 前三开关开、SANITIZE 关；Turbo；无并行构建；GPU 0%/74MiB；CPU load 2–8%；warmup 丢弃后每进程取 epoch1–4 中位）：run1 每轮 [116.416,114.023,119.988,113.677] 中位 115.219；run2 [118.102,119.644,126.338,120.346] 中位 119.995；run3 [115.656,115.746,116.902,116.600] 中位 116.173；三次中位 115.219/119.995/116.173 ⇒ 总中位 116.173 ms/图（≤125 硬线；仍 >115 的 D1 必达线，如实记录）。dispatch_total=5275，up_bytes=515,878,356。\n\n回归（最终构建，exe 直跑，%TEMP%/t8_fix_evidence/reg_*.log）：15/16 exit=0 —— test_gpu_c2f 28/28、test_gpu_elementwise_add 10/10、test_gpu_channel_slice 10/10、test_gpu_parity_ops ALL PASSED（表行 44 PASS/0 FAIL）、test_op_parity_operators 93 用例 failed=0、test_op_parity_fusion 15 用例 failed=0、test_v3_batch_parity 3/3、test_v3_train_gpu 4/4、test_v3_train_batch 7/7、test_v3_trainer 18/18、test_train_session 5/5、test_gpu_training_e2e 1/1、test_gpu_backward_tensor 18/18、test_v3_train_cmd_epilogue 2/2、test_yolov8_batch_train 1/1。test_dag_trainer exit=1、10/11：run_injects_assigner_only_when_explicit（X=26.038437/Z=26.728767/Y=25.986013，期望 Y==Z），与质量轮/T7 既有红同一失败；非 T8 引入、未修。\n\n范围/清洁：git diff --check exit=0；仅 T8 的 8 个跟踪文件（c2f_operator.{cpp,h}、elementwise_add_operator.{cpp,h}、channel_slice_shader.h、bench_train_perf.cpp、c2f_operator.md、train.md）+ 新增 fill_zero_shader.h；未碰 v1/数据集/并行 RHI/debug/data/方案文件；未 git add/commit。证据日志在 %TEMP%/t8_fix_evidence/（final_ab_*.log、clean_final_*.log、reg_*.log、breakdown_csv_check.log、env_*.txt）。

## 未完成项
- D1 ≤115 ms/图必达线未达：T8 最终干净默认 batch8 三次中位 116.173（≤125 硬线已满足），需 T9/T10 继续。
- ④「sanitize 与链尾 add 融合」未实现，按当前结构不可在 T8 范围内等价实施；仅其「避免首建关批同步」一半以 MYLIB_V3_C2F_BWD_SANITIZE=1 实现且缺省关（降级项已写入 c2f_operator.md §5.5 与 train.md §13.19）。
- ① 的中间梯度缓冲池驻留仅覆盖 grad_f/grad_cv1；子链中间梯度已由子算子 allocate_gpu_tensor→buffer_pool 自动池化，c2f 驻留需改子算子 backward 接口（降级项已写入）。
- test_dag_trainer 既有红（run_injects_assigner_only_when_explicit）未修，按既有红登记；非 T8 范围。
- ctest 未跑（写 build/Testing 受限），全部 exe 直跑替代。
- bench exe 编入并行未提交 RHI/debug/data 改动，干净读数与 T7 124.518 的绝对跨窗口比较不作纯 T8 归因；T8 归因以同窗 A/B 为准。

## 遗留风险
- 并行会话与当前会话共用 build/：16:05 两个 LNK1104 已证实并发构建会锁 lib；后续构建前必须确认 cmake/MSBuild/cl/link 空闲并避免并行启动。
- SANITIZE 缺省关：若后续想保留其一次性收益（约 122.88MB 上传/8 个 C2f 实例批内清零+首建同步避免），需用包含 epoch0 的非门协议重新证明不劣再改极性（当前仅 env=1 可用）。
- 干净窗口三次中位 116.173 但单次散布 115.219–119.995，且与 T7 基线跨窗口差受并行改动影响；T12 仍需同窗复测。
- 驻留槽长期持有缓冲可能挤占 buffer_pool 空闲供给（实现轮既有风险，本轮未单独 A/B）。
- 并行会话改动（RHI/debug/data/测试 CMakeLists）在本轮构建时被一并编入，后续源码漂移会使本检查点读数失效。

## 下一步建议
T9/T10 继续；T12 需在无并行构建/无 GPU 争用的同窗复测 batch8 并达 ≤115/≤125、batch10 连续性对照。若后续决定 SANITIZE 缺省开，需新增含 epoch0 的冷启配对协议证明不劣后再改极性。test_dag_trainer 既有红由 CQGLW-TAA 责任方处理，本任务不修。

---

# T8-c2f-bwd-opt-修复轮

生成时间：2026-12-20T08:19:11.791Z
> 会话：s-74b49e076e

## 本轮目标
只闭合 T8 质量轮指出的问题：补 batch8 端到端同窗配对 A/B 并裁定四开关缺省极性；修 A/B 口径与手册；评估/闭合 ④ sanitize 与链尾 add 融合、① 中间梯度驻留；去掉 add_gpu 缺省计时开销；把位级证据改为真实 GPU 证据；登记 test_dag_trainer 既有红；复跑 16 项回归并干净窗口重测 batch8。

## 变更文件
- src/AI/neural_network/operators/c2f_operator.cpp：MYLIB_V3_C2F_BWD_SANITIZE 极性改为缺省关、仅精确 "1" 开（其余 RESIDENT/ADD_INPLACE/SLICE_FIXED 仍缺省开、"0" 关）；更新开关注释说明 ④ 的极性理由；未改 c2f 反向数值/编排逻辑。
- include/AI/neural_network/operators/c2f_operator.h：驻留槽注释更正为「缺省开；MYLIB_V3_C2F_BWD_RESIDENT=0 关」（仅注释）。
- src/AI/neural_network/operators/elementwise_add_operator.cpp：非 dst 版 add_gpu(a,b) 的 alloc 段改为仅 TRACE=3 才调用 steady_clock（缺省无计时开销）；dst 重载计时仍仅 TRACE=3；每调用 getenv 的开关/探针纪律保持不变。
- tests/ai/neural_network/v3/bench_train_perf.cpp：--ab-env 支持逗号分隔多 env；非 breakdown 下新增按 epoch 奇偶配对（epoch0 丢弃；[bench-ab] 打印 off/on 的 ms_per_img 中位；CPU 臂不参与）；breakdown 仍为逐样本档（MYLIB_V3_TRAIN_BATCH=0，n_each=11）；更新文件头/参数注释。
- docs/开发手册/ai/neural_network/operators/c2f_operator.md：§5.5 更新 SANITIZE 缺省=0、四个开关的 batch8 同窗 A/B 与干净 batch8 读数、真实 GPU 位级证据（删除 test_dag_trainer 作为位级证据并说明其为 T8 前既有红）、④/① 降级项与理由、TRACE 仅在 =3 时计时。
- docs/开发手册/ai/neural_network/v3/train.md：§13.19 T8 表 5 行标注 breakdown 为逐样本（n_each=11，MYLIB_V3_TRAIN_BATCH=0）口径、补 batch8 同窗 A/B 证据、SANITIZE 缺省改 0、TRACE 计时口径；表后新增 T8 极性/A/B/降级/回归说明（含 test_dag_trainer 既有红登记）。

## 关键决策
- 四开关缺省极性：RESIDENT/ADD_INPLACE/SLICE_FIXED 保留 ON（batch8 A/B 分别 −1.4%/−3.3%/−2.7%）；SANITIZE 改 OFF（batch8 门协议无法证明缺省开不劣，D1 中间态优先；env=1 显式可开）。
- batch8 端到端配对 A/B 采用 bench_train_perf 非 breakdown 的按 epoch 奇偶配对（epoch0 丢弃，CSV env 列表）；--breakdown --ab-env 保持逐样本归因（MYLIB_V3_TRAIN_BATCH=0，n_each=11），两者口径已在手册区分。
- ④ sanitize 与链尾 add 融合判为降级项（cv1 逆序链尾是 conv2d backward，无 elementwise add 可融合；再融合门槛跨 T8 且改 NaN 语义）。
- ① 子链中间梯度驻留判为降级项（已由 buffer_pool::acquire 池化；allocate 段中位 0.001–0.002ms，无收益空间）。
- 位级等价证据改用真实 GPU：bench ON/OFF 5 epoch loss 逐位一致 + 15 项 GPU/对拍测试 exit=0；删去 test_dag_trainer 作为 T8 GPU 证据并标注其既有红。

## 验证方式与结果
构建：构建前查无活跃 cmake/MSBuild/cl/link；并行会话 16:05 起在同一个 build/ 跑 test_overfit_single_image 导致两次 LNK1104（mylib_ai_neural_network.lib、mylib_network.lib 被占用，命令仍为 cmake --build build --config Release --target ...）；等待其结束后重跑同一命令成功，bench_train_perf.exe 16:06:32、16 个测试 exe 16:06:59–16:13:37 全部重建。

batch8 端到端 A/B（新能力：bench_train_perf --arms batch --epochs 13 --ab-env NAME[,NAME...]；按 epoch 奇偶配对，epoch0 丢弃，n_each=6；环境：Turbo 6fecc5ae、无并行构建、GPU 0%/74MiB、CPU load 2–8%，2026-12-20 16:14）：
- 四开关整组：off 每轮 [124.012,121.509,115.145,119.904,114.504,119.568] 中位 119.736；on 每轮 [114.471,114.264,120.304,115.370,122.912,118.027] 中位 116.699（−2.5%）。
- RESIDENT：off [114.911,120.895,118.982,114.580,116.851,112.578] 中位 115.881；on [114.340,116.915,114.229,112.693,113.159,126.880] 中位 114.285（−1.4%）。
- ADD_INPLACE：off [120.291,116.049,120.032,114.877,117.516,117.549] 中位 117.532；on [113.323,113.790,122.917,113.265,113.547,122.687] 中位 113.668（−3.3%）。
- SLICE_FIXED：off [114.073,117.931,119.828,123.727,115.691,121.883] 中位 118.880；on [113.405,114.019,115.831,123.813,121.881,115.568] 中位 115.700（−2.7%）。
- SANITIZE：off [114.620,123.922,115.208,113.444,115.437,116.854] 中位 115.323；on [115.580,121.237,113.521,113.915,119.573,117.248] 中位 116.414（+0.9%，噪声；该开关只在每个 C2fOperator 一次的首建生效、落在 epoch0，epoch0 后两臂走同一代码路径，batch8 门协议无法证明缺省开不劣 ⇒ 按 D1/指令改缺省 OFF）。一次性收益计数：up_bytes 392,998,356（开）vs 515,878,356（关），约 122.88MB 上传被 8 个 C2f 实例批内清零取代。
- 前一同窗（16:00 旧极性二进制、显式 env）整组 off 127.217 / on 124.929（−1.8%），逐开关 ON 中位均 ≤ OFF（RESIDENT 124.192 vs 127.045、ADD_INPLACE 122.013 vs 124.650、SLICE_FIXED 123.155 vs 126.144、SANITIZE 124.911→125.412 噪声）。
- 协议口径复核：--breakdown --ab-env CSV 路径 exit=0，off bwd 304.968 / on 278.98 ms，bwd_dispatches 555 vs 529，n_each=11；该路径仍强制 MYLIB_V3_TRAIN_BATCH=0（逐样本），仅归因、不作 batch8 门。

干净 batch8（默认构型 = 前三开关开、SANITIZE 关；Turbo；无并行构建；GPU 0%/74MiB；CPU load 2–8%；warmup 丢弃后每进程取 epoch1–4 中位）：run1 每轮 [116.416,114.023,119.988,113.677] 中位 115.219；run2 [118.102,119.644,126.338,120.346] 中位 119.995；run3 [115.656,115.746,116.902,116.600] 中位 116.173；三次中位 115.219/119.995/116.173 ⇒ 总中位 116.173 ms/图（≤125 硬线；仍 >115 的 D1 必达线，如实记录）。dispatch_total=5275，up_bytes=515,878,356。

回归（最终构建，exe 直跑，%TEMP%/t8_fix_evidence/reg_*.log）：15/16 exit=0 —— test_gpu_c2f 28/28、test_gpu_elementwise_add 10/10、test_gpu_channel_slice 10/10、test_gpu_parity_ops ALL PASSED（表行 44 PASS/0 FAIL）、test_op_parity_operators 93 用例 failed=0、test_op_parity_fusion 15 用例 failed=0、test_v3_batch_parity 3/3、test_v3_train_gpu 4/4、test_v3_train_batch 7/7、test_v3_trainer 18/18、test_train_session 5/5、test_gpu_training_e2e 1/1、test_gpu_backward_tensor 18/18、test_v3_train_cmd_epilogue 2/2、test_yolov8_batch_train 1/1。test_dag_trainer exit=1、10/11：run_injects_assigner_only_when_explicit（X=26.038437/Z=26.728767/Y=25.986013，期望 Y==Z），与质量轮/T7 既有红同一失败；非 T8 引入、未修。

范围/清洁：git diff --check exit=0；仅 T8 的 8 个跟踪文件（c2f_operator.{cpp,h}、elementwise_add_operator.{cpp,h}、channel_slice_shader.h、bench_train_perf.cpp、c2f_operator.md、train.md）+ 新增 fill_zero_shader.h；未碰 v1/数据集/并行 RHI/debug/data/方案文件；未 git add/commit。证据日志在 %TEMP%/t8_fix_evidence/（final_ab_*.log、clean_final_*.log、reg_*.log、breakdown_csv_check.log、env_*.txt）。

## 未完成项
- D1 ≤115 ms/图必达线未达：T8 最终干净默认 batch8 三次中位 116.173（≤125 硬线已满足），需 T9/T10 继续。
- ④「sanitize 与链尾 add 融合」未实现，按当前结构不可在 T8 范围内等价实施；仅其「避免首建关批同步」一半以 MYLIB_V3_C2F_BWD_SANITIZE=1 实现且缺省关（降级项已写入 c2f_operator.md §5.5 与 train.md §13.19）。
- ① 的中间梯度缓冲池驻留仅覆盖 grad_f/grad_cv1；子链中间梯度已由子算子 allocate_gpu_tensor→buffer_pool 自动池化，c2f 驻留需改子算子 backward 接口（降级项已写入）。
- test_dag_trainer 既有红（run_injects_assigner_only_when_explicit）未修，按既有红登记；非 T8 范围。
- ctest 未跑（写 build/Testing 受限），全部 exe 直跑替代。
- bench exe 编入并行未提交 RHI/debug/data 改动，干净读数与 T7 124.518 的绝对跨窗口比较不作纯 T8 归因；T8 归因以同窗 A/B 为准。

## 遗留风险
- 并行会话与当前会话共用 build/：16:05 两个 LNK1104 已证实并发构建会锁 lib；后续构建前必须确认 cmake/MSBuild/cl/link 空闲并避免并行启动。
- SANITIZE 缺省关：若后续想保留其一次性收益（约 122.88MB 上传/8 个 C2f 实例批内清零+首建同步避免），需用包含 epoch0 的非门协议重新证明不劣再改极性（当前仅 env=1 可用）。
- 干净窗口三次中位 116.173 但单次散布 115.219–119.995，且与 T7 基线跨窗口差受并行改动影响；T12 仍需同窗复测。
- 驻留槽长期持有缓冲可能挤占 buffer_pool 空闲供给（实现轮既有风险，本轮未单独 A/B）。
- 并行会话改动（RHI/debug/data/测试 CMakeLists）在本轮构建时被一并编入，后续源码漂移会使本检查点读数失效。

## 下一步建议
T9/T10 继续；T12 需在无并行构建/无 GPU 争用的同窗复测 batch8 并达 ≤115/≤125、batch10 连续性对照。若后续决定 SANITIZE 缺省开，需新增含 epoch0 的冷启配对协议证明不劣后再改极性。test_dag_trainer 既有红由 CQGLW-TAA 责任方处理，本任务不修。

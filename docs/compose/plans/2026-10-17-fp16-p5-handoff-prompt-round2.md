# fp16/fp32 混合精度 · 接续提示词（P5 待质量门 T1 · 2026-10-17 round2）

> 用法：把本文全文粘贴给下一个会话/子代理。下一会话看不到上一会话对话，本文 + 方案书 + P4 拆解计划即全部上下文。
> 本文取代 `2026-10-17-fp16-p5-handoff-prompt.md` 作为当前权威交接（该文写作于 T1 未启动前；round2 补入 2026-10-17 启动检查单实况与 T4-1 结清）。r3 及更早交接管 P4-r3 之前细节。

## 1. 身份与总目标

你是 My_lib 仓库（`E:\文档\work_space\C++\My_lib`，C++20 训练推理库）的实现者。任务 = fp16/fp32 混合精度：

- **阶段 A（路线 A：存储 fp16 + fp32 计算）**：P0–P4 已全部完成并验收（用户确认）；P5 性能 A/B 已跑完、数据在盘、**尚未质量门复审（T1）、尚未用户裁决（T2）**。
- **阶段 B（P6 路线 B 原生 fp16 计算）**：须用户明确指令后才开工，**不得自行启动**。
- **T4-1（TrainResult.timing 死字段补写）**：已完成、已确认、**未提交**（工作区 `dag_trainer.h/.cpp` 未暂存修改即其实现）——不属于你方 diff，不得触碰、不得随我方改动一并提交。

**首件动作（写任何代码之前）**：

1. `git status` 快照 + `git log -1` 记 HEAD。round2 写作时（2026-10-17）HEAD=`da5b1d6e`，工作区实况见 §2.0——以启动时实读为准。
2. 读三份文档：方案书 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`（§0 硬约束 C1–C8 / §9.2 双轨 / §10 P4–P6 / §11 风险）；施工说明书 `docs/compose/plans/2026-10-14-p4-breakdown-fp16.md`；本文 §2–§7。
3. 确认 P5 产物在盘：`build/tests/Release/neural_network/p5_perf_ab_dx12.md`（8251B；内容完整，末次写入时间戳可能晚于生成时间戳，以文内「生成时间: 2026-10-15 23:06:34」为准）；`test_fp16_perf_ab.exe`（2026-10-15 23:20 构建）。过程日志 `%TEMP%\p5ab_{batch20,batch8,smoke,final}.log` 可能已清理，缺失以 md 为准，**md 是唯一权威原始数**。
4. 用户并行的「降显存 / 充分利用 GPU」任务序列（T1–T16 系列）**主线已收束**；`dag_trainer` 两文件未暂存修改=T4-1。撞到并行改动引发的构建/运行报错：记录 + 等待用户处理，不擅修、不回滚、不归咎 fp16。构建冲突时等待 cmake 完成（不轮询、不放弃）。

## 2. 已完成状态

### 2.0 工作区实况（2026-10-17 启动检查单实读）

| 项 | 实况 |
|---|---|
| HEAD | `da5b1d6e8e301e4860fd9e0ee2607e7be4ee9584`（docs/plans 显存取证精化；与上一份交接锚点一致） |
| 未暂存修改 | `include/AI/neural_network/training/dag_trainer.h` + `src/AI/neural_network/training/dag_trainer.cpp` — **T4-1 实现**（`timing.epoch_times` 轮末唯一 push 点 + `avg_batch_seconds = total_seconds/(完成轮数×每轮批数)` + 四字段口径注释），用户已确认，**未提交、你方零触碰** |
| 未跟踪 | `h_list.txt`（用户临时）、`tests/ai/neural_network/test_fp16_perf_ab.cpp`（**T8 入库遗留**）、`docs/compose/plans/2026-10-17-fp16-p5-handoff-prompt.md`（上一份交接文）及本文 |
| CMake 登记 | `test_fp16_perf_ab` 登记块**已在库中**（`tests/ai/neural_network/CMakeLists.txt:1737-1763`）；源文件未入库 ⇒ 仓库对外不可构建该目标，本地可 |
| 源文件行数 | 实测 `test_fp16_perf_ab.cpp` = **1187 行**（上一份交接写 1258，漂移 71 行）——T1 必须实读核对协议常量块与主用例完整性，确认是收尾精简而非内容缺失 |
| 相关 exe 在盘 | `test_fp16_perf_ab` / `test_fp16_ops` / `test_fp16_lowconf_realdataset` / `test_gpu_c2f` / `test_yolov8_fp16_e2e` / `test_gpu_batch_norm_fp16` / `test_fp16_convert`（均 2026-10-15 构建） |

### 2.1 P0–P3（历史，权威记录见 `2026-10-12-fp16-fp32-handoff-prompt-round2.md`）

P0 基础设施（`core/fp16.h` 单源 RNE、TrainConfig 三字段、precision_scope、GpuTensor dtype 化）/ P1 GradScaler / P2 路线 A 存储管线（46 个 fp16 着色器变体 + 14 算子接线，变体独立 name 走 `fp16_select.h::pick_shader`）/ P3 BN fp16 4 对变体（统计缓冲显式 fp32、归约 float）。

### 2.2 P4（四轮全 PASS，阶段 A 收官；用户已确认）

| 轮 | 交付 | 关键数字 |
|---|---|---|
| r1（纯 CPU 批次） | c2f ON 臂 6 用例（`test_gpu_c2f.cpp:1914-2325`）；ciou/dfl 双语义对拍（`test_fp16_ops.cpp:1295-1420`）；churn / cand_pool round-trip 臂；targeted F10 | c2f 判定分支未触发（零编排层改动成立）；ciou/dfl 位级 mismatch=0、loss bits `0x41cd1882`、vs fp32 rel=2.976e-07；churn meanJ=0.749>0.7；cand_pool VERDICT ON==OFF、membership_diff=0、drift=29 有逐锚证据 |
| r2（P2-前置过闸） | `test_fp16_lowconf_realdataset.cpp`（G-1 preflight + G-2 apple K=139 双臂分桶表） | 位级同权重 params=240 / floats=3,016,422 / mismatch=0；GL/DX12 表 `p2_gate_buckets_apple_{gl,dx12}.md`；门用例 envelope 曾两臂红（k_dot_eps 超域） |
| G-2.5 离群归因（子代理） | 三段式：普查 → 37 层逐层链 → 全量三分量恒等分解 | diff≥0.5 GL 37 / DX12 134（4.8e-7/1.7e-6）；worst 0.729643 / 0.9245；SELF-DOMINANT=0；终端差 99%+ = 上游输入差×fp32 增益；ON 终端 100% 半格点、写端串道/双写签名全 0 ⇒ 结论 A=链放大可解释；全表 `p2_outlier_census_{gl,dx12}.md` |
| 接续1（校准） | 门用例包络 1.85（实测 worst 0.9245×2，唯一一次）+ 归因头注（逐字文案在位）+ r2 3×P2 修 | lowconf 4/4 绿、envelope_ok=yes（GL worst_max_abs 0.729643 / DX12 0.9245） |
| r3（e2e 三闸） | 新建 `tests/ai/neural_network/test_yolov8_fp16_e2e.cpp`：双臂 + 前置位级 + OFF-OFF 地板 + 三闸 + 探针层(b)；CMake 登记（add_test 仅档A） | D0=0.000e+00（DX12 同 seed 位级确定）；ε 初值 5e-3/1e-2 → 唯一一次 ×2 校准 ε₁=5.39e-01 / ε₂=1.569e-01（实测 max_rel=2.6934e-01@epoch6、cum=7.843e-02）；档A SynthDet 2/2 PASS（~33s）；档B apple smoke（64 图子采样/batch4/epochs2）2/2 PASS（max_rel=1.833e-02、cum=5.507e-03）；ⓒ/② 两档 N/A（零检出）；层(b) 带内候选 504、过滤翻转 0、\|Δiou\|max=2.114e-03 ≤ kBandEnv 5e-3 |
| c2f 容差重标 | `test_gpu_c2f.cpp:1962` `k_c2f_on_param_eps` 3.5e-2 → 3.6e-2（用户裁决放行微超，归因四点入注、禁二次放宽） | 全量 28/28 绿；GL/no_shortcut param 实测 0.0353613（三跑逐位稳定） |

### 2.3 P5 性能 A/B（已实测，待 T1 质量门 + T2 用户裁决）

产物：`build/tests/Release/neural_network/p5_perf_ab_dx12.md`；载体 `tests/ai/neural_network/test_fp16_perf_ab.cpp`（**1187 行实测**，未入库 ??）。

协议：apple（nc=2，train 原序前 200）、YOLOV8N_JSON、seed=42、sgd/cosine、val=0、vis/export 关、DX12；epochs=1、固定批数窗（批 1..5 暖机剔除、批 6..25 计时）、reps=2、同进程同 exe 逐 rep 交错 O1,N1,O2,N2（每 rep 间 DAGTrainer 析构 + `compute_context::shutdown→initialize` 释放池残留）。

batch 轨迹：attempt1 batch=20 → OFF rep1 后 `DXGI_ERROR_DEVICE_REMOVED`（EXIT=1）⇒ 按预案降 batch=8（16 有 r3 崩史，跳过有据）；smoke 与 final 均 PASS EXIT=0。

三项分列（reps=2 跨 rep 中位）：

| 项 | OFF → ON | 降幅 |
|---|---|---|
| ① 显存（epoch 钩子峰值） | 6814.0 MB（98–99%）→ 3430.1 MB（48%） | **−49.7%** |
| ② 批内 IO（bytes/步） | 624.568 → 316.625 MB（up 200.569→100.304 / down 423.999→216.320） | **−49.3%**（up −50.0%/down −49.0%） |
| ③ 步耗时（窗批 6..25 中位） | 9.850 → 9.750 s | **−1.0%**（≈持平） |

③ 分项（ms/步，18 键 Σ 覆盖≈100%）：bwd_cpu_compute 5210→5415(+3.9%)、close_drain 1568→1584、fwd_overhead 1133→736(−35%)、compute_batch 785→889(+13%)、bwd_gpu_core 651→464(−29%)、bwd_old_channel 835→1179(+41%)、prologue_upload 44→112(+153%)、terminal_dl 10.4→18.2；Σ_all 10687→10994(−2.9%)。

**预期管理（方案 §10 P5，写死，不得推翻）**：路线 A 收益在显存/IO/带宽（两项 ≈−50% 已实测坐实）；「A 达不到 1.6s」是正常结论不是失败；禁止用步耗时单项否定 A 路线；冲吞吐归路线 B（P6）；只报同 exe 内 ON−OFF，与 3.9→4.2 s/step 跨 exe 取证隔离。

## 3. 用户裁决记录（2026-10-14 ~ 10-17，不得推翻）

1. G-3 放行：离群归因结论 A ⇒ 门用例包络改 1.85（实测 worst 0.9245×2，仅此一次，禁二次放宽）+ 归因记录入测试头注。
2. r3 按计划开工（档A+档B+地板+探针层b+c2f GL 补跑+2×P2）。
3. c2f GL param 边际红 = 放行微超：容差 3.5e-2→3.6e-2 重标一次，归因四点入注，不计入三闸 ε 校准次数。
4. 三闸 ε 校准结果接受结案（ε₁=0.539/ε₂=0.1569，轨迹放大归因 autocast 正反馈放大）。
5. 进 P5 性能 A/B（「与你显存轮次隔离」口径：两臂同构建同负载互比公平，绝对值含并行干扰需声明）。
6. P5 后汇总并暂停（不做自动推进）。
7. **A（P0–P4 阶段 A）与 T4-1 已完成并确认**（2026-10-17；T4-1 落在工作区 `dag_trainer` 两文件未暂存修改中）。
8. 并行轮显存与负载优化主线**已收束**，修改面与本任务稍微重合（主要=T4-1 与 18 分段键仪器，均我方只消费不修改）。
9. 环境：本机 RTX 5060 Laptop（DX12）+ Radeon 610M + 双虚拟显示适配器；GL 间歇 65542（UU 远控虚拟显示，已知）——GL 测试遇 65542 重试 1–2 次再判，不归因改动。
10. **阶段 B（P6）须用户明确指令，不自行开工。**
11. 本会话（round2 分支）只产出接续提示词；信息收集完成后已暂停，未启动 T1。

## 4. 施工纪律（红线，沿用）

1. autocast=0 位级一致铁律；分支隔离，禁改缺省路径运算顺序；既有断言/金标（hex `0x41C80FC9`/box `0x3F551B71`/dfl `0x41300FC2`、FNV `0xf14b8c5450fc0b08`）不动。
2. **生产代码 `src/`、`include/` 零改动**（除非用户就「生产发现」明确下令修）；发现生产 bug 只回报。
3. **不 git add/commit**（除非用户明确下令；提交须与用户并行改动——尤其 T4-1 的 `dag_trainer` 两文件——严格拆分）。
4. loss 白名单 24 键不加精度键；RHI 公有接口不动；方案书/拆解计划/既有交接文档不改。
5. 每轮「实现者子代理 → 质量门子代理 →（必要时）修复轮」；每步只发一个工具块（用户自定义约束）。
6. 容差：紧容差起步、逐超限归因、禁止第二次放宽。
7. 用户并行路径零触碰：`dx12_context.h` / `multi_gpu.h` / `vcpkg.json` / `detect_head_operator.cpp` / `run_yolov8.cpp` / `train_yolov8.cpp` / `h_list.txt` / CV 相关 / `docs/开发手册` 重组 / **`dag_trainer.h/.cpp` 的 T4-1 未暂存修改** / 其显存 GPU 轮次产物（on_epoch_end 钩子、buffer_pool() 访问器、test_vram_pool_baseline、segment 新键等——只读消费）。
8. 临时文件（log/tmp_ckpt）不入库、不留仓库根目录。
9. 已知范围外失败按既有口径判读：`test_conv_bn_silu_fusion`/`test_yolov8_e2e` 退出 0xC0000005（线程池×日志析构，内容绿）、`test_gl_command_batch.batch_release_reacquire` 预存红、GL 65542 SKIP + `test_gpu_c2f.tensor_router_single_authority` 环境性红（重试）。
10. 本机事实：batch=20 DX12 必现 `DXGI_ERROR_DEVICE_REMOVED`（OFF 首轮 batch1 后 ~38s）；batch=16 有 r3 崩史；大 batch 实验直接从 8 起步；OFF 臂 batch8 峰值已 98–99% 贴边。
11. 会话频误报「错误：抱歉，这个请求我无法处理，请换个问题试试」与「无法继续」（工具状态所致）——若自身会话也遇到，保持单工具块步进、必要时暂停等用户重发，不归因任务内容。

## 5. 剩余任务清单（下一会话按此重建任务面板）

顺序即建议执行序；每项标注门/验收。

### T1 · P5 质量门复审（真机，只读+亲跑）← 当前起点

- 审 `tests/ai/neural_network/test_fp16_perf_ab.cpp`（**实测 1187 行**，先核对与交接描述 1258 行的漂移性质）与 `p5_perf_ab_dx12.md`：协议正确性（同 exe 同构建、逐 rep 交错、臂间 shutdown→initialize、暖机剔除/计时窗、batch 20→8 降档记录、reps=2 中位）、三项分列口径（显存=epoch 钩子峰值 DXGI 本进程口径；IO=`note_batch_io` 的 bytes_up/down 记账 ÷25 批；步耗时=窗内逐批行中位）、18 分段键 Σ 覆盖、预期管理文本、与 3.9→4.2 取证隔离声明。
- 亲跑：`test_fp16_perf_ab.exe` 无参（CTest 口径应跳过绿）+ run batch=8 reps=1 win=5:6（smoke；期望 EXIT=0，数字量级与 md 一致）；不重跑 26 分钟 final 亦可（以 md 原始数为准，注明未重跑）。
- OFF 轨零波及：`test_fp16_ops` 27/27、`test_cqglw_taa_cand_pool_probe` 3/3。
- 判 PASS/FAIL + P2 清单（只报不修）。

### T2 · P5 报告用户裁决（阻塞项，需问用户）

- 交付三行结论（显存 −49.7% / IO −49.3% / 步耗时 −1.0%）+ 预期管理声明 + 分项归因（GPU 带宽段被 fp16 加速、打包转换开销吃回）。
- 由用户裁决：路线 A 验收通过 / 需补 GL 臂 / 需重跑（如等负载空闲后取干净步耗时）。

### T3 · P5 GL 臂（可选，用户裁定后做）

- 若用户要：GL 后端同协议跑一遍（65542 风险，重试 1–2 次）；声明 NVX 显存口径与 DXGI 不同。

### T4 · 生产发现裁决（T4-1 已结清；余项需用户裁定；修则属生产改动，须单独授权）

- ~~TrainResult.timing 死字段~~ → **T4-1 已完成确认**（工作区未提交）。
- `note_batch_io` 只记事件数，字节在 bytes_up/down——性能报告一律读快照字节字段（P5 已按此做）。
- 层(b) 的 MONITOR 采集通道：MONITOR 为 `_log` 级，打开全局 log 会引爆 DX12 命令缓冲 `[DEBUG]` 逐 dispatch 洪流（实测 4.2M 行/30min 卡死）⇒ 若要真 MONITOR 通道需生产侧日志分级；测试侧现以 num_pos 记录序列等价替代（断言不依赖）。
- 显存贴边：OFF 臂 batch8 已 98–99%，batch20 必崩——是否属「缓冲池溢出→静默全零/device removed」类潜在生产隐患（r2 质量门曾建议另案登记）。

### T5 · r3 质量门 P2 顺手修（微小，测试侧）

- `tests/ai/neural_network/CMakeLists.txt:1693` 注释仍写「档B 2×apple 741 图 smoke 会超时」，未同步 64 图子采样口径——改一行注释即可（行为安全）。
- 可选：e2e 头注「探索轮」叙事向「首轮实测」口径对齐（用户裁决面，先问）。

### T6 · P6 阶段 B（等用户明确指令，不得自启）

- 内容见方案 §10 P6：GL 扩展探测（`glew_init.h:57`，EXT_float16 / NV_gpu_shader5 / AMD_gpu_shader_half_float 矩阵探针）；DX12 加 DXC 分支（`dx12_shader.h:600` compile_shader，SM6.2 cs_6_2 `-enable-16bit-types`）+ `Platform.cmake:192` 链 dxcompiler + DXC 缺席回 fxc；`RHI_FP16_LEGACY_FP32` 回退开关（`gl_command.h:28-32` env 先例）；GEMM/conv half 乘 + float 累加。
- 前置：DXC 可得性探针（本机 vcpkg 无 directx-dxc）、双卡扩展矩阵。

### T7 · 收尾文档工序（等用户明确下达「任务完成收尾」指令）

- 更新 CHANGELOG.md、README.md、CONTEXT.md；检查 `docs/开发手册` 是否有 fp16/混合精度对应分支（现无则该步跳过，除用户下令创建）。
- 提交须与用户并行改动拆分（只 add 我方路径；**绝不含 `dag_trainer` T4-1 两文件**）。

### T8 · 入库遗留

- `tests/ai/neural_network/test_fp16_perf_ab.cpp` 仍未入库（??）；其 CMake 登记块已在库中 ⇒ 仓库当前对外不可构建该目标（本地可）。若用户下令提交，只 add 该文件（及必要时 CMake 差分）。

## 6. 关键坐标速查（2026-10-17 实况，行号可能漂移，以实读为准）

| 用途 | 坐标 |
|---|---|
| TrainConfig 三精度字段 | `include/AI/neural_network/training/dag_trainer.h:62-65` |
| TrainResult.losses / pr_curve / timing | `dag_trainer.h:165` / `:182-187` / `:194-199`（**timing 四字段已由 T4-1 补写，工作区未暂存**） |
| pr_curve 填充 | `cfg.vis_cfg.pr_curve.enabled`（`dag_trainer.h:120` 缺省 false）→ `dag_trainer.cpp:1976-1977`；metrics_collector 无条件建于 `:1468` |
| T4-1 改动点 | `dag_trainer.cpp` 轮末 `epoch_times.push_back`（约 `:2121` 后）+ run 末 `avg_batch_seconds`（约 `:2313` 后）——**未暂存，只读** |
| 三闸载体 | `tests/ai/neural_network/test_yolov8_fp16_e2e.cpp`：ε 常量 `:195-196`、前置位级 `:434`、run_arm `:483`、judge_gates `:595`、层b `:785`、SmokeAppleDataset `:957`、档A `:1004`、档B `:1056`、main `:1122`、CMake 登记 `CMakeLists.txt:1687-1714` |
| c2f ON 臂与容差 | `test_gpu_c2f.cpp`：用例 `:1914-2325`、`k_c2f_on_fwd_eps=1.0e-2` / `k_c2f_on_bwd_eps=2.5e-2` / `k_c2f_on_param_eps=3.6e-2`（`:1962`）、断言 `:2191` |
| P2-前置门 | `test_fp16_lowconf_realdataset.cpp`：forward_rhi `:333`、compare_weights `:495`、run_p2_gate `:578`、包络断言（绝对 1.85）、outlier_attrib 探针块、md 写出器（P2-1/P2-2 文案已入） |
| P5 载体 | `tests/ai/neural_network/test_fp16_perf_ab.cpp`（**1187 行**；协议常量块/`run_one`/`aggregate`/`write_report`/主用例/`main` 行号以实读为准——T1 须先建立行号映射）；md `build/tests/Release/neural_network/p5_perf_ab_dx12.md`；CMake `CMakeLists.txt:1737-1763` |
| 数据集 | `examples/yolov8_demo/res/datasets/`（apple-forked-on-8-25-2026coco 741 图 COCO / zhizhiworkroom 10 图 ndjson）与镜像 `build/bin/Release/yolov8_demo/res/datasets/` |
| OFF 基线 | 五基线 27/9/34/6/8；cand_pool 3；lowconf 4/4；c2f 28/28；hex total `0x41C80FC9` box `0x3F551B71` dfl `0x41300FC2`；FNV `0xf14b8c5450fc0b08`（n=215331） |
| 分段计时 | 用户 T2-D（`534ad53b`）起 18 分段键，Σ_all ≈ 全轮均值（旧 7 键仅覆盖 ~24%）；读全键 map |

## 7. 启动检查单

1. `git status` + `git log -1`；核对 §2.0 表：`dag_trainer` 两文件应为 T4-1 未暂存、`h_list.txt` 与 `test_fp16_perf_ab.cpp` 应为 ??；若出现**新的**未预期改动，先向用户确认来源（ADR 2026-10-07：非本任务 diff 不得擅自回滚）。
2. 读方案书 §9.2/§10 P5–P6 + 本文 §2–§7。
3. 核对 P5 md 与 exe 在盘（§2.0）；缺则告知用户（不重造 26 分钟数据也可，md 是唯一权威原始数）。
4. **默认起点 = T1**（P5 质量门）；若用户在开局已下达别的指令（如直接进 P6 / 直接提交 T8），以用户指令为准。
5. 只有在用户下达「任务完成收尾」后才动 T7 文档工序。

## 8. 回报格式（沿用）

- 每轮：改动文件清单（file:line + 一句话）/ 测试门逐项（OFF 轨数字原样、ON 轨新增用例与关键值）/ 真机或纯 CPU / 遗留风险。
- 方案与代码冲突：「方案 §x.y 说 Y，实况为 Z（file:line）」，按实况施工，不回改方案。
- 想放宽容差、跳过 OFF 门禁、给 loss 白名单加键、动 RHI 公有接口、改生产代码、commit、碰用户并行路径（含 T4-1 两文件）= **停下来先问用户**。
- 阶段间交接：照本文格式重写接续提示词。

—— 交接完毕。回滚锚点：方案书 + P4 拆解计划 + 本文（取代 2026-10-17-fp16-p5-handoff-prompt.md；r3 交接管 P4-r3 之前）。HEAD 锚点以启动时 `git log -1` 为准（round2 写作时 `da5b1d6e`）。

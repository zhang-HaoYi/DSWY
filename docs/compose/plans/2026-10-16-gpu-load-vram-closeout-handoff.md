# 接续提示词 · GPU 负载与显存优化闭环 → 下一件：ONNX 保存格式 A+D

日期：2026-10-16。适用：后续构建会话（新会话直接粘贴本文件内容作开工提示词，或按节引用）。

## 一、上一任务群状态（已全部闭环，勿重开）

- **T1–T6 已完成并提交**（8 笔：`e5aae40a` checkpoint → `0e43793b` T1 → `534ad53b` T2-D → `34fd1bc0` T2-A → `c4c7bead`+`3aaf7de7` T3 → `a51f946a`+`ec76551b`+`ebece03a` T4 → `8428ca52` T5 → `baa585fe` T6）。**档案（首要参考）**：`docs/compose/plans/2026-10-15-gpu-load-vram-baseline.md`。
- **T7–T12 经用户裁定归档挂账**（后续为长跑与稳定优化向，加速收益有限）：DX12 池上限 LRU、权重原地复用、步末释放激活、memory_limit 接配置、host_data 释放/autocast、完整对比验收。方案细节全在档案「显存占用审查」与 T6 节，**重开需用户明示**。
- **T13 真流水（双 DAG 状态）/ T16 detect 反向 GPU 化（多输入 GPU 反向路由）**：blocked 待立项；T16 用户明示「全部预设任务完成后评估」。
- **配置层建议（不改码，可直接采纳）**：检查点只导 onnx 或降频（JSON 97.62MiB/文件是导出病灶，onnx 仅 12MB）；`val_interval≥5`、val_samples 收紧；batch 甜点 GL=bs2（−14.7%/样本）、DX12 可试 bs4（−29.1%，BN 跨样本语义变化需另验收敛）。
- **现场工况备注（2026-10-16 用户 Task Manager 实测，详见档案「现场观测记录」）**：small·bs20·DX12 训练态 GPU 利用率持续忙碌无深谷，本轮优化在其上体现不多；**n 模型仍有低利用率深谷且本轮提速在 n 上体现明显** ⇒ 后续若继续压谷，优先对象是 n（剩余靶子=T13/T16 挂账项与 close_drain/prologue 残余），small 不必投入。

## 二、下一件构建任务：ONNX 保存格式审查落地（方案 A + D）

**审查报告（必读）**：`docs/compose/plans/2026-10-16-onnx-save-format-audit.md`。命题定性：「顺序展开无 DAG 信息」双真——图线性链（`input[0]` 恒前序输出、concat/detect 父边丢失、真 DAG 边=0、零 attribute，字节级实证）+ NetworkConfig 不可从 ONNX 推导（三种检查点格式均只存权重）。

**任务定义**：
1. **A（主）**：`CheckpointIO::save_onnx` 增写 `metadata_props` 键 `mylib_config` = resolved NetworkConfig 序列化（仓内先例：`yolov8_onnx_io.cpp:43-44` 写键、`:122-137` 就地重建；config 实测 ~9.5KB ≈ 文件 1%）。签名需要 DAGTrainer/调用方传入 resolved config——沿「配置驱动网络」规则，NetworkConfig 仍单一事实源。
2. **D（附带）**：修 save_onnx 图保真——concat/detect_head 等多输入节点写真实父边（张量名连线），使 graph 语义与结构一致（load 侧按下标回填不受影响）。
3. **加载回退**：load/推理侧缺外部 `_config.json` 时从 `mylib_config` 键经 `ConfigParser::parse_network` 重建 DAG；缺键回退现状（外部 json）——旧 onnx 零破坏。
4. **验收**：`test_onnx` 增两断言（metadata 含 mylib_config 且重建等价；多输入节点父边数正确）+ run_yolov8 无 config.json 单 onnx 加载冒烟；既有锚 test_onnx 4/4、test_checkpoint 9/9 不回退。
5. **明确不做**：B（graph 全承载标准 attribute，复合算子无 1:1 映射且结构双源漂移）与 C（自定义容器，损标准工具直读）——理由见报告 §3。

**工作方式沿用**：实现者子代理 → 质量门子代理 →（必要时修复轮）→ 提交；每轮跑 test_onnx/test_checkpoint + loss 锚 sanity。

## 三、验证锚与工具（后续任务通用）

- **loss 位级锚**：GL `28.884293→5.233958`、DX12 `→5.366019`（30 轮 avg_loss 逐位比对，标准手段）；`fence_wait_batch_tail=368`、`weight_reupload=3600`、`[vram-baseline]` 31 行、`[vram-attr]` remainder≈0.1%。
- **基线工具**：`test_vram_pool_baseline`（水位/池/分段/fence，`on_epoch_end` 钩子）、`test_epoch_event_cost`（周期事件+batch 摊薄）、`test_gpu_cpu_benchmark{,_dx12}`（工况 A，注意其 GL 臂先跑 CPU 会 92% 显存溢出——绝对值只作参考，跨工况比 GL/DX12 比值）、`tests/rhi/test_rhi_deferred_submit`。
- **日志证据**：`build/_t6r0_rerun.txt`（T6 权威）、`_t4r2_*`/`_t5r1_*` 等（build/ 不入库，丢了可按档案重采）。
- **环境规则（项目记忆已收录）**：①GPU 偏好**禁止永久写注册表**——如需指定 GPU 用「运行前 reg add → 跑 → finally reg delete」临时包裹；②一切 GPU 墙钟对比先核对日志「渲染器」行（本机 GL ICD 随活动显示适配器漂移，可能落到 AMD iGPU；必要时 Windows 图形设置临时指定）；③同 build 目录并行 MSBuild 会以 MSB3374/.tlog 锁冲突——**等对方构建完成再跑，不硬抢**；④并行 GPU 测试占显存 >85% 时 RHI 测试假红（输出全 0），先 `Get-Process test_*` 查。

## 四、挂账清单（重开需用户明示）

| ID | 内容 | 备注 |
|---|---|---|
| T7 | DX12 缓冲池驻留上限 + LRU 卸载 + 2 的幂分桶 | 方案在档案；bs=1 工况未复现单调爬升，验收工况需形状多样 |
| T8 | ensure_params_on_gpu 原地复用消双份峰值 | Conv/Dense/BN；与已弃的双缓冲方案互斥 |
| T9 | 步末释放激活（grad_epilogue 后） | 与 T13 流水线时机耦合 |
| T10 | memory_limit 接配置 + tile 兜底 16M→4M + 暂存池 256→64MB | — |
| T11 | host_data 镜像释放 + autocast 评估 | autocast 另有 fp16 方案书线（2026-10-11/14 docs/compose/plans/） |
| T12 | 固定工况完整对比验收跑 | 分散锚点已在各轮；对比时固定同工况+核渲染器 |
| T13 | 真流水专项（双 DAG 状态/激活快照回放） | 单缓冲 router + 算子单缓存所致；BN 半批统计口径需先裁决 |
| T16 | detect head 反向 GPU 化（多输入 GPU 反向路由） | 上界 ~35%（R2 后缩水）；用户定：全部预设任务完成后评估 |

## 五、已知并行轨道（用户在建，勿动勿回滚）

- `examples/yolov8_demo/run_yolov8.cpp` / `train_yolov8.cpp`、`tests/ai/neural_network/test_yolov8_fp16_e2e.cpp`、`test_gpu_c2f.cpp`、`h_list.txt`、`examples/脚本管理器/`、`src/AI/tool/.../main.ps1`。
- **欠账报备**：HEAD 已含 `test_fp16_perf_ab` 的 CMake 注册但其 cpp 未入库 ⇒ fresh clone configure 会失败（待用户提交 cpp）。
- fp16 线方案书：`docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md` + 接续提示词（已有，勿与本文件混淆）。

# 接续提示词 · T7 已提交 → 下一件：ONNX A+D 提交隔离 / n 实训验收 / 挂账清单

日期：2026-10-17。适用：后续构建会话（新会话直接粘贴本文件内容作开工提示词，或按节引用）。

## 一、本会话已完成（勿重开）

### T7 · DX12 缓冲池 LRU（已提交 `7c412a90`）

- **背景**：用户授权高优先级立修——n 系列模型训练显存贴边崩溃。
- **机制**：2 幂分桶（min 1KB）+ 每桶 LRU 驻留预算（默认 64MB，`set_bucket_vram_budget` 可调）+ 空闲对象 ≤2048 + OOM **跨桶**全局 LRU 救援（`delete_free_at` 唯一物理 delete 收敛点）+ 拷贝夹取 P0（`min(m_size, 暂存宽)` 防 DEVICE_REMOVED）+ 池纪元 `generation()` 入描述符缓存完整键（6 处 `set_pool_linkage` 第 4 回调）。
- **质量门**：首轮 FAIL（P0 OOM 同桶 no-op、P1 跨调度器悬垂）→修复轮→复审 PASS。
- **验证锚**：`test_dx12_buffer_pool` 7/7、`test_gpu_c2f` 28/28、`test_gl_command_batch --dx12` 7/8（唯一失败=`batch_release_reacquire` 预存）、DX12 30 轮 loss **5.3660 = T6 锚 5.366019** 逐位。
- **维护红线**：
  1. 新增 `set_pool_linkage` 调用方**必须传第 4 回调** `pool->generation()`，漏接=该端恒 0（失去跨池防线但不崩溃）。
  2. 池内任何新增物理销毁 free 缓冲路径**必须走 `delete_free_at`**，否则漏 `++m_generation_` 纪元防线失效。
  3. 任何给池加尺寸放大/挪用语义的改动必须复查 `copy_from_upload`/`copy_to_readback` 夹取。

### ONNX 保存格式 A+D（已实现、质量门 PASS、**未提交**）

- 方案档案：`docs/compose/plans/2026-10-16-onnx-save-format-audit.md`。
- 内容：`ConfigParser::to_json` 下沉；`save_onnx` 经 `OnnxSaveContext` 写 `metadata_props["mylib_config"]` + connections 真父边；load 按 `op_{i}_param_{p}` 约定名回填；`run_yolov8` 缺 `_config.json` 时从 onnx `mylib_config` 回退重建；`json_to_config` 补 `operator_fusion` 解析。
- 验证：`test_checkpoint` 12/12、`test_onnx` 4/4、`test_dag_trainer` 10/10、`test_yolov8_config` 8/8。
- **未提交原因**：工作区同时存在用户并行改动（算子 GPU 反向、concat shader、layout_adaptor、dag_trainer autocast 等），部分文件（`config.h`/`config_parser.cpp`/`dag_trainer.*`）可能双线交织——**提交前必须逐文件 diff 边界核对，禁止整目录 git add**。

## 二、下一件优先候选（按用户指令排序）

### A. ONNX A+D 隔离提交（若用户明示）

疑似本任务核心文件（需逐文件 diff 确认是否混入用户并行改动）：

```
include/AI/neural_network/core/config.h
src/AI/neural_network/config/config_parser.cpp
include/AI/neural_network/versioning/checkpoint_io.h
src/AI/neural_network/versioning/checkpoint_io.cpp
include/AI/neural_network/training/model_exporter.h
include/AI/neural_network/training/dag_trainer.h
src/AI/neural_network/training/dag_trainer.cpp
examples/yolov8_demo/train_yolov8.cpp
examples/yolov8_demo/run_yolov8.cpp
tests/ai/neural_network/test_checkpoint.cpp
tests/ai/neural_network/test_dag_trainer.cpp
```

⚠️ 其中 `config.h`/`config_parser.cpp`/`dag_trainer.*` 同时可能含用户 validate/autocast 改动——**若无法干净切分，先问用户是否合并提交或拆 hunk**。

### B. n 系列实训验收 T7（推荐用户亲自跑）

1. 用 `7c412a90` 后代码重建 `run_yolov8` / 训练 exe（**旧 run_yolov8 20:17 构建不含 T7**）。
2. 跑此前会贴边崩溃的 n 系列配置（高形状多样性/多分辨率优先）。
3. 观察日志：`[DX12_Buffer_Pool]` stats 的 `evicted=`、OOM 救援 `_war` 是否出现、是否不再 DEVICE_REMOVED/贴边 OOM。
4. 空闲机可选：`test_gpu_cpu_benchmark_dx12` 确认 loss 锚仍 5.366019。

### C. 挂账（重开需用户明示）

| ID | 内容 | 备注 |
|----|------|------|
| T8 | ensure_params_on_gpu 原地复用消双份峰值 | Conv/Dense/BN；与已弃双缓冲互斥 |
| T9 | 步末释放激活（grad_epilogue 后） | 与 T13 流水线时机耦合 |
| T10 | memory_limit 接配置 + tile 兜底 16M→4M + 暂存池 256→64MB | — |
| T11 | host_data 镜像释放 + autocast 评估 | fp16 方案书另线 |
| T12 | 固定工况完整对比验收跑 | 固定同工况+核渲染器 |
| T13 | 真流水专项（双 DAG 状态/激活快照回放） | blocked 待立项；BN 半批统计口径先裁决 |
| T16 | detect head 反向 GPU 化 | 上界 ~35%；用户定：全部预设任务完成后评估 |
| — | detect_head 反向 GPU 化主路 | 用户已派生会话（冲 1.6s） |
| — | 游戏引擎 r2/r3/r4 | 方案已批准未实施；r1 世界坐标层已在 HEAD |
| — | T7 小 P2 | `emergency_evict_bucket` 命名陈旧（语义已跨桶）；`k_max_total_free` 无专项用例 |

## 三、用户并行轨道（本会话结束时仍在工作区，勿动勿回滚）

- 算子 GPU 反向增强：`activation/channel_slice/concat/dense/elementwise_add/layout_adaptor` + `concat_shader.h` + 各手册 md
- `dag_trainer.*` autocast/telemetry、`gpu_operator.h`、`gpu_path_telemetry.h`
- `examples/yolov8_demo/{run,train}_yolov8.cpp`（与 ONNX A+D 回退可能交织）
- 未跟踪：`docs/开发手册/engine/`、`h_list.txt`

## 四、验证锚与环境规则（通用）

- loss 位级锚：GL 28.884293→5.233958、DX12 →5.366019（30 轮）。
- 环境：①GPU 偏好禁永久写注册表；②GPU 墙钟对比先核对日志「渲染器」行；③同 build 目录并行 MSBuild 会 MSB3374——等待勿硬抢；④并行训练占显存时 DX12 测试可能 DEVICE_REMOVED 假红——先 `Get-Process` 查训练进程；⑤二进制串验证：exe 内搜 `"OOM 救援"`/`"evicted="` 可判定是否嵌入 T7。
- 预存失败勿误判：`batch_release_reacquire`、`test_rhi_dx12` HLSL X3000、`0xC0000005` 退出 AV。

## 五、工作方式

沿用：实现者子代理 → 质量门子代理 →（必要时修复轮）→ 用户明示后才 commit / 更新 CHANGELOG·README·CONTEXT。用户自定义约束：工具调用一次一条；子代理实现+质量门成对；关键文件与用户并行改动严格隔离。

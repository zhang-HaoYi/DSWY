# AI 模块开发记录

> **整合日期**: 2026-06-21
> **来源文件**: `ai_cli_blocking_阻断性问题.md`, `ai_cli_refactor_plan.md`, `ai_client_refactor_plan_v2.md`, `ai_network_refactor_plan.md`, `ai_network_api_simplification_plan.md`, `ai_cli_p0_p1_progress.md`, `ai_cli_p2_p3_progress.md`, `gguf_integration_plan.md`, `训练流程优化报告.md`, `训练收敛问题修复报告.md`

---

## 一、AI CLI 命令行工具（已完成 🟢）

**来源**: `ai_cli_refactor_plan.md`, `ai_cli_p0_p1_progress.md`, `ai_cli_p2_p3_progress.md`

### 核心定位
ai_cli 是 AI network 模块的官方示例程序，作为 CLI 入口展示模块全部核心功能。

### 设计原则
- **库优先**: 通用功能扩展到库层，ai_cli 仅作为入口
- **日志委托**: 所有输出使用 `message` 模块的 `print()` 函数
- **GPU 自动选择**: 默认使用 `gpu::select_best_backend()`

### 子命令架构
```
ai_cli <command> [options]
Commands: bench, train, infer, model, image, camera, test, chat
```

### 实施进度
- **P0/P1/P2** 全部完成 ✅
- **P3** 大部分完成（UI 模式、测试扩展、交互式菜单等）

---

## 二、AI CLI 阻断性问题（大部分已修复 🟢）

**来源**: `ai_cli_blocking_阻断性问题.md`

### 已修复阻断点

| # | 问题 | 优先级 | 状态 |
|---|------|--------|------|
| 1 | YOLOv8 训练反向传播 | P3 | ✅ 已修复 |
| 2 | GGUF 支持 | P2 | ⚠️ 部分完成 |
| 3 | Vulkan 后端 | P3 | 🔜 待开发 |
| 4 | YOLOv8 推理接口 | P1 | ✅ 已修复 |
| 5 | YOLOv8 GPU 后端 | P2 | ✅ 已修复 |
| 6 | 模型保存路径规范化 | P2 | ✅ 已修复 |
| 7 | GPU 后端选择策略 | P1 | ✅ 已修复 |
| 8 | 数据集加载器扩展 | P1 | ✅ 已修复 |
| 9 | LLM 客户端配置 | P1 | ✅ 已修复 |
| 10 | 测试框架集成 | P2 | ✅ 已修复 |
| 11 | CLI 参数验证 | P2 | ✅ 已修复 |
| 12 | 错误处理统一 | P1 | ✅ 已修复 |
| 13 | 性能基准测试 | P3 | ⏭️ 待完善 |
| 14 | 文档生成 | P3 | ⏭️ 待完善 |

### YOLOv8 训练修复详情
**修复方案**:
1. C2f backward: 完整梯度流 — cv2 backward → 梯度分割 → Bottleneck 逐级 backward → 梯度合并
2. SPPF backward: 4路梯度分割 → 2次 MaxPool backward → cv1 backward
3. Detect backward: 梯度反分割 — 将 concat 梯度按特征图大小切分
4. 损失函数: 新增 CIoU、DFL、BCE 三类损失函数
5. 训练管线: 完整前向→损失→反向→权重更新
6. 轻量验证: 新增 `test_yolov8_backward_check`，从 `test_yolov8` 拆分，独立验证单次前向-反向-更新后权重变化
7. 激活函数: C2F/SPPF 默认使用 Leaky ReLU，缓解 ReLU 死神经元导致的梯度断流
8. 参数序列化: `yolov8_network` 支持 CONV/C2F/SPPF 全层参数聚合，C2F/SPPF 新增 `collect_parameters`/`load_parameters`
9. DFL 梯度诊断: 修复 `[Grad Debug]` 中 `dfl_grad_sum`/`dfl_grad_max` 未更新 bug，改为在 DFL CE 梯度写入前直接累积
10. 梯度裁剪配置化: `full_training_config` 新增 `grad_clip_norm`，`train_loop` 通过 `set_max_grad_norm()` 传递到 `yolov8_network`
11. Warmup + 余弦退火: `get_current_lr` 分母从硬编码 100 改为 `total_epochs - warmup_epochs`；test_yolov8 对齐官方参数（lr=0.01, warmup=50, epochs=200）
12. 推理后处理配置化: `detect_config` / `full_training_config` 新增 `conf_threshold`/`iou_threshold`/`max_detections`；`detect_head` NMS 后自动 Top-K 截断
13. 训练 Loss 三分类拆分: `train_result` / `training_history` 新增 `box_loss`/`cls_loss`/`dfl_loss`；`compute_yolov8_loss_with_raw` 通过输出参数返回分量；epoch/batch 日志打印分量，CSV 写入分量

---

## 三、AI Network 架构重构（已完成 🟢）

**来源**: `ai_network_refactor_plan.md`, `ai_network_api_simplification_plan.md`

### 重构范围
AI模块 network 子模块 + client 子模块

### 重构阶段

| 阶段 | 内容 | 状态 |
|------|------|------|
| 阶段1 | 清理与去重 | ✅ 完成 |
| 阶段2 | 统一错误处理机制 | ✅ 完成 |
| 阶段3 | PyTorch风格API层重构 | ✅ 完成 |
| 阶段4 | 模块化重构 | ✅ 完成 |
| 阶段5 | 测试程序重构 | ✅ 完成 |
| 阶段6 | Client模块优化 | ✅ 完成 |
| 阶段7 | 文档与验证 | ✅ 完成 |

### API 简化成果

**统一网络接口**:
- 删除 `network_base.h`、`network_factory.h` 中间层
- 单一 `network` 类 + Pimpl 模式
- 链式 Builder API: `network::mlp({784,256,10}).optimizer("adam").build()`
- API 复杂度降低 67%

**LLM 客户端简化**:
- `client::from_config("backend")` 自动加载配置
- 链式配置: `.model("llama3").temperature(0.7)`

### 模块职责
| 模块 | 职责 |
|------|------|
| `AI::network` | 原生网络训练/推理 |
| `AI::network::compatible` | 兼容网络支持（YOLOv8 等） |
| `ai-cli training API` | Web端训练接口（异步任务管理） |
| `AI::client` | LLM 客户端 |
| `CV::yolo` | ONNX Runtime YOLO 推理回退 |
| `CV::gpu` | 图像 GPU 处理 |

---

## 四、AI CLI Training API 设计（方案编写阶段 📝）

**来源**: `docs/ai-cli训练API接口设计方案.md`

### 设计目标

为ai-cli示例程序添加Web端训练接口，通过HTTP API实现异步训练任务管理。

### 核心设计

**统一训练接口**：
- 通过`AI::network::api`层的兼容层（unified_trainer）统一原生网络和YOLOv8训练入口
- 支持异步训练任务执行和实时状态监控
- RESTful风格API设计，与现有接口保持一致

**新增API接口**：
| 方法 | 路径 | 功能 | 优先级 |
|------|------|------|--------|
| POST | `/api/train/start` | 启动训练任务 | P0 |
| GET | `/api/train/status` | 查询训练状态 | P0 |
| POST | `/api/train/stop` | 停止训练任务 | P1 |
| GET | `/api/train/result` | 获取训练结果 | P0 |
| GET | `/api/train/history` | 查询训练历史 | P1 |

### 架构一致性

✅ **遵循现有架构**：
- 使用AI::network::api层的统一接口（trainer.h、network.h）
- 支持原生网络（MLP/CNN）和YOLOv8等兼容层模型
- 使用mylib::result<T, E>统一错误处理
- 遵循日志分级规范（MES::_inf/_log/_war/_err）
- 遵循RESTful规范，响应格式与现有API一致

✅ **数据流程集成**：
```
HTTP请求 → 训练任务管理器 → unified_trainer → AI::network::trainer → 模型训练
         ↓                                                     ↓
      异步执行                                              实时指标更新
         ↓                                                     ↓
      状态查询 ← 任务进度/指标 ← AI::network::training_history
```

### 支持的模型类型

- **原生网络**：MLP（多层感知机）、CNN（卷积神经网络）
- **YOLOv8系列**：yolov8n/s/m/l/x（目标检测）
- **数据集支持**：内存数据、NDJSON、COCO、YOLO格式

### 实施计划

- **Phase 5**：实现框架和HTTP接口（预计6-8天）
- **Phase 6**：接入真实AI模块并优化（预计3天）

### 技术风险

- GPU训练兼容性问题 → 提供CPU fallback
- 大规模数据集内存溢出 → 实现流式加载
- 训练过程死锁 → 添加超时机制

---

## 五、AI Client 客户端框架重构 v2（已完成 🟢）

**来源**: `ai_client_refactor_plan_v2.md`

### 重构目标

### 重构目标
1. API 简化 — 消除 downcast，能力声明 + `extended_call` 统一扩展
2. 全 HTTPS — 移除 HTTP，统一 `httplib::SSLClient`
3. 全模型覆盖 — 嵌入/TTS/思考链/视觉/音频输入/工具调用/模型管理
4. 多后端并发 — 客户端池：按名路由 + 全部查询 + 竞速
5. LM Studio 后端 — OpenAI 兼容 + 模型管理
6. 缓存优化 — LRU + TTL + 磁盘持久化 + 跨后端共享
7. 混合模式 — `.h` 声明 + `.cpp` 实现

### 新增核心组件
| 组件 | 文件 | 功能 |
|------|------|------|
| `llm_http_client` | `llm_http_client.h` | 统一 HTTPS 客户端 |
| `llm_sse_parser` | `llm_sse_parser.h` | 统一 SSE 解析器 |
| `llm_cache` | `llm_cache.h` | LRU + TTL + 磁盘持久化缓存 |
| `client_pool` | `client_pool.h` | 多后端并发池 |
| `lmstudio_backend` | `lmstudio_backend.h` | LM Studio 后端 |

### 类型增强 (types.h)
- `reasoning_content` — 思考链内容
- `AUDIO_INPUT` — 音频输入支持
- `reasoning_budget` — 思考链预算控制
- `error/done` — 流式响应终止标记

### 能力声明系统
基类 `llm_client` 新增：
- `capabilities()` / `has()` — 能力声明与查询
- `extended_call()` — 统一扩展接口，消除 downcast

### 实施进度
- 所有5个后端使用 `llm_http_client` 统一 HTTPS ✅
- 移除所有 `httplib::Client`（非 SSL）使用 ✅
- `llm_config` 增加 `extra` 扩展字段 ✅
- `chat_mode.h` 适配 `unique_ptr` → `shared_ptr` ✅
- 零错误零警告编译通过 ✅

---

## 五、GGUF 模型格式兼容（部分完成 ⚠️）

**来源**: `gguf_integration_plan.md`

### 已完成部分 ✅

| 组件 | 文件 | 状态 |
|------|------|------|
| 量化组件 | `core/quantization.h` | ✅ 完成 |
| 张量基础结构 | `core/tensor.h` | ✅ 完成 |
| 模型元数据 | `core/model_metadata.h` | ✅ 完成 |
| 二进制解析工具 | `core/binary_parser.h` | ✅ 完成 |
| GGUF 解析器 | `gguf_parser.h` | ✅ 完成 |
| 量化类型支持 | F32, F16, Q4_0, Q4_1, Q8_0 | ✅ 完成 |
| GPU 后端 | `gguf_gpu_backend.h` | ✅ 完成 |
| 推理接口 | `gguf_inference.h` | ✅ 完成 |

### 待实现部分 ❌

| 组件 | 优先级 | 说明 |
|------|--------|------|
| GPU 反量化着色器 | P1 | Q4_0, Q4_1, Q8_0 着色器 |
| Tokenizer | P1 | 分词器实现 |
| Transformer 推理运行时 | P2 | 完整推理管线 |

---

## 六、训练流程优化（已完成 🟢）

**来源**: `训练流程优化报告.md`

### 优化内容

| 优化项 | 状态 | 说明 |
|--------|------|------|
| 训练可视化模块 | ✅ | `training_visualizer.h` — 训练摘要生成 |
| 进度条集成 | ✅ | 集成 `MES::ProgressBar` 实时展示 |
| OpenCV 图表生成 | ✅ | 训练结束自动生成训练描述图 |
| 训练器类优化 | ✅ | 集成可视化器 + 进度条 |

### 新增 API
```cpp
// 生成训练可视化图表
bool generate_visualization(const std::string& model_name = "Model",
                           const std::string& output_path = "");
```

---

## 七、训练收敛问题修复（已完成 🟢）

**来源**: `训练收敛问题修复报告.md`

### 问题描述
原生网络训练使用 tanh 激活函数，输出层适合回归但二分类准确率低。

### 根因
`train_mode.h` 和 `train_cmd.h` 中固定使用 tanh 激活函数，tanh 输出范围 [-1, 1] 不适合二分类任务。

### 修复方案
`train_cmd.h` 已支持 `--activation` 参数：
- tanh (默认，适合回归任务)
- sigmoid (适合二分类任务)
- relu (适合深层网络)

### 验证结果
- XOR 数据集 + sigmoid → 最终损失 0.275，3/4 正确
- Sin 数据集 + tanh → 正弦拟合良好
- Spiral 数据集 + relu → 分类正确

---

## 八、GPU 反向传播完整实现（已完成 🟢）

**日期**: 2026-06-30

### 实施范围

补齐所有缺失层的 GPU 反向传播着色器和 dispatch 调用，修复编译问题，新增 CPU vs GPU 前向/反向全覆盖基准测试。

### 已完成内容

| 类别 | 内容 | 文件 |
|------|------|------|
| 编译修复 | tcp_server.cpp BOM 修复、gpu_dispatch.h 命名空间修复 | `src/network/tcp_server.cpp`, `gpu_dispatch.h` |
| backward 着色器 | conv2d_backward (3模式)、maxpool_backward、avgpool_backward、batchnorm_backward、layernorm_backward、concat_backward、dfl_decode_backward | `compute_shaders.h`, `concat_shaders.h`, `dfl_decode_shaders.h` |
| activation 扩展 | SiLU/Swish/Mish/ELU/Softplus backward 导数 | `compute_shaders.h` |
| dispatch 调用 | conv2d/maxpool/avgpool/batchnorm/activation backward dispatch | `gpu_dispatch.h` |
| manager 操作 | run_conv2d_backward/run_maxpool_backward/run_activation_backward (含 CPU 回退) | `compatible_gpu_backend.h` |
| 基准测试 | `bench --mode gpu-backward` CPU vs GPU 对比 | `bench_mode.h` |
| 正确性测试 | test_gpu_backward (3项测试) | `test_gpu_backward.cpp` |
| 链接修复 | ai_cli/test_gpu_backward 链接 mylib_rhi_opengl | `CMakeLists.txt` |
| GPU 宏修复 | AI_GPU_ENABLED 编译标志定义 | `ai_network_gpu/CMakeLists.txt` |

### 着色器清单

| 着色器 | GLSL | 功能 |
|--------|------|------|
| conv2d_backward | ✅ | 卷积反向传播 (grad_input/grad_weights/grad_bias) |
| maxpool_backward | ✅ | 最大池化反向传播 (索引回传) |
| avgpool_backward | ✅ | 平均池化反向传播 (等分梯度) |
| batchnorm_backward | ✅ | 批归一化反向传播 (γ/β梯度) |
| layernorm_backward | ✅ | 层归一化反向传播 |
| concat_backward | ✅ | 张量拼接反向传播 (通道维度切分) |
| dfl_decode_backward | ✅ | DFL解码反向传播 (softmax梯度) |
| activation_backward | ✅ | 扩展支持 SiLU/Swish/Mish/ELU/Softplus |

### 已知问题（2026-07-07 修复）

- ~~RHI 层描述符集未创建，导致 GPU dispatch 失败回退到 CPU~~ ✅ 已修复（2026-06-30）
- ~~dispatch 维度错误：MaxPool2d/AvgPool2d backward 使用 1D dispatch，实际只有 channel 0 被处理~~ ✅ 已修复（2026-07-07）
- ~~OpenGL push constants 损坏：set_compute_root_constants 用 float* 强转 uint32_t* 数据 + glProgramUniform1f~~ ✅ 已修复（2026-07-07）
- ~~NVIDIA 驱动 atomicAdd(float) SSBO 编译挂死~~ ✅ 已修复（2026-07-07，替换为 +=）
- ~~activation_backward 着色器 uniform 重命名后残留 act_type 未同步~~ ✅ 已修复（2026-07-07）

### 2026-07-07 稳定化修复

**根因分析**：
1. **dispatch 维度**：MaxPool2d/AvgPool2d backward 使用 `from_global(total_elements, local_x)` 1D dispatch，但着色器期望 x/y/z 分别对应 out_x/out_y/channel，导致只有 channel 0 的数据被正确计算
2. **OpenGL push constants**：`gl_command.h` 用 `const float*` 强转 `uint32_t*` 数据 + `glProgramUniform1f` 设置 int uniform，NVIDIA 驱动静默丢弃；uniform 命名 `push_constant_1_N` 与着色器的 `uniform int batch;` 等不匹配
3. **atomicAdd(float)**：GLSL `atomicAdd` 在 float SSBO 上导致 NVIDIA 596.49 驱动编译挂死
4. **变量名残留**：activation_backward 着色器重命名 `act_type`→`push_constant_1_1` 后，else-if 链中 9 处未同步

---

## 九、RHI 描述符集修复（已完成 🟢）

**日期**: 2026-06-30

### 根因分析

`gpu_dispatch.h` 中的 `execute_compute_shader()` 接收了 `bindings` 参数但从未使用。调用流程：
1. `set_shader(config)` — 编译着色器，创建 pipeline/layout
2. ~~`create_and_bind_descriptor_set(bindings)`~~ — **缺失此步骤**
3. `bind_buffer()` — 写入描述符集（此时 `descriptor_set_` 为 null，静默失败）
4. `dispatch()` — 调度计算着色器（无资源绑定，GPU 无法执行）

对比正确实现 `gpu_backend.cpp`：每处 dispatch 调用都包含 `create_and_bind_descriptor_set()` 步骤。

### 修复内容

在 `gpu_dispatch.h:execute_compute_shader()` 中 `set_shader()` 之后、`bind_buffer()` 循环之前插入 `dispatcher_->create_and_bind_descriptor_set(bindings)` 调用。

### 影响范围

修复后，兼容层所有 GPU 操作（conv2d/maxpool/avgpool/activation/concat/dfl 等前向和反向传播）均能正确绑定缓冲区到着色器，不再回退 CPU。

---

## 十、待完成项

### P1 待完成
1. **GGUF GPU 反量化着色器** — Q4_0/Q4_1/Q8_0
2. **GGUF Tokenizer** — 分词器实现

### P2 待完成
1. **GGUF Transformer 推理运行时** — 完整推理管线
2. **Vulkan 后端** — 新图形 API 支持
3. **更多 LLM 后端** — 扩展客户端支持

### P3 待完成
1. **文档生成** — 自动生成 API 文档
2. **示例程序完善** — 更多使用示例

---

### DX12 后端 compute shader 全零修复（2026-07-15）

**影响范围**：AI GPU 计算在 DX12 后端上可正确执行

**修复内容**：
1. **`download_buffer_from_gpu` 读回错误缓冲区** — `bidirectional` staging buffer 的 `map()` 返回 upload buffer 而非 readback buffer，导致 shader 写入 GPU 的数据从未被读取。
2. **根常量数量不匹配** — HLSL `cbuffer` 按 16 字节对齐（4×32-bit），`set_push_constants` 需传 4 个值。
3. **无 cbuffer 时不应传根常量** — 根签名无根常量参数时调用 `SetComputeRoot32BitConstants` 越界，GPU 静默忽略 dispatch。

**详情**：见 `docs/rhi_dev_log.md` §DX12 诊断与修复 及 `CHANGELOG.md` 2026-07-15 条目。

---

## 十一、NDJSON训练集兼容功能设计（方案已完成 ✅）

**日期**: 2026-07-19
**状态**: 方案设计完成，待实施
**来源**: 用户需求 + 技术调研

### 背景

用户提供了 Ultralytics 格式的 NDJSON 图像标注数据集（`puss-anime.ndjson`），需要AI network模块支持加载和训练。

**实际格式分析**：
```jsonl
{"type":"dataset","task":"detect","name":"puss-anime","description":"...","class_names":{"0":"pussy"},"bytes":68193556}
{"type":"image","file":"img (82).jpg","url":"https://...","width":832,"height":1216,"split":"train","annotations":{"boxes":[[0,0.52634,0.72644,0.15821,0.15051]]}}
```

**关键特征**：
- 第一行：数据集元数据（类别信息）
- 后续行：图像信息 + YOLO格式边界框（归一化中心坐标）
- 包含图像下载URL（需网络模块支持）
- 边界框格式：`[class_id, x_center, y_center, width, height]`

### 核心设计策略

**转换策略**：NDJSON → 标准COCO格式 → 复用现有基础设施

**路径策略**：
- 默认位置：`<exe_dir>/res/datasets/<dataset_name>/`
- 结构：标准COCO数据集目录（`annotations/` + `images/`）
- 智能缓存：优先加载已转换数据集，不存在才执行转换+下载

**技术栈选择**：
- JSON解析：使用项目自研 `parser::json::json_value`（零第三方依赖）
- 网络下载：使用现有 `network::http_client`
- 路径管理：使用 `file::get_executable_path()` 构建默认路径

### 目录结构设计

```
<可执行文件目录>/
└── res/
    └── datasets/
        └── puss-anime/              # 数据集同名目录
            ├── annotations/
            │   └── instances.json    # 标准COCO标注文件
            └── images/
                ├── img (1).jpg
                ├── img (2).jpg
                └── ...
```

### 核心组件设计

#### 1. 路径工具类 (`dataset_paths.h`)

```cpp
namespace AI::network::api {

class dataset_paths {
public:
    // 获取默认数据集目录
    static std::filesystem::path get_datasets_dir() {
        auto exe_path = file::get_executable_path();
        return exe_path.parent_path() / "res" / "datasets";
    }

    // 获取数据集目录（按名称）
    static std::filesystem::path get_dataset_dir(const std::string& dataset_name);

    // 获取COCO标注文件路径
    static std::filesystem::path get_coco_annotations_path(const std::string& dataset_name);

    // 检查COCO数据集是否已存在
    static bool has_coco_dataset(const std::string& dataset_name);

    // 从NDJSON文件名提取数据集名称
    static std::string extract_dataset_name(const std::filesystem::path& ndjson_path);
};

} // namespace AI::network::api
```

#### 2. NDJSON转换器 (`ndjson_converter.h`)

```cpp
namespace AI::network::api {

class ndjson_converter {
public:
    // 智能加载：优先检查默认位置，不存在则转换+下载
    static mylib::result<std::filesystem::path, std::string> load_or_convert(
        const std::filesystem::path& ndjson_path,
        bool download_images = true
    );

private:
    // 解析NDJSON文件
    static mylib::result<void, std::string> parse_ndjson(
        const std::filesystem::path& ndjson_path,
        ndjson_metadata& metadata,
        std::vector<coco_image_info>& images,
        std::vector<compatible::yolov8::coco_annotation>& annotations
    );

    // 坐标转换（YOLO归一化 → COCO像素坐标）
    static std::array<float, 4> convert_bbox(
        float x_center, float y_center, float width, float height,
        int img_width, int img_height
    );

    // 下载图像
    static mylib::result<void, std::string> download_images(
        const std::vector<coco_image_info>& images,
        const std::filesystem::path& images_dir
    );

    // 生成COCO JSON
    static std::string build_coco_json(
        const ndjson_metadata& metadata,
        const std::vector<coco_image_info>& images,
        const std::vector<compatible::yolov8::coco_annotation>& annotations
    );
};

} // namespace AI::network::api
```

### 坐标转换逻辑

```cpp
// YOLO格式：[class_id, x_center, y_center, width, height]（归一化）
// COCO格式：[x_min, y_min, width, height]（像素坐标）

std::array<float, 4> convert_bbox(
    float x_center, float y_center, float width, float height,
    int img_width, int img_height
) {
    float x_min = (x_center - width / 2) * img_width;
    float y_min = (y_center - height / 2) * img_height;
    float w = width * img_width;
    float h = height * img_height;
    return {x_min, y_min, w, h};
}
```

### 日志使用规范

遵循项目 `message` 模块规范：

| 级别 | 用途 | 默认行为 | 示例场景 |
|------|------|----------|----------|
| `MES::_inf` | 不重复的关键点 | 输出但不落盘 | 开始转换、转换完成、缓存命中 |
| `MES::_log` | 详细处理流程 | 过滤但落盘 | 每张图像下载、逐行解析 |
| `MES::_war` | 异常情况 | 输出但不落盘 | 下载失败、跳过无效行 |
| `MES::_err` | 严重错误 | 输出但不落盘 | 文件无法打开、路径无效 |

**示例**：
```cpp
// 关键点 → inf
print(MES::_inf, "未找到缓存数据集，开始转换: " + ndjson_path.string());

// 详细流程 → log
print(MES::_log, "解析第 " + std::to_string(line_num) + " 行");

// 异常情况 → war
print(MES::_war, "下载失败: " + img.file_name);

// 严重错误 → err
print(MES::_err, "无法打开文件: " + ndjson_path.string());
```

### 集成方案

```cpp
// include/AI/network/api/data_loader.h

// 在dataset_loader中添加
case dataset_format::JSONL:
case dataset_format::NDJSON:
    return load_ndjson(path, config);

private:
static std::shared_ptr<dataset_base> load_ndjson(
    const std::string& path,
    const dataset_config& config
) {
    // 1. 智能转换（优先使用缓存）
    auto result = ndjson_converter::load_or_convert(path, config.download_images);

    if (result.is_err()) {
        print(MES::_err, result.unwrap_err());
        return nullptr;
    }

    // 2. 加载转换后的COCO数据集
    std::string coco_path = result.unwrap().string();
    return load_coco(coco_path, config);
}
```

### 使用示例

```cpp
using namespace AI::network;

// 示例：加载NDJSON数据集（自动缓存）
auto dataset = dataset_loader::load(
    "e:\\下载\\puss-anime.ndjson",
    dataset_format::NDJSON,
    {.batch_size = 32, .download_images = true}
);

// 首次运行流程：
// 1. 检查 res/datasets/puss-anime/ 不存在
// 2. 解析NDJSON + 下载图像 + 生成COCO JSON
// 3. 保存到 res/datasets/puss-anime/

// 后续运行流程：
// 1. 检查 res/datasets/puss-anime/annotations/instances.json 存在
// 2. 直接加载，无需转换

// 训练模型
network yolo = network::load("yolov8n.pt");
training_config config;
config.epochs = 50;
train_result result = yolo.fit(dataset, config);
```

### 实施计划

| 阶段 | 任务 | 文件 | 工作量 | 状态 |
|------|------|------|--------|------|
| P0 | 实现路径工具类 | `include/AI/network/api/dataset_paths.h` | 1h | 待实施 |
| P0 | 实现NDJSON解析器 | `src/ai_network/api/ndjson_converter.cpp` | 4h | 待实施 |
| P0 | 实现图像下载功能 | `src/ai_network/api/ndjson_converter.cpp` | 2h | 待实施 |
| P0 | 集成到dataset_loader | `include/AI/network/api/data_loader.h` | 1h | 待实施 |
| P1 | 完善COCO加载器 | `src/ai_network/api/data_loader.cpp` | 3h | 待实施 |
| P2 | 单元测试 | `tests/ai_network/test_ndjson.cpp` | 2h | 待实施 |

**总计工作量**：约13小时

### 技术优势

✅ **零临时文件**：所有转换结果持久化保存
✅ **自动缓存管理**：优先加载已转换数据集
✅ **标准格式**：输出标准COCO格式，兼容性强
✅ **自研解析器**：使用 `parser::json::json_value`，零第三方依赖
✅ **路径规范**：遵循项目资源路径约定（`res/` 目录）
✅ **日志规范**：符合项目 `message` 模块使用规范

### 待完成项

- [ ] P0：核心功能实现（预计8小时）
- [ ] P1：COCO加载器完善（预计3小时）
- [ ] P2：单元测试编写（预计2小时）
- [ ] P3：文档更新（开发手册 + CHANGELOG）

---

## 十三、Conv 通道级并行 + 多线程架构修复（2026-07-20）

### 背景
YOLOv8 训练的并行架构存在三个问题：
1. 原始代码的并行权重更新被改为串行 for 循环，导致 CPU 利用率下降
2. `forward_features_to` 并行路径中多线程同时调 `set_input_shapes` 写成员变量，数据竞争
3. Conv 层的 GEMM 是纯串行的，batch_size=5 时只有5个线程干活

### 解决方案：两级并行架构

**第一级：批次并行**
- 每个样本的 `forward_features_to` 提交到线程池
- `batch_size=5` → 5个样本同时 forward

**第二级：通道级 GEMM 并行**
- Conv `forward_to` 按输出通道切片，多线程并行 GEMM
- im2col 只做一次（所有线程共享）
- 权重矩阵 `[out_channels, col_rows]` 按行切片 → 连续内存无竞争
- `conv_threads = max(1, hardware_concurrency / batch_size)` 自动适配

**并行权重更新**
- 23层 `update_weights` 并行提交到线程池

### 关键修复

**数据竞争**：
- `set_input_shapes` 从 `forward_features_to` 移至 `compute_layer_shapes` 初始化时一次性设好
- CONCAT/DETECT 的 shapes 在网络构建时确定，后续只读

**内存安全**：
- `col_buffer` 预分配+复用（`set_input_shape` 时分配最大尺寸）
- Conv backward 5个局部 vector → 4个预分配成员变量
- 全量 assert 防护（memcpy/权重访问处）

**线程池统一**：
- 前向/反向/权重更新全部走 `pool.submit()`，不直接创建 `std::thread`

### 数据竞争修复（追加）

**Detect forward_training 成员变量竞争**：
- `detect_head::forward_training()` 写 `feature_map_sizes_` 和 `training_output_` 成员变量
- 多个样本并行 forward 时同时写同一个 detect 实例 → 数据竞争
- **修复**：`forward_training` 不再写任何成员变量（只写 per-sample 的 `output` 参数）
- `backward` 去掉 `feature_map_sizes_` 依赖，直接用 `input_shapes_` 计算梯度分割大小
- `training_output_` 是死代码（设了但从不读），一并清理

**并行路径安全确认**：
- `forward_to` 对所有层类型（Conv/C2f/SPPF/Upsample）不写成员变量 → 并行安全
- `forward_features_to` 的 CONCAT/DETECT 不再调 `set_input_shapes` → 并行安全
- backward 串行，成员变量读写无竞争
- weight update 每层独立，无共享状态

### 文件变更
- `conv_layer.h/cpp`：`forward_to`/`backward` 加 `num_threads` 参数，通道级并行 GEMM
- `c2f_layer.h`/`sppf_layer.h`：`forward_to` 透传 `num_threads`
- `detect_head.h`：`forward_training` 不写成员变量，`backward` 用 `input_shapes_` 计算
- `yolov8_network.h`：通道并行调度 + 数据竞争修复 + 并行权重更新
- `concat_layer.h`/`tensor.h`/`quantization.h`/`native_network.h`：assert 防护

---

## 十四、Backward-phase forward_features 通道级并行（2026-07-20）

### 背景

YOLOv8 训练分三个相位：

```
Phase 1: Forward (batch-parallel)   — 每样本一线程，用 forward_features_to → 通道级并行 ✓
Phase 2: Backward (sample-serial)    — 外层串行遍历样本
  └─ forward_features(input[i])       — 用 forward() → forward_cpu()，全串行 ✗
  └─ layers_reverse.backward()       — 串行（但 conv 内部 weight grad 有通道级并行）
Phase 3: Weight Update (layer-parallel) — 23层并行 ✓
```

**问题**：Phase 2 中为了计算 loss（获取 Detect 层输出）需要再次调用 forward，但用的是 `forward_features()`（非线程安全版本），内部 `forward_cpu()` 不做任何并行——im2col → GEMM → bias → activation 全部单线程。而 Phase 1 的 `forward_features_to()` 已经有完善的通道级并行。

### 解决方案：forward_features 内复用 forward_to 的通道级并行能力

不改动 `forward_features_to` 的 thread-safe 路径，仅在 `forward_features` 内部将 CONV/C2F/SPPF 的 forward 调用替换为带 `num_threads` 参数的版本。

#### 改动链

```
forward_features()
  └─ conv->forward(input, bs, conv_threads)    ← 新增 num_threads 参数
       └─ forward_cpu(input, bs, num_threads)
            └─ if (num_threads>1 && out_channels>=num_threads*4)
                   → forward_to(..., this->output, this->col_buffer, num_threads)  ← 通道级并行
                 else
                   → forward_cpu() 原串行路径  ← 自动回退

  └─ c2f->forward(input, output, bs, conv_threads)  ← num_threads 穿透
       └─ cv1_->forward(input, bs, conv_threads)     ← 通道级并行
       └─ block.forward(..., conv_threads)            ← 穿透到 bottleneck 内部 conv
       └─ cv2_->forward(..., conv_threads)            ← 通道级并行

  └─ sppf->forward(input, output, bs, conv_threads)  ← num_threads 穿透
       └─ cv1_->forward(input, bs, conv_threads)     ← 通道级并行
       └─ cv2_->forward(..., conv_threads)            ← 通道级并行
```

### 关键设计

1. **`forward_cpu` 智能并行**：检测 `num_threads > 1 && out_channels >= num_threads * 4` 时自动切换到通道级并行，否则保持原串行路径，避免小通道数的线程调度开销

2. **`forward_to` 写成员变量**：将 `this->output` 和 `this->col_buffer` 传给 `forward_to` 作为 external buffers，计算结果直接进入成员变量，与 `forward_cpu` 效果一致

3. **全链路 `num_threads` 穿透**：`bottleneck_block::forward()` / `c2f_layer::forward()` / `sppf_layer::forward()` 全部新增 `int num_threads = 1` 参数，默认值向后兼容

4. **线程池安全检测**：`forward_features` 首次检测 `thread::get_pool().is_initialized()`，未初始化时 `conv_threads=1` 回退串行，predict/validation 环境无风险

### 收益分析

| 受益层 | YOLOv8n 个数 | 效果 |
|--------|-------------|------|
| 独立 CONV（stem+downsample） | 4 | 通道级 GEMM 加速 2-4x |
| C2F 内部 CONV（cv1+cv2+bottleneck×n） | ~16 | 同 |
| SPPF 内部 CONV | 2 | 同 |
| **总计** | ~22 conv | backward-phase forward 从全串行变为通道级并行 |

预期端到端训练加速 **15-25%**（取决于 batch_size 和硬件核数）。

### 文件变更

- `conv_layer.h`：`forward`/`forward_cpu` 加 `num_threads` 参数
- `conv_layer.cpp`：`forward_cpu` 智能并行（委托 forward_to）+ `forward` 透传
- `c2f_layer.h`：`bottleneck_block` + `c2f_layer` forward 链式透传
- `sppf_layer.h`：`forward` 透传 `num_threads`
- `yolov8_network.h`：`forward_features` 计算 `conv_threads` 并传入各层
- `CHANGELOG.md`、`CONTEXT.md`：文档同步更新

---

## 十五、YOLOv8 训练坐标/损失/梯度全链路修复（2026-07-30）

### 问题背景

YOLOv8 训练出现异常：box_loss=0、dfl_loss=0、cls_loss 爆炸（从14→8400），num_pos 仅5个正样本。

### 根因分析

| # | 问题 | 影响 | 修复 |
|---|------|------|------|
| 1 | **坐标空间不匹配**：训练目标被归一化到 [0,1]，但 pred_boxes 在像素空间 (0-640) | IoU≈0，TAL 仅匹配5个正样本，box/dfl=0 | `full_trainer.h` + `network.h`：去掉 `/target_width` 和 `/640.0f` 归一化 |
| 2 | **focal_loss target=0 梯度符号反转**：`-(1-p)` 应为 `+p`，gamma 项系数 `p` 应为 `(1-p)` | 负样本梯度方向反转，cls_loss 爆炸 | `detect_head.h:1107`：修正梯度公式 |
| 3 | **Loss 未除以 num_pos**：仅除以 batch_size，未除以 Ultralytics 的 `target_scores_sum` | cls loss 偏大 num_pos 倍 | `detect_head.h:1808`：`pos_norm = 1/num_pos` |

### 关键公式（focal_loss 梯度修正）

```
loss = -alpha * p^gamma * log(1-p)   （target=0）

正确梯度：dloss/dx = alpha * p^gamma * (p - gamma*(1-p)*log(1-p))
错误代码：g = -alpha * p^gamma * (1-p + gamma*p*log(1-p))

验证：gamma=0 时，正确 = alpha*p，错误 = -alpha*(1-p)（符号反转）
```

### 文件变更

- `include/AI/network/api/full_trainer.h`：letterbox 目标变换保持像素空间
- `include/AI/network/api/network.h`：验证路径目标变换保持像素空间
- `include/AI/network/Compatible/yolov8/layers/detect_head.h`：focal_loss 梯度修正 + loss/梯度 num_pos 归一化 + 调试输出条件化
- `include/AI/network/Compatible/yolov8/yolov8_network.h`：调试输出条件化

### 调试输出条件化

所有 `[DIAG-*]`、`[Grad Debug]`、`[Loss Debug]`、`[Loss Config]` 诊断输出统一包裹 `debug::show_all_debug()`，默认不输出。开启方式：`yolov8_network::set_show_all_debug(true)`

## 十六、NMS 对齐 Ultralytics 官方实现（2026-07-30）

### 问题背景

训练收敛正常但推理时图像上出现大量废框，NMS 未有效抑制重叠检测。

### 根因分析（两层问题）

#### 问题 1：通道维度不匹配导致索引偏移（P0 核心问题）

`forward_inference_cpu` 直接按 `channels = in_ch`（backbone 输出通道，如 256）索引特征图，但实际数据布局假设 `reg_max*4 + num_classes`（如 84）通道。256 ≠ 84 导致索引偏移，读到垃圾值，sigmoid 后置信度出现 50-60 等异常值。

**对比 training 路径**：`forward_training` 先用 cv2/cv3 做 1×1 conv 投影（256ch → 64+80=144ch），再按投影后通道索引。**inference 路径跳过了这步投影**。

#### 问题 2：NMS IoU 标准偏离官方（P1）

| 差异 | Ultralytics 官方 | 修复前实现 |
|------|------------------|-----------|
| IoU 计量 | 标准 IoU | CIoU |
| NMS 前裁剪 | `clip_boxes` | 无 |

### 修复方案

1. **推理路径添加 conv heads 投影**：`forward_inference_cpu` 在 `conv_heads_initialized_` 时，先用 `conv1x1_forward` + cv2/cv3 将 backbone 特征投影到 reg+cls 空间，再做 DFL 解码和分类得分计算
2. **GPU 路径回退**：`forward_inference_gpu` 在 `conv_heads_initialized_` 时回退 CPU 路径（CPU 路径已正确投影）
3. **NMS IoU 标准化**：`nms.h` 默认 IoU 从 CIOU → IOU
4. **NMS 前裁剪**：检测框裁剪到 `[0, img_w]×[0, img_h]`

### 文件变更

| 文件 | 变更内容 |
|------|---------|
| `detect_head.h` | `forward_inference_cpu`：有 conv heads 时先投影再索引；`forward_inference_gpu`：有 conv heads 时回退 CPU；`forward_inference` 新增 `img_w`/`img_h` 参数 |
| `nms.h` | 默认 IoU 从 CIOU→IOU |
| `bbox_utils.h` | `compute_iou` 默认 IoU 从 CIOU→IOU |
| `yolov8_network.h` | 两处 `forward_inference` 调用传入 `input_width_`/`input_height_` |

---

## GL Forward GPU 常驻路径（2026-08-18）

### 目标

YOLOv8 训练前向传播全路径 GPU 加速：CONV 层走 `gpu_forward_dispatcher` shader dispatch，非 CONV 层（C2F/SPPF/UPSAMPLE/CONCAT/DETECT）走 CPU forward。

### 架构

```
forward_gpu_sequential:
  上传 batch_input → GPU (gpu_data)
  for each layer:
    CONV  → dispatch_conv2d_forward_gpu（权重持久缓存 weights_gpu_cache_）
    C2F   → download → c2f->forward() CPU → upload
    SPPF  → download → sppf->forward() CPU → upload
    UPSAMPLE → download → upsample->forward() CPU → upload
    CONCAT → download → concat->forward() CPU → upload
    DETECT → download → detect->forward_training() CPU → upload
  saved_layer_outputs_ 保存 CPU 副本供 backward 使用
  workspace_[li].full_input/full_output 填充供 backward GPU 读取
```

### 已修复的 3 个 crash 根因

1. **off-by-one**：`resolve_from_index()` 已返回 layer_outputs 索引（内部 +1），`forward_gpu_sequential` 中 CONCAT/DETECT 的 `saved_layer_outputs_[resolved + 1]` 又 +1 → 第二个 from 元素越界被跳过，CONCAT 只收到 1 个 feature_map。修复：改为 `saved_layer_outputs_[resolved]`。
2. **workspace 未填充**：GPU CONV forward 成功后不写 `workspace_[li].full_input/full_output`，backward_sequential 读不到 forward 数据。修复：GPU 成功和 CPU 回退两条路径都填充 workspace。
3. **output 尺寸覆盖**：`conv->output_height = conv->input_height` 无条件覆盖 stride=2 层的正确输出尺寸，backward 用错误尺寸计算 buffer 越界。修复：删掉覆盖，保留 build 阶段设置的正确值。

### 性能数据

| 路径 | 最终 loss | 最佳 loss | 耗时 |
|------|-----------|-----------|------|
| CPU（DAG 并行，32线程） | 21.933 | 21.933 | 20.7s |
| GL（forward_gpu_sequential，C2F GPU常驻） | 22.502 | 22.502 | 33.4s |

**历史对比**：GL loss 从 25.4 → 22.5（收敛问题修复），CPU loss 从 21.3 → 21.9（波动正常范围）。

GL loss 收敛差距缩小到 < 3%（22.5 vs 21.9）。速度变慢（33.4s vs 21.3s），原因：C2F GPU 常驻路径中每个 conv 执行 GPU GEMM 后需 download → CPU BN forward → CPU activation → upload，每 conv 多一轮数据传输。

### GL Forward GPU 常驻路径修复记录（2026-08-18）

**方案A（CONV BN+Activation 融合着色器）**：
- 新增 `CONV2D_FORWARD_FUSED_GL` 着色器，融合 GEMM+BN+Activation
- GL loss 从 25.4 改善到 23.1（反超 CPU 23.6）

**方案C（C2F/SPPF 非 CONV 层 GPU 加速）**：
- SPPF: MaxPool×3(GPU) + 4路拼接(GPU×3链式调用)
- UPSAMPLE: GPU dispatch
- CONCAT: 2路 GPU dispatch
- C2F: 暂回退 CPU（内部 conv 走 GPU 常驻）

**C2F GPU 常驻路径 crash 修复**：
1. **根因1**：fused shader 跳过 `bn->forward()` → `normalized`/`std_dev` 为空 → backward access violation
   - 修复：`forward_gpu_resident()` 改用非融合 shader（仅 GPU GEMM）+ CPU BN forward + CPU activation
2. **根因2**：`forward_gpu_resident()` 不保存中间 conv 的 full_input/full_output → backward 读空 workspace
   - 修复：每个 conv 执行后下载结果保存到 cv1_/cv2_/blocks_ 成员变量

### 下一步（GL forward 性能优化方向）

- **C2F GPU 常驻路径性能瓶颈**：每个 conv 多一轮 download+CPU BN+upload，总开销约 50% 额外时间。优化方向：(1) 恢复 fused shader 但补充计算 batch 统计量保存到 BN 层；(2) 仅保存 batch_mean/batch_var 到 BN 层，不保存 normalized/std_dev（backward 时重算）
- maxpool/concat/upsample 走已有 GPU shader（已实现）
- 内存池容器化：每层独立预分配函数（从 DAG prepare_fn 抽离）

---

## 十六、GL 加速链优化收官（2026-08-19 ~ 2026-08-20）

> 计划：docs/compose/plans/2026-08-19-gl-chain-optimization.md（11 任务三阶段）；设计：docs/compose/specs/2026-08-19-gl-chain-optimization-design.md
> 阶段报告：docs/compose/reports/2026-08-19-gl-chain-optimization-report.md

### 目标

按 CPU 路径公式（用户确认"验证完全正确"）修复并优化 GL 链公式；GL 朴素实现→深度优化（大图/TDR 保护）；扩展更多路径的 GL 实现；底层 RHI 优化 Buffer/Descriptor 延时释放。验收 = 逐层测试矩阵 <1e-4 + GL/CPU loss 差距 ≤5% + 性能 4 图一轮 ≤ CPU 的 1/3。

### 落地内容

| 任务 | 提交 | 要点 |
|------|------|------|
| T1-T6 阶段0 数学对齐 | 2ee4590/0d6e432/.../32fced6 | 逐层一致性测试基建、BN batch stats、激活导数（ReLU6 上界/SiLU）、SPPF/DETECT 数据流+batch 维度、开销清扫、C2F/SPPF 显存驻留（GL loss 5.80 vs CPU 5.88，1.4%）+ col2im 数学修正 + 层间梯度裁剪对齐 |
| T7 真 GEMM + 大图保护 | 6c2a79d | im2col+tile shader（conv2d_gemm_tiled_gl.h 两阶段）、小特征图（≤64²）/1x1 直卷特判、统一 16M 分块调度器（tiling_dispatcher.h，backward 全算子分块、大图防 TDR） |
| T8 Buffer 池 + 延迟释放 | 02ce2eb | buffer_pool.h 抽象 + gl_buffer_pool.h（2 幂分桶、提交序号退役队列）、gpu_tensor 分配走池（DX12 接口对齐延后）；test_rhi_buffer_pool 3/3 |
| T9 Descriptor 池 + 绑定缓存 | c678612 | GL 绑定状态镜像缓存（跨 dispatch 跳过重复 bind）、descriptor_set 按 (shader+布局+资源指针) 指纹复用、DX12 视图脏检查 |
| T10 命令批处理 | 22888d1 | compute 接入 command_queue，训练链 forward/backward/参数更新三分批、批尾统一同步（glFinish 每算子→每批）、BN running stats 延迟队列批尾统一执行 |
| T11 最终回归 + P0 修复 | 623e410/bb68a44 | 回归矩阵 43+6 全绿；**P0 修复**（见下） |

### P0 修复：GL 训练 loss 恒定（2026-08-20，bb68a44）

**现象**：T13-T16 后 GL 10 轮 loss 逐字节恒定 22.303930（权重未更新），T6 后 GL 5.80 收敛正常。

**定位**（二分实验 + 分层诊断）：
1. 全禁用批处理 → loss 恢复；仅 forward 批 → 恒定；仅 backward 批 → 收敛（6.17）→ 锁定 forward 批
2. 隔离测试（test_gl_command_batch，RHI 批处理 6 用例）GL 全 PASS → RHI 批处理核心正确
3. 层输出诊断：li=10 起全零 → SPPF 输出正常 → **UPSAMPLE 输出全零**（断点）

**根因**：compute_shader.h 命令批处理空批次快速路径在 flush（keep_recording）场景未重建 recorder——atch_recorder_.end() 后 is_recording_ 停在 false。SPPF 连续 6 次 download 触发多次 flush，第 2 次起为空批次直接 return，之后 UPSAMPLE/CONCAT/head C2F 的 
ecord_custom 被 is_recording_ 检查**全部静默丢弃** → head 输出全零 → 梯度失效 → loss 恒定。

**修复**：空批次 flush 场景 atch_recorder_.begin() 重建 recorder + batch 执行后清空 descriptor_set 缓存（池化缓冲退役复用需失效）。

**验证**：GL loss 22.30（恒定）→ **7.30（epoch 10 收敛）**；回归矩阵全绿（一致性 12/12、test_all_gpu GL/DX12 16/16、test_gl_command_batch 6/6、test_rhi_buffer_pool 3/3）。

### 遗留

- **DX12 命令批处理路径不执行**：consume_batch 在未 begin() 的 batch_cmd_buffer_ 上执行命令（GL 立即模式容忍、DX12 命令列表未 Open），DX12 适配时修复
- SPPF 最少传输（forward 11 次下载违反"GPU 层不下载"）、GPU 路径 BN γ/β 梯度丢失、test_yolov8 退出 teardown 崩溃（既有）

---

## GL 加速链修复系列（2026-08-21，6011ad5 / 0336c3c / cdfbfbd / 6f07a7c / 6bab33a）

承接 6.6 节命令批处理与 P0 修复，本轮 5 个提交闭合 GL 训练正确性与稳定性：

### 1. GEMM_ONLY push constants 索引错位（loss 恒定 7.30 真正根因，6011ad5）

训练 2-pass pass1（`conv2d_gemm_only_dual_output`）push constants 数组 12 元素（batch 在索引 9），shader 声明 N/z_offset/z_count 在 `push_constant_1_12/13/14` → 三个 uniform 恒 0 → GEMM 恒输出 0 → conv forward 退化为 `activate(beta)` 通道常数。推理路径（15 元素）正确，仅训练 pass1 错位。修复：数组补 15 元素对齐 shader。**P0（bb68a44）后 loss 22.30→7.30 实为恒定值移动而非收敛**。

### 2. host_data 惰性镜像（batch=16 bad_alloc 根因，0336c3c）

gpu_tensor 的 host_data 全 0 镜像随 batch 线性放大（fwd cache/BN 状态/gemm_pre_bn/C2F/SPPF/col_buf 整轮驻留），batch=16 时 8-10GB CPU 堆 → `std::bad_alloc`（非内存践踏）。修复：6 类保存点清空 + 5 处 `host_data.size()` 判断迁移 `element_count` + `download_from_gpu` 空镜像按 element_count 重填。**语义约束**：尺寸判断必须用 element_count，消费必须走 download_tensor（自动重填）。

### 3. C2F GPU 权重缓存永不失效（loss 震荡 22→44 根因，cdfbfbd）

`c2f_gpu_weights_` 只上传不清（backward 清理块漏 c2f），weight_update_dag 每轮更新 CPU 权重后 forward/backward 恒用第一轮旧 GPU 权重 → 梯度与权重错位 → 震荡不收敛。修复：清理块补 `c2f_gpu_weights_.clear()` + CONV 成功判定补 buffer 有效性（GL_OOM 空 buffer 防御）。**修复后前 20 轮 loss 震荡在预期范围内**。

### 4. RHI 显存溢出机制（6f07a7c）

`gl_vram_monitor`（NVX→DXGI 回退，实测 8151MB）+ 缓冲池 85% 阈值溢出卸载（acquire 不自驻/upload 按需分配/retire 确认后释放）+ `<rhi_buffer>` 告警节流。batch=8/16 显存容量超 8GB（全尺度模型 ~49M 参数）由此兜底。

### 5. 缓冲池 churn 泄漏（40MB/轮，6bab33a）

`max_free_per_bucket=8` 远小于每批峰值（1K 桶 174），超限 delete → 每轮新建+销毁 654 个 GL buffer → 驱动未完全回收 → 显存净增 40MB/轮。修复：超限改 `release_storage` 保留对象复用 + 对象总数上限，created 增量归零。健康统计经 `rhi::buffer_pool::stats_summary()` 虚接口融合进每 batch 训练输出（`| pool[created=.. reused=.. free=.. vram=..%]`，后端无关命名）。

### 结果

- **GL batch=4 反超 CPU**（32s vs 40s+），loss 震荡消除（前 20 轮预期范围内，长跑验证中）
- batch=8/16 显存容量问题（全尺度模型）由 RHI 溢出机制兜底，模型缩放为后续方向
- 回归：test_gl_command_batch 6/6、test_gl_layer_consistency 14/14、test_rhi_buffer_pool 3/3

### 新遗留

- 剩余性能项：C2F split 下载+重传（c2f_layer.h:781/796-797，~60MB/前向+6 拆批）、DETECT 权重每前向 12 次上传+9 拆批、SPPF sync_bn 5 拆批（改 defer_task）
- 缓冲池存储替换残留（release→重分配）仍 ~40MB/轮驱动侧增长，由 85% 溢出阈值兜底；长跑观察 vram 收敛性

---

## DX12 显存缓冲池落地（2026-08-21，T14）

AI 模块最终接入 DX12 的 RHI 基础设施铺路：DX12 侧 `dx12_buffer_pool` 从占位（acquire 返回空缓冲告警）升级为真实实现。

### 设计原则（用户明确要求）

**不照搬 GL 机制**——DX12 与 GL 天生不一致，RHI 的作用是抹除差异、提供统一 API，后端内部实现由后端自己决定。GL 的 2 幂分桶/LRU 驻留预算/release_storage 溢出/代次标记不复制；保留的只是接口语义（release 后 GPU 确认完成才可复用）。

### 实现要点

- **精确尺寸分组**：按 4 字节对齐字节数分组（D3D12 缓冲宽度对齐要求），同尺寸复用、跨尺寸不互借
- **延迟退役**：自定义删除器（捕获池 shared_ptr）→ pending 队列标记提交序号 → `retire_until` 门控回空闲表；GPU 完成确认由 dispatcher 联动保证（池不持有 fence，避免过度设计）
- **COM 生命周期**：池持有 dx12_staging_buffer 裸指针（GPU DEFAULT + UPLOAD + READBACK），析构释放 ID3D12Resource
- **接入**：gpu_backend.cpp `#ifdef _WIN32` directx12 分支建池 + `set_pool_linkage`（与 GL 对称），上下文无设备告警回退

### 验证

- test_dx12_buffer_pool 3/3 真实 RTX 5060 通过；test_all_gpu --dx12 matmul/elementwise/conv2d 经池化路径 PASS
- GL 侧零改动（test_rhi_buffer_pool 3/3、--opengl 回归通过）

### 已知

- **DX12 GLSL→HLSL 翻译器不完善**（uniform/std430 行报 DXC X3000）——DX12 计算着色器直接写 HLSL
- 静态库改动需显式重建消费测试目标（否则 exe 链接旧 lib 验证假象）
- acquire OOM 分支已修复（try/catch 转返回 nullptr）+ 池设备句柄 ComPtr 自持 + 新增显式 release 测试用例（4/4 通过）

---

## 生产反向路径 X3000 修复 + DX12 计算 buffer 原生化（2026-08-24，1.14.11）

### 生产 X3000（非历史测试翻译器问题）
- **症状**：test_yolov8（rhi-dx12）训练前向 10 个 shader 编译成功后，`DX12_Shader` 编译失败 X3000 (4,35) `unexpected token ':'`。
- **根因**：`gpu_backward_dispatcher.h` batched 反向 3 处 `get_conv2d_backward_{input,weights,bias}_shader()` 漏传 `backend_type_`，默认回落 `opengl`，DX12 拿回 `*_GL`（GLSL）进 `dx12_shader` 翻译器 → 残缺 HLSL → X3000。同文件 tiled 路径（550-768 行）传参，两路径不一致。
- **修复**：3 处补 `(backend_type_)`，DX12 改走健全 `*_dx.h`。

### DX12 计算 buffer 原生化（消训练启动 READBACK E_OUTOFMEMORY）
- **动机**：`dx12_buffer_pool` 计算 buffer 用 `bidirectional`，每块一次性提交 DEFAULT+UPLOAD+READBACK 三份（2 份系统内存），训练伊始多 buffer 同时物化 → 系统提交配额顶爆 → `创建READBACK E_OUTOFMEMORY`；GL 仅 1 份显存故富足。
- **修复**（rhi/directx12）：新增 `staging_buffer_type::device`（计算 buffer 仅 DEFAULT）+ `dx12_transfer_staging_pool`（独立有界暂存池，UPLOAD/READBACK 单角色、常驻映射、512 对齐分桶复用、软上限 256MB 驱逐、互斥锁并发安全）；`dx12_device` 上传/读回改走暂存池（保持三队列两段式）。AI 层 API 不变（gpu_tensor / buffer_pool 语义由 RHI 抹平）。
- **验证**：编译通过；test_all_gpu --dx12 通过；test_yolov8（rhi-dx12）训练启动不再 OOM、反向正常，真机（RTX 5060）验证通过。

---

## 十六、AI 神经网络 GPU 加速完备性（2026-09-04）

### 背景

`AI/neural_network` 模块 13 种算子中仅 7 种有 GPU 加速（54%），训练链路完全不可用（GL batch 崩溃），BatchNorm 推理态回退 CPU，Pooling 仅支持 2x2，Conv2d 使用朴素直卷积无 GEMM 优化。

### 实施内容

**流 A：训练 GPU 基础设施**
- 新增 GL batch 录制诊断测试（7 用例），覆盖空批次、单次/多次 dispatch、批内刷新、模拟 DAG 训练、CPU 回退 flush、连续多轮 batch
- 新增 backward GPU 路由验证测试，确认所有单输入算子 GPU backward 路径可达
- 新增端到端 GPU 训练验证测试（Dense→ReLU→Dense，50 轮 loss 收敛）

**流 B：BatchNorm 推理态 GPU 核**
- 新增 `k_bn_inference_forward_glsl` 着色器，单 pass per-element 推理态归一化
- 修改 `forward_gpu_impl()` 推理态从 fallback CPU 改为 dispatch GPU kernel
- 新增测试（3 用例），GPU vs CPU 差异 <1e-5

**流 C：Pooling 通用 kernel + backward GPU**
- 新增 `k_pooling_general_glsl`（任意 kernel_size）、`k_maxpool_backward_glsl`、`k_avgpool_backward_glsl`
- 移除 `gpu_kernel_supported()` 的 2x2 限制，添加通用前向 + backward GPU 路径
- 新增测试（28 用例）

**流 D：Conv2d GEMM 优化**
- 移植旧框架 im2col + 共享内存分块 GEMM（BM=BN=BK=8）
- 阈值 `IC*K*K*OH*OW > 1024` 自动切换，保留朴素 fallback
- 新增正确性测试（6 用例）+ 性能基准（9 种输入尺寸）

### 产出文件

| 类型 | 文件 |
|------|------|
| 着色器 | `batch_norm_shader.h`（+inference）、`pooling_shader.h`（+general+backward×2）、`conv2d_gemm_shader.h`（新建） |
| 算子 | `batch_norm_operator.cpp`、`pooling_operator.cpp`、`conv2d_operator.cpp` |
| 测试 | `test_gpu_batch_recording.cpp`、`test_gpu_backward_routing.cpp`、`test_gpu_training_e2e.cpp`、`test_gpu_batch_norm_inference.cpp`、`test_gpu_pooling_general.cpp`、`test_gpu_pooling_backward.cpp`、`test_gpu_conv2d_gemm.cpp`、`test_gpu_conv2d_benchmark.cpp` |

---

## 附录：GPU 权重驻留缓存（2026-09-12，v1.14.17）

### 背景
DAG 前向（训练/推理）已实现设备一致性+最小传输+批量录制，但 conv2d/dense 的权重与偏置在每次 GPU 前向中都重新上传（direct 与 GEMM 双路径均是），推理时每层权重（MB 级）每帧重传一次。

### 实现
- asic/parameter.h：新增版本号 ersion()，优化器 dec_inplace 每次更新递增；新增 	ouch() 供绕过 dec_inplace 的写权路径（如外部加载）显式置脏
- conv2d_operator / dense_operator：新增 nsure_params_on_gpu(layout)，成员缓存 gpu_weight_cache_/gpu_bias_cache_；版本号、尺寸、布局均未变时零重传；conv2d direct 路径与 GEMM 路径均接入
- 对外新增 invalidate_gpu_param_cache() 显式置脏入口

### 语义保证
- 训练：每个优化器步长后版本号变化 → 下一次前向重传一次（此前每样本每层均重传）
- 推理：权重不变 → 全程仅首次上传一次
- CPU 路径与 backward 行为不变（GL/DX12 后端无感知）

### 已知注意点
- 若外部代码绕过 dec_inplace/	ouch() 直接经 Parameter::value() 非常量引用改写权重，需手动调用 invalidate_gpu_param_cache()，否则 GPU 缓存陈旧

### 补充（同日第二批）：BN 训练态零下载 + Dense backward 修复

#### BN 训练态零下载
- 原问题：GPU 训练前向在 dispatch 后立即下载 mean/var/x̂（EC 级全量），在批量录制批次中间制造强制 GPU→CPU 同步点，削弱 end_batch_submit 一次提交的收益
- 实现：gpu_stats_mean_/gpu_stats_var_/gpu_xhat_ 驻留成员缓冲 + gpu_bwd_buffers_valid_ 标记；GPU backward 直接 share_buffer 绑定复用（x̂/mean/var 零重传）；CPU 反向缓存（cached_xhat_/cached_batch_*/cached_inv_std_）经 nsure_cpu_backward_cache_from_gpu_stats() 仅在回退 CPU backward 时惰性下载（⚠️ **2026-09-17/P2 更正：此处「惰性下载」在 1.14.17 ~ 1.14.30 之间实为「一次性闩锁」** —— 训练态 GPU 前向当时既不写自身 CPU 反向缓存、该缓存又只增不失效，而取回入口以「`cached_xhat_` 非空」早退 ⇒ **第 2 个 batch 起沿用第 1 个 batch 输入的 x̂/inv_std/统计量对本轮 dy 求导**（静默陈旧梯度，正向输出仍正确）；**✅ 已修（1.14.31，实现提交 `64e79ad0`）**：训练态 `forward_gpu_impl` 在两次 dispatch 都成功后显式清空四个 CPU 反向缓存（`gpu_*` 驻留缓冲不动）⇒ **现行契约 = 每轮前向失效 + 回退时惰性取回一次**）
- 语义保证：GPU backward 数值路径不变（同 buffer 同 shader）；running 统计更新仍只发生在 CPU 前向，行为不变

#### Dense GPU backward 既有缺陷修复
- 现象：test_gpu_training_e2e（Dense→ReLU→Dense）报 "dense2 反向传播失败（DenseOperator::backward: 梯度形状不匹配）"
- 根因：dense 前向 from_gpu 链路（前层 GPU 共享输入，无 host 镜像）从不填充 cached_input_ → GPU backward 上传空缓存必然失败 → 回退 CPU backward 读空缓存报错（Dense 此前未覆写 sync_cpu_backward_cache_from_gpu）
- 修复：① backward_gpu_impl 优先 share_buffer 复用 gpu_input_cache_（零重传），batch 从驻留缓冲元素数推算；② 覆写 sync_cpu_backward_cache_from_gpu() 下载一次重建 [batch,in] 缓存；③ 前向有 host 镜像时填充 cached_input_（与 conv2d 模式一致）
- 验证：e2e loss 0.2476→0.0045（450 dispatch），dense/BN/对拍全绿

### 补充（同日第三批）：SPPF 整链 GPU 驻留前向

#### 背景
SPPF 复合算子原无 GPU 核（supports_gpu=false），DAG 中整体 CPU 执行：每个 SPPF 节点断流——GPU→CPU 下载一次 + CPU 子链计算 + 后层重新上传，违背设备一致性/最小传输原则。

#### 实现
- SPPFOperator 改为 CompositeOperator + GpuOperator 多继承（模式同 ConvBnSiLU）
- orward_device()：逐子算子委托（cv1 conv/bn/silu → mp1/mp2/mp3 → concat → cv2 conv/bn/silu），全链 GPU 缓冲流转零下载；分支驻留：x0 GPU 缓冲同时供 mp1 输入与 concat 输入复用（零传输）
- concat 使用 ConcatOperator(dim=1) 的 orward_multi_device（4 输入 GPU shader 路径）
- sync_cpu_backward_cache_from_gpu()：惰性下载驻留 x0..x3 重建本层 backward 缓存，并遍历子算子调用各自 sync（conv/bn/silu/maxpool 均已有惰性重建实现）
- backward 保持 CPU 路径（SPPF 无独立 GPU backward 核），数值行为不变
- C2f 暂不 GPU 化：bottleneck 需 GPU 通道等分切分（新 shader + 梯度拆分），待后续专项

#### 验证
- test_yolov8 5/5（gl_train 覆盖 SPPF GPU 链）、test_gpu_data_flow 5/5、test_yolov8_variant 4/4
- test_gpu_cpu_benchmark 回归通过
- 已知无害问题：测试退出阶段线程池/日志析构顺序崩溃（既有，与本次无关）；YOLOv8 batch=16 出现 GL error 0x1281（待查，疑似大图 buffer 尺寸相关）

---

## 十七、神经网络 GPU 加速系列（2026-09-11 ~ 2026-09-15）

> 本节汇总 v1.14.17 ~ v1.14.24 的 GPU 加速系列工作，包括显存监控、大图切分保护、权重驻留缓存、DX12 后端支持、GPU 原语新增、C2f GPU 化、反向设备感知路径、静默回退可见化。各子项对应 CONTEXT.md 里程碑与 CHANGELOG 版本。

### 17.1 显存监控 + GL 错误捕获链路 + batch=16 大图复现（2026-09-11，v1.14.19）

**提交**：670280bd

**显存监控**：
- `compute_context` 新增 `query_vram(vram_info&)` 经 `gl_vram_monitor` 查询（GL_NVX_gpu_memory_info → DXGI 回退 → 不可用返回 false）；DX12 真实查询挂起，当前返回不可用
- 实现位于 GPU 专属编译单元 `compute_context_vram.cpp`（仅该 TU 引入重量级 GL 头，避免 CPU 侧被拖入 GL 依赖）
- `shutdown()` 转发 `release_vram_monitor()` 释放监控器

**大缓冲可观测**：
- `create_gpu_buffer` ≥64MB 分配以 `_log` 级写盘记录大小+显存水位
- 分配失败以 `_war` 输出请求大小+水位

**RHI GL 错误捕获链路**：
- `gl_command` dispatch 前后 `glGetError` 错误转译（错误路径附带各维 `GL_MAX_COMPUTE_WORK_GROUP_COUNT` 诊断）
- `gl_descriptor_set` 绑定前置校验
- 经 `take_last_error()` 传播至 dispatcher 的 `result.error_message`

**回归测试 `yolo_first_layer_batch16_tile`**：B=16 640×640 S=2 conv GEMM，核显 GPU 前向成功 + CPU 抽样对拍一致，确认 batch=16 大图崩溃已由切分保护修复

### 17.2 GPU 大图切分保护——设备限制感知（2026-09-11，v1.14.18）

**提交**：d4c5fe7a

**RHI `device_info` 扩展**：
- 新增 `max_compute_work_group_count[3]` / `max_storage_buffer_size`
- GL 后端真实查询（`GL_MAX_COMPUTE_WORK_GROUP_COUNT` / `GL_MAX_SHADER_STORAGE_BLOCK_SIZE`）
- DX12 填保守默认（真实查询挂起）

**compute_context 缓存设备限制**：
- 新增 `device_limits()` / `max_tile_elements()`（SSBO 上限换算，16M 兜底）

**conv2d GEMM 路径大图保护**：
- col 缓冲从全量 `R*S_total` 改为单 tile 复用分配
- 切分预算按设备限制推导（不再硬编码）
- dispatch 组数按 `max_compute_work_group_count` 夹紧
- im2col/GEMM shader col 索引改块内局部 stride
- `CompositeOperator::subs_` 放宽为 protected（供复合算子子链 GPU 委托访问）

### 17.3 conv2d backward P1 修复 + P0 critical fixes（2026-09-12，v1.14.19 续）

**提交**：c4dc8192（P1）、9673aa71（P0）

**P1 fixes**（c4dc8192）：
- H4：GPU weight cache reuse（conv2d backward 权重缓存复用，避免重复下载）
- H5：CPU temp buffer pooling（conv2d backward 临时缓冲池化）

**P0 critical fixes**（9673aa71）：
- `vram_mon_` 内存泄漏修复
- `TensorRouter` double-copy 修复
- DX12 VRAM query 挂起修复（返回不可用而非崩溃）

### 17.4 DX12 后端算子支持 + HLSL shader cbuffer 约束修复（2026-09-12~13）

**提交**：62f8ca73、e5a32440、892eba3f

**HLSL cbuffer DX12 compliance**（e5a32440）：
- 所有 HLSL `cbuffer` 加 `register(b0)` 声明
- 16 字节对齐 padding（`float` 补至 `float4` 边界）
- meaningful names（`push_constant_1_1` → `batch_size` 等）

**DX12 后端算子支持**（62f8ca73）：
- `gpu_backward_dispatcher` batched 反向 3 处 `get_conv2d_backward_*_shader()` 补传 `backend_type_`（修复默认回落 opengl 导致 X3000）
- DX12 HLSL conv2d backward shader 补齐（grad_input/grad_weights/grad_bias）

**DX12 GPU/CPU benchmark test**（892eba3f）：
- 新增 `test_gpu_cpu_benchmark_dx12`（T6），训练+推理双端 DX12 vs CPU 对拍

### 17.5 GPU 原语新增（2026-09-13）

**提交**：4a341c37、a0f27622、10484d87、a852fd6a、59cc1dad、85352866

**`_channel_slice` GPU 原语**（4a341c37 + a0f27622 + 10484d87 + 85352866）：
- 通道区间拷贝，区间外置零；`set_slice(src_off, dst_off, count)` 配置
- `forward_device` 整缓冲覆盖 + `copy_into_gpu` 部分写路径（`k_channel_slice_into_*`）
- 修复：整缓冲覆盖(C1)/梯度宽度(I2)/不可达 setup(I3)
- DX12(HLSL) 确定性整缓冲覆盖 + M1 降级回归用例

**`_elementwise_add` GPU 原语**（a852fd6a + 59cc1dad）：
- `out = a + b`，结果非有限（NaN/±inf）时置 0
- 恰好 2 输入的多输入契约（`forward_multi`/`backward_multi`）
- 静态助手 `add_gpu` 供 `DAGTrainer` 直接做 GPU 梯度累加
- 毒值用例补越界写盲区(I1) + 单输入设备入口硬失败(I2) + sanitize 措辞修正(I3)

### 17.6 GpuOperator::backward_gpu_tensor + conv2d/bn/silu GPU 张量反向（2026-09-13）

**提交**：f21c3057、fa6fdaab、4533b7d8

**`backward_gpu_tensor` 新增接口**（f21c3057）：
- GPU 张量进、GPU 张量出，梯度不出 GPU；参数梯度仍由各子算子核内下载并累积到 `Parameter`
- 已实现：conv2d / batch_norm / silu

**修复轮**（fa6fdaab、4533b7d8）：
- silu 缓存一致性/尺寸守卫 + 测试长度断言
- GPU 张量反向补齐形状交叉校验(I2)/conv2d 驻留缓存守卫(I1)/silu 契约校验(I3) + stride>1 用例(I4)

### 17.7 C2f GPU 前向 + 反向 + 反向设备感知路径（2026-09-13~15，v1.14.24）

**提交**：e116b226、0ed5bab8、da703e8a、628f025e、d8d9c22b、934289ab

**C2f GPU 驻留前向**（e116b226）：
- `C2fOperator` 改为 `CompositeOperator + gpu::GpuOperator` 多继承
- 全链子算子委托：cv1 → chunk → bottleneck → cat → cv2

**C2f GPU 反向全张量编排**（628f025e）：
- grad 拆分与回填（`_channel_slice`）
- 分支累加（`_elementwise_add`）
- 最终 sanitize（NaN/inf 置零）
- 全程不出 GPU

**反向设备感知路径**（934289ab）：
- `DAGTrainer::backward_once` 新增 GPU 常驻反向路径
- 上游梯度优先复用 GPU 数据零传输 → GPU 侧缺失则本层自上传一次 → 两侧皆无则落到既有 CPU 路径
- `TensorRouter` 单一权威：`store_compute` 配 `erase_cpu`（让 CPU 侧失效），否则残留旧值被 `get_as_cpu` 优先命中 ⇒ 静默丢梯度
- `use_gpu == false` 时整段不执行（纯 CPU 训练逐位不变）

**C2f GPU 反向复审修复轮**（d8d9c22b）：
- 生产配置门禁 + 反例实验 + 回归
- `test_gpu_c2f` 由 12 → 22 用例（含 DX12/HLSL 夹具、fan-out DAG 运行时计数门）

### 17.8 静默回退可见化（2026-09-15，v1.14.24）

**提交**：4916ebd4

**新增 `compute/gpu_path_telemetry.{h,cpp}`**：
- 按 (算子, 类别) 去重、首次 `_war` 打印 + 其后仅在 2 的幂提示（对数级日志）
- 埋点 5 类：conv2d/batch_norm/silu 的 `forward_device` 失败回落、C2fOperator 内部的 `if (!want_gpu)` 回退、框架层 6 处
- 控制流零改动，计数可被测试断言

### 17.9 验证汇总

| 测试 | 用例数 | 验证内容 |
|------|--------|---------|
| `test_gpu_cpu_benchmark_dx12` | 2 | CPU vs DX12 训练+推理基准 |
| `test_gpu_c2f` | 22 | C2f GPU 前向/反向（GL+DX12） + 原语 + 单一权威 + fan-out DAG 门禁 + 回退可见化台账 |
| `test_gpu_conv2d_gemm` | 6 | GEMM 正确性 + 大图切分保护 |
| `test_gpu_conv2d_benchmark` | 9 | GEMM 性能基准 |
| `test_gpu_batch_norm_inference` | 3 | BN 推理态 GPU vs CPU |
| `test_gpu_pooling_general` | 16 | 通用池化多尺寸 |
| `test_gpu_pooling_backward` | 12 | 池化 backward 梯度 |
| `test_gpu_batch_recording` | 7 | GL batch 录制各种场景 |
| `test_gpu_backward_routing` | 6+ | 所有算子 backward GPU 路径 |
| `test_gpu_training_e2e` | 1 | 端到端训练 loss 收敛 |

**GL benchmark A/B**：GPU 真实 dispatch `11190 → 20910`（+87%）；CPU 30 轮 loss `22.8506 → 14.2169` 与改动前逐位相同（CPU 路径零回归）。

### 17.10 本轮发现的既有缺陷（详见 CONTEXT.md）

1. ✅ **已修（P0，2026-09-16，实现提交 `3d451ede`）** —— `Optimizer::add_parameters` 每次调用都 `params_.clear()/state_.clear()`，而 `DAGTrainer` 在算子上循环调用 ⇒ 只有拓扑序末位算子的参数被更新
   - **根因 / 修法**：`add_parameters` 首行的 `clear()` 与「在算子上**循环调用**」的调用形态冲突（`dag_trainer.cpp:301-302`、旧 `Trainer` 同形态 `trainer.cpp:169-175`）⇒ 改为**累加注册**语义（删 2 行 `clear()`，把「可多次调用、既有登记不清空」写进 `optimizer.h` 契约），两个调用点**零改动**即被一并修好；**未**新增 `reset_parameters()`（`grep -rn "add_parameters" src include tests` 复核无调用方依赖清空语义 ⇒ YAGNI）
   - **验收（原判据已证伪，已换两条）**：原判据「`test_gpu_training_e2e`（dense→relu）50 轮 loss 逐位不变」**不成立** —— 该图链实为 `dense1→relu1→dense2`（拓扑末位是带参的 `dense2`）⇒ 修复前后 loss 本就在动，**零区分力**；改用 ① **算子级直接断言**（`test_optimizer` 新增用例：同一 `Optimizer` 两次 `add_parameters` ⇒ 两个参数都更新）、② **无参末端图的端到端旁证**（`test_dag_trainer` 新增用例：纯 CPU `dense1→relu1`，修复前 loss 与权重**双逐位不变**）。实测 `test_optimizer` **9/9**、`test_dag_trainer` **6/6**、`test_gpu_c2f` **22/22**（loss 轨迹 `max_diff = 1.49012e-08`）、`test_gpu_cpu_benchmark` / `_dx12` 各 2/2
   - **副作用三件套（作用域由「末位算子」扩到「全部参数」）**：`max_grad_norm`（裁剪比例改由**全网**梯度范数计算）、`weight_decay` 覆盖面、Adam/AdamW 的 `st.t`/`m`/`v`；⚠️ 其中「`max_grad_norm` 此前几乎不触发」属**未验证推断**（未实测旧口径下末位算子自身的梯度范数）⇒ 不得写成已证事实
   - **基线移动**：`test_gpu_training_e2e` `0.247555 → 0.00450787` 变为 `0.247555 → 0.00451149`；三后端 benchmark 末轮 CPU `14.4215` / GL `13.8194` / DX12 `15.1286`（改前 4 位小数三后端同为 `14.2169`）⇒ 旧数值与「三后端同值」旁证一并失效
2. ✅ **已修（1.14.27，实现提交 `382782b9` + 修复轮 `fb58228f`/`71ad9837`）** —— Concat 全 GPU 输入时前向静默错值（旧 `concat_shader.h:74`/`:156`，实测 `max_diff=105`）
   - **根因（两处）**：① 写侧按「每输入一段连续 `gid`」枚举 ⇒ 等价布局 `[i][p][c_i][s]`，而 CPU 参考是 `[p][c][s]` ⇒ `prefix > 1` 时后段**从未写入**；② 读侧 `row * prefix + col`（⚠️ 旧记的「应为 `row * suffix + col`」**仅 `prefix == 1` 时成立**）。
   - **修法**：按 CPU 语义重写 GLSL/HLSL 两份 kernel（`src = (p*ds_i + (c-cum_i))*suffix + s`）；修复轮补：宿主 `dim_sizes` 不自洽收敛到**单一 CPU 回退出口**（旧 `all_gpu = false; break;` 是门禁后的死赋值 ⇒ 输入被**静默丢弃**）、push constant `[2]` 改放 `total_dim`、GL/HLSL 变体拆名（缓存键只认 `name`）；另启用 3 个空转用例并硬化 6 处盲断言。
   - **验收**：`test_gpu_concat_layout` **14/14**（11 → 14，含 3 输入全 GPU + DX12/HLSL 真跑）、`test_gpu_c2f` 22/22、两 benchmark 各 2/2、`test_gpu_training_e2e` 1/1（`0.00451149`）、`test_dag_trainer` 6/6。**基线移动**：GL `13.8194 → 14.7069`、DX12 `15.1286 → 15.2509`（CPU `14.4215` 不变）—— GL 改前的「更低」是静默错值下的假象。**可复现证据只用** `first_mismatch`（36/36/3/1）与 `prefix == 1` 的 `max_diff = 105`。 〔**1.14.32 括号补正**：该「已修」只覆盖**写侧枚举**与**读侧索引**（外加宿主 `dim_sizes` 不自洽收敛到单一回退出口）；同族的**另外两扇门** —— 「**非拼接维度不一致**」与「**形状×元素数不一致**」—— 由 P2b 守卫于 **1.14.32** 关闭（落在 `ConcatOperator::forward_multi_device` 的 `dim_sizes` 收集循环内，与「非全 GPU」共用**唯一** `cpu_fallback` 出口），属 **guard-only（防护性）**：**未找到** shape↔count 不一致的生产者，**不得**写成已证缺陷。`test_gpu_concat_layout` 用例数 14 → 15 → **16**（新增 2 条 GL 用例），本条的数值结论与基线不变。详见 CHANGELOG `[1.14.32]` 与计划文件「P2b 复审收尾实况」。〕
3. ✅ **已修（1.14.31，实现提交 `64e79ad0`）** —— **BatchNorm 训练态 GPU 前向不清自身 CPU 反向缓存 ⇒ 第 2 个 batch 起静默陈旧梯度**（本轮 Task 4 收尾时实测发现，登记于计划台账代号 P2）
   - **根因**：训练态 BN 的 GPU 前向是**唯一**「不写自身 CPU 反向缓存」的前向形态（有意避免批量录制批内强制 GPU→CPU 同步），而 `sync_cpu_backward_cache_from_gpu()` 的快速路径与 `backward()` 的惰性取回入口**都以「`cached_xhat_` 非空」早退** ⇒ 判据退化为**一次性闩锁** ⇒ 第 2 个 batch 沿用第 1 个 batch **输入**的 x̂/inv_std/统计量对本轮 dy 求导（正向输出仍对，缺陷只在「GPU 前向 → 回退 CPU 反向」这条链上；C2f 内部 BN 的 `sync + CPU backward` 回退**就是生产路径**）。
   - **修法**：训练态 `forward_gpu_impl` 在**两次 dispatch 都成功后**清空 `cached_xhat_`/`cached_inv_std_`/`cached_batch_mean_`/`cached_batch_var_`（失败路径不清——失败会回退 CPU 前向，保留上一轮缓存才可用）；**只失效 CPU 缓存、不动 `gpu_*` 驻留缓冲**（`resident_ok` 判定不读 CPU 缓存）⇒ GPU 反向链零传输复用不受影响。
   - **验收**：`test_gpu_batch_norm.cpp` 新增 GL/DX12「同一实例两轮**不同输入**」用例（含「两轮参考组数值必须不同」元断言）+ `test_gpu_c2f.cpp` 两轮用例第 2 轮输入换 seed；**修复前红** `0.799752` / `0.787148`（阈值 `1e-3f`），**反例实验**恰好这 3 条红、其余 24 条绿；实测 `test_gpu_batch_norm` **5/5**、`test_gpu_c2f` 22/22、`test_dag_trainer` 6/6、`test_optimizer` 9/9、`test_gpu_training_e2e` 1/1；**未移动任何数值基线**（逐位相同：`0.247555 → 0.00451149`、末轮 CPU `14.4215` / GL `14.7069` / DX12 `15.2509`、dispatch `20910`）。
   - **残留（未修，已登记）**：**I-2【Important】** `gpu_bwd_buffers_valid_` **只置真、从无复位**（唯一赋值点 `batch_norm_operator.cpp:471`）= P2 的**镜像**（CPU 前向不失效 GPU 驻留缓冲），可达性为「**有限核实、未做运行时复现**」的**推断**；**M-4** 无 DX12 设备时新用例（及同文件 GL 用例）是「恒真空跑 PASS」而非 SKIP（`debug::test` 无 SKIP 状态）；**M-5** 窄场景语义由「陈旧缓存形状匹配 ⇒ success（错值）」变为「`cached_xhat_` 空 ⇒ `backward()` 形状校验失败」+ 下游 `_war`/`continue` 静默丢弃 — **方向正确但属行为迁移**。实施细节与完整证据见 `docs/compose/plans/2026-09-13-c2f-gpu-forward-backward.md` 的「P2 实施实况」/「P2 质量门修复轮实况」。

---

## 十八、神经网络分支架构审查：当前状态与下一步目标（2026-09-15）

> **审查范围**：仅 `AI/neural_network/` 分支（旧 `AI/network/` 已停止维护）。
> **审查结论**：当前定位为**单任务 CNN DAG 训练框架**，MoE、多任务学习、完整混合架构均未开始建设。

### 18.1 当前架构状态

| 维度 | 完善度 | 说明 |
|------|--------|------|
| DAG 算子图构建 | 完善 | `DAGBuilder` + Kahn 拓扑排序 + 自动 `conv_bn_silu` 融合 pass |
| 算子注册表 + 工厂 | 完善 | `OperatorRegistry` / `LossRegistry` / `OptimizerRegistry` / `AssignerRegistry` / `DatasetRegistry`，插件化架构 |
| CompositeOperator 复合算子 | 完善 | 子链管理 + 递归参数收集，C2f/SPPF/ConvBnSiLU/DetectHead 均基于此 |
| GPU/CPU 混合数据流 | 完善 | `TensorRouter` 单一权威原则 + `ComputeOutput` 双通道（CPU Tensor + GPU 缓冲） |
| GPU 常驻前向/反向 | 完善 | Conv2d/BN/SiLU/C2f/SPPF/Concat/ElementwiseAdd/ChannelSlice 均有 `backward_gpu_tensor` |
| 训练流水线 | 完善 | `DAGTrainer` build→run→evaluate 全链路，含 GPU 设备感知反向路径 |
| 静默回退可见化 | 完善 | `gpu_path_telemetry` 按 (算子, 类别) 去重、对数级日志 |
| 布局抽象 + 适配器 | 骨架就位 | `LayoutKind::image`/`sequence` + `LayoutAdaptorOperator`（image↔sequence 双向，含 GPU shader） |
| Attention 算子 | CPU only | `AttentionOperator` 多头自注意力，`supports_gpu()` 返回 false |

**已注册的 19 个算子**：`conv2d`, `dense`, `relu`, `sigmoid`, `silu`, `leaky_relu`, `max_pool2d`, `avg_pool2d`, `batch_norm`, `upsample`, `concat`, `composite`, `c2f`, `sppf`, `detect_head`, `conv_bn_silu`, `attention`, `_layout_adaptor_*`, `_channel_slice`, `_elementwise_add`。

### 18.2 缺失项审查

#### MoE（Mixture of Experts）— 0%

| 缺失项 | 说明 |
|--------|------|
| Expert 算子 | 不存在。无任何可独立前向/反向的「专家子网络」算子 |
| Gating Network / Router | 不存在。无门控网络学习路由权重 |
| Top-K Expert 选择 | 不存在。无稀疏激活机制 |
| Load Balancing Loss | 不存在。无专家负载均衡损失 |
| Token-Choice / Expert-Choice | 不存在。无路由策略 |
| Shared Expert | 不存在 |
| 任何含 `moe`/`expert`/`gate`/`router` 的文件 | 全项目零匹配 |

#### 多任务学习（Multi-Task Learning）— 0%

| 缺失项 | 说明 |
|--------|------|
| 多损失函数 | `NetworkConfig` 只含单个 `LossConfig loss`，无 `losses[]` 列表 |
| 辅助损失 / 深度监督 | 不存在。无 auxiliary head / deep supervision 机制 |
| 任务权重调度 | 不存在。无 `task_weight` / `loss_weight` 配置 |
| 共享骨干 + 任务特定分支 | 不存在。无 `shared_backbone` / `task_head` 概念 |
| 多梯度回传 | `DAGTrainer::run()` 只有一次 loss 计算 + 一次反向传播 |

#### 混合架构（CNN + Transformer）— ~25%

| 已有 | 缺失 |
|------|------|
| `LayoutKind::image`/`sequence` 布局枚举 | `LayerNorm` / `RMSNorm` 算子（Transformer 必需） |
| `LayoutAdaptorOperator`（image↔sequence） | `FeedForward`（FFN）算子 |
| `LayoutAdaptorOperator` GPU shader | `PositionalEncoding` / RoPE 算子 |
| `check_layout()` 运行期布局断言 | `Dropout` 算子（未注册到 builtin_registry） |
| DAGBuilder 自动插入适配器 | `ResidualConnection`（Add + Norm 融合模式） |
| — | `TransformerBlock` / `Encoder` / `Decoder` 复合算子 |
| — | `AttentionOperator` GPU 实现（当前 CPU only） |
| — | 混合管线端到端测试 |
| — | 混合管线配置示例与文档 |

**理论上可通过** `conv2d → ... → _layout_adaptor_image_to_seq → attention → _layout_adaptor_seq_to_image → conv2d` **构建混合管线**，但缺少上述组件使其不具备实际可用性。

### 18.3 下一步目标与优先级

```
优先级：混合架构 > 多任务学习 > MoE
```

| 阶段 | 目标 | 前置依赖 | 预估工作量 |
|------|------|----------|-----------|
| **P1：混合架构完善** | 补齐 Transformer 标准组件（LayerNorm / FFN / PE / Dropout），实现 Attention GPU 路径，提供混合管线配置示例与测试 | 无 | 大 |
| **P2：多任务学习** | 扩展 `NetworkConfig` 支持多 loss + 多 head + 任务权重；`DAGTrainer` 支持多梯度回传 + 辅助监督点 | P1（混合架构提供更灵活的网络拓扑） | 中 |
| **P3：MoE 架构** | 实现 Expert / Gating / Top-K 选择 / Load Balancing Loss；扩展 `CompositeOperator` 支持条件稀疏分支 | P2（多任务框架提供多 loss 累加基础） | 大 |

#### P1 详细子任务（混合架构）

1. **Transformer 基础组件算子化**
   - `LayerNormOperator`（注册为 `layer_norm`，image + sequence 双布局）
   - `FeedForwardOperator`（两层 MLP + 激活，注册为 `feed_forward`）
   - `DropoutOperator`（注册为 `dropout`，训练态随机丢弃）
   - `PositionalEncodingOperator`（可学习 PE 或 Sinusoidal，注册为 `positional_encoding`）
   - `ResidualAddOperator`（Add + 可选 Norm 融合，注册为 `residual_add`）

2. **Transformer Block 复合算子**
   - `TransformerBlockOperator`：继承 `CompositeOperator`，内部子链 `LayerNorm → Attention → ResidualAdd → LayerNorm → FFN → ResidualAdd`
   - 经注册表注册，支持 config 驱动

3. **Attention GPU 加速**
   - `AttentionOperator` 实现 `supports_gpu()` + `forward_device()` + `backward_gpu_tensor()`
   - QKV 投影 + Softmax + 输出投影的 GPU shader

4. **混合管线验证**
   - 提供 CNN→Transformer→CNN 的 YAML/JSON 配置示例
   - 端到端训练测试（混合管线 + loss 收敛验证）
   - 文档：混合架构配置指南

#### P2 详细子任务（多任务学习）

1. **配置层扩展**
   - `NetworkConfig` 新增 `losses[]`（多损失函数列表）+ `task_heads[]`（任务头映射）
   - 新增 `loss_weight` / `task_weight` 字段

2. **训练器扩展**
   - `DAGTrainer` 支持多 loss 累加 + 加权反向传播
   - 支持辅助监督点（在 DAG 中间节点插入 task head）
   - 支持任务特定的指标收集

3. **多任务头算子**
   - `MultiTaskHeadOperator`：共享输入 + 多个任务特定输出分支
   - 每个分支可独立配置损失函数和权重

#### P3 详细子任务（MoE）

1. **Expert / Gating 算子**
   - `ExpertOperator`：可复用的专家子网络（内部为 CompositeOperator）
   - `GatingNetworkOperator`：输入 → softmax → Top-K 选择权重
   - `MoERouterOperator`：根据 gating 权重分发 token 到选中的 Expert

2. **MoE 层复合算子**
   - `MoELayerOperator`：Gating + N 个 Expert + 合并输出
   - `TopKRouterOperator`：Token-Choice 或 Expert-Choice 路由策略

3. **Load Balancing**
   - `load_balancing_loss`：专家负载均衡辅助损失（注册到 `LossRegistry`）
   - 扩展 `NetworkConfig` 支持辅助损失配置

### 18.4 架构依赖关系图

```
P1 混合架构（CNN+Transformer）
  ├── LayerNorm / FFN / PE / Dropout 算子
  ├── TransformerBlock 复合算子
  ├── Attention GPU 加速
  └── 混合管线配置 + 测试
        │
        ▼
P2 多任务学习
  ├── NetworkConfig 多 loss / 多 head
  ├── DAGTrainer 多梯度回传
  └── MultiTaskHead 算子
        │
        ▼
P3 MoE 架构
  ├── Expert / Gating / Router 算子
  ├── MoELayer 复合算子
  └── Load Balancing Loss
```

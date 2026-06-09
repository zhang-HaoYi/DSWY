# GGUF 兼容层推进方案

## 一、核心层重构（已完成 ✅）

### 1.1 量化组件 → `core/quantization.h`

**功能**：
- 定义量化类型枚举（F32, F16, Q4_0, Q4_1, Q8_0）
- 提供量化/反量化接口
- 支持 GGML 量化格式
- 为 GPU 加速提供基础

**设计原则**：
- 通用性高，可用于任何神经网络模型
- 不依赖特定格式（GGUF、ONNX 等）
- 支持 CPU 和 GPU 后端

### 1.2 张量基础结构 → `core/tensor.h`

**功能**：
- 张量维度信息（`tensor_shape`）
- 张量信息结构（`tensor_info`）
- 张量数据容器（`tensor_data`）
- 张量操作（reshape、transpose、slice）
- 数学运算（加减乘、点积、矩阵乘法）

**设计原则**：
- 通用张量表示，支持任意维度
- 内存管理（CPU/GPU）
- 类型安全

### 1.3 模型元数据 → `core/model_metadata.h`

**功能**：
- 模型基本信息（名称、版本、架构）
- 网络结构信息（层大小、参数数量）
- 训练信息（轮数、优化器）
- 元数据键值存储
- 模型元数据构建器

**设计原则**：
- 通用模型描述，支持多种架构
- 可扩展的元数据系统
- 类型安全的值访问

### 1.4 二进制解析工具 → `core/binary_parser.h`

**功能**：
- 二进制文件读取器（`binary_reader`）
- 二进制文件写入器（`binary_writer`）
- 对齐和填充处理
- 错误处理

**设计原则**：
- 通用二进制 I/O，可用于任何格式
- 支持大文件处理
- 类型安全的读写操作

---

## 二、GGUF 兼容层重构（已完成 ✅）

### 2.1 GGUF 量化 → `gguf_quant.h`

**重构内容**：
- 映射到核心层 `core::quantization_type`
- 保留向后兼容的类型别名
- 使用核心层的反量化函数

### 2.2 GGUF 解析器 → `gguf_parser.h`

**重构内容**：
- 引入核心层组件（tensor.h, model_metadata.h, binary_parser.h）
- `gguf_tensor_info` 映射到 `core::tensor_info`
- 保留向后兼容的接口
- 添加转换方法 `to_core_tensor_info()`

### 2.3 GGUF GPU 后端 → `gguf_gpu_backend.h`（新增）

**功能**：
- GGUF GPU 后端管理器
- 量化类型的 GPU 反量化
- 张量数据 GPU 上传/下载
- CPU/GPU 自动回退机制
- 张量缓存管理

**设计**：
- 继承兼容层 GPU 后端（`compatible_gpu_backend.h`）
- 支持 GGUF 特有的量化格式
- 性能统计和监控

### 2.4 GGUF 推理接口 → `gguf_inference.h`（新增）

**功能**：
- GGUF 模型加载
- 文本生成推理
- 多轮对话
- 嵌入向量提取
- GPU/CPU 自动选择

**设计**：
- 与 `AI::network` 黑盒调用类集成
- 支持流式生成（未来）
- 上下文管理

---

## 三、GPU 后端适配方案

### 3.1 分层架构

```
┌─────────────────────────────────────────┐
│         GGUF 模型推理接口                │
│    (gguf_inference.h)                   │
└──────────────┬──────────────────────────┘
               │
┌──────────────▼──────────────────────────┐
│      GGUF GPU 后端管理器                 │
│  (gguf_gpu_backend.h)                   │
│  - 量化类型 GPU 反量化                   │
│  - 张量数据 GPU 上传/下载                │
│  - CPU/GPU 自动回退                     │
└──────────────┬──────────────────────────┘
               │
┌──────────────▼──────────────────────────┐
│    兼容层 GPU 后端                       │
│  (compatible_gpu_backend.h)             │
└──────────────┬──────────────────────────┘
               │
┌──────────────▼──────────────────────────┐
│    通用 GPU 后端                         │
│  (gpu_backend.h)                        │
└─────────────────────────────────────────┘
```

### 3.2 GPU 反量化实现

**当前状态**：
- CPU 反量化已实现（`core::dequantize_to_f32`）
- GPU 反量化为 CPU 回退（待实现着色器）

**待实现**：
- Q4_0 GPU 反量化着色器
- Q4_1 GPU 反量化着色器
- Q8_0 GPU 反量化着色器
- F16 → F32 GPU 转换着色器

### 3.3 GPU 后端选择策略

**优先级**（平台相关）：
- Windows: DX12 > OpenGL
- Linux: Vulkan > OpenGL
- macOS: Metal > OpenGL

**自动选择流程**：
1. 检查平台优先级
2. 检测后端可用性
3. 选择最佳后端
4. GPU 不可用时回退 CPU

---

## 四、集成到 ai_cli

### 4.1 infer 命令扩展

**新增推理类型**：
```bash
# GGUF 模型推理
ai_cli infer --type gguf --model ./model.gguf --input "你好"
```

**推理优先级**：
1. 原生网络（`.bin` / `.json`）
2. GGUF 模型（`.gguf`）
3. YOLOv8（AI 模块优先）
4. ONNX Runtime 回退

### 4.2 chat 命令扩展

**本地模型支持**：
```bash
# 本地 GGUF 模型对话
ai_cli chat --local --model ./qwen.gguf --stream
```

---

## 五、阻断性问题记录

### 5.1 GGUF 推理运行时（待实现）

- **优先级**: P3
- **描述**: GGUF 模型推理需要完整的推理运行时
- **影响命令**: `ai_cli infer --type gguf`, `ai_cli chat --local`
- **根因**: 需要实现：
  - Tokenizer（分词器）
  - Transformer 前向传播
  - 采样算法（Top-K, Top-P, Temperature）
  - KV Cache 管理
- **状态**: 待开发 🔜
- **依赖**:
  - GGUF 解析器（已完成 ✅）
  - GGUF GPU 后端（已完成 ✅）
  - 推理运行时（待实现）

### 5.2 GPU 反量化着色器（待实现）

- **优先级**: P2
- **描述**: GGUF 量化类型的 GPU 反量化着色器
- **影响**: GPU 推理性能
- **根因**: 需要实现 GPU 着色器：
  - Q4_0 反量化着色器
  - Q4_1 反量化着色器
  - Q8_0 反量化着色器
  - F16 → F32 转换着色器
- **状态**: 待开发 🔜
- **替代方案**: CPU 反量化（已实现）

---

## 六、实现优先级

### P0 - 核心层重构（已完成 ✅）

| 任务 | 状态 |
|------|------|
| 量化组件移至核心层 | ✅ |
| 张量基础结构 | ✅ |
| 模型元数据 | ✅ |
| 二进制解析工具 | ✅ |

### P1 - GGUF 兼容层重构（已完成 ✅）

| 任务 | 状态 |
|------|------|
| GGUF 量化映射到核心层 | ✅ |
| GGUF 解析器使用核心层 | ✅ |
| GGUF GPU 后端 | ✅ |
| GGUF 推理接口 | ✅ |

### P2 - GPU 加速（部分完成）

| 任务 | 状态 |
|------|------|
| CPU 反量化 | ✅ |
| GPU 反量化着色器 | ❌ 待实现 |
| GPU 张量缓存 | ✅ |

### P3 - 推理运行时（待开发）

| 任务 | 状态 |
|------|------|
| Tokenizer | ❌ |
| Transformer 推理 | ❌ |
| 采样算法 | ❌ |
| KV Cache | ❌ |

### P4 - ai_cli 集成（待开发）

| 任务 | 状态 |
|------|------|
| infer 命令扩展 | ❌ |
| chat 命令扩展 | ❌ |

---

## 七、文件结构

```
include/AI/network/
├── core/                          # 核心层（通用组件）
│   ├── quantization.h             # 量化组件 ✅
│   ├── tensor.h                   # 张量基础结构 ✅
│   ├── model_metadata.h           # 模型元数据 ✅
│   └── binary_parser.h            # 二进制解析工具 ✅
│
└── Compatible/
    └── gguf/                      # GGUF 兼容层
        ├── gguf_quant.h           # GGUF 量化（映射到核心层）✅
        ├── gguf_parser.h          # GGUF 解析器 ✅
        ├── gguf_gpu_backend.h     # GGUF GPU 后端 ✅
        └── gguf_inference.h       # GGUF 推理接口 ✅
```

---

## 八、下一步计划

1. **实现 GPU 反量化着色器**（P2）
   - Q4_0 / Q4_1 / Q8_0 反量化着色器
   - F16 → F32 转换着色器
   - 性能测试

2. **实现推理运行时**（P3）
   - Tokenizer 集成
   - Transformer 前向传播
   - 采样算法
   - KV Cache 管理

3. **集成到 ai_cli**（P4）
   - infer 命令扩展
   - chat 命令扩展
   - 测试验证

4. **文档更新**
   - 更新 README
   - 更新阻断性问题记录
   - 添加使用示例

---

## 九、注意事项

1. **核心层优先**：通用性高的组件优先加入核心层
2. **向后兼容**：保留旧接口，添加转换方法
3. **GPU 回退**：GPU 不可用时自动回退 CPU
4. **性能监控**：添加性能统计和日志
5. **阻断记录**：遇到阻断性问题立即记录到 `docs/ai_cli_blocking_阻断性问题.md`

---

更新时间：2026-06-06

# ai模块示例程序 ai\_cli 阻断性问题记录

## 记录机制

遇到阻断性问题时：

1. 在此文档记录
2. 代码中添加 `TODO` 注释
3. 跳过该功能或停止开发

***

## 已知阻断点

### 1. YOLOv8 训练（阻断）

- **优先级**: P3
- **描述**: YOLOv8 训练需要完整的反向传播实现
- **影响命令**: `ai_cli train --type yolov8`
- **根因**: `AI::network::compatible::yolov8` 兼容层当前仅支持前向传播（算子评估/层测试/NMS），未实现 C2f、SPPF、Detect 等层的梯度计算
- **状态**: 阻断 ⛔
- **替代方案**:
  - 使用原生网络训练: `ai_cli train --type mlp --dataset xor`
  - 使用 ONNX Runtime 推理: `ai_cli infer --type yolov8 --backend onnx`
- **相关代码**:
  - `commands/train_cmd.h` — `run_yolov8_train()` 函数
  - `AI/network/Compatible/yolov8/` — 兼容层各组件

### 2. GGUF 支持（待开发）

- **优先级**: 低优先级，当前重心不在此处
- **描述**: GGUF 格式模型加载与推理支持
- **影响命令**: `ai_cli chat --local --model ./qwen.gguf`
- **根因**: 需要实现 GGUF 格式解析器（kv 存储/张量加载）和推理运行时集成
- **状态**: 待开发 🔜
- **依赖**:
  - GGUF 格式规范解析
  - 模型量化格式支持（Q4\_0, Q4\_1, Q8\_0 等）
  - 与 `AI::network` 推理引擎集成

### 3. Vulkan 后端（待开发）

- **优先级**: 最低，当前不需要，保留状态
- **描述**: Vulkan GPU 计算后端
- **影响命令**: `ai_cli train --device gpu:vulkan`, `ai_cli image upscale --gpu vulkan`
- **根因**: 需要实现完整的 Vulkan RHI 后端（设备初始化/着色器编译/管线管理/资源管理）
- **状态**: 待开发 🔜
- **替代方案**:
  - Windows: DX12 后端（可用）
  - 跨平台: OpenGL 后端（可用）

### 4. AI 模块 YOLOv8 推理接口（部分阻断）

- **优先级**: P2
- **描述**: AI 兼容层 YOLOv8 推理接口待完善
- **影响命令**: `ai_cli infer --type yolov8`（AI 模块优先模式）
- **根因**: `yolov8_model` 的推理接口 (`model.inference(img_path)`) 尚未实现
- **状态**: 部分阻断 ⚠️
- **替代方案**: 使用 ONNX Runtime 后端: `ai_cli infer --type yolov8 --backend onnx`
- **相关代码**: `commands/infer_cmd.h` — `run_ai_yolov8_infer()`

***

## 更新时间线

| 日期         | 更新内容           |
| ---------- | -------------- |
| 2026-06-06 | 初始创建，记录 P3 阻断点 |
| 2026-06-06 | 编译验证通过，P2 子命令构建成功 |


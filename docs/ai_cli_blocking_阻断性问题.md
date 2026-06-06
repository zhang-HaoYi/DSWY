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

### 5. CV_frame 模块未集成到 ai_cli（阻断）

- **优先级**: P2
- **描述**: ai_cli 的 image 和 camera 子命令依赖 CV_frame 模块，但 CMakeLists.txt 中未链接 OpenCV
- **影响命令**:
  - `ai_cli image upscale` — 图像放大
  - `ai_cli image interpolate` — 帧插值
  - `ai_cli camera list` — 列出相机
  - `ai_cli camera capture` — 采集图像
  - `ai_cli camera stream` — 实时推理流
- **根因**: `examples/CMakeLists.txt` 中 ai_cli 仅链接 `mylib_AI` 和 `mylib_ai_network`，未链接 `OpenCV` 及 `mylib_CV_frame`/`mylib_cv_frame_gpu`
- **状态**: 阻断 ⛔
- **替代方案**:
  - 等待 ai_cli 的 CMake 配置补充 OpenCV 依赖
  - 使用独立 OpenCV 程序处理图像/相机功能
- **相关代码**: `examples/CMakeLists.txt` — ai_cli 目标配置
- **测试验证**: `ai_cli image upscale` 输出 "需要编译 CV_frame 模块 (需要 OpenCV)"

### 6. 原生网络训练收敛问题（部分阻断）

- **优先级**: P2
- **描述**: 原生网络训练使用 tanh 激活函数，输出层适合回归但二分类准确率低
- **影响命令**: `ai_cli train --dataset xor`
- **根因**: `train_mode.h` 和 `train_cmd.h` 中 `network::create("mlp").activation("tanh")` 固定使用 tanh，输出范围为 [-1, 1]，不适合二分类（需要 sigmoid 输出 [0, 1]）
- **状态**: 部分阻断 ⚠️
- **测试验证**:
  - 500 轮 adam: loss=0.535, XOR(0,0) 预测 1.0 (期望 0.0) ✗
  - 2000 轮 sgd: loss=0.470, XOR(0,0) 预测 -1.0 (期望 0.0) ✗
- **建议**: 为分类任务启用 sigmoid 输出层，或允许用户指定输出激活函数

### 7. model export 参数解析问题（Bug）

- **优先级**: P2
- **描述**: `model export` 的 `--format` 和 `--output` 参数与位置参数混用时解析异常
- **影响命令**: `ai_cli model export <path> --format json --output ./out.json`
- **根因**: `model_cmd.h` 中 argparse 解析 `remaining` 时，位置参数 `<path>` 与 `--format`/`--output` 混用，try/catch 静默吞异常导致回退默认值
- **状态**: Bug ⚠️
- **测试验证**: 指定 `--format json --output ./xor_exported.json`，实际输出为 `格式: native`，文件保存到 `xor_model_exported.bin`
- **建议**: 使用字符串解析手动提取 `<path>` 后再将剩余参数传给 argparse

### 8. train --help 未同步 P2 增强选项（Bug）

- **优先级**: P2
- **描述**: `ai_cli train --help` 显示的是旧版 v1 帮助（来自 `print_command_help`），未展示 P2 新增的 `--type`/`--config`/`--device` 等参数
- **影响命令**: `ai_cli train --help`
- **根因**: `main.cpp` 中 `print_command_help("train")` 写死了旧版帮助文本，未调用 P2 的 argparse 帮助
- **状态**: Bug ⚠️
- **测试验证**: `ai_cli train --help` 未显示 `--type`、`--config`、`--device` 等参数
- **建议**: 让 `print_command_help("train")` 委托给 P2 的 argparse parser 打印帮助

***

## 更新时间线

| 日期         | 更新内容           |
| ---------- | -------------- |
| 2026-06-06 | 初始创建，记录 P3 阻断点 |
| 2026-06-06 | 编译验证通过，P2 子命令构建成功 |
| 2026-06-06 | 全量测试完成，新增阻断点 5-8（CV_frame 集成/训练收敛/export 解析/train 帮助） |


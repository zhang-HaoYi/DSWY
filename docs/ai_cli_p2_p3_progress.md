# ai_cli P2/P3 推进记录

## 记录日期
2026-06-06

## P2 - 子命令增强（已完成）

### 创建 commands/train_cmd.h - 增强训练
- [x] 支持 `--type` 参数: mlp, cnn, yolov8, blackbox
- [x] 支持 `--config` 配置文件加载 (JSON 格式)
- [x] 兼容 `train.yaml` 设计（training 嵌套结构）
- [x] YOLOv8 训练入口（识别阻断点并给出建议）
- [x] GPU 设备选择 (`--device auto|cpu|gpu:dx12|gpu:opengl`)
- [x] 原生网络训练（保持原有 XOR/螺旋/正弦/圆形 数据集）

### 创建 commands/infer_cmd.h - 推理命令
- [x] 原生网络推理（加载 .bin/.json 模型，CSV 数据输入）
- [x] YOLOv8 推理（AI 模块优先，CV 模块 ONNX Runtime 回退）
- [x] 支持图像/目录输入（自动收集 .jpg/.png/.bmp）
- [x] 批量模式 (`--batch`)
- [x] 检测结果导出 CSV
- [x] 置信度/IOU 阈值配置

### 创建 commands/model_cmd.h - 模型管理
- [x] `model list` — 列出模型（按类型过滤）
- [x] `model info <path>` — 模型详细信息
- [x] `model export <path> --format <fmt> [--output]` — 导出
- [x] `model convert <src> <dst>` — 格式转换
- [x] `model rm <path>` — 删除模型

### 创建 commands/image_cmd.h - 图像处理
- [x] `image upscale` — 图像放大（比例/绝对尺寸）
- [x] `image interpolate` — 帧插值（光流法）
- [x] GPU 加速（CV::gpu 模块，CPU 自动回退）
- [x] 批量处理模式

### 创建 commands/camera_cmd.h - 相机命令
- [x] `camera list` — 列出可用设备
- [x] `camera capture` — 采集单帧图像
- [x] `camera stream` — 实时推理流（帧率显示 + 预览）
- [x] 基于 CV::camera 模块

### main.cpp 更新
- [x] 注册新子命令：infer / model / image / camera
- [x] 增强 train 命令（改用 parse_train_args_v2 / run_train_v2）
- [x] 更新帮助信息

## P3 - 高级功能（阻断点记录）

### YOLOv8 训练 — 阻断
- **原因**: YOLOv8 兼容层 (`AI::network::compatible::yolov8`) 当前仅支持前向传播
- **需要**: 完整的反向传播实现（C2f/SPPF/Detect 等层的梯度计算）
- **状态**: 阻断，等待 AI 网络库的反向传播扩展
- **替代方案**:
  1. 使用原生网络训练 (`--type mlp`)
  2. 使用 ONNX Runtime 进行推理 (`ai_cli infer --type yolov8 --backend onnx`)

### GGUF 支持 — 待开发
- **原因**: 需要实现 GGUF 解析器和模型加载器
- **需要**: 独立的 GGUF 格式解析库 + 推理运行时集成
- **状态**: 未来计划

### Vulkan 后端 — 待开发
- **原因**: 需要实现 Vulkan RHI 后端
- **需要**: Vulkan 设备初始化/着色器编译/管线管理
- **状态**: 未来计划，现有 DX12/OpenGL 后端可用

## 编译验证
- [x] `ai_cli` 编译通过（集成旧 mode 文件 + 新 commands 文件）
- [x] MSVC Debug 模式编译成功
- [x] 运行时功能测试完成（详见下方测试结果）

## 全量测试结果

| 测试项 | 状态 | 说明 |
|--------|------|------|
| `--help` 全局帮助 | ✅ | 所有子命令正确显示 |
| `train --help` | ⚠️ Bug | 显示旧版 v1 帮助，缺少 P2 选项 |
| `train --dataset xor` | ⚠️ 部分阻断 | 训练管道正常，tanh 输出层导致二分类不收敛 |
| `train --type yolov8` | ✅ 阻断正确 | 正确提示 YOLOv8 训练未实现 |
| `test all` (bench) | ✅ | CPU 前向/反向传播通过 |
| `test all` (gpu) | ✅ | DX12 后端 (RTX 5060)，buffer/matmul/activation/benchmark 通过 |
| `test all` (yolov8) | ✅ | 算子兼容性 66.7% (6/9) |
| `infer --type native` | ✅ | 模型加载→CSV输入→推理→CSV输出 全链路正常 |
| `infer --type yolov8` | ⚠️ 部分阻断 | AI模块阻断提示正确，CV模块未编译 |
| `model list` | ✅ | 正确扫描模型目录 |
| `model info` | ✅ | 显示文件信息+参数数量 |
| `model export` | ⚠️ Bug | `--format`/`--output` 参数解析异常，回退默认值 |
| `model convert` | ✅ | bin→json 通过加载-保存方式转换成功 |
| `model rm` | ✅ | 删除成功 |
| `image upscale` | ⚠️ 阻断 | CV_frame 模块未集成 (需 OpenCV) |
| `image interpolate` | ⚠️ 阻断 | 同上 |
| `camera list/capture/stream` | ⚠️ 阻断 | 同上 |

### 阻断点速览
- **P3 阻断**: YOLOv8 训练（缺反向传播）、GGUF、Vulkan
- **P2 部分阻断**: AI 模块 YOLOv8 推理、CV_frame 模块集成、训练收敛
- **P2 Bugs**: model export 参数解析、train --help 未同步

> 详细阻断点分析见 [ai_cli_blocking_阻断性问题.md](ai_cli_blocking_阻断性问题.md)

## 备注
- 所有新命令遵循库优先原则，通用功能委托给库层
- 输出统一使用 MES::print 模块
- 参数解析统一使用 argparse
- P3 项目已在 blocking 文档中详细记录
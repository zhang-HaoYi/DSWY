# ai-cli - AI 统一命令行工具

**ai-cli** 是 AI 网络模块的官方示例程序，演示了神经网络训练、推理、GPU加速、YOLOv8兼容层、LLM对话等全部核心功能。本程序仿照 [llama.cpp](https://github.com/ggerganov/llama.cpp) 设计，采用子命令架构，提供统一且易用的命令行接口。

> **注意**：本程序所有核心功能均基于 [AI网络模块](../../include/AI/network/README.md) 实现，是该模块的最佳实践示例。

## 功能概览

| 模式 | 功能 | 说明 |
|------|------|------|
| `终端 UI` | 交互式主面板 | 无参数运行时自动进入，可视化选择命令并填写参数 |
| `test` | 综合测试 | 运行bench/gpu/yolov8等测试套件 |
| `bench` | 性能基准 | 测量前向/反向传播吞吐量和延迟 |
| `train` | 网络训练 | 支持原生网络/YOLOv8/配置文件训练 |
| `gpu` | GPU测试 | GPU后端初始化、缓冲区、矩阵乘法测试 |
| `yolov8` | YOLOv8测试 | YOLOv8算子评估、层测试、NMS验证 |
| `chat` | LLM对话 | 多后端对话（OpenAI/Anthropic/Ollama/MiMo） |
| `infer` | 模型推理 | 原生网络/YOLOv8推理 |
| `model` | 模型管理 | 列表、查看、导出、转换、删除模型 |
| `image` | 图像处理 | 图像放大、帧插值（需OpenCV） |
| `camera` | 相机操作 | 设备列表、图像采集、实时推理（需OpenCV） |

## 安装构建

### 前置要求

- C++20 编译器
- CMake 3.20+
- vcpkg 包管理器

### 构建步骤

```bash
# 1. 配置项目
cmake -B build -S . -DMYLIB_BUILD_EXAMPLES=ON

# 2. 构建ai-cli
cmake --build build --target ai_cli

# 3. 验证构建
./build/examples/ai_cli --help
```

### 依赖库

- `nlohmann-json` - JSON解析
- `cpp-httplib` - HTTP客户端（chat命令）
- `fmt` - 格式化输出
- `OpenCV` - 图像处理（可选，用于camera/image命令）

## 使用指南

### 交互式终端 UI（UI 模式）

直接运行 `ai_cli`（**无参数**）进入交互式终端 UI 模式：

```bash
ai_cli
```

UI 模式提供：
- **主菜单**：方向键选择 10 个命令，实时显示命令描述
- **参数表单**：可视化填写每个参数（Tab 切换焦点，完整表单编辑）
- **命令执行**：确认后自动执行，完成后按任意键返回菜单
- **快速退出**：按 `q` 或 `Esc` 退出

**操作指南**：

```
↑↓←→         导航 / 切换焦点
Enter         确认选中 / 执行
Tab           切换表单焦点
q / Esc       退出 UI
0-9           数字快捷选择命令
```

### 全局选项

```bash
ai_cli [全局选项] <命令> [命令选项]

全局选项:
  --help              显示帮助信息
  --verbose           详细输出模式
  --quiet             最小输出模式
```

### 1. 性能基准测试 (bench)

测量神经网络前向/反向传播性能。

```bash
# 基础用法
ai_cli bench --layers 784,256,10 --iterations 100

# 完整参数
ai_cli bench \
  --layers 784,256,128,10 \    # 网络层结构
  --iterations 1000 \          # 迭代次数
  --batch-size 32 \            # 批大小
  --warmup 10 \                # 预热次数
  --backend cpu                # 计算后端 (cpu/gpu)
```

**输出示例**：
```
=== AI 性能基准测试 ===
网络结构: 784-256-10
迭代次数: 100
批大小: 32

=== 前向传播基准 ===
前向传播 (32 样本/批):
  平均: 2.35 ms
  最小: 2.10 ms
  最大: 3.80 ms
  吞吐量: 13617.0 样本/秒

=== 训练基准 ===
训练 (32 样本/批):
  平均: 5.42 ms
  吞吐量: 5904.0 样本/秒
```

### 2. 神经网络训练 (train)

支持原生网络训练、YOLOv8兼容层训练和配置文件训练。

#### 2.1 原生网络训练

```bash
# XOR数据集训练
ai_cli train --type mlp --dataset xor --epochs 1000 --lr 0.01

# 螺旋数据集（多分类）
ai_cli train --type mlp --dataset spiral --epochs 2000 --layers 2,16,8,3

# 完整参数
ai_cli train \
  --type mlp \                   # 训练类型: mlp, cnn, yolov8, blackbox
  --dataset xor \                # 数据集: xor, spiral, sin, circle
  --layers 2,8,4,1 \             # 网络结构
  --activation tanh \            # 激活函数: tanh, sigmoid, relu
  --epochs 1000 \                # 训练轮数
  --lr 0.01 \                    # 学习率
  --optimizer adam \             # 优化器: sgd, momentum, adam
  --batch-size 4 \               # 批大小
  --save my_model                # 保存模型（保存到 res/models/my_model/）
```

**支持的数据集**：
- `xor` - 异或问题（二分类）
- `spiral` - 螺旋数据（多分类）
- `sin` - 正弦函数（回归）
- `circle` - 圆形边界（二分类）

#### 2.2 YOLOv8兼容层训练

```bash
# 使用真实数据集训练
ai_cli train --type yolov8 --data ./coco.yaml --epochs 100 --lr 0.001

# 指定模型和设备
ai_cli train --type yolov8 --data ./data.yaml --model-name yolov8n --device gpu:dx12

# 使用合成数据演示训练
ai_cli train --type yolov8 --epochs 50 --save yolov8_custom
```

**YOLOv8训练特性**：
- 支持 GPU 加速（DirectX12/OpenGL）
- 支持真实 YOLO 格式数据集（data.yaml）
- 自动保存多种格式（.bin/.json/.pt）
- 完整的反向传播管线（C2f→SPPF→Detect）

#### 2.3 配置文件训练

```bash
# 从JSON配置文件训练
ai_cli train --config train_config.json
```

**配置文件示例** (train_config.json)：
```json
{
  "type": "yolov8",
  "model": "yolov8n",
  "epochs": 100,
  "batch_size": 16,
  "learning_rate": 0.001,
  "optimizer": "adam",
  "device": "auto",
  "data": "./coco.yaml",
  "save": "my_yolov8"
}
```

**输出示例**：
```
=== AI 神经网络训练演示 ===
数据集: xor
网络结构: 2-8-4-1
优化器: adam | 学习率: 0.01

训练过程:
  Epoch 100/1000 - loss: 0.245321 (10.0%)
  Epoch 200/1000 - loss: 0.082156 (20.0%)
  ...
  Epoch 1000/1000 - loss: 0.000245 (100.0%)

=== XOR 验证 ===
  XOR(0, 0) = 0.0012 (期望: 0) ✓
  XOR(0, 1) = 0.9987 (期望: 1) ✓
  XOR(1, 0) = 0.9985 (期望: 1) ✓
  XOR(1, 1) = 0.0015 (期望: 0) ✓
```

### 3. GPU后端测试 (gpu)

测试GPU加速功能。

```bash
# 智能选择GPU（默认，最佳性能）
ai_cli gpu --test benchmark

# 手动指定GPU设备索引
ai_cli gpu --device 0 --test benchmark

# 指定GPU后端
ai_cli gpu --backend opengl --test all

# 自定义矩阵大小和迭代次数
ai_cli gpu --size 1024 --iterations 20 --test benchmark
```

**GPU设备选择模式**：
- `--device -1`（默认）：智能选择，自动选择最佳性能GPU
- `--device 0`：手动选择索引0的GPU
- `--device 1`：手动选择索引1的GPU

**测试项**：
- `all`：运行所有测试
- `init`：后端初始化测试
- `buffer`：缓冲区操作测试
- `matmul`：矩阵乘法测试
- `activation`：激活函数测试
- `benchmark`：性能基准测试

**完整示例**：
```bash
ai_cli gpu \
  --backend opengl \            # GPU后端: opengl, dx12, auto
  --device 0 \                  # GPU设备索引: -1(自动), 0, 1
  --test benchmark \            # 测试项
  --size 1024 \                 # 矩阵大小
  --iterations 20               # 迭代次数
```

**输出示例**：
```
=== AI GPU 后端测试 ===
GPU后端: opengl
可用后端: dx12, opengl

=== 测试: 后端初始化 ===
  GPU后端初始化成功 ✓

=== 测试: 矩阵乘法 ===
CPU 矩阵乘法 (512x512):
  平均: 234.5 ms
  估算 GFLOPS: 2.28

GPU 矩阵乘法 (512x512):
  平均: 12.3 ms
  吞吐量: 43.5 GFLOPS
```

### 4. YOLOv8兼容层测试 (yolov8)

测试YOLOv8算子兼容性和实现正确性。

```bash
# 算子兼容性评估
ai_cli yolov8 --eval-only

# 测试特定组件
ai_cli yolov8 --test-layers     # YOLOv8层测试
ai_cli yolov8 --test-nms        # NMS算法测试
ai_cli yolov8 --test-silu       # SiLU激活函数测试
ai_cli yolov8 --benchmark       # 性能基准

# 完整测试
ai_cli yolov8 --test-layers --test-nms --test-silu
```

**输出示例**：
```
=== YOLOv8 算子兼容性评估 ===
  Conv: ✓ (置信度: 95%) - 2D卷积 (已支持)
  BatchNorm: ✓ (置信度: 90%) - 批归一化 (已支持)
  SiLU: ✓ (置信度: 95%) - SiLU激活函数 (已支持)
  C2f: △ (置信度: 70%) - CSP瓶颈层 (部分支持)
  SPPF: △ (置信度: 75%) - 空间金字塔池化 (部分支持)
  NMS: ✓ (置信度: 90%) - 非极大值抑制 (已实现)

  算子兼容性: 77.8% (7/9)
```

### 5. LLM客户端对话 (chat)

与大语言模型进行对话交互。

```bash
# 基础对话（Ollama后端）
ai_cli chat --backend ollama --model llama3

# 流式输出
ai_cli chat --backend ollama --model llama3 --stream

# OpenAI后端
ai_cli chat --backend openai --model gpt-4o --stream

# 完整参数
ai_cli chat \
  --backend ollama \            # 后端: openai, anthropic, ollama, mimo
  --model llama3 \              # 模型名称
  --stream \                    # 流式输出
  --system "你是一个有用的助手" \  # 系统提示词
  --temperature 0.7 \           # 温度参数
  --max-tokens 2048             # 最大token数
```

**交互命令**：
- `/quit` 或 `/exit` - 退出对话
- `/clear` - 清空对话历史
- `/help` - 显示帮助
- `/stream` - 切换流式模式

**配置文件**：需要在 `res/llm_config.json` 配置后端信息。

### 6. 模型推理 (infer)

使用训练好的模型进行推理。

```bash
# YOLOv8推理
ai_cli infer --type yolov8 --model yolov8n.onnx --input image.jpg

# 原生网络推理
ai_cli infer --type native --model model.json --input data.txt

# 完整参数
ai_cli infer \
  --type yolov8 \               # 推理类型: native, yolov8
  --model yolov8n.onnx \        # 模型路径
  --input image.jpg \           # 输入路径
  --output result.jpg \         # 输出路径
  --conf-threshold 0.5 \        # 置信度阈值
  --backend onnx                # 推理后端
```

### 7. 模型管理 (model)

管理本地模型文件，支持模型列表、查看信息、导出、格式转换和删除操作。

```bash
# 列出所有模型（扫描 res/models/ 目录）
ai_cli model list

# 按类型过滤
ai_cli model list --type native      # 原生模型
ai_cli model list --type compatible  # 兼容模型（.onnx/.pt）

# 查看模型信息
ai_cli model info my_model           # 使用模型名称
ai_cli model info ./model.json       # 使用模型路径

# 导出模型
ai_cli model export my_model --format onnx   # 导出为ONNX格式
ai_cli model export my_model --format json   # 导出为JSON格式
ai_cli model export my_model --output ./exported.bin

# 格式转换
ai_cli model convert src.json dst.bin        # JSON → 二进制
ai_cli model convert model.onnx model.bin    # ONNX → 原生格式

# 删除模型
ai_cli model rm old_model            # 删除整个模型目录
ai_cli model rm ./model.json         # 删除单个文件
```

**模型路径管理**：
- 所有模型统一存储在 `<程序所在目录>/res/models/<模型名称>/` 目录
- 每个模型目录包含：模型文件（.bin/.json/.pt/.onnx）和元数据（model_info.json）
- 使用 `--save` 参数时只需指定模型名称，路径自动规范化
- 模型路径基于可执行文件所在位置，不受工作目录影响

### 8. 图像处理 (image)

图像处理工具，支持图像放大和帧插值（需要编译 CV_frame 模块）。

```bash
# 图像放大（指定缩放比例）
ai_cli image upscale --input img.jpg --output out.jpg --scale 2.0

# 图像放大（指定目标尺寸）
ai_cli image upscale --input img.jpg --output out.jpg --size 1920x1080

# 批量处理
ai_cli image upscale --input ./images/ --output ./output/ --scale 2.0 --batch

# 使用GPU加速
ai_cli image upscale --input img.jpg --output out.jpg --scale 2.0 --gpu dx12

# 帧插值（在两帧间生成中间帧）
ai_cli image interpolate --input frame1.jpg frame2.jpg --output ./frames --factor 2
```

**注意**：图像处理功能需要编译时启用 `CV_FRAME_ENABLED` 宏并安装 OpenCV。

### 9. 相机操作 (camera)

相机设备操作和实时推理（需要编译 CV_frame 模块）。

```bash
# 列出可用相机设备
ai_cli camera list

# 采集单张图像
ai_cli camera capture --device 0 --output ./capture.jpg

# 实时推理流（带预览窗口）
ai_cli camera stream --device 0 --model yolov8n --show

# 指定运行时长
ai_cli camera stream --device 0 --model yolov8n --show --duration 60

# 调整帧率和置信度
ai_cli camera stream --device 0 --fps 30 --conf-threshold 0.5 --show
```

**注意**：相机功能需要编译时启用 `CV_FRAME_ENABLED` 宏并安装 OpenCV。

### 10. 综合测试 (test)

运行测试套件。

```bash
ai_cli test bench    # 运行bench测试
ai_cli test gpu      # 运行GPU测试
ai_cli test yolov8   # 运行YOLOv8测试
ai_cli test all      # 运行所有测试
```

## 架构设计

### 子命令架构

```
ai_cli
├── main.cpp              # 主入口，命令分派
├── cli_utils.h           # 通用工具（参数解析、输出格式化、数据集生成）
├── model_path_manager.h  # 模型路径管理器（路径规范化、验证）
├── ui_mode.h             # 终端 UI 模式（无参数启动 → 交互式主面板）
├── bench_mode.h          # bench子命令实现
├── train_mode.h          # train子命令实现（基础版）
├── gpu_mode.h            # gpu子命令实现
├── yolov8_mode.h         # yolov8子命令实现
├── chat_mode.h           # chat子命令实现
└── commands/             # 扩展命令
    ├── test_cmd.h        # test子命令（整合bench/gpu/yolov8）
    ├── train_cmd.h       # train增强版（支持YOLOv8/配置文件）
    ├── infer_cmd.h       # infer子命令
    ├── model_cmd.h       # model子命令
    ├── image_cmd.h       # image子命令
    └── camera_cmd.h      # camera子命令
```

### 核心组件

**cli_utils.h** - 通用工具函数：
- 参数解析辅助（argparse 封装）
- 输出格式化（标题、进度条、性能统计）
- 数据集生成（xor、spiral、sin、circle）
- 时间/内存格式化

**model_path_manager.h** - 模型路径管理器：
- 模型名称验证（防止路径遍历攻击）
- 路径规范化（统一存储到 res/models/）
- 模型元数据管理（model_info.json）
- 模型目录自动创建

### 依赖关系

所有子命令均基于 AI 网络模块实现：

```
ai_cli
  │
  ├── AI/network/api/network.h      # 统一网络接口
  ├── AI/network/core/              # 核心组件（激活、损失、优化器）
  ├── AI/network/gpu/               # GPU后端
  ├── AI/network/Compatible/yolov8/ # YOLOv8兼容层
  ├── AI/client/                    # LLM客户端
  │
  ├── argparse/argparse.hpp         # 命令行解析
  ├── message/print.hpp             # 输出格式化
  ├── file/path.hpp                 # 路径处理
  │
  └── CV_frame/（可选）             # 图像处理和相机
      ├── image_scaling.h           # 图像放大
      ├── frame_interpolation.h     # 帧插值
      └── camera/camera.h           # 相机接口
```

**编译依赖**：
- 必需：`nlohmann-json`（JSON解析）、`fmt`（格式化输出）
- 可选：`cpp-httplib`（chat命令HTTP客户端）、`OpenCV`（image/camera命令）
- 可选：ONNX Runtime（YOLOv8 ONNX推理后端）

## 开发指南

### 添加新子命令

1. 创建新的模式头文件 `xxx_mode.h`
2. 实现参数解析函数 `parse_xxx_args()`
3. 实现主函数 `run_xxx()`
4. 在 `main.cpp` 中注册命令

示例：

```cpp
// xxx_mode.h
namespace ai_cli {

struct xxx_args {
    // 参数定义
};

inline xxx_args parse_xxx_args(const std::vector<std::string>& args) {
    // 参数解析
}

inline int run_xxx(const xxx_args& args) {
    // 功能实现
}

} // namespace ai_cli
```

### 参数解析

使用内置的 `argparse` 模块：

```cpp
argparse::ArgumentParser parser("ai_cli xxx");
parser.add_argument("--param", "-p")
    .set_type<std::string>()
    .set_default(std::string("default"))
    .set_help("参数说明");

auto parsed = parser.parse_args(args_vec);
std::string value = parsed.get<std::string>("param");
```

### 输出格式化

使用内置的输出工具：

```cpp
print_title("标题");           // 大标题
print_info("信息");            // 信息输出
print_warn("警告");            // 警告输出
print_error("错误");           // 错误输出
print_progress_bar(current, total);  // 进度条
```

## 性能优化建议

### 训练优化

1. **批大小**：根据内存选择合适的批大小（通常32-128）
2. **优化器**：优先使用Adam，收敛更快
3. **学习率**：从0.001开始，根据损失曲线调整
4. **预热**：使用warmup避免训练初期不稳定

### 推理优化

1. **批处理**：批量推理提高吞吐量
2. **GPU加速**：启用GPU后端可提速10-50倍
3. **模型量化**：使用量化模型减少内存和计算量

### GPU优化

1. **后端选择**：DirectX12（Windows）/ OpenGL（跨平台）
2. **矩阵大小**：512x512以上GPU优势明显
3. **内存管理**：复用缓冲区减少分配开销

## 故障排除

### 常见问题

**Q: 训练不收敛怎么办？**
- 减小学习率（尝试1/10）
- 检查数据归一化
- 更换激活函数（避免梯度消失）
- 增加网络层数或神经元数量

**Q: GPU测试失败？**
- 检查GPU驱动是否最新
- 确认编译时定义了 `AI_GPU_ENABLED`
- 查看RHI模块是否正确链接
- 尝试不同的GPU后端（`--backend opengl` 或 `--backend dx12`）

**Q: LLM对话无响应？**
- 检查 `res/llm_config.json` 配置
- 确认后端服务是否运行（如 Ollama）
- 检查网络连接和API密钥

**Q: 性能低于预期？**
- 确认使用Release构建
- 启用编译器优化（-O3）
- 检查是否启用了SIMD指令
- 使用GPU后端加速

**Q: 图像处理/相机功能不可用？**
- 确认编译时启用了 `CV_FRAME_ENABLED` 宏
- 安装 OpenCV 并正确配置
- 检查 vcpkg 中 OpenCV 是否正确安装

**Q: 模型保存路径错误？**
- 使用 `--save` 时只需指定模型名称，不要包含路径分隔符
- 模型会自动保存到 `res/models/<模型名称>/` 目录
- 检查模型名称是否只包含字母、数字、下划线和连字符

## 许可证

本示例程序作为 MyLib 项目的一部分，遵循项目的许可证协议。

## 相关链接

- [AI网络模块文档](../../include/AI/network/README.md) - 核心功能实现
- [MyLib主项目](../../README.md) - 项目总览
- [llama.cpp](https://github.com/ggerganov/llama.cpp) - 设计灵感来源

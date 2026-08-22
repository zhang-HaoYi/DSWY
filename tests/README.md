# MyLib 测试目录

本目录包含所有模块的测试程序，使用 `debug::test` 框架统一运行。

## 目录结构

```
tests/
├── test_yolov8.cpp                  # YOLOv8 GPU 训练完整测试
├── test_yolov8_backward_check.cpp   # YOLOv8 反向传播轻量验证
├── test_ai_network.cpp              # AI 网络基础测试
├── test_ndjson.cpp                  # NDJSON 数据集加载测试
└── ...                              # 其他模块测试
```

## 测试程序说明

### test_yolov8_backward_check - YOLOv8 反向传播轻量验证

**功能**：从 `test_yolov8` 中拆分出的轻量反向传播验证程序，不依赖数据集和 RHI/GPU 后端，快速验证 YOLOv8 网络在一次前向-反向-更新后权重是否发生变化。

**用法**：
```bash
test_yolov8_backward_check [yaml_path]
```

**参数**：
- `yaml_path`: YOLOv8 网络配置文件路径（默认：`E:\文档\work_space\C++\My_lib\res\yolov8.yaml`）

**验证内容**：
- 使用真实 `yolov8.yaml` 构建网络
- 输入尺寸 320x320，batch=1
- 前向传播后构造均匀初始梯度（0.01）
- 调用 `backward_dag()` + `weight_update_dag()`
- 断言：参数更新量 `sum_abs_diff > 1e-6`，等效 `|dw| > 1e-3`，无 NaN/Inf

**测试结果示例**：
| 指标 | 数值 |
|------|------|
| 参数总量 | 49,468,160 |
| 更新前后绝对差之和 | 0.071681 |
| 等效 \|dw\| 之和 | 71.680588 |
| 结果 | PASS |

### test_yolov8 - YOLOv8 GPU 训练完整测试

**功能**：测试 YOLOv8 模块的 GPU 训练能力，包括 NDJSON 数据加载、多后端训练、损失曲线生成、可视化。

**用法**：
```bash
test_yolov8 [--cpu] [--rhi_gl] [--rhi_dx] [ndjson_path]
```

**参数**：
- `--cpu`: 使用 CPU 后端（实际使用 DirectX12 GPU，auto_fallback=true）
- `--rhi_gl`: 使用 OpenGL RHI 后端
- `--rhi_dx`: 使用 DirectX12 RHI 后端
- `ndjson_path`: NDJSON 训练数据路径（默认：`e:\下载\puss-anime.ndjson`）

**训练配置**：
- 轮数：50
- 批次：16
- 学习率：0.001
- 优化器：Adam
- 调度器：Cosine Annealing

**网络结构**（MLP，8层）：
```
输入: 3 (image_id, width, height)
├─ Layer 0: 3 → 64   (ReLU)
├─ Layer 1: 64 → 128  (ReLU)
├─ Layer 2: 128 → 256 (ReLU)
├─ Layer 3: 256 → 128 (ReLU)
├─ Layer 4: 128 → 64  (ReLU)
├─ Layer 5: 64 → 32   (ReLU)
├─ Layer 6: 32 → 16   (ReLU)
└─ Layer 7: 16 → 5    (输出)
输出: 5 (category_id, x_min, y_min, w, h)
```

**输出文件**：
```
build/tests/Debug/training_results/<backend>/
├── YOLOv8_MLP_<backend>_loss_curve.png  # 损失曲线图（PNG）
├── YOLOv8_MLP_<backend>_loss_curve.bmp  # 损失曲线图（BMP）
├── YOLOv8_MLP_<backend>_history.csv      # 训练历史数据
└── visualize/
    └── result_*.bmp                       # 前3张图像可视化
```

**标签检出格式**：
```
===== 检出标签 =====
[1] 类别=1, 置信度=1.00(GT), bbox=(0.709,0.726,0.058,0.080)
    像素坐标: (726,743) -> (786,825)
```

**测试结果示例**（DirectX12 后端，50轮）：
| 指标 | 数值 |
|------|------|
| 起始Loss | 0.134 |
| 最终Loss | 0.015 |
| 最小Loss | 0.012 (Epoch 27) |
| 总耗时 | 7.5秒 |

### test_rhi_buffer_pool - RHI 显存缓冲池测试（OpenGL）

验证 GL 缓冲池三要素：acquire→release→retire→acquire 复用同一 buffer（代次递增）；release 未 retire 不得复用（提交序号门控）；1KB/1MB/16MB 多尺寸各归各桶。GPU 不可用时用例 SKIP。

### test_dx12_buffer_pool - RHI 显存缓冲池测试（DirectX12）

验证 DX12 缓冲池三要素：acquire→release→retire→acquire 复用同一 buffer；release 未 retire 不得复用（提交序号门控）；多尺寸各归各组（精确尺寸分组，4 字节对齐）。直接初始化 DX12 上下文（无窗口，GPU 失败自动回退 WARP），初始化失败用例 SKIP 而非失败。真实 GPU 上 3/3 通过。

### test_ndjson - NDJSON 数据集加载测试

测试 NDJSON 格式训练数据加载、COCO 格式转换、图像下载功能。

### test_ai_network - AI 网络基础测试

测试神经网络基础功能：前向传播、反向传播、权重更新。

## 运行所有测试

```bash
# 使用 CTest
cd build
ctest

# 或单独运行
./tests/Debug/test_yolov8.exe --rhi_dx
```

## 依赖关系

- `mylib_ai_network`: AI 网络核心库
- `mylib_ai_network_gpu`: GPU 加速库
- `mylib_rhi`: 渲染硬件接口
- `mylib_rhi_opengl`: OpenGL 后端
- `mylib_rhi_dx12`: DirectX12 后端（Windows）
- `mylib_debug`: 调试模块（崩溃捕获）
- `mylib_network`: 网络库（图像下载）
- `mylib_parser`: 解析器（JSON 解析）
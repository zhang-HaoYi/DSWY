---
feature: yolov8-pt-save-format
status: delivered
specs:
  - docs/compose/specs/2026-08-11-yolov8-model-save-format-design.md
plans:
  - docs/compose/plans/2026-08-11-yolov8-model-save-format.md
  - docs/compose/plans/2026-08-25-yolov8-model-save-core-refactor.md
---

# YOLOv8 PT 保存格式兼容性优化报告

## 问题概述

当前 `yolov8_network::save_pytorch()` 实现的 `.pt` 保存采用**自定义二进制格式**（魔数 `YOLOV8PT` + 元数据 JSON + 原始 float 权重），而非 PyTorch 的 `torch.save()` 格式。这导致 ultralytics Python 库无法直接加载该 `.pt` 文件。

## 当前格式分析

### 文件布局（当前自定义格式）

```
偏移量    内容                    大小
─────────────────────────────────────────
0         魔数 "YOLOV8PT"         8 bytes
8         meta_len (uint64)       8 bytes
16        元数据 JSON 字符串       meta_len bytes
16+N      param_count (uint64)    8 bytes
24+N      原始 float 权重数据      param_count × 4 bytes
```

### 元数据 JSON 结构

```json
{
  "type": "yolov8",
  "num_classes": 80,
  "input_height": 640,
  "input_width": 640,
  "num_layers": 22,
  "parameter_count": 11200000,
  "config": { /* YOLOv8 网络结构配置 */ }
}
```

### 代码位置

| 功能 | 文件 | 行号 |
|------|------|------|
| 保存路由 | `yolov8_network.h` | 5514-5567 |
| PyTorch 格式保存 | `yolov8_network.h` | 5569-5618 |
| PyTorch 格式加载 | `yolov8_network.h` | 5682-5752 |
| 训练循环多格式保存 | `network.h` | 889-936 |
| save_format 枚举 | `training_types.h` | 188-214 |

## 与 ultralytics 的兼容性分析

### ultralytics 期望的格式

ultralytics `YOLO()` 加载模型时调用 `torch.load(path)`，期望文件是 PyTorch 的 pickle 序列化格式：

```python
# ultralytics 内部加载流程
model = torch.load(path, weights_only=False)
# model 是一个 dict:
{
    "model": <训练好的模型对象或 state_dict>,
    "nc": 80,                          # 类别数
    "names": {0: "person", ...},        # 类别名映射
    "epoch": 99,                        # 训练轮数
    "best_fitness": 0.123,              # 最佳适应度
    "date": "2025-01-01T00:00:00",      # 保存日期
    ...
}
```

### 不兼容点

| 维度 | 当前格式 | ultralytics 期望 |
|------|---------|-----------------|
| 序列化方式 | 自定义二进制流 | Python pickle (torch.save) |
| 文件头 | "YOLOV8PT" 魔数 | pickle magic `\x80\x03` |
| 元数据 | JSON 字符串嵌入 | dict 顶层键值 |
| 权重存储 | 原始 float 扁平数组 | state_dict（命名 tensor） |
| 网络结构 | config JSON | 内嵌在 model 对象中 |
| 权重类型 | 仅 float32 | float32/float16/float64 混合 |

### 实际影响

```python
from ultralytics import YOLO
model = YOLO("yolov8_cpu_best.pt")
# ❌ RuntimeError: invalid magic number at beginning of file: ...
```

## 优化方案对比

### 方案 A：输出 ONNX 格式（推荐）

**原理：** ONNX 是通用的模型交换格式，ultralytics 原生支持 `YOLO("model.onnx")`。

**优点：**
- 无需引入 PyTorch C++ 依赖
- ONNX 格式通用，可用于多种推理框架（OpenCV、TensorRT、ONNX Runtime）
- 当前 `model_io.h` 已有 ONNX 导出占位实现
- ultralytics 完全支持：`YOLO("model.onnx")`

**缺点：**
- ONNX 不保存训练状态（epoch、loss 等），仅保存推理模型
- 需要完整实现 ONNX 序列化（当前仅为占位）

**工作量：** 中等（需实现 ONNX protobuf 序列化）

### 方案 B：使用 libtorch 导出 torch.save 格式

**原理：** 使用 PyTorch C++ API (libtorch) 的 `torch::save()` 生成标准格式。

**优点：**
- 生成的文件完全兼容 ultralytics
- 保存完整的训练状态

**缺点：**
- 需要链接 libtorch（~500MB 依赖）
- 构建复杂度大幅增加
- 项目当前为纯 C++ 无重型依赖，引入 libtorch 侵入性强

**工作量：** 大（引入新依赖 + API 适配）

### 方案 C：手动构建 pickle 协议（最小依赖）

**原理：** 手动实现 Python pickle 协议，直接写入符合 torch.save 规范的二进制流。

**优点：**
- 无需额外依赖
- 生成的文件可被 ultralytics 加载
- 控制力强，可精确构建所需 dict 结构

**缺点：**
- pickle 协议实现复杂（需处理多个 opcodes）
- 维护成本高，pytorch 版本升级可能影响协议
- 权重需要以 torch.Tensor 形式序列化

**工作量：** 中等（pickle 协议实现约 300-500 行）

### 方案 D：双格式输出（推荐组合）

**原理：** 保留当前自定义格式（用于 C++ 内部加载/推理），同时新增 ONNX 导出用于 ultralytics 互通。

**优点：**
- 向后兼容：现有 C++ 加载逻辑不受影响
- ultralytics 通过 ONNX 文件加载
- 最小改动：ONNX 导出已部分实现

**缺点：**
- 输出两个文件（.pt + .onnx），磁盘占用略增
- ONNX 不含训练状态

## 当前实现的具体问题

### 1. get_parameters() 的权重排列顺序问题

```cpp
// yolov8_network.h:5754-5780
std::vector<float> yolov8_network::get_parameters() const {
    aligned_vector<float> params;
    for (const auto& layer : layers_) {
        switch (layer.type) {
            case layer_type::CONV:
                // 先 weights，再 bias — 这个顺序可能与 ultralytics state_dict 不同
                params.insert(params.end(), conv->weights.begin(), conv->weights.end());
                params.insert(params.end(), conv->bias.begin(), conv->bias.end());
                break;
            case layer_type::C2F:
                c2f->collect_parameters(params);
                break;
            ...
        }
    }
}
```

**问题：** 即使将来要对齐 ultralytics 的 state_dict，权重排列顺序（`weight` → `bias` vs ultralytics 的命名约定）也需要仔细映射。

### 2. 元数据缺少 ultralytics 关键字段

当前元数据缺少：
- `names`: 类别名称映射
- `nc`: ultralytics 读取的类别数字段名不一致
- `epoch`: 训练轮数
- `best_fitness`: 最佳适应度
- `date`: 保存时间戳

### 3. 测试未验证 ultralytics 兼容性

`test_model_save.cpp` 仅验证魔数和参数数量，未用 Python ultralytics 验证加载。

## 推荐执行计划

### 阶段 1：完成 ONNX 导出（方案 D 核心）

1. 实现 `yolov8_network::export_onnx()` — 基于现有的 `model_io.h` 占位代码扩展
2. 在 `save()` 路由中新增 `.onnx` 扩展名支持
3. `save_format::ONNX` 已在枚举中定义，`train_loop` 已支持多格式

### 阶段 2：增强元数据兼容性

1. 扩展元数据 JSON 字段，增加 `names`、`epoch`、`best_fitness`、`date`
2. 在 `save_pytorch` 中写入更完整的训练状态

### 阶段 3：验证

1. 用 Python ultralytics 加载 ONNX 文件验证推理正常
2. 更新 `test_model_save.cpp` 增加 ONNX 导出测试
3. 保留现有 .pt 自定义格式作为 C++ 内部格式

## 风险评估

| 风险 | 概率 | 影响 | 缓解措施 |
|------|------|------|---------|
| ONNX 导出精度损失 | 低 | 中 | 对比 ONNX 与 C++ 推理输出 |
| pickle 协议不稳定 | 高 | 高 | 不采用方案 C |
| libtorch 引入构建复杂度 | 高 | 高 | 不采用方案 B |
| 现有 .pt 加载逻辑破坏 | 低 | 高 | 保留现有格式，仅新增 ONNX |

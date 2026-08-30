# YOLOv8 配置驱动网络支持设计

## [S1] 问题

当前 `neural_network` 模块的配置驱动架构（ConfigParser → NetworkBuilder → OperatorRegistry）已验证可用，但仅支持线性算子链（Conv2d → BN → ReLU）。YOLOv8 需要 DAG 拓扑（FPN/PANet skip connections）和复合模块（C2f、SPPF、Detect Head），现有算子集不足以支撑。

**缺失组件清单：**

| 类别 | 缺失 | 优先级 |
|------|------|--------|
| 原子算子 | SiLU 激活 | P0 |
| 原子算子 | Upsample（插值上采样） | P0 |
| 原子算子 | Concat（通道拼接） | P0 |
| 复合算子 | C2f Block（Split+Bottleneck×N+Concat+Conv） | P1 |
| 复合算子 | SPPF（Conv+3×MaxPool+Concat+Conv） | P1 |
| 复合算子 | DetectHead（多尺度检测+DFL解码+NMS） | P2 |

## [S2] 设计目标

1. **配置驱动**：网络结构完全由 JSON 配置定义，新算子通过注册表自动支持，无需修改 Builder
2. **原子+复合共存**：通用算子（SiLU/Upsample/Concat）作为原子算子注册；YOLO 专用模块（C2f/SPPF/DetectHead）作为复合算子注册
3. **配置简洁**：C2f 等复合模块在配置中一行 `type: "c2f"` 即可，内部子算子链由算子自动构建
4. **向后兼容**：不修改现有 ConfigParser、NetworkBuilder、OperatorRegistry 接口
5. **可扩展**：同样的模式可支撑未来其他检测/分割网络

## [S3] 配置格式设计

### [S3.1] 原子算子配置

与现有格式完全一致：

```json
{"type": "silu", "name": "stem_silu"}
{"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}}
{"type": "concat", "name": "neck_concat1", "params": {"dim": 1}}
```

### [S3.2] 复合算子配置

默认模式（params 自动推导内部结构）：

```json
{"type": "c2f", "name": "stage2", "params": {"in_channels": 32, "out_channels": 64, "n": 1, "shortcut": true}}
{"type": "sppf", "name": "sppf", "params": {"in_channels": 512, "out_channels": 256, "kernel_size": 5}}
{"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64, 128, 256], "num_classes": 80, "reg_max": 16}}
```

自定义模式（`sub_operators` 覆盖默认子算子配置）：

```json
{
  "type": "c2f",
  "name": "stage2",
  "params": {"in_channels": 32, "out_channels": 64, "n": 2, "shortcut": true},
  "sub_operators": [
    {"type": "conv2d", "params": {"in_channels": 32, "out_channels": 32, "kernel_size": 1}},
    {"type": "bottleneck", "params": {"in_channels": 32, "out_channels": 32, "shortcut": true}}
  ]
}
```

### [S3.3] YOLOv8-S 完整配置示例

```json
{
  "name": "yolov8s",
  "version": "1.0",
  "operators": [
    {"type": "conv2d", "name": "stem_conv", "params": {"in_channels": 3, "out_channels": 32, "kernel_size": 3, "stride": 2, "padding": 1}},
    {"type": "batch_norm", "name": "stem_bn", "params": {"num_features": 32}},
    {"type": "silu", "name": "stem_silu"},

    {"type": "c2f", "name": "stage2", "params": {"in_channels": 32, "out_channels": 64, "n": 1, "shortcut": true}},
    {"type": "c2f", "name": "stage3", "params": {"in_channels": 64, "out_channels": 128, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage4", "params": {"in_channels": 128, "out_channels": 256, "n": 2, "shortcut": true}},
    {"type": "c2f", "name": "stage5", "params": {"in_channels": 256, "out_channels": 512, "n": 1, "shortcut": true}},

    {"type": "sppf", "name": "sppf", "params": {"in_channels": 512, "out_channels": 256, "kernel_size": 5}},

    {"type": "upsample", "name": "upsample1", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat1", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f1", "params": {"in_channels": 384, "out_channels": 128, "n": 1, "shortcut": false}},

    {"type": "upsample", "name": "upsample2", "params": {"scale_factor": 2, "mode": "nearest"}},
    {"type": "concat", "name": "neck_concat2", "params": {"dim": 1}},
    {"type": "c2f", "name": "neck_c2f2", "params": {"in_channels": 192, "out_channels": 64, "n": 1, "shortcut": false}},

    {"type": "detect_head", "name": "detect", "params": {"in_channels_list": [64, 128, 256], "num_classes": 80, "reg_max": 16}}
  ],
  "loss": {"type": "yolov8_loss", "params": {"balance": [4.0, 1.0, 0.4]}},
  "training": {"epochs": 100, "batch_size": 16, "optimizer": "sgd", "learning_rate": 0.01}
}
```

## [S4] 原子算子设计

### [S4.1] SiLUOperator

- 类型字符串：`"silu"`
- 注册名：`"silu"`
- 参数：无
- forward：`y = x * sigmoid(x)`，逐元素
- backward：`dx = dy * (y + sigmoid(x) * (1 - y))` = `dy * sigmoid(x) * (1 + x * (1 - sigmoid(x)))`
- 缓存：`cached_sigmoid_`（sigmoid(x) 的值，供 backward 使用）

### [S4.2] UpsampleOperator

- 类型字符串：`"upsample"`
- 参数：`scale_factor`(int, 默认2)，`mode`(string: "nearest"/"bilinear", 默认"nearest")
- forward：调用插值实现，nearest 最近邻，bilinear 双线性
- backward：nearest 梯度按面积累加，bilinear 梯度双线性反传
- 输入：[C, H, W] → 输出：[C, H*scale, W*scale]
- 缓存：输入尺寸（供 backward 使用）

### [S4.3] ConcatOperator

- 类型字符串：`"concat"`
- 参数：`dim`(int, 默认1=通道维)
- forward：沿 dim 拼接多个输入张量
- backward：按原尺寸沿 dim split 梯度
- 特殊：forward 接收 `std::vector<Tensor>` 而非单个 Tensor（需扩展 OperatorBase 或走多输入约定）

**多输入处理方案**：Concat 不走标准单输入 forward，而是在 Network/Trainer 层面特殊处理——当算子类型为 `"concat"` 时，将多路输入作为 `vector<Tensor>` 传入。这是配置驱动架构中多输入算子的统一处理模式。

## [S5] 复合算子设计

### [S5.1] 复合算子基类

```cpp
class CompositeOperator : public OperatorBase {
public:
    // 子算子链（按执行顺序）
    const std::vector<std::shared_ptr<OperatorBase>>& sub_operators() const;
    
    // 默认 forward：按序执行子算子链
    mylib::result<Tensor> forward(const Tensor& input) override;
    
    // 默认 backward：逆序执行子算子链
    mylib::result<Tensor> backward(const Tensor& grad_output) override;
    
    // 递归收集所有子算子参数
    const std::vector<Parameter*>& parameters() override;
};
```

复合算子继承 `CompositeOperator`，在 `setup()` 中构建子算子链。

### [S5.2] C2fOperator

- 类型字符串：`"c2f"`
- 参数：`in_channels`, `out_channels`, `n`(Bottleneck 数量), `shortcut`(bool)
- 内部结构：
  1. `cv1`：Conv2d(in_channels → out_channels, 1×1) + BN + SiLU
  2. `n` × Bottleneck：Conv2d(out_channels → out_channels, 3×3) + BN + SiLU × 2，带 shortcut
  3. `cv2`：Conv2d(out_channels × (n+2) → out_channels, 1×1) + BN + SiLU
  4. Split：将 cv1 输出 + 各 Bottleneck 输出沿通道维拼接
- forward：cv1 → split → [x1, x2] → n×Bottleneck(x2) → concat([x1, x2, b1, ..., bn]) → cv2
- backward：逆序回传，Bottleneck 内部 shortcut 梯度累加

### [S5.3] SPPFActor

- 类型字符串：`"sppf"`
- 参数：`in_channels`, `out_channels`, `kernel_size`(默认5)
- 内部结构：
  1. `cv1`：Conv2d(in_channels → out_channels, 1×1) + BN + SiLU
  2. 3× MaxPool2d(kernel_size, stride=1, padding=kernel_size/2)（same padding）
  3. Concat：4 路（cv1 输出 + 3 个 MaxPool 输出）
  4. `cv2`：Conv2d(out_channels × 4 → out_channels, 1×1) + BN + SiLU
- forward：cv1 → [x0] → mp1(x0) → mp2(mp1) → mp3(mp2) → concat([x0, mp1, mp2, mp3]) → cv2

### [S5.4] DetectHeadOperator

- 类型字符串：`"detect_head"`
- 参数：`in_channels_list`(vector<int>), `num_classes`(int), `reg_max`(int, 默认16)
- 内部结构：
  1. 3 个分类头：Conv2d(in_ch → num_classes, 1×1)（每个尺度一个）
  2. 3 个回归头：Conv2d(in_ch → reg_max×4, 1×1)（每个尺度一个）
  3. DFL 解码器：将 reg_max 维分布解码为 4 个 bbox 坐标
  4. NMS 后处理（推理时）
- forward（训练）：返回 raw logits（分类 + 回归分布），供损失函数计算
- forward（推理）：返回解码后的 bbox + class scores

## [S6] 文件结构

```
include/AI/neural_network/operators/
├── silu_operator.h              (新增)
├── upsample_operator.h          (新增)
├── concat_operator.h            (新增)
├── c2f_operator.h               (新增-复合)
├── sppf_operator.h              (新增-复合)
├── detect_head_operator.h       (新增-复合)
└── composite_operator.h         (新增-复合基类)

src/AI/neural_network/operators/
├── silu_operator.cpp            (新增)
├── upsample_operator.cpp        (新增)
├── concat_operator.cpp          (新增)
├── c2f_operator.cpp             (新增-复合)
├── sppf_operator.cpp            (新增-复合)
├── detect_head_operator.cpp     (新增-复合)
└── composite_operator.cpp       (新增-复合基类)
```

## [S7] 集成点

| 组件 | 是否需要修改 | 说明 |
|------|-------------|------|
| ConfigParser | 否 | 现有 JSON 解析已支持任意 params + sub_operators |
| NetworkBuilder | 否 | 通过 OperatorRegistry 统一创建 |
| OperatorRegistry | 否 | 新算子通过静态 relay 注册 |
| Trainer | **是** | 扩展 `configure_operator()` 支持新算子 setup |
| CheckpointIO | 否 | 复合算子 `parameters()` 递归返回子算子参数 |
| InferenceEngine | **是** | 支持多输入算子（Concat）和 DetectHead 后处理 |

## [S8] 实现计划

### 阶段一：原子算子（P0）
1. SiLU 激活算子 + 注册
2. Upsample 算子 + 注册
3. Concat 算子 + 注册（多输入方案）
4. 单元测试

### 阶段二：复合算子（P1）
1. CompositeOperator 基类
2. C2f 复合算子 + 注册
3. SPPF 复合算子 + 注册
4. 单元测试

### 阶段三：检测头（P2）
1. DetectHead 算子 + 注册
2. DFL 解码 + NMS
3. Trainer/InferenceEngine 扩展
4. YOLOv8-S 端到端配置测试

## [S9] 验证标准

1. **配置驱动**：YOLOv8-S 网络完全由 JSON 配置定义，`NetworkBuilder::from_config()` 可构建
2. **前向传播**：配置构建的网络前向输出与手写代码一致（数值精度 1e-5）
3. **反向传播**：复合算子 backward 梯度正确（与数值梯度对比误差 < 1e-4）
4. **检查点**：复合算子参数可通过 CheckpointIO 保存/加载
5. **端到端**：使用配置驱动的 YOLOv8-S 在小数据集上训练收敛

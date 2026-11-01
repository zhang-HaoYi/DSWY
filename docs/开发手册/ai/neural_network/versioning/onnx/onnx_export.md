# onnx_export（标准算子图双形态导出）

> **模块文件**：`include/AI/neural_network/versioning/onnx/graph_ir.h` + `src/AI/neural_network/versioning/onnx/graph_ir.cpp`（中间图表示 + 内部算子⇄标准算子映射表）与 `include/AI/neural_network/versioning/onnx/standard_exporter.h` + `src/AI/neural_network/versioning/onnx/standard_exporter.cpp`（标准子图展开与落盘）；出口在 [../checkpoint_io.md §5.7](../checkpoint_io.md)。
> **职责**：把**内部融合图**（一算子一节点、`domain=mylib`）另行展开成一张**纯标准 ONNX 算子图**：`c2f`/`sppf`/`detect_head`/`conv_bn_silu` 拆成标准子图、完成权重重排（含 BN 恒等化）与 DFL 表达、写出 float/int/string/ints 属性，并保证 `graph.input/graph.output` 带 dims 与 elem_type。
> **相关手册**：[../checkpoint_io.md](../checkpoint_io.md)（双形态出口与 metadata 键）、[onnx_selfdesc.md](onnx_selfdesc.md)（属性映射表，本模块的属性取值同源）、[onnx_network_config.md](onnx_network_config.md)（融合图的单 onnx 重建）、[../../ultralytics_model_loading.md](../../ultralytics_model_loading.md)（官方权重转载约定：BN 恒等、DFL 丢弃、权重重排）
> **验收用例**：`tests/ai/neural_network/test_onnx_standard_export.cpp`（7 个用例；其中依赖真实模型的 2 个在资产缺失时显式 skip，见 §10）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 双形态产物与落盘选择](#2-双形态产物与落盘选择)
- [3. 内部算子 ⇄ 标准算子映射表](#3-内部算子--标准算子映射表)
- [4. 语义分层：标准图输出 vs 融合图输出](#4-语义分层标准图输出-vs-融合图输出)
- [5. 权重重排规则](#5-权重重排规则)
- [6. BN 恒等化约定](#6-bn-恒等化约定)
- [7. 图级自证与拓扑排序保证](#7-图级自证与拓扑排序保证)
- [8. 与仓内真实 yolov8n.onnx 的实测对拍](#8-与仓内真实-yolov8nonnx-的实测对拍)
- [9. API 参考](#9-api-参考)
- [10. 已知限制](#10-已知限制)
- [11. 维护须知](#11-维护须知)

## 1. 模块定位

T1 补全了**内部融合图**的自描述（每个节点写属性、图输入输出带 dims），但那张图的 `op_type` 是**库内算子名**（`conv2d` / `c2f` / `detect_head` / `_elementwise_add`…）且 `domain="mylib"` —— 外部工具打开只会看到一堆自定义算子。T2 补的另一半是：**同一份权重、同一份结构，额外产出一张纯标准算子图**，让「库内自用」与「对外互操作」两个诉求各自成立。

三条纪律：

1. **只读算子**（方案 C1）：结构参数优先取活算子的公开访问器（`kernel_size/stride/padding` 等），权重取 `Parameter`，BN 统计取 `running_mean()/running_var()`；活算子没有访问器的字段（`c2f.shortcut`、`activation.negative_slope`）按规则 2 只认 `OperatorConfig`。不调用 `forward/backward`、不写任何算子成员 ⇒ 对推理/训练数值行为零影响；
2. **不猜**：活算子没有访问器的字段（`c2f.shortcut`、`activation.negative_slope`）只认同名 `OperatorConfig`，缺失时**拒绝导出**（`invalid_argument`）而不是填默认值 —— 猜错 `shortcut` 会让标准图多/少一个 `Add`，产出"看起来成功、拓扑却与融合图不同"的产物，比报错危险得多；
3. **不静默丢弃**：未登记的内部类型、无法静态展开的类型（`attention`/`composite`/`_channel_slice`/布局适配器）一律返回 `error_code::unsupported`（消息含类型名与登记入口），绝不写半张图。

零第三方依赖（方案 C6）：只用自家 `parser::onnx` 的 protobuf 结构，落盘走 `parser::onnx::to_file`，验收靠 `parser::onnx::parse_from_file` 读回 —— **不引入 onnxruntime**。

**反向方向**（标准算子图 → 内部融合算子 + 权重）见 [onnx_recognizer.md](./onnx_recognizer.md)：
`ultralytics_recognizer` 与本文档共用同一张 `op_expand_table()` / 同一批结构常量
（`std_attr`、`detect_*_flat_shape`、`dfl_reshape_*`、`upsample_scales`），并在每还原一个内部
算子后调用 `graph_ir::verify_sequence()` 与本文件 §3 的展开序列逐项自证；`op_expand_rule::recognisable`
是识别侧的**门禁**（标 false 的形态识别器直接拒绝）。

## 2. 双形态产物与落盘选择

### 2.1 产物对照

| 产物 | 文件名 | `op_type` | `domain` | 输出语义 | 用途 |
|------|--------|-----------|----------|----------|------|
| 内部融合图 | `<base>.onnx` | 库内算子名（`c2f`…） | `mylib` | 库内 raw flat | `load_network_config_from_onnx` 重建 + `load_into` 回填 + 推理 |
| 标准算子图 | `<base>_standard.onnx` | 标准 ONNX 算子名 | 空（标准域） | 官方语义（见 §4） | 外部执行器 / 可视化 / 结构对拍 |

### 2.2 为什么是**两个文件**

- ONNX `ModelProto` 只有**一个** `graph` 字段，没有同构多图容器；`GraphProto` 属性（`AttributeProto.graph`）语义是"某个算子的内嵌子图"，塞进去不构成两形态并列；
- 单文件方案必然改写融合图字节 ⇒ 与 T1 产物的逐字节可比性、以及"双形态不得破坏 T1 断言"的要求互相冲突；
- 两文件方案下**融合图产物零变化**（唯一增量是 metadata 键 `mylib_standard_form`，且只在显式要求双形态时才写），T1 的重建/回填/前向路径一字不动（`test_onnx_standard_export` 的 `dual_form_keeps_fused_form_and_forward` 用例盯这条：两臂前向最大差 0）。

### 2.3 交叉引用与执行顺序

| 侧 | metadata 键 | 值 |
|----|-------------|-----|
| 融合图 | `mylib_graph_form` | `"fused"`（T1 常量 `kGraphFormFused`） |
| 融合图 | `mylib_standard_form` | 标准图**文件名**（T2 新增，不含路径） |
| 标准图 | `mylib_graph_form` | `"standard"`（`kGraphFormStandard`） |
| 标准图 | `mylib_std_schema` | 标准展开规则版本（`kStdExportSchemaVersion`，改「内部→标准」序列就递增） |
| 标准图 | `mylib_std_node_count` | 标准图节点数 |
| 标准图 | `mylib_bn_policy` | `"as_is"` / `"identity"`（§6） |
| 标准图 | `mylib_conv_weight_layout` | `"OIHW"` |
| 标准图 | `mylib_dfl_anchor` | `"arange(0,reg_max)"` |

`save_onnx` 的执行顺序是**先构建标准图（纯内存）→ 再写融合图 → 最后写标准图**：结构不支持时在第 1 步就失败，磁盘上不会出现"融合图写了、标准图没写"的半成品。

## 3. 内部算子 ⇄ 标准算子映射表

唯一事实源：`graph_ir.cpp` 的 `op_expand_table()`。`expand_form` 决定标准子图骨架：

| `expand_form` | 含义 |
|---------------|------|
| `direct` | 一对一：内部算子 → 单个标准算子（属性直译） |
| `silu_pair` | `x·σ(x)`：`Sigmoid` + `Mul` |
| `conv_bn_silu` | `Conv` → `BatchNormalization` → `Sigmoid` → `Mul` |
| `c2f` | cv1 CBS → `Split` → n×Bottleneck CBS(+`Add`) → `Concat` → cv2 CBS |
| `sppf` | cv1 CBS → `MaxPool`×3 → `Concat` → cv2 CBS |
| `detect_head` | 三尺度 cls/reg 分支 + 跨尺度拼接 + DFL 表达 + cls `Sigmoid` + `Concat` |
| `internal_primitive` | 内部原语直译（预留；当前 `_elementwise_add` 走 `direct`） |
| `unsupported` | 明确报错（不静默丢弃） |

### 3.1 逐类型条目（与 `op_expand_table()` 逐行同源）

| op_type | form | 展开涉及的标准算子 | 需 config | T3 可识别 | 说明 |
|---------|------|--------------------|-----------|-----------|------|
| `conv2d` | direct | `Conv` | 否 | 是 | 权重库内 `[O,I*K*K]` → 标准 `[O,I,K,K]` + 偏置 `[O]`；`kernel_shape/strides/pads` **取自活算子**；`dilations` 恒 `{1,1}`、`group` 恒 `1` —— 库内 `Conv2dOperator` 只有 `in/out/kernel/stride/padding` 五个字段，没有 dilation/group，不支持膨胀/分组卷积 |
| `batch_norm` | direct | `BatchNormalization` | 否 | 是 | `(X, γ, β, μ, σ²)`；`epsilon/momentum` 取活算子 |
| `max_pool2d` | direct | `MaxPool` | 否 | 是 | `kernel_shape/strides/pads/ceil_mode=0` |
| `avg_pool2d` | direct | `AveragePool` | 否 | 是 | 另带 `count_include_pad=0`（分母只计窗口内有效元素） |
| `concat` | direct | `Concat` | 否 | 是 | `axis = ConcatOperator::dim()`；全部数据输入按序成节点输入 |
| `upsample` | direct | `Resize` | 否 | 是 | opset 13 形态 `(X, roi="", scales)`，`mode` 取活算子、`coordinate_transformation_mode="asymmetric"`、nearest 时 `nearest_mode="floor"` |
| `dense` | direct | `Gemm` | 否 | 是 | `transB=1, alpha=1, beta=1`：库内 `weight [out,in]` 恰为标准 B 形状 |
| `_elementwise_add` | direct | `Add` | 否 | 是 | 内部两输入原语 |
| `silu` | silu_pair | `Sigmoid`,`Mul` | 否 | 是 | `SiLU = x·σ(x)` |
| `activation` | direct | `Relu` / `Sigmoid` / `Tanh` / `LeakyRelu` | leaky 需 | 是 | 按 `activation_type()` 选算子；`leaky_relu` 的 `alpha` 取 config `negative_slope`，缺失即拒绝（库内默认 0.01 无法从活算子读出，不猜） |
| `conv_bn_silu` | conv_bn_silu | `Conv`,`BatchNormalization`,`Sigmoid`,`Mul` | 否 | 是 | 推理态融合前向的标准等价展开 |
| `c2f` | c2f | `Conv`,`BatchNormalization`,`Sigmoid`,`Mul`,`Split`,`Concat`,`Add` | **是**（`shortcut`） | 是 | cv1 `Conv(1×1)`+BN+SiLU → `Split(axis=1)` 成两半 → n×[Bottleneck=`Conv(3×3)`+BN+SiLU ×2（`shortcut` 为真时各自后接 `Add` 残差）] → `Concat(axis=1)` 拼 (n+2) 段 → cv2 `Conv(1×1)`+BN+SiLU |
| `sppf` | sppf | `Conv`,`BatchNormalization`,`Sigmoid`,`Mul`,`MaxPool`,`Concat` | 否 | 是 | cv1 CBS → mx1/mx2/mx3 串行 `MaxPool(k=5,s=1,p=2)` → `Concat(x0..x3, axis=1)` → cv2 CBS |
| `detect_head` | detect_head | `Conv`,`BatchNormalization`,`Sigmoid`,`Mul`,`Reshape`,`Transpose`,`Softmax`,`Concat` | 否 | 是 | 见 §3.2 |
| `attention` | unsupported | — | — | 否 | 需 MatMul/Softmax/Reshape 多段子图，尚未登记规则 → 导出报错 |
| `composite` | unsupported | — | — | 否 | 裸 `CompositeOperator` 容器无自描述语义（不知道是链式还是分支） |
| `_channel_slice` | unsupported | — | — | 否 | 切片区间由 `forward` 期 `set_slice` 下发，不在算子状态里，无法静态写 `Slice` 参数 |
| `_layout_adaptor_image_to_seq` | unsupported | — | — | 否 | `Reshape` 需要上游通道数 C，活算子不保存 |
| `_layout_adaptor_seq_to_image` | unsupported | — | — | 否 | `Reshape` 需要目标 H/W，活算子不保存 |

**关于 `需 config` / `T3 可识别` 两列**：它们对应 `op_expand_rule::required_config` 与 `recognisable`，是**导出侧声明、T3 识别侧消费**的元数据。`recognisable` 自 T3 起由识别器**运行期读取**（`ultralytics_recognizer.cpp` 的 `recognisable_form()` 门禁：标 false 的形态识别时直接拒绝，不让识别器"硬认"）；`required_config` 仍不由运行期代码读取，其与真实行为的一致性靠**断言绑定**：`test_onnx_standard_export::config_requirement_matches_real_export_behavior` 用「人工期望表 ⇄ 表字段」+「对每类 direct 算子实测无 config 上下文能否导出」双向钉死（`onnx_export.md §8.5`）。

`required_config` 是**三值枚举**而不是布尔，因为需求随激活种类而变：

- `never`：展开所需字段全部来自活算子，config 可有可无；
- `always`：任何结构下缺同名 `OperatorConfig` 都拒绝展开（`c2f.shortcut`）；
- `activation_leaky`：**仅** `activation(leaky_relu)` 需要 `negative_slope`，`relu/sigmoid/tanh` 不需要 —— 用布尔会把「按种类区分」压成「整类需要/整类不需要」，T3 按字段驱动识别时判错。

### 3.2 `detect_head` 的展开（官方语义）

固定顺序（`expand_sequence` 逐项规定，导出按此写、T3 按此匹配）：

```
for s in 0..scales-1:
    [cls 分支]  depth=1: Conv(1×1)                        depth=3: CBS, CBS, Conv(1×1)
    [reg 分支]  同上
for s: Reshape(reg_s → [0,4*reg_max,-1]);  Reshape(cls_s → [0,nc,-1])
Concat(reg 跨尺度, axis=2)                       → [N,4*reg_max,ΣHW]
Reshape(→ [0,4,reg_max,-1]) → Transpose([0,2,1,3]) → Softmax(axis=1)
  → Conv(1×1, weight = arange(0..reg_max-1) 形状 [1,reg_max,1,1]) → [N,1,4,ΣHW]
  → Reshape(→ [0,4,-1])                          = dbox
Concat(cls 跨尺度, axis=2) → Sigmoid             = cls 概率
Concat(dbox, cls, axis=1)                        = output0 [N, 4+nc, ΣHW]
```

要点：

- **DFL 用 `Conv` 表达**：官方 `Detect.dfl` 就是 `Conv2d(reg_max→1, 1×1, bias=False)`，权重被初始化成 `arange(0, reg_max)`。这里照抄：权重张量 `[1, reg_max, 1, 1]`，取值 `0..reg_max-1`（**DFL 锚点**）。好处是不要 `ReduceSum`（不在允许集合里），且与源权重逐位相等；
- **单份 DFL**：官方先把多尺度 reg 展平拼接再做一次 DFL，所以 `Conv` 只有一份。逐尺度各做一份会多出 `scales-1` 个 `Conv`，与源直方图对不上；
- **Softmax 轴**：`[N,reg_max,4,ΣHW]` 上 `axis=1` 沿 `reg_max` 归一（与官方 `x.view(b,4,c1,a).transpose(2,1).softmax(1)` 同轴）；
- **展开序列自证**：导出侧每展开一个内部算子后，都会把**实际产出的标准算子名序列**与 `expand_sequence(type, derive_expand_shape(op))` 逐项比对，不一致直接 `serialization_error`（消息打印期望/实际两串）。这把"导出"与"映射表"钉成同一份规则 —— T3 反向识别按同一张表匹配，导出这边一旦漂移，将来识别必然失配，所以在这里就硬失败。

### 3.3 展开结构参数的派生（`derive_expand_shape`）

| 内部算子 | 派生项 | 来源 |
|----------|--------|------|
| `c2f` | `blocks` | `(子算子数 − 6) / 6`（cv1 三项 + 每 block 六项 + cv2 三项） |
| `c2f` | `shortcut` | 同名 `OperatorConfig["shortcut"]`（活算子无访问器） |
| `detect_head` | `scales` | `DetectHeadOperator::num_scales()` |
| `detect_head` | `branch_depth` | 每头 `Parameter` 数反推：2 → 1，10 → 3（与 T1 的 `branch_depth` 属性同一判据） |
| `activation` | `activation` | `ActivationOperator::activation_type()` |
| 其余 | 空 | — |

### 3.4 允许的标准算子集合（直方图判据）

`graph_ir::allowed_std_ops()` 是**两源并集**：

| 来源 | 算子 |
|------|------|
| 本模块展开产出 | `Add` `AveragePool` `BatchNormalization` `Concat` `Conv` `Gemm` `LeakyRelu` `MaxPool` `Mul` `Relu` `Reshape` `Resize` `Sigmoid` `Softmax` `Split` `Tanh` `Transpose` |
| 仓内真实 yolov8n.onnx 实测出现、本模块不产出（官方 exporter 的 anchor 生成段） | `Constant` `Div` `Gather` `Shape` `Slice` `Sub` |

判据：**导出图与实测图的直方图键必须全部 ⊆ 该集合**；出现集合外的算子即视为"改写规则没登记"，用例打印键名并失败。把官方 exporter 的算子并进来是必要的：否则"与真实文件对拍"这条要求无法成立（它们本来就不由我们产出）。

## 4. 语义分层：标准图输出 vs 融合图输出

**这是本模块最容易被误读的一点，务必分清。**

| 项 | 内部融合图 | 标准算子图 |
|----|-----------|-----------|
| 检测头输出 | **库内 raw flat**：`[Σ_scale(4*reg_max+nc) × Hs × Ws]`，cls 是 logits、reg 是原始分布，块顺序受 `detect_head.block_order`（`cls_first`/`reg_first`）控制 | **官方语义**：`output0` = `[N, 4+nc, ΣHW]`，`4` 行是**已用 DFL 解码的距离**（dbox），`nc` 行是**已过 Sigmoid 的类别概率**，顺序固定 `dbox | cls` |
| 谁来解码 | 库内 `DetectHeadOperator::dfl_decode` + `inference/post_processor`（按 stride、anchor 换算） | 图内已完成 DFL；外部只需按 anchor/stride 还原框 |
| 数值关系 | — | **与融合图输出数值不等价**（有意如此） |

为什么必须分层：融合图是"库内真正执行的那份图"，它的输出契约被 `post_processor`/训练损失依赖，**不能改**（方案 C1）；标准图的目标是"外部工具能直接跑出官方同构的检测输出"，因此必须写 DFL 解码与 `cls.sigmoid()`。两者**都正确**，消费者按 `mylib_graph_form` 区分，不可混用。

一处已知的口径差：官方在 decode 段还会把 dbox **乘以各尺度 stride**，本模块标准图**不做**这次缩放 —— 距离以"网格单位"表达（与库内 `post_processor` 自己按 stride 换算的口径一致）。若外部执行器需要像素尺度距离，自行乘 `{8,16,32}`。

## 5. 权重重排规则

| 对象 | 库内形态 | 标准形态 | 变换 | 自证 |
|------|----------|----------|------|------|
| 卷积权重 | `[O, I*K*K]`（im2col 行序 `(c*K + kh)*K + kw`） | `[O, I, K, K]`（OIHW） | `conv_weight_to_onnx()`：逐下标显式搬运（两布局元素顺序本就一致 ⇒ 是 reshape 语义，但仍逐项搬运，库内布局若变会立刻被用例抓到） | 抽样 13 张张量与源 ultralytics **逐位相等** |
| 卷积偏置 | `[O]` | `[O]` | 原样 | 同上 |
| BN γ/β | `Parameter`（gamma/beta） | `BatchNormalization` 的 `scale` / `B` | 原样（或恒等化，§6） | `is_identity_bn()` 判据 |
| BN μ/σ² | `running_mean()/running_var()`（不是 `Parameter`） | `BatchNormalization` 的 `mean` / `var` | 原样（或恒等化） | 同上 |
| Dense 权重 | `[out, in]` | `Gemm` 的 `B`（配 `transB=1`） | 原样 | 结构断言 |
| DFL 锚点 | 库内**无**此张量（解码在 `dfl_decode` 里算） | `Conv` 权重 `[1, reg_max, 1, 1]` | 生成 `arange(0..reg_max-1)` | 与源 `model.22.dfl.conv.weight` 逐位相等，且 `anchor[i] == i` |

反向换算 `conv_weight_from_onnx()` 留给 T3（标准图 → 融合图），与正方向同一套下标映射。

## 6. BN 恒等化约定

`bn_export_policy` 两种策略（`StandardExportOptions::bn`）：

| 策略 | 行为 | 何时用 |
|------|------|--------|
| `as_is`（默认） | 如实写活算子的 γ/β/μ/σ² | 库内自训模型：标准图是融合图的**忠实**翻译 |
| `identity` | 强制写 γ=`√(1+ε)`、β=0、μ=0、σ²=1 | 源侧 BN 已在导出时熔进 Conv（ultralytics 系），需要与"恒等 BN"约定钉死时 |

恒等公式与来源（[ultralytics_model_loading.md §3.2](../../ultralytics_model_loading.md)）：

```
库内 BN 缺省 eps = 1e-5，y = γ·(x − μ)/√(σ² + ε) + β
取 γ = √(1+ε)、β = 0、μ = 0、σ² = 1
⇒ y = √(1+ε)·x / √(1+ε) = x（位级恒等）
```

要点：

- **恒等化不改算子**：它只影响**标准图里写出的四个常量张量**，融合图与推理行为完全不变；
- 官方转载模型（如仓内 `yolov8n-office-old`，离线脚本转换后的库内配对产物）在融合图里本来就是 γ=`√(1+1e-5)`、β=0、μ=0、σ²=1 ⇒ `as_is` 与 `identity` 两策略产出**同一组张量**（用例按逐元素 ≤1e-6 断言两策略等价）；
- `is_identity_bn(scale, shift, mean, var)` 是这段约定的**唯一判据**，T3 反向识别"官方已熔融 BN"时复用它，不要另写比较。

## 7. 图级自证与拓扑排序保证

`std_graph` 是本模块的中间表示（节点/初始值/value_info/边），落盘前必过 `validate_standard_graph()`：

| 检查 | 失败信息要点 |
|------|-------------|
| 每条边的源节点**先于**汇节点 | 报出「张量由节点 #i 产出、被节点 #j（j≤i）消费」 |
| 每个张量**单产者** | 报出重名张量与两个节点号 |
| 节点引用的张量必须有提供者（图输入 / 初始值 / 前序节点输出） | 报出不可得的张量名与节点号 |
| 初始值元素数与 `dims` 一致（float 看 `values`，int64 看 `int_values`） | 报出张量名与两数 |
| 图输出必须存在且能产得出 | 报出缺失的输出名 |

拓扑序为什么天然成立：节点按内部算子链的拓扑序**顺序发射**（内部链本身已是拓扑序，`DAGBuilder` 保证），每个节点的数据输入只引用"图输入 / 初始值 / 更早发射的节点输出"；多输入算子（`concat`/`detect_head`）的输入顺序复用 `DAGBuilder::get_dependencies` 的口径（`input_index` 升序、-1 排最后、同值按出现序），与融合图完全一致。

用例侧还有一份**独立实现**的拓扑扫描（顺序遍历、维护"已可得张量"集合），不调用被测模块的校验函数，作为交叉确认。

## 8. 与仓内真实 yolov8n.onnx 的实测对拍

夹具：`examples/yolov8_demo/res/models/yolov8n-office-old/`（离线脚本转换后的库内配对产物：`yolov8n-office-old.onnx` + `yolov8n-office-old_config.json`）作为"本模型"，`tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 作为源。实测结果（`test_onnx_standard_export` 打印，2026-11-01 Release）：

### 8.1 算子直方图

| 算子 | 本模型标准图 | 源 ultralytics | 说明 |
|------|-------------|----------------|------|
| `Conv` | 64 | 64 | ✅ 63 个真实卷积 + 1 个 DFL 卷积 |
| `Sigmoid` | 58 | 58 | ✅ 57 个 SiLU + 1 个 cls Sigmoid |
| `Softmax` | 1 | 1 | ✅ 单份 DFL |
| `Split` | 8 | 8 | ✅ 8 个 C2f 的 chunk(2) |
| `MaxPool` | 3 | 3 | ✅ SPPF 三连池化 |
| `Reshape` | 8 | 8 | ✅ **两侧构成相同**：每尺度 reg/cls 展平 6（源 #181/#189/#197 + #209/#217/#225）+ DFL 入 #228 + DFL 出 #234；官方 anchor 生成段**不含** `Reshape` |
| `Resize` | 2 | 2 | ✅ 两次上采样 |
| `Mul` | 57 | 60 | 差 3 = 官方 decode 段三个 `Mul`：#244 `/model.22/Mul`、#247 `/model.22/Mul_1`（**Slice 起止索引算术**，喂 #245/#248 的 `Slice`）+ #259 `/model.22/Mul_2`（dist2bbox 结果 × stride 常量）；本图不做 decode 段 |
| `Concat` | 16 | 17 | 差 1 = #257 `/model.22/Concat_2`（dist2bbox 的 `cat(c_xy, wh)`）；本图的 3 次在检测头内：reg 跨尺度拼接、cls 跨尺度拼接、`dbox` 与 `cls` 拼接 |
| `Add` | 6 | 9 | 差 3 = 官方 anchor/dist2bbox 段：#240 `/model.22/Add`（`Shape`/`Gather` 后的 +1 索引算术，算出 `Slice` 起点）、#252 `Add_1`（anchor 网格常量 + 切片距离）、#253 `Add_2`（dist2bbox 的 x1+x2 / y1+y2 分子） |
| `Transpose` | 1 | 2 | 差 1 = **两个 Transpose 都在 DFL 段**（#229 `/model.22/dfl/Transpose` 与 #231 `Transpose_1`）；本图用**一个**等价表达（`Reshape→Transpose([0,2,1,3])→Softmax(axis=1)`，把 `reg_max` 直接放到通道位，省掉第二次转置） |
| `BatchNormalization` | 57 | 0 | 源侧 BN 已熔进 `Conv`；本图写恒等四元组（§6） |
| `Constant`/`Div`/`Gather`/`Shape`/`Slice`/`Sub` | 0 | 22/2/1/1/2/2 | 官方 anchor/stride 生成段（纯常量推导），本模块不产出 |

硬断言（2026-11-01 修复轮起，全部逐项断言，不再"只打印"）：`Conv`/`Sigmoid`/`Softmax`/`Split`/`MaxPool` 与源逐项相等；`Mul`/`Add`/`Concat`/`Transpose` 分别为源 −3 / −3 / −1 / −1，`Reshape` 与源相等，`BatchNormalization` = 本模型 BN 个数，`Constant/Div/Gather/Shape/Slice/Sub` 恒 0；总量满足「源节点 = 本图 − 恒等 BN + anchor 生成段 + decode 差额」。此外，本表引用的源节点号（#228/#229/#231/#234/#240/#244/#247/#252/#253/#257/#259）由同一用例逐条断言 `op_type` 与节点名，手册与图一旦脱节即红。两侧直方图都必须 ⊆ §3.4 的允许集合。

### 8.2 参数量逐项差额账

| 项 | 元素数 | 来源 |
|----|--------|------|
| 源 ultralytics（127 个 initializer） | **3,151,904** | 实测 `sum(initializer)` |
| ├ 卷积权重（63 张 `[O,I,K,K]`） | 3,146,160 | 与本源同 |
| ├ 卷积偏置（63 张 `[O]`） | 5,728 | 与本源同 |
| └ DFL 锚点（1 张 `[1,16,1,1]`） | 16 | 与本源同 |
| 本模型标准图（参数类张量） | **3,173,088** | = 3,146,160 + 5,728 + 21,184 + 16 |
| └ 恒等 BN 四元组（57 个 BN × 4 × 通道合计 5,296） | +21,184 | γ/β/μ/σ² |
| **差额** | **+21,184** | **= 4 × 5,296，仅为恒等 BN，无数值影响** |
| （另计、不参与比较）非参数张量 | 21 | `Reshape` 形状 int64（13）+ `Resize` scales（8） |

断言写法（三条，全部是对**本模型自己**的结构恒等式，没有"把数字调松"）：

1. `标准图参数量 == 模型全部 Parameter 元素数 + 2 × ΣBN通道 + DFL锚点`；
2. `源文件合计 == 本模型卷积权重 + 卷积偏置 + DFL锚点`（即源侧没有独立 BN，只剩这三类）；
3. 两式相减 ⇒ `差额 == 4 × ΣBN通道`（与上表一致）。

### 8.3 权重重排逐位对拍（抽样 13 张）

覆盖 stem / C2f cv1·bottleneck·cv2 / SPPF cv1·cv2 / Detect cls·reg 分支末层 / DFL：

| 本图初始值名 | 源张量名 |
|--------------|----------|
| `conv_1.w` / `conv_1.b` | `model.0.conv.weight` / `.bias` |
| `c2f_1.cv1.w` | `model.2.cv1.conv.weight` |
| `c2f_1.m0.cv1.w` / `c2f_1.m0.cv2.w` | `model.2.m.0.cv1.conv.weight` / `.cv2.conv.weight` |
| `c2f_1.cv2.b` | `model.2.cv2.conv.bias` |
| `sppf.cv1.w` / `sppf.cv2.b` | `model.9.cv1.conv.weight` / `model.9.cv2.conv.bias` |
| `c2f_8.cv2.w` | `model.21.cv2.conv.weight` |
| `detect.s0.cls.c0.w` | `model.22.cv3.0.0.conv.weight` |
| `detect.s0.cls.tail.b` | `model.22.cv3.0.2.bias` |
| `detect.s2.reg.tail.w` | `model.22.cv2.2.2.weight` |
| `detect.dfl.w` | `model.22.dfl.conv.weight` |

判据是 `std::memcmp`（按位比较，不做浮点容差），并要求 `dims` 逐维相等。

### 8.4 双形态并存不破坏 T1

`test_onnx_standard_export::dual_form_keeps_fused_form_and_forward` 实测（`YOLOV8_SMALL_JSON`，输入 64×64，nc=5）：

- 融合图仍可 `load_network_config_from_onnx` 重建；两臂（原 config vs 重建 config）`forward_dag` 输出元素 5,796、**最大差 0**（要求 ≤1e-5）；
- 5,796 = `(4×16 + 5) × (8² + 4² + 2²)`，与 T1「声明 dims == 真实前向元素数」的断言一致；
- 标准图同时落地且可被自家 parser 读回、拓扑有序。

### 8.5 映射表 config 字段的断言绑定（不是运行期驱动）

质量轮观察③：`op_expand_rule::required_config` / `recognisable` 全仓无代码读取，且 `activation` 曾被标成布尔 `false`，而实现里 `leaky_relu` 必须读 `negative_slope`。修复口径（不引入"读表驱动导出"的新机制）：把字段改成**准确的声明**并用用例绑定真实行为：

| 层 | 内容 | 机制 |
|----|------|------|
| 声明 | `required_config` 改三值枚举 `config_requirement{never, always, activation_leaky}`；`activation` 取 `activation_leaky`，`c2f` 取 `always`，其余 `never` | `graph_ir.h/.cpp` 的 `op_expand_table()` |
| 语义判定 | `expand_needs_config(rule, kind)` / `expand_needs_config(op_type, kind)`：把声明与 `activation` 具体种类结合成布尔；T3 识别侧应消费本函数，不要自己按 form/类型名猜 | `graph_ir.h/.cpp`；**导出实现不读它** |
| 绑定（人工期望） | 人工期望表（不读被测表）逐类型+激活种类对照 `expand_needs_config`；表里每个已登记展开类型都必须出现在期望表中 | `config_requirement_matches_real_export_behavior` |
| 绑定（真实行为） | 对**全部 direct 类型**做单算子导出（`ctx=nullptr`）：`conv2d/batch_norm/max_pool2d/avg_pool2d/concat/upsample/dense/_elementwise_add` 与 `activation(relu/sigmoid/tanh)` 必须成功；`activation(leaky_relu)` 必须 `invalid_argument`（消息含 `negative_slope`），补上 config 后成功且写出 `alpha`；`c2f` 无 config 必须 `invalid_argument`（消息含 `shortcut`），补上 config 后成功 | 同上用例 |

因此：**导出侧行为没有变**（仍按各分支自己取 config），字段一致性由用例机器校验 —— 将来谁把 `activation` 改回布尔语义、或让某 direct 类型偷偷依赖 config，都会立刻红。`recognisable` 的当前判据是「已登记展开（form ≠ unsupported） ⇔ true」；unsupported 类型同时断言 `required_config == never`。

## 9. API 参考

```cpp
#include "AI/neural_network/versioning/onnx/standard_exporter.h"

namespace AI::neural_network::versioning::onnx {

enum class bn_export_policy { as_is, identity };
struct StandardExportOptions {
    bn_export_policy bn = bn_export_policy::as_is;
    std::string graph_name = "standard";
};

// 融合图路径 → 标准图路径（<base>_standard.onnx）
std::string standard_form_path(const std::string& fused_path);

// 展开结构参数（导出、序列自证、T3 识别共用同一处语义）
mylib::result<expand_shape> derive_expand_shape(OperatorBase& op, const attr_context& actx);

// 展开成标准图（不落盘；失败不留半成品）
mylib::result<std_graph> build_standard_graph(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const OnnxSaveContext* ctx,
    const StandardExportOptions& opt = StandardExportOptions{});

// 展开并落盘，返回实际路径
mylib::result<std::string> export_standard_graph(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& fused_path,
    const OnnxSaveContext* ctx,
    const StandardExportOptions& opt = StandardExportOptions{});

} // namespace
```

`graph_ir.h` 侧（被 T2 与将来的 T3 共用）：

```cpp
const std::vector<op_expand_rule>& op_expand_table();
const op_expand_rule* find_op_expand_rule(const std::string& op_type);

// required_config 的三值语义（T3 识别侧消费；导出实现不读）
const char* config_requirement_name(config_requirement r);
bool expand_needs_config(const op_expand_rule& rule,
                         activation_kind kind = activation_kind::none);
bool expand_needs_config(const std::string& op_type,
                         activation_kind kind = activation_kind::none);

mylib::result<std::vector<std::string>> expand_sequence(const std::string& op_type,
                                                       const expand_shape& shape);
const std::vector<std::string>& allowed_std_ops();
bool is_allowed_std_op(const std::string& op_type);

float bn_identity_gamma(float eps = kBnIdentityEps);
std::vector<float> bn_identity_scale(size_t c, float eps = kBnIdentityEps);
std::vector<float> bn_zeros(size_t c);
std::vector<float> bn_ones(size_t c);
bool is_identity_bn(const std::vector<float>& scale, const std::vector<float>& shift,
                    const std::vector<float>& mean, const std::vector<float>& var,
                    float eps = kBnIdentityEps, float tol = 1e-6f);

mylib::result<std::vector<float>> conv_weight_to_onnx(const std::vector<float>& lib_vals,
                                                     size_t out_c, size_t in_c, size_t k);
mylib::result<std::vector<float>> conv_weight_from_onnx(const std::vector<float>& onnx_vals,
                                                       size_t out_c, size_t in_c, size_t k);
std::vector<float> dfl_anchor(size_t reg_max);

mylib::result<void> validate_standard_graph(const std_graph& g);
parser::onnx::model to_onnx_model(const std_graph& g);
mylib::result<void> write_standard_graph(const std_graph& g, const std::string& path);
```

最常用的一条路（双形态，一次调用）：

```cpp
OnnxSaveContext ctx;
ctx.config = &net_cfg;
ctx.operator_names = &dag->operator_names;
ctx.connections = &dag->connections;
ctx.write_standard_form = true;          // T2
std::string std_path;
ctx.standard_path_out = &std_path;

auto r = CheckpointIO::save_onnx(dag->operators, "model.onnx", nullptr, &ctx);
// 产出 model.onnx（融合图，供库内重建/推理）+ model_standard.onnx（标准算子图，供外部工具）
```

## 10. 已知限制

1. **`attention` 没有标准展开**：多头注意力需要 `MatMul`/`Softmax`/`Reshape` 多段子图，尚未登记规则 ⇒ 含 `attention` 的模型无法导出标准图（明确 `unsupported` 报错，不是静默跳过）；
2. **布局适配器与 `_channel_slice` 不支持**：`Reshape` 目标形状所需的上游通道数 / 目标 H·W / 切片区间都不在算子状态里，拒绝猜；
3. **标准图不像素级等价于融合图**：见 §4（DFL 解码、`cls.sigmoid()`、`dbox|cls` 顺序、不做 `×stride`）；
4. **`leaky_relu` 依赖 config**：`negative_slope` 无访问器，缺 config 上下文即拒绝导出；
5. **`c2f.shortcut` 依赖 config**：同上，缺则 `invalid_argument`；
6. **`block_order` 只影响融合图**：标准图固定 `dbox | cls` 顺序，`cls_first/reg_first` 不下发；
7. **标准图的 `value_info` 只写图输入/输出**：中间张量不补（外部工具按算子 shape inference 自行推导；本模块不做 shape inference）；
8. **非 float 权重不支持**：本轮 initializer 只写 float32（库内权重/统计/锚点全是 float），int64 仅用于 `Reshape` 形状参数这类结构张量；
9. **真实模型资产不在库内 ⇒ 相关用例显式 skip**：`tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx`（源 ultralytics，12.8 MB）与 `examples/yolov8_demo/res/models/yolov8n-office-old/`（本模型，配对两件套 `yolov8n-office-old.onnx` + `yolov8n-office-old_config.json`）都被 `.gitignore` 的 `res/` 规则忽略，**clean clone 必然缺失**。`test_onnx_standard_export` 中 `ultralytics_histogram_param_accounting_and_dfl_anchor` 与 `weights_bit_equal_to_source_ultralytics` 依赖它们：资产缺失时打印
   `[SKIP] 真实模型不存在：<路径>（该文件未入库，需要时从备份/训练产物放入）` 后正常返回 —— **不硬红、也不伪造断言通过**（该用例的断言未执行）；资产就位时跑完全部断言。需要完整验收时，把上述文件（或其目录）放回原路径即可，不需改代码。

## 11. 维护须知

改「内部 → 标准」规则的**唯一入口**是 `graph_ir.cpp` 的 `op_expand_table()` 与 `expand_sequence()`：

1. 新算子类型：先在 `op_expand_table()` 登记（`form` + `std_ops` + `required_config` + `note`），再到 `expand_sequence()` 加序列分支，最后在 `standard_exporter.cpp` 的 `expand_one()` 加实现分支；
2. 改展开序列必须同时递增 `kStdExportSchemaVersion`（它随标准图 metadata `mylib_std_schema` 落盘）；
3. 新引入的标准算子必须加进 `allowed_std_ops()`，否则用例会判"越界算子"；
4. 跑 `test_onnx_standard_export`：`expand_sequence_matches_every_emitted_node`（导出与表逐项一致）、`rule_table_covers_all_types_and_unsupported_fail_loudly`（覆盖 + 报错）、`config_requirement_matches_real_export_behavior`（`required_config` 声明 ⇄ 真实导出行为）、`standard_graph_parses_and_is_topological`（读回 + 拓扑）会立刻抓到漂移；
5. 涉及权重布局变化时，同步 `conv_weight_to_onnx()` / `conv_weight_from_onnx()`，并跑 `weights_bit_equal_to_source_ultralytics`（逐位对拍，不会漏）。
6. 新增内部算子类型时还要同步 `config_requirement_matches_real_export_behavior` 的人工期望表 —— 该用例会要求「表里每个已登记展开类型都在期望表出现」，漏了即红。
7. 改**展开序列**或**结构形状常量**（`detect_*_flat_shape` / `dfl_reshape_*` / `std_attr` / `upsample_scales`）时必须同时跑 `test_ultralytics_recognizer`：识别侧按同一批常量匹配，`verify_sequence()` 会用 `expand_sequence()` 的期望串把漂移变成红（错误消息里打印「映射表=[…] 识别=[…]」）。

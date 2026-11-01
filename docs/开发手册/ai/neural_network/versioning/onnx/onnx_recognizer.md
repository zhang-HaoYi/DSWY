# ONNX 标准算子图识别器（ultralytics → 内部融合 DAG）

> 模块：`include/AI/neural_network/versioning/onnx/ultralytics_recognizer.h`
> 实现：`src/AI/neural_network/versioning/onnx/ultralytics_recognizer.cpp`
> 上位方案：`docs/compose/plans/2026-11-01-infer-v1v2-parallel-and-onnx-protocol.md` §6 T3
> 示例未在本环境编译，属源码推导；所有行号/数字以本页 §8 的实测为准。

本文件是**反向**方向的手册：把一张**标准 ONNX 算子图**识别回库内**内部融合算子**构成的
`NetworkConfig` + 权重。正向（内部融合图 → 标准算子图）见 [onnx_export.md](./onnx_export.md)；
ultralytics 权重与库内算子的对齐约定见 [ultralytics_model_loading.md](../../ultralytics_model_loading.md)。

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入与依赖](#2-引入与依赖)
- [3. 类型与对外入口](#3-类型与对外入口)
- [4. 识别规则](#4-识别规则)
- [5. 与导出侧的对称性](#5-与导出侧的对称性)
- [6. 支持面（明确不保证）](#6-支持面明确不保证)
- [7. 错误码与未识别节点清单](#7-错误码与未识别节点清单)
- [8. 与仓内真实 yolov8n.onnx 的实测](#8-与仓内真实-yolov8nonnx-的实测)
- [9. 测试与 skip 语义](#9-测试与-skip-语义)
- [10. 示例](#10-示例)
- [11. 已知限制与维护须知](#11-已知限制与维护须知)

## 1. 模块定位

| 项 | 内容 |
|----|------|
| 输入 | 标准 ONNX 算子图（`domain` 为空的标准域）：① ultralytics 官方导出的 yolov8 检测 ONNX；② 本库 T2 导出的 `<base>_standard.onnx` |
| 输出 | `recognized_network{ NetworkConfig, 内存态权重, detect_head_info }` —— 直接可交给 `inference::InferenceEngine` |
| 干的事 | 认子图形态 → 还原 `c2f`/`sppf`/`detect_head`/`conv2d`+`batch_norm`+`silu`/`concat`/`upsample`；处理 BN 恒等化、DFL 丢弃、bottom-up 跳连接线、权重重排 |
| 不干的事 | 执行图（不引入 onnxruntime）、改算子、改推理数值行为、修改输入模型 |
| 与 T2 的关系 | T2 是展开器（内部 → 标准），本模块是识别器（标准 → 内部）；**两侧共用 `graph_ir` 的同一张映射表与同一批结构常量**，见 §5 |

它把离线脚本 `convert_yolov8n.py` 的职责搬到库内：脚本已不在源树（仅历史构建产物 `build/bin/**`
里留存副本，可作人工核对/对照资料），但**不再是唯一路径**——现在一行 `load_ultralytics_onnx()`
就能把仓内真实 `yolov8n.onnx` 变成可推理的网络。

> 路径提示：资产在 `examples/yolov8_demo/res/models/` 下，两个目录职责不同（都在 `.gitignore` 的
> `res/` 规则下、**不入库**）：
> - `yolov8n-office/` —— **官方模型直出**：只有 `class_name.txt` + `yolov8n-office.onnx`
>   （12,823,984 B），**没有 config json** ⇒ 归本模块（T3 识别器）直读；
> - `yolov8n-office-old/` —— **转换后、库内排序的配对产物**：`class_name.txt` +
>   `yolov8n-office-old.onnx`（12,677,104 B）+ `yolov8n-office-old_config.json`（9,874 B）
>   ⇒ 测试里唯一被配对的目录与文件名（见 §9）。
>
> 本模块不依赖这些路径：识别器只读 `.onnx`，不读 config。

## 2. 引入与依赖

```cpp
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"
```

| 依赖 | 用途 |
|------|------|
| `parser/onnx/onnx_parser.h` | 读 `.onnx`（`parse_from_file` 内部已做 UTF-8 → 宽字符路径转换） |
| `versioning/onnx/graph_ir.h` | 映射表、展开序列、恒等 BN 常量、卷积重排、DFL 锚点、结构形状常量、`verify_sequence` |
| `versioning/checkpoint_io.h` | `save_recognized_onnx` 的融合形态落盘（T1 自描述 + `mylib_config`） |
| `runtime/dag_builder.h` | `save_recognized_onnx` 内建图取算子名/连接 |
| `core/operator.h`、`operators/batch_norm_operator.h`、`operators/composite_operator.h` | 施权：`Parameter::value()` 与 BN `set_running` |
| 第三方 | **零新增**（方案 C6：不引入 onnxruntime） |

零 GPU / 零 rhi 依赖。

## 3. 类型与对外入口

### 3.1 失败诊断

```cpp
enum class recognizer_status {
    ok = 0,
    empty_graph,          // 模型没有 graph 或没有节点
    fused_graph_input,    // 输入是库内融合图（domain=mylib / metadata mylib_graph_form=fused）
    unsupported_op,       // 出现允许集合之外的标准算子
    unrecognized_pattern, // 算子合法，但拓扑不构成任何已登记形态
    unsupported_variant,  // 已登记形态的不支持变体（多输入图 / 非三尺度 / 非单输出 …）
    bad_attribute,        // 属性缺失或取值非法（如 group≠1、dilations≠1、pads 不对称）
    bad_tensor,           // 权重/常量张量缺失、类型非 float/int 或形状非法
    leftover_nodes,       // 识别完成后仍有节点未被任何规则消费
};
const char* recognizer_status_name(recognizer_status s);
mylib::error_code recognizer_error_code(recognizer_status s);

struct unrecognized_node {
    std::string name;    // 节点名（空则 "<unnamed#i>"）
    std::string op_type; // 标准算子名
    std::string reason;  // 未识别原因（含判定依据）
};

struct recognizer_report {
    recognizer_status status = recognizer_status::ok;
    std::vector<unrecognized_node> unrecognized; // 失败时非空
    std::string detail;                          // 首个失败点的完整说明
    size_t node_count = 0;                       // 输入图节点总数
    size_t consumed_nodes = 0;                   // 被识别规则消费的节点数
};
```

### 3.2 识别结果

```cpp
struct recognized_tensor { std::vector<size_t> shape; std::vector<float> values; };

struct recognized_operator {
    std::string name;                      // 与 config.operators[i].name 一致
    std::string type;                      // conv2d/batch_norm/silu/concat/upsample/c2f/sppf/detect_head
    std::vector<recognized_tensor> params; // 与 OperatorBase::parameters() 同序（复合按递归序）
    std::vector<recognized_tensor> running_mean;  // 与该算子递归树内 BN 的出现序同序
    std::vector<recognized_tensor> running_var;
};

struct detect_head_info {
    size_t num_classes = 0, reg_max = 0, scales = 0, branch_depth = 0;
    std::vector<size_t> in_channels;         // 逐尺度数据输入通道
    bool identity_bn_synthesized = false;    // 是否给"官方已熔融 BN"补过恒等 BN
    bool decode_segment_dropped = false;     // 是否识别并丢弃了 dist2bbox×stride 段
    size_t dropped_decode_nodes = 0;         // 被丢弃的解码段节点数
};

struct recognized_network {
    NetworkConfig config;                        // operator_fusion=false，扁平拓扑
    std::vector<recognized_operator> operators;  // 与 config.operators 同序
    detect_head_info detect;
};
```

### 3.3 四个入口

```cpp
// ① 已解析的模型 → 识别（不读盘、不改模型；report 可空）
mylib::result<recognized_network> recognize_ultralytics(const parser::onnx::model& m,
                                                        recognizer_report* report = nullptr);
// ② 文件 → 识别（库内直读入口）
mylib::result<recognized_network> load_ultralytics_onnx(const std::string& path,
                                                        recognizer_report* report = nullptr);
// ③ 把权重写进已按 net.config 建好的算子序列（逐参数校验元数）
mylib::result<void> apply_recognized_weights(const recognized_network& net,
                                             const std::vector<std::shared_ptr<OperatorBase>>& ops);
// ④ 一步到位：建 DAG → 施权 → 以库内融合形态落盘（可直接 InferenceEngine::load）
mylib::result<void> save_recognized_onnx(const recognized_network& net, const std::string& path);
```

前置条件（与其它组网入口相同）：算子注册表已初始化（`ensure_built_in_registered()`）；
③④ 还要求算子按 `net.config` 建（`DAGBuilder::build` / `InferenceEngine::build_dag`）。

## 4. 识别规则

### 4.1 总流程

```
1. graph 检查（无 graph/无节点 → empty_graph）
2. 建索引：张量 → 产者、张量 → 消费者列表、initializer 表
3. 形态判别：metadata mylib_graph_form=fused 或任一节点 domain 非空 → fused_graph_input
4. 允许集合门禁：每个节点 op_type ⊆ graph_ir::allowed_std_ops()，否则 unsupported_op
5. 单输入 / 单输出检查（多输入图 → unsupported_variant）
6. 从图输出识别检测头（内部递归发射上游；见 4.2–4.5）
7. 消费核对：未被任何规则消费的节点 → leftover_nodes + 逐节点清单
8. 填 config 收尾（name / operator_fusion=false / dataset.img_size / loss.type=yolov8）
```

「识别」是**纯静态**的：只读节点、属性、initializer，不执行、不推断数值。

### 4.2 骨架识别（按映射表分派）

分派入口是**图输出往上游的递归**（`emit_value`）。每个张量的产者形态决定走哪条规则，
每还原一个内部算子都用 `graph_ir::verify_sequence()` 与 `expand_sequence()` 逐项自证。

| 标准图形态（判据） | 还原为 | 判据细节 |
|--------------------|--------|----------|
| `Concat(axis=1)` 且两路 = `[box 分支, Sigmoid(cls 跨尺度 Concat)]` | `detect_head` | 见 4.3–4.7；三尺度、`branch_depth` 1/3 |
| `Mul(x, Sigmoid(x))`，且其输入链是 `Concat → Split(2)` 结构 | `c2f` | cv1 CBS → Split 两半为 Concat 前两路 → 各 Bottleneck `CBS→CBS`（有 `Add(flow, cbs)` 即 `shortcut=true`）→ Concat → cv2 CBS |
| `Mul(x, Sigmoid(x))`，输入链是 4 路 `Concat` 且后 3 路为串行 `MaxPool` | `sppf` | cv1 CBS → mp 三连（`stride=1`、`pads=k/2`、`ceil_mode=0`）→ Concat(x0..x3) → cv2 CBS |
| `Mul(x, Sigmoid(x))`，输入链是 `Conv[→BatchNormalization]` | `conv2d`+`batch_norm`+`silu` 三个算子 | 顶层 CBS（stem）；BN 缺失时按 4.4 补恒等 |
| `Concat(axis=1)`（顶层 2 路，非 c2f/sppf 内层） | `concat(dim=1)` | bottom-up 跳连拼接；入边顺序 = 图入边顺序 |
| `Resize(mode=nearest, ctm=asymmetric, nearest=floor, scales=[1,1,2,2])` | `upsample(mode=nearest, scale_factor=2)` | roi 必须是空张量常量 |
| 其他顶层算子 | 不识别 | 确定性 `unrecognized_pattern`，含算子名 |

序列自证的三处落点（与导出侧同一条判据）：

| 还原出的内部算子 | 自证的观测序列 | 映射表条目 |
|------------------|----------------|------------|
| 顶层 CBS | `Conv, BatchNormalization, Sigmoid, Mul` | `conv_bn_silu` |
| `c2f` | `CBS, Split, (CBS, CBS, [Add])×n, Concat, CBS` | `c2f` |
| `sppf` | `CBS, MaxPool×3, Concat, CBS` | `sppf` |
| `detect_head` | `(cls 分支, reg 分支)×scales, Reshape×2×scales, Concat, Reshape, Transpose, Softmax, Conv, Reshape, Concat, Sigmoid, Concat` | `detect_head` |

**分支归属判据（`branch_depth` 的关键）**：检测头的分支内 CBS 输出在整图里只有 1 个消费者；
分支**入口张量**被同一尺度的 cls 与 reg 两个头同时消费（≥2）。据此：
入口即终端的（尾卷积直接吃特征图）= `branch_depth=1`；入口先吃两层 CBS 的 = `branch_depth=3`；
其它层数 → `unsupported_variant`。仅凭"输入是不是 Mul"会误把上游 c2f 的 Silu 当成分支层。

### 4.3 DFL 表达的识别（并丢弃）

检测头的 reg 侧必须构成下面这段（两种写法都认，左侧是 ultralytics 官方，右侧是本库导出）：

```
官方：Reshape[1|0,4,reg_max,-1] → Transpose[0,3,1,2] → Softmax(axis=3) → Transpose[0,3,2,1]
      → Conv(1×1, W=[1,reg_max,1,1]) → Reshape[1|0,4,-1]
本库：Reshape[0,4,reg_max,-1]   → Transpose[0,2,1,3] → Softmax(axis=1)
      → Conv(1×1, W=[1,reg_max,1,1]) → Reshape[0,4,-1]
```

判据：
- anchor 卷积的权重必须**逐元素等于 `graph_ir::dfl_anchor(reg_max)`**（`arange(0,reg_max-1)`，容差 1e-6）；
- `reg_max` 由此权重形状反推，随后校验 `Reshape` 目标形状 = `dfl_reshape_in_shape/dfl_reshape_out_shape()`；
- 跨尺度拼接（`Concat`，axis ∈ {1,2,-1}）的入边序 = 尺度序；每个入边是 `Reshape[0|1,4*reg_max,-1]`。

识别到后**整段丢弃**：库内 `detect_head` 输出的是 raw 分布（`[Σ(4*reg_max+nc)×Hs×Ws]`），
DFL 解码由 `DetectHeadOperator::dfl_decode` / `post_processor` 承担。这不是"静默跳过"，
而是"认出这是 DFL 表达并按融合语义还原成 raw 输出"。

### 4.4 官方 decode 段的吸收（dist2bbox × stride）

ultralytics 8.2+ 在 DFL 之后还有一段解码：

```
dbox → Slice/Slice(lt,rb) → Sub/Add(anchor∓d) → Add(中心×2)/Div(÷2) → Sub(wh)
     → Concat(c_xy|wh) → Mul(×strides) → 与 cls.sigmoid() 拼接
```

它引用的 `Shape/Gather/Slice/Constant` 等还用于 anchor 点与 stride 张量的动态生成。识别规则：

1. 从 box 分支往回做**有界吸收**：只沿 `{Constant, Shape, Gather, Slice, Sub, Add, Div, Mul, Concat}`
   这一集合内的算子走（见实现里的 `is_decode_op`；依据是仓内真实图的实测构成）；
2. 该区域的**外部数据源必须恰好一个**，且它就是 DFL 出口（否则 `unrecognized_pattern` 并打印外部源清单）；
3. 吸收到的 `Constant` 节点一并标记消费；区域节点数写进 `detect_head_info::dropped_decode_nodes`。

于是 `detect.segment_dropped=true`；若图里 DFL 之后**没有**这段（本库导出的标准图正是如此），
`dropped_decode_nodes = 0`、`decode_segment_dropped = false`，直接以 DFL 出口当 box 分支。

一次额外的结构校验：静态输入 `[1,3,S,S]` 且 `S%32==0` 时，DFL 出口的 anchor 数必须等于
`Σ_{s∈{8,16,32}} (S/s)²`（640 → 8400），否则报 `unsupported_variant`（挡住四尺度 P2 头等变体）。

### 4.5 BN 恒等化（三种情形）

| 标准图上的事实 | 识别处理 |
|----------------|----------|
| Conv 之后**没有** BatchNormalization（ultralytics 导出已把 BN 熔进 Conv） | 内部仍建 `batch_norm` 算子，参数取 `bn_identity_scale(c, 1e-5)`（γ=√(1+ε)）、`bn_zeros`（β、μ）、`bn_ones`（σ²）；`detect.identity_bn_synthesized = true` |
| 有 BN 且 `graph_ir::is_identity_bn()` 成立 | 与上一行同一组恒等参数；`identity_bn=false`（但数值等价） |
| 有 BN 但**非恒等**（本库 `as_is` 导出的自训模型） | 如实搬运 γ/β/μ/σ² 与节点 `epsilon`（≠1e-5 时写 `eps` 配置键）；不猜 |

恒等公式与来源见 [ultralytics_model_loading.md §3.2](../../ultralytics_model_loading.md) 与
[onnx_export.md §6](./onnx_export.md)：库内 BN 缺省 `eps=1e-5`，取 γ=√(1+ε)、β=μ=0、σ²=1
⇒ `y = √(1+ε)·x/√(1+ε) = x`（位级恒等）。

### 4.6 bottom-up 跳连接线

跳连**完全由图边还原**，不按节点名猜、也不抄任何参考拓扑：

- 顶层 `Concat` 的入边顺序即内部 `concat` 的数据输入顺序（写进 `connections` 的顺序）；
- `connections` 全 `input_index = -1`：`DAGBuilder::get_dependencies` 对同值做 stable_sort
  ⇒ 实际输入序 = 本模块写出的列表出现序，与 [ultralytics_model_loading.md §4](../../ultralytics_model_loading.md) 的既成口径一致；
- 图输入不写 `Connection`（无父边 = 吃图唯一外部输入），与 `checkpoint_io` 的 D 方案同口径。

于是官方 bottom-up 的两处 skip（`concat_3 ← c2f_5`、`concat_4 ← sppf`）靠结构自然还原，
不依赖 `model.N` 命名。

### 4.7 权重与参数序

| 对象 | 变换 | 复用件 |
|------|------|--------|
| 卷积权重 | 标准 `[O,I,K,K]` → 库内 `[O, I*K*K]`（im2col 行序） | `graph_ir::conv_weight_from_onnx()` |
| 卷积偏置 | 缺省补零（库内 `conv2d` 恒有 bias Parameter） | — |
| BN γ/β | 写进 `batch_norm` 算子的两个 `Parameter` | — |
| BN μ/σ² | 写进 `running_mean/running_var`（不进 `params`） | 遍历契约见下 |
| 复合算子参数 | **递归序**：与 `OperatorBase::parameters()` 一致 | 见下 |

复合算子的参数序（与 `CompositeOperator::parameters()` 的递归收集同序，也是
[ultralytics_model_loading.md §3.3](../../ultralytics_model_loading.md) 的既有约定）：

```
c2f        : cv1.w/b,γ/β | (m[j].cv1.w/b,γ/β, m[j].cv2.w/b,γ/β)×n | cv2.w/b,γ/β        （8+8n 张量）
sppf       : cv1.w/b,γ/β, cv2.w/b,γ/β                                                （4 张量）
detect_head: 每尺度 (cls: cbs1, cbs2, tail(w/b)) 然后 (reg: rbs1, rbs2, tail(w/b))     （depth=3 时 20/尺度）
```

BN running 统计的**遍历契约**：与 `checkpoint_io.cpp` 的 `collect_bn_in_tree` 同一条——
BN 自身非复合、命中即停；复合按 `sub_operators()` 顺序 DFS，序号 `k` = 首次命中序。
`apply_recognized_weights` 用同一 DFS 回填 `BatchNormOperator::set_running`，并在数量不一致时
确定性失败（不去猜哪个 BN 对应哪份统计）。

### 4.8 结构参数派生

| 内部算子 | 参数 | 来源 |
|----------|------|------|
| `conv2d` | `in_channels/out_channels/kernel_size/stride/padding` | 权重形状 + `kernel_shape/strides/pads` 属性（要求 pads 四边相等且 = (k-1)/2、dilations={1,1}、group=1） |
| `batch_norm` | `num_features`（+ 非缺省时的 `eps`） | γ 元数 / 节点 `epsilon` |
| `c2f` | `in_channels/out_channels/n/shortcut` | cv1 输入通道 / cv2 输出通道 / Concat 入数−2 / 是否出现残差 `Add` |
| `sppf` | `in_channels/out_channels/kernel_size/mid_channels` | cv1 输入/cv2 输出/MaxPool 核/cv1 输出 |
| `concat` | `dim=1` | 顶层 Concat 的 axis（只接受 1） |
| `upsample` | `mode="nearest"、scale_factor=2` | Resize 属性与 scales 常量 |
| `detect_head` | `in_channels_list/num_classes/reg_max/branch_depth/cls_branch_channels/reg_branch_channels` | 分支首层输入通道 / cls 尾输出 / anchor 权重的 reg_max / 分支层数 / 两分支首层输出通道 |

`in_channels_list`、`cls_branch_channels`、`reg_branch_channels` 由**权重形状**逐尺度反推，
不套用任何公式——这正是 ultralytics 三尺度共用中间宽、而首层输入随尺度变化的实际情形。

## 5. 与导出侧的对称性

「不漂移」靠三条硬绑定，而不是靠注释：

| 绑定 | 导出侧（T2） | 识别侧（T3） |
|------|--------------|--------------|
| 算子映射表 | `op_expand_table()` / `expand_sequence()` 决定写哪些标准算子 | 分派这些条目并**反查同两个函数**做序列自证（`verify_sequence`），不一致即 `serialization_error` |
| 属性名 | 写 `std_attr::kKernelShape/kStrides/kPads/kDilations/kGroup/kEpsilon/kAxis/kPerm/…` | 读同一批常量 |
| 结构形状 | `detect_reg_flat_shape/detect_cls_flat_shape/dfl_reshape_in_shape/dfl_reshape_out_shape/upsample_scales` | 按同一批常量匹配（且接受 batch 维 0/1 两种写法） |
| 权重布局 | `conv_weight_to_onnx`（库内 → OIHW） | `conv_weight_from_onnx`（OIHW → 库内，同一套下标映射） |
| BN 恒等 | `bn_identity_scale/bn_zeros/bn_ones` | 同一批函数；判定用 `is_identity_bn` |
| DFL 锚点 | `dfl_anchor(reg_max)` 作为 1×1 Conv 权重 | 逐元素比对同一函数 |

**往返用例**（`test_ultralytics_recognizer::standard_form_roundtrip_matches_fused_forward`）：
用本库自己的 T2 双形态导出得到标准图 → 识别器还原 → 两臂前向（直跑融合图 vs 往返臂）
逐元素比较；实测 **5,796 元素、最大差 0**（要求 ≤1e-5）。这条用例不依赖任何真实模型资产。

一处**有意的非对称**（不是缺陷）：标准图的 `detect_head` 输出是官方语义
（DFL 已解码 + cls 已 sigmoid + 跨尺度拼接 + 官方还会 ×stride），而库内 `detect_head` 输出
raw 分布。识别器只还原到 raw 语义，其后的解码交给 `post_processor`。详见
[onnx_export.md §4](./onnx_export.md)。

## 6. 支持面（明确不保证）

**只保证 yolov8 检测系列**：三尺度（stride 8/16/32）Detect 头 + C2f + SPPF + 两次 nearest ×2
上采样；卷积只用 1×1/s1 与 3×3/s1|s2、无膨胀、无分组；BN 在推理态。

| 明确不支持 | 现状 |
|------------|------|
| yolov8-seg / pose / OBB（多输出头、额外 proto/mask 分支） | 图输出不是单路 `Concat` ⇒ `unsupported_variant`/`unrecognized_pattern` |
| 其他 backbone（ResNet、EfficientNet…）或非 C2f 的 neck | 顶层出现未登记算子/形态 ⇒ `unrecognized_pattern` |
| 四尺度（P2）检测头 | `scales != 3` ⇒ `unsupported_variant`；anchor 总数自洽校验同样会拦 |
| 动态 batch > 1 的图、多图输入/多图输出 | `unsupported_variant` |
| 非 ×2 / 非 nearest / 非 asymmetric 的上采样、带 roi 的 Resize | `unsupported_variant` |
| 膨胀卷积、分组卷积、非对称 padding、非方形核 | `bad_attribute` |
| 训练态图（含 BN 的 batch 统计分支、loss 子图） | 属于不同任务，不在识别范围 |

对不支持的输入，**行为是确定性报错 + 逐节点清单**，绝不产出"看起来能用"的近似结构。

## 7. 错误码与未识别节点清单

### 7.1 状态码 → `mylib::error_code`

| `recognizer_status` | `error_code` | 典型触发 |
|---------------------|--------------|----------|
| `ok` | `success` | 识别完成 |
| `empty_graph` | `invalid_argument` | 没有 graph / 没有节点 / 节点为空 |
| `fused_graph_input` | `invalid_argument` | metadata `mylib_graph_form=fused`，或节点 `domain` 非空（`mylib` 融合图） |
| `unsupported_op` | `unsupported` | 节点算子不在 `graph_ir::allowed_std_ops()` |
| `unrecognized_pattern` | `unsupported` | 算子合法但拓扑不构成已登记形态（含：图输出不是 `Concat(dbox, cls)`、Mul 不是 SiLU、c2f 的 Concat/Split 接线不符、检测头 cls/reg 吃不同特征图、分支入口只被一个节点消费…） |
| `unsupported_variant` | `unsupported` | 多输入/多输出图、非三尺度检测头、分支深度非 1/3、非 nearest×2 上采样、anchor 总数与三尺度假设不符 |
| `bad_attribute` | `serialization_error` | 属性非法：pads 不对称、dilations≠{1,1}、group≠1、padding 与核不符、Reshape 目标形状不符、DFL 锚点权重不是 arange、通道链不连续 |
| `bad_tensor` | `serialization_error` | 权重/常量缺失或不可读为 float/int（如动态权重、非静态 shape） |
| `leftover_nodes` | `unsupported` | 识别完成后仍有节点未被消费 |

`load_ultralytics_onnx` 在**读盘阶段**失败时返回 `parse_error`（文件不存在或不是合法 ONNX）。

### 7.2 清单语义

- 失败时 `recognizer_report::unrecognized` **非空**：至少含首个失败节点（`name/op_type/reason`）；
  `leftover_nodes` 时还会把**每一个**剩余节点逐条列出（理由统一为"未被任何识别规则消费"）；
- `recognizer_report::detail` 是首个失败点的完整说明（拼进 `result.message()`，前缀带状态名）；
- 成功时 `unrecognized` 被清空，且保证 `consumed_nodes == node_count`。

## 8. 与仓内真实 yolov8n.onnx 的实测

夹具：`tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx`（262 节点 / 127 initializer /
3,151,904 参数 / opset 12 / ir 7 / `images [1,3,640,640]` / `output0`），对照产物为离线脚本的
转换结果，即 `examples/yolov8_demo/res/models/yolov8n-office-old/` 的配对两件套
（`yolov8n-office-old.onnx` + `yolov8n-office-old_config.json`）；同级的 `yolov8n-office/` 是
官方模型直出（只有 `yolov8n-office.onnx`、没有 config），走 T3 识别器直读、不参与两臂对拍。

| 指标 | 实测值 |
|------|--------|
| 节点消费 | 262 / 262（`consumed_nodes == node_count`） |
| 识别出的内部算子 | 37 个：`conv2d×7, batch_norm×7, silu×7, c2f×8, sppf×1, concat×4, upsample×2, detect_head×1` |
| 恒等 BN | 57 组（与 T2 手册 §8.1 的"恒等 BN 57"同数） |
| 官方 decode 段丢弃 | 15 节点（`Shape/Gather/Slice/Sub/Div/Add/Mul/Concat` + `Constant`） |
| detect 摘要 | `nc=80, reg_max=16, scales=3, branch_depth=3, in_channels=[64,128,256]` |
| 权重张量数（detect_head） | 60（3 尺度 × 20） |
| 两臂 raw 输出 | 各 302,400 元素（= `(4*16+80) × (40²+20²+10²)`），**最大差 0** |
| 两臂检测框 | 各 1 个；类别一致、坐标最大差 0、分数最大差 0；最高分 0.123716 |
| 往返（T2 标准图 → 识别） | 输出 5,796 元素，融合图臂 vs 往返臂**最大差 0** |

> 302,400 = 144 × 2,100：`2,100 = 40²+20²+10²` 是 320 输入下三尺度 anchor 数。
> 真实模型对运行尺寸无硬约束（stride 32 整除即可），用例取 320 只为省时。

## 9. 测试与 skip 语义

用例文件：`tests/ai/neural_network/test_ultralytics_recognizer.cpp`（5 个用例）。

| 用例 | 覆盖 |
|------|------|
| `recognize_real_yolov8n_and_detect` | 质量门 1+2：真实图直读 → 结构断言 → 落盘 → 引擎加载 → `predict` 出框 → 与离线脚本产物两臂逐元素 + 逐框对拍 |
| `recognize_rejects_fused_graph` | 质量门 3：库内融合图 → `invalid_argument` / `fused_graph_input`，清单 23 条非空 |
| `recognize_rejects_unsupported_op` | 质量门 3：`Attention` 节点 → `unsupported` / `unsupported_op`，清单 1 条 |
| `recognize_rejects_unrecognized_pattern` | 质量门 3：`Conv→Sigmoid` 合法算子但非检测头 → `unsupported` / `unrecognized_pattern`，清单非空 |
| `standard_form_roundtrip_matches_fused_forward` | §5 对称性：T2 标准图 → 识别 → 前向 ≤1e-5（**不依赖真实模型**） |

「真实模型缺失时显式 skip」：`yolov8n.onnx` 与 office 目录都在 `.gitignore` 的 `res/` 规则下、
**不入库**（clean clone 必然没有）。B 臂产物目录与文件名**固定**为配对产物
`yolov8n-office-old/`（`yolov8n-office-old.onnx` + `yolov8n-office-old_config.json`）；
同级的 `yolov8n-office/` 是官方模型直出、无 config，不能配对。缺失时用例打印

```
[SKIP] 真实模型不存在：<绝对路径>（该文件未入库，需要时从备份/训练产物放入）
[SKIP] 本用例的断言未执行（真实模型资产缺失，不是通过、也不是失败）
```

后正常返回：**不硬红、也不算通过**（不执行任何断言）。资产就位时照旧跑完全部断言。

**路径编码坑（本仓特有）**：工作区路径含中文（`E:/文档/…`），MSVC 的窄字符文件 API 按 ANSI
代码页（936）解释路径，而 `SOURCE_DIR` 是 UTF-8 ⇒ 直接用 `std::string` 调
`std::filesystem::exists` / `std::ifstream` 会误判"文件不存在"。用例统一走
`fs_path_utf8()`（UTF-8 → `std::filesystem::path` 宽字符）与 `parser::onnx::parse_from_file`
（其内部同样转换）；`ConfigParser::parse_network(const std::string&)` 是窄字符实现，故 B 臂
配置改成"读文本 + `ConfigParser::parse_json`"。

验证命令（只跑本任务相关目标，不跑全量）：

```
cmake --build build --config Release --target mylib_ai_neural_network \
      test_ultralytics_recognizer test_onnx_standard_export test_onnx_format test_checkpoint
ctest --test-dir build -C Release -R "test_ultralytics_recognizer|test_onnx|test_checkpoint" --output-on-failure
```

实测结果：`test_ultralytics_recognizer` 5/5、`test_onnx_format` 7/7、
`test_onnx_standard_export` 7/7、`test_checkpoint` 20/20、`test_onnx`（parser）4/4，
ctest 过滤 5 个目标全绿。

## 10. 示例

### 10.1 库内直读（推荐）

```cpp
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"
#include "AI/neural_network/inference/inference_engine.h"

using namespace AI::neural_network;

ensure_built_in_registered();   // 算子注册表（与其它组网入口相同前置）

namespace onnx_std = versioning::onnx;
onnx_std::recognizer_report report;
auto rec = onnx_std::load_ultralytics_onnx("res/models/yolov8n/yolov8n.onnx", &report);
if (!rec.ok()) {
    // 不静默降级：打印状态码 + 逐节点未识别原因
    std::cerr << rec.message() << "\n";
    for (const auto& u : report.unrecognized) {
        std::cerr << "  - " << u.name << " (" << u.op_type << "): " << u.reason << "\n";
    }
    return;
}

// ① 走磁盘（可直接复用 InferenceEngine::load 的既有校验）
onnx_std::save_recognized_onnx(rec.value(), "yolov8n_mylib.onnx");
inference::InferenceEngine engine;
engine.build_dag(rec.value().config);
engine.set_training(false);
engine.load("yolov8n_mylib.onnx");

// ② 或走内存（自行建 DAG 后施权，不落盘）
// auto dag = runtime::DAGBuilder::build(rec.value().config);
// onnx_std::apply_recognized_weights(rec.value(), dag.value()->operators);
```

后处理元数据从 `rec.value().detect`（`num_classes/reg_max/scales`）与
`config.operators` 里的 `detect_head` 参数（`in_channels_list/strides`）填，见
[ultralytics_model_loading.md §5](../../ultralytics_model_loading.md)。

### 10.2 与离线脚本的关系

离线脚本 `convert_yolov8n.py`（源树已不含，仅历史构建产物 `build/bin/**` 里留存副本）仍可用于
"一次性把官方权重转成库内产物目录"（`.onnx` + `_config.json` + `class_name.txt`）。库内直读只需
`.onnx`；`class_name.txt` 属于部署清单，不在本模块职责内。

## 11. 已知限制与维护须知

1. **不认名字**：识别规则里没有 `model.22.cv2` 之类的字符串判断；接线、通道、分支深度全部由图结构
   与权重形状还原。改回归测试时也不要引入按名字断言。
2. **decode 段吸收是白名单**：`is_decode_op` 列的算子集合来自仓内真实图实测。若 ultralytics
   换了 anchor 生成/解码写法（例如引入 `Expand/Where/Pow`），会得到 `unrecognized_pattern`
   （这是有意的"响亮失败"）：此时应把这些算子加进白名单并补一条回归断言，而不是放宽成"任意算子都可丢"。
3. **三尺度是硬约束**：`scales != 3` 与 anchor 总数自洽校验都会拦。四尺度（P2）需要同时扩
   `detect_head` 的 `strides` 与后处理，属另一个任务。
4. **`concat.dim` / `upsample.mode/scale_factor` 在 DAG 建图路径不被读取**（这两个算子走构造缺省）；
   写进 config 只为与离线脚本产物保持一致，识别侧已把"只支持 axis=1 / nearest×2"做成硬校验，
   不会出现"config 说 4、实际跑 2"的漂移。
5. **参数序是契约**：`recognized_operator::params` 与 `parameters()` 同序、BN running 与
   `collect_bn_in_tree` 同序。改任何复合算子的子算子注册顺序都必须同步本模块与
   `ultralytics_model_loading.md §3.3`；`apply_recognized_weights` 的元数校验会把不一致变成红。
6. **不修改输入模型**：整个识别过程对 `parser::onnx::model` 只读；`apply_recognized_weights` 只写
   目标算子的 `Parameter` 与 BN running，并 `touch()` 递增权重版本号（GPU 驻留缓存据此重传）。

# checkpoint_io

> **模块文件**：`include/AI/neural_network/versioning/checkpoint_io.h` + `src/AI/neural_network/versioning/checkpoint_io.cpp`
> **职责**：检查点多格式导入导出（JSON / YAML / 标准 ONNX），把一组算子的可训练参数权重落盘并按格式特征回读，供 Trainer 与 InferenceEngine 共用。ONNX 侧额外承担**图自描述**（逐算子 attribute、graph.input/output dims、metadata 格式键）。
> **相关手册**：[../training/model_exporter.md](../training/model_exporter.md)、[../inference/inference_engine.md](../inference/inference_engine.md)、[../training/dag_trainer.md](../training/dag_trainer.md)、[onnx/onnx_selfdesc.md](onnx/onnx_selfdesc.md)（属性映射表与维度推断）、[onnx/onnx_network_config.md](onnx/onnx_network_config.md)（单 onnx 重建入口）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 类型定义](#3-类型定义)
- [4. API 参考](#4-api-参考)
- [5. 行为详解](#5-行为详解)
- [6. 完整示例](#6-完整示例)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

CheckpointIO 只做一件事：把算子链的 Parameter 权重写出去、读回来。它不理解网络结构，不做版本迁移（那是 version_router / handler 的事），也不管文件放哪（那是 [model_manager.md](../models/model_manager.md) 的事）。三个格式写出后都能被 load_into 原样回读，save 到 load 的数值回环一致。

| 格式 | 写出 | 读回 | 备注 |
|------|------|------|------|
| JSON | nlohmann::json 文本 | 首字符 `{` 判定 | 浮点高精度，精确回环 |
| YAML | 自研扁平 key: value 文本 | 其余文本路径 | parser/yaml 只有解析没有写入，故自研对称格式 |
| ONNX | 标准 ONNX protobuf | 魔数预筛 | graph 节点=算子、initializer=权重、metadata_props=元数据 + 内嵌 `mylib_config`；节点带**自描述 attribute**、graph.input/output 带 dims |

旧自研 "MYONNX" 文本协议已废弃，写入侧不再产出，读到直接报错提示重新导出。

ONNX 侧的三层自描述（T1 补齐，详见 [onnx/onnx_selfdesc.md](onnx/onnx_selfdesc.md)）：

1. **逐算子 attribute**：按属性映射表写出 `kernel_shape/strides/pads/dilations/groups/axis/scale/num_classes/...` 与通用 `layout`；
2. **graph.input / graph.output 的 dims + elem_type**：input 默认按「首算子输入通道 + `dataset.img_size`」推成 `[1,C,H,W]`（推不出则写符号维度，秩仍写出）；
3. **metadata 格式键**：`mylib_graph_form` / `mylib_attr_schema` / `mylib_operator_count` / `mylib_input_layout`，与既有 `format` / `checkpoint_version` / `mylib_config` / `epoch` / `avg_loss` 并存。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/checkpoint_io.h"
```

命名空间：`AI::neural_network`。

| 依赖 | 用途 |
|------|------|
| `mylib/result.hpp` | mylib::result |
| `core/operator.h` | OperatorBase、Parameter |
| `nlohmann/json.hpp` | JSON 结构构建与解析 |
| `parser/onnx/onnx_parser.h`、`onnx_writer.h` | 标准 ONNX 读写（cpp 内） |
| `operators/batch_norm_operator.h` | BN running 统计的额外序列化（cpp 内） |
| `versioning/onnx/onnx_selfdesc.h` | 属性映射表 + 图输入/输出维度推断（cpp 内） |

⚠️ 序列化层的三处能力约束（T1/T2-Pre 实际踩到并修正，改动都在 parser 层、语义不变）：

- **FLOAT attribute 的 wire type 必须是 5（fixed32）**：`src/parser/onnx_parser.cpp` 的 `read_attribute` case 2 旧实现误判为 `w == 1`，任何标准 FLOAT 属性都会被静默跳过（旧代码从未写过 FLOAT 属性，故是死分支）。T1 起 `epsilon/momentum/scale` 会写，故修正为接受 `w == 5`（并兼容历史 `w == 1`）。
- **FLOATS attribute 不再附带标量 f**：`src/parser/onnx_writer.cpp` 旧实现按 `attribute::has_f()`（FLOAT 或 FLOATS 都为真）写 field 2，会给 FLOATS 属性多写一个协议里不该有的标量。现改为仅 `type == FLOAT` 时写。
- **AttributeProto.type 必须是官方枚举数值**：`parser::onnx::attribute_type` 数值与官方 onnx.proto 的 `AttributeProto.AttributeType` 一一对应（FLOAT=1、INT=2、STRING=3、TENSOR=4、GRAPH=5、FLOATS=6、INTS=7、STRINGS=8、TENSORS=9、GRAPHS=10、SPARSE_TENSOR=11、SPARSE_TENSORS=12、TYPE_PROTO=13、TYPE_PROTOS=14）。解析侧按 protobuf 字段号分派、不读 type 值，故旧数值不影响读回；但写出侧会把枚举值写进 field 20，外部 ONNX 工具据此解释属性。T2-Pre 已把仓内错位的 `sparse_tensor/type_proto = 6/7` 与序列型 `11..17` 修正为官方值；`tests/parser/test_onnx.cpp` 有逐值回归断言（含真实 `yolov8n.onnx` 的 `kernel_shape` 类型 == INTS(7) 只读断言）。

## 3. 类型定义

### 3.1 CheckpointMetadata

```cpp
struct CheckpointMetadata {
    int epoch = 0;          // 保存时的轮次编号（1 基）
    float avg_loss = 0.0f;  // 该轮平均损失
};
```

保存时随权重落盘，本阶段只写不读（load 不消费，恢复训练时调用方自行取用）。

### 3.2 JSON 文件结构

```json
{
  "format": "mylib_ckpt",
  "version": 1,
  "metadata": { "epoch": 12, "avg_loss": 0.35 },
  "operators": [
    { "name": "op_0", "type": "conv2d",
      "params": [ { "shape": [16, 3, 3, 3], "data": [0.1, 0.2] } ] }
  ]
}
```

metadata 节点仅在显式传入时写出，缺省输出与旧版本字节级一致。算子不暴露名字，一律用位置索引 `op_<i>` 标识，回读按顺序回填。

### 3.3 OnnxSaveContext（ONNX 结构上下文）

```cpp
struct OnnxSaveContext {
    const NetworkConfig* config = nullptr;                   // resolved 配置（融合前结构 + 已 resolve 的 nc）
    const std::vector<std::string>* operator_names = nullptr; // 与 ops 等长（融合后拓扑序 dag->operator_names）
    const std::vector<Connection>* connections = nullptr;     // 融合后生效连接（dag_state->connections）
    const std::vector<int64_t>* input_dims = nullptr;         // 图输入维度覆盖（可空；<=0 ⇒ 符号维度）
    const std::vector<int64_t>* output_dims = nullptr;        // 图输出维度覆盖（可空；<=0 ⇒ 符号维度）
    bool write_standard_form = false;                         // T2：同时导出标准算子图（<base>_standard.onnx）
    std::string* standard_path_out = nullptr;                 // T2：输出标准图实际落盘路径（可空）
};
```

| 字段 | 作用 | 缺省行为 |
|------|------|---------|
| `config` | 写 metadata `mylib_config`（resolved NetworkConfig JSON），并向属性映射表提供 `attr_source::config` 的回落来源 | 不写 `mylib_config`，条件属性省略 |
| `operator_names` + `connections` | 多输入节点按 connections 写**真实父边**（D 方案）；同时用于图输出形状传播 | 退化为旧版线性链 |
| `input_dims` / `output_dims` | 显式维度覆盖（demo/推理固定 640 画布时可直接给死） | 自动推断（见 §5.4） |
| `write_standard_form`（T2） | 额外展开并写出**标准算子图** `<base>_standard.onnx`（见 §5.7） | `false` ⇒ 产物与 T1 逐字节一致 |
| `standard_path_out`（T2） | 回传标准图实际路径（调用方不必自己拼文件名） | 不回传 |

`operator_names` 与 `connections` 必须成对提供且与 `ops` 等长，否则 `save_onnx` 返回 `invalid_argument`。

### 3.4 metadata_props 键表（ONNX）

| 键 | 值 | 写出条件 | 语义 |
|----|----|---------|------|
| `format` | `"mylib_ckpt"` | 恒写 | 检查点格式标识（既有，不变） |
| `checkpoint_version` | `"1"` | 恒写 | 检查点版本（既有，不变） |
| `mylib_graph_form` | `"fused"` | 恒写（T1 新增） | 图形态：**本文件**是内部融合图；标准算子图形态取值 `"standard"`，写在另一个文件里（T2） |
| `mylib_attr_schema` | `"1"` | 恒写（T1 新增） | 节点 attribute 的 Schema 版本（= `onnx_selfdesc::kAttrSchemaVersion`） |
| `mylib_operator_count` | 节点数文本 | 恒写（T1 新增） | 读侧可先校验规模再解析 `mylib_config` |
| `mylib_input_layout` | `"image"` / `"sequence"` / `"unknown"` | 恒写（T1 新增） | 图输入布局（首算子 `layout()`） |
| `mylib_config` | resolved `NetworkConfig` JSON | `ctx->config` 非空 | 单 onnx 重建结构的权威来源（既有，语义不变） |
| `mylib_standard_form` | 标准图**文件名**（不含路径） | `ctx->write_standard_form` 为真（T2 新增） | 交叉引用：本融合图对应的标准算子图产物；缺此键 = 未做双形态导出 |
| `epoch` / `avg_loss` | 训练元数据 | `metadata` 非空 | 训练轮次/损失（既有，只写不读） |

## 4. API 参考

### 4.1 三格式导出

```cpp
static mylib::result<void> save_json(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata* metadata = nullptr);
static mylib::result<void> save_yaml(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata* metadata = nullptr);
static mylib::result<void> save_onnx(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata* metadata = nullptr,
    const OnnxSaveContext* ctx = nullptr);
```

### 4.2 通用保存与回读

```cpp
static mylib::result<void> save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path);
static mylib::result<void> save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata& metadata);
static mylib::result<void> load_into(
    const std::string& path,
    const std::vector<std::shared_ptr<OperatorBase>>& ops);
```

| 方法 | 路由规则 |
|------|---------|
| save（两版） | 扩展名 .json→JSON、.yaml/.yml→YAML、.onnx→ONNX、未知扩展名默认 JSON |
| load_into | ONNX 魔数→ONNX；"MYONNX" 前缀→报错；首非空白字符 `{`→JSON；其余→YAML |

load_into 要求 ops 已按与保存时相同的结构与顺序创建（setup 过），函数只回填权重不建网络。

## 5. 行为详解

### 5.1 错误码对照

| 出口 | error_code | message |
|------|-----------|---------|
| 读文件 | io_error | "CheckpointIO: 无法打开文件读取: <path>" |
| 写文件 | io_error | "CheckpointIO: 无法打开文件写入: <path>" / "写入文件失败: <path>" |
| load_into（MYONNX） | serialization_error | "旧 MYONNX 格式已废弃，不再支持读取，请重新导出为标准 ONNX" |
| JSON 解析 | parse_error | "CheckpointIO: JSON 解析失败: <what>" |
| apply_json | serialization_error | "缺少 operators 数组" / "检查点算子数与当前算子数不一致" / "算子缺少 params" / "算子参数数目不一致（op_i）" / "参数元数不一致（op_i param_p）" |
| ONNX 解析 | serialization_error | "ONNX 解析失败: <串>" / "ONNX 模型缺少 graph" |
| load_onnx_into | serialization_error | "ONNX 节点数与当前算子数不一致（文件 X / 当前 Y）" / "ONNX 节点为空（op_i）" / "ONNX 节点类型不一致（op_i: 文件 T / 当前 T）" / "ONNX 算子参数数多于当前算子（op_i）" / "ONNX 缺少 initializer: <name>" / "ONNX 参数无法读取为 float（op_i param_p）" / "参数元数不一致（op_i param_p）" / "ONNX 算子参数数与当前算子不一致（op_i）" |
| BN 统计（ONNX） | serialization_error | "ONNX BN 推理统计不完整 / 无法读取为 float / 长度与通道数不一致 / 回填失败（op_i...）" |
| 节点 attribute 写出 | unsupported | "CheckpointIO: ONNX 属性写出失败（op_i type=T）: onnx_selfdesc: 算子类型未登记属性映射表，拒绝静默导出空属性: T（请先在 versioning/onnx/onnx_selfdesc.cpp 的 op_attr_table() 登记其属性集）" |
| 节点 attribute 写出 | serialization_error | "…必填属性缺失（op_type=T attribute=NAME）" / "…无法读取卷积结构参数（节点类型 T，算子可能未 setup）" 等各类型结构性错误 |
| 图输出形状推断 | invalid_argument | "CheckpointIO: ONNX 图输出维度推断失败: …（连接引用了非前序节点）" |
| save_onnx 写出 | serialization_error | "ONNX 写出失败: <串>" |
| YAML 读回 | 无失败分支 | yaml_text_to_json 恒 success（坏行忽略） |

### 5.2 JSON 路径

save_json 经 build_json 生成结构后 `doc.dump(2)` 两空格缩进写出。apply_json 校验三层：operators 数组存在、算子数一致、每算子参数数目一致、每参数元数（元素个数）一致，任一不符报 serialization_error 并指出 op_i / param_p。权重逐元素 copy 回 Parameter，不校验 shape（只校验元数）。

### 5.3 YAML 路径

自研对称格式：扁平 `key: value` 行，值为逗号分隔序列。

| 键 | 值 |
|----|-----|
| format / version | "mylib_ckpt" / 1 |
| metadata_epoch / metadata_avg_loss | 有 metadata 才写（读回侧忽略未知键） |
| op_count | 算子数 |
| op_i_name / op_i_type / op_i_param_count | 算子标识与参数个数 |
| op_i_param_j_shape / op_i_param_j_data | 逗号分隔 shape / 数据 |

写出用 `setprecision(9)` 保证 float 精确回环。读回逐行解析：空行、`#` 注释、无冒号行跳过；值两端空白与引号剥掉；shape/data 解析失败的单项落 0（split_floats 对坏 token 补 0.0f）。op_count 存在时裁掉多余占位槽。⚠️ YAML 路径对坏行是静默容错，损坏文件可能回读出零填充的权重而不是报错，重要权重建议用 JSON 或 ONNX 校验完备的路径。

### 5.4 ONNX 路径

save_onnx 产出标准 ModelProto：ir_version=7、producer="mylib_neural_network"、opset 标准域 13 + 自定义域 "mylib" v1。graph 名 "checkpoint"，每个权重是一个 float raw_data initializer（名 `op_i_param_p`）。节点连接有两种形态：

- **线性链（无 `ctx`，旧版行为）**：第 0 个输入 "input"，其后接上一节点输出；
- **真实父边（D 方案，`ctx->operator_names` + `connections` 非空）**：数据输入按 `input_index` 升序（-1 排最后、同值保持出现序，复用 `DAGBuilder::get_dependencies` 口径）写成父算子输出名，权重 initializer 追加在数据输入之后。多输入算子（concat / detect_head）因此得到正确入度。

**节点 attribute（T1 补齐）**：每个节点按 [onnx_selfdesc.md](onnx/onnx_selfdesc.md) 的映射表写出
- 通用属性 `layout`（`"image"` / `"sequence"`，取活算子的 `layout()`）；
- 业务结构属性：`conv2d`/`conv_bn_silu` 的 `in_channels/out_channels/kernel_shape/strides/pads/dilations/groups`（+ 融合算子的 `epsilon/momentum`）、`batch_norm` 的 `num_features/epsilon/momentum`、池化的 `kernel_shape/strides/pads/ceil_mode[/count_include_pad]`、`concat` 的 `axis`、`upsample` 的 `scale/mode`、`dense` 的 `in_features/out_features/axis`、`c2f` 的 `in_channels/out_channels/n[+shortcut]`、`sppf` 的 `in_channels/mid_channels/out_channels/kernel_shape/strides/pads`、`detect_head` 的 `num_classes/reg_max/num_scales/in_channels_list/branch_depth[+strides/block_order]`、`attention` 的 `embed_dim/num_heads/head_dim`、`activation` 的 `activation[+alpha]`、布局适配器的 `kind`。

**未登记算子类型 → 直接报错**（`error_code::unsupported`，消息给出类型名与登记入口），绝不写出空 attribute 静默通过。`attr_source::config` 的条件属性（`c2f.shortcut`、`detect_head.strides`、`detect_head.block_order`、激活 `alpha`）只在 `ctx` 带同名 `OperatorConfig` 时才写，缺少时省略并记入 `attr_ctx.omitted`。

**graph.input / graph.output 的 dims + elem_type（T1 补齐）**：

| 情形 | 行为 |
|------|------|
| `ctx->input_dims` 提供 | 原样按该向量写（`<=0` 的元素写成 `dim_param="dynamic"`） |
| 推断（默认） | 首算子 `dense` → `[1, in_features]`；`attention` → `[1, "sequence_length", embed_dim]`；其余 image 算子 → `[1, in_channels, H, W]`，其中 `H=W=config->dataset.img_size`（>0 时；与训练侧 letterbox 目标尺寸同源），否则写 `dim_param="height"/"width"`；`in_channels` 派生不出时写 `dim_param="in_channels"` |
| 无 ops | 秩未知：只写 elem_type；`shape` 字段**仍然写出**，但内容是空 `TensorShapeProto`（`dim` 个数 0 ⇒ rank 0），不是省略 shape 字段。这是预存的 writer 行为（`onnx_writer.cpp` 的 `write_type_tensor` 无条件写 shape 嵌套 message，非 T1 引入）；外部工具据此会读成 rank 0 而非「未知秩」 |
| `ctx->output_dims` 提供 | 原样写 |
| 推断（默认） | 沿 connections 逐节点做形状传播（conv/pooling/upsample/concat/c2f/sppf/dense/detect_head/… 各有规则），取末端节点结果；能定值就定值，定不出写符号维度。yolov8 全图在 640 输入下得到 `[(4*reg_max+nc)*(80²+40²+20²)]` 的 1D 形状 |

elem_type 恒为 FLOAT(1)。

**metadata_props**：既有 `format` / `checkpoint_version` / `mylib_config` / `epoch` / `avg_loss` 语义不变，T1 追加 §3.4 的四个格式键。

算子树内的 BatchNorm 额外序列化推理统计（running 统计不是 Parameter，不挂节点 input，避免破坏参数对应校验）。**2026-10-18 起命名与范围**：

- **新名（save 唯一写出形态）**：`op_{i}_bn_{k}_running_mean` / `op_{i}_bn_{k}_running_var`——i=顶层算子索引，k=该算子树内 BN 的 `collect_bn_in_tree` DFS 首次命中序（save/load 共用同一函数同序，禁止另写遍历）。树内 BN 数 n≥1 全套写出（k=0..n-1）：顶层独立 BN、conv_bn_silu（n=1）、**C2f/SPPF 等多 BN 复合（n>1）一并覆盖**；n=0 不写。多于 1 个 BN 的树在 save 侧不再失败（历史修复轮裁定：跳过会打爆主模型导出，必须全量写）。
- **旧名（load 只读兼容）**：`op_{i}_running_mean/_var`——2026-10-12 R1 形态，仅供历史导出文件回填。

load_onnx_into 的校验比 JSON 更严：节点数、节点类型（op_type 与算子 type() 必须一致）、每节点 input[1..] 与 Parameter 一一对应、initializer 存在且可读 float、元数一致。BN 统计回填规则（纯增量，param 回填循环/格式嗅探/JSON·YAML 分支零触碰）：

| 情况 | 行为 |
|------|------|
| 存在任一新名 `op_{i}_bn_{k}_running_*`（新名优先，旧名并存时忽略） | 解析树：树内无 BN→报错；k 越界/命名非法→报错；k=0..n-1 恰好齐全→逐 BN 按**该内部 BN 自身 gamma 元数**校验长度后 set_running；缺 k 或独缺 mean/var→serialization_error（消息含具体名） |
| 无新名但有旧名 `op_{i}_running_*` | 树内恰 1 BN→校验回填；>1 BN→报错（防手造坏文件）；无 BN→忽略；独缺→报错 |
| 新旧名两缺 | 静默跳过（与历史逐位同——官方 yolov8n 等无 running 名的文件零影响） |

### 5.5 元数据与回环约束

metadata 只在保存侧写入：JSON 的 "metadata" 节点、YAML 的 metadata_epoch/metadata_avg_loss 扁平键、ONNX 的 metadata_props。load_into 不解析不校验它，回读只关心权重。要恢复训练轮次信息，调用方需自行读文件（JSON 可直接 nlohmann 解析）。

⚠️ 由于算子按位置索引标识，网络结构（算子数量、顺序、类型、参数数目）必须与保存时完全一致，否则报错。加载前先用同一份配置 create+setup 算子链（[inference_engine.md §5.2](../inference/inference_engine.md) 的构造语义）。

### 5.6 单 onnx 自重建（无外部 _config.json）

推理侧缺 `<name>_config.json` 时，结构从 ONNX 的 `mylib_config` 重建，入口在库内（不再是 demo 私有逻辑）：

```cpp
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"

auto cfg = versioning::onnx::load_network_config_from_onnx("yolov8n_best.onnx");
if (!cfg.ok()) { /* 旧版导出/外部模型：无 mylib_config，确定性报错 */ }
// 之后照常：InferenceEngine::build_dag(cfg.value()) → CheckpointIO::load_into(同一 onnx)
```

细节见 [onnx/onnx_network_config.md](onnx/onnx_network_config.md)。`save_onnx` 带 `ctx->config` 导出的产物即自足：删掉外部 json 后重建的配置与 json 路径完全一致，前向输出逐元素 ≤1e-5（`test_checkpoint` 的 `onnx_self_rebuild_without_external_json` 用例盯这条）。

### 5.7 双形态导出（T2：融合图 + 标准算子图）

`ctx->write_standard_form = true` 时，`save_onnx` 一次调用产出**两个文件**：

| 产物 | 路径 | 内容 | 用途 |
|------|------|------|------|
| 内部融合图 | `path`（调用方给的路径，语义与 T1 完全一致） | `op_type` = 内部算子名（`conv2d`/`c2f`/…）、`domain="mylib"`、一算子一节点 | 库内自用：`load_network_config_from_onnx` 重建、`load_into` 回填权重、推理 |
| 标准算子图 | `standard_form_path(path)` = `<base>_standard.onnx` | `op_type` 全是标准 ONNX 算子（`Conv`/`BatchNormalization`/`Sigmoid`/`Mul`/`Split`/`Concat`/`MaxPool`/`Resize`/`Gemm`/`Softmax`/`Reshape`/`Transpose`），`domain` 空 | 对外互操作：外部执行器/可视化工具可直接打开 |

执行顺序与失败语义（有意设计）：

1. **先构建标准图**（`build_standard_graph`，纯内存）——内部类型不支持展开、算子未 setup、缺必需 config 字段时**在此失败**，此时融合图还没写，磁盘上不留"半成品"；
2. 再写融合图；3. 最后写标准图。

融合图 side 只多一个 metadata 键 `mylib_standard_form`（值为标准图**文件名**），用于把两个产物关联起来；其余键与节点/权重布局与 T1 逐字节一致（不做双形态导出时连这个键都不写）。标准图的形态与语义见 [onnx/onnx_export.md](onnx/onnx_export.md)。

> ⚠️ **为什么是两个文件而不是"一个文件多 graph"**：ONNX `ModelProto` 只有**一个** `graph` 字段，没有同构多图容器；把标准图塞进 `graph.attribute`（GraphProto 属性）或子图会被外部工具当成「某个算子的属性」而不是模型，还会污染融合图字节。两文件方案同时满足三件事：融合图产物零变化（T1 重建路径一字不动）、标准图可被外部工具直接打开、两形态靠 metadata 互指。

`standard_form_path` 的命名规则：`"a/model.onnx"` → `"a/model_standard.onnx"`；不以 `.onnx` 结尾时直接追加 `_standard.onnx`。

## 6. 完整示例

示例未在本环境编译，属源码推导。

### 6.1 保存（带元数据）并回读

```cpp
#include "AI/neural_network/versioning/checkpoint_io.h"

#include <memory>
#include <vector>

using namespace AI::neural_network;

void checkpoint_roundtrip(
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {

    CheckpointMetadata meta;
    meta.epoch = 12;
    meta.avg_loss = 0.35f;

    // 按扩展名路由：.json / .yaml / .onnx，未知扩展名默认 JSON
    auto saved = CheckpointIO::save(ops, "weights_best.json", meta);
    if (!saved.ok()) return;

    // 回读：同一结构的算子链
    auto loaded = CheckpointIO::load_into("weights_best.json", ops);
    (void)loaded;
}
```

### 6.2 显式三格式导出

```cpp
#include "AI/neural_network/versioning/checkpoint_io.h"

using namespace AI::neural_network;

void export_three(const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    CheckpointIO::save_json(ops, "ckpt.json");
    CheckpointIO::save_yaml(ops, "ckpt.yaml");
    CheckpointIO::save_onnx(ops, "ckpt.onnx");  // 标准 ONNX，含 BN running 统计
}
```

### 6.3 带结构上下文导出（自描述 + 单文件自重建）

```cpp
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"

using namespace AI::neural_network;

// 训练侧导出（与 DAGTrainer::run 的 onnx_ctx 同构）：
// config = resolve 后配置（含实测 nc），names/connections = 融合后生效拓扑
void export_self_described(const NetworkConfig& resolved,
                           const std::vector<std::shared_ptr<OperatorBase>>& dag_ops,
                           const std::vector<std::string>& names,
                           const std::vector<Connection>& conns) {
    OnnxSaveContext ctx;
    ctx.config = &resolved;
    ctx.operator_names = &names;
    ctx.connections = &conns;
    // 想让 input dims 与训练画布强绑定时可显式覆盖（缺省按 dataset.img_size 推断）
    const std::vector<int64_t> in_dims = {1, 3, 640, 640};
    ctx.input_dims = &in_dims;

    CheckpointIO::save_onnx(dag_ops, "model_best.onnx", nullptr, &ctx);
}

// 推理侧加载（不需要任何外部 _config.json）
void load_without_config(const std::string& onnx_path) {
    auto cfg = versioning::onnx::load_network_config_from_onnx(onnx_path);
    if (!cfg.ok()) return;                       // 缺 mylib_config → serialization_error
    // InferenceEngine engine; engine.build_dag(cfg.value()); engine.load(onnx_path);
}
```

## 7. 常见问题

**Q：load_into 报"算子数不一致"，网络没改过？**
A：检查加载时的算子链是否和保存时同构造路径。DAG 模式与线性链模式的算子序列可能不同（[inference_engine.md §5.3](../inference/inference_engine.md)），dag_trainer 的检查点固定走 JSON 带元数据。

**Q：旧的 MYONNX 文件怎么办？**
A：读取直接报 serialization_error 并提示重新导出。需要抢救数据时用旧版本程序转存为标准 ONNX 或 JSON。

**Q：YAML 和 JSON 数值回环精度一样吗？**
A：一样，都按 float 精确回环。YAML 写出用 9 位有效数字（float 往返所需的精度），JSON 由 nlohmann 高精度序列化。

**Q：metadata 保存后能自动恢复训练轮次吗？**
A：不能，本阶段只写不读。checkpoint 文件里的 metadata 需要调用方自行解析（JSON 直接读 "metadata" 节点）。

**Q：BN 的 running_mean/running_var 在 JSON/YAML 里有吗？**
A：没有。JSON/YAML 只序列化 Parameter；BN 推理统计仅 ONNX 路径额外保存（`op_{i}_bn_{k}_running_*` initializer，见 §5.4）。用 JSON 检查点恢复推理态 BN 统计需要走训练侧的其他通道（或改用 ONNX 导出）。

**Q：未知扩展名的文件 save 会报错吗？**
A：不会，默认按 JSON 写出。load_into 的格式判定看内容不看扩展名，仍能读回。

**Q：为什么每个节点都有一条 `layout` 属性？**
A：仓内同名算子可能出现在两种布局契约下（image / sequence），且 attribute 是节点级的唯一自描述载体。`layout` 保证任何节点至少有这条语义，也避免"该类型没有业务超参就等于没有自描述"的空白（`silu`/`_channel_slice` 这类算子只有 `layout`）。

**Q：导出新算子类型时为什么直接失败？**
A：这是 T1 的刻意约束：未在 `versioning/onnx/onnx_selfdesc.cpp` 的 `op_attr_table()` 登记的类型一律 `unsupported` 报错，防止"看起来导出了、其实什么都没描述"的静默降级。新增算子时在该表登记属性集（name/kind/source/required/meaning）即可。

**Q：`c2f.shortcut`、`detect_head.strides` 为什么有时缺失？**
A：它们是 `attr_source::config` 的条件属性——活算子没有公开访问器，只能从同名 `OperatorConfig` 取。`save_onnx` 没带 `ctx->config`/`operator_names` 时就没有来源，此时省略（记入 `attr_ctx.omitted`），不臆造默认值。需要完整自描述就带上下文导出。

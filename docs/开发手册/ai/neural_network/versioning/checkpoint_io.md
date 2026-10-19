# checkpoint_io

> **模块文件**：`include/AI/neural_network/versioning/checkpoint_io.h` + `src/AI/neural_network/versioning/checkpoint_io.cpp`
> **职责**：检查点多格式导入导出（JSON / YAML / 标准 ONNX），把一组算子的可训练参数权重落盘并按格式特征回读，供 Trainer 与 InferenceEngine 共用。
> **相关手册**：[../training/model_exporter.md](../training/model_exporter.md)、[../inference/inference_engine.md](../inference/inference_engine.md)、[../training/dag_trainer.md](../training/dag_trainer.md)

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
| ONNX | 标准 ONNX protobuf | 魔数预筛 | graph 节点=算子、initializer=权重、metadata_props=元数据 |

旧自研 "MYONNX" 文本协议已废弃，写入侧不再产出，读到直接报错提示重新导出。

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
    const CheckpointMetadata* metadata = nullptr);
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

save_onnx 产出标准 ModelProto：ir_version=7、producer="mylib_neural_network"、opset 标准域 13 + 自定义域 "mylib" v1。graph 名 "checkpoint"，节点线性串联（第 0 个输入 "input"，其后接上一节点输出），每个权重是一个 float raw_data initializer（名 `op_i_param_p`）。metadata_props 写 format/checkpoint_version，传入 metadata 时再写 epoch/avg_loss。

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

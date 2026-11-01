# onnx_network_config

> **模块文件**：`include/AI/neural_network/versioning/onnx/onnx_network_config.h` + `src/AI/neural_network/versioning/onnx/onnx_network_config.cpp`
> **职责**：库内公共入口——从**单个 ONNX 文件**重建 `NetworkConfig`（读 `metadata_props["mylib_config"]` → `ConfigParser::parse_json`），使推理侧不再依赖外部 `<name>_config.json`。
> **相关手册**：[../checkpoint_io.md](../checkpoint_io.md)（写出侧 / `mylib_config` 来源）、[onnx_selfdesc.md](onnx_selfdesc.md)（节点自描述）、[../../inference/inference_engine.md](../../inference/inference_engine.md)（`build_dag` + `load`）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. API 参考](#3-api-参考)
- [4. 行为与错误码](#4-行为与错误码)
- [5. 完整示例](#5-完整示例)
- [6. 相关方与后续](#6-相关方与后续)
- [7. 常见问题](#7-常见问题)

## 1. 模块定位

训练侧 `DAGTrainer::run` 导出时把 resolved `NetworkConfig` 序列化进 `metadata_props["mylib_config"]`（`OnnxSaveContext::config`）；这段"从 onnx 读回结构"的重建逻辑此前只存在于 `examples/yolov8_demo/run_yolov8.cpp`（demo 私有、不可复用）。T1 把它下沉成本模块的公共入口，行为等价，额外收敛了错误码与文案。

由此得到的**单文件自足**能力：

```
<name>_best.onnx  ──load_network_config_from_onnx()──►  NetworkConfig
                  └─CheckpointIO::load_into()/InferenceEngine::load()──►  权重
```

删掉外部 `<name>_config.json` 后，重建出的配置与 json 路径完全一致，前向输出逐元素 ≤1e-5（`test_checkpoint` 的 `onnx_self_rebuild_without_external_json` 用例，权重以固定种子初始化为非平凡值，另加"输出非全零"的反假通过断言）。

设计约束：

- **只读**：不解析权重、不改 `model`；拿到 `NetworkConfig` 后由调用方自行 `build_dag` + `load`；
- **无回退、不猜**：缺 `mylib_config` 时给确定性错误，绝不返回"看似可用"的空配置；
- 全程 `mylib::result`，不抛异常。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"
```

命名空间：`AI::neural_network::versioning::onnx`。

| 依赖 | 用途 |
|------|------|
| `parser/onnx/onnx_parser.h` | `parse_from_file` 读盘解析（cpp 内） |
| `AI/neural_network/core/config.h` | `NetworkConfig`、`ConfigParser::parse_json` |
| `mylib/result.hpp` | 错误传播 |

`inline constexpr const char* kMyLibConfigMetadataKey = "mylib_config";` —— 与 `checkpoint_io` 写出侧同一常量口径，改动需两侧同步。

## 3. API 参考

```cpp
namespace AI::neural_network::versioning::onnx {

// 内嵌配置键名
inline constexpr const char* kMyLibConfigMetadataKey = "mylib_config";

// 从已解析模型重建（避免调用方重复读盘 / 可在已有 model 上复用）
mylib::result<NetworkConfig> network_config_from_onnx_model(const parser::onnx::model& m);

// 从文件重建（读盘 + 解析 + 上者）
mylib::result<NetworkConfig> load_network_config_from_onnx(const std::string& onnx_path);

} // namespace AI::neural_network::versioning::onnx
```

| 出口 | error_code | message |
|------|-----------|---------|
| 文件读不了/解析失败 | `parse_error` | "onnx_network_config: 无法解析 ONNX 文件: `<path>`（<parser 错误串>）" |
| 模型缺 graph | `serialization_error` | "onnx_network_config: ONNX 模型缺少 graph，无法重建 NetworkConfig" |
| 缺 `mylib_config` | `serialization_error` | "onnx_network_config: ONNX 缺少 metadata 键 mylib_config（旧版导出或外部模型不含内嵌结构），无法重建 NetworkConfig；请重新训练导出，或改用外部 `<name>_config.json`（文件: `<path>`）" |
| 内嵌 JSON 非法 | 透传 `ConfigParser::parse_json` 的错误码 | "onnx_network_config: 内嵌 mylib_config 解析失败: <message>（文件: `<path>`）" |

## 4. 行为与错误码

1. `parse_from_file(onnx_path)` —— 复用仓内标准 ONNX 解析器（零第三方依赖）；
2. `model.get_metadata("mylib_config")` —— 键缺失或空串 → `serialization_error`（**不**尝试从图结构猜配置）；
3. `ConfigParser::parse_json(...)` —— 解析失败透传原始错误码并附文件名；
4. 成功返回 `NetworkConfig`（`operators/connections/loss/dataset/operator_fusion` 与导出时的 resolved 配置逐字段一致）。

读取优先级（本轮只落地第 1 条）：**① 内嵌 `mylib_config`（本模块）→ ② 标准算子图结构识别（`ultralytics_recognizer`，T3）**。仓内真实 ultralytics `yolov8n.onnx` 属于第 ②类（没有 `mylib_config`），故现在调用本入口会得到上面那条确定性错误——这是预期行为，T3 会新增识别器路径而不是改本模块的回退语义。

## 5. 完整示例

```cpp
#include "AI/neural_network/versioning/onnx/onnx_network_config.h"
#include "AI/neural_network/inference/inference_engine.h"

using namespace AI::neural_network;

// 推理侧：只有 onnx，没有 <name>_config.json
mylib::result<inference::InferenceEngine> make_engine(const std::string& onnx_path) {
    auto cfg = versioning::onnx::load_network_config_from_onnx(onnx_path);
    if (!cfg.ok()) {
        return mylib::result<inference::InferenceEngine>::failure(cfg.error(), cfg.message());
    }
    inference::InferenceEngine engine;
    auto built = engine.build_dag(cfg.value());
    if (!built.ok()) return mylib::result<inference::InferenceEngine>::failure(
        built.error(), built.message());
    engine.set_training(false);            // 推理态：BN 用 running 统计
    auto loaded = engine.load(onnx_path);  // 权重仍来自同一个 onnx
    if (!loaded.ok()) return mylib::result<inference::InferenceEngine>::failure(
        loaded.error(), loaded.message());
    return mylib::result<inference::InferenceEngine>::success(std::move(engine));
}
```

demo 侧（`examples/yolov8_demo/run_yolov8.cpp`）已改为：

```cpp
// 缺失 <name>_config.json 时的回退：库内入口（原内联逻辑已删除）
auto rebuilt = versioning::onnx::load_network_config_from_onnx(model_file.value().string());
if (rebuilt.ok()) { net_config = std::move(rebuilt.value()); have_config = true; }
```

## 6. 相关方与后续

| 相关方 | 关系 |
|--------|------|
| `examples/yolov8_demo/run_yolov8.cpp` | 唯一调用方（缺配置回退）；不再自己 include `parser/onnx` |
| `versioning/checkpoint_io.cpp` | 写出侧：`OnnxSaveContext::config` 非空才写 `mylib_config` |
| `inference/inference_engine` | 消费方：`build_dag(config)` + `load(onnx)` |
| T3 `ultralytics_recognizer` | 未来第 ②条路径：标准算子图识别成内部融合 DAG（不改变本模块"缺键即报错"的语义） |

## 7. 常见问题

**Q：为什么不用外部 `_config.json` 也行？**
A：训练导出的 onnx 自带 `mylib_config`（resolved 配置 JSON），与外部 json 是同一份数据的两个落点。二者冲突时以调用方给的为准：demo 先读外部 json，缺了才走本入口。

**Q：重建出来的配置能直接 `load` 权重吗？**
A：能。节点按位置（`op_<i>`）与重建出的 DAG 拓扑一一对应，`InferenceEngine::load` 内部即 `CheckpointIO::load_into(path, dag->operators)`；用例已断言整图前向输出与 json 路径 ≤1e-5。

**Q：为什么不做"缺 `mylib_config` 时从节点属性反推配置"？**
A：那是标准图识别（T3）的职责，需要处理 c2f/sppf/detect_head 的展开形态、BN 恒等化与权重重排；塞进本模块会让"缺键即报错"的契约变模糊，且与 T3 的识别口径漂移。

**Q：`nc`（类别数）是哪里的值？**
A：导出时已 resolve 的实际值（`DAGTrainer` 用数据集推断后写回 `detect_head.num_classes`），重建得到的即该值，不再有 `"auto"`。

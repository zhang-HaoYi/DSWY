# parser 模块

文本/数据结构统一解析模块，归属于 `dswy_parser` 库。

公开头统一引入 `include/config.hpp`，以 `DSWY_API` 为导出宏（兼容别名 `MYLIB_API`）；调试与条件变量由 `cmake/DSWYDebugConfig.cmake` 统合（`DSWY_PARSER_JS_ENABLED` / `DSWY_PARSER_ENABLED`）。

测试聚合目标 `test_parser`（原单测 `test_parser_entry`），产物输出至 `build/tests/<Release|Debug>/parser/`。

## 组成

| 子目录 | 能力 | 说明 |
|--------|------|------|
| `core/` | 文本流 | `text_stream` 底层流读取 |
| `json/` | JSON 解析 | `json_value`/`json_parser`，可作 nlohmann 兼容 |
| `yaml/` | **通用 YAML 解析** | `yaml_value`（保序映射）/`yaml_parser`，自研无第三方依赖 |
| `html/` | HTML DOM/JS 桥 | `html_parser`/`dom_node`/`serializer`/`js_bridge`（QuickJS-ng 可选） |
| `argparse/` | 命令行解析 | header-only |
| `onnx/` | **标准 ONNX 解析/序列化** | 自研 protobuf wire-format，零第三方依赖 |

## YAML 模块（yaml/）

自研、纯 C++ 的**通用 YAML 解析器**（`parser::yaml`），不从 yaml-cpp 等引入第三方依赖。

- `yaml_value.h`：值与 JSON 的 `json_value` 风格一致，用 `std::variant` 存储 `null/boolean/number/string/sequence/mapping`；映射采用**保序容器**，保留 YAML 源文件键顺序。
- `yaml_parser.h`：`parse(text)` / `parse_file(path)` 返回 `parser_result<yaml_value>`（不抛异常，错误返回 `parser::error`）。
- 特性：标量自动类型识别（int/float/bool/null/string，含引号与行内注释剥离）、映射（`key: value`）、序列（`- item`）、嵌套缩进块、内联 `[...]`/`{...}`、注释与空行/文档标记跳过。

### 使用示例

```cpp
#include <parser/yaml/yaml_parser.h>

auto r = parser::yaml::parse("name: my_lib\nitems:\n  - a\n  - b\n");
if (r.is_success()) {
    const auto& root = r.value();
    // root["name"].as_string() == "my_lib"
    // root["items"].is_sequence()，root["items"].size() == 2
}
```

### 测试

`tests/parser/test_yaml_parser.cpp`：值类型 / 标量类型识别 / 嵌套映射 / 内联与块序列 / 序列映射（YOLOv8 风格）/ 注释 / 引号 / 文件往返 / 容错，18 用例通过。

## ONNX 模块（onnx/）

自研、纯 C++ 的**标准 ONNX（onnx.proto）读写**，不从 protobuf/onnxruntime 引入第三方依赖。

- `onnx_proto.h`：与官方 onnx.proto 字段编号一致的 C++ 数据结构
  `ModelProto`/`GraphProto`/`NodeProto`/`TensorProto`/`AttributeProto`/`ValueInfoProto`/`TypeProto`/`TensorShapeProto`，含 `data_type`/`attribute_type` 枚举。
- `onnx_parser.h/.cpp`：wire-format 读取。`parse_from_buffer`/`parse_from_file` 解析为标准中间表示；支持 raw/packed 数据、metadata_props、稀疏张量与属性序列；越界保护（恶意文件安全失败而非越界）。
- `onnx_writer.h/.cpp`：`to_buffer`/`to_file` 标准导出。
- 通用 API：`parser::onnx::model` 提供便捷查询（`get_metadata`、`get_initializer`、`find_attribute`）。

### 用途（AI 模块）

- `model_io`：`model_exporter::export_onnx` 标准导出、`load_onnx` 通用权重提取、`convert` 的 json/bin↔onnx 互转。
- YOLOv8：`yolov8_network::export_onnx/load_onnx`（实现于 `src/ai_network/Compatible/yolov8/yolov8_onnx_io.cpp`），导出自包含标准 ONNX（config 存 metadata、权重存 initializer）。
- 推理：`onnx_adapter` 统一识别标准 ONNX；`yolo_adapter::can_load` 识别标准 ONNX。
- `CheckpointIO`（AI/neural_network）：`save_onnx`/`load_into` 标准 ONNX 检查点（含 BN running 统计 initializer）。

### 文件读取

`parse_from_file` 经 `dswy_file` 的 `file::read_bytes(sf::u8path)` 宽路径读取（CMake `DEPENDS file`），UTF-8 中文路径安全；`to_file` 目前仍为窄字符 `ofstream`（写中文绝对路径未覆盖）。

### 测试

`tests/parser/test_onnx.cpp`：解析↔序列化往返、健壮性（非法输入拒斥）、文件读写往返、**真实 yolov8n.onnx 结构与权重排布校验**（262 节点/127 initializer/DFL 锚点/拓扑前向完整性），4/4 通过。

## 用途
- 各类数据文件与文本格式的统一解析入口
- AI 模型（JSON/ONNX）的结构化读写基础
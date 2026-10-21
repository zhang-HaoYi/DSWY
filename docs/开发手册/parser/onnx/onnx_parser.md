# onnx_parser 模块手册

> 模块文件：include/parser/onnx/onnx_parser.h（声明）+ src/parser/onnx_parser.cpp（实现）
> 职责：手写 protobuf wire-format 读取，把标准 ONNX 文件解析为 `model` 中间表示。
> 交叉链接：[README.md](../README.md)；数据结构见 [onnx_proto.md](onnx_proto.md)；写出见 [onnx_writer.md](onnx_writer.md)。

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 范围 | 说明 |
|---|---|
| 负责 | ONNX 字节流与文件的解析、格式预判 |
| 不负责 | ONNX 写出（见 onnx_writer）；模型图执行；算子合法性校验 |

设计要点：

- 自研 wire-format 读取器，零第三方依赖，越界检查统一在读取层做，恶意文件只会解析失败，不会越界读内存。
- 文件读取走 `file` 模块的宽路径接口，UTF-8 中文路径可打开。
- 解析结果是完整 `model` 结构，含权重、算子图、输入输出与 metadata。

## 2. 引入方式与依赖

```cpp
#include <parser/onnx/onnx_parser.h>
```

头文件内部引入：

```text
onnx_parser.h
├── <cstdint>、<string>、<vector>
├── "../parser_error.hpp"   → include/parser/parser_error.hpp
└── "onnx_proto.h"          → include/parser/onnx/onnx_proto.h
```

实现文件额外引入 `file/file.hpp`（`::file::sf::path`、`::file::read_bytes`）与 `<cstring>`。构建目标 `mylib_parser` 依赖 `file` 模块，见 [README.md §5](../README.md#5-最小开始)。

## 3. 类型定义

本模块不新增类型。输入输出类型见 [onnx_proto.md §3](onnx_proto.md#3-类型定义) 与 [parser_error.md §3.3](../parser_error.md#33-templatetypename-t-class-parser_result)。

## 4. API 参考

### 4.1 `parse_from_buffer`

```cpp
parser_result<model> parse_from_buffer(const std::vector<uint8_t>& bytes);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `bytes` | `const std::vector<uint8_t>&` | ONNX 文件字节 |

成功返回 `model`；失败返回 `invalid_argument` 或 `parse_error`。

处理流程（与实现一致）：

1. 空字节返回 `invalid_argument`，描述 `ONNX 文件为空`。
2. `wire_reader` 逐字段解码 ModelProto：varint、fixed32/64、length-delimited 三类读取，长度先与剩余字节比较再切片。
3. 任一字段解码失败返回 `parse_error`，描述 `ONNX 模型解析失败：非法的 protobuf 流`。
4. 解析结束若 `m.graph` 为空返回 `parse_error`，描述 `ONNX 模型缺少 GraphProto`。
5. 全部成功返回 `model`。

### 4.2 `parse_from_file`

```cpp
parser_result<model> parse_from_file(const std::string& path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `path` | `const std::string&` | UTF-8 编码的文件路径 |

处理流程（与实现一致）：

1. 把 `path` 转成 `std::u8string` 再构造 `::file::sf::path`。转换抛异常（非法 UTF-8，例如 GBK 路径）返回 `io_error`，描述含 `路径不是合法 UTF-8`。
2. `::file::read_bytes(p)` 读取文件，失败返回 `io_error`，描述含 `::file::error_message` 的文字。
3. 成功后交给 `parse_from_buffer`，返回其结果。

### 4.3 `is_onnx_buffer`

```cpp
bool is_onnx_buffer(const std::vector<uint8_t>& bytes);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `bytes` | `const std::vector<uint8_t>&` | 待判定字节 |

非空且首字节等于 `0x08` 返回 true，其余返回 false。

> ⚠️ 头文件注释写“读前两个字节版本 + magic”，实现只比较首字节 `0x08`（ModelProto 首字段 ir_version 的 varint tag）。该接口是预筛，不是严格校验，判定通过后仍可能解析失败。

## 5. 行为详解

### 5.1 wire-format 读取

| 操作 | 行为 |
|---|---|
| varint | 最多 10 字节，超出返回失败 |
| tag | 高位为字段号，低 3 位为 wire type |
| fixed32 / fixed64 | 按本机字节序 memcpy |
| length-delimited | 长度先比剩余字节，越界返回失败 |
| 未知字段 | 按 wire type 跳过，不影响解析 |

重复数值字段同时支持未打包（逐个元素）与打包（一段连续字节）两种编码，见 `float_data`、`int32_data`、`int64_data`、`double_data`、`uint64_data` 与属性的 `floats`、`ints`。

### 5.2 字段覆盖

| 结构 | 已解析 | 未解析或占位 |
|---|---|---|
| `model` | ir_version、producer、domain、model_version、doc_string、graph、opset_import、metadata_props | 其余字段跳过 |
| `graph` | node、name、initializer、doc_string、input、output、value_info、sparse_initializer | quantization_annotation 等跳过 |
| `node` | input、output、name、op_type、domain、attribute、doc_string、overload | `control_input` 永远为空 |
| `attribute` | name、type、ref_attr_name、doc_string、f、i、s、t、floats、ints、strings、tensors、sparse_tensor、type_proto | `g` 与 `graphs` 只建空 graph 占位，不解析子图内容 |
| `type_proto` | tensor 类型与形状 | sequence 只建占位，`elem_type` 不填 |

> ⚠️ 子图属性（`AttributeProto.g`、`graphs`）在解析时只创建空 `graph` 对象，循环神经网络等带子图的模型会丢子图内容。需要子图时先扩展 `read_attribute` 的分支。

### 5.3 错误对照

| 失败点 | 返回 | 附带描述 |
|---|---|---|
| 空字节缓冲 | `invalid_argument` | `ONNX 文件为空` |
| wire 解码失败 | `parse_error` | `ONNX 模型解析失败：非法的 protobuf 流` |
| 缺 GraphProto | `parse_error` | `ONNX 模型缺少 GraphProto` |
| 路径不是合法 UTF-8 | `io_error` | `无法打开 ONNX 文件: <path>（路径不是合法 UTF-8: ...）` |
| 文件读取失败 | `io_error` | `无法打开 ONNX 文件: <path>（<file 模块错误>）` |

## 6. 完整示例

```cpp
#include <parser/onnx/onnx_parser.h>
#include <iostream>

int main() {
    using namespace parser::onnx;

    // ① 从文件解析
    auto r = parse_from_file("models/yolov8n.onnx");
    if (!r.is_success()) {
        std::cout << r.error_string() << "\n";
        return 1;
    }

    const model& m = r.value();
    std::cout << (m.graph ? m.graph->node.size() : 0) << "\n";   // ② 算子数量

    // ③ 查询权重
    if (m.graph && !m.graph->initializer.empty()) {
        const tensor* w = m.graph->get_initializer(m.graph->initializer[0].name);
        if (w) std::cout << w->element_count() << "\n";
    }

    // ④ 预判
    std::vector<uint8_t> probe = {0x08};
    std::cout << (is_onnx_buffer(probe) ? "onnx?" : "no") << "\n";
}
```

预期输出（算子与权重数取决于模型文件）：

```text
262
...
onnx?
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`parse_from_buffer` 会越界读吗？** 不会。读取层统一做剩余长度检查，见 [§5.1](#51-wire-format-读取)，非法长度直接返回失败。

**能解析 ONNX 子图吗？** 不能，子图属性目前是空占位，见 [§5.2](#52-字段覆盖)。

**`parse_from_file` 和 YAML、HTML 的文件接口有什么差别？** 本接口走 `file` 模块宽路径读取，中文路径安全；YAML 与 HTML 用窄字符 `ifstream`，见 [yaml_parser.md §7](../yaml/yaml_parser.md#7-常见问题)。

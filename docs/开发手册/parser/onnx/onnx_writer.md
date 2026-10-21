# onnx_writer 模块手册

> 模块文件：include/parser/onnx/onnx_writer.h（声明）+ src/parser/onnx_writer.cpp（实现）
> 职责：把 `model` 中间表示编码为标准 ONNX protobuf 字节流与文件。
> 交叉链接：[README.md](../README.md)；数据结构见 [onnx_proto.md](onnx_proto.md)；读取见 [onnx_parser.md](onnx_parser.md)。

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
| 负责 | model 到 wire-format 字节流的编码、字节流写文件 |
| 不负责 | 模型语义校验；子图属性内容写出；文件路径编码转换 |

设计要点：

- 编码器与解析器字段编号对齐，输出可被外部 ONNX 工具读取。
- 重复数值字段统一用 packed 编码。
- `to_buffer` 目前没有失败分支，返回的错误通道为将来扩展保留。

## 2. 引入方式与依赖

```cpp
#include <parser/onnx/onnx_writer.h>
```

头文件内部引入 `<cstdint>`、`<string>`、`<vector>`、`../parser_error.hpp`、`onnx_proto.h`。实现文件额外引入 `<fstream>`（写文件）与 `<cstring>`（浮点字节拷贝）。无第三方依赖，编译进 `mylib_parser`。

## 3. 类型定义

本模块不新增类型。返回类型：

| 接口 | 返回 |
|---|---|
| `to_buffer` | `parser_result<std::vector<uint8_t>>` |
| `to_file` | `parser_result<bool>` |

## 4. API 参考

### 4.1 `to_buffer`

```cpp
parser_result<std::vector<uint8_t>> to_buffer(const model& m);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `m` | `const model&` | 待序列化模型 |

成功返回编码后的字节。当前实现总是成功，没有失败分支。

处理流程（与实现一致）：

1. 按 ModelProto 字段写出：`ir_version_set` 为 true 才写 ir_version；producer、domain、doc_string 非空才写；`model_version != 0` 才写。
2. `graph` 非空时递归写出 GraphProto，嵌套深度上限 64。
3. 逐个写 `opset_import` 与 `metadata_props`。
4. 返回缓冲区副本。

### 4.2 `to_file`

```cpp
parser_result<bool> to_file(const model& m, const std::string& path);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `m` | `const model&` | 待序列化模型 |
| `path` | `const std::string&` | 输出路径，窄字符 |

处理流程（与实现一致）：

1. 调用 `to_buffer`，失败时把错误码与描述带回（当前实现不会失败）。
2. `std::ofstream(path, std::ios::binary)` 打开，失败返回 `io_error`，描述 `无法写入 ONNX 文件: <path>`。
3. 写入全部字节，`ofs` 状态为 false 返回 `io_error`，描述 `写入 ONNX 文件失败: <path>`。
4. 成功返回 `true`。

## 5. 行为详解

### 5.1 字段覆盖

| 结构 | 写出 | 不写出 |
|---|---|---|
| `model` | ir_version、producer_name、producer_version、domain、model_version、doc_string、graph、opset_import、metadata_props | 其他字段 |
| `graph` | node、name、initializer、doc_string、input、output、value_info | `sparse_initializer`（field 15） |
| `node` | input、output、name、op_type、attribute、doc_string、domain、overload | `control_input` |
| `attribute` | name、ref_attr_name、type、f（`has_f`）、i（type 为 `int_`）、s（type 为 `string_`）、t、floats、ints、strings、tensors | `g`（写空占位）、`graphs`、`sparse_tensors`、`type_protos` |
| `tensor` | dims、data_type、segment、各类数据数组、name、raw_data | `doc_string`（field 12） |
| `type_proto` | tensor 分支 | sequence 分支 |

> ⚠️ 子图属性 `g` 只写空消息，`graphs` 完全不写。含子图的模型（如 LSTM、Scan）导出后子图内容丢失，外部工具可能判定文件不合法。导出前确认模型不含子图属性，或先扩展 `write_attribute`。

> ⚠️ `graph.sparse_initializer`、`tensor.doc_string`、`type_proto.sequence` 不写出。解析读到的这些字段经本模块回写会丢失，见 [onnx_parser.md §5.2](onnx_parser.md#52-字段覆盖)。

### 5.2 深度与编码细节

| 场景 | 行为 |
|---|---|
| 图嵌套深度超过 64 | `write_graph_rec` 返回 false，`to_buffer` 忽略返回值，子图被静默丢弃 |
| 重复数值字段 | packed 编码（一段 length-delimited 包住连续元素） |
| 浮点数据 | fixed32 / fixed64 按本机字节序写入 |
| 空字符串字段 | 不写对应 tag |
| 父目录不存在 | `to_file` 打开失败返回 `io_error`，实现不创建目录 |
| `to_buffer` 失败 | 当前无失败路径，返回值恒为成功 |

> ⚠️ 深度上限是 64 层，超过时子图内容静默丢弃且不报错。写超深结构前自行检查深度。

并发与内存：函数无状态，只读输入 `model`；返回缓冲区是新分配的 vector，多线程可并行调用不同模型。

## 6. 完整示例

```cpp
#include <parser/onnx/onnx_proto.h>
#include <parser/onnx/onnx_writer.h>
#include <parser/onnx/onnx_parser.h>
#include <iostream>

int main() {
    using namespace parser::onnx;

    // ① 构造最小模型
    model m;
    m.ir_version = 8;
    m.ir_version_set = true;
    m.producer_name = "my_lib";
    m.graph = std::make_shared<graph>();
    m.graph->name = "g";
    m.opset_import.push_back({"", 13, true});

    // ② 编码并写文件（当前目录，父目录须已存在）
    auto w = to_file(m, "minimal.onnx");
    if (!w.is_success()) {
        std::cout << w.error_string() << "\n";
        return 1;
    }

    // ③ 回读校验
    auto r = parse_from_file("minimal.onnx");
    if (r.is_success())
        std::cout << r.value().producer_name << "\n";
}
```

预期输出：

```text
my_lib
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。`operator_set_id` 用聚合初始化 `{domain, version, version_set}` 与结构体字段顺序一致。

## 7. 常见问题

**`to_file` 能写中文路径吗？** 不保证。该接口用窄字符 `ofstream`，Windows 下含中文的绝对路径取决于运行时代码页。读取侧的宽路径方案见 [onnx_parser.md §4.2](onnx_parser.md#42-parse_from_file)。

**`to_buffer` 为什么还返回错误类型？** 接口预留了失败通道，当前编码过程没有可失败分支。调用方仍应按错误码写分支，后续扩展不会破坏接口。

**解析再写回会丢什么？** 子图属性、稀疏初始化、张量 doc_string、sequence 类型，见 [§5.1](#51-字段覆盖)。往返导出前先检查这些字段是否为空。

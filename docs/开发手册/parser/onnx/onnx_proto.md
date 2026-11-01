# onnx_proto 模块手册

> 模块文件：include/parser/onnx/onnx_proto.h（header-only，无对应 .cpp）
> 职责：ONNX protobuf 消息的 C++ 数据结构与枚举，字段编号对齐官方 onnx.proto。
> 交叉链接：[README.md](../README.md)；解析见 [onnx_parser.md](onnx_parser.md)；序列化见 [onnx_writer.md](onnx_writer.md)。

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
| 负责 | ModelProto、GraphProto、NodeProto、TensorProto、AttributeProto 等消息的结构表示 |
| 不负责 | wire-format 读写（见 onnx_parser / onnx_writer）；图执行；算子语义校验 |

设计要点：

- 结构体以读友好为目标，字段名与 onnx.proto 对应，编号在解析实现中体现。
- 张量数据按类型分数组存放（float、int32、int64、double、uint64、string），原始字节单独存 `raw_data`。
- 子消息用 `std::shared_ptr` 承载，支持递归的图与类型结构。

## 2. 引入方式与依赖

```cpp
#include <parser/onnx/onnx_proto.h>
```

头文件内部引入 `<cstdint>`、`<string>`、`<vector>`、`<map>`、`<memory>`，无第三方依赖。`element_count`、`to_floats`、`has_f`、`find_attribute`、`get_initializer`、`get_metadata` 全部定义在头文件中。

## 3. 类型定义

### 3.1 `enum class data_type`

TensorProto.DataType，与官方枚举一致：

| 枚举值 | 底层值 | 枚举值 | 底层值 |
|---|---|---|---|
| `undefined` | 0 | `float16` | 10 |
| `float_` | 1 | `double_` | 11 |
| `uint8` | 2 | `uint32` | 12 |
| `int8` | 3 | `uint64` | 13 |
| `uint16` | 4 | `complex64` | 14 |
| `int16` | 5 | `complex128` | 15 |
| `int32` | 6 | `bfloat16` | 16 |
| `int64` | 7 | | |
| `string` | 8 | | |
| `bool_` | 9 | | |

### 3.2 `enum class attribute_type`

AttributeProto.AttributeType，数值与官方 onnx.proto 的 `AttributeProto.AttributeType` 逐一对应（官方 0..14 连续；枚举名沿用历史拼写 `float_`/`graph_` 等，仅数值对齐）：

| 枚举值 | 底层值 | 枚举值 | 底层值 |
|---|---|---|---|
| `undefined` | 0 | `floats` | 6 |
| `float_` | 1 | `ints` | 7 |
| `int_` | 2 | `strings` | 8 |
| `string_` | 3 | `tensors` | 9 |
| `tensor` | 4 | `graphs` | 10 |
| `graph_` | 5 | `sparse_tensor` | 11 |
| | | `sparse_tensors` | 12 |
| | | `type_proto` | 13 |
| | | `type_protos` | 14 |

### 3.3 基础结构

| 结构体 | 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|---|
| `tensor_segment` | `begin` / `end` | `int64_t` | 0 | 分段区间 |
| | `begin_set` / `end_set` | `bool` | false | 字段是否存在 |
| `shape_dimension` | `dim_param` | `std::string` | 空 | 符号维度名 |
| | `dim_value` | `int64_t` | 0 | 数值维度 |
| | `dim_value_set` | `bool` | false | 数值维度是否存在 |
| `tensor_shape` | `dim` | `std::vector<shape_dimension>` | 空 | 维度列表 |
| `type_tensor` | `elem_type` | `int32_t` | 0 | 元素类型，见 `data_type` |
| | `shape` | `tensor_shape` | 空 | 形状 |
| `type_sequence` | `elem_type` | `shared_ptr<type_proto>` | 空 | 序列元素类型 |
| `type_proto` | `tensor` / `sequence` | `shared_ptr<...>` | 空 | 二选一 |
| `value_info` | `name` | `std::string` | 空 | 值名称 |
| | `type` | `shared_ptr<type_proto>` | 空 | 类型 |
| | `doc_string` | `std::string` | 空 | 文档 |

### 3.4 `struct tensor`

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `dims` | `std::vector<int64_t>` | 空 | 形状 |
| `data_type` | `int32_t` | `undefined` | 元素类型 |
| `segment` | `shared_ptr<tensor_segment>` | 空 | 分段 |
| `float_data` | `std::vector<float>` | 空 | float 数据 |
| `int32_data` | `std::vector<int32_t>` | 空 | int32 数据 |
| `int64_data` | `std::vector<int64_t>` | 空 | int64 数据 |
| `double_data` | `std::vector<double>` | 空 | double 数据 |
| `uint64_data` | `std::vector<uint64_t>` | 空 | uint64 数据 |
| `string_data` | `std::vector<std::string>` | 空 | string 数据 |
| `raw_data` | `std::vector<uint8_t>` | 空 | 原始字节 |
| `name` | `std::string` | 空 | 张量名 |
| `doc_string` | `std::string` | 空 | 文档 |
| `has_raw` | `bool` | false | 是否含 raw_data |

### 3.5 其余结构

| 结构体 | 主要字段 | 说明 |
|---|---|---|
| `sparse_tensor` | `dims`、`values`、`indices` | 稀疏张量，子张量为 shared_ptr |
| `attribute` | `name`、`type`、`ref_attr_name`、`doc_string`、标量 `f/i/s/t/g/st/tp`、序列 `floats/ints/strings/tensors/graphs/sparse_tensors/type_protos` | 算子属性 |
| `node` | `input`、`output`、`name`、`op_type`、`domain`、`attribute`、`doc_string`、`overload`、`control_input` | 算子节点 |
| `graph` | `node`、`name`、`initializer`、`sparse_initializer`、`doc_string`、`input`、`output`、`value_info` | 图 |
| `operator_set_id` | `domain`、`version`、`version_set` | 算子集 |
| `model` | `ir_version`、`opset_import`、`producer_name`、`producer_version`、`domain`、`model_version`、`doc_string`、`graph`、`metadata_props` | 模型根 |

别名 `model_ptr = std::shared_ptr<model>`。

## 4. API 参考

### 4.1 `tensor::element_count`

```cpp
size_t element_count() const;
```

无参数。按 `dims` 逐维相乘，任一维度为负返回 0；`dims` 为空返回 1（标量）。

### 4.2 `tensor::to_floats`

```cpp
bool to_floats(std::vector<float>& out) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `out` | `std::vector<float>&` | 输出缓冲，成功时整体覆盖 |

| `data_type` | 来源 | 成功条件 |
|---|---|---|
| `float_` | `float_data` 或 `raw_data` 按 4 字节浮点读取 | 对应来源非空 |
| `double_` | `double_data` 转 float | 始终成功 |
| `int64` | `int64_data` 转 float | 始终成功 |
| `int32` | `int32_data` 转 float | 始终成功 |
| `uint64` | `uint64_data` 转 float | 始终成功 |
| 其他 | 无 | 返回 false |

> ⚠️ `float_` 分支里 raw_data 用 `reinterpret_cast<const float*>` 读取，假定字节序与本机一致且长度是 4 的倍数（尾部不足 4 字节的余数被忽略）。跨字节序数据要自行转换。

### 4.3 `attribute::has_f`

```cpp
bool has_f() const;
```

`type` 为 `float_` 或 `floats` 返回 true，其余 false。

### 4.4 `node::find_attribute`

```cpp
const attribute* find_attribute(const std::string& key) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `key` | `const std::string&` | 属性名 |

线性查找，命中返回指针，未命中返回 `nullptr`。

### 4.5 `graph::get_initializer`

```cpp
const tensor* get_initializer(const std::string& name) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | `const std::string&` | 权重名 |

线性查找 `initializer`，命中返回指针，未命中返回 `nullptr`。

### 4.6 `model::get_metadata`

```cpp
const std::string* get_metadata(const std::string& key) const;
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `key` | `const std::string&` | 元数据键 |

线性查找 `metadata_props`，命中返回值指针，未命中返回 `nullptr`。

## 5. 行为详解

| 场景 | 行为 |
|---|---|
| `element_count` 负维度 | 返回 0，视为形状非法 |
| `to_floats` 输出缓冲 | 成功时 `out.clear()` 后填入；失败时保留调用前内容 |
| 属性与权重查找 | 都是线性查找，无索引结构 |
| 空 `graph` 指针 | `model::graph` 可为空，解析器会在缺 GraphProto 时报错，见 [onnx_parser.md §5](onnx_parser.md#5-行为详解) |
| `type_proto.sequence` | 只存元素类型指针，解析实现只建占位，不填 `elem_type` |

并发与内存：结构体是普通值类型，`shared_ptr` 成员共享所有权；多线程读写同一结构需调用方加锁。

## 6. 完整示例

```cpp
#include <parser/onnx/onnx_proto.h>
#include <iostream>

int main() {
    using namespace parser::onnx;

    // ① 构造张量
    tensor t;
    t.dims = {2, 2};
    t.data_type = static_cast<int32_t>(data_type::float_);
    t.float_data = {1.0f, 2.0f, 3.0f, 4.0f};
    t.name = "weights";

    // ② 形状与数据
    std::cout << t.element_count() << "\n";
    std::vector<float> out;
    if (t.to_floats(out))
        std::cout << out.size() << "\n";

    // ③ 模型元数据
    model m;
    m.metadata_props.emplace_back("author", "my_lib");
    std::cout << *m.get_metadata("author") << "\n";
}
```

预期输出：

```text
4
4
my_lib
```

> 示例未在本次任务环境中编译运行，依据源码签名与分支行为写成。

## 7. 常见问题

**`data_type::float_` 为什么带下划线？** `float` 是 C++ 关键字，枚举名加下划线避免冲突。`double_`、`bool_` 同理。

**`to_floats` 对 float16 有效吗？** 无效。只有表中列出的五类数据类型有转换分支，其余返回 false。float16 需自行解码 raw_data。

**`attribute_type` 的数值为什么要和官方 onnx.proto 对齐？** 解析侧按 protobuf 字段号分派（field 20 读 type、field 7 读 floats、field 8 读 ints），不看 type 值，所以旧数值不影响读回；但写出侧会把枚举值直接写进 `AttributeProto.type`，外部 ONNX 工具据此解释属性。仓内曾用 6/7 表示 `sparse_tensor`/`type_proto`、11..17 表示序列型，与官方错位——真实 `yolov8n.onnx` 的 `kernel_shape` 类型字段是 7（官方 INTS），旧值会被标成 TYPE_PROTO。现数值与官方完全一致，枚举名仅为历史拼写保留；`tests/parser/test_onnx.cpp` 有逐值回归断言（FLOAT→1/INTS→7/FLOATS→6/STRINGS→8，含真实模型只读断言）。

**`get_initializer` 找不到返回什么？** `nullptr`。解引用前先判空，这是本模块所有查找接口的统一约定。

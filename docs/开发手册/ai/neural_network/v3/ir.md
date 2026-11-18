# v3/ir

> 模块文件：include/AI/neural_network/v3/ir/ir.h（结构声明）+ include/AI/neural_network/v3/ir/serialize.h（规范化序列化）+ include/AI/neural_network/v3/ir/validate.h（校验 pass）+ include/AI/neural_network/v3/ir/hash.h（FNV-1a64 单源）；实现 src/AI/neural_network/v3/ir/{ir,serialize,validate,hash}.cpp
> 职责：V3 规范化中间表示（唯一真源）——多输出 / tasks / bridges / bitmap space 一等字段 + schema_version + 规范化序列化 hash + 确定性校验 pass（错误码 + 节点清单）。
> 交叉链接：[registry.md](./registry.md)、[../README.md](../README.md)
> 命名空间：`AI::neural_network::v3`（注册表在 `AI::neural_network::v3::registry`）
> 构建目标：`mylib_ai_neural_network_v3`（独立静态库，src/AI/neural_network/CMakeLists.txt 末尾追加）

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 类型定义](#2-类型定义)
- [3. API 参考](#3-api-参考)
- [4. 规范化与 hash 规则](#4-规范化与-hash-规则)
- [5. 校验 pass 与错误码](#5-校验-pass-与错误码)
- [6. 完整示例](#6-完整示例)
- [7. 测试与取证](#7-测试与取证)

## 1. 模块定位

V3 以规范化 IR 为唯一真源（方案 §0）：JSON / ONNX 两个前端产出同一份 IR，编译管线（T2+）从 IR 派生 ExecPlan。本模块只承载数据结构、规范化序列化与校验，**不含执行器 / DAG / 调度语义**（T1 设计红线）。

| 能力 | 归属 | 说明 |
|---|---|---|
| IR 结构（values/nodes/tasks/outputs/bridges） | 本模块 | 多任务与桥从 T1 起即一等字段（C7/C8） |
| 规范化序列化 + hash | 本模块 | `dump_json` / `ir_hash`，C12 确定性 |
| 校验 pass | 本模块 | `validate()`，确定性错误码 + 节点清单 |
| 算子/融合/桥/task kind 契约 | [registry.md](./registry.md) | 校验时按注册表查契约 |
| 执行计划 / 位图派生 | T2+ 编译管线 | 不在 T1 范围 |

## 2. 类型定义

### 2.1 基础枚举（ir.h）

| 类型 | 定义位置 | 取值 |
|---|---|---|
| `kIrSchemaVersion` | include/AI/neural_network/v3/ir/ir.h:26 | 当前 `1`；IR 结构变更时递增 |
| `DType` | include/AI/neural_network/v3/ir/ir.h:29 | f32 / f16 / i32 / i64 / u8 / bool |
| `Layout` | 同上 | nchw / nhwc / sequence / scalar |
| `BitmapSpace` | 同上 | none / channel / spatial / gemm |
| `ValueKind` | 同上 | input / constant / activation |
| `ParamValue` | include/AI/neural_network/v3/ir/ir.h:47 | `variant<bool,int64,double,string,vector<int64>,vector<double>>` |
| `Params` | 同上 | `std::map<string,ParamValue>`（按键有序 ⇒ 确定性） |

每个枚举都有 `*_name()` / `*_from_name()` 双向映射（ir.h 声明，src/AI/neural_network/v3/ir/ir.cpp:11 起实现）。

### 2.2 一等结构（ir.h）

| 结构 | 定义位置 | 关键字段 |
|---|---|---|
| `Value` | include/AI/neural_network/v3/ir/ir.h:54 | name / kind / dtype / shape（-1=符号维）/ layout / bitmap_space / producer / consumers |
| `Node` | include/AI/neural_network/v3/ir/ir.h:68 | name / op_key / version / inputs（端口→value）/ outputs（端口→value）/ params |
| `Task` | include/AI/neural_network/v3/ir/ir.h:79 | name / kind / outputs[] / head_spec / post_processor / loss / metrics |
| `Bridge` | include/AI/neural_network/v3/ir/ir.h:90 | name / bridge_key / input / output / params —— **C8 一等节点，禁止隐式插适配器** |
| `Ir` | include/AI/neural_network/v3/ir/ir.h:99 | schema_version / name / values[] / nodes[] / tasks[] / outputs[] / bridges[] |

设计要点：

1. **端口按名绑定**：`Node::inputs/outputs` 是 `map<端口名, value 名>`，与注册表 `PortSpec` 对照校验（缺端口/未声明端口）。
2. **outputs[] 是声明序语义字段**（多输出顺序有语义），规范化时**不排序**；values/nodes/tasks/bridges 按名排序。
3. **producer/consumers 是派生缓存**：由 `rebuild_connectivity()`（src/AI/neural_network/v3/ir/ir.cpp:87）从 nodes/bridges 推导（节点先于桥、consumers 排序去重），校验 pass 会对照推导结果报 `connectivity_mismatch`。
4. **C11**：结构与序列化中没有 mode / operator_fusion 之类模式布尔字段；train/infer 是 T2+ 的编译变体，不进 IR。

## 3. API 参考

### 3.1 结构辅助（ir.h / ir.cpp）

```cpp
void Ir::rebuild_connectivity();                        // src/AI/neural_network/v3/ir/ir.cpp:87
const Value* Ir::find_value(const std::string&) const;  // 按名查找，未命中 nullptr
const Node*  Ir::find_node(const std::string&) const;
const Bridge* Ir::find_bridge(const std::string&) const;
```

### 3.2 序列化（serialize.h）

| 函数 | 定义位置 | 说明 |
|---|---|---|
| `dump_json(ir, pretty=false)` | src/AI/neural_network/v3/ir/serialize.cpp:355 | 规范化 JSON 文本；pretty=true 缩进 2 空格供取证 |
| `parse_json(text)` | src/AI/neural_network/v3/ir/serialize.cpp:369 | 严格回解析；缺字段/类型错 ⇒ `parse_error` |
| `ir_hash(ir)` | src/AI/neural_network/v3/ir/serialize.cpp:390 | `fnv1a64_hex(dump_json compact)`，16 位小写 hex；序列化失败返回空串 |
| `write_dump(ir, path, pretty=true)` | include/AI/neural_network/v3/ir/serialize.h:33 | dump 落盘（取证用），失败给 `io_error` |

### 3.3 校验（validate.h）

```cpp
ValidateReport validate(const Ir& ir, const registry::Registry& reg);  // src/AI/neural_network/v3/ir/validate.cpp:175
```

`ValidateReport`（include/AI/neural_network/v3/ir/validate.h:68）含 `diagnostics[]`、`ok()`、`to_string()`、`first(code)`；`Diagnostic::format()` 输出 `V3IR<码> <名字>: <详情> (nodes: a, b)`。

### 3.4 hash 单源（hash.h）

```cpp
std::uint64_t fnv1a64(std::string_view);   // src/AI/neural_network/v3/ir/hash.cpp:12
std::string   fnv1a64_hex(std::string_view);  // 16 位小写 hex
```

IR hash 与注册表 RuleSetVersion 共用此单源（见 [registry.md](./registry.md)）。

## 4. 规范化与 hash 规则

`dump_json` 输出满足（C12：只覆盖确定性字段）：

1. **排序**：values / nodes / tasks / bridges 按 `name` 升序写出；`consumers` 排序去重；params、端口绑定走 `std::map` 天然有序。
2. **保序**：`outputs[]` 与 `Task::outputs` / `metrics` 保持声明序（语义字段）。
3. **无污染**：无时间戳、无指针（序列化文本中出现 `0x` 地址串即为缺陷，测试断言）；浮点用 nlohmann 最短往返表示。
4. **类型标签**：参数写成 `{"t":"i64","v":...}` 等显式标签，保证 bool/int/double/string/列表往返无歧义。
5. **非有限浮点拒绝**：NaN/Inf 无法确定性表示 ⇒ `dump_json` 返回 `serialization_error`，`ir_hash` 返回空串（校验侧另有 `invalid_param = 9001`）。
6. **schema_version** 在顶层首字段，版本不符由校验报 `8001`。

**跨进程同 hash**：fixture IR 的 hash 由 `main` 的 `--emit-hash` 分支（tests/ai/neural_network/v3/test_ir_hash.cpp:231）打印，两次独立进程输出必须一致；进程内以「逆序重建 + dump→parse→dump 往返」等价证明（用例 `canonical_order_independent` / `independent_rebuild_same_hash`，tests/ai/neural_network/v3/test_ir_hash.cpp:117）。

## 5. 校验 pass 与错误码

`validate()` 非 fail-fast，收集全部诊断后按 `(code, 文本)` 升序排序 ⇒ 同输入同输出。错误码是稳定整数（enum 显式取值，见 include/AI/neural_network/v3/ir/validate.h:21），改值必须同步改 `error_code_golden` 用例（tests/ai/neural_network/v3/test_ir_validate.cpp:253）。

| 段 | 码 | 名 | 触发 |
|---|---|---|---|
| 结构 | 1001 | duplicate_name | value/node/task/bridge 命名空间内重名，或 unit 名撞 value 名 |
| | 1002 | unknown_value_ref | 端口绑定引用不存在的 value |
| | 1003 | unknown_op | op_key 不在注册表 |
| | 1004 | connectivity_mismatch | producer/consumers 与 nodes/bridges 推导不符 |
| | 1005 | duplicate_producer | 同一 value 被多个单元生产 |
| 端口/参数 | **2001** | **missing_port** | 必需端口未绑定（**缺端口**，质量门 3-①） |
| | 2002 | unknown_port | 绑定注册表未声明的端口 |
| | 2003 / 2004 | param_missing / param_type_mismatch | 必需参数缺失 / 类型与 schema 不符 |
| 形状/dtype/layout | **3001** | **shape_mismatch** | shape_fn 推导与声明形状不符（**形状不符**，质量门 3-②；-1 为通配维） |
| | 3002 / 3003 | dtype_mismatch / layout_mismatch | dtype/layout 规则不符 |
| 输出声明 | **4001** | **undeclared_output** | 有产无消且不在 outputs[]（**多输出未声明**，质量门 3-③） |
| | 4002 | unknown_output_decl | outputs[] 引用不存在的 value |
| 任务 | 5001 / 5002 / 5003 | unknown_task_kind / task_output_undeclared / unknown_processor | task kind / 输出声明 / 后处理器未注册 |
| | **5004** | **bad_head_spec** | head spec 与分支节点不一致 / 作物类有 kpt 通道（T5：validate 调 `validate_task_head_specs`，src/AI/neural_network/v3/ir/validate.cpp:646；明细码位见 [multitask.md](./multitask.md) §10） |
| 位图 | **6001** | **bitmap_space_mismatch** | 输出 value 的 bitmap_space ≠ 算子 block_rule 要求，或桥 from/to 空间不符（质量门 3-④） |
| 桥 | 7001 / 7002 | unknown_bridge / bridge_value_missing | 桥未注册 / 桥端 value 不存在 |
| schema | 8001 | schema_version_unsupported | schema_version ≠ kIrSchemaVersion |
| 参数值 | 9001 | invalid_param | 非有限浮点等不可序列化参数 |

四类质量门拒绝各有单测断言**错误码数值 + `format()` 含 `nodes:` 清单**（`format()` 断言见 tests/ai/neural_network/v3/test_ir_validate.cpp:161 起，同一用例内断言错误码数值）。

## 6. 完整示例

```cpp
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "AI/neural_network/v3/ir/validate.h"
#include "AI/neural_network/v3/registry/registry.h"

using namespace AI::neural_network::v3;

Ir ir;
ir.name = "demo";
// … 填 values/nodes/tasks/outputs/bridges …
ir.rebuild_connectivity();                       // 推导 producer/consumers

registry::Registry reg;                          // 见 registry.md
// … register_operator / register_bridge / register_task_kind …

ValidateReport rep = validate(ir, reg);
if (!rep.ok()) {
    std::cerr << rep.to_string();                // V3IR2001 missing_port: … (nodes: conv1)
    return;
}
std::string hash = ir_hash(ir);                  // 16 hex，跨进程稳定
write_dump(ir, "ir_dump.json");                  // 取证
```

## 7. 测试与取证

| 测试 target | 文件 | 覆盖 |
|---|---|---|
| `test_ir_model` | tests/ai/neural_network/v3/test_ir_model.cpp | 结构（多输出/tasks/bridge/bitmap/schema_version）、连通性、dump 回解析与落盘、C11 无 mode 字段、合法 IR 零诊断 |
| `test_ir_hash` | tests/ai/neural_network/v3/test_ir_hash.cpp | 顺序无关同 hash、字段改动 hash 变、往返稳定、无 0x/时间戳、非有限拒绝、fnv1a64 金标；`--emit-hash` 跨进程模式 |
| `test_ir_validate` | tests/ai/neural_network/v3/test_ir_validate.cpp | 四类确定性拒绝 + 错误码金标 + 诊断确定性 |
| `test_ir_registry` | tests/ai/neural_network/v3/test_ir_registry.cpp | 见 [registry.md](./registry.md) §5 |

运行：`ctest --test-dir build -C Release -R "test_ir_"`（或逐个 `cmake --build build --config Release --target test_ir_*`）。

## 8. tasks[] / head spec（T5 多任务一等）

`Ir::tasks[]` 与 `outputs[]` 是 IR 一等字段；T5 起 head spec 有确定性语义（`HeadSpec`，include/AI/neural_network/v3/ir/multitask.h:38）：

| 项 | 说明 | 位置 |
|---|---|---|
| `HeadSpec` | kind / branch_node / num_classes / reg_max / strides / species[] / class_species[] / embed_dim / outputs | include/AI/neural_network/v3/ir/multitask.h:38 |
| `HeadLayout` | det_channels / reg_channels / kpt_channels / class_kpt_offset / embedding_shape / loss_mask_shape | include/AI/neural_network/v3/ir/multitask.h:52 |
| 派生入口 | `derive_head_layout`：作物物种 0 关键点通道；kpt 通道按草种独立分配 | include/AI/neural_network/v3/ir/multitask.h:66 |
| 应用到 IR | `apply_task_head_specs`：写 detect_head / kpt 分支节点参数 | include/AI/neural_network/v3/ir/multitask.h:75 |
| 校验码 | `ValidateCode::bad_head_spec = 5004` | include/AI/neural_network/v3/ir/validate.h:45 |

序列化口径：`Task.head_spec` 是 `Params`（map<string, ParamValue>），物种名用 `;` 连接，其余为 int64 / int64_list ⇒ 规范化序列化与 `ir_hash` 确定；规划见 [multitask.md](./multitask.md) §2–§3。

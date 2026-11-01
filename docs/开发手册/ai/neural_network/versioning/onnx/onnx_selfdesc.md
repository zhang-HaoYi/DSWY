# onnx_selfdesc

> **模块文件**：`include/AI/neural_network/versioning/onnx/onnx_selfdesc.h` + `src/AI/neural_network/versioning/onnx/onnx_selfdesc.cpp`
> **职责**：ONNX 图自描述——① 算子属性映射表（每个可导出算子类型必须写出的 attribute 集合、值类型、取值来源、语义）；② 属性采集（从活算子实例读结构超参，必要时回落同名 `OperatorConfig`）；③ 图输入/输出维度推断（逐节点形状传播，产出 `graph.output` 的 dims）。
> **相关手册**：[../checkpoint_io.md](../checkpoint_io.md)（写出侧调用方）、[onnx_network_config.md](onnx_network_config.md)（单 onnx 重建入口）、[../../operators/conv2d_operator.md](../../operators/conv2d_operator.md) 等算子手册

## 目录

- [1. 模块定位](#1-模块定位)
- [2. 引入方式与依赖](#2-引入方式与依赖)
- [3. 属性映射表](#3-属性映射表)
- [4. 属性采集行为](#4-属性采集行为)
- [5. 图输入/输出维度推断](#5-图输入输出维度推断)
- [6. API 参考](#6-api-参考)
- [7. 完整示例](#7-完整示例)
- [8. 维护须知与常见问题](#8-维护须知与常见问题)

## 1. 模块定位

`checkpoint_io.cpp` 的 `save_onnx` 负责把「算子链 + 权重」写成标准 ONNX；**图里每个节点"是什么、结构超参是多少、边界张量什么形状"这类自描述信息由本模块产生**。本模块只读算子（公开访问器、`Parameter` 形状、子算子结构），不调用 `forward/backward`，不改任何算子成员——对推理/训练数值行为零影响。

三条设计纪律：

1. **活算子实例是权威来源**：attribute 描述的是"真正会被执行的那份算子"。例：`DAGBuilder` 对 `upsample/concat/pooling` 走默认构造（`OperatorConfig` 参数不会下发到实例），此时 attribute 必须反映活算子的实际 `scale/dim/kernel`，而不是配置文件里写的值。
2. **只有活算子没有公开访问器的字段才回落 `OperatorConfig`**（`c2f.shortcut`、`detect_head.strides/block_order`、激活 `alpha`）。这类属性登记为 `required=false`：没有 config 上下文就省略，绝不臆造默认值。
3. **不静默跳过**：未登记算子类型 → 返回 `mylib::error_code::unsupported`（确定性错误），不写空属性通过；必填属性派生失败 → `serialization_error`。

## 2. 引入方式与依赖

```cpp
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"
```

命名空间：`AI::neural_network::versioning::onnx`。

| 依赖 | 用途 |
|------|------|
| `mylib/result.hpp` | mylib::result 错误传播 |
| `parser/onnx/onnx_proto.h` | `parser::onnx::attribute` / `value_info` / `shape_dimension` 结构 |
| `core/config.h`、`core/operator.h` | `NetworkConfig` / `OperatorConfig` / `OperatorBase` / `Connection` |
| `operators/*_operator.h` | 各算子的公开访问器（kernel/stride/padding/dim/scale/num_classes/…）与子算子结构 |

> 序列化层注意：`parser::onnx` 的 FLOAT attribute 走 wire type 5（fixed32）。`src/parser/onnx_parser.cpp` 的 `read_attribute` case 2 旧实现误判为 `w == 1`，会在读回时静默丢掉 FLOAT 属性；T1 已修正（详见 [../checkpoint_io.md §2](../checkpoint_io.md) 的能力约束说明）。
>
> 另：属性的 `type` 字段（field 20）取**官方 onnx.proto 数值**（`parser::onnx::attribute_type` 于 T2-Pre 与官方对齐：FLOAT=1、INT=2、STRING=3、FLOATS=6、INTS=7、STRINGS=8）。写出侧对 `kernel_shape/strides/pads/dilations` 这类 INTS 属性标注 7，外部 ONNX 工具可正确解释；解析侧按字段号分派、不依赖该数值。

## 3. 属性映射表

`op_attr_table()` 是唯一事实源；`checkpoint_io` 的 `save_onnx` 与测试 `test_onnx_format` 都按它对齐。列含义：

- **来源**：`live` = 活算子实例（权威）；`config` = 同名 `OperatorConfig`（条件属性）
- **必填**：`是` = 缺失即导出失败；`否` = 条件写出，缺来源时省略并记入 `attr_ctx.omitted`

**通用属性（所有节点必写）**

| 属性 | ONNX 类型 | 来源 | 必填 | 语义 |
|------|-----------|------|------|------|
| `layout` | STRING | live | 是 | 算子声明的布局：`"image"`（[N,C,H,W]）或 `"sequence"`（[B,T,C]） |

**按算子类型（`op_type` 即 `OperatorBase::type()`，注意注册名 ≠ op_type）**

| op_type | 属性 | ONNX 类型 | 来源 | 必填 | 语义 |
|---------|------|-----------|------|------|------|
| `conv2d` | `in_channels` / `out_channels` | INT | live | 是 | 卷积输入/输出通道 |
| | `kernel_shape` | INTS | live | 是 | `[kH,kW]`（实现仅正方形核） |
| | `strides` | INTS | live | 是 | `[sH,sW]`（实现仅等步长） |
| | `pads` | INTS | live | 是 | `[pT,pL,pB,pR]`（对称补边） |
| | `dilations` | INTS | live | 是 | 恒 `[1,1]`：实现无膨胀卷积 |
| | `groups` | INT | live | 是 | 恒 `1`：实现无分组卷积 |
| `conv_bn_silu` | conv 的 7 个属性（同上） | — | live | 是 | 结构取自子链 conv |
| | `epsilon` / `momentum` | FLOAT | live | 是 | 取自子链 BN 的 `eps()/momentum()` |
| `batch_norm` | `num_features` | INT | live | 是 | 通道数（gamma 元数） |
| | `epsilon` / `momentum` | FLOAT | live | 是 | `eps()/momentum()` |
| `dense` | `in_features` / `out_features` | INT | live | 是 | 取 weight 形状 `[out,in]`（实现无访问器） |
| | `axis` | INT | live | 是 | 恒 `-1`：实现恒按最后一维收缩，无配置开关 |
| `max_pool2d` | `kernel_shape` / `strides` / `pads` | INTS | live | 是 | 方形核 + 对称补边 |
| | `ceil_mode` | INT | live | 是 | 恒 `0`：输出几何 `(H+2p-k)/s+1`（floor） |
| `avg_pool2d` | 同上 4 项 | — | live | 是 | — |
| | `count_include_pad` | INT | live | 是 | 恒 `0`：分母只计窗口内有效元素（`count>0` 才除） |
| `concat` | `axis` | INT | live | 是 | 拼接维（实现配置键为 `dim`） |
| `upsample` | `scale` | FLOAT | live | 是 | `scale_factor`（构造即定，无 setup 通路） |
| | `mode` | STRING | live | 是 | `"nearest"` 等 |
| `c2f` | `in_channels` / `out_channels` | INT | live | 是 | cv1 输入 / cv2 输出 |
| | `n` | INT | live | 是 | Bottleneck 重复数（由子链 conv 数 `2n+2` 反推） |
| | `shortcut` | INT | config | 否 | 1/0：bottleneck 残差开关（活算子无访问器） |
| `sppf` | `in_channels` / `mid_channels` / `out_channels` | INT | live | 是 | cv1 in / cv1 out（=cv2 输入基数） / cv2 out |
| | `kernel_shape` / `strides` / `pads` | INTS | live | 是 | 内部首个池化子算子的几何 |
| `detect_head` | `num_classes` / `reg_max` / `num_scales` | INT | live | 是 | 类别数（resolved nc）/ DFL 上限 / 尺度数 |
| | `in_channels_list` | INTS | live | 是 | 逐尺度输入通道 |
| | `branch_depth` | INT | live | 是 | 1=单层 1x1；3=官方三层分支（由每头 `Parameter` 数 2/10 反推） |
| | `strides` / `block_order` | INTS / STRING | config | 否 | 逐尺度步长 / raw 块顺序（活算子无访问器） |
| `attention` | `embed_dim` / `num_heads` / `head_dim` | INT | live | 是 | sequence 布局锚点算子 |
| `silu` | （无业务属性） | — | — | — | 节点只有通用 `layout` |
| `activation` | `activation` | STRING | live | 是 | `relu`/`sigmoid`/`tanh`/`leaky_relu`（`type()` 恒为 `"activation"`） |
| | `alpha` | FLOAT | config | 否 | 负斜率（仅 `leaky_relu`） |
| `composite` | `sub_operator_count` | INT | live | 是 | 裸复合容器子算子个数 |
| `_layout_adaptor_image_to_seq` | `kind` | STRING | live | 是 | `"image_to_seq"` |
| `_layout_adaptor_seq_to_image` | `kind` | STRING | live | 是 | `"seq_to_image"` |
| `_channel_slice` | （无业务属性） | — | — | — | 切片参数每次 `set_slice` 下发，不进属性 |
| `_elementwise_add` | （无业务属性） | — | — | — | 无状态原语 |

**覆盖口径**：`OperatorRegistry::registered_types()` 里的每个注册名都能造出实例，其实例 `type()` 必在上述表中（`test_onnx_format` 的 `attr_table_covers_registered_types` 用例盯这条）。注意 `relu/sigmoid/leaky_relu` 是**注册名**，实例 `type()` 均为 `activation`——ONNX 节点 `op_type` 也是 `activation`，具体种类由 `activation` 属性自描述。

## 4. 属性采集行为

```cpp
struct attr_context {
    const NetworkConfig* config = nullptr;
    const std::vector<std::string>* operator_names = nullptr;
    const OperatorConfig* config_op = nullptr;   // 已按节点名解析好的同名配置（可空）
    std::vector<std::string> omitted;            // 输出：本次未写出的条件属性名
};

mylib::result<std::vector<parser::onnx::attribute>>
collect_attributes(OperatorBase& op, attr_context& ctx);
```

流程：

1. `find_op_attr_mapping(op.type())`，未登记 → `unsupported`（消息含类型名与登记入口）；
2. 先写通用 `layout`（`layout_name(op.layout())`）；
3. 按类型采集业务属性（见 §3）；派生不出必填项 → `serialization_error`；
4. 按映射表**表内顺序**输出（`layout` 在前），缺 `required=false` 项则记入 `ctx.omitted` 并跳过；
5. 采集结果里出现表外属性 → 视为实现与表漂移（当前实现不会发生，靠用例兜底）。

`config_op` 由调用方按节点名解析（`ctx->config->operators` 里 `name == operator_names[i]` 的那条）。注意融合算子 `conv_bn_silu` 采用的是**末端 silu 的名字**，其同名配置项是 `silu`（无结构参数），因此该类型的属性一律走 live 来源，不依赖 config。

## 5. 图输入/输出维度推断

### 5.1 图输入

`infer_graph_input_shape(ops, config)`：

| 首算子 | 结果 |
|--------|------|
| `dense` | `[1, in_features]` |
| `attention` | `[1, "sequence_length", embed_dim]` |
| 其余 image 算子 | `[1, in_channels, H, W]` |
| 空算子链 | 秩未知（不写 shape） |

- `in_channels` 由首算子派生：`conv2d` 访问器 / `conv_bn_silu`·`c2f`·`sppf` 的子链 conv / `batch_norm` 的 gamma 元数 / `dense` 的 weight `[out,in]` / `attention` 的 `embed_dim`；派生不出 → `dim_param="in_channels"`。
- `H=W=config->dataset.img_size`（>0 时；与训练侧 letterbox 目标尺寸同源，demo 的 `train_yolov8.cpp` 固定 640），否则写 `dim_param="height"/"width"`。
- 调用方可用 `OnnxSaveContext::input_dims` 显式覆盖（`<=0` 的元素写成 `dim_param="dynamic"`）。

### 5.2 图输出

`infer_graph_shapes(ops, names, connections, graph_input, config)` 沿 connections 逐节点传播（`input_index` 排序与 `DAGBuilder::get_dependencies` 同口径；无 names 上下文时退化为线性链），取末端节点结果作为 `graph.output` 形状：

| 算子 | 输出形状规则 |
|------|-------------|
| `conv2d`/`conv_bn_silu` | `[N, out_channels, (H+2p-k)/s+1, (W+2p-k)/s+1]` |
| `max_pool2d`/`avg_pool2d` | 同上，通道不变 |
| `c2f`/`sppf` | `[N, out_channels, H, W]`（内部恒 same 卷积 / stride=1 池化） |
| `upsample` | `[N, C, H*s, W*s]` |
| `concat` | 沿 `axis` 求和（其余维取首个输入）；轴未知则写符号维度 |
| `dense` | `[1, out_features]` |
| `detect_head` | 1D：`Σ_scale (4*reg_max + num_classes) * Hs * Ws`（如 yolov8 在 640 输入下 `(64+nc)*(80²+40²+20²)`） |
| `attention` | `[1, "sequence_length", embed_dim]` |
| 布局适配器 | image→seq：`[N, H*W, C]`；seq→image：`[N, C, "height", "width"]` |
| `_channel_slice` | `[N, "channels", H, W]` |
| `_elementwise_add` / `composite` / `silu` / `activation` / `batch_norm` | 透传首个输入形状 |
| 其他/规则不适用 | 秩未知（不写 shape） |

「定值优先、未知写符号维度」是硬约定：能算出具体数值就写 `dim_value`，算不出就写 `dim_param`（`height`/`width`/`channels`/`sequence_length`/`detect_output`/`dynamic` 等），绝不留空 dim 项。

**自证闭环**：`test_onnx_format` 的 `declared_output_dims_match_forward` 用例用 yolov8 小网（64×64、nc=5）走完整链路——声明输出 dims = `(4*16+5)*(8²+4²+2²)=5796`，真实前向输出元素数也必须是 5796。形状规则漂移会直接打红这条用例。

## 6. API 参考

```cpp
// ── 映射表 ──
const std::vector<op_attr_mapping>& op_attr_table();
const op_attr_mapping* find_op_attr_mapping(const std::string& op_type);
enum class attr_kind { int_, ints, float_, floats, string_ };
enum class attr_source { live, config };
struct attr_spec  { const char* name; attr_kind kind; attr_source source; bool required; const char* meaning; };
struct op_attr_mapping { const char* op_type; std::vector<attr_spec> attrs; const char* note; };
inline constexpr int kAttrSchemaVersion = 1;          // 随 metadata_props["mylib_attr_schema"] 落盘
inline constexpr const char* kLayoutAttrName = "layout";
inline constexpr const char* kGraphFormFused = "fused";
// 标准算子图形态取值 "standard" 在 graph_ir.h 的 kGraphFormStandard（T2），
// 写在另一个产物 <base>_standard.onnx 里，见 [onnx_export.md](onnx_export.md) §2

// ── 属性采集 ──
mylib::result<std::vector<parser::onnx::attribute>>
collect_attributes(OperatorBase& op, attr_context& ctx);

// ── 维度推断 ──
struct dim_desc { bool known; int64_t value; std::string param; };
dim_desc dim_value(int64_t v);
dim_desc dim_symbol(std::string name);
struct shape_hint { std::vector<dim_desc> dims; bool rank_known() const; bool fully_known() const; };
shape_hint shape_from_dims(const std::vector<int64_t>& dims);      // <=0 ⇒ dim_param="dynamic"
shape_hint infer_graph_input_shape(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                                  const NetworkConfig* config);
mylib::result<std::vector<shape_hint>>
infer_graph_shapes(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                   const std::vector<std::string>& names,
                   const std::vector<Connection>& connections,
                   const shape_hint& graph_input,
                   const NetworkConfig* config);
parser::onnx::value_info make_value_info(const std::string& name,
                                        const shape_hint& shape,
                                        int32_t elem_type);
size_t first_op_in_channels(const std::shared_ptr<OperatorBase>& op);  // 派生不出返回 0
```

| 出口 | error_code | message 片段 |
|------|-----------|--------------|
| 未登记算子类型 | `unsupported` | "onnx_selfdesc: 算子类型未登记属性映射表，拒绝静默导出空属性: `<type>`（请先在 … op_attr_table() 登记其属性集）" |
| 必填属性缺失 | `serialization_error` | "onnx_selfdesc: 必填属性缺失（op_type=… attribute=…）" |
| 结构参数不可读 | `serialization_error` | "…无法读取卷积结构参数（节点类型 …，算子可能未 setup）" / "…几何参数为 0" / "…子算子卷积数不符合结构" / "…分支结构与 depth=1/3 均不符（每头参数数 …）" |
| 连接非前序节点 | `invalid_argument` | "onnx_selfdesc: 连接引用了非前序节点（op_i ← name），无法做形状传播" |

## 7. 完整示例

示例与仓内编译路径同构（`test_onnx_format` / `checkpoint_io.cpp` 用法），未单独编译。

```cpp
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"

using namespace AI::neural_network;
namespace onnx_sd = AI::neural_network::versioning::onnx;

// 1) 单节点属性：不带 config 上下文（条件属性会省略）
std::vector<parser::onnx::attribute> attrs_of(OperatorBase& op) {
    onnx_sd::attr_context ctx;                  // config/config_op 全空
    auto r = onnx_sd::collect_attributes(op, ctx);
    return r.ok() ? r.value() : std::vector<parser::onnx::attribute>{};
}

// 2) 图输入/输出形状
void dump_shapes(const std::vector<std::shared_ptr<OperatorBase>>& ops,
                 const std::vector<std::string>& names,
                 const std::vector<Connection>& conns,
                 const NetworkConfig& cfg) {
    const auto in = onnx_sd::infer_graph_input_shape(ops, &cfg);
    // in.dims = [1, 3, 640, 640]（cfg.dataset.img_size = 640 且首算子 in_channels = 3）
    auto hints = onnx_sd::infer_graph_shapes(ops, names, conns, in, &cfg);
    if (hints.ok() && !hints.value().empty()) {
        const auto& out = hints.value().back();   // 末端节点 = graph.output 形状
        (void)out;
    }
}
```

## 8. 维护须知与常见问题

**新增算子类型时怎么做？**

1. 在 `op_attr_table()` 追加一条 `op_attr_mapping`：`op_type` 必须等于该算子 `type()` 的返回值（不是注册名）；
2. 每个属性登记 `name/kind/source/required/meaning`：能从活算子读到的走 `live` + `required=true`；只能从配置读到的走 `config` + `required=false`；
3. 如需参与形状推断，在 `infer_node_shape` 补一条规则；
4. 跑 `test_onnx_format`（`attr_table_covers_registered_types` 会自动发现漏登记）。

**Q：为什么 `dilations`/`groups` 恒为 `[1,1]`/`1`？**
A：`Conv2dOperator` 没有 dilation/groups 字段（实现固定单组、无膨胀）。写恒等值是"如实描述"，不是猜测；日后实现支持时同步改这里与算子。

**Q：为什么 `dilations` 等恒等语义也要写？**
A：外部工具（T2 标准图展开、T3 反向识别）需要完整的一套 Conv 语义才能无歧义还原，"缺省即标准默认值"对自定义域 `mylib` 的节点没有协议约束力。

**Q：`upsample` 的 attribute 取 config 还是活算子？**
A：活算子。`DAGBuilder` 对不同 setup 通路的算子走默认构造，config 里的 `scale_factor` 不会进实例；写 config 值会与"实际执行的图"不一致。

**Q：为什么图输出只对末端节点写 value_info？**
A：T1 只要求 input/output 带 dims（中间节点 value_info 是可选补全）。`infer_graph_shapes` 已产出全部节点形状，若后续需要中间 value_info 可直接复用，不需要改推断逻辑。

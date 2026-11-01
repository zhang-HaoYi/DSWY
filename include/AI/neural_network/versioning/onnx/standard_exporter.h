// standard_exporter.h - 内部融合算子 → 标准 ONNX 算子子图展开与导出
//
// 职责（T2）：
// 把 `checkpoint_io::save_onnx` 写出的**内部融合图**（op_type = 内部名、domain=mylib、
// 一算子一节点）另行展开成一张**纯标准 ONNX 算子图**，供外部生态互操作：
//   c2f        → Conv/BatchNormalization/Sigmoid/Mul + Split + Concat (+Add)
//   sppf       → Conv/BN/SiLU + MaxPool×3 串 + Concat
//   detect_head→ 三尺度 cls/reg 分支（depth=1 单层 1x1；depth=3 为 CBS×2+1x1）
//                + 逐尺度 DFL 表达（Reshape/Transpose/Softmax/Conv(anchor 0..reg_max-1)
//                /Reshape）+ cls Sigmoid + 三次 Concat → `output0`
//   conv_bn_silu → Conv/BatchNormalization/Sigmoid/Mul
//   其余算子按 `graph_ir.h` 的 `op_expand_table()` 直译；凡未登记/不可静态展开的类型
//   一律**确定性报错**（不允许静默丢弃节点）。
//
// 权重重排（三处，全部有逐位对拍用例）：
// 1. **卷积**：库内 `[O, I*K*K]`（im2col 行序）→ 标准 `[O, I, K, K]`
//    （`graph_ir::conv_weight_to_onnx`；与官方 ultralytics 张量逐位相等）；
// 2. **BN**：γ/β 取 `Parameter`，μ/σ² 取 `running_mean()/running_var()`；两种策略——
//    `as_is`（默认，忠实于融合图）与 `identity`（强制 γ=√(1+ε)、β=0、μ=0、σ²=1，
//    用于「源侧 BN 已熔进 Conv」的官方导出模型）。**无论哪种策略都不改写算子**；
// 3. **DFL 锚点**：`arange(0..reg_max-1)` 作为 1×1 Conv 的权重 `[1, reg_max, 1, 1]`，
//    与官方 `Detect.dfl.conv.weight` 同一布局（不写入任何库内参数）。
//
// 设计约束（勿破）：
// - **零第三方依赖、不引入 onnxruntime**（方案 C6）：只产出 `graph_ir::std_graph`，
//   落盘用 `parser::onnx::to_file`，验收用自家 `parser::onnx` 读回；
// - **不改任何算子/推理数值行为**（方案 C1）：只读算子公开访问器 / `Parameter` 数据 /
//   子算子结构，不调 forward/backward、不写算子成员；
// - **双形态并存但不互相改写**：融合图（T1 产物、库内自用）逐字节不受本模块影响；
//   标准图是**另一个文件**（`<base>_standard.onnx`），两形态靠 metadata 交叉引用；
// - **语义分层（必须知道）**：标准图的检测头输出是**官方语义**（DFL 解码 + cls Sigmoid
//   + 跨尺度拼接，形状 `[N, 4+nc, Σanchors]`），与融合图的 raw flat 输出
//   （`[Σ(4*reg_max+nc)*Hs*Ws]`，交给库内 `dfl_decode`/`post_processor`）**数值不等价**。
//   这是有意的对外/对内分工，不是漂移；详见 `docs/开发手册/.../onnx_export.md` §4。
//
// 与 T3 的关系：`build_standard_graph` 产出的节点都带 `origin_name/origin_type`（溯源），
// 且标准算子序列由 `graph_ir::expand_sequence()` 统一规定；T3 反向识别须复用
// `graph_ir` 的同一套规则，不得另写。

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "AI/neural_network/versioning/checkpoint_io.h"      // OnnxSaveContext
#include "AI/neural_network/versioning/onnx/graph_ir.h"

namespace AI::neural_network::versioning::onnx {

// BN 导出策略
enum class bn_export_policy {
    as_is,     // 如实导出活算子的 γ/β/running（默认）
    identity,  // 强制恒等化：γ=√(1+ε)、β=0、μ=0、σ²=1
};

const char* bn_export_policy_name(bn_export_policy p);

// 导出选项（缺省即「与融合图同值 + 官方语义检测头」）
struct StandardExportOptions {
    bn_export_policy bn = bn_export_policy::as_is;
    std::string graph_name = "standard";
};

// 融合图路径 → 标准图路径：
//   "a/b/model.onnx" → "a/b/model_standard.onnx"；无 ".onnx" 后缀则直接追加 "_standard.onnx"
std::string standard_form_path(const std::string& fused_path);

// 派生展开结构参数（`graph_ir::expand_sequence` 的入参）：
// - c2f：blocks = (子算子数−6)/6，shortcut 取同名 OperatorConfig（活算子无访问器，
//   缺失 → invalid_argument，不猜默认值）；
// - detect_head：scales = 活算子 num_scales()，branch_depth 由「每头 Parameter 数」
//   反推（2 → 1，10 → 3，与 T1 的 branch_depth 属性同一判据）；
// - activation：activation 取活算子的具体种类；
// - 其余类型：空结构参数。
// 导出侧用它驱动展开并按同一份结果做序列自证；T3 反向识别也用它把标准子图对回内部算子
// ——**展开结构参数的语义只有这一处**。
mylib::result<expand_shape> derive_expand_shape(OperatorBase& op, const attr_context& actx);

// 把内部算子链展开为标准算子图（**不落盘**；失败不留任何产物）。
// ctx 语义与 `CheckpointIO::save_onnx` 完全一致：
// - `operator_names` + `connections` 提供时按真实父边接线（缺则退化为线性链）；
// - `config` 提供时：① 补齐活算子无访问器的字段（c2f.shortcut、activation.alpha）；
//   ② 图输入维度沿用 T1 的 `infer_graph_input_shape`（config->dataset.img_size）。
// 失败：内部类型未登记 / 明确不支持（unsupported）；缺必需 config 字段（invalid_argument）；
//       算子未 setup、权重元数不符（serialization_error）。
mylib::result<std_graph> build_standard_graph(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const OnnxSaveContext* ctx,
    const StandardExportOptions& opt = StandardExportOptions{});

// 展开并落盘到 `standard_form_path(fused_path)`，返回实际写出的路径。
mylib::result<std::string> export_standard_graph(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& fused_path,
    const OnnxSaveContext* ctx,
    const StandardExportOptions& opt = StandardExportOptions{});

} // namespace AI::neural_network::versioning::onnx

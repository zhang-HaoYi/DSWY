// ultralytics_recognizer.h - 标准算子图 → 内部融合 DAG 的反向识别器（T3）
//
// 职责：
// 把**标准 ONNX 算子图**反向识别为库内**内部融合算子**构成的 `NetworkConfig` + 权重：
// - 输入形态 ①：ultralytics 官方导出的 yolov8 检测 ONNX（`producer=pytorch`、
//   `model.N.*` 命名、BN 已熔进 Conv、带 dist2bbox×stride 解码段）；
// - 输入形态 ②：T2 `standard_exporter` 导出的 `<base>_standard.onnx`（本库自己的标准图，
//   含独立 BN、DFL 后不接 decode）。
// 二者共用同一套识别规则，产出直接可交给 `inference::InferenceEngine`：
//   `load_ultralytics_onnx(path)` → `recognized_network{config, 权重}`
//   → `apply_recognized_weights(net, dag.operators)` 或
//     `save_recognized_onnx(net, path)` + `InferenceEngine::load(path)`。
// 它是离线脚本 `examples/yolov8_demo/res/models/yolov8n-office/convert_yolov8n.py` 的
// **库内替代**（脚本保留，但不再是唯一路径）。
//
// 识别规则（与导出侧同源，细则见 `docs/开发手册/ai/neural_network/versioning/onnx/
// onnx_recognizer.md`）：
// - **骨架按映射表识别**：分派依据是 `graph_ir::op_expand_table()` 的 `recognisable`
//   条目；每还原一个内部算子，都把「识别出的标准算子名序列」交给
//   `graph_ir::verify_sequence()` 与 `expand_sequence()` 逐项比对，不一致即确定性失败
//   ——识别侧不另写一份展开规则（方案 C6 的"同一套语义"在代码层的落地）；
// - **BN 恒等化**：官方导出把 BN 熔进 Conv ⇒ 标准图里 Conv 之后没有 BatchNormalization，
//   识别时按 `graph_ir::bn_identity_scale/bn_zeros/bn_ones` 补一组恒等 BN
//   （γ=√(1+ε)、β=0、μ=0、σ²=1）；若确有 BN 且 `is_identity_bn()` 成立，按同一恒等处理；
//   非恒等 BN 则如实搬运 γ/β/μ/σ² 与 ε（`eps` 键），不猜；
// - **DFL 丢弃**：检测头的 `Reshape/Transpose/Softmax/Conv(anchor)/Reshape` 段被识别为
//   DFL 表达后**丢弃**（库内 `detect_head` 输出 raw 分布，解码在 `dfl_decode` 里做）；
//   官方 exporter 在 DFL 之后还有一段 dist2bbox×stride 的解码（`Shape/Gather/Slice/Sub/
//   Div/Add/Mul/Concat` + `Constant`），同样识别后丢弃，且要求该段除 DFL 输出外**不引用
//   任何其他数据张量**——丢弃是"识别出的形态"，不是静默跳过；
// - **权重重排**：卷积权重经 `graph_ir::conv_weight_from_onnx()` 由标准 OIHW 搬回库内
//   `[O, I*K*K]`；BN 的 running 统计单独按"递归树内 BN 的出现序"存放（与
//   `CheckpointIO` 的 `op_{i}_bn_{k}_running_*` 同一遍历契约）；
// - **bottom-up skip 接线**：c2f_5 / sppf 之类跳连完全由**图边**还原（不按节点名猜），
//   多输入算子的数据输入顺序 = 标准图里的入边顺序 ⇒ 写成的 `connections` 全 `input_index
//   = -1`，靠列表出现序（`DAGBuilder::get_dependencies` 的既成口径）。
//
// 不静默降级：任何未识别 / 不支持的节点都会进入 `recognizer_report::unrecognized`
// （节点名 + op_type + 原因），并返回确定性状态码与 `mylib::error_code`。
//
// 支持面（明确不做保证）：**仅 yolov8 检测系列**（三尺度 detect 头 + C2f + SPPF +
// 两次 nearest 上采样）。yolov8-seg / pose、其他 backbone、四尺度（P2）头、非三尺度
// detect、动态 batch>1、多图输入/多图输出均**不支持**，识别时会给出确定性错误而不是
// 猜一个近似结构。
//
// 设计约束（勿破）：
// - 零第三方依赖、不引入 onnxruntime（方案 C6）：只用 `parser::onnx` 的数据结构与
//   `mylib::result`；验收靠自家 parser 读回；
// - 不改任何算子 / 推理数值行为（方案 C1）：本模块只产出 config 与权重、把它们写进
//   已建好的算子的 `Parameter`，不新增/不改任何算子实现；
// - 只读输入模型：不修改 `parser::onnx::model`。

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "mylib/result.hpp"
#include "parser/onnx/onnx_proto.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/versioning/onnx/graph_ir.h"

namespace AI::neural_network {
class OperatorBase;
} // namespace AI::neural_network

namespace AI::neural_network::versioning::onnx {

// ==============================================================================
// 失败诊断
// ==============================================================================

// 识别状态码（确定性；对应到 mylib::error_code 见 recognizer_error_code）
enum class recognizer_status {
    ok = 0,
    empty_graph,          // 模型没有 graph 或没有节点
    fused_graph_input,    // 输入是库内融合图（domain=mylib / metadata mylib_graph_form=fused）
    unsupported_op,       // 出现允许集合之外的标准算子
    unrecognized_pattern, // 算子合法，但拓扑不构成任何已登记形态
    unsupported_variant,  // 已登记形态的不支持变体（多输入图 / 非三尺度 / 非单输出 …）
    bad_attribute,        // 属性缺失或取值非法（如 group≠1、dilations≠1、pads 不对称）
    bad_tensor,           // 权重 / 常量张量缺失、类型非 float/int 或形状非法
    leftover_nodes,       // 识别完成后仍有节点未被任何规则消费
};

const char* recognizer_status_name(recognizer_status s);

// 状态码 → 库内错误码（调用方按 error_code 分支，按 status 定位原因）
mylib::error_code recognizer_error_code(recognizer_status s);

// 未识别节点条目（失败清单的一项）
struct unrecognized_node {
    std::string name;    // 节点名（标准图里的 node.name；空则用 "<unnamed#i>"）
    std::string op_type; // 标准算子名
    std::string reason;  // 未识别原因（人读，含判定依据）
};

// 识别诊断报告（成功时 unrecognized 为空）
struct recognizer_report {
    recognizer_status status = recognizer_status::ok;
    std::vector<unrecognized_node> unrecognized; // 未识别节点清单（失败时非空）
    std::string detail;   // 首个失败点的完整说明（成功时为空）
    size_t node_count = 0;     // 输入图节点总数
    size_t consumed_nodes = 0; // 被识别规则消费的节点数
};

// ==============================================================================
// 识别结果：内存态 config + 权重（不落盘、不建算子）
// ==============================================================================

// 一个参数张量（库内布局；`shape` 与 `Parameter::value().shape()` 同语义）
struct recognized_tensor {
    std::vector<size_t> shape;
    std::vector<float> values;
};

// 一个内部算子的权重
// - params：与 `OperatorBase::parameters()` **同序**（含复合算子的递归序）；
// - running_mean/var：与该算子**递归树内 BN 的出现序**同序（BN 自身非复合、命中即停；
//   复合按 `sub_operators()` 顺序 DFS —— 与 `checkpoint_io.cpp` 的 `collect_bn_in_tree`
//   同一契约，读侧据此回填 `BatchNormOperator::set_running`）。
struct recognized_operator {
    std::string name;   // 内部算子名（与 config.operators[i].name 一致）
    std::string type;   // 内部算子类型（conv2d/batch_norm/silu/concat/upsample/c2f/sppf/detect_head）
    std::vector<recognized_tensor> params;
    std::vector<recognized_tensor> running_mean;
    std::vector<recognized_tensor> running_var;
};

// 检测头识别摘要（供上层填 postprocess、供测试断言、供手册引用）
struct detect_head_info {
    size_t num_classes = 0;
    size_t reg_max = 0;
    size_t scales = 0;
    size_t branch_depth = 0;                        // 1 / 3
    std::vector<size_t> in_channels;                // 逐尺度数据输入通道
    bool identity_bn_synthesized = false;           // 是否给"官方已熔融 BN"补了恒等 BN
    bool decode_segment_dropped = false;            // 是否识别并丢弃了 dist2bbox×stride 段
    size_t dropped_decode_nodes = 0;                // 被丢弃的解码段节点数
};

struct recognized_network {
    NetworkConfig config;                        // 内部融合形态（operator_fusion=false，扁平拓扑）
    std::vector<recognized_operator> operators;  // 与 config.operators 同序
    detect_head_info detect;
};

// ==============================================================================
// 公共入口
// ==============================================================================

// 从已解析的 ONNX 模型识别（不读盘、不改模型）。
// 失败：按 status 返回对应 error_code，`report`（非空时）记录状态、未识别节点清单与说明。
// 成功：`report->status == ok`、`unrecognized` 为空、`consumed_nodes == node_count`。
mylib::result<recognized_network> recognize_ultralytics(const parser::onnx::model& m,
                                                        recognizer_report* report = nullptr);

// 从 ONNX 文件识别（读盘 + 解析 + 上者）。库内直读入口：
//   auto rec = load_ultralytics_onnx("yolov8n.onnx");
//   InferenceEngine eng; eng.build_dag(rec.value().config); ... 见 apply_recognized_weights
mylib::result<recognized_network> load_ultralytics_onnx(const std::string& path,
                                                        recognizer_report* report = nullptr);

// 把识别出的权重写进**已按 `net.config` 建好的**算子序列（DAGBuilder / build_dag 之后）。
// 逐参数校验元数（不一致 = 结构与识别结果不符，确定性失败，不写半套权重）。
// 需要库内算子注册表已初始化（`ensure_built_in_registered()`，与建图前置相同）。
mylib::result<void> apply_recognized_weights(const recognized_network& net,
                                             const std::vector<std::shared_ptr<OperatorBase>>& ops);

// 一步到位：按 `net.config` 建 DAG → 施权 → 以库内融合形态写出 ONNX（T1/T2 同一契约：
// metadata 含 `mylib_config`、节点一算子一节点、initializer `op_{i}_param_{p}`、
// BN 统计 `op_{i}_bn_{k}_running_*`）。写出的文件可直接 `InferenceEngine::load()`。
// 失败：config 非法 / 建图失败 / 元数不符 / 落盘失败（不留半成品由 CheckpointIO 保证）。
mylib::result<void> save_recognized_onnx(const recognized_network& net, const std::string& path);

} // namespace AI::neural_network::versioning::onnx

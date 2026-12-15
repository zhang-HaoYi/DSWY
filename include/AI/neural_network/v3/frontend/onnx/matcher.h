// matcher.h - V3 ONNX 结构匹配器（T5：matcher 从 v1 识别器迁入 v3，规则驱动）
//
// 与 T3 的差别（A 项闭环）：
// - 结构识别由本模块（v3 自有实现）完成，**不再调用 v1 ultralytics_recognizer**；
// - 识别骨架由注册表 onnx_expand 规则（OnnxRuleDesc::matcher / ::expander）驱动：
//   每个内部形态的**标准 ONNX 算子序列**由规则 pattern 推导（CBS = conv2d/batch_norm/
//   silu 三条规则 pattern 拼接；c2f/sppf 再由这些 CBS 原子 + 复合规则 pattern 拼出；
//   detect_head 的 DFL/出口原子必须出现在其规则 pattern 里），实际观察到的序列逐项
//   比对 ⇒ 规则是**匹配依据**，不是存在性闸门；
// - 参数/权重按名字 + 形状配对（Conv 权重按 initializer 名取、BN 四元组按节点输入名取），
//   不依赖拓扑序 == 发射序；
// - 多输出导入：`g.output.size() > 1` 时逐输出按数据流形态发射（detect_head 多输出
//   仍属 T6/T8 范围，遇到时给确定性拒绝清单）；
// - 多输入导入（T5 修复轮 P1）：保留 `graph.input` 的**真实名字与声明顺序**，按源图
//   的边把每个源节点绑定到它消费的图输入（`matched_network::inputs`）；同一图输入被
//   多个源节点消费时前端只建**一个** IR 输入（去重）。不支持的图输入形态（图输入与
//   算子输出共同作为某节点输入、一个节点吃两个图输入、图输入不在节点首输入位、
//   图输入未被消费）⇒ 确定性 V3C1021 + 节点/输入名清单。
//
// 数值内核与布局换算仍复用 v1 的 graph_ir 只读助手（conv_weight_from_onnx / bn_identity_* /
// dfl_anchor / 属性名），它们不是识别器，也不改 v1 行为。
//
// 产出：matched_network（内存态 NetworkConfig + 按内部算子名配对的权重），由前端继续
// 走 lower_network_config → canonicalize_ir（与 JSON 前端同一条 IR 搬运路径）。

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "mylib/result.hpp"
#include "parser/onnx/onnx_proto.h"

namespace AI::neural_network::v3::frontend {

// 匹配状态码（确定性；对应 mylib::error_code 见 matcher_error_code）
enum class matcher_status {
    ok = 0,
    empty_graph,
    fused_graph_input,
    unsupported_op,
    unrecognized_pattern,
    unsupported_variant,
    bad_attribute,
    bad_tensor,
    leftover_nodes,
    missing_rule,  // 注册表缺 onnx_expand 规则 / 规则 matcher 键未知
};

const char* matcher_status_name(matcher_status s) noexcept;
mylib::error_code matcher_error_code(matcher_status s) noexcept;

struct matcher_unrecognized {
    std::string name;     // 节点名（空 ⇒ "<unnamed#i>"）
    std::string op_type;  // 标准 ONNX 算子名
    std::string reason;   // 未识别原因
};

struct matcher_report {
    matcher_status status = matcher_status::ok;
    std::vector<matcher_unrecognized> unrecognized;
    std::string detail;
    std::size_t node_count = 0;
    std::size_t consumed_nodes = 0;
    // pose 形态的可读诊断（T2）：det-only 图上这些字段保持 0 / false，打印口径不变。
    bool pose_form = false;                     // 出口 Concat 是否为 3 输入形态
    std::size_t kpt_segment_absorbed = 0;       // kpt 段吸收的源节点数（预期 50）
};

// 一个参数张量（库内布局）
struct matched_tensor {
    std::vector<std::size_t> shape;
    std::vector<float> values;
};

// 一个内部算子的权重（params 与 v1 OperatorBase::parameters() 同序）
struct matched_operator {
    std::string name;
    std::string type;
    std::vector<matched_tensor> params;
    std::vector<matched_tensor> running_mean;
    std::vector<matched_tensor> running_var;
};

struct matched_detect_head {
    std::size_t num_classes = 0;
    std::size_t reg_max = 0;
    std::size_t scales = 0;
    std::size_t branch_depth = 0;
    std::vector<std::size_t> in_channels;
    bool identity_bn_synthesized = false;
    bool decode_segment_dropped = false;
    std::size_t dropped_decode_nodes = 0;
};

// pose 出口第三路（kpt 分支）的识别结果。**只在 pose 形态（出口 Concat 三输入）下有意义**；
// det-only 图上各字段保持缺省值（pose_head 节点也不会发射）。
// 口径：坐标在图内已是 letterbox 像素（(2*pred + grid)*stride）、vis 已 sigmoid ⇒
// decode_folded=true 是契约载体，下游不得再 dfl_decode / 再 sigmoid（方案 C7）。
struct matched_pose_head {
    std::size_t kpt_channels = 0;          // 3K（x/y/vis 三通道 × K 点）
    std::vector<int> kpt_shape;            // {K, 3}
    std::vector<int> strides;              // 逐尺度 stride（由 Mul 常量实测读出）
    // 分支结构（C11-④：执行器要能纯由 params 造出自身，故分支深度与逐层通道必须随 IR 走）
    std::size_t branch_depth = 0;          // 每尺度分支层数（cv4 = CBS×2 + 1×1 尾 ⇒ 3）
    std::vector<int> cbs_channels;         // 逐尺度逐层输出通道（scale-major 展平，实测 [16,16,9]×3）
    bool decode_folded = false;            // 图内已解码（true = 不得重复解码）
    std::size_t absorbed_nodes = 0;        // 吸收的源节点数（cv4 21 + 后段 29 = 50）
};

// 一个图输入（P1）：真实名字 + 声明顺序 + 直接消费它的内部算子名（= lowering 后的
// IR 源节点名）。前端据此把每个源节点的 input_00 绑定到正确的图输入值并去重。
struct matched_graph_input {
    std::string name;                    // 源图输入张量名（**保留原名**，不折叠）
    std::vector<std::string> consumers;  // 直接消费它的内部算子名（发射序）
};

struct matched_network {
    NetworkConfig config;
    std::vector<matched_operator> operators;
    matched_detect_head detect;
    matched_pose_head pose;
    // 多输出导入：源图输出名（按 ONNX graph 声明序）→ 内部算子名
    std::vector<std::pair<std::string, std::string>> source_outputs;
    // 图输入：按 ONNX graph.input 声明序；真实名字 + 消费者（P1）
    std::vector<matched_graph_input> inputs;
};

// 已解析 ONNX 模型 → 匹配结果。rules 必须登记 onnx_expand 规则（缺失 ⇒ V3C1022）。
mylib::result<matched_network> match_onnx_model(const parser::onnx::model& m,
                                                const registry::Registry& rules,
                                                matcher_report* report = nullptr);

}  // namespace AI::neural_network::v3::frontend

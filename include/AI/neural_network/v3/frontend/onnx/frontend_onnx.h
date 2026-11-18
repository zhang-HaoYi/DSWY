// frontend_onnx.h - V3 ONNX 前端：标准 ONNX → 规范化 IR（T3，规则化展开）
//
// 职责与边界：
// - **直接 lowering 到 IR**：读 ONNX → 结构识别 → NetworkConfig（内存）→
//   lower_network_config（与 JSON 前端同一条 IR 搬运路径）→ canonicalize；
//   全程**不落盘任何中间 ONNX**（不调用 save_recognized_onnx / to_file / ofstream）；
// - **展开规则进注册表（C6）**：调用方传入的 registry 必须登记 T3 onnx_expand
//   规则（registry::ensure_builtin_onnx_rules）；识别结果里任一内部算子无对应
//   规则 ⇒ 前端确定性拒绝 V3C1022（规则是接受契约，不是装饰）；
// - **不调用 v1 识别器（T5 A 项）**：结构识别由 v3 自有 matcher 完成
//   （frontend/onnx/matcher.h），匹配骨架来自注册表 OnnxRuleDesc::pattern；
//   CBS 三连的折叠由编译期注册表融合规则完成（registry::ensure_builtin_fusion_rules），
//   JSON/ONNX 两条前端共用同一套规则 ⇒ 不需要翻 operator_fusion 布尔；
// - 参数按名字 + 形状配对：识别结果的权重按内部算子名携带（WeightBundle），
//   回填阶段 bind_frontend_weights 按 canonical 节点名配对（不按下标）；
// - DFL anchor：识别器丢弃 DFL 表达、把 anchor 语义收进 detect_head 参数；IR 中
//   detect_head 节点带 reg_max（DFL anchor 由 compile P1 作为常量处理，T3 不在
//   IR 里放权重张量）；
// - 支持面：yolov8 检测系列（三尺度 CBS/C2f/SPPF/Detect + 两次 nearest 上采样 + 单输出
//   拼接 4+nc 通道）；图输入可为 1 个或多个：每个源节点按源图边绑定到它消费的图输入，
//   同一图输入被多个源节点消费时只建**一个** IR 输入（去重），真实名字与声明顺序见
//   FrontendDiagnostics::source_inputs / CanonicalMap::value；单输出拼接与多输出两形态
//   都支持。
// - 明确不支持（确定性错误 V3C1021 + 节点/输入名清单，不猜、不落盘）：detect_head 的
//   多输出**拆分张量**形态（本版本无专门识别路径；多输出图上 detect 结构会在 DFL 解码段
//   确定性拒绝，T12 已按真实原因更正用例名与手册表述）、四尺度/seg/pose 官方模型、
//   图输入与算子输出混作同一节点输入、一个节点吃两个图输入、图输入不在节点首输入位、
//   图输入未被任何节点消费。
//
// 错误码（compile.h 注释表 / compile.md 错误码表登记）：
//   V3C1020 ONNX 文件解析失败
//   V3C1021 ONNX 识别失败（不支持形态 / 未识别节点；诊断携带节点清单）
//   V3C1022 前端 IR 规范化失败 / 注册表缺 onnx_expand 规则

#pragma once

#include <filesystem>

#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "parser/onnx/onnx_proto.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

// 已解析的 ONNX 模型 → IR（不读盘；rules 可空 = 不做规则契约校验，仅调试用）。
mylib::result<FrontendResult> lower_onnx_model(const parser::onnx::model& model,
                                               const registry::Registry* rules = nullptr,
                                               FrontendDiagnostics* diag = nullptr);

// ONNX 文件 → IR（宽路径 → 本机 ANSI 窄路径后交给自研 parser；不写盘）。
mylib::result<FrontendResult> lower_onnx_file(const std::filesystem::path& path,
                                              const registry::Registry* rules = nullptr,
                                              FrontendDiagnostics* diag = nullptr);

}  // namespace AI::neural_network::v3::frontend

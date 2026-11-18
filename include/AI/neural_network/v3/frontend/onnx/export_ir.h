// export_ir.h - V3 IR → 标准 ONNX 导出（T5 建立，T12 收口扩复合算子 + 标注协议）
//
// 口径（方案 §6 T5 / §7 2026-11-15 单 ONNX 主路径裁定 / §6 T12 收口前置）：
// - 标准 ONNX：opset 13 / ir_version 7；图输入/output 的 dims 与 dtype 写全；
//   initializer 完整（权重 + BN 统计 + Resize scales + 复合算子权重）。
// - 复合算子（c2f / sppf / detect_head）以**自定义 domain 节点**导出（不展开成标准
//   算子图，避免猜测性展开破 C1/位级口径）：
//     domain = "com.mylib.v3"，opset import version = 1，
//     op_type = C2f / Sppf / DetectHead，
//     属性 = `mylib_op_key`（string，IR op_key）、`params_json`（string，IR params 的
//     确定性 JSON）；detect_head 另带 `head_spec_json`（string，与 metadata
//     `mylib_tasks_json` 里同一份 head spec 序列化）。
//   复合节点权重（WeightBundle 的 params / running_mean / running_var）全部写成
//   initializer，名字 `<node>.param.<i>` / `<node>.mean.<i>` / `<node>.var.<i>`，
//   挂在自定义节点 inputs 上（第 0 个仍是数据输入）。
// - 支持面：conv2d / batch_norm / silu / concat / upsample / max_pool2d / c2f / sppf /
//   detect_head；其余 op_key（如 nms）⇒ V3C1030 确定性拒绝 + 节点清单（不静默跳过）；
//   bridge / 图输入数 ≠ 1 / IR 无法 canonicalize / 无输出同样 V3C1030。
// - 多输出：IR.outputs 声明序原样写成 graph.output（单输出拼接与多输出同一条路径）。
// - 标注协议（方案 §7 2026-11-15 (c)：外部可解析，不要求可执行；metadata 一律 string）：
//     mylib_graph_form / mylib_ir_hash（canonical IR hash）/ mylib_source_ir_hash /
//     mylib_rule_set_version / mylib_export_schema="2" /
//     mylib_annotation_protocol="v3-single-onnx-1" /
//     mylib_tasks_json（tasks[] 全字段 + head spec 全参数 + 派生通道口径）/
//     mylib_postprocess_chain_json（每任务处理器链声明）/
//     mylib_bitmap_json（space + version + hash）。
// - 导出件由自家 parser 读回、再经 v3 matcher 导入（本原语 round-trip 图同构 + 权重逐位）；
//   自定义域节点**不在导入支持面**（matcher 对非标准域确定性拒绝，T12 登记为已留缺口）；
//   外部可加载性（python onnx load + checker）用独立脚本验证（非门禁，见 t12_v3_logs）。
//
// 与 v1 的关系：本模块只读 IR/WeightBundle，不调用 v1 导出器，不改 v1 行为（C1）。

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

struct OnnxExportOptions {
    std::string producer_name = "mylib-v3";
    std::string producer_version = "1.0";
    // 图输入的 NCHW 维度（batch=1；-1 = 动态维）
    std::vector<std::int64_t> input_dims = {1, 3, 64, 64};
    std::string rule_set_version;  // 写入 metadata（可空）

    // ── 位图声明（T12 标注协议；值由编译结果传入，导出端不自行编造）──────────
    // per-value bitmap space：value canonical 名 → space 名（如 "channel"/"spatial"）。
    // 空 = 由 IR Value.bitmap_space 派生（前端 IR 未声明时即 "none"）。
    std::map<std::string, std::string> bitmap_space;
    // 编译期位图版本（ExecPlan::bitmap_version）。空串 ⇒ metadata 里该键为空。
    std::string bitmap_version;
    // 位图声明的哈希。本库 bitmap.version 本身即 fnv1a64_hex ⇒ 缺省与 version 同值；
    // 调用方可原样传入编译结果，导出端不重算、不编造。
    std::string bitmap_hash;
};

struct OnnxExportReport {
    std::size_t nodes = 0;          // 写出的 ONNX 节点数（silu 展开为 2 个）
    std::size_t initializers = 0;
    std::size_t elements = 0;
    std::size_t outputs = 0;
    std::size_t custom_nodes = 0;   // 自定义域节点数（c2f/sppf/detect_head）
    std::string ir_hash;            // canonical IR hash（== metadata mylib_ir_hash）
};

// IR + 权重包 → 标准 ONNX 文件。weights 按 IR 节点名配对（缺权重 ⇒ 确定性失败）。
// path 以 UTF-8 窄字符串交给自研 writer（内部转宽字符）。
mylib::result<void> export_ir_to_onnx(const Ir& ir, const WeightBundle& weights,
                                      const std::filesystem::path& path,
                                      const OnnxExportOptions& opts = {},
                                      OnnxExportReport* report = nullptr);

}  // namespace AI::neural_network::v3::frontend

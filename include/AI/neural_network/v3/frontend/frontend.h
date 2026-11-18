// frontend.h - V3 前端公共契约（T3：JSON/ONNX → IR）
//
// 两个前端（frontend/json、frontend/onnx）产出的公共载荷：
// - 规范化 IR（C3 唯一真源）
// - 命名映射（源图节点名 ⇄ IR canonical 节点名；权重按名字配对，不按下标）
// - 权重包（ONNX 前端可直接提供；JSON 配置本无权重，权重由 CheckpointIO 另行装载）
// - 诊断（未识别节点清单 + 源节点总数；失败路径 C4 口径）
//
// 命名规范化（两前端必须同 hash 的关键）：
// - IR = 同一张图时，节点名与 value 名必须逐字节一致。本文件提供
//   canonicalize_ir：从图输出出发按端口序做结构化 DFS，节点名一律改为
//   n00/n01…（与源名无关），value 名改为 v_nXX，图输入 value 名改为 input。
//   这样 JSON 的 conv_1/bn_1… 与 ONNX 的 op_0/op_1… 对齐为同一套名字。
// - IR.name 规范化为 "network"（源图名/配置名保留在 CanonicalMap）。
// - 节点顺序、value 顺序一并按 DFS 序重排（IR 序列化本来按名排序，重排只是让
//   调试 dump 与 plan 取证顺序稳定）。
//
// 错误码（新增，沿用 V3C 前缀，登记在 compile.h 注释表与 compile.md 错误码表）：
//   V3C1019 JSON 前端解析/搬运失败（含 V3L* 细节）
//   V3C1020 ONNX 文件解析失败
//   V3C1021 ONNX 识别失败（不支持形态 / 图输入形态 / 未识别节点；诊断携带节点清单）
//   V3C1022 前端 IR 规范化失败 / 注册表缺 onnx_expand 规则
//   V3C1023 任务配置 JSON 解析/应用失败（frontend/json/task_config.cpp）

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "AI/neural_network/v3/ir/ir.h"
#include "mylib/result.hpp"

namespace AI::neural_network::v3::frontend {

// ── 诊断 ────────────────────────────────────────────────────────────────────
struct UnrecognizedNode {
    std::string name;     // 源图节点名（ONNX node.name / "<unnamed#i>"）
    std::string op_type;  // 源算子名（ONNX op_type）
    std::string reason;   // 未识别原因（人读）
};

struct SourceIOInfo {
    std::string name;                // 源图输入/输出张量名
    std::vector<std::int64_t> dims;  // 声明形状；-1 = 动态/未声明
};

struct FrontendDiagnostics {
    std::string detail;                        // 首个失败点说明（成功时为空）
    std::size_t source_nodes = 0;              // 源图节点/算子总数
    std::size_t consumed_nodes = 0;            // 被识别规则消费的节点数
    std::vector<UnrecognizedNode> unrecognized;  // 未识别节点清单（失败时非空）
    std::vector<SourceIOInfo> source_outputs;  // 源图声明输出（ONNX 有；JSON 空）
    // 源图声明输入（ONNX graph.input 声明序 + 真实名字；JSON 空）。
    // P1：canonical IR 的图输入值按两前端同 hash 口径规范化为 input / input_1…，
    // 真实名字与顺序经这里 + CanonicalMap::value（canonical → 源名）保留。
    std::vector<SourceIOInfo> source_inputs;
};

// ── 权重包（按 canonical 节点名承载；布局 = 库内布局，与 parameters() 同序） ──
struct WeightTensor {
    std::vector<std::size_t> shape;
    std::vector<float> values;
};

struct NodeWeights {
    std::string node;                 // IR canonical 节点名
    std::vector<WeightTensor> params; // 与 plan/nodes 算子 parameters() 同序
    // 递归 BN 出现序（BN 自身命中即停；复合算子按 sub_operators() DFS），
    // 与 CheckpointIO::collect_bn_in_tree 同一遍历契约
    std::vector<WeightTensor> running_mean;
    std::vector<WeightTensor> running_var;
};

struct WeightBundle {
    std::vector<NodeWeights> nodes;  // 按 canonical 节点名升序（规范化）

    const NodeWeights* find(const std::string& canonical_name) const noexcept;
    std::size_t tensor_count() const noexcept;   // params + running_mean + running_var
    std::size_t element_count() const noexcept;  // 全部 float 元素数
};

// ── 命名映射 ────────────────────────────────────────────────────────────────
struct CanonicalMap {
    // canonical → 源节点名（IR 内 canonical 名 → 原始 conv_1/op_0）
    std::map<std::string, std::string> node;
    // 源节点名 → canonical（权重按源名取用）
    std::map<std::string, std::string> source_node;
    // canonical → 源 value 名（诊断用）
    std::map<std::string, std::string> value;
    std::string source_ir_name;  // 规范化前 IR.name（源图/配置名）
};

// ── 前端产物 ────────────────────────────────────────────────────────────────
struct FrontendResult {
    Ir ir;
    CanonicalMap naming;
    WeightBundle weights;  // JSON 前端为空（配置无权重）
};

// 规范化 IR 的节点/value 命名与顺序（就地修改；失败 = 图不可达 / 环 / 桥存在）。
// 幂等：对已规范化 IR 再调用一次不改变任何字节（n00.. 的 DFS 序保持）。
mylib::result<CanonicalMap> canonicalize_ir(Ir& ir);

}  // namespace AI::neural_network::v3::frontend

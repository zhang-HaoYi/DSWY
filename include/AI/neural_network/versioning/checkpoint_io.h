// checkpoint_io.h - 检查点多格式导入导出（JSON / YAML / ONNX）
// 供 Trainer 与 InferenceEngine 共用：把一组算子的可训练参数权重落盘/回读
//
// 功能：
// - save_json / save_yaml / save_onnx：三种格式导出（save→load 回环一致）
// - load_into：按格式特征路由（标准 ONNX / JSON / YAML），回填各算子的 weight Parameter
//
// 设计约束：
// - JSON 用 nlohmann::json（AI 库已链接 nlohmann_json）
// - YAML：parser/yaml 仅有解析无写入，故用自研对称的 YAML 文本写出/读回（可回环）
// - ONNX：标准 ONNX protobuf（复用 parser/onnx），graph 节点=算子、
//   initializer=权重、metadata_props=训练元数据；旧自研 "MYONNX" 文本协议已废弃，
//   不再写入，读到时直接报错
// - 全程 mylib::result，不抛异常，无裸 new 持有

#pragma once

#include <string>
#include <vector>
#include <memory>

#include "mylib/result.hpp"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/config.h"
#include <nlohmann/json.hpp>

namespace parser {
namespace onnx {
struct model;
} // namespace onnx
} // namespace parser

namespace AI::neural_network {

// 检查点训练元数据：保存时随权重一同落盘（本阶段仅写不读）
struct CheckpointMetadata {
    int epoch = 0;          // 保存时的轮次编号（1 基）
    float avg_loss = 0.0f;  // 该轮平均损失
};

// ONNX 保存可选上下文：携带结构信息，供 A 方案（metadata mylib_config）与
// D 方案（多输入节点按 connections 写真实父边）使用。
// 三个字段均可空，缺省行为与旧版一致：
// - config 空            → 不写 mylib_config 键（旧 onnx 读取方零破坏）
// - operator_names/connections 空 → 图仍写线性链（旧版行为）
// 传入 operator_names 时必须与 connections 成对、且与 ops 等长（拓扑序）
struct OnnxSaveContext {
    const NetworkConfig* config = nullptr;                  // resolved NetworkConfig（融合前结构 + 已 resolve 的 nc）
    const std::vector<std::string>* operator_names = nullptr; // 与 ops 等长，融合后拓扑序（dag->operator_names）
    const std::vector<Connection>* connections = nullptr;     // 融合后生效连接（dag_state->connections）
};

// 检查点读写器（静态接口）
class CheckpointIO {
public:
    // ── 三格式导出：把一批算子的参数权重写为结构化数据 ──
    // save_json：写 nlohmann::json 文本
    // metadata 非空时在根节点附加 "metadata" 节点；缺省 nullptr 时输出与旧版本一致
    static mylib::result<void> save_json(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const std::string& path,
        const CheckpointMetadata* metadata = nullptr);

    // save_yaml：写 YAML 文本（自研对称格式，见实现注释）
    static mylib::result<void> save_yaml(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const std::string& path,
        const CheckpointMetadata* metadata = nullptr);

    // save_onnx：写标准 ONNX protobuf（复用 parser/onnx，graph 节点=算子、initializer=权重）
    // ctx 非空且 config 非空 → 追加 metadata_props 键 mylib_config（resolved NetworkConfig
    // JSON，可被 ConfigParser::parse_json 回读）；ctx->operator_names/connections 非空 →
    // 多输入节点按 connections 写真实父边（D）；ctx 为空 → 与旧版逐字节一致（线性链、无 mylib_config）
    static mylib::result<void> save_onnx(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const std::string& path,
        const CheckpointMetadata* metadata = nullptr,
        const OnnxSaveContext* ctx = nullptr);

    // ── 通用保存：按扩展名路由到上述三格式之一 ──
    // ctx 仅对 .onnx 生效（json/yaml 忽略），缺省 nullptr 行为与旧版一致
    static mylib::result<void> save(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const std::string& path,
        const OnnxSaveContext* ctx = nullptr);

    // ── 通用保存（携带训练元数据）：按扩展名路由，metadata 写入根节点 ──
    static mylib::result<void> save(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const std::string& path,
        const CheckpointMetadata& metadata);

    // ── 通用保存（训练元数据 + 结构上下文）：ctx 仅对 .onnx 生效 ──
    static mylib::result<void> save(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        const std::string& path,
        const CheckpointMetadata& metadata,
        const OnnxSaveContext* ctx);

    // ── 回读：按扩展名/魔数路由，回填各算子的 weight 参数 ──
    // 注意：ops 内的算子须已按相同结构与顺序创建（setup 过）
    static mylib::result<void> load_into(
        const std::string& path,
        const std::vector<std::shared_ptr<OperatorBase>>& ops);

private:
    static constexpr int kVersion = 1;                // 检查点版本

    // 构建标准 json 结构（operators -> {name, type, params:[{shape,data}]}）
    // metadata 非空时在根节点写入 "metadata" 节点；缺省 nullptr 时不写该键（输出不变）
    static void build_json(
        const std::vector<std::shared_ptr<OperatorBase>>& ops,
        nlohmann::json& doc,
        const CheckpointMetadata* metadata = nullptr);

    // 把 json 结构回填到算子参数（数量/大小校验）
    static mylib::result<void> apply_json(
        const nlohmann::json& doc,
        const std::vector<std::shared_ptr<OperatorBase>>& ops);

    // 把标准 ONNX 图回填到算子参数（节点数/类型/initializer 元数校验）
    static mylib::result<void> load_onnx_into(
        const parser::onnx::model& m,
        const std::vector<std::shared_ptr<OperatorBase>>& ops);

    // 递归 json -> YAML 文本（块映射 + 行内流序列）
    static std::string json_to_yaml_text(const nlohmann::json& doc);

    // 反序列化 YAML 文本 -> json（与 json_to_yaml_text 对称）
    static mylib::result<nlohmann::json> yaml_text_to_json(const std::string& text);
};

} // namespace AI::neural_network
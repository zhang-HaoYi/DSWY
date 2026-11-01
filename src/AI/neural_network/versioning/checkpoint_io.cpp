// checkpoint_io.cpp - 检查点多格式导入导出实现
//
// 设计要点：
// - JSON：nlohmann::json 序列化 <算子type, 参数数组>，浮点经 json 高精度读写，可精确回环
// - YAML：parser/yaml 仅提供解析无写入，故自研"扁平 key: value" YAML 文本（下标定位）
//   写出与读回对称，保证 save→load 数值一致
// - ONNX：标准 ONNX protobuf（复用 parser/onnx 的解析与序列化），
//   graph 节点=算子、initializer=权重、metadata_props=训练元数据；
//   旧自研 "MYONNX" 文本协议已废弃，读到时直接报错
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/core/aligned_allocator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"   // 复合算子树内查找内部 BN（running 统计往返）
#include "AI/neural_network/runtime/dag_builder.h"   // D 方案：get_dependencies 复用父边排序口径
#include "AI/neural_network/versioning/onnx/onnx_selfdesc.h"  // T1：属性映射表 + 图输入/输出维度推断
#include "AI/neural_network/versioning/onnx/standard_exporter.h"  // T2：标准算子图（双形态出口）
#include "parser/onnx/onnx_parser.h"
#include "parser/onnx/onnx_writer.h"

#include <fstream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <map>

namespace AI::neural_network {

// T1 自描述子模块（属性映射表 + 图输入/输出维度推断）的短别名
namespace selfdesc = versioning::onnx;

namespace {

// 取路径的文件名部分（兼容 '/' 与 '\\'）；用于 metadata 里记录标准图产物名（不写绝对路径）
std::string file_name_of(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

// 读取整个文件为字节（标准 ONNX 为二进制 protobuf，统一按字节读入再分流）
mylib::result<std::vector<uint8_t>> read_file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return mylib::result<std::vector<uint8_t>>::failure(
            mylib::error_code::io_error, "CheckpointIO: 无法打开文件读取: " + path);
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string data = ss.str();
    return mylib::result<std::vector<uint8_t>>::success(
        std::vector<uint8_t>(data.begin(), data.end()));
}

// 写整个文件
mylib::result<void> write_file_text(const std::string& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    if (!out.is_open()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error, "CheckpointIO: 无法打开文件写入: " + path);
    }
    out << text;
    out.flush();
    if (!out.good()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error, "CheckpointIO: 写入文件失败: " + path);
    }
    return mylib::result<void>::success();
}

// 判断字符串是否以后缀结尾
bool ends_with(const std::string& s, const std::string& suffix) {
    if (suffix.size() > s.size()) return false;
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// 把 vector<float> 拼成逗号分隔字符串（setprecision 保证 float 精确回环）
std::string join_floats(const std::vector<float>& vals) {
    std::ostringstream ss;
    ss << std::setprecision(9);
    for (size_t i = 0; i < vals.size(); ++i) {
        if (i) ss << ",";
        ss << vals[i];
    }
    return ss.str();
}

// 把逗号分隔字符串解析为 vector<float>
std::vector<float> split_floats(const std::string& s) {
    std::vector<float> out;
    std::stringstream ss(s);
    std::string token;
    while (std::getline(ss, token, ',')) {
        // 去掉空白
        size_t b = token.find_first_not_of(" \t");
        size_t e = token.find_last_not_of(" \t");
        if (b == std::string::npos) continue;
        try {
            out.push_back(std::stof(token.substr(b, e - b + 1)));
        } catch (...) {
            out.push_back(0.0f);
        }
    }
    return out;
}

// 把 vector<size_t> 拼成逗号分隔字符串
std::string join_shape(const std::vector<size_t>& shapes) {
    std::ostringstream ss;
    for (size_t i = 0; i < shapes.size(); ++i) {
        if (i) ss << ",";
        ss << shapes[i];
    }
    return ss.str();
}

// 把逗号分隔字符串解析为 vector<size_t>
std::vector<size_t> split_shape(const std::string& s) {
    std::vector<size_t> out;
    std::stringstream ss(s);
    std::string token;
    while (std::getline(ss, token, ',')) {
        size_t b = token.find_first_not_of(" \t");
        size_t e = token.find_last_not_of(" \t");
        if (b == std::string::npos) continue;
        try {
            out.push_back(static_cast<size_t>(std::stoull(token.substr(b, e - b + 1))));
        } catch (...) {
            out.push_back(0);
        }
    }
    return out;
}

// 解析扁平 YAML 键：op_<i>_<field> 或 op_<i>_param_<j>_<field>
bool parse_flat_key(const std::string& key, size_t& i, bool& is_param,
                    size_t& j, std::string& field) {
    if (key.rfind("op_", 0) != 0) return false;
    size_t p = 3;
    size_t ds = p;
    while (p < key.size() && std::isdigit(static_cast<unsigned char>(key[p]))) ++p;
    if (p == ds) return false;                       // 缺少数字
    i = static_cast<size_t>(std::stoul(key.substr(ds, p - ds)));
    if (p >= key.size() || key[p] != '_') return false;
    ++p;
    std::string rest = key.substr(p);
    const std::string kParam = "param_";
    if (rest.rfind(kParam, 0) == 0) {
        // 算子参数形：param_<j>_<field>
        size_t q = kParam.size();
        size_t jd = q;
        while (q < rest.size() && std::isdigit(static_cast<unsigned char>(rest[q]))) ++q;
        if (q == jd) return false;
        j = static_cast<size_t>(std::stoul(rest.substr(jd, q - jd)));
        if (q >= rest.size() || rest[q] != '_') return false;
        field = rest.substr(q + 1);
        is_param = true;
        return (field == "shape" || field == "data");
    }
    // 算子标量形：name / type
    is_param = false;
    field = rest;
    return (field == "name" || field == "type");
}

// 确保 jops 中第 idx 个算子槽位已初始化为基本结构（用 push_back 扩容，nlohmann 无 resize）
void ensure_op(nlohmann::json& jops, size_t idx) {
    while (jops.size() <= idx) jops.push_back(nlohmann::json());
    if (jops[idx].is_null()) {
        nlohmann::json jo;
        jo["name"] = "op_" + std::to_string(idx);
        jo["type"] = "";
        jo["params"] = nlohmann::json::array();
        jops[idx] = std::move(jo);
    }
}

// 确保第 i 个算子的第 j 个参数槽位存在（数组不足以容纳时补占位）
void ensure_param_slot(nlohmann::json& jops, size_t i, size_t j) {
    ensure_op(jops, i);
    auto& params = jops[i]["params"];
    while (params.size() <= j) {
        params.push_back(nlohmann::json{
            {"shape", nlohmann::json::array()}, {"data", nlohmann::json::array()}});
    }
}

// 递归收集算子树内全部 BatchNorm（conv_bn_silu 单 BN / C2f·SPPF 多 BN 的 running 统计
// 都在内部 BN 子算子里）。BN 自身非复合，命中即停；复合按 sub_operators 顺序 DFS 递归。
// 【遍历序钉死】新名统计序号 k = 本函数**首次命中 BN 的次序**（0 起）——save 与 load
// 必须共用本函数、同序取数，两侧都不得各自另写遍历（否则 k 与 BN 错位即静默串统计）。
void collect_bn_in_tree(OperatorBase* op,
                        std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) {
            collect_bn_in_tree(sub.get(), out);
        }
    }
}

} // namespace

// ==============================================================================
// 标准 json 结构构建 / 回填
// ==============================================================================
void CheckpointIO::build_json(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    nlohmann::json& doc,
    const CheckpointMetadata* metadata) {
    doc["format"] = "mylib_ckpt";
    doc["version"] = kVersion;
    // 训练元数据：非空才写该键，保证无 metadata 时输出与旧版本字节级一致
    if (metadata) {
        doc["metadata"] = {
            {"epoch", metadata->epoch},
            {"avg_loss", metadata->avg_loss},
        };
    }
    nlohmann::json jops = nlohmann::json::array();
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& op = ops[i];
        nlohmann::json jop;
        // OperatorBase 不暴露名字，用位置索引标识，加载按顺序回填
        //（JSON/YAML 结构本就不携带 BN running 统计——维持现状，只有 ONNX 侧做统计往返）
        jop["name"] = "op_" + std::to_string(i);
        jop["type"] = op->type();
        nlohmann::json jparams = nlohmann::json::array();
        const auto& params = op->parameters();
        for (size_t p = 0; p < params.size(); ++p) {
            const auto& t = params[p]->value();
            nlohmann::json jp;
            nlohmann::json jshape = nlohmann::json::array();
            for (auto d : t.shape()) jshape.push_back(d);
            jp["shape"] = jshape;
            jp["data"] = t.values();  // vector<float> 直接转 json
            jparams.push_back(std::move(jp));
        }
        jop["params"] = std::move(jparams);
        jops.push_back(std::move(jop));
    }
    doc["operators"] = std::move(jops);
}

mylib::result<void> CheckpointIO::apply_json(
    const nlohmann::json& doc,
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    if (!doc.contains("operators") || !doc["operators"].is_array()) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error, "CheckpointIO: 缺少 operators 数组");
    }
    const auto& jops = doc["operators"];
    if (jops.size() != ops.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error,
            "CheckpointIO: 检查点算子数与当前算子数不一致");
    }
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& jop = jops[i];
        auto& params = ops[i]->parameters();
        if (!jop.contains("params") || !jop["params"].is_array()) {
            return mylib::result<void>::failure(
                mylib::error_code::serialization_error,
                "CheckpointIO: 算子缺少 params");
        }
        const auto& jparams = jop["params"];
        if (jparams.size() != params.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::serialization_error,
                "CheckpointIO: 算子参数数目不一致（op_" + std::to_string(i) + "）");
        }
        for (size_t p = 0; p < params.size(); ++p) {
            const auto& jp = jparams[p];
            std::vector<float> data = jp.value("data", std::vector<float>{});
            // 校验元数一致后回填
            auto& vals = params[p]->value().values();
            if (data.size() != vals.size()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: 参数元数不一致（op_" + std::to_string(i) +
                    " param_" + std::to_string(p) + "）");
            }
            std::copy(data.begin(), data.end(), vals.begin());
        }
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// 三格式导出
// ==============================================================================
mylib::result<void> CheckpointIO::save_json(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata* metadata) {
    nlohmann::json doc;
    build_json(ops, doc, metadata);
    return write_file_text(path, doc.dump(2));
}

mylib::result<void> CheckpointIO::save_yaml(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata* metadata) {
    nlohmann::json doc;
    build_json(ops, doc, metadata);
    return write_file_text(path, json_to_yaml_text(doc));
}

mylib::result<void> CheckpointIO::save_onnx(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata* metadata,
    const OnnxSaveContext* ctx) {
    // ── A 方案 + D 方案：上下文校验与 mylib_config 序列化 ──
    std::string mylib_config_json;   // 非空才写入 metadata_props（A）
    if (ctx) {
        const bool have_names = ctx->operator_names != nullptr;
        const bool have_conns = ctx->connections != nullptr;
        if (have_names != have_conns) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "CheckpointIO: OnnxSaveContext 不完整（operator_names 与 connections 必须成对提供）");
        }
        if (have_names && ctx->operator_names->size() != ops.size()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "CheckpointIO: OnnxSaveContext operator_names 数目与 ops 不一致（" +
                std::to_string(ctx->operator_names->size()) + " / " +
                std::to_string(ops.size()) + "）");
        }
        if (ctx->config) {
            // A（主）：resolved NetworkConfig 序列化入 metadata_props 键 mylib_config，
            // 推理侧缺外部 _config.json 时经 ConfigParser::parse_json 重建 DAG
            auto js = ConfigParser::to_json(*ctx->config);
            if (!js.ok()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: mylib_config 序列化失败: " + js.message());
            }
            mylib_config_json = std::move(js.value());
        }
    }

    // ── T2 双形态：先把标准算子图**构建**出来（结构不支持 / 算子未 setup / 缺必需
    //    config 字段时直接失败，如此不会留下"融合图写了、标准图没写"的半成品），
    //    真正落盘在融合图写出成功之后 ──
    const bool dual_form = (ctx != nullptr) && ctx->write_standard_form;
    std::string standard_path;
    versioning::onnx::std_graph standard_graph;
    if (dual_form) {
        auto built = versioning::onnx::build_standard_graph(ops, ctx);
        if (!built.ok()) {
            return mylib::result<void>::failure(
                built.error(), "CheckpointIO: 标准算子图构建失败: " + built.message());
        }
        standard_graph = std::move(built.value());
        standard_path = versioning::onnx::standard_form_path(path);
    }

    // 标准 ONNX ModelProto：节点=算子、initializer=权重、metadata_props=训练元数据
    parser::onnx::model m;
    m.ir_version = 7;
    m.ir_version_set = true;
    m.producer_name = "mylib_neural_network";

    parser::onnx::operator_set_id std_opset;
    std_opset.domain = "";
    std_opset.version = 13;
    std_opset.version_set = true;
    m.opset_import.push_back(std_opset);
    parser::onnx::operator_set_id mylib_opset;
    mylib_opset.domain = "mylib";   // 自定义算子域（算子 type 为内部命名，非标准 ONNX 算子）
    mylib_opset.version = 1;
    mylib_opset.version_set = true;
    m.opset_import.push_back(mylib_opset);

    m.metadata_props.emplace_back("format", "mylib_ckpt");
    m.metadata_props.emplace_back("checkpoint_version", std::to_string(kVersion));
    // T1 格式键（纯增量，既有键语义不变）：
    // - mylib_graph_form：图形态（本轮恒 "fused" 内部融合图；T2 标准图形态另行取值）
    // - mylib_attr_schema：节点 attribute 的 Schema 版本（映射表版本）
    // - mylib_operator_count：节点数（读侧可先校验规模再看 mylib_config）
    // - mylib_input_layout：图输入布局（image / sequence）
    m.metadata_props.emplace_back("mylib_graph_form", selfdesc::kGraphFormFused);
    m.metadata_props.emplace_back("mylib_attr_schema",
                                  std::to_string(selfdesc::kAttrSchemaVersion));
    m.metadata_props.emplace_back("mylib_operator_count", std::to_string(ops.size()));
    m.metadata_props.emplace_back(
        "mylib_input_layout",
        (ops.empty() || !ops.front()) ? "unknown" : layout_name(ops.front()->layout()));
    // A 方案：内嵌 resolved NetworkConfig（键 mylib_config，与旧分支 yolov8_onnx_io 同名先例）
    if (!mylib_config_json.empty()) {
        m.metadata_props.emplace_back("mylib_config", mylib_config_json);
    }
    // T2 双形态：融合图侧记录标准形态产物文件名（不写绝对路径；纯增量，缺省不写）
    if (dual_form) {
        m.metadata_props.emplace_back(selfdesc::kStdFormMetadataKey,
                                      file_name_of(standard_path));
    }
    // 训练元数据：非空才写，保证无 metadata 时与 JSON 分支"缺省不写"语义一致
    if (metadata) {
        m.metadata_props.emplace_back("epoch", std::to_string(metadata->epoch));
        std::ostringstream loss_ss;
        loss_ss << std::setprecision(9) << metadata->avg_loss;
        m.metadata_props.emplace_back("avg_loss", loss_ss.str());
    }

    auto g = std::make_shared<parser::onnx::graph>();
    g->name = "checkpoint";
    // D 方案：按 connections 写真实父边时需要 names 引用（校验已保证非空且等长）
    const bool use_real_edges = ctx && ctx->connections && ctx->operator_names;
    // T1：节点名 → 同名 OperatorConfig（attr_source::config 的属性回落来源；缺则省略该类属性）
    std::map<std::string, const OperatorConfig*> config_ops;
    if (ctx && ctx->config && ctx->operator_names) {
        for (const auto& oc : ctx->config->operators) {
            if (!oc.name.empty()) config_ops.emplace(oc.name, &oc);
        }
    }
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& op = ops[i];
        auto n = std::make_shared<parser::onnx::node>();
        n->name = "op_" + std::to_string(i);
        n->op_type = op->type();
        n->domain = "mylib";
        // T1：自描述属性（映射表驱动）。未登记类型在此处得到确定性错误，绝不静默留空。
        {
            selfdesc::attr_context attr_ctx;
            attr_ctx.config = ctx ? ctx->config : nullptr;
            attr_ctx.operator_names = ctx ? ctx->operator_names : nullptr;
            if (ctx && ctx->operator_names &&
                i < ctx->operator_names->size()) {
                auto cit = config_ops.find((*ctx->operator_names)[i]);
                if (cit != config_ops.end()) attr_ctx.config_op = cit->second;
            }
            auto attrs = selfdesc::collect_attributes(*op, attr_ctx);
            if (!attrs.ok()) {
                return mylib::result<void>::failure(
                    attrs.error(),
                    "CheckpointIO: ONNX 属性写出失败（op_" + std::to_string(i) +
                    " type=" + op->type() + "）: " + attrs.message());
            }
            n->attribute = std::move(attrs.value());
        }
        if (use_real_edges) {
            // D：数据输入 = 按 input_index 排序的真实父边（复用 DAGBuilder::get_dependencies
            // 口径：-1 排最后、按出现序稳定）；权重 initializer 仍追加在数据输入之后
            const auto& names = *ctx->operator_names;
            const auto deps = runtime::DAGBuilder::get_dependencies(names[i], *ctx->connections);
            if (deps.empty()) {
                n->input.push_back("input");   // 无父边节点吃图唯一外部输入
            } else {
                for (const auto& parent : deps) {
                    if (parent == "input") {
                        n->input.push_back("input");
                        continue;
                    }
                    auto it = std::find(names.begin(), names.end(), parent);
                    if (it == names.end()) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "CheckpointIO: 连接引用的父算子不在导出算子列表（op_" +
                            std::to_string(i) + " ← " + parent + "）");
                    }
                    n->input.push_back("op_" +
                        std::to_string(static_cast<size_t>(it - names.begin())) + "_out");
                }
            }
        } else {
            // 旧版线性链（无上下文）：数据输入在第 0 位
            n->input.push_back(i == 0 ? "input" : "op_" + std::to_string(i - 1) + "_out");
        }
        const auto& params = op->parameters();
        for (size_t p = 0; p < params.size(); ++p) {
            const std::string iname =
                "op_" + std::to_string(i) + "_param_" + std::to_string(p);
            n->input.push_back(iname);
            const auto& t = params[p]->value();
            parser::onnx::tensor ten;
            for (auto d : t.shape()) ten.dims.push_back(static_cast<int64_t>(d));
            ten.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
            ten.name = iname;
            ten.has_raw = true;
            const auto& vals = t.values();
            ten.raw_data.resize(vals.size() * sizeof(float));
            if (!vals.empty()) {
                std::memcpy(ten.raw_data.data(), vals.data(), vals.size() * sizeof(float));
            }
            g->initializer.push_back(std::move(ten));
        }
        // BN 推理统计持久化——新名 op_{i}_bn_{k}_running_mean/_var
        //（running 不是 Parameter，不走 param initializer、不挂节点 input——
        //  load_onnx_into 对"带 initializer 的 input"按 op_{i}_param_{p} 校验）。
        // i=顶层算子索引；k=collect_bn_in_tree 的 DFS 遍历序（0 起，序号契约见该函数注释，
        // save/load 共用同一函数同序）。凡树内 BN 数 n≥1 即写 k=0..n-1 全套新名对：
        // 顶层独立 BN（n=1）/ conv_bn_silu（n=1）/ C2f·SPPF（n≥2）一并覆盖——症状闭环轮
        // 取代上一轮「仅单 BN 写旧名、多 BN 跳过」（否则多 BN 复合导出后 eval 仍吃 0/1 统计）。
        // n=0 不写。旧名 op_{i}_running_* 自本版起不再写出（读侧仍兼容，见 load 分支）。
        {
            std::vector<operators::BatchNormOperator*> bns;
            collect_bn_in_tree(op.get(), bns);
            const std::string pre = "op_" + std::to_string(i) + "_bn_";
            const auto push_running = [&g](const std::string& iname,
                                           const core::aligned_vector<float>& vals) {
                parser::onnx::tensor ten;
                ten.dims.push_back(static_cast<int64_t>(vals.size()));   // dims = {channels}
                ten.data_type = static_cast<int32_t>(parser::onnx::data_type::float_);
                ten.name = iname;
                ten.has_raw = true;
                ten.raw_data.resize(vals.size() * sizeof(float));
                if (!vals.empty()) {
                    std::memcpy(ten.raw_data.data(), vals.data(), vals.size() * sizeof(float));
                }
                g->initializer.push_back(std::move(ten));
            };
            for (size_t k = 0; k < bns.size(); ++k) {
                const std::string ks = std::to_string(k);
                push_running(pre + ks + "_running_mean", bns[k]->running_mean());
                push_running(pre + ks + "_running_var", bns[k]->running_var());
            }
        }
        n->output.push_back("op_" + std::to_string(i) + "_out");
        g->node.push_back(std::move(n));
    }

    // 输入输出描述：elem_type=float，dim(s) 按 T1 自描述推断（推断不出则写符号维度；
    // 秩也未知时保持旧行为：只写 elem_type 不写 shape）
    selfdesc::shape_hint in_shape;
    if (ctx && ctx->input_dims) {
        in_shape = selfdesc::shape_from_dims(*ctx->input_dims);
    } else {
        in_shape = selfdesc::infer_graph_input_shape(ops, ctx ? ctx->config : nullptr);
    }
    g->input.push_back(selfdesc::make_value_info(
        "input", in_shape, static_cast<int32_t>(parser::onnx::data_type::float_)));
    if (!ops.empty()) {
        selfdesc::shape_hint out_shape;
        if (ctx && ctx->output_dims) {
            out_shape = selfdesc::shape_from_dims(*ctx->output_dims);
        } else {
            // 逐节点形状传播（仅取末端节点结果；中间节点 value_info 本轮不补全）
            const std::vector<std::string> no_names;
            const std::vector<Connection> no_conns;
            const std::vector<std::string>& names_ref =
                (ctx && ctx->operator_names) ? *ctx->operator_names : no_names;
            const std::vector<Connection>& conns_ref =
                (ctx && ctx->connections) ? *ctx->connections : no_conns;
            auto hints = selfdesc::infer_graph_shapes(
                ops, names_ref, conns_ref, in_shape, ctx ? ctx->config : nullptr);
            if (!hints.ok()) {
                return mylib::result<void>::failure(
                    hints.error(),
                    "CheckpointIO: ONNX 图输出维度推断失败: " + hints.message());
            }
            if (!hints.value().empty()) out_shape = hints.value().back();
        }
        g->output.push_back(selfdesc::make_value_info(
            "op_" + std::to_string(ops.size() - 1) + "_out", out_shape,
            static_cast<int32_t>(parser::onnx::data_type::float_)));
    }
    m.graph = g;

    auto wres = parser::onnx::to_file(m, path);
    if (!wres.ok()) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error,
            "CheckpointIO: ONNX 写出失败: " + wres.error_string());
    }

    // ── T2 双形态：融合图写成功后，再落标准算子图（另一个文件，互不改写）──
    if (dual_form) {
        auto swr = versioning::onnx::write_standard_graph(standard_graph, standard_path);
        if (!swr.ok()) {
            return mylib::result<void>::failure(
                swr.error(),
                "CheckpointIO: 标准算子图写出失败（融合图已写出 " + file_name_of(path) +
                "）: " + swr.message());
        }
        if (ctx->standard_path_out) *ctx->standard_path_out = standard_path;
    }
    return mylib::result<void>::success();
}

mylib::result<void> CheckpointIO::save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const OnnxSaveContext* ctx) {
    // ctx 仅 .onnx 生效：json/yaml 无结构上下文语义，缺省 nullptr 与旧版一致
    if (ends_with(path, ".json"))       return save_json(ops, path);
    if (ends_with(path, ".yaml") || ends_with(path, ".yml")) return save_yaml(ops, path);
    if (ends_with(path, ".onnx"))       return save_onnx(ops, path, nullptr, ctx);
    // 未知扩展名默认按 JSON
    return save_json(ops, path);
}

mylib::result<void> CheckpointIO::save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata& metadata) {
    if (ends_with(path, ".json"))       return save_json(ops, path, &metadata);
    if (ends_with(path, ".yaml") || ends_with(path, ".yml")) return save_yaml(ops, path, &metadata);
    if (ends_with(path, ".onnx"))       return save_onnx(ops, path, &metadata);
    // 未知扩展名默认按 JSON
    return save_json(ops, path, &metadata);
}

mylib::result<void> CheckpointIO::save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path,
    const CheckpointMetadata& metadata,
    const OnnxSaveContext* ctx) {
    if (ends_with(path, ".json"))       return save_json(ops, path, &metadata);
    if (ends_with(path, ".yaml") || ends_with(path, ".yml")) return save_yaml(ops, path, &metadata);
    if (ends_with(path, ".onnx"))       return save_onnx(ops, path, &metadata, ctx);
    // 未知扩展名默认按 JSON
    return save_json(ops, path, &metadata);
}

// ==============================================================================
// 回读
// ==============================================================================
mylib::result<void> CheckpointIO::load_into(
    const std::string& path,
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    auto bytes_res = read_file_bytes(path);
    if (!bytes_res.ok()) {
        return mylib::result<void>::failure(bytes_res.error(), bytes_res.message());
    }
    const std::vector<uint8_t>& bytes = bytes_res.value();

    // 1) 标准 ONNX protobuf：预筛通过则按 ONNX 解析回填
    if (parser::onnx::is_onnx_buffer(bytes)) {
        auto parsed = parser::onnx::parse_from_buffer(bytes);
        if (!parsed.ok()) {
            return mylib::result<void>::failure(
                mylib::error_code::serialization_error,
                "CheckpointIO: ONNX 解析失败: " + parsed.error_string());
        }
        return load_onnx_into(parsed.value(), ops);
    }

    // 后续为文本格式：转回字符串分流
    const std::string content(bytes.begin(), bytes.end());

    // 2) 旧 MYONNX 协议已废弃：不解析其内容，直接给出提示
    if (content.rfind("MYONNX", 0) == 0) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error,
            "CheckpointIO: 旧 MYONNX 格式已废弃，不再支持读取，请重新导出为标准 ONNX");
    }

    // 3) 找第一个非空白字符，区分 JSON 与 YAML
    nlohmann::json doc;
    size_t start = content.find_first_not_of(" \t\r\n");
    bool is_json = (start != std::string::npos) && (content[start] == '{');
    if (is_json) {
        try {
            doc = nlohmann::json::parse(content);
        } catch (const std::exception& e) {
            return mylib::result<void>::failure(
                mylib::error_code::parse_error,
                std::string("CheckpointIO: JSON 解析失败: ") + e.what());
        }
    } else {
        auto yaml_doc = yaml_text_to_json(content);
        if (!yaml_doc.ok()) {
            return mylib::result<void>::failure(yaml_doc.error(), yaml_doc.message());
        }
        doc = std::move(yaml_doc.value());
    }
    return apply_json(doc, ops);
}

mylib::result<void> CheckpointIO::load_onnx_into(
    const parser::onnx::model& m,
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    if (!m.graph) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error, "CheckpointIO: ONNX 模型缺少 graph");
    }
    const auto& g = *m.graph;
    if (g.node.size() != ops.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::serialization_error,
            "CheckpointIO: ONNX 节点数与当前算子数不一致（文件 " +
            std::to_string(g.node.size()) + " / 当前 " + std::to_string(ops.size()) + "）");
    }
    for (size_t i = 0; i < ops.size(); ++i) {
        const auto& n = g.node[i];
        if (!n) {
            return mylib::result<void>::failure(
                mylib::error_code::serialization_error,
                "CheckpointIO: ONNX 节点为空（op_" + std::to_string(i) + "）");
        }
        if (n->op_type != ops[i]->type()) {
            return mylib::result<void>::failure(
                mylib::error_code::serialization_error,
                "CheckpointIO: ONNX 节点类型不一致（op_" + std::to_string(i) +
                ": 文件 " + n->op_type + " / 当前 " + ops[i]->type() + "）");
        }
        auto& params = ops[i]->parameters();
        // D 改动后的输入布局：[数据输入0, 数据输入1, ..., 权重0, 权重1, ...]（多数据输入）
        // 或 [数据输入, 权重...]（旧线性链）——参数回填一律按约定名 op_{i}_param_{p}
        // 直取 initializer，不依赖 input 顺序/下标：数据边（无对应 initializer）自然跳过，
        // 旧线性链文件的 initializer 名相同 ⇒ 向后兼容
        const std::string param_prefix = "op_" + std::to_string(i) + "_param_";
        // 1) 校验"带 initializer 的输入"必为参数段且下标不越界（BN running 不挂 input，
        //    其他非参数名 initializer 挂进 input 视为文件语义非法）
        for (const auto& in_name : n->input) {
            if (!g.get_initializer(in_name)) continue;   // 数据边：无 initializer，跳过
            if (in_name.rfind(param_prefix, 0) != 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 输入引用了非参数 initializer: " + in_name);
            }
            const std::string suffix = in_name.substr(param_prefix.size());
            size_t p = 0;
            bool digits_ok = !suffix.empty();
            for (char c : suffix) {
                if (c < '0' || c > '9') { digits_ok = false; break; }
                const size_t digit = static_cast<size_t>(c - '0');
                if (p > (std::numeric_limits<size_t>::max() - digit) / 10) {
                    digits_ok = false; break;
                }
                p = p * 10 + digit;
            }
            if (!digits_ok) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 参数 initializer 命名非法: " + in_name);
            }
            if (p >= params.size()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 算子参数数多于当前算子（op_" +
                    std::to_string(i) + "）");
            }
        }
        // 2) 按约定名逐参数回填（与 apply_json 同语义：元数一致才拷贝）
        for (size_t p = 0; p < params.size(); ++p) {
            const std::string iname = param_prefix + std::to_string(p);
            const auto* t = g.get_initializer(iname);
            if (!t) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 缺少 initializer: " + iname);
            }
            std::vector<float> vals;
            if (!t->to_floats(vals)) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 参数无法读取为 float（op_" + std::to_string(i) +
                    " param_" + std::to_string(p) + "）");
            }
            auto& dst = params[p]->value().values();
            if (vals.size() != dst.size()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: 参数元数不一致（op_" + std::to_string(i) +
                    " param_" + std::to_string(p) + "）");
            }
            std::copy(vals.begin(), vals.end(), dst.begin());
        }
        // ── BN running 统计回填：新名优先，旧名回兼容（均为纯增量激活）──
        // 新名 op_{i}_bn_{k}_running_*：k = collect_bn_in_tree 的 DFS 遍历序（save/load
        // 共用该函数同序，见其注释）；新旧名并存 → **新名优先、旧名忽略**。
        // 旧名 op_{i}_running_*（历史导出：HEAD 顶层 BN / 上一轮单 BN 复合）→ 仅当无任何
        // 新名时走旧语义。两类名都不存在（官方 yolov8n、无统计导出）→ 两缺静默跳过，
        // 与 HEAD 逐位同——新回填只在名实际存在时激活，统一加载器向后兼容红线不破。
        const std::string new_pre = "op_" + std::to_string(i) + "_bn_";
        bool has_new_name = false;
        for (const auto& init : g.initializer) {
            if (init.name.rfind(new_pre, 0) == 0 &&
                init.name.find("_running_") != std::string::npos) {
                has_new_name = true;
                break;
            }
        }
        const std::string mean_name = "op_" + std::to_string(i) + "_running_mean";
        const std::string var_name = "op_" + std::to_string(i) + "_running_var";
        const auto* t_mean = g.get_initializer(mean_name);
        const auto* t_var = g.get_initializer(var_name);

        // 新旧分支共用回填体：to_floats → 长度校验（**该 BN 自身 gamma 元数**，
        // 复合算子顶层参数首项是 conv 权重不可当通道数）→ set_running
        auto fill_bn_running = [&](operators::BatchNormOperator* bn,
                                   const parser::onnx::tensor* tm,
                                   const parser::onnx::tensor* tv,
                                   const std::string& tag) -> mylib::result<void> {
            std::vector<float> mean_vals;
            std::vector<float> var_vals;
            if (!tm->to_floats(mean_vals) || !tv->to_floats(var_vals)) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX BN 推理统计无法读取为 float（" + tag + "）");
            }
            const auto& bn_params = bn->parameters();
            const size_t channels =
                bn_params.empty() ? 0 : bn_params[0]->value().values().size();
            if (mean_vals.size() != channels || var_vals.size() != channels) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX BN 推理统计长度与通道数不一致（" + tag +
                    " 期望 " + std::to_string(channels) +
                    " mean " + std::to_string(mean_vals.size()) +
                    " var " + std::to_string(var_vals.size()) + "）");
            }
            core::aligned_vector<float> mean_vec(mean_vals.begin(), mean_vals.end());
            core::aligned_vector<float> var_vec(var_vals.begin(), var_vals.end());
            auto set_res = bn->set_running(mean_vec, var_vec);
            if (!set_res.ok()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX BN 推理统计回填失败（" + tag +
                    "）: " + set_res.message());
            }
            return mylib::result<void>::success();
        };

        if (has_new_name) {
            // ── 新名分支：k=0..n-1 恰好齐全（缺一/超范围/命名非法均报错，含具体 k）──
            std::vector<operators::BatchNormOperator*> bns;
            collect_bn_in_tree(ops[i].get(), bns);
            if (bns.empty()) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 存在 BN 统计新名但算子树内无 BatchNorm（op_" +
                    std::to_string(i) + "）");
            }
            const size_t n_bn = bns.size();
            // 越界/非法 k 防御（「恰好齐全」= 不缺也不多）
            for (const auto& init : g.initializer) {
                if (init.name.rfind(new_pre, 0) == 0 &&
                    init.name.find("_running_") != std::string::npos) {
                    const std::string rest = init.name.substr(new_pre.size());
                    const size_t endp = rest.find('_');
                    size_t kval = 0;
                    bool digits = (endp != std::string::npos && endp > 0);
                    for (size_t p = 0; digits && p < endp; ++p) {
                        if (rest[p] < '0' || rest[p] > '9') { digits = false; break; }
                        kval = kval * 10 + static_cast<size_t>(rest[p] - '0');
                    }
                    if (!digits) {
                        return mylib::result<void>::failure(
                            mylib::error_code::serialization_error,
                            "CheckpointIO: ONNX BN 统计新名命名非法（" + init.name + "）");
                    }
                    if (kval >= n_bn) {
                        return mylib::result<void>::failure(
                            mylib::error_code::serialization_error,
                            "CheckpointIO: ONNX BN 统计新名越界（" + init.name +
                            "，超出 op_" + std::to_string(i) + " 树内 BN 数 " +
                            std::to_string(n_bn) + "）");
                    }
                }
            }
            for (size_t k = 0; k < n_bn; ++k) {
                const std::string ks = std::to_string(k);
                const std::string mn = new_pre + ks + "_running_mean";
                const std::string vn = new_pre + ks + "_running_var";
                const auto* tm = g.get_initializer(mn);
                const auto* tv = g.get_initializer(vn);
                if (!tm || !tv) {
                    return mylib::result<void>::failure(
                        mylib::error_code::serialization_error,
                        "CheckpointIO: ONNX BN 统计新名不齐全（op_" + std::to_string(i) +
                        " 缺 " + std::string(tm ? vn : mn) + "）");
                }
                auto r = fill_bn_running(bns[k], tm, tv,
                                         "op_" + std::to_string(i) + " 的 bn_" + ks);
                if (!r.ok()) return r;
            }
            // 新名分支结束——旧名即使并存也忽略（新名优先，上方注释）
        } else if (t_mean || t_var) {
            // ── 旧名回兼容分支（历史导出语义原样）──
            std::vector<operators::BatchNormOperator*> bns;
            collect_bn_in_tree(ops[i].get(), bns);
            if (bns.size() > 1) {
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX 算子树内存在多个 BatchNorm（op_" +
                    std::to_string(i) + "），旧名 running 统计回填仅支持单 BN 算子树");
            }
            if (bns.empty()) {
                // 非 BN 算子树却带旧名 running initializer：维持旧版忽略语义
            } else if (!t_mean || !t_var) {
                // 只存在一个：文件损坏语义
                return mylib::result<void>::failure(
                    mylib::error_code::serialization_error,
                    "CheckpointIO: ONNX BN 推理统计不完整（op_" + std::to_string(i) +
                    " 仅有 " + std::string(t_mean ? mean_name : var_name) + "）");
            } else {
                auto r = fill_bn_running(bns[0], t_mean, t_var,
                                         "op_" + std::to_string(i));
                if (!r.ok()) return r;
            }
        } else {
            // 新旧名皆缺：静默跳过（旧 ONNX / 官方模型文件，与 HEAD 逐位同）
        }
    }
    return mylib::result<void>::success();
}

// ==============================================================================
// YAML 扁平文本：json → yaml_text / yaml_text → json（对称）
// ==============================================================================
std::string CheckpointIO::json_to_yaml_text(const nlohmann::json& doc) {
    std::ostringstream out;
    auto flush_key = [&out](const std::string& k, const std::string& v) {
        out << k << ": " << v << "\n";
    };
    flush_key("format", doc.value("format", std::string("mylib_ckpt")));
    flush_key("version", std::to_string(doc.value("version", 1)));
    // 训练元数据（若有）：以扁平键形式落盘；读回侧按未知键忽略，不影响权重回填
    if (doc.contains("metadata")) {
        const auto& m = doc["metadata"];
        std::ostringstream loss_ss;
        loss_ss << std::setprecision(9) << m.value("avg_loss", 0.0f);
        flush_key("metadata_epoch", std::to_string(m.value("epoch", 0)));
        flush_key("metadata_avg_loss", loss_ss.str());
    }
    const auto& jops = doc.at("operators");
    flush_key("op_count", std::to_string(jops.size()));
    for (size_t i = 0; i < jops.size(); ++i) {
        const auto& jop = jops[i];
        flush_key("op_" + std::to_string(i) + "_name",
                  jop.value("name", std::string("op_" + std::to_string(i))));
        flush_key("op_" + std::to_string(i) + "_type", jop.value("type", std::string("")));
        const auto& jparams = jop.at("params");
        flush_key("op_" + std::to_string(i) + "_param_count", std::to_string(jparams.size()));
        for (size_t p = 0; p < jparams.size(); ++p) {
            const auto& jp = jparams[p];
            std::vector<size_t> shape;
            for (const auto& d : jp.at("shape")) shape.push_back(static_cast<size_t>(d));
            flush_key("op_" + std::to_string(i) + "_param_" + std::to_string(p) + "_shape",
                      join_shape(shape));
            flush_key("op_" + std::to_string(i) + "_param_" + std::to_string(p) + "_data",
                      join_floats(jp.at("data").get<std::vector<float>>()));
        }
    }
    return out.str();
}

mylib::result<nlohmann::json> CheckpointIO::yaml_text_to_json(const std::string& text) {
    nlohmann::json doc;
    doc["format"] = "mylib_ckpt";
    doc["version"] = 1;
    nlohmann::json jops = nlohmann::json::array();

    // 逐行解析 "key: value"（扁平 YAML 映射）
    std::istringstream ss(text);
    std::string line;
    int op_count = -1;
    while (std::getline(ss, line)) {
        // 去除行首行尾空白与注释
        size_t b = line.find_first_not_of(" \t\r");
        if (b == std::string::npos) continue;             // 空行
        if (line[b] == '#') continue;                     // 注释
        std::string trimmed = line.substr(b);
        auto colon = trimmed.find(':');
        if (colon == std::string::npos) continue;         // 非 key:value 行，忽略
        std::string key = trimmed.substr(0, colon);
        std::string val = trimmed.substr(colon + 1);
        // 去掉 value 首尾空白与引号
        size_t vb = val.find_first_not_of(" \t\"'");
        size_t ve = val.find_last_not_of(" \t\"'");
        if (vb == std::string::npos) continue;
        val = val.substr(vb, ve - vb + 1);

        if (key == "op_count") {
            try { op_count = std::stoi(val); } catch (...) { op_count = 0; }
        } else {
            size_t i = 0, j = 0;
            bool is_param = false;
            std::string field;
            // 解析扁平键：op_<i>_<field> 或 op_<i>_param_<j>_<field>
            if (parse_flat_key(key, i, is_param, j, field)) {
                if (is_param) {
                    ensure_param_slot(jops, i, j);
                    if (field == "shape") {
                        jops[i]["params"][j]["shape"] = split_shape(val);
                    } else {           // field == "data"
                        jops[i]["params"][j]["data"] = split_floats(val);
                    }
                } else {
                    ensure_op(jops, i);
                    if (field == "name")      jops[i]["name"] = val;
                    else if (field == "type") jops[i]["type"] = val;
                }
            }
        }
    }
    if (op_count >= 0) {
        // 去掉多余占位（若有）：每轮从尾部删除一个
        while (static_cast<int>(jops.size()) > op_count) {
            jops.erase(jops.begin() + static_cast<std::ptrdiff_t>(jops.size() - 1));
        }
    }
    doc["operators"] = std::move(jops);
    return mylib::result<nlohmann::json>::success(std::move(doc));
}

} // namespace AI::neural_network
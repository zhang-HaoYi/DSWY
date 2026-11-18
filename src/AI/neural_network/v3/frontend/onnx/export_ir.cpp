// export_ir.cpp - V3 IR → 标准 ONNX（T5 门 5 v3 版：round-trip 的导出半程；
//                T12 收口：复合算子自定义域 + 标注协议 + 位图声明）
//
// 只读 IR / WeightBundle，不调用 v1 standard_exporter（C1 边界）。
// 支持面见 export_ir.h：conv2d / batch_norm / silu / concat / upsample / max_pool2d +
// 复合算子 c2f / sppf / detect_head（自定义 domain 节点，不展开）；其余 op_key ⇒
// V3C1030 确定性拒绝 + 节点清单。

#include "AI/neural_network/v3/frontend/onnx/export_ir.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/ir/serialize.h"
#include "parser/onnx/onnx_proto.h"
#include "parser/onnx/onnx_writer.h"

namespace AI::neural_network::v3::frontend {

namespace {

namespace pnn = parser::onnx;

// 自定义算子域与标注版本（外部解析脚本按这三个常量逐键核）
constexpr const char* kCustomDomain = "com.mylib.v3";
constexpr int64_t kCustomDomainVersion = 1;
constexpr const char* kAnnotationProtocol = "v3-single-onnx-1";
constexpr const char* kExportSchema = "2";

bool int_param(const Params& p, const char* key, std::int64_t& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    const auto* v = std::get_if<std::int64_t>(&it->second);
    if (!v) return false;
    out = *v;
    return true;
}

bool str_param(const Params& p, const char* key, std::string& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    const auto* v = std::get_if<std::string>(&it->second);
    if (!v) return false;
    out = *v;
    return true;
}

bool int_list_param(const Params& p, const char* key, std::vector<std::int64_t>& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    const auto* v = std::get_if<std::vector<std::int64_t>>(&it->second);
    if (!v) return false;
    out = *v;
    return true;
}

double double_param(const Params& p, const char* key, double def) {
    auto it = p.find(key);
    if (it == p.end()) return def;
    if (const auto* v = std::get_if<double>(&it->second)) return *v;
    if (const auto* v = std::get_if<std::int64_t>(&it->second)) return static_cast<double>(*v);
    return def;
}

pnn::attribute attr_ints(const std::string& name, std::vector<std::int64_t> vals) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::ints);
    a.ints = std::move(vals);
    return a;
}

pnn::attribute attr_int(const std::string& name, std::int64_t v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::int_);
    a.i = v;
    return a;
}

pnn::attribute attr_float(const std::string& name, float v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::float_);
    a.f = v;
    return a;
}

pnn::attribute attr_string(const std::string& name, const std::string& v) {
    pnn::attribute a;
    a.name = name;
    a.type = static_cast<std::int32_t>(pnn::attribute_type::string_);
    a.s = v;
    return a;
}

pnn::value_info make_vi(const std::string& name, const std::vector<std::int64_t>& dims) {
    pnn::value_info vi;
    vi.name = name;
    vi.type = std::make_shared<pnn::type_proto>();
    vi.type->tensor = std::make_shared<pnn::type_tensor>();
    vi.type->tensor->elem_type = static_cast<std::int32_t>(pnn::data_type::float_);
    for (std::int64_t d : dims) {
        pnn::shape_dimension dim;
        if (d >= 0) {
            dim.dim_value = d;
            dim.dim_value_set = true;
        }
        vi.type->tensor->shape.dim.push_back(dim);
    }
    return vi;
}

void add_initializer(pnn::graph& g, const std::string& name,
                     std::vector<std::int64_t> dims, std::vector<float> values) {
    pnn::tensor t;
    t.name = name;
    t.dims = std::move(dims);
    t.data_type = static_cast<std::int32_t>(pnn::data_type::float_);
    t.float_data = std::move(values);
    g.initializer.push_back(std::move(t));
}

const WeightTensor* find_tensor(const NodeWeights& nw, std::size_t idx,
                                std::vector<WeightTensor> NodeWeights::*field) {
    const auto& vec = nw.*field;
    return idx < vec.size() ? &vec[idx] : nullptr;
}

// ── 标注协议：确定性 JSON（nlohmann::json 默认对象按 key 有序）────────────────
using Json = nlohmann::json;

Json param_to_json(const ParamValue& v) {
    if (const auto* b = std::get_if<bool>(&v)) return Json(*b);
    if (const auto* i = std::get_if<std::int64_t>(&v)) return Json(*i);
    if (const auto* d = std::get_if<double>(&v)) return Json(*d);
    if (const auto* s = std::get_if<std::string>(&v)) return Json(*s);
    if (const auto* il = std::get_if<std::vector<std::int64_t>>(&v)) return Json(*il);
    if (const auto* dl = std::get_if<std::vector<double>>(&v)) return Json(*dl);
    return Json();
}

Json params_to_json(const Params& p) {
    Json j = Json::object();
    for (const auto& [k, v] : p) j[k] = param_to_json(v);  // std::map ⇒ 键有序
    return j;
}

// head spec 标注：IR tasks[].head_spec 全参数（原样）+ 由 HeadLayout 派生的通道口径
// （nc / 物种表 / slot 映射 / KPT_SHAPE / det_channels / reg_channels …）。
// 派生成败不影响导出：head spec 非法时只带原样参数（不编造派生值）。
Json head_spec_to_json(const Params& head_spec) {
    Json j = Json::object();
    const auto spec_r = head_spec_from_params(head_spec);
    if (!spec_r.ok()) {
        j["params"] = params_to_json(head_spec);
        j["derived"] = false;
        return j;
    }
    const HeadSpec& spec = spec_r.value();
    j["kind"] = spec.kind;
    j["branch_node"] = spec.branch_node;
    j["num_classes"] = spec.num_classes;
    j["nc"] = spec.num_classes;  // 外部协议固定键：nc
    j["reg_max"] = spec.reg_max;
    j["branch_depth"] = spec.branch_depth;
    j["embed_dim"] = spec.embed_dim;
    j["strides"] = spec.strides;
    j["class_species"] = spec.class_species;  // 类别 → 物种（slot 映射）
    j["outputs"] = spec.outputs;
    Json species = Json::array();
    std::int64_t max_k = 0;
    for (const auto& sp : spec.species) {
        species.push_back(Json{{"name", sp.name},
                               {"keypoints", sp.keypoints},
                               {"crop", sp.crop}});
        max_k = std::max(max_k, sp.keypoints);
    }
    j["species"] = std::move(species);
    // KPT_SHAPE = (本 head 最大草种关键点数, 3)；无关键点通道 ⇒ 空数组。
    if (max_k > 0) j["kpt_shape"] = Json::array({max_k, 3});
    else j["kpt_shape"] = Json::array();

    const auto lay = derive_head_layout(spec);
    if (lay.ok()) {
        const HeadLayout& l = lay.value();
        j["det_channels"] = l.det_channels;
        j["reg_channels"] = l.reg_channels;
        j["cls_channels"] = l.cls_channels;
        j["kpt_channels"] = l.kpt_channels;
        j["species_kpt_channels"] = l.species_kpt_channels;
        j["class_kpt_offset"] = l.class_kpt_offset;
        j["class_kpt_channels"] = l.class_kpt_channels;
        j["loss_mask_shape"] = l.loss_mask_shape;
        j["embedding_shape"] = l.embedding_shape;
        j["derived"] = true;
    } else {
        j["derived"] = false;
    }
    j["params"] = params_to_json(head_spec);  // 原样参数，字段一个不丢
    return j;
}

Json tasks_to_json(const Ir& ir) {
    Json arr = Json::array();
    for (const auto& t : ir.tasks) {
        Json o = Json::object();
        o["name"] = t.name;
        o["kind"] = t.kind;
        o["outputs"] = t.outputs;
        o["head_spec"] = head_spec_to_json(t.head_spec);
        o["post_processor"] = t.post_processor;
        o["loss"] = t.loss;
        o["metrics"] = t.metrics;
        arr.push_back(std::move(o));
    }
    return arr;
}

// 处理器链声明：IR Task.post_processor 是**逗号/分号/空白分隔的 key 串**
// （与 run::processors::split_processor_spec 同一切分口径；此处本地实现，
// 导出库不依赖 v3_processors 库）。stage 由注册表在解析期补全，IR 只声明 key。
Json postprocess_chain_to_json(const Ir& ir) {
    Json arr = Json::array();
    for (const auto& t : ir.tasks) {
        Json o = Json::object();
        o["task"] = t.name;
        Json processors = Json::array();
        std::string cur;
        auto flush = [&processors, &cur]() {
            if (!cur.empty()) {
                processors.push_back(Json{{"key", cur}});
                cur.clear();
            }
        };
        for (char c : t.post_processor) {
            const bool sep = c == ',' || c == ';' ||
                             std::isspace(static_cast<unsigned char>(c)) != 0;
            if (sep) {
                flush();
            } else {
                cur.push_back(c);
            }
        }
        flush();
        o["processors"] = std::move(processors);
        arr.push_back(std::move(o));
    }
    return arr;
}

// 位图声明：space（per-value）+ spaces（去重汇总）+ version + hash。
// 值由调用方从编译结果传入（options 为空 ⇒ 由 IR Value.bitmap_space 派生 "none"）。
Json bitmap_to_json(const Ir& ir, const OnnxExportOptions& opts) {
    Json space = Json::object();
    std::set<std::string> distinct;
    for (const auto& v : ir.values) {
        std::string s;
        auto it = opts.bitmap_space.find(v.name);
        if (it != opts.bitmap_space.end()) {
            s = it->second;
        } else {
            s = bitmap_space_name(v.bitmap_space);
        }
        space[v.name] = s;
        if (s != "none") distinct.insert(s);
    }
    Json spaces = Json::array();
    for (const auto& s : distinct) spaces.push_back(s);
    Json j = Json::object();
    j["space"] = std::move(space);
    j["spaces"] = std::move(spaces);
    j["version"] = opts.bitmap_version;
    // 本库 bitmap.version 本身即 fnv1a64_hex ⇒ 未单独传入 hash 时与 version 同值。
    j["hash"] = opts.bitmap_hash.empty() ? opts.bitmap_version : opts.bitmap_hash;
    return j;
}

std::string custom_op_type(const std::string& op_key) {
    if (op_key == "c2f") return "C2f";
    if (op_key == "sppf") return "Sppf";
    if (op_key == "detect_head") return "DetectHead";
    return {};
}

bool is_custom_op(const std::string& op_key) {
    return !custom_op_type(op_key).empty();
}

}  // namespace

mylib::result<void> export_ir_to_onnx(const Ir& ir, const WeightBundle& weights,
                                      const std::filesystem::path& path,
                                      const OnnxExportOptions& opts,
                                      OnnxExportReport* report) {
    if (ir.nodes.empty()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3C1030 导出失败：IR 无节点");
    }
    if (ir.bridges.size() > 0) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1030 导出失败：IR 含 bridge（本轮导出支持面不含 bridge）");
    }

    // 图输入（本原语导出只支持单输入）
    std::vector<std::string> inputs;
    for (const auto& v : ir.values) {
        if (v.kind == ValueKind::input) inputs.push_back(v.name);
    }
    if (inputs.size() != 1) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1030 导出失败：图输入数 " + std::to_string(inputs.size()) +
                "（本轮导出只支持单输入）");
    }

    // 不支持节点清单（其余算子确定性拒绝，不静默跳过）
    std::vector<std::string> unsupported;
    for (const auto& n : ir.nodes) {
        const std::string& k = n.op_key;
        if (k != "conv2d" && k != "batch_norm" && k != "silu" && k != "concat" &&
            k != "upsample" && k != "max_pool2d" && k != "c2f" && k != "sppf" &&
            k != "detect_head") {
            unsupported.push_back(n.name + "(" + k + ")");
        }
    }
    if (!unsupported.empty()) {
        std::string list;
        for (const auto& u : unsupported) list += (list.empty() ? "" : ", ") + u;
        return mylib::result<void>::failure(
            mylib::error_code::unsupported,
            "V3C1030 导出失败：本轮标准导出支持面不含 [" + list +
                "]（支持的复合算子 c2f/sppf/detect_head 以自定义域节点导出；其余不猜）");
    }

    // 导出前先 canonicalize（T5 修复轮 P2）：metadata 里的 `mylib_ir_hash` 必须是
    // **导入后再 canonicalize** 得到的哈希，消费方才能直接用它校验再导入结果；
    // 同时写 `mylib_source_ir_hash` 记录调用方传入 IR 的哈希（来源可追）。
    // IR 不能 canonicalize（游离 value / 从输出不可达的节点 / 成环）⇒ 确定性拒绝。
    Ir canonical = ir;
    auto canon = canonicalize_ir(canonical);
    if (!canon.ok()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1030 导出失败：IR 无法 canonicalize（" + canon.message() +
                "）；导出要求全部节点从图输出可达");
    }
    const std::string canonical_hash = ir_hash(canonical);
    const std::string source_hash = ir_hash(ir);

    auto model = std::make_shared<pnn::model>();
    model->ir_version = 7;
    model->ir_version_set = true;
    model->producer_name = opts.producer_name;
    model->producer_version = opts.producer_version;
    model->opset_import.push_back(
        {"", 13, true});
    model->graph = std::make_shared<pnn::graph>();
    pnn::graph& g = *model->graph;
    g.name = ir.name.empty() ? std::string("v3_network") : ir.name;

    // metadata：canonical IR hash + 源 IR hash + 规则集版本 + 导出口径 + 标注协议
    // （一律 string；顺序固定）
    model->metadata_props.emplace_back("mylib_graph_form", "v3-standard");
    model->metadata_props.emplace_back("mylib_ir_hash", canonical_hash);
    model->metadata_props.emplace_back("mylib_source_ir_hash", source_hash);
    model->metadata_props.emplace_back("mylib_export_schema", kExportSchema);
    model->metadata_props.emplace_back("mylib_annotation_protocol",
                                       kAnnotationProtocol);
    if (!opts.rule_set_version.empty()) {
        model->metadata_props.emplace_back("mylib_rule_set_version",
                                           opts.rule_set_version);
    }
    // 标注负载：tasks[]（全字段 + head spec 全参数）/ 后处理链 / 位图声明。
    // 名字口径 = **导出件图里的名字**（调用方传入 IR 的节点/value 名；本库前端产出的
    // IR 已是 canonical 名，故与 mylib_ir_hash 指向的 canonical IR 同名）。
    model->metadata_props.emplace_back("mylib_tasks_json", tasks_to_json(ir).dump());
    model->metadata_props.emplace_back("mylib_postprocess_chain_json",
                                       postprocess_chain_to_json(ir).dump());
    model->metadata_props.emplace_back("mylib_bitmap_json",
                                       bitmap_to_json(ir, opts).dump());

    g.input.push_back(make_vi(inputs.front(), opts.input_dims));
    std::map<std::string, std::vector<std::int64_t>> shapes;
    shapes[inputs.front()] = opts.input_dims;

    std::size_t init_count = 0;
    std::size_t elems = 0;
    std::size_t custom_count = 0;
    auto next_tensor_name = [](const std::string& node, const char* role) {
        return node + "." + role;
    };

    auto shape_of = [&shapes](const std::string& v) -> const std::vector<std::int64_t>* {
        auto it = shapes.find(v);
        return it == shapes.end() ? nullptr : &it->second;
    };

    // IR Value.shape 是权威来源（canonicalize 后的 IR 若已带形状则优先）；
    // 缺失时按算子结构从图输入维推导（IR 节点序不保证拓扑序 ⇒ 迭代到不动点）。
    for (const auto& v : ir.values) {
        if (!v.shape.empty()) shapes[v.name] = v.shape;
    }

    auto fail_shape = [](const std::string& name, const std::string& why) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3C1031 导出形状推导失败：节点 " + name + " " + why);
    };

    std::set<std::string> shaped_nodes;
    for (std::size_t pass = 0; pass < ir.nodes.size() * 2 + 2; ++pass) {
        bool progressed = false;
        for (const auto& n : ir.nodes) {
            if (shaped_nodes.count(n.name)) continue;
            const std::string out_v = n.outputs.empty() ? std::string() : n.outputs.begin()->second;
            if (out_v.empty()) continue;
            if (shape_of(out_v)) {  // IR 已给形状：直接采用
                shaped_nodes.insert(n.name);
                progressed = true;
                continue;
            }
            if (n.inputs.empty()) continue;
            const std::vector<std::int64_t>* in = shape_of(n.inputs.begin()->second);
            if (!in) continue;
            std::int64_t k = 0, s = 1, p = 0;
            if (n.op_key == "conv2d" || n.op_key == "max_pool2d") {
                if (!int_param(n.params, "kernel_size", k)) continue;
                (void)int_param(n.params, "stride", s);
                (void)int_param(n.params, "padding", p);
                std::int64_t oc = 0;
                if (n.op_key == "conv2d" && !int_param(n.params, "out_channels", oc)) continue;
                if (in->size() != 4) {
                    return fail_shape(n.name, "的输入不是 NCHW 四维");
                }
                const std::int64_t H = (*in)[2], W = (*in)[3];
                const std::int64_t oh = (H + 2 * p - k) / s + 1;
                const std::int64_t ow = (W + 2 * p - k) / s + 1;
                if (oh <= 0 || ow <= 0) {
                    return fail_shape(n.name, "的输出维非正");
                }
                const std::int64_t C = (n.op_key == "conv2d") ? oc : (*in)[1];
                shapes[out_v] = {(*in)[0], C, oh, ow};
            } else if (n.op_key == "batch_norm" || n.op_key == "silu") {
                shapes[out_v] = *in;
            } else if (n.op_key == "concat") {
                std::int64_t axis = 1;
                (void)int_param(n.params, "dim", axis);
                std::vector<std::int64_t> out = *in;
                std::int64_t total = 0;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh || sh->size() != out.size() || axis < 0 ||
                        axis >= static_cast<std::int64_t>(out.size())) {
                        total = -1;
                        break;
                    }
                    total += (*sh)[static_cast<std::size_t>(axis)];
                }
                if (total < 0) continue;
                out[static_cast<std::size_t>(axis)] = total;
                shapes[out_v] = out;
            } else if (n.op_key == "upsample") {
                std::int64_t f = 2;
                (void)int_param(n.params, "scale_factor", f);
                std::vector<std::int64_t> out = *in;
                if (out.size() == 4 && out[2] > 0 && out[3] > 0) {
                    out[2] *= f;
                    out[3] *= f;
                }
                shapes[out_v] = out;
            } else if (n.op_key == "c2f" || n.op_key == "sppf") {
                if (in->size() != 4) {
                    return fail_shape(n.name, "的输入不是 NCHW 四维");
                }
                std::int64_t oc = 0;
                if (!int_param(n.params, "out_channels", oc)) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：复合节点 " + n.name + " 缺 out_channels");
                }
                if (n.op_key == "sppf") {
                    if (!int_param(n.params, "kernel_size", k)) k = 5;
                    s = 1;
                    p = k / 2;
                    const std::int64_t oh = ((*in)[2] + 2 * p - k) / s + 1;
                    const std::int64_t ow = ((*in)[3] + 2 * p - k) / s + 1;
                    if (oh <= 0 || ow <= 0) {
                        return fail_shape(n.name, "的输出维非正");
                    }
                    shapes[out_v] = {(*in)[0], oc, oh, ow};
                } else {  // c2f：stride=1、same padding ⇒ 空间不变
                    shapes[out_v] = {(*in)[0], oc, (*in)[2], (*in)[3]};
                }
            } else if (n.op_key == "detect_head") {
                std::int64_t nc = 0, det_ch = 0;
                if (!int_param(n.params, "num_classes", nc)) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3C1032 导出失败：detect_head 节点 " + n.name +
                            " 缺 num_classes");
                }
                det_ch = (int_param(n.params, "det_channels", det_ch) ? det_ch : 4 + nc);
                // 单输出拼接口径 = Concat(box 4, cls nc) ⇒ 输出 [N, 4+nc, A]，
                // A = 各尺度特征图空间元素数之和（yolov8 三尺度 80²+40²+20²=8400@640）。
                std::int64_t anchors = 0;
                std::vector<std::int64_t> first;
                bool complete = true;
                for (const auto& [port, v] : n.inputs) {
                    (void)port;
                    const auto* sh = shape_of(v);
                    if (!sh) { complete = false; break; }
                    if (first.empty()) first = *sh;
                    if (sh->size() != 4) {
                        return fail_shape(n.name, " 的输入不是 NCHW 四维");
                    }
                    if ((*sh)[2] < 0 || (*sh)[3] < 0) { complete = false; break; }
                    anchors += (*sh)[2] * (*sh)[3];
                }
                if (!complete || first.size() != 4) continue;
                shapes[out_v] = {first[0], det_ch, anchors};
            } else {
                continue;
            }
            shaped_nodes.insert(n.name);
            progressed = true;
        }
        if (!progressed) break;
    }

    for (const auto& n : ir.nodes) {
        const NodeWeights* nw = weights.find(n.name);
        if (!nw) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1032 导出失败：节点 " + n.name + " 缺权重包");
        }
        const std::string out_v =
            n.outputs.empty() ? std::string() : n.outputs.begin()->second;
        const auto* out_shape = shape_of(out_v);
        if (!out_shape) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1031 导出形状推导失败：节点 " + n.name + " 的输出 " + out_v +
                    " 无形状（输入维不足或算子不参与推导）");
        }
        const std::string in_v = n.inputs.empty() ? std::string() : n.inputs.begin()->second;

        // ── 复合算子：自定义 domain 节点 + 全权重 initializer ────────────────
        if (is_custom_op(n.op_key)) {
            auto node = std::make_shared<pnn::node>();
            node->name = n.name;
            node->domain = kCustomDomain;
            node->op_type = custom_op_type(n.op_key);
            node->attribute = {
                attr_string("mylib_op_key", n.op_key),
                attr_string("params_json", params_to_json(n.params).dump()),
            };
            if (n.op_key == "detect_head") {
                // 复用 mylib_tasks_json 里同一份 head spec 序列化（branch_node 匹配）。
                Json spec = Json::object();
                for (const auto& t : ir.tasks) {
                    const auto sr = head_spec_from_params(t.head_spec);
                    if (sr.ok() && sr.value().branch_node == n.name) {
                        spec = head_spec_to_json(t.head_spec);
                        break;
                    }
                }
                node->attribute.push_back(attr_string("head_spec_json", spec.dump()));
            }
            // 数据输入（端口名有序；第 0 个仍是数据输入），随后挂全部权重 initializer
            node->input.clear();
            for (const auto& [port, v] : n.inputs) {
                (void)port;
                node->input.push_back(v);
            }
            auto emit_role = [&](const std::vector<WeightTensor>& vec, const char* role,
                                 const std::string& what) -> mylib::result<void> {
                for (std::size_t j = 0; j < vec.size(); ++j) {
                    const WeightTensor& t = vec[j];
                    std::vector<std::int64_t> dims;
                    std::size_t expect = 1;
                    for (std::size_t d : t.shape) {
                        dims.push_back(static_cast<std::int64_t>(d));
                        expect *= d;
                    }
                    if (t.shape.empty() && !t.values.empty()) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "V3C1032 导出失败：复合节点 " + n.name + " 的 " + what +
                                "[" + std::to_string(j) + "] 缺形状（无法写 initializer dims）");
                    }
                    if (expect != t.values.size()) {
                        return mylib::result<void>::failure(
                            mylib::error_code::invalid_argument,
                            "V3C1032 导出失败：复合节点 " + n.name + " 的 " + what +
                                "[" + std::to_string(j) + "] 形状元素数 " +
                                std::to_string(expect) + " != 数据元素数 " +
                                std::to_string(t.values.size()));
                    }
                    const std::string iw =
                        n.name + "." + role + "." + std::to_string(j);
                    add_initializer(g, iw, std::move(dims), t.values);
                    node->input.push_back(iw);
                    ++init_count;
                    elems += t.values.size();
                }
                return mylib::result<void>::success();
            };
            auto r1 = emit_role(nw->params, "param", "params");
            if (!r1.ok()) return r1;
            auto r2 = emit_role(nw->running_mean, "mean", "running_mean");
            if (!r2.ok()) return r2;
            auto r3 = emit_role(nw->running_var, "var", "running_var");
            if (!r3.ok()) return r3;

            node->output = {out_v};
            g.node.push_back(node);
            ++custom_count;
            continue;
        }

        auto node = std::make_shared<pnn::node>();
        node->name = n.name;
        node->op_type = "Conv";
        if (n.op_key == "conv2d") {
            std::int64_t oc = 0, ic = 0, k = 0, s = 1, p = 0;
            if (!int_param(n.params, "out_channels", oc) ||
                !int_param(n.params, "in_channels", ic) ||
                !int_param(n.params, "kernel_size", k)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：conv2d 节点 " + n.name + " 缺结构参数");
            }
            (void)int_param(n.params, "stride", s);
            (void)int_param(n.params, "padding", p);
            if (nw->params.size() != 2) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：conv2d 节点 " + n.name + " 权重槽数 " +
                        std::to_string(nw->params.size()) + " != 2");
            }
            const WeightTensor& w = nw->params[0];
            const WeightTensor& b = nw->params[1];
            if (w.values.size() != static_cast<std::size_t>(oc * ic * k * k) ||
                b.values.size() != static_cast<std::size_t>(oc)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：conv2d 节点 " + n.name + " 权重元素数与结构不符");
            }
            const std::string wn = next_tensor_name(n.name, "w");
            const std::string bn = next_tensor_name(n.name, "b");
            add_initializer(g, wn, {oc, ic, k, k}, w.values);
            add_initializer(g, bn, {oc}, b.values);
            init_count += 2;
            elems += w.values.size() + b.values.size();
            node->op_type = "Conv";
            node->input = {in_v, wn, bn};
            node->attribute = {attr_ints("kernel_shape", {k, k}),
                               attr_ints("strides", {s, s}),
                               attr_ints("pads", {p, p, p, p}),
                               attr_ints("dilations", {1, 1}),
                               attr_int("group", 1)};
        } else if (n.op_key == "batch_norm") {
            std::int64_t nf = 0;
            if (!int_param(n.params, "num_features", nf)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：batch_norm 节点 " + n.name + " 缺 num_features");
            }
            if (nw->params.size() != 2 || nw->running_mean.size() != 1 ||
                nw->running_var.size() != 1) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：batch_norm 节点 " + n.name +
                        " 权重槽数不符（需 2 参数 + 1 mean + 1 var）");
            }
            const WeightTensor& gamma = nw->params[0];
            const WeightTensor& beta = nw->params[1];
            const WeightTensor& mean = nw->running_mean[0];
            const WeightTensor& var = nw->running_var[0];
            if (gamma.values.size() != static_cast<std::size_t>(nf) ||
                beta.values.size() != static_cast<std::size_t>(nf) ||
                mean.values.size() != static_cast<std::size_t>(nf) ||
                var.values.size() != static_cast<std::size_t>(nf)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：batch_norm 节点 " + n.name + " 统计长度与 num_features 不符");
            }
            const std::string gn = next_tensor_name(n.name, "gamma");
            const std::string bnat = next_tensor_name(n.name, "beta");
            const std::string mn = next_tensor_name(n.name, "mean");
            const std::string vn = next_tensor_name(n.name, "var");
            add_initializer(g, gn, {nf}, gamma.values);
            add_initializer(g, bnat, {nf}, beta.values);
            add_initializer(g, mn, {nf}, mean.values);
            add_initializer(g, vn, {nf}, var.values);
            init_count += 4;
            elems += gamma.values.size() + beta.values.size() + mean.values.size() +
                     var.values.size();
            node->op_type = "BatchNormalization";
            node->input = {in_v, gn, bnat, mn, vn};
            node->attribute = {attr_float(
                "epsilon", static_cast<float>(double_param(n.params, "eps", 1e-5)))};
        } else if (n.op_key == "silu") {
            if (!nw->params.empty()) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3C1032 导出失败：silu 节点 " + n.name + " 不应有参数槽");
            }
            const std::string sig = next_tensor_name(n.name, "sig");
            auto sn = std::make_shared<pnn::node>();
            sn->name = n.name + ".sigmoid";
            sn->op_type = "Sigmoid";
            sn->input = {in_v};
            sn->output = {sig};
            g.node.push_back(sn);
            node->op_type = "Mul";
            node->input = {in_v, sig};
        } else if (n.op_key == "concat") {
            std::int64_t axis = 1;
            (void)int_param(n.params, "dim", axis);
            node->op_type = "Concat";
            node->input.clear();
            for (const auto& [port, v] : n.inputs) {
                (void)port;
                node->input.push_back(v);
            }
            node->attribute = {attr_int("axis", axis)};
        } else if (n.op_key == "upsample") {
            std::int64_t f = 2;
            (void)int_param(n.params, "scale_factor", f);
            std::string mode = "nearest";
            (void)str_param(n.params, "mode", mode);
            const std::string sc = next_tensor_name(n.name, "scales");
            add_initializer(g, sc, {4}, {1.0f, 1.0f, static_cast<float>(f),
                                         static_cast<float>(f)});
            ++init_count;
            elems += 4;
            node->op_type = "Resize";
            node->input = {in_v, "", sc};
            node->attribute = {attr_string("mode", mode),
                               attr_string("coordinate_transformation_mode", "asymmetric"),
                               attr_string("nearest_mode", "floor")};
        } else if (n.op_key == "max_pool2d") {
            std::int64_t k = 0, s = 1, p = 0;
            (void)int_param(n.params, "kernel_size", k);
            (void)int_param(n.params, "stride", s);
            (void)int_param(n.params, "padding", p);
            node->op_type = "MaxPool";
            node->input = {in_v};
            node->attribute = {attr_ints("kernel_shape", {k, k}),
                               attr_ints("strides", {s, s}),
                               attr_ints("pads", {p, p, p, p}),
                               attr_int("ceil_mode", 0)};
        } else {
            return mylib::result<void>::failure(
                mylib::error_code::unsupported,
                "V3C1030 导出失败：节点 " + n.name + " 的算子 " + n.op_key + " 不支持");
        }
        node->output = {out_v};
        g.node.push_back(node);
    }

    // 自定义域 opset import：只在确有复合节点时声明（缺省域 13 之外的单条声明）。
    if (custom_count > 0) {
        model->opset_import.push_back({kCustomDomain, kCustomDomainVersion, true});
    }

    // 图输出（IR 声明序；单输出拼接与多输出同路径）
    for (const auto& o : ir.outputs) {
        const auto* sh = shape_of(o);
        if (!sh) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3C1031 导出失败：图输出 " + o + " 无形状");
        }
        g.output.push_back(make_vi(o, *sh));
    }
    if (g.output.empty()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3C1030 导出失败：IR 无输出");
    }

    const std::u8string u8 = path.u8string();
    const std::string utf8_path(reinterpret_cast<const char*>(u8.data()), u8.size());
    auto wr = pnn::to_file(*model, utf8_path);
    if (!wr.ok()) {
        return mylib::result<void>::failure(
            mylib::error_code::io_error,
            "V3C1033 导出写盘失败: " + utf8_path + "（" + wr.error_string() + "）");
    }

    if (report) {
        report->nodes = g.node.size();
        report->initializers = init_count;
        report->elements = elems;
        report->outputs = g.output.size();
        report->custom_nodes = custom_count;
        report->ir_hash = canonical_hash;
    }
    return mylib::result<void>::success();
}

}  // namespace AI::neural_network::v3::frontend


// checkpoint_io.cpp - 检查点多格式导入导出实现
//
// 设计要点：
// - JSON：nlohmann::json 序列化 <算子type, 参数数组>，浮点经 json 高精度读写，可精确回环
// - YAML：parser/yaml 仅提供解析无写入，故自研"扁平 key: value" YAML 文本（下标定位）
//   写出与读回对称，保证 save→load 数值一致
// - ONNX：本轮采用轻量自包含协议 = 首行魔数 "MYONNX" + 版本 + 后续 nlohmann::json 文本，
//   与 load 对称；未采用标准 ONNX 图结构（见头文件注释）
// - 全程 mylib::result，不抛异常

#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/core/aligned_allocator.h"

#include <fstream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cctype>

namespace AI::neural_network {

namespace {

// 读取整个文件为字符串
mylib::result<std::string> read_file_text(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return mylib::result<std::string>::failure(
            mylib::error_code::io_error, "CheckpointIO: 无法打开文件读取: " + path);
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return mylib::result<std::string>::success(ss.str());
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
    const CheckpointMetadata* metadata) {
    nlohmann::json doc;
    build_json(ops, doc, metadata);
    // 轻量自包含协议：首行魔数+版本，次起为 json 文本（metadata 随 json 自然携带）
    std::string text = std::string(kMagic) + " " + std::to_string(kVersion) + "\n" + doc.dump();
    return write_file_text(path, text);
}

mylib::result<void> CheckpointIO::save(
    const std::vector<std::shared_ptr<OperatorBase>>& ops,
    const std::string& path) {
    if (ends_with(path, ".json"))       return save_json(ops, path);
    if (ends_with(path, ".yaml") || ends_with(path, ".yml")) return save_yaml(ops, path);
    if (ends_with(path, ".onnx"))       return save_onnx(ops, path);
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

// ==============================================================================
// 回读
// ==============================================================================
bool CheckpointIO::is_mylonnx(const std::string& path) {
    auto content = read_file_text(path);
    if (!content.ok()) return false;
    return content.value().rfind(std::string(kMagic), 0) == 0;
}

mylib::result<void> CheckpointIO::load_into(
    const std::string& path,
    const std::vector<std::shared_ptr<OperatorBase>>& ops) {
    auto content_res = read_file_text(path);
    if (!content_res.ok()) {
        return mylib::result<void>::failure(content_res.error(), content_res.message());
    }
    const std::string& content = content_res.value();

    nlohmann::json doc;
    // 按魔数 / 首字符 / 扩展名路由
    if (content.rfind(std::string(kMagic), 0) == 0) {
        // MYONNX 简化协议：跳过首行魔数+版本，其余为 json
        auto nl = content.find('\n');
        std::string body = (nl == std::string::npos)
                               ? content.substr(std::string(kMagic).size())   // 无换行退化为整段
                               : content.substr(nl + 1);
        try {
            doc = nlohmann::json::parse(body);
        } catch (const std::exception& e) {
            return mylib::result<void>::failure(
                mylib::error_code::parse_error,
                std::string("CheckpointIO: MYONNX 解析失败: ") + e.what());
        }
    } else {
        // 找第一个非空白字符，区分 JSON 与 YAML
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
    }
    return apply_json(doc, ops);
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
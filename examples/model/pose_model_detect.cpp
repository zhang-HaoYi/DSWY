// examples/model/pose_model_detect.cpp
// v1 入口 pose 拒绝判定实现（对接口见 pose_model_detect.h）。

#include "pose_model_detect.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "parser/onnx/onnx_parser.h"
#include "train/train_presets.h"

namespace app {

namespace {

using Json = nlohmann::json;

bool read_text_file(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

// parser::onnx::parse_from_file 按 UTF-8 解释窄路径；Windows 下 path::string()
// 是 ANSI 代码页，含中文目录会打不开，这里显式转 UTF-8。
std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool json_has_pose_head_operator(const Json& root) {
    if (!root.is_object()) return false;
    const auto it = root.find("operators");
    if (it == root.end() || !it->is_array()) return false;
    for (const auto& op : *it) {
        if (!op.is_object()) continue;
        const auto type = op.find("type");
        if (type != op.end() && type->is_string() && type->get<std::string>() == "pose_head") {
            return true;
        }
    }
    return false;
}

// v3 训练导出的 ONNX：mylib_tasks_json 里任一任务声明 kpt（kind 含 kpt 或 head_spec
// 的 kind/kpt_channels 表明关键点任务）⇒ 模型结构含关键点输出。
bool tasks_json_has_kpt(const std::string& text) {
    try {
        const Json root = Json::parse(text);
        if (!root.is_array()) return false;
        for (const auto& task : root) {
            if (!task.is_object()) continue;
            const auto kind = task.find("kind");
            if (kind != task.end() && kind->is_string() &&
                kind->get<std::string>().find("kpt") != std::string::npos) {
                return true;
            }
            const auto hs = task.find("head_spec");
            if (hs == task.end() || !hs->is_object()) continue;
            const auto hkind = hs->find("kind");
            if (hkind != hs->end() && hkind->is_string() &&
                hkind->get<std::string>().find("kpt") != std::string::npos) {
                return true;
            }
            const auto channels = hs->find("kpt_channels");
            if (channels != hs->end() && channels->is_number_integer() &&
                channels->get<std::int64_t>() > 0) {
                return true;
            }
        }
    } catch (const std::exception&) {
        return false;
    }
    return false;
}

// Ultralytics 官方 pose 导出：metadata kpt_shape 为 [K,3]（K>=1）
bool kpt_shape_metadata_is_pose(const std::string& text) {
    try {
        const Json ks = Json::parse(text);
        if (!ks.is_array() || ks.size() != 2) return false;
        if (!ks[0].is_number_integer() || !ks[1].is_number_integer()) return false;
        return ks[0].get<std::int64_t>() >= 1 && ks[1].get<std::int64_t>() == 3;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace

bool network_config_has_pose_head(const AI::neural_network::NetworkConfig& cfg) {
    for (const auto& op : cfg.operators) {
        if (op.type == "pose_head") return true;
    }
    return false;
}

bool config_json_has_pose_head(const std::string& json_text) {
    try {
        return json_has_pose_head_operator(Json::parse(json_text));
    } catch (const std::exception&) {
        return false;
    }
}

PoseFact training_selection_pose(const std::string& network_config_path,
                                 const std::string& selected_preset_name,
                                 const std::string& model_name) {
    if (!network_config_path.empty()) {
        std::string text;
        if (read_text_file(network_config_path, text) && config_json_has_pose_head(text)) {
            return {true, "训练网络配置文件含 pose_head 算子"};
        }
        return {false, ""};
    }

    const bool explicit_preset = !selected_preset_name.empty();
    const std::string want = explicit_preset ? selected_preset_name : model_name;
    for (const auto& preset : MODEL_PRESETS) {
        if (preset.name != want) continue;
        if (config_json_has_pose_head(preset.json_config)) {
            return {true, "预设 " + preset.name + " 含 pose_head 算子"};
        }
        return {false, ""};
    }
    if (!MODEL_PRESETS.empty() && config_json_has_pose_head(MODEL_PRESETS[0].json_config)) {
        return {true, "默认预设 " + MODEL_PRESETS[0].name + " 含 pose_head 算子"};
    }
    return {false, ""};
}

PoseFact detect_model_pose(const AI::neural_network::ModelManager& mgr,
                           const std::string& model_name) {
    if (model_name.empty()) return {};

    // ① <名>_config.json 的 operators 含 pose_head（v1 导出件的结构事实）
    const std::filesystem::path cfg_path =
        mgr.get_model_dir(model_name) / (model_name + "_config.json");
    std::error_code ec;
    if (std::filesystem::exists(cfg_path, ec)) {
        std::string text;
        if (read_text_file(cfg_path, text) && config_json_has_pose_head(text)) {
            return {true, "模型配置文件 " + cfg_path.filename().string() + " 含 pose_head 算子"};
        }
    }

    // ② ONNX 侧的模型结构 / 导出元数据事实
    const auto onnx_r = mgr.resolve_model_file(model_name, "onnx");
    if (!onnx_r.ok()) return {};
    const auto parsed = parser::onnx::parse_from_file(path_to_utf8(onnx_r.value()));
    if (!parsed.ok()) return {};
    const parser::onnx::model& m = parsed.value();

    if (const std::string* cfg = m.get_metadata("mylib_config");
        cfg != nullptr && config_json_has_pose_head(*cfg)) {
        return {true, "ONNX 内嵌 mylib_config 含 pose_head 算子"};
    }
    if (const std::string* tasks = m.get_metadata("mylib_tasks_json");
        tasks != nullptr && tasks_json_has_kpt(*tasks)) {
        return {true, "ONNX metadata mylib_tasks_json 声明 kpt 任务（v3 训练导出）"};
    }
    if (const std::string* ks = m.get_metadata("kpt_shape");
        ks != nullptr && kpt_shape_metadata_is_pose(*ks)) {
        return {true, "ONNX metadata kpt_shape=[K,3]（Ultralytics pose 导出）"};
    }
    if (const std::string* task = m.get_metadata("task");
        task != nullptr && *task == "pose") {
        return {true, "ONNX metadata task=pose（Ultralytics pose 导出）"};
    }
    if (const std::string* head = m.get_metadata("head");
        head != nullptr && *head == "Pose") {
        return {true, "ONNX metadata head=Pose（Ultralytics pose 导出）"};
    }
    return {};
}

}  // namespace app

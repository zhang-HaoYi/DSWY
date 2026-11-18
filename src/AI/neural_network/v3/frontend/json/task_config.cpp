// task_config.cpp - JSON 任务/草种表配置解析（T5）
//
// 只做 JSON → Task/HeadSpec 的搬运与类型校验；布局派生在 ir/multitask.cpp。
// 失败一律 V3C1023（确定性；带字段路径与期望类型）。

#include "AI/neural_network/v3/frontend/json/task_config.h"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace AI::neural_network::v3::frontend {

namespace {

using nlohmann::json;

mylib::result<json> parse_json(const std::string& text) {
    try {
        return mylib::result<json>::success(json::parse(text));
    } catch (const std::exception& e) {
        return mylib::result<json>::failure(
            mylib::error_code::parse_error,
            std::string("V3C1023 任务配置 JSON 解析失败: ") + e.what());
    }
}

mylib::result<std::int64_t> require_int(const json& j, const char* key, const std::string& path) {
    if (!j.contains(key)) {
        return mylib::result<std::int64_t>::failure(
            mylib::error_code::invalid_argument,
            "V3C1023 " + path + " 缺字段 \"" + key + "\"");
    }
    if (!j[key].is_number_integer()) {
        return mylib::result<std::int64_t>::failure(
            mylib::error_code::invalid_argument,
            "V3C1023 " + path + "." + key + " 不是整数");
    }
    return mylib::result<std::int64_t>::success(j[key].get<std::int64_t>());
}

mylib::result<std::string> require_string(const json& j, const char* key,
                                          const std::string& path) {
    if (!j.contains(key) || !j[key].is_string()) {
        return mylib::result<std::string>::failure(
            mylib::error_code::invalid_argument,
            "V3C1023 " + path + " 缺字符串字段 \"" + key + "\"");
    }
    return mylib::result<std::string>::success(j[key].get<std::string>());
}

std::vector<std::int64_t> int_list(const json& j, const char* key) {
    std::vector<std::int64_t> out;
    if (!j.contains(key) || !j[key].is_array()) return out;
    for (const auto& v : j[key]) {
        if (!v.is_number_integer()) return {};
        out.push_back(v.get<std::int64_t>());
    }
    return out;
}

std::vector<std::string> string_list(const json& j, const char* key) {
    std::vector<std::string> out;
    if (!j.contains(key) || !j[key].is_array()) return out;
    for (const auto& v : j[key]) {
        if (!v.is_string()) return {};
        out.push_back(v.get<std::string>());
    }
    return out;
}

}  // namespace

mylib::result<std::vector<Task>> parse_task_config_json(const std::string& text) {
    auto jr = parse_json(text);
    if (!jr.ok()) {
        return mylib::result<std::vector<Task>>::failure(jr.error(), jr.message());
    }
    const json& root = jr.value();
    if (!root.is_object() || !root.contains("tasks") || !root["tasks"].is_array()) {
        return mylib::result<std::vector<Task>>::failure(
            mylib::error_code::invalid_argument,
            "V3C1023 任务配置必须是含 tasks[] 的对象");
    }

    // 草种表
    std::vector<SpeciesKpt> species;
    if (root.contains("species")) {
        if (!root["species"].is_array()) {
            return mylib::result<std::vector<Task>>::failure(
                mylib::error_code::invalid_argument, "V3C1023 species 必须是数组");
        }
        for (const auto& sp : root["species"]) {
            if (!sp.is_object()) {
                return mylib::result<std::vector<Task>>::failure(
                    mylib::error_code::invalid_argument, "V3C1023 species[] 元素必须是对象");
            }
            SpeciesKpt s;
            auto n = require_string(sp, "name", "species[]");
            if (!n.ok()) return mylib::result<std::vector<Task>>::failure(n.error(), n.message());
            s.name = n.value();
            auto k = require_int(sp, "keypoints", "species[" + s.name + "]");
            if (!k.ok()) return mylib::result<std::vector<Task>>::failure(k.error(), k.message());
            s.keypoints = k.value();
            s.crop = sp.contains("crop") && sp["crop"].is_boolean() && sp["crop"].get<bool>();
            species.push_back(std::move(s));
        }
    }
    const std::vector<std::int64_t> shared_class_species =
        int_list(root, "class_species");

    std::vector<Task> tasks;
    for (const auto& tj : root["tasks"]) {
        if (!tj.is_object()) {
            return mylib::result<std::vector<Task>>::failure(
                mylib::error_code::invalid_argument, "V3C1023 tasks[] 元素必须是对象");
        }
        Task task;
        auto n = require_string(tj, "name", "tasks[]");
        if (!n.ok()) return mylib::result<std::vector<Task>>::failure(n.error(), n.message());
        task.name = n.value();
        auto k = require_string(tj, "kind", "task[" + task.name + "]");
        if (!k.ok()) return mylib::result<std::vector<Task>>::failure(k.error(), k.message());
        task.kind = k.value();
        task.outputs = string_list(tj, "outputs");
        if (task.outputs.empty()) {
            return mylib::result<std::vector<Task>>::failure(
                mylib::error_code::invalid_argument,
                "V3C1023 task[" + task.name + "] 缺 outputs[]");
        }

        const json& head =
            tj.contains("head") && tj["head"].is_object() ? tj["head"] : json::object();
        HeadSpec spec;
        spec.kind = task.kind;
        auto br = require_string(head, "branch_node", "task[" + task.name + "].head");
        if (!br.ok()) {
            return mylib::result<std::vector<Task>>::failure(br.error(), br.message());
        }
        spec.branch_node = br.value();
        auto nc = require_int(head, "num_classes", "task[" + task.name + "].head");
        if (!nc.ok()) {
            return mylib::result<std::vector<Task>>::failure(nc.error(), nc.message());
        }
        spec.num_classes = nc.value();
        if (head.contains("reg_max")) {
            auto v = require_int(head, "reg_max", "task[" + task.name + "].head");
            if (!v.ok()) return mylib::result<std::vector<Task>>::failure(v.error(), v.message());
            spec.reg_max = v.value();
        }
        if (head.contains("branch_depth")) {
            auto v = require_int(head, "branch_depth", "task[" + task.name + "].head");
            if (!v.ok()) return mylib::result<std::vector<Task>>::failure(v.error(), v.message());
            spec.branch_depth = v.value();
        }
        if (head.contains("embed_dim")) {
            auto v = require_int(head, "embed_dim", "task[" + task.name + "].head");
            if (!v.ok()) return mylib::result<std::vector<Task>>::failure(v.error(), v.message());
            spec.embed_dim = v.value();
        }
        const std::vector<std::int64_t> strides = int_list(head, "strides");
        if (!strides.empty()) spec.strides = strides;
        std::vector<std::int64_t> class_species = int_list(head, "class_species");
        if (class_species.empty()) class_species = shared_class_species;
        if (class_species.empty()) {
            return mylib::result<std::vector<Task>>::failure(
                mylib::error_code::invalid_argument,
                "V3C1023 task[" + task.name + "] 缺 class_species");
        }
        spec.class_species = class_species;
        spec.species = species;
        spec.outputs = task.outputs;
        task.head_spec = head_spec_to_params(spec).value();
        tasks.push_back(std::move(task));
    }
    if (tasks.empty()) {
        return mylib::result<std::vector<Task>>::failure(
            mylib::error_code::invalid_argument, "V3C1023 tasks[] 为空");
    }
    return mylib::result<std::vector<Task>>::success(std::move(tasks));
}

mylib::result<std::vector<Task>> load_task_config_file(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return mylib::result<std::vector<Task>>::failure(
            mylib::error_code::io_error,
            "V3C1023 无法打开任务配置文件: " + path.string());
    }
    const std::string text((std::istreambuf_iterator<char>(f)),
                           std::istreambuf_iterator<char>());
    return parse_task_config_json(text);
}

mylib::result<void> attach_task_config(Ir& ir, const std::string& text) {
    auto tasks = parse_task_config_json(text);
    if (!tasks.ok()) {
        return mylib::result<void>::failure(tasks.error(), tasks.message());
    }
    ir.tasks = std::move(tasks).value();
    auto ap = apply_task_head_specs(ir);
    if (!ap.ok()) {
        return mylib::result<void>::failure(
            ap.error(), "V3C1023 任务 head spec 应用到 IR 失败: " + ap.message());
    }
    return mylib::result<void>::success();
}

mylib::result<void> attach_task_config_file(Ir& ir, const std::filesystem::path& path) {
    auto tasks = load_task_config_file(path);
    if (!tasks.ok()) {
        return mylib::result<void>::failure(tasks.error(), tasks.message());
    }
    ir.tasks = std::move(tasks).value();
    auto ap = apply_task_head_specs(ir);
    if (!ap.ok()) {
        return mylib::result<void>::failure(
            ap.error(), "V3C1023 任务 head spec 应用到 IR 失败: " + ap.message());
    }
    return mylib::result<void>::success();
}

}  // namespace AI::neural_network::v3::frontend

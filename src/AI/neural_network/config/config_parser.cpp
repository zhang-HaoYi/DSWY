// config_parser.cpp - 配置解析器实现
// 从 JSON 字符串或文件解析网络配置并验证

#include "AI/neural_network/core/config.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include <fstream>
#include <sstream>
#include <set>
#include <nlohmann/json.hpp>

namespace AI::neural_network {

// ──────────────────────────────────────────────
// 内部辅助：将 nlohmann::json 转为 NetworkConfig
// ──────────────────────────────────────────────
static mylib::result<NetworkConfig> json_to_config(const nlohmann::json& j) {
    NetworkConfig config;

    // name（必填）
    if (!j.contains("name") || !j["name"].is_string()) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::parse_error, "配置缺少 name 字段或类型错误");
    }
    config.name = j["name"].get<std::string>();

    // version（可选，默认 "1.0.0"）
    if (j.contains("version") && j["version"].is_string()) {
        config.version = j["version"].get<std::string>();
    } else {
        config.version = "1.0.0";
    }

    // operators（可选，默认空列表）
    if (j.contains("operators") && j["operators"].is_array()) {
        for (const auto& op_json : j["operators"]) {
            OperatorConfig op;
            if (op_json.contains("type") && op_json["type"].is_string()) {
                op.type = op_json["type"].get<std::string>();
            } else {
                // 算子类型是必填的
                return mylib::result<NetworkConfig>::failure(
                    mylib::error_code::parse_error, "算子缺少 type 字段或类型错误");
            }
            if (op_json.contains("name") && op_json["name"].is_string()) {
                op.name = op_json["name"].get<std::string>();
            }
            if (op_json.contains("params") && op_json["params"].is_object()) {
                for (auto& [key, val] : op_json["params"].items()) {
                    if (val.is_number_integer()) {
                        op.params[key] = val.get<int>();
                    } else if (val.is_number_float()) {
                        op.params[key] = val.get<double>();
                    } else if (val.is_string()) {
                        op.params[key] = val.get<std::string>();
                    } else if (val.is_boolean()) {
                        op.params[key] = val.get<bool>();
                    } else if (val.is_array()) {
                        // 支持 JSON 数组参数（如 in_channels_list）
                        std::vector<int> vec;
                        vec.reserve(val.size());
                        for (const auto& elem : val) {
                            if (elem.is_number_integer()) {
                                vec.push_back(elem.get<int>());
                            } else if (elem.is_number_float()) {
                                vec.push_back(static_cast<int>(elem.get<double>()));
                            }
                        }
                        op.params[key] = vec;
                    }
                }
            }
            config.operators.push_back(std::move(op));
        }
    }

    // connections（可选）
    if (j.contains("connections") && j["connections"].is_array()) {
        for (const auto& conn_json : j["connections"]) {
            Connection conn;
            if (conn_json.contains("from") && conn_json["from"].is_string()) {
                conn.from = conn_json["from"].get<std::string>();
            }
            if (conn_json.contains("to") && conn_json["to"].is_string()) {
                conn.to = conn_json["to"].get<std::string>();
            }
            if (conn_json.contains("input_index") && conn_json["input_index"].is_number_integer()) {
                conn.input_index = conn_json["input_index"].get<int>();
            }
            config.connections.push_back(std::move(conn));
        }
    }

    // loss（可选）
    if (j.contains("loss") && j["loss"].is_object()) {
        const auto& loss_json = j["loss"];
        if (loss_json.contains("type") && loss_json["type"].is_string()) {
            config.loss.type = loss_json["type"].get<std::string>();
        }
        if (loss_json.contains("params") && loss_json["params"].is_object()) {
            for (auto& [key, val] : loss_json["params"].items()) {
                if (val.is_string()) {
                    config.loss.params[key] = val.get<std::string>();
                } else if (val.is_number()) {
                    config.loss.params[key] = val.get<double>();
                }
            }
        }
    }

    // training（可选）：训练配置（epochs / batch_size / learning_rate / optimizer 等）
    if (j.contains("training") && j["training"].is_object()) {
        for (auto& [key, val] : j["training"].items()) {
            if (val.is_number_integer()) {
                config.training[key] = val.get<int>();
            } else if (val.is_number_unsigned()) {
                config.training[key] = static_cast<int>(val.get<uint64_t>());
            } else if (val.is_number_float()) {
                config.training[key] = val.get<double>();
            } else if (val.is_string()) {
                config.training[key] = val.get<std::string>();
            } else if (val.is_boolean()) {
                config.training[key] = val.get<bool>();
            }
        }
    }

    // dataset（可选）：数据集配置（type / fallback / path / images_dir 等）
    if (j.contains("dataset") && j["dataset"].is_object()) {
        const auto& ds_json = j["dataset"];
        if (ds_json.contains("type") && ds_json["type"].is_string()) {
            config.dataset.type = ds_json["type"].get<std::string>();
        }
        if (ds_json.contains("fallback") && ds_json["fallback"].is_array()) {
            for (const auto& fb : ds_json["fallback"]) {
                if (fb.is_string()) {
                    config.dataset.fallback.push_back(fb.get<std::string>());
                }
            }
        }
        if (ds_json.contains("path") && ds_json["path"].is_string()) {
            config.dataset.path = ds_json["path"].get<std::string>();
        }
        if (ds_json.contains("images_dir") && ds_json["images_dir"].is_string()) {
            config.dataset.images_dir = ds_json["images_dir"].get<std::string>();
        }
        if (ds_json.contains("img_size") && ds_json["img_size"].is_number_integer()) {
            config.dataset.img_size = ds_json["img_size"].get<int>();
        }
        if (ds_json.contains("cache_size") && ds_json["cache_size"].is_number_integer()) {
            config.dataset.cache_size = ds_json["cache_size"].get<int>();
        }
        if (ds_json.contains("download_images") && ds_json["download_images"].is_boolean()) {
            config.dataset.download_images = ds_json["download_images"].get<bool>();
        }
    }

    return mylib::result<NetworkConfig>::success(std::move(config));
}

// ──────────────────────────────────────────────
// ConfigParser 实现
// ──────────────────────────────────────────────

mylib::result<NetworkConfig> ConfigParser::parse_network(const std::string& config_path) {
    ensure_built_in_registered();
    std::ifstream file(config_path);
    if (!file.is_open()) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::io_error, "无法打开配置文件: " + config_path);
    }

    nlohmann::json j;
    try {
        file >> j;
    } catch (const nlohmann::json::exception& e) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::parse_error, "JSON 解析失败: " + std::string(e.what()));
    }

    return json_to_config(j);
}

mylib::result<NetworkConfig> ConfigParser::parse_json(const std::string& json_str) {
    ensure_built_in_registered();
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(json_str);
    } catch (const nlohmann::json::exception& e) {
        return mylib::result<NetworkConfig>::failure(
            mylib::error_code::parse_error, "JSON 解析失败: " + std::string(e.what()));
    }

    return json_to_config(j);
}

mylib::result<void> ConfigParser::validate(const NetworkConfig& config) {
    // 名称不能为空
    if (config.name.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "网络名称不能为空");
    }

    // 至少需要一个算子
    if (config.operators.empty()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "网络至少需要一个算子");
    }

    // 检查算子类型是否已注册（registry 可能尚未初始化，此时跳过此检查）
    auto& registry = registry::OperatorRegistry::get_registry();
    auto registered = registry.names();
    if (!registered.empty()) {
        std::set<std::string> registered_set(registered.begin(), registered.end());
        for (const auto& op : config.operators) {
            if (!op.type.empty() && registered_set.find(op.type) == registered_set.end()) {
                std::string msg = "算子类型未注册: \"" + op.type + "\"";
                if (!op.name.empty()) {
                    msg += " (算子名称: \"" + op.name + "\")";
                }
                msg += "。已注册的算子类型: ";
                bool first = true;
                for (const auto& r : registered) {
                    if (!first) msg += ", ";
                    msg += r;
                    first = false;
                }
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument, msg);
            }
        }
    }

    // 收集所有算子名称（仅 name，不含 type）
    // connections 引用的是算子的 name 字段，不是 type
    std::set<std::string> operator_names;
    for (const auto& op : config.operators) {
        if (!op.name.empty()) {
            operator_names.insert(op.name);
        }
    }

    // DAG 保留节点：input/output 是网络的输入输出端点，不是算子
    static const std::set<std::string> reserved_nodes = {"input", "output"};

    // 构建可用名称列表（用于错误提示）
    auto build_available_names = [&]() -> std::string {
        std::string msg = "可用的算子名称: ";
        bool first = true;
        for (const auto& name : operator_names) {
            if (!first) msg += ", ";
            msg += name;
            first = false;
        }
        msg += "（以及保留节点: input, output）";
        return msg;
    };

    // 验证连接
    for (const auto& conn : config.connections) {
        // 检查自连接
        if (conn.from == conn.to) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "连接不能自连: " + conn.from + " -> " + conn.to);
        }

        // 检查 from 引用的节点是否存在（算子名称 或 保留节点）
        if (reserved_nodes.find(conn.from) == reserved_nodes.end() &&
            operator_names.find(conn.from) == operator_names.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "连接引用的源节点不存在: " + conn.from + "。" + build_available_names());
        }

        // 检查 to 引用的节点是否存在（算子名称 或 保留节点）
        if (reserved_nodes.find(conn.to) == reserved_nodes.end() &&
            operator_names.find(conn.to) == operator_names.end()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "连接引用的目标节点不存在: " + conn.to + "。" + build_available_names());
        }
    }

    return mylib::result<void>::success();
}

} // namespace AI::neural_network

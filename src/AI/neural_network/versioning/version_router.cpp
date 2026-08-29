// version_router.cpp - 版本路由器实现
// 解析模型版本号、注册/获取版本处理器

#include "AI/neural_network/versioning/version_router.h"
#include <fstream>
#include <nlohmann/json.hpp>

namespace AI::neural_network::versioning {

mylib::result<ModelVersion> VersionRouter::parse_version(const std::string& model_path) {
    std::ifstream file(model_path);
    if (!file.is_open()) {
        return mylib::result<ModelVersion>::failure(
            mylib::error_code::io_error, "无法打开模型文件: " + model_path);
    }

    nlohmann::json j;
    try {
        file >> j;
    } catch (const nlohmann::json::exception& e) {
        return mylib::result<ModelVersion>::failure(
            mylib::error_code::parse_error, "JSON解析失败: " + std::string(e.what()));
    }

    ModelVersion version{0, 0, 0};

    if (j.contains("metadata") && j["metadata"].contains("version")) {
        std::string version_str = j["metadata"]["version"].get<std::string>();
        // 解析版本字符串 "1.0.0"
        try {
            size_t pos = 0;
            size_t next_pos = version_str.find('.', pos);
            if (next_pos != std::string::npos) {
                version.major = std::stoi(version_str.substr(pos, next_pos - pos));
                pos = next_pos + 1;
                next_pos = version_str.find('.', pos);
                if (next_pos != std::string::npos) {
                    version.minor = std::stoi(version_str.substr(pos, next_pos - pos));
                    pos = next_pos + 1;
                    version.patch = std::stoi(version_str.substr(pos));
                } else {
                    version.minor = std::stoi(version_str.substr(pos));
                }
            } else {
                version.major = std::stoi(version_str.substr(pos));
            }
        } catch (const std::invalid_argument& e) {
            return mylib::result<ModelVersion>::failure(
                mylib::error_code::parse_error, "版本号格式无效: " + std::string(e.what()));
        } catch (const std::out_of_range& e) {
            return mylib::result<ModelVersion>::failure(
                mylib::error_code::parse_error, "版本号数值超出范围: " + std::string(e.what()));
        }
    }

    return mylib::result<ModelVersion>::success(version);
}

void VersionRouter::register_handler(const ModelVersion& version, HandlerFactory factory) {
    handlers_[version] = std::move(factory);
}

mylib::result<std::unique_ptr<ModelHandler>> VersionRouter::get_handler(const ModelVersion& version) {
    auto it = handlers_.find(version);
    if (it == handlers_.end()) {
        return mylib::result<std::unique_ptr<ModelHandler>>::failure(
            mylib::error_code::not_found, "未找到版本处理器");
    }

    return mylib::result<std::unique_ptr<ModelHandler>>::success(it->second(version));
}

} // namespace AI::neural_network::versioning

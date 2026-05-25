#pragma once

#include <memory>
#include <string>
#include <map>
#include <vector>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "openai_backend.h"
#include "anthropic_backend.h"
#include "ollama_backend.h"
#include "mimo_backend.h"

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== 后端类型枚举 ==========

enum class llm_backend_type {
    _OPENAI,
    _ANTHROPIC,
    _OLLAMA,
    _MIMO
};

inline std::string to_string(llm_backend_type type) {
    switch (type) {
    case llm_backend_type::_OPENAI:    return "openai";
    case llm_backend_type::_ANTHROPIC: return "anthropic";
    case llm_backend_type::_OLLAMA:    return "ollama";
    case llm_backend_type::_MIMO:      return "mimo";
    default:                           return "openai";
    }
}

inline llm_backend_type backend_from_string(const std::string& str) {
    if (str == "openai")    return llm_backend_type::_OPENAI;
    if (str == "anthropic") return llm_backend_type::_ANTHROPIC;
    if (str == "ollama")    return llm_backend_type::_OLLAMA;
    if (str == "mimo")      return llm_backend_type::_MIMO;
    return llm_backend_type::_OPENAI;
}

// ========== 环境变量辅助 ==========

inline std::string get_env(const std::string& name, const std::string& fallback = "") {
    const char* val = std::getenv(name.c_str());
    return (val != nullptr) ? std::string(val) : fallback;
}

inline int get_env_int(const std::string& name, int fallback = 0) {
    const char* val = std::getenv(name.c_str());
    if (val == nullptr) return fallback;
    try { return std::stoi(val); }
    catch (...) { return fallback; }
}

// ========== 统一配置 ==========

struct llm_config {
    llm_backend_type type = llm_backend_type::_OPENAI;
    std::string api_key;
    std::string base_url;
    int timeout = 60;

    // OpenAI 特有
    std::string org_id;

    // Anthropic 特有
    std::string api_version;

    // Ollama 特有
    std::string host = "localhost";
    int port = 11434;

    // MiMo 特有
    std::string default_model;

    // ---- 序列化 ----

    json to_json() const {
        json j;
        j["backend"] = to_string(type);
        j["api_key"] = api_key;
        j["base_url"] = base_url;
        j["timeout"] = timeout;
        j["default_model"] = default_model;

        if (type == llm_backend_type::_OPENAI) {
            j["org_id"] = org_id;
        } else if (type == llm_backend_type::_ANTHROPIC) {
            j["api_version"] = api_version;
        } else if (type == llm_backend_type::_OLLAMA) {
            j["host"] = host;
            j["port"] = port;
        } else if (type == llm_backend_type::_MIMO) {
            // MiMo 使用 default_model
        }
        return j;
    }

    // ---- 从 JSON 反序列化（单个后端配置节） ----

    static llm_config from_json(const json& j, llm_backend_type forced_type = llm_backend_type::_OPENAI) {
        llm_config c;

        // 首先从JSON读取backend字段确定类型
        if (j.contains("backend")) {
            c.type = backend_from_string(j["backend"].get<std::string>());
        } else {
            c.type = forced_type;
        }

        c.api_key       = j.value("api_key", "");
        c.base_url      = j.value("base_url", "");
        c.timeout       = j.value("timeout", 60);
        c.org_id        = j.value("org_id", "");
        c.api_version   = j.value("api_version", "");
        c.host          = j.value("host", "localhost");
        c.port          = j.value("port", 11434);
        c.default_model = j.value("default_model", "");
        return c;
    }

    // ---- 完整加载流程：配置文件 → 环境变量覆盖 ----

    static llm_config load(const std::string& backend = "") {
        llm_config c;

        // 1) 从 llm_config.json 加载
        try {
            std::filesystem::path config_path = get_config_path();
            if (std::filesystem::exists(config_path)) {
                std::ifstream file(config_path);
                if (file.is_open()) {
                    json root = json::parse(file);

                    // 确定使用哪个后端
                    std::string target = backend;
                    if (target.empty()) {
                        target = root.value("default_backend", "openai");
                    }

                    // 读取默认模型
                    c.default_model = root.value("default_model", "");

                    // 读取对应后端配置
                    if (root.contains("backends") && root["backends"].contains(target)) {
                        c = llm_config::from_json(root["backends"][target]);
                        if (c.default_model.empty()) {
                            c.default_model = root.value("default_model", "");
                        }
                    }
                }
            }
        } catch (...) {
            // 文件读取失败，继续使用环境变量
        }

        // 2) 环境变量覆盖
        apply_env_overrides(c, backend);

        return c;
    }

    // 获取配置文件路径
    static std::string get_config_path() {
        return "res/llm_config.json";
    }

private:
    static void apply_env_overrides(llm_config& c, const std::string& backend) {
        // 后端类型
        std::string env_backend = get_env("LLM_DEFAULT_BACKEND");
        if (!env_backend.empty()) {
            c.type = backend_from_string(env_backend);
        } else if (!backend.empty()) {
            c.type = backend_from_string(backend);
        }

        // 默认模型
        std::string env_model = get_env("LLM_DEFAULT_MODEL");
        if (!env_model.empty()) {
            c.default_model = env_model;
        }

        // 通用字段
        std::string env_api_key = get_env("LLM_API_KEY");
        if (!env_api_key.empty()) c.api_key = env_api_key;

        std::string env_base_url = get_env("LLM_BASE_URL");
        if (!env_base_url.empty()) c.base_url = env_base_url;

        int env_timeout = get_env_int("LLM_TIMEOUT");
        if (env_timeout > 0) c.timeout = env_timeout;

        // 按后端类型的环境变量覆盖
        switch (c.type) {
        case llm_backend_type::_OPENAI: {
            std::string k = get_env("LLM_OPENAI_API_KEY");
            if (!k.empty()) c.api_key = k;
            std::string u = get_env("LLM_OPENAI_BASE_URL");
            if (!u.empty()) c.base_url = u;
            std::string o = get_env("LLM_OPENAI_ORG_ID");
            if (!o.empty()) c.org_id = o;
            break;
        }
        case llm_backend_type::_ANTHROPIC: {
            std::string k = get_env("LLM_ANTHROPIC_API_KEY");
            if (!k.empty()) c.api_key = k;
            std::string u = get_env("LLM_ANTHROPIC_BASE_URL");
            if (!u.empty()) c.base_url = u;
            std::string v = get_env("LLM_ANTHROPIC_API_VERSION");
            if (!v.empty()) c.api_version = v;
            break;
        }
        case llm_backend_type::_OLLAMA: {
            std::string h = get_env("LLM_OLLAMA_HOST");
            if (!h.empty()) c.host = h;
            int p = get_env_int("LLM_OLLAMA_PORT");
            if (p > 0) c.port = p;
            break;
        }
        case llm_backend_type::_MIMO: {
            std::string k = get_env("LLM_MIMO_API_KEY");
            if (!k.empty()) c.api_key = k;
            std::string u = get_env("LLM_MIMO_BASE_URL");
            if (!u.empty()) c.base_url = u;
            std::string m = get_env("LLM_MIMO_DEFAULT_MODEL");
            if (!m.empty()) c.default_model = m;
            break;
        }
        }
    }
};

// ========== 多后端配置管理器 ==========

class llm_config_manager {
public:
    static llm_config_manager& get_instance() {
        static llm_config_manager instance;
        return instance;
    }

    // 从 llm_config.json 加载所有后端配置
    bool load() {
        return load(llm_config::get_config_path());
    }

    // 从指定文件加载
    bool load(const std::string& config_path) {
        configs_.clear();

        try {
            std::filesystem::path path = config_path;
            if (!std::filesystem::exists(path)) return false;

            std::ifstream file(path);
            if (!file.is_open()) return false;

            json root = json::parse(file);

            default_backend_ = root.value("default_backend", "openai");
            default_model_   = root.value("default_model", "");

            // 加载每个后端
            if (root.contains("backends")) {
                for (auto& [name, backend_json] : root["backends"].items()) {
                    // 根据后端名称设置类型
                    llm_backend_type backend_type = backend_from_string(name);
                    llm_config c = llm_config::from_json(backend_json, backend_type);
                    if (c.default_model.empty()) {
                        c.default_model = default_model_;
                    }
                    configs_[name] = c;
                }
            }
        } catch (...) {
            return false;
        }

        // 环境变量覆盖 default_backend
        std::string env_backend = get_env("LLM_DEFAULT_BACKEND");
        if (!env_backend.empty()) {
            default_backend_ = env_backend;
        }

        // 环境变量覆盖 default_model
        std::string env_model = get_env("LLM_DEFAULT_MODEL");
        if (!env_model.empty()) {
            default_model_ = env_model;
        }

        // 如果目标后端尚未加载，尝试从环境变量创建
        if (configs_.find(default_backend_) == configs_.end()) {
            llm_config fallback;
            apply_env_to_fallback(fallback);
            if (!fallback.api_key.empty() || default_backend_ == "ollama") {
                configs_[default_backend_] = fallback;
            }
        }

        return true;
    }

    // 获取指定后端配置
    llm_config get_config(const std::string& backend = "") const {
        std::string target = backend.empty() ? default_backend_ : backend;
        auto it = configs_.find(target);
        if (it != configs_.end()) {
            return it->second;
        }
        return llm_config{};
    }

    // 获取默认后端名称
    std::string get_default_backend() const { return default_backend_; }

    // 获取默认模型
    std::string get_default_model() const { return default_model_; }

    // 列出所有已配置的后端
    std::vector<std::string> list_backends() const {
        std::vector<std::string> result;
        for (const auto& [name, _] : configs_) {
            result.push_back(name);
        }
        return result;
    }

    // 检查指定后端是否已配置
    bool has_backend(const std::string& backend) const {
        return configs_.find(backend) != configs_.end();
    }

private:
    llm_config_manager() = default;

    static void apply_env_to_fallback(llm_config& c) {
        std::string env_backend = get_env("LLM_DEFAULT_BACKEND");
        if (!env_backend.empty()) {
            c.type = backend_from_string(env_backend);
        }

        std::string env_model = get_env("LLM_DEFAULT_MODEL");
        if (!env_model.empty()) c.default_model = env_model;

        switch (c.type) {
        case llm_backend_type::_OPENAI: {
            c.api_key  = get_env("LLM_OPENAI_API_KEY", get_env("LLM_API_KEY"));
            c.base_url = get_env("LLM_OPENAI_BASE_URL", "https://api.openai.com");
            c.org_id   = get_env("LLM_OPENAI_ORG_ID");
            c.timeout  = get_env_int("LLM_TIMEOUT", 60);
            break;
        }
        case llm_backend_type::_ANTHROPIC: {
            c.api_key     = get_env("LLM_ANTHROPIC_API_KEY", get_env("LLM_API_KEY"));
            c.base_url    = get_env("LLM_ANTHROPIC_BASE_URL", "https://api.anthropic.com");
            c.api_version = get_env("LLM_ANTHROPIC_API_VERSION", "2023-06-01");
            c.timeout     = get_env_int("LLM_TIMEOUT", 60);
            break;
        }
        case llm_backend_type::_OLLAMA: {
            c.host    = get_env("LLM_OLLAMA_HOST", "localhost");
            c.port    = get_env_int("LLM_OLLAMA_PORT", 11434);
            c.timeout = get_env_int("LLM_TIMEOUT", 30);
            break;
        }
        case llm_backend_type::_MIMO: {
            c.api_key       = get_env("LLM_MIMO_API_KEY", get_env("LLM_API_KEY"));
            c.base_url      = get_env("LLM_MIMO_BASE_URL", "https://api.xiaomimimo.com");
            c.default_model = get_env("LLM_MIMO_DEFAULT_MODEL", "mimo-v2.5-pro");
            c.timeout       = get_env_int("LLM_TIMEOUT", 60);
            break;
        }
        }
    }

    std::string default_backend_ = "openai";
    std::string default_model_;
    std::map<std::string, llm_config> configs_;
};

// ========== 工厂函数 ==========

inline std::unique_ptr<llm_client> create_llm_client(const llm_config& config) {
    switch (config.type) {
    case llm_backend_type::_OPENAI: {
        openai_config oc;
        oc.api_key = config.api_key;
        oc.base_url = config.base_url.empty() ? "https://api.openai.com" : config.base_url;
        oc.org_id = config.org_id;
        oc.timeout = config.timeout;
        return std::make_unique<openai_client>(oc);
    }
    case llm_backend_type::_ANTHROPIC: {
        anthropic_config ac;
        ac.api_key = config.api_key;
        ac.base_url = config.base_url.empty() ? "https://api.anthropic.com" : config.base_url;
        ac.api_version = config.api_version.empty() ? "2023-06-01" : config.api_version;
        ac.timeout = config.timeout;
        return std::make_unique<anthropic_client>(ac);
    }
    case llm_backend_type::_OLLAMA: {
        ollama_config oc;
        oc.host = config.host.empty() ? "localhost" : config.host;
        oc.port = config.port > 0 ? config.port : 11434;
        oc.timeout = config.timeout;
        return std::make_unique<ollama_client>(oc);
    }
    case llm_backend_type::_MIMO: {
        mimo_config mc;
        mc.api_key = config.api_key;
        mc.base_url = config.base_url.empty() ? "https://api.xiaomimimo.com" : config.base_url;
        mc.default_model = config.default_model.empty() ? "mimo-v2.5-pro" : config.default_model;
        mc.timeout = config.timeout;
        return std::make_unique<mimo_client>(mc);
    }
    default:
        return nullptr;
    }
}

// ========== 便利函数：从配置文件/环境变量创建客户端 ==========

// 从配置文件创建客户端（使用默认后端）
inline std::unique_ptr<llm_client> create_llm_client_from_config() {
    auto config = llm_config::load();
    return create_llm_client(config);
}

// 从配置文件创建指定后端的客户端
inline std::unique_ptr<llm_client> create_llm_client_from_config(const std::string& backend) {
    auto config = llm_config::load(backend);
    return create_llm_client(config);
}

// 从配置文件创建指定后端和模型的客户端
inline std::unique_ptr<llm_client> create_llm_client_from_config(
    const std::string& backend, const std::string& model)
{
    auto config = llm_config::load(backend);
    config.default_model = model;
    return create_llm_client(config);
}

} // namespace llm
} // namespace AI

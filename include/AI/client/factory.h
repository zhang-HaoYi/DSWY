#pragma once

/**
 * factory.h — LLM 客户端工厂
 *
 * 设计:
 *  - 注册式工厂: 后端按名称注册创建函数, 无需修改工厂代码即可添加新后端
 *  - 向后兼容: llm_backend_type 枚举保留但标记废弃, llm_config 保留旧字段
 *  - 配置来源: JSON 文件 → 环境变量覆盖
 *
 * 用法:
 *  auto client = create_llm_client("openai");
 *  // 或
 *  auto client = create_llm_client(config);
 *  // 或直接使用配置管理器
 *  auto& mgr = llm_config_manager::get_instance();
 *  mgr.load();
 *  auto client = create_llm_client(mgr.get_config("openai"));
 */

#include <memory>
#include <string>
#include <unordered_map>
#include <map>
#include <vector>
#include <functional>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include "client_base.h"
#include "client_error.h"

// 前端声明各后端 (factory.cpp 中 include)
namespace AI { namespace llm {
class openai_client;
class anthropic_client;
class ollama_client;
class mimo_client;
class lmstudio_client;
}} // namespace AI::llm

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== 后端类型枚举 (保留向后兼容) ==========

enum class [[deprecated("Use string-based backend names instead")]] llm_backend_type {
    _OPENAI,
    _ANTHROPIC,
    _OLLAMA,
    _MIMO
};

// ========== 统一配置 ==========

struct llm_config {
    // 后端名称 (字符串, 支持注册式添加)
    std::string backend_type = "openai";

    // 通用字段
    std::string api_key;
    std::string base_url;
    int timeout = 60;

    // 向后兼容: 保留旧有字段 (但推荐使用 extra 替代)
    std::string org_id;
    std::string api_version;
    std::string host = "localhost";
    int port = 11434;
    std::string default_model;

    // ⭐ 扩展字段: 后端特有的配置放在这里
    std::unordered_map<std::string, std::string> extra;

    // ---- 序列化 ----

    json to_json() const {
        json j;
        j["backend"] = backend_type;
        j["api_key"] = api_key;
        j["base_url"] = base_url;
        j["timeout"] = timeout;
        j["default_model"] = default_model;

        // 保留旧字段
        j["org_id"] = org_id;
        j["api_version"] = api_version;
        j["host"] = host;
        j["port"] = port;

        // 扩展字段
        if (!extra.empty()) {
            j["extra"] = json::object();
            for (const auto& [k, v] : extra) {
                j["extra"][k] = v;
            }
        }
        return j;
    }

    // ---- 从 JSON 反序列化 ----

    static llm_config from_json(const json& j, const std::string& forced_backend = "") {
        llm_config c;

        if (!forced_backend.empty()) {
            c.backend_type = forced_backend;
        } else if (j.contains("backend")) {
            c.backend_type = j["backend"].get<std::string>();
        }

        c.api_key       = j.value("api_key", "");
        c.base_url      = j.value("base_url", "");
        c.timeout       = j.value("timeout", 60);
        c.org_id        = j.value("org_id", "");
        c.api_version   = j.value("api_version", "");
        c.host          = j.value("host", "localhost");
        c.port          = j.value("port", 11434);
        c.default_model = j.value("default_model", "");

        // 读取扩展字段
        if (j.contains("extra") && j["extra"].is_object()) {
            for (auto& [k, v] : j["extra"].items()) {
                c.extra[k] = v.get<std::string>();
            }
        }

        return c;
    }

    // ---- 完整加载流程 ----

    static llm_config load(const std::string& backend = "") {
        llm_config c;

        // 1) 从 llm_config.json 加载
        try {
            auto config_path = get_config_path();
            if (std::filesystem::exists(config_path)) {
                std::ifstream file(config_path);
                if (file.is_open()) {
                    json root = json::parse(file);
                    std::string target = backend.empty() ? root.value("default_backend", "openai") : backend;
                    c.default_model = root.value("default_model", "");
                    if (root.contains("backends") && root["backends"].contains(target)) {
                        c = llm_config::from_json(root["backends"][target], target);
                        if (c.default_model.empty()) {
                            c.default_model = root.value("default_model", "");
                        }
                    } else {
                        c.backend_type = target;
                    }
                }
            }
        } catch (...) {}

        // 2) 环境变量覆盖
        apply_env_overrides(c, backend);

        return c;
    }

    static std::string get_config_path() {
        return "res/llm_config.json";
    }

private:
    static std::string get_env(const std::string& name, const std::string& fallback = "") {
        const char* val = std::getenv(name.c_str());
        return (val != nullptr) ? std::string(val) : fallback;
    }

    static int get_env_int(const std::string& name, int fallback = 0) {
        const char* val = std::getenv(name.c_str());
        if (val == nullptr) return fallback;
        try { return std::stoi(val); } catch (...) { return fallback; }
    }

    static void apply_env_overrides(llm_config& c, const std::string& backend) {
        std::string env_backend = get_env("LLM_DEFAULT_BACKEND");
        if (!env_backend.empty()) c.backend_type = env_backend;
        else if (!backend.empty()) c.backend_type = backend;

        std::string env_model = get_env("LLM_DEFAULT_MODEL");
        if (!env_model.empty()) c.default_model = env_model;

        std::string env_api_key = get_env("LLM_API_KEY");
        if (!env_api_key.empty()) c.api_key = env_api_key;

        std::string env_base_url = get_env("LLM_BASE_URL");
        if (!env_base_url.empty()) c.base_url = env_base_url;

        int env_timeout = get_env_int("LLM_TIMEOUT");
        if (env_timeout > 0) c.timeout = env_timeout;

        // 按后端类型的环境变量覆盖
        if (c.backend_type == "openai") {
            std::string k = get_env("LLM_OPENAI_API_KEY");
            if (!k.empty()) c.api_key = k;
            std::string u = get_env("LLM_OPENAI_BASE_URL");
            if (!u.empty()) c.base_url = u;
            std::string o = get_env("LLM_OPENAI_ORG_ID");
            if (!o.empty()) c.org_id = o;
        } else if (c.backend_type == "anthropic") {
            std::string k = get_env("LLM_ANTHROPIC_API_KEY");
            if (!k.empty()) c.api_key = k;
            std::string u = get_env("LLM_ANTHROPIC_BASE_URL");
            if (!u.empty()) c.base_url = u;
            std::string v = get_env("LLM_ANTHROPIC_API_VERSION");
            if (!v.empty()) c.api_version = v;
        } else if (c.backend_type == "ollama") {
            std::string h = get_env("LLM_OLLAMA_HOST");
            if (!h.empty()) c.host = h;
            int p = get_env_int("LLM_OLLAMA_PORT");
            if (p > 0) c.port = p;
            // Ollama: 默认 base_url 由 host:port 构成
            if (c.base_url.empty()) {
                c.base_url = "https://" + c.host + ":" + std::to_string(c.port);
            }
        } else if (c.backend_type == "mimo") {
            std::string k = get_env("LLM_MIMO_API_KEY");
            if (!k.empty()) c.api_key = k;
            std::string u = get_env("LLM_MIMO_BASE_URL");
            if (!u.empty()) c.base_url = u;
            std::string m = get_env("LLM_MIMO_DEFAULT_MODEL");
            if (!m.empty()) c.default_model = m;
        } else if (c.backend_type == "lmstudio") {
            // LM Studio 默认使用 localhost:1234
            if (c.base_url.empty()) {
                c.base_url = "https://localhost:1234/v1";
            }
            std::string u = get_env("LLM_LMSTUDIO_BASE_URL");
            if (!u.empty()) c.base_url = u;
        }
    }
};

// ========== 多后端配置管理器 (不变) ==========

class llm_config_manager {
public:
    static llm_config_manager& get_instance() {
        static llm_config_manager instance;
        return instance;
    }

    client_result<void> load() {
        return load(llm_config::get_config_path());
    }

    client_result<void> load(const std::string& config_path) {
        configs_.clear();
        try {
            std::filesystem::path path = config_path;
            if (!std::filesystem::exists(path)) {
                return client_result<void>::failure(client_error::config_not_found,
                    "配置文件不存在: " + config_path);
            }
            std::ifstream file(path);
            if (!file.is_open()) {
                return client_result<void>::failure(client_error::config_load_error,
                    "无法打开配置文件: " + config_path);
            }
            json root = json::parse(file);
            default_backend_ = root.value("default_backend", "openai");
            default_model_   = root.value("default_model", "");
            if (root.contains("backends")) {
                for (auto& [name, backend_json] : root["backends"].items()) {
                    llm_config c = llm_config::from_json(backend_json, name);
                    if (c.default_model.empty()) {
                        c.default_model = default_model_;
                    }
                    configs_[name] = c;
                }
            }
        } catch (const nlohmann::json::exception& e) {
            return client_result<void>::failure(client_error::config_parse_error,
                std::string("配置文件解析失败: ") + e.what());
        } catch (const std::exception& e) {
            return client_result<void>::failure(client_error::config_load_error,
                std::string("配置文件加载失败: ") + e.what());
        }

        // 环境变量覆盖
        std::string env_backend = std::getenv("LLM_DEFAULT_BACKEND") ? std::getenv("LLM_DEFAULT_BACKEND") : "";
        if (!env_backend.empty()) default_backend_ = env_backend;
        std::string env_model = std::getenv("LLM_DEFAULT_MODEL") ? std::getenv("LLM_DEFAULT_MODEL") : "";
        if (!env_model.empty()) default_model_ = env_model;

        return client_result<void>::success();
    }

    llm_config get_config(const std::string& backend = "") const {
        std::string target = backend.empty() ? default_backend_ : backend;
        auto it = configs_.find(target);
        if (it != configs_.end()) return it->second;
        return llm_config{};
    }

    std::string get_default_backend() const { return default_backend_; }
    std::string get_default_model() const { return default_model_; }

    std::vector<std::string> list_backends() const {
        std::vector<std::string> result;
        for (const auto& [name, _] : configs_) result.push_back(name);
        return result;
    }

    bool has_backend(const std::string& backend) const {
        return configs_.find(backend) != configs_.end();
    }

private:
    llm_config_manager() = default;
    std::string default_backend_ = "openai";
    std::string default_model_;
    std::map<std::string, llm_config> configs_;
};

// ========== 注册式工厂 ==========

// 后端创建函数签名
using backend_factory_fn = std::function<std::shared_ptr<llm_client>(const llm_config&)>;

// 工厂注册中心 (实现移至 factory.cpp)
class llm_factory_registry {
public:
    static llm_factory_registry& instance();

    // 注册后端
    // name: "openai", "anthropic", "ollama", "mimo", "lmstudio", ...
    void register_backend(const std::string& name, backend_factory_fn factory);

    // 创建后端实例
    std::shared_ptr<llm_client> create(const std::string& name, const llm_config& config);

    // 检查后端是否已注册
    bool has_backend(const std::string& name) const;

    // 列出所有已注册后端
    std::vector<std::string> list_backends() const;

private:
    llm_factory_registry() = default;
    std::unordered_map<std::string, backend_factory_fn> m_factories;
};

// ========== 工厂函数 ==========

// 从配置创建客户端 (返回 shared_ptr)
inline std::shared_ptr<llm_client> create_llm_client(const llm_config& config) {
    return llm_factory_registry::instance().create(config.backend_type, config);
}

// 从后端名称 + 配置创建
inline std::shared_ptr<llm_client> create_llm_client(
    const std::string& backend_type, const llm_config& config)
{
    llm_config cfg = config;
    cfg.backend_type = backend_type;
    return llm_factory_registry::instance().create(backend_type, cfg);
}

// 从配置文件创建 (默认后端)
inline std::shared_ptr<llm_client> create_llm_client_from_config() {
    auto config = llm_config::load();
    return create_llm_client(config);
}

// 从配置文件创建 (指定后端)
inline std::shared_ptr<llm_client> create_llm_client_from_config(const std::string& backend) {
    auto config = llm_config::load(backend);
    return create_llm_client(config);
}

// 从配置文件创建 (指定后端和模型)
inline std::shared_ptr<llm_client> create_llm_client_from_config(
    const std::string& backend, const std::string& model)
{
    auto config = llm_config::load(backend);
    config.default_model = model;
    return create_llm_client(config);
}

} // namespace llm
} // namespace AI

/**
 * factory.cpp — LLM 客户端工厂实现
 *
 * 职责:
 *  - 注册所有内置后端 (openai, anthropic, ollama, mimo, lmstudio)
 *  - 实现 llm_factory_registry 的单例与注册逻辑
 */

#include "AI/client/factory.h"
#include "AI/client/openai_backend.h"
#include "AI/client/anthropic_backend.h"
#include "AI/client/ollama_backend.h"
#include "AI/client/mimo_backend.h"
#include "AI/client/lmstudio_backend.h"

namespace AI {
namespace llm {

// ========== 工厂注册中心实现 ==========

llm_factory_registry& llm_factory_registry::instance()
{
    static llm_factory_registry reg;
    static bool initialized = false;

    if (!initialized) {
        initialized = true;

        // 注册 OpenAI
        reg.register_backend("openai", [](const llm_config& config) -> std::shared_ptr<llm_client> {
            openai_config oc;
            oc.api_key = config.api_key;
            oc.base_url = config.base_url.empty()
                ? "https://api.openai.com"
                : config.base_url;
            oc.org_id = config.org_id;
            oc.timeout = config.timeout;
            if (!config.default_model.empty()) oc.default_model = config.default_model;
            return std::make_shared<openai_client>(oc);
        });

        // 注册 Anthropic
        reg.register_backend("anthropic", [](const llm_config& config) -> std::shared_ptr<llm_client> {
            anthropic_config ac;
            ac.api_key = config.api_key;
            ac.base_url = config.base_url.empty()
                ? "https://api.anthropic.com"
                : config.base_url;
            ac.api_version = config.api_version.empty() ? "2023-06-01" : config.api_version;
            ac.timeout = config.timeout;
            return std::make_shared<anthropic_client>(ac);
        });

        // 注册 Ollama
        reg.register_backend("ollama", [](const llm_config& config) -> std::shared_ptr<llm_client> {
            ollama_config oc;
            oc.host = config.host.empty() ? "localhost" : config.host;
            oc.port = config.port > 0 ? config.port : 11434;
            oc.timeout = config.timeout;
            if (!config.default_model.empty()) oc.default_model = config.default_model;
            return std::make_shared<ollama_client>(oc);
        });

        // 注册 MiMo
        reg.register_backend("mimo", [](const llm_config& config) -> std::shared_ptr<llm_client> {
            mimo_config mc;
            mc.api_key = config.api_key;
            mc.base_url = config.base_url.empty()
                ? "https://api.xiaomimimo.com"
                : config.base_url;
            mc.default_model = config.default_model.empty()
                ? "mimo-v2.5-pro"
                : config.default_model;
            mc.timeout = config.timeout;
            return std::make_shared<mimo_client>(mc);
        });

        // 注册 LM Studio
        reg.register_backend("lmstudio", [](const llm_config& config) -> std::shared_ptr<llm_client> {
            lmstudio_config lc;
            lc.base_url = config.base_url.empty()
                ? "https://localhost:1234/v1"
                : config.base_url;
            lc.timeout = config.timeout;
            if (!config.default_model.empty()) lc.default_model = config.default_model;
            return std::make_shared<lmstudio_client>(lc);
        });
    }

    return reg;
}

void llm_factory_registry::register_backend(const std::string& name, backend_factory_fn factory)
{
    m_factories[name] = std::move(factory);
}

std::shared_ptr<llm_client> llm_factory_registry::create(
    const std::string& name, const llm_config& config)
{
    auto it = m_factories.find(name);
    if (it != m_factories.end()) {
        return it->second(config);
    }
    // 未知后端，尝试从 extra 中寻找 "base_url" 直接构造 openai 兼容客户端
    // 允许用户通过配置运行任何 OpenAI 兼容的 API
    if (config.extra.contains("openai_compat") && config.extra.at("openai_compat") == "true") {
        openai_config oc;
        oc.api_key = config.api_key;
        oc.base_url = config.base_url;
        oc.timeout = config.timeout;
        oc.default_model = config.default_model;
        return std::make_shared<openai_client>(oc);
    }
    return nullptr;
}

bool llm_factory_registry::has_backend(const std::string& name) const
{
    return m_factories.find(name) != m_factories.end();
}

std::vector<std::string> llm_factory_registry::list_backends() const
{
    std::vector<std::string> result;
    for (const auto& [name, _] : m_factories) {
        result.push_back(name);
    }
    return result;
}

} // namespace llm
} // namespace AI

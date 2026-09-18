/**
 * factory.cpp — LLM 客户端工厂实现
 *
 * 职责:
 *  - 注册所有内置后端 (openai, anthropic, mimo, lmstudio)
 *  - 实现 llm_factory_registry 的单例与注册逻辑
 */

#include "AI/client/factory.h"
#include "AI/client/openai_backend.h"
#include "AI/client/anthropic_backend.h"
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

        // 注册 LM Studio (使用原生 API)
        reg.register_backend("lmstudio", [](const llm_config& config) -> std::shared_ptr<llm_client> {
            lmstudio_config lc;
            lc.base_url = config.base_url.empty()
                ? "https://localhost:1234/v1"
                : config.base_url;
            lc.timeout = config.timeout;
            if (!config.default_model.empty()) lc.default_model = config.default_model;
            if (config.extra.contains("gpu_layers")) {
                try { lc.gpu_layers = std::stoi(config.extra.at("gpu_layers")); } catch (...) {}
            }
            return std::make_shared<lmstudio_client>(lc);
        });
    }

    return reg;
}

void llm_factory_registry::register_backend(const std::string& name, backend_factory_fn factory)
{
    auto* fn_heap = new backend_factory_fn(std::move(factory));
    m_allocated_fns.push_back(fn_heap);
    m_registry.set_value(name, runtime::registry::RegistryValue(
        reinterpret_cast<int64_t>(fn_heap)));
}

std::shared_ptr<llm_client> llm_factory_registry::create(
    const std::string& name, const llm_config& config)
{
    auto val = m_registry.get_value(name);
    if (!val.ok()) {
        // 未知后端: 尝试 openai_compat 兜底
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
    auto* fn = reinterpret_cast<backend_factory_fn*>(
        val.value().get_t<int64_t>().value());
    return (*fn)(config);
}

bool llm_factory_registry::has_backend(const std::string& name) const
{
    return m_registry.has_key(name);
}

std::vector<std::string> llm_factory_registry::list_backends() const
{
    return m_registry.keys();
}

llm_factory_registry::~llm_factory_registry()
{
    for (auto* fn : m_allocated_fns) {
        delete fn;
    }
    m_allocated_fns.clear();
}

} // namespace llm
} // namespace AI

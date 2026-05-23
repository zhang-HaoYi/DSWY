#pragma once

#include <memory>
#include <string>
#include "client_base.h"
#include "openai_backend.h"
#include "anthropic_backend.h"

namespace AI {
namespace llm {

// ========== 后端类型枚举 ==========

enum class llm_backend_type {
    _OPENAI,
    _ANTHROPIC
};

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
    default:
        return nullptr;
    }
}

} // namespace llm
} // namespace AI

#pragma once

#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <optional>
#include <nlohmann/json.hpp>
#include "types.h"
#include "llm_cache.h"
#include "client_error.h"

namespace AI {
namespace llm {

// ========== LLM 客户端抽象基类 ==========

class llm_client : public std::enable_shared_from_this<llm_client> {
public:
    // —— 能力位掩码 ——
    enum capability : uint64_t {
        CHAT             = 1ULL << 0,
        CHAT_STREAM      = 1ULL << 1,
        EMBEDDING        = 1ULL << 2,
        VISION           = 1ULL << 3,
        AUDIO_INPUT      = 1ULL << 4,
        TTS              = 1ULL << 5,
        THINKING         = 1ULL << 6,
        TOOLS            = 1ULL << 7,
        STRUCTURED_OUTPUT = 1ULL << 8,
        LIST_MODELS      = 1ULL << 9,
        PULL_MODEL       = 1ULL << 10,
        MANAGE_MODEL     = 1ULL << 11,
    };

    virtual ~llm_client() = default;

    // —— 能力查询 ——
    virtual uint64_t capabilities() const = 0;
    bool has(capability c) const { return (capabilities() & static_cast<uint64_t>(c)) != 0; }

    // —— 核心接口 ——
    // 对话补全
    virtual llm_response chat(
        const std::vector<llm_message>& messages,
        const llm_options& options = {});

    // 流式对话补全 (callback 返回 true 继续，false 中断)
    virtual void chat_stream(
        const std::vector<llm_message>& messages,
        std::function<bool(const llm_stream_chunk&)> callback,
        const llm_options& options = {});

    // 文本向量化 (默认抛异常，不支持的后端重写为 check + throw)
    virtual std::vector<std::vector<float>> embedding(
        const std::string& model,
        const std::vector<std::string>& input);

    // —— 缓存集成 ——
    void set_cache(std::shared_ptr<llm_cache> cache) { m_cache = cache; }
    std::shared_ptr<llm_cache> get_cache() const { return m_cache; }

    // —— 统一扩展调用：消除 downcast ——
    // method: "tts" | "chat_thinking" | "list_models" | "pull_model" | "load_model" | ...
    // params: JSON 对象，各方法自定义
    // 返回: JSON 对象
    virtual nlohmann::json extended_call(
        std::string_view method,
        const nlohmann::json& params);

    // 模型列表 (各后端实现, 默认返回空)
    virtual std::vector<llm_model_info> list_models();

    // —— 后端元信息 ——
    virtual std::string name() const = 0;

    // 服务是否可用
    virtual bool is_available() const = 0;

protected:
    std::string m_model;
    std::shared_ptr<llm_cache> m_cache;

    // —— 缓存辅助 ——
    // 子类在 chat/embedding 实现中调用
    std::string make_cache_key(const std::string& model,
                               const std::vector<llm_message>& messages,
                               const llm_options& options) const;
    std::optional<llm_response> try_cache(const std::string& key) const;
    void store_cache(const std::string& key, const llm_response& response,
                     std::optional<std::chrono::seconds> ttl = std::nullopt);
};

// —— 基类默认实现 ——

inline llm_response llm_client::chat(
    const std::vector<llm_message>& messages,
    const llm_options& options)
{
    // 子类必须重写
    (void)messages;
    (void)options;
    return llm_response{};
}

inline void llm_client::chat_stream(
    const std::vector<llm_message>& messages,
    std::function<bool(const llm_stream_chunk&)> callback,
    const llm_options& options)
{
    // 子类必须重写
    (void)messages;
    (void)callback;
    (void)options;
}

inline std::vector<std::vector<float>> llm_client::embedding(
    const std::string& model,
    const std::vector<std::string>& input)
{
    (void)model;
    (void)input;
    return {};
}

inline nlohmann::json llm_client::extended_call(
    std::string_view method,
    const nlohmann::json& params)
{
    (void)params;
    // 默认实现不再抛异常，返回带 error 字段的 JSON 对象以保持向后兼容
    nlohmann::json err;
    err["success"] = false;
    err["error"] = std::string("extended_call: '") + std::string(method) +
                   "' not supported by " + name();
    err["method"] = method;
    return err;
}

inline std::vector<llm_model_info> llm_client::list_models() {
    return {};
}

inline std::string llm_client::make_cache_key(
    const std::string& model,
    const std::vector<llm_message>& messages,
    const llm_options& options) const
{
    nlohmann::json j;
    j["model"] = model;
    j["messages"] = nlohmann::json::array();
    for (const auto& msg : messages) {
        nlohmann::json mj;
        mj["role"] = msg.role;
        // 序列化消息内容: 优先 parts (多模态)，否则 content (纯文本)
        if (!msg.parts.empty()) {
            mj["parts"] = nlohmann::json::array();
            for (const auto& part : msg.parts) {
                nlohmann::json pj;
                pj["type"] = static_cast<int>(part.type);
                pj["text"] = part.text;
                if (!part.image_url.empty()) pj["image_url"] = part.image_url;
                if (!part.image_base64.empty()) pj["image_base64"] = part.image_base64;
                if (!part.audio_data.empty()) pj["audio_data"] = part.audio_data;
                mj["parts"].push_back(pj);
            }
        } else {
            mj["content"] = msg.content;
        }
        j["messages"].push_back(mj);
    }
    j["temperature"] = options.temperature;
    j["max_tokens"] = options.max_tokens;
    j["top_p"] = options.top_p;
    j["stream"] = options.stream;
    return std::to_string(std::hash<std::string>{}(j.dump()));
}

inline std::optional<llm_response> llm_client::try_cache(const std::string& key) const
{
    if (!m_cache) return std::nullopt;
    llm_response resp;
    if (m_cache->get(key, resp)) return resp;
    return std::nullopt;
}

inline void llm_client::store_cache(const std::string& key, const llm_response& response,
                                     std::optional<std::chrono::seconds> ttl)
{
    if (!m_cache) return;
    m_cache->put(key, response, ttl);
}

} // namespace llm
} // namespace AI

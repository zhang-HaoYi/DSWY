#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <functional>
#include <nlohmann/json.hpp>

namespace AI {
namespace llm {

using json = nlohmann::json;

// ========== 角色枚举 ==========

enum class llm_role {
    system,
    user,
    assistant,
    tool,
    developer
};

inline std::string to_string(llm_role role) {
    switch (role) {
    case llm_role::system:    return "system";
    case llm_role::user:      return "user";
    case llm_role::assistant: return "assistant";
    case llm_role::tool:      return "tool";
    case llm_role::developer: return "developer";
    default:                  return "user";
    }
}

inline llm_role role_from_string(const std::string& str) {
    if (str == "system")    return llm_role::system;
    if (str == "user")      return llm_role::user;
    if (str == "assistant") return llm_role::assistant;
    if (str == "tool")      return llm_role::tool;
    if (str == "developer") return llm_role::developer;
    return llm_role::user;
}

// ========== 内容块（多模态 / Vision / Tool） ==========

struct llm_content_part {
    enum class type_t {
        text,
        image_url,
        image_base64,
        audio_input,
        tool_result
    };

    type_t type;
    std::string text;
    std::string image_url;
    std::string image_base64;
    std::string audio_data;       // base64 编码的音频
    std::string audio_format;     // "wav"|"mp3"|"pcm16"
    std::string media_type;       // "image/jpeg" 等
    std::string tool_call_id;     // tool_result 使用

    static llm_content_part make_text(const std::string& t) {
        llm_content_part p;
        p.type = type_t::text;
        p.text = t;
        return p;
    }

    static llm_content_part make_image_url(const std::string& url) {
        llm_content_part p;
        p.type = type_t::image_url;
        p.image_url = url;
        return p;
    }

    static llm_content_part make_image_base64(const std::string& data, const std::string& mime) {
        llm_content_part p;
        p.type = type_t::image_base64;
        p.image_base64 = data;
        p.media_type = mime;
        return p;
    }

    static llm_content_part make_audio_input(const std::string& data, const std::string& fmt = "wav") {
        llm_content_part p;
        p.type = type_t::audio_input;
        p.audio_data = data;
        p.audio_format = fmt;
        return p;
    }

    static llm_content_part make_tool_result(const std::string& id, const std::string& result) {
        llm_content_part p;
        p.type = type_t::tool_result;
        p.tool_call_id = id;
        p.text = result;
        return p;
    }
};

// ========== 消息 ==========

struct llm_message {
    llm_role role;
    std::string content;
    std::vector<llm_content_part> parts;
    std::string tool_call_id;

    llm_message() : role(llm_role::user) {}

    llm_message(llm_role r, const std::string& c) : role(r), content(c) {}

    static llm_message system(const std::string& text) {
        return llm_message(llm_role::system, text);
    }

    static llm_message user(const std::string& text) {
        return llm_message(llm_role::user, text);
    }

    static llm_message assistant(const std::string& text) {
        return llm_message(llm_role::assistant, text);
    }

    static llm_message tool(const std::string& call_id, const std::string& result) {
        llm_message m;
        m.role = llm_role::tool;
        m.tool_call_id = call_id;
        m.content = result;
        return m;
    }

    bool has_multimodal() const { return !parts.empty(); }
};

// ========== 工具定义（Function Calling） ==========

struct llm_tool {
    std::string type = "function";

    struct function_t {
        std::string name;
        std::string description;
        json parameters;
    } function;
};

// ========== 工具调用结果 ==========

struct llm_tool_call {
    std::string id;
    std::string type = "function";

    struct function_t {
        std::string name;
        std::string arguments;
    } function;
};

// ========== 请求选项 ==========

struct llm_options {
    std::string model;
    float temperature = 1.0f;
    int max_tokens = 4096;
    float top_p = 1.0f;
    std::vector<std::string> stop;
    bool stream = false;
    std::vector<llm_tool> tools;
    std::string tool_choice = "auto";
    float frequency_penalty = 0.0f;
    float presence_penalty = 0.0f;
    std::string response_format;
    int top_k = 0;
    // ⭐ 新增: 思考链 (reasoning/thinking)
    int reasoning_budget = 0;        // 思考链 token 预算, 0=关闭
    bool include_reasoning = false;  // 响应中包含思考内容
    // ⭐ 新增: 多模态输出
    std::vector<std::string> modalities; // ["text"] | ["text","audio"]
};

// ========== 统一响应 ==========

struct llm_response {
    std::string id;
    std::string model;
    std::string content;
    std::string reasoning_content;          // 思考链内容
    std::vector<llm_tool_call> tool_calls;
    std::string finish_reason;
    std::string error;                      // 错误消息 (非空表示出错)
    bool done = false;                      // 是否完成
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    bool has_tool_calls() const { return !tool_calls.empty(); }
};

// ========== 流式块 ==========

struct llm_stream_chunk {
    std::string id;
    std::string model;
    std::string delta_content;
    std::string delta_reasoning_content;
    std::string delta_role;
    std::vector<llm_tool_call> delta_tool_calls;
    std::string finish_reason;
    bool done = false;
    std::string error;
    // 用法统计 (最后一条 chunk 填充)
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    // 音频相关
    std::string audio_data;
    std::string audio_id;
    std::string final_text_preview;
};

// ========== SSE 解析辅助 ==========

inline std::string parse_sse_data_line(const std::string& line) {
    const std::string prefix = "data: ";
    if (line.substr(0, prefix.size()) == prefix) {
        return line.substr(prefix.size());
    }
    return "";
}

// ========== MiMo 特有类型 ==========

namespace mimo {

enum class audio_format {
    wav,
    mp3,
    pcm,
    pcm16
};

inline std::string to_string(audio_format fmt) {
    switch (fmt) {
    case audio_format::wav:   return "wav";
    case audio_format::mp3:   return "mp3";
    case audio_format::pcm:   return "pcm";
    case audio_format::pcm16: return "pcm16";
    default:                  return "wav";
    }
}

inline audio_format audio_format_from_string(const std::string& str) {
    if (str == "wav")   return audio_format::wav;
    if (str == "mp3")   return audio_format::mp3;
    if (str == "pcm")   return audio_format::pcm;
    if (str == "pcm16") return audio_format::pcm16;
    return audio_format::wav;
}

enum class thinking_type {
    enabled,
    disabled
};

inline std::string to_string(thinking_type t) {
    return t == thinking_type::enabled ? "enabled" : "disabled";
}

struct audio_config {
    audio_format format = audio_format::wav;
    std::string voice;
    bool optimize_text_preview = false;
};

struct web_search_annotation {
    std::string url;
    std::string title;
    std::string summary;
    std::string site_name;
    std::string logo_url;
    std::string publish_time;
    std::string type;

    static web_search_annotation from_json(const json& j) {
        web_search_annotation a;
        a.url = j.value("url", "");
        a.title = j.value("title", "");
        a.summary = j.value("summary", "");
        a.site_name = j.value("site_name", "");
        a.logo_url = j.value("logo_url", "");
        a.publish_time = j.value("publish_time", "");
        a.type = j.value("type", "");
        return a;
    }
};

struct audio_response {
    std::string id;
    std::string data;
    std::string transcript;
    double expires_at = 0.0;
};

struct usage_details {
    int prompt_tokens = 0;
    int completion_tokens = 0;
    int total_tokens = 0;
    int reasoning_tokens = 0;
    int cached_tokens = 0;
    int audio_tokens = 0;
    int image_tokens = 0;
    int video_tokens = 0;
    int web_search_tool_usage = 0;
    int web_search_page_usage = 0;
};

} // namespace mimo

// ========== MiMo 扩展选项 ==========

struct mimo_options {
    mimo::thinking_type thinking = mimo::thinking_type::enabled;
    mimo::audio_config audio;
    bool enable_web_search = false;
    int max_completion_tokens = 0;
};

// ========== MiMo 扩展响应 (已弃用, 迁移到 llm_response + extended_call) ==========

struct [[deprecated("Use llm_response + extended_call('tts',...) / extended_call('chat_thinking',...) instead")]] mimo_response {
    std::string reasoning_content;
    mimo::audio_response audio;
    std::string final_text_preview;
    std::vector<mimo::web_search_annotation> annotations;
    std::string error_message;
    mimo::usage_details usage_details;
};

// 兼容转换: mimo_response → 从 llm_response 提取
inline void to_json(json& j, const llm_response& r) {
    j = json{
        {"id", r.id},
        {"model", r.model},
        {"content", r.content},
        {"reasoning_content", r.reasoning_content},
        {"finish_reason", r.finish_reason},
        {"prompt_tokens", r.prompt_tokens},
        {"completion_tokens", r.completion_tokens},
        {"total_tokens", r.total_tokens}
    };
    if (!r.tool_calls.empty()) {
        j["tool_calls"] = json::array();
        for (const auto& tc : r.tool_calls) {
            j["tool_calls"].push_back({
                {"id", tc.id},
                {"type", tc.type},
                {"function", {{"name", tc.function.name}, {"arguments", tc.function.arguments}}}
            });
        }
    }
}

// ========== 模型信息 ==========

struct llm_model_info {
    std::string id;            // 模型 ID (如 "gpt-4o", "qwen2.5-7b")
    std::string name;          // 显示名
    std::string owned_by;      // 提供商
    int64_t size_bytes = 0;    // 模型大小 (本地模型, 字节)
    bool loaded = false;       // 是否已加载 (LM Studio)
    int context_length = 0;    // 上下文长度
    json extra;                // 后端特有字段

    // 从 OpenAI /v1/models 响应解析
    static llm_model_info from_openai_json(const json& j) {
        llm_model_info m;
        m.id = j.value("id", "");
        m.owned_by = j.value("owned_by", "");
        m.name = j.value("id", "");
        if (j.contains("extra") && j["extra"].is_object()) {
            m.extra = j["extra"];
        }
        return m;
    }

    // 从 LM Studio /v1/models 响应解析
    static llm_model_info from_lmstudio_json(const json& j) {
        llm_model_info m;
        m.id = j.value("id", "");
        m.owned_by = j.value("owned_by", "lmstudio");
        m.name = j.value("id", "");
        m.loaded = j.value("state", "") == "loaded";
        if (j.contains("meta") && j["meta"].is_object()) {
            if (j["meta"].contains("size_bytes")) {
                m.size_bytes = j["meta"]["size_bytes"].get<int64_t>();
            }
            if (j["meta"].contains("context_length")) {
                m.context_length = j["meta"]["context_length"].get<int>();
            }
        }
        return m;
    }

    // 从 Anthropic 响应解析 (Anthropic 无 models API, 返回空)
    static llm_model_info from_anthropic_json(const json& j) {
        llm_model_info m;
        m.id = j.value("id", "");
        m.owned_by = "anthropic";
        m.name = j.value("display_name", j.value("id", ""));
        return m;
    }
};

} // namespace llm
} // namespace AI

#pragma once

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
    tool
};

inline std::string to_string(llm_role role) {
    switch (role) {
    case llm_role::system:    return "system";
    case llm_role::user:      return "user";
    case llm_role::assistant: return "assistant";
    case llm_role::tool:      return "tool";
    default:                  return "user";
    }
}

inline llm_role role_from_string(const std::string& str) {
    if (str == "system")    return llm_role::system;
    if (str == "user")      return llm_role::user;
    if (str == "assistant") return llm_role::assistant;
    if (str == "tool")      return llm_role::tool;
    return llm_role::user;
}

// ========== 内容块（多模态 / Vision / Tool） ==========

struct llm_content_part {
    enum class type_t {
        text,
        image_url,
        image_base64,
        tool_result
    };

    type_t type;
    std::string text;
    std::string image_url;
    std::string image_base64;
    std::string media_type;    // "image/jpeg" 等
    std::string tool_call_id;  // tool_result 使用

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
};

// ========== 统一响应 ==========

struct llm_response {
    std::string id;
    std::string model;
    std::string content;
    std::vector<llm_tool_call> tool_calls;
    std::string finish_reason;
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
    std::vector<llm_tool_call> delta_tool_calls;
    std::string finish_reason;
    bool done = false;
};

// ========== SSE 解析辅助 ==========

inline std::string parse_sse_data_line(const std::string& line) {
    const std::string prefix = "data: ";
    if (line.substr(0, prefix.size()) == prefix) {
        return line.substr(prefix.size());
    }
    return "";
}

} // namespace llm
} // namespace AI

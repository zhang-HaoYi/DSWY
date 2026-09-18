#pragma once
// ============================================================================
// @file llm_chat_service.h
// @brief 灵枢 · LLM 对话服务
// ============================================================================

#include "ling_shu/api.h"
#include "chat_storage.h"
#include "AI/client/client.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ling_shu {

class llm_chat_service final : public chat_service {
public:
    static std::shared_ptr<llm_chat_service> create();
    static std::shared_ptr<llm_chat_service> create(const std::string& backend);

    // ---- chat_service 接口 ----
    std::vector<chat_session_info> list_sessions() override;
    std::string default_model() override;
    std::optional<chat_message_info> send_message(std::uint64_t session_id,
                                                  const std::string& content) override;

    // 流式发送：通过 cbs 分发思考/正文增量，返回值与 send_message 语义一致
    //（最终完整回复；出错时返回错误消息气泡）。enable_thinking 控制是否
    // 请求思考链（reasoning_budget>0 → 各后端映射为对应思考参数）。
    std::optional<chat_message_info> send_message_stream(std::uint64_t session_id,
                                                         const std::string& content,
                                                         bool enable_thinking,
                                                         const stream_callbacks& cbs) override;
    chat_session_info create_session() override;
    std::vector<std::string> list_models() override;
    void set_model(const std::string& model_name) override;
    std::string current_backend() override;
    bool set_api_config(const std::string& base_url, const std::string& api_key) override;

    // ---- 动态切换 API（用户在弹窗配置后调用）----
    bool reconfigure(const std::string& base_url, const std::string& api_key);

    // ---- API 配置持久化 ----
    static void save_api_config(const std::string& url, const std::string& key);
    static bool load_api_config(std::string& url, std::string& key);

private:
    llm_chat_service() = default;
    bool init(const std::string& backend);
    // 惰性构建后端：client 未构建或模型与上次构建不一致时重建
    // （设计约定：动态切换模型不立即重建，仅在用户点击发送时按需重建）
    bool ensure_client();
    void rebuild_llm_history(std::uint64_t session_id);
    static std::string make_time_label();
    void save_chat_file(std::uint64_t session_id, const chat_message_info& msg);

    std::shared_ptr<AI::llm::llm_client> client_;
    AI::llm::llm_config config_;
    std::string current_model_;   // 用户期望使用的模型
    std::string built_model_;     // 当前 client_ 实际构建时使用的模型
    chat_storage storage_;
    std::unordered_map<std::uint64_t, std::vector<AI::llm::llm_message>> llm_histories_;

    // 对话文件：session_id → 文件路径（首次消息时创建，后续追加）
    std::unordered_map<std::uint64_t, std::string> chat_file_paths_;

    // 发送互斥：发送已异步化（后台线程池调用），防止并发 send_message
    // 同时读写 storage_ / llm_histories_ 造成数据竞争
    std::mutex send_mutex_;
};

} // namespace ling_shu

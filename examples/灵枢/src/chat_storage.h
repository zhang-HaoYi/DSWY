#pragma once
// ============================================================================
// @file chat_storage.h
// @brief 灵枢 · 对话持久化存储
// ----------------------------------------------------------------------------
// JSON 文件驱动的会话列表与消息历史持久化层。
// 文件格式：res/chat_history.json
// ============================================================================

#include "ling_shu/api.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ling_shu {

class chat_storage {
public:
    explicit chat_storage(const std::string& file_path = "res/chat_history.json");

    // 从 JSON 文件加载会话与消息；文件不存在或解析失败返回 false
    bool load();

    // 将当前会话与消息写回 JSON 文件
    bool save() const;

    // 追加一条消息到指定会话并自动保存
    bool save_message(std::uint64_t session_id, const chat_message_info& msg);

    // 保存/更新一个会话条目并自动保存
    bool save_session(const chat_session_info& session);

    // ---- 只读访问 ----
    const std::vector<chat_session_info>& sessions() const { return sessions_; }
    const std::vector<chat_message_info>& messages(std::uint64_t session_id) const;

    // ---- 可变访问（供调用方批量修改后手动 save） ----
    std::vector<chat_session_info>& sessions_mutable() { return sessions_; }
    std::vector<chat_message_info>& messages_mutable(std::uint64_t session_id);

    // 下一个可用的会话 ID（已持久化的最大 ID + 1）
    std::uint64_t next_session_id() const { return next_id_; }

private:
    std::string file_path_;
    std::vector<chat_session_info> sessions_;
    std::unordered_map<std::uint64_t, std::vector<chat_message_info>> messages_;
    std::uint64_t next_id_ = 1;

    // 空向量，供 messages() 在找不到会话时返回
    static const std::vector<chat_message_info> empty_messages_;
};

} // namespace ling_shu

// ============================================================================
// @file chat_storage.cpp
// @brief 灵枢 · 对话持久化存储 —— 实现
// ============================================================================

#include "chat_storage.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace ling_shu {

using json = nlohmann::json;

const std::vector<chat_message_info> chat_storage::empty_messages_ = {};

chat_storage::chat_storage(const std::string& file_path)
    : file_path_(file_path) {}

// ---- 辅助：生成当前时间标签（HH:MM 格式） ----
static std::string make_time_label() {
    auto now  = std::chrono::system_clock::now();
    auto t    = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%H:%M");
    return oss.str();
}

// ---- 辅助：判断分组标签 ----
static std::string make_group_label() {
    return "今天"; // 简化实现：新创建的会话默认归入"今天"
}

// ---- JSON 序列化辅助 ----

static json session_to_json(const chat_session_info& s) {
    return json{
        {"id", s.id},
        {"title", s.title},
        {"subtitle", s.subtitle},
        {"time_label", s.time_label},
        {"group_label", s.group_label}
    };
}

static json message_to_json(const chat_message_info& m) {
    return json{
        {"from_user", m.from_user},
        {"sender", m.sender},
        {"content", m.content},
        {"time_label", m.time_label}
    };
}

static chat_session_info session_from_json(const json& j) {
    chat_session_info s;
    s.id          = j.value("id", std::uint64_t{0});
    s.title       = j.value("title", "");
    s.subtitle    = j.value("subtitle", "");
    s.time_label  = j.value("time_label", "");
    s.group_label = j.value("group_label", "");
    return s;
}

static chat_message_info message_from_json(const json& j) {
    chat_message_info m;
    m.from_user  = j.value("from_user", false);
    m.sender     = j.value("sender", "");
    m.content    = j.value("content", "");
    m.time_label = j.value("time_label", "");
    return m;
}

// ---- load ----

bool chat_storage::load() {
    try {
        if (!std::filesystem::exists(file_path_)) {
            // 文件不存在 → 空状态，不算失败
            return true;
        }

        std::ifstream file(file_path_);
        if (!file.is_open()) return false;

        json root = json::parse(file);
        sessions_.clear();
        messages_.clear();
        next_id_ = 1;

        if (root.contains("sessions") && root["sessions"].is_array()) {
            for (const auto& sj : root["sessions"]) {
                auto session = session_from_json(sj);
                sessions_.push_back(session);

                // 跟踪最大 ID
                if (session.id >= next_id_) {
                    next_id_ = session.id + 1;
                }

                // 加载该会话的消息
                if (sj.contains("messages") && sj["messages"].is_array()) {
                    std::vector<chat_message_info> msgs;
                    msgs.reserve(sj["messages"].size());
                    for (const auto& mj : sj["messages"]) {
                        msgs.push_back(message_from_json(mj));
                    }
                    messages_[session.id] = std::move(msgs);
                }
            }
        }

        return true;
    } catch (...) {
        return false;
    }
}

// ---- save ----

bool chat_storage::save() const {
    try {
        json root;
        json sessions_arr = json::array();

        for (const auto& s : sessions_) {
            json sj = session_to_json(s);

            // 附带该会话的消息
            auto it = messages_.find(s.id);
            if (it != messages_.end()) {
                json msgs_arr = json::array();
                for (const auto& m : it->second) {
                    msgs_arr.push_back(message_to_json(m));
                }
                sj["messages"] = std::move(msgs_arr);
            } else {
                sj["messages"] = json::array();
            }

            sessions_arr.push_back(std::move(sj));
        }

        root["sessions"] = std::move(sessions_arr);

        // 确保目录存在
        auto parent = std::filesystem::path(file_path_).parent_path();
        if (!parent.empty() && !std::filesystem::exists(parent)) {
            std::filesystem::create_directories(parent);
        }

        std::ofstream file(file_path_, std::ios::trunc);
        if (!file.is_open()) return false;

        file << root.dump(4); // 4 空格缩进，便于调试
        file.flush();
        return file.good();
    } catch (...) {
        return false;
    }
}

// ---- save_message ----

bool chat_storage::save_message(std::uint64_t session_id, const chat_message_info& msg) {
    messages_[session_id].push_back(msg);
    return save();
}

// ---- save_session ----

bool chat_storage::save_session(const chat_session_info& session) {
    // 查找是否已存在该 ID 的会话
    for (auto& s : sessions_) {
        if (s.id == session.id) {
            s = session;
            return save();
        }
    }
    // 不存在则追加
    sessions_.push_back(session);
    if (session.id >= next_id_) {
        next_id_ = session.id + 1;
    }
    return save();
}

// ---- messages (const) ----

const std::vector<chat_message_info>& chat_storage::messages(std::uint64_t session_id) const {
    auto it = messages_.find(session_id);
    if (it != messages_.end()) {
        return it->second;
    }
    return empty_messages_;
}

// ---- messages_mutable ----

std::vector<chat_message_info>& chat_storage::messages_mutable(std::uint64_t session_id) {
    return messages_[session_id];
}

} // namespace ling_shu

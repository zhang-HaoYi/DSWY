/**
 * @file auth_session.cpp
 * @brief 会话索引 / 固定窗口限流 / 审计 JSONL 实现
 *
 * 审计追加写：用 std::ofstream(app) 直接追加（file 模块没有 append 语义；
 * 追加写不需要原子 rename —— 每行一条，崩溃最多丢最后半行，不影响已落盘记录）。
 * 所有 fs 操作包 try/catch，异常降级为告警（C7：审计写失败不阻断请求）。
 */

#include "auth_session.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "auth_util.hpp"       // now_epoch_seconds / format_epoch / json_escape
#include "message/print.hpp"   // LOG_WARN（运行期，非退出路径）
#include "password_hash.hpp"   // random_secret（uid CSPRNG 派生，C13）
#include "path_text.hpp"       // path_from_utf8 / to_utf8（禁裸 .string()）

namespace gateway {

// ==================== session_store ====================

std::string session_store::create(const std::string& username, const std::string& token,
                                  long long ttl_seconds) {
    if (username.empty() || token.empty()) {
        return std::string();
    }
    // 32 字符随机会话 id（不是用户名 —— C6）；熵源统一走 uid（C13）
    const std::string session_id = random_secret(32);
    if (session_id.size() != 32) {
        return std::string();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    // 修复轮 5：登录时顺手清扫过期会话（惰性清理，不起后台线程）
    const long long now = now_epoch_seconds();
    purge_expired_locked(now);

    entry e;
    e.username = username;
    e.token = token;
    e.expires_at = ttl_seconds > 0 ? now + ttl_seconds : 0;
    sessions_[session_id] = std::move(e);
    return session_id;
}

bool session_store::lookup(const std::string& session_id, std::string& username,
                           std::string& token) const {
    if (session_id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = sessions_.find(session_id);
    if (it == sessions_.end()) {
        return false;
    }
    // 修复轮 5：服务端 TTL —— 过期即视为不存在，并就地删除（不再只靠浏览器 Max-Age）
    const long long now = now_epoch_seconds();
    if (it->second.expires_at > 0 && now >= it->second.expires_at) {
        sessions_.erase(it);
        return false;
    }
    username = it->second.username;
    token = it->second.token;
    return true;
}

void session_store::purge_expired_locked(long long now) const {
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        if (it->second.expires_at > 0 && now >= it->second.expires_at) {
            it = sessions_.erase(it);
        } else {
            ++it;
        }
    }
}

bool session_store::erase(const std::string& session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.erase(session_id) > 0;
}

void session_store::erase_user(const std::string& username) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        if (it->second.username == username) {
            it = sessions_.erase(it);
        } else {
            ++it;
        }
    }
}

std::size_t session_store::size() const {
    std::lock_guard<std::mutex> lock(mutex_);
    // 修复轮 5：诊断读数前先清扫过期会话，避免「只增不减」的观测假象
    purge_expired_locked(now_epoch_seconds());
    return sessions_.size();
}

// ==================== rate_limiter（固定窗口） ====================

bool rate_limiter::allow(const std::string& token, int quota_per_minute, int& used) {
    used = 0;
    if (quota_per_minute <= 0) {
        return true;  // 配额 <=0 视为不限流（配置层已保证 >0，这里兜底）
    }
    if (token.empty()) {
        return true;  // 无 token 不计数（鉴权阶段已拦）
    }
    const long long minute = now_epoch_seconds() / 60;
    std::lock_guard<std::mutex> lock(mutex_);
    window& w = counters_[token];
    if (w.minute != minute) {
        w.minute = minute;
        w.count = 0;
    }
    ++w.count;
    used = w.count;
    return w.count <= quota_per_minute;
}

void rate_limiter::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    counters_.clear();
}

// ==================== audit_log ====================

void audit_log::set_path(const std::string& path_utf8) {
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path_utf8;
}

std::string audit_log::path() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return path_;
}

bool audit_log::append(const std::string& username, const std::string& token,
                       const std::string& ip, const std::string& action,
                       const std::string& result, const std::string& route,
                       const std::string& detail) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (path_.empty()) {
        return false;
    }
    try {
        const std::filesystem::path p = path_from_utf8(path_);
        if (p.empty()) {
            return false;
        }
        // 父目录缺失时补建（首启场景）；失败不致命
        std::error_code ec;
        const auto parent = p.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ec);
        }

        // 一行一条 JSON：ts / user / token(掩码) / ip / action / result / route / detail
        std::string line;
        line.reserve(256);
        line += "{\"ts\":\"";
        line += json_escape(format_epoch(now_epoch_seconds()));
        line += "\",\"user\":\"";
        line += json_escape(username);
        line += "\",\"token\":\"";
        line += json_escape(token_mask(token));   // 掩码（质量门 7）
        line += "\",\"ip\":\"";
        line += json_escape(ip);
        line += "\",\"action\":\"";
        line += json_escape(action);
        line += "\",\"result\":\"";
        line += json_escape(result);
        line += "\",\"route\":\"";
        line += json_escape(route);
        line += "\",\"detail\":\"";
        line += json_escape(detail);
        line += "\"}\n";

        std::ofstream out(p, std::ios::binary | std::ios::app);
        if (!out.is_open()) {
            LOG_WARN("鉴权: 审计文件无法打开（{}），本条审计丢弃", path_);
            return false;
        }
        out.write(line.data(), static_cast<std::streamsize>(line.size()));
        if (!out.good()) {
            LOG_WARN("鉴权: 审计写入失败（{}），本条审计丢弃", path_);
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        LOG_WARN("鉴权: 审计写入异常（{}）", e.what());
        return false;
    } catch (...) {
        LOG_WARN("鉴权: 审计写入异常（未知）");
        return false;
    }
}

} // namespace gateway

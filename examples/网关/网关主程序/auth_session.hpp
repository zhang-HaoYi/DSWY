/**
 * @file auth_session.hpp
 * @brief Cookie 会话索引（随机会话 id → 用户名 → token）+ 固定窗口限流 + 审计 JSONL
 *
 * C6 硬性：cookie 值是**随机会话 id**，服务端内存映射 会话id → 用户名 → token；
 * **绝不**把用户名当 cookie。会话只是索引，最终鉴权以台账里的 token 为准。
 *
 * 本模块三个组件：
 *   1) session_store —— cookie 会话索引（内存，进程退出即失效）；
 *   2) rate_limiter  —— 固定窗口限流（每 token 每分钟 quota 次，超配额 → 429）；
 *   3) audit_log     —— 审计 JSONL 追加写（时间/用户名/掩码 token/IP/动作/结果）。
 *
 * 所有 fs 操作包 try/catch（审计写失败只告警，绝不影响请求处理）。
 */
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

#include "auth_types.hpp"

namespace gateway {

/**
 * @brief cookie 会话索引（线程安全）
 *
 * 会话条目只存「会话 id → 用户名 + 台账 token」。鉴权时用会话里的 token 回查台账，
 * 台账里 token 被吊销/过期则两条轨同时失效（C6 质量门）。
 *
 * 服务端 TTL（修复轮 5）：每条会话带 expires_at（创建时 = now + ttl_seconds），
 * 过期后 lookup 视为不存在并就地删除；create / lookup / size 顺手清扫全部过期会话
 * （惰性清理，不起后台线程）。此前只有浏览器侧 Max-Age，服务端索引只增不减。
 */
class session_store {
public:
    session_store() = default;
    session_store(const session_store&) = delete;
    session_store& operator=(const session_store&) = delete;

    /**
     * @brief 创建会话：返回新会话 id（随机；失败返回空串）
     * @param ttl_seconds 服务端会话有效期（秒；<=0 表示不过期）
     */
    std::string create(const std::string& username, const std::string& token,
                       long long ttl_seconds);

    /// 按会话 id 取（用户名 + token）；不存在或已过期返回 false（过期条目就地删除）
    bool lookup(const std::string& session_id, std::string& username, std::string& token) const;

    /// 删除单个会话（登出）
    bool erase(const std::string& session_id);

    /// 删除某用户名的全部会话（吊销 token 时同步清理，保证双轨同时失效）
    void erase_user(const std::string& username);

    /// 当前**未过期**会话数（诊断/管理面用；顺带清扫过期条目）
    std::size_t size() const;

private:
    struct entry {
        std::string username;
        std::string token;
        long long expires_at = 0;  ///< epoch 秒；<=0 = 不过期
    };

    /// 清扫全部过期会话（调用方必须已持 mutex_；sessions_ 为 mutable，故可 const）
    void purge_expired_locked(long long now) const;

    mutable std::mutex mutex_;
    /// mutable：size() 为 const 诊断接口，但需要顺带清扫过期条目（惰性清理）
    mutable std::unordered_map<std::string, entry> sessions_;
};

/**
 * @brief 固定窗口限流（每 token 每分钟 quota 次）
 *
 * 窗口 = 当前 epoch 分钟（now/60）。同一 token 同一分钟内计数，超过 quota 返回 false。
 * 内存态，进程重启清零（方案未要求持久化限流计数）。
 */
class rate_limiter {
public:
    rate_limiter() = default;
    rate_limiter(const rate_limiter&) = delete;
    rate_limiter& operator=(const rate_limiter&) = delete;

    /**
     * @brief 计一次并判定是否超配额
     * @param token 台账 token（键；内部不打印明文）
     * @param quota_per_minute 配额（<=0 视为不限流）
     * @param used 输出：本窗口已用次数（含本次）
     * @return true 允许（未超）；false 超配额（应回 429）
     */
    bool allow(const std::string& token, int quota_per_minute, int& used);

    /// 清空全部计数（测试/管理面用）
    void reset();

private:
    struct window {
        long long minute = 0;
        int count = 0;
    };
    mutable std::mutex mutex_;
    std::unordered_map<std::string, window> counters_;
};

/**
 * @brief 审计 JSONL 追加写
 *
 * 每行一个 JSON 对象，字段：ts / user / token(掩码) / ip / action / result / route / detail。
 * token **必须**经 token_mask() 掩码（T4 质量门 7）。
 * 写失败只 LOG_WARN 告警，绝不让异常影响请求处理（C7）。
 */
class audit_log {
public:
    audit_log() = default;
    audit_log(const audit_log&) = delete;
    audit_log& operator=(const audit_log&) = delete;

    /// 绑定审计文件路径（UTF-8）；不创建文件，首次写入时才追加
    void set_path(const std::string& path_utf8);

    /// 当前审计路径
    std::string path() const;

    /**
     * @brief 追加一条审计记录（自动掩码 token）
     * @return 写入成功 true；失败 false（已告警）
     */
    bool append(const std::string& username, const std::string& token,
                const std::string& ip, const std::string& action,
                const std::string& result, const std::string& route,
                const std::string& detail);

private:
    mutable std::mutex mutex_;
    std::string path_;
};

} // namespace gateway

/**
 * @file ledger.hpp
 * @brief JSON token 台账（读写 + 原子落盘 + 损坏降级）
 *
 * 台账结构（cfg.ledger_path）：
 *   { "version": 1, "entries": [ { 用户名/角色/密码四元组/token/签发/过期/状态/配额 } ] }
 *
 * 硬性约定：
 *   - **原子写**：先写 <path>.tmp 再 rename（崩溃不留半截台账）；
 *   - 所有 fs 操作包 try/catch，异常降级为「台账不可用」，绝不逃逸到请求线程（C7）；
 *   - 台账损坏（非法 JSON / 根非对象 / entries 非数组）→ 标记 degraded + 告警，
 *     网关照常启动，受保护路由回明确 5xx（T4 质量门 13）；
 *   - C12：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 同 TU。
 *   - 路径一律走 path_text.hpp 的 UTF-8 通道，禁裸 .string()。
 */
#pragma once

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "auth_types.hpp"

namespace gateway {

/// 台账加载结果
enum class ledger_load_status {
    ok = 0,        ///< 文件不存在（全新）或读取解析成功
    missing,       ///< 文件不存在 → 空台账（正常首启）
    corrupted,     ///< 文件存在但无法读取/解析 → degraded
    io_error       ///< 目录/权限问题 → degraded
};

/**
 * @brief JSON 台账（进程内单例语义由调用方持有；内部加锁，可被请求线程并发访问）
 *
 * 线程安全：所有 public 方法内部持 mutex；返回的条目是**副本**，避免外部持有引用。
 */
class token_ledger {
public:
    token_ledger() = default;
    token_ledger(const token_ledger&) = delete;
    token_ledger& operator=(const token_ledger&) = delete;

    /**
     * @brief 从文件加载（不存在视为空台账并记为 missing）
     * @param path_utf8 台账路径（UTF-8）
     * @param warning 输出：降级原因（调用方按角色选择输出通道）
     * @return 加载状态；corrupted/io_error 时 degraded() 为真
     */
    ledger_load_status load(const std::string& path_utf8, std::string& warning);

    /// 是否处于降级（损坏/不可读）状态 —— 受保护路由据此回 503
    bool degraded() const;
    std::string degraded_reason() const;

    /// 台账路径（UTF-8）
    std::string path() const;

    /// 全部条目副本（审计/管理面列表用）
    std::vector<ledger_entry> snapshot() const;

    /// 按 token 精确查找（返回副本；用 sk_token_equal 常量时间比较）
    bool find_by_token(const std::string& token, ledger_entry& out) const;

    /// 按用户名查找条目（登录校验密码用）：
    /// 优先返回 active 且未过期的条目；一个都没有时回退为首个同名条目（不改变存在性判定）
    bool find_by_username(const std::string& username, ledger_entry& out) const;

    /// 全部同名条目副本（按台账顺序）。登录需逐个校验密码：同名可以有多条 active
    /// （admin 追加签发 / 吊销后重签），只认其中一条会让「后签发/先签发的密码」失效。
    std::vector<ledger_entry> find_all_by_username(const std::string& username) const;

    /// 用户名是否已存在
    bool username_exists(const std::string& username) const;

    /// 是否存在角色为 admin、状态 active **且未过期** 的条目（首启 admin bootstrap 判定）
    bool has_active_admin() const;

    /// 追加条目并落盘（重名用户名由调用方先行判定）
    bool add_entry(const ledger_entry& entry, std::string& error);

    /// 按 token 吊销（置 revoked + revoked_at）并落盘
    bool revoke_token(const std::string& token, std::string& error);

    /// 按 token 更新配额并落盘
    bool set_quota(const std::string& token, int quota_per_minute, std::string& error);

    /// 把台账写回磁盘（原子写）；失败返回 false 并填 error
    bool save(std::string& error);

private:
    /// 原子落盘（调用方必须已持 mutex_）
    bool save_locked(std::string& error);

    mutable std::mutex mutex_;
    std::vector<ledger_entry> entries_;
    std::string path_;
    ledger_load_status status_ = ledger_load_status::missing;
    std::string degraded_reason_;
};

} // namespace gateway

#pragma once

#include "../config.hpp"
#include <string>
#include <cstdint>
#include <cstddef>
#include <set>
#include <unordered_map>
#include <mutex>
#include <ostream>

namespace uid {

struct uid_basic {
    long long uid;
    std::string uuid;
    int num = 0;
};

class MYLIB_API uid_manager {
public:
    static uid_manager& getInstance();
    
    uid_basic* get_uid(std::string uuid);
    void delete_uid(uid_basic* uid);
    
    ~uid_manager();

private:
    uid_manager() = default;
    uid_manager(const uid_manager&) = delete;
    uid_manager& operator=(const uid_manager&) = delete;
    
    bool running = true;
    long long quantity = 0;
    std::set<long long> free_uids;
    std::unordered_map<std::string, uid_basic*> uids;
    std::mutex mtx;
};

class MYLIB_API UID {
public:
    explicit UID(std::string uuid);
    UID(const UID& other);
    UID();
    ~UID();
    
    void generate();
    void set(std::string uuid);
    
    long long get_uid() const;
    std::string get_uuid() const;
    std::string to_string() const;
    
    bool operator==(const UID& other) const;
    bool operator<(const UID& other) const;
    bool operator==(const std::string& str) const;
    
    void operator=(const std::string uuid);
    void operator=(const UID& other);
    
    friend std::ostream& operator<<(std::ostream& os, const UID& uid);

private:
    uid_basic* basic_uid = nullptr;
};

// ==================== sk-32 安全随机 token ====================

// token 规格（C4，父裁定 2026-11-24 定案）：字符串呈 "sk-" 开头、总长 35，大小写敏感，
// 全程不做归一化。布局："sk-"（下标 0..2）固定前缀 + 下标 3..34 共 32 个 0x21-0x7E
// 可打印字符的 CSPRNG 随机体（含大小写与特殊字符，全区间均匀取样）。
// 历史歧义（一行备查）：原稿「总长 34」为父会话算术笔误（3+32=35），初版按 34 落地
//     为 31 位随机体，父裁定后更正为总长 35、恰好 32 位随机体；
//     如需回退，仅改 sk_token_total_len=34 即可（校验逻辑零改动）。
constexpr std::size_t sk_token_printable_len = 32;  // "sk-" 之后的可打印随机体位数
constexpr std::size_t sk_token_total_len = 35;      // 总长度（"sk-" 3 + 随机体 32）

/**
 * @brief 生成一个 sk-32 安全随机 token
 * @return 形如 "sk-<32 位随机字符>"（总长 35）的 token；熵源不可用时返回空串
 *
 * CSPRNG 取熵（Windows 优先 BCryptGenRandom，失败降级 std::random_device；
 * 其余平台用 std::random_device），32 位随机体在 0x21-0x7E 全区间均匀取样。
 * 大小写敏感：A 与 a 视为不同字符，原样生成原样比较。
 */
MYLIB_API std::string generate_sk_token();

/**
 * @brief sk-32 token 纯格式校验
 * @param token 待校验字符串
 * @return 合法返回 true：长度 35、前缀 "sk-"、后 32 位（下标 3..34）全部落在 0x21-0x7E
 *
 * 仅做格式判定，不比对台账/签发记录；大小写敏感（"SK-"/"Sk-" 均不合法）。
 */
MYLIB_API bool is_valid_sk_token(const std::string& token);

/**
 * @brief 两个 token 的恒定时间比较（防时序侧信道）
 * @return 逐字节全量异或累积后相等且长度相等时返回 true
 *
 * 长度不等直接判定不等（长度非秘密信息）；等长时全程无提前退出，
 * 不因首个不同字节的位置泄露信息。
 */
MYLIB_API bool sk_token_equal(const std::string& lhs, const std::string& rhs);

} // namespace uid

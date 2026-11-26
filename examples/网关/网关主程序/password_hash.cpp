/**
 * @file password_hash.cpp
 * @brief PBKDF2-HMAC-SHA256 密码哈希 + 由 uid CSPRNG 派生随机秘密
 *
 * 关键约定：
 *   1) 落盘只存「算法 / 迭代 / 盐 / 哈希」四元组，明文密码不落任何文件（T4 质量门 9）；
 *   2) 迭代次数 120000、每用户独立 16 字节随机盐（hex 落盘）；
 *   3) 熵源统一由 uid::generate_sk_token()（BCryptGenRandom/random_device）派生 ——
 *      网关侧不出现 BCryptGenRandom / std::random_device / rand()（C13）；
 *   4) 比较用 CRYPTO_memcmp（常量时间）；token 比较另由 uid::sk_token_equal 负责。
 */

#include "password_hash.hpp"

#include <cstddef>
#include <cstring>
#include <string>

#include "id/uid.hpp"        // generate_sk_token / sk_token_equal（C13 库反哺）
#include "message/print.hpp" // 运行期告警（非退出路径）

#if defined(MYLIB_SSL_ENABLED)
#include <openssl/crypto.h>
#include <openssl/evp.h>
#define GATEWAY_HAS_PBKDF2 1
#else
#define GATEWAY_HAS_PBKDF2 0
#endif

namespace gateway {
namespace {

/// 会话 id / 盐 使用的安全字母表（cookie 值与 hex 编码都安全，无引号/斜杠/百分号）
constexpr char k_secret_alphabet[] =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
constexpr std::size_t k_secret_alphabet_size = sizeof(k_secret_alphabet) - 1;  // 62

} // namespace

bool password_hash_available() {
#if GATEWAY_HAS_PBKDF2
    return true;
#else
    return false;
#endif
}

std::string password_hash_unavailable_reason() {
#if GATEWAY_HAS_PBKDF2
    return std::string();
#else
    return "构建未启用 OpenSSL（MYLIB_SSL_ENABLED 未定义），PBKDF2-HMAC-SHA256 不可用";
#endif
}

std::string random_secret(std::size_t len) {
    if (len == 0) {
        return std::string();
    }
    std::string out;
    out.reserve(len);
    // 每次取一个 sk token（35 字符）的 32 位随机体作熵源；token 不足时多取几轮。
    while (out.size() < len) {
        const std::string token = uid::generate_sk_token();
        if (token.empty() || !uid::is_valid_sk_token(token)) {
            // 熵源不可用：返回空串，调用方按「不可用」降级（绝不退化成 rand()）
            LOG_WARN("鉴权: sk token 熵源不可用，随机秘密派生失败");
            return std::string();
        }
        for (std::size_t i = 3; i < token.size() && out.size() < len; ++i) {
            // 0x21-0x7E 共 94 值 → 模 62 映射到安全字母表（每字符最小熵约 5.5 bit，
            // 32 字符 ≈ 177 bit，足够盐与会话 id；不作密码学密钥用途）
            const unsigned char c = static_cast<unsigned char>(token[i]);
            out.push_back(k_secret_alphabet[(c - 0x21u) % k_secret_alphabet_size]);
        }
    }
    return out;
}

std::string to_hex(const unsigned char* data, std::size_t len) {
    static const char* k_digits = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out.push_back(k_digits[(data[i] >> 4) & 0x0Fu]);
        out.push_back(k_digits[data[i] & 0x0Fu]);
    }
    return out;
}

bool from_hex(const std::string& hex, std::string& out_bytes) {
    out_bytes.clear();
    if (hex.size() % 2 != 0) {
        return false;
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out_bytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            out_bytes.clear();
            return false;
        }
        out_bytes.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

namespace {

/**
 * @brief PBKDF2-HMAC-SHA256 派生（不可用时返回 false，绝不静默降级为单次 SHA-256）
 */
bool pbkdf2_sha256(const std::string& password, const std::string& salt, int iterations,
                   std::size_t out_len, std::string& out_bytes) {
    out_bytes.clear();
#if GATEWAY_HAS_PBKDF2
    if (iterations <= 0 || out_len == 0) {
        return false;
    }
    std::string derived(out_len, '\0');
    const int rc = PKCS5_PBKDF2_HMAC(
        password.data(), static_cast<int>(password.size()),
        reinterpret_cast<const unsigned char*>(salt.data()), static_cast<int>(salt.size()),
        iterations, EVP_sha256(), static_cast<int>(out_len),
        reinterpret_cast<unsigned char*>(&derived[0]));
    if (rc != 1) {
        return false;
    }
    out_bytes = std::move(derived);
    return true;
#else
    (void)password;
    (void)salt;
    (void)iterations;
    (void)out_len;
    return false;
#endif
}

} // namespace

bool make_password_material(const std::string& password, ledger_entry& out, std::string& err) {
    err.clear();
    if (password.empty()) {
        err = "密码不能为空";
        return false;
    }
    if (!password_hash_available()) {
        err = password_hash_unavailable_reason();
        return false;
    }

    const std::string salt = random_secret(k_password_salt_bytes);
    if (salt.size() != k_password_salt_bytes) {
        err = "随机盐派生失败（熵源不可用）";
        return false;
    }

    std::string hash_bytes;
    if (!pbkdf2_sha256(password, salt, k_password_iterations, k_password_hash_bytes, hash_bytes)) {
        err = "PBKDF2-HMAC-SHA256 派生失败";
        return false;
    }

    out.password_algo = k_password_algo;
    out.password_iterations = k_password_iterations;
    out.password_salt = to_hex(reinterpret_cast<const unsigned char*>(salt.data()), salt.size());
    out.password_hash = to_hex(reinterpret_cast<const unsigned char*>(hash_bytes.data()),
                               hash_bytes.size());
    return true;
}

bool verify_password(const std::string& password, const ledger_entry& entry) {
    if (password.empty()) {
        return false;
    }
    // 只支持本网关落盘的算法；未知算法一律拒绝（不猜、不降级）
    if (entry.password_algo != k_password_algo) {
        return false;
    }
    if (entry.password_iterations <= 0) {
        return false;
    }
    std::string salt_bytes;
    if (!from_hex(entry.password_salt, salt_bytes) || salt_bytes.empty()) {
        return false;
    }
    std::string expect_bytes;
    if (!from_hex(entry.password_hash, expect_bytes) || expect_bytes.empty()) {
        return false;
    }

    std::string actual;
    if (!pbkdf2_sha256(password, salt_bytes, entry.password_iterations, expect_bytes.size(),
                       actual)) {
        return false;
    }
    if (actual.size() != expect_bytes.size()) {
        return false;
    }
#if GATEWAY_HAS_PBKDF2
    // 常量时间比较，防时序侧信道
    return CRYPTO_memcmp(actual.data(), expect_bytes.data(), actual.size()) == 0;
#else
    return uid::sk_token_equal(actual, expect_bytes);
#endif
}

} // namespace gateway

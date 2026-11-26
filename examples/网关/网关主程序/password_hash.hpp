/**
 * @file password_hash.hpp
 * @brief 密码哈希（OpenSSL PBKDF2-HMAC-SHA256）与随机秘密派生
 *
 * 硬性（T4 指令）：
 *   - 落盘存 **算法 / 迭代 / 盐 / 哈希** 四元组，绝不存明文；
 *   - 用 OpenSSL PBKDF2-HMAC-SHA256（PKCS5_PBKDF2_HMAC + EVP_sha256），
 *     不降级为「加盐 SHA-256」（除非链接实测失败并挂账）；
 *   - 盐与随机会话 id **不自研随机**：由 uid::generate_sk_token() 的 CSPRNG
 *     随机体派生（C13 库反哺，网关侧零自研熵源）。
 * C12：本模块不涉及 JSON。
 */
#pragma once

#include <cstddef>
#include <string>

#include "auth_types.hpp"

namespace gateway {

/// 编译期是否可用 PBKDF2（MYLIB_SSL_ENABLED 由 mylib_network 以 PUBLIC 传递）
bool password_hash_available();

/// 可用性说明（不可用时作为注册/登录的 503 原因，并供启动期告警）
std::string password_hash_unavailable_reason();

/**
 * @brief 由 uid::generate_sk_token() 的 CSPRNG 随机体派生长度为 len 的可打印秘密
 * @param len 需要的字符数（>0）
 * @return 派生串；熵源不可用返回空串
 *
 * 用途：密码盐、随机会话 id、bootstrap admin 初始密码。
 * 不自行调用 BCryptGenRandom/random_device —— 熵源统一由 uid 库提供（C13）。
 */
std::string random_secret(std::size_t len);

/**
 * @brief 生成密码四元组（算法/迭代/盐/哈希）
 * @param password 明文密码
 * @param out 输出四元组（hex 盐、hex 哈希）
 * @param err 失败原因
 * @return 成功 true
 */
bool make_password_material(const std::string& password, ledger_entry& out, std::string& err);

/**
 * @brief 按台账条目的四元组校验密码（常量时间比较哈希 hex）
 * @return 匹配 true；参数非法/算法不支持返回 false
 */
bool verify_password(const std::string& password, const ledger_entry& entry);

/// hex 编解码（小写输出；解码遇非法字符返回 false）
std::string to_hex(const unsigned char* data, std::size_t len);
bool from_hex(const std::string& hex, std::string& out_bytes);

} // namespace gateway

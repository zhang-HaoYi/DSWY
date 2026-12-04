/**
 * @file sha256.h
 * @brief 自包含 SHA-256 摘要（灵枢下载层完整性加验用，方案 0.4 第三层）
 *
 * 魔搭文件清单（/repo/files）对每个文件给出 Sha256 字段，下载层据此对落盘文件
 * 复核哈希。仓内 include 侧无现成实现，此处独立实现一个最小版本（FIPS 180-4），
 * 不引入外部依赖。输出为小写十六进制字符串。
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace lingshu {

/// 对内存数据计算 SHA-256，返回小写十六进制（64 字符）；ok=false 表示内部错误
std::string sha256_hex_data(const void* data, std::size_t length, bool& ok);

/// 对文件内容计算 SHA-256（流式读取，大文件友好）；ok=false 表示打不开或读失败
std::string sha256_hex_file(const std::filesystem::path& path, bool& ok);

/// 期望哈希比对（大小写不敏感；expected 为空视为跳过校验，返回 true）
bool sha256_matches(const std::string& actual_hex, const std::string& expected_hex);

} // namespace lingshu

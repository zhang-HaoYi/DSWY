// hash.h - 确定性 FNV-1a 64 位散列（IR hash 与 RuleSetVersion 共用单源）
//
// C12：hash 只覆盖确定性字段。本函数是纯字节散列，无时间戳 / 指针 /
// 遍历顺序敏感项；调用方负责先把内容规范化（排序）再散列。

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace AI::neural_network::v3 {

// FNV-1a 64 位（offset basis 14695981039346656037，prime 1099511628211）
std::uint64_t fnv1a64(std::string_view data) noexcept;

// 16 位小写十六进制文本（如 "3c5a1f9d2e8b0741"）
std::string fnv1a64_hex(std::string_view data);

}  // namespace AI::neural_network::v3

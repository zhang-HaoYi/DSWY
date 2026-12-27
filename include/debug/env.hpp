#pragma once

/**
 * @file env.hpp
 * @brief debug 层统一环境变量解析原语
 *
 * 收编六份平行实现（rhi 侧四份布尔解析、vk 原始值读取、runtime 归一化读取）
 * 到一个 dswy::debug::env_on 入口：真值表统一为
 * 1 / on / enable / true / yes（大小写不敏感、去首尾空白），求值时机统一为
 * 每次调用即时读取；进程级开关在静态初始化期调用一次即固定，调用点自行缓存。
 * 头文件仅依赖标准库，不产生链接依赖。
 */

// ==============================================================================
// 头文件声明区（仅依赖标准库；头文件仅含内联函数，不产生链接依赖）
// ==============================================================================

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>

// ==============================================================================
// 正文要求合规区（仅使用 dswy::debug 规范命名空间）
// ==============================================================================

namespace dswy {
namespace debug {

namespace detail {

// 去首尾空白并转小写，供真值表与枚举类 env 复用；不改动调用方传入的原始串。
inline std::string canonical_value(const char* raw) {
    if (raw == nullptr) return {};
    std::string value(raw);
    const auto not_space = [](unsigned char ch) { return std::isspace(ch) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

// 兼容读取：优先取 DSWY_ 规范键；未设置或空值时自动回退同名 MYLIB_ 旧键，
// 保证仅设置旧键的既有脚本与 CTest 环境变量逐位不变。
inline bool read_env_compat(const char* name, std::string& out) {
    if (name == nullptr) return false;
    const char* raw = std::getenv(name);
    if (raw != nullptr && *raw != '\0') {
        out.assign(raw);
        return true;
    }
    const std::string key(name);
    constexpr char kCanonicalPrefix[] = "DSWY_";
    if (key.compare(0, sizeof(kCanonicalPrefix) - 1, kCanonicalPrefix) == 0) {
        std::string legacy = "MYLIB_";
        legacy += key.substr(sizeof(kCanonicalPrefix) - 1);
        const char* legacy_raw = std::getenv(legacy.c_str());
        if (legacy_raw != nullptr && *legacy_raw != '\0') {
            out.assign(legacy_raw);
            return true;
        }
    }
    return false;
}

} // namespace detail

// 原始值读取：已设置且非空时写入 out 并返回 true，供路径类 env 使用（如
// VK_LAYER_PATH，不做大小写折叠以免破坏路径）。未设置或空值返回 false 且 out 不变。
inline bool env_on(const char* name, std::string& out) {
    return detail::read_env_compat(name, out);
}

// 规范化读取：返回去首尾空白并转小写后的值，供日志级别等枚举类 env 使用。
inline std::string env_canonical(const char* name) {
    std::string raw;
    if (!detail::read_env_compat(name, raw)) return {};
    return detail::canonical_value(raw.c_str());
}

// 统一真值判定：1 / on / enable / true / yes 为真；0 / off / disable / false /
// no、未设置与其它值一律为假。大小写不敏感，去首尾空白。
inline bool env_on(const char* name) {
    const std::string value = env_canonical(name);
    return value == "1" || value == "on" || value == "enable" ||
           value == "true" || value == "yes";
}

// 规范键优先的兼容真值读取：规范键（或同名 MYLIB_ 回退键）已设置时以其值为准，
// 未设置时才回退到额外旧键 legacy。用于 RHI_* 等无 MYLIB_ 前缀的历史环境键，
// 保证新键优先且旧键仍兼容（旧键真值表同 env_on）。
inline bool env_on_compat(const char* canonical, const char* legacy) {
    std::string raw;
    if (env_on(canonical, raw)) {
        const std::string value = env_canonical(canonical);
        return value == "1" || value == "on" || value == "enable" ||
               value == "true" || value == "yes";
    }
    return legacy != nullptr && env_on(legacy);
}

} // namespace debug
} // namespace dswy

// ==============================================================================
// 变量别名向后兼容区（mylib::debug 旧命名空间转发到 dswy::debug）
// ==============================================================================

namespace mylib {
namespace debug {
using ::dswy::debug::env_on;
using ::dswy::debug::env_canonical;
} // namespace debug
} // namespace mylib

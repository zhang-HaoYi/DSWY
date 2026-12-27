/**
 * @file platform_util.hpp
 * @brief 跨平台系统工具函数（DNS 刷新等）
 */

// ==============================================================================
// 头文件声明区（DSWY_* 规范名与依赖）
// ==============================================================================
#pragma once

#include <cstdlib>
#include "../../config.hpp"
// ==============================================================================
// 变量别名向后兼容区（DSWY_API / MYLIB_* 旧名统一由 network_compat.hpp 回写）
// ==============================================================================
#include "../network_compat.hpp"

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）

namespace network::util {

/**
 * @brief 刷新操作系统 DNS 缓存
 *
 * 在 Windows 上执行 ipconfig /flushdns，
 * 在 Linux 上尝试 systemd-resolve 或 nscd，
 * 在 macOS 上尝试 dscacheutil + mDNSResponder。
 */
inline void flush_dns_cache() noexcept {
#ifdef DSWY_PLATFORM_WINDOWS
    std::system("ipconfig /flushdns");
#elif defined(DSWY_PLATFORM_LINUX)
    std::system("systemd-resolve --flush-caches 2>/dev/null || "
                "systemctl reload nscd 2>/dev/null || true");
#elif defined(DSWY_PLATFORM_MACOS)
    std::system("dscacheutil -flushcache 2>/dev/null; "
                "sudo killall -HUP mDNSResponder 2>/dev/null || true");
#endif
}

} // namespace network::util
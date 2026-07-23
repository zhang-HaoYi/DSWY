/**
 * @file platform_util.hpp
 * @brief 跨平台系统工具函数（DNS 刷新等）
 */

#pragma once

#include "config.hpp"
#include <cstdlib>

namespace network::util {

/**
 * @brief 刷新操作系统 DNS 缓存
 *
 * 在 Windows 上执行 ipconfig /flushdns，
 * 在 Linux 上尝试 systemd-resolve 或 nscd，
 * 在 macOS 上尝试 dscacheutil + mDNSResponder。
 */
inline void flush_dns_cache() noexcept {
#ifdef MYLIB_PLATFORM_WINDOWS
    std::system("ipconfig /flushdns");
#elif defined(MYLIB_PLATFORM_LINUX)
    std::system("systemd-resolve --flush-caches 2>/dev/null || "
                "systemctl reload nscd 2>/dev/null || true");
#elif defined(MYLIB_PLATFORM_MACOS)
    std::system("dscacheutil -flushcache 2>/dev/null; "
                "sudo killall -HUP mDNSResponder 2>/dev/null || true");
#endif
}

} // namespace network::util

#pragma once

/**
 * @file exit_io.hpp
 * @brief 退出期安全写共享原语（基于 crash_safe_print 的零堆零锁纪律扩展）
 *
 * 收编 rhi/debug/debug_exit_report.h、src/AI/neural_network/v3/run/profile_layer.cpp、
 * src/AI/neural_network/v3/train/train_profile.cpp 三份退出期安全写实现。
 * 铁律：退出期不走 message、不用 iostream/ofstream、不加锁、不做动态分配；
 * 风险论证只在本头与手册写一次，调用点不再各自复述。
 * 与 include/debug/stacktrace.hpp 的 detail::crash_safe_print 同一纪律。
 */

#include <atomic>
#include <cstddef>
#include <cstdio>

namespace debug {
namespace detail {

// 一次性闸门：进程内只让首个调用者通过，无锁、无堆、不走 message。
// 用于 debug_exit_report 这种 shutdown 与析构双触发的报告。
inline bool exit_claim_once() noexcept {
    static std::atomic<bool> claimed{false};
    return !claimed.exchange(true, std::memory_order_acq_rel);
}

// 退出期安全写文件：二进制写句柄 + fwrite + fflush + fclose。
// 调用方负责 content 生命周期；本函数不加锁、不走 message、不用 ofstream。
inline bool exit_write_file(const char* path, const void* data, std::size_t size) noexcept {
    if (path == nullptr || *path == '\0' || (data == nullptr && size != 0)) return false;
    std::FILE* handle = std::fopen(path, "wb");
    if (handle == nullptr) return false;
    bool ok = (size == 0) || (std::fwrite(data, 1, size, handle) == size);
    if (std::fflush(handle) != 0) ok = false;
    if (std::fclose(handle) != 0) ok = false;
    return ok;
}

// 退出期安全写文件（回调版）：报告类内容用栈缓冲逐步写入 FILE，避免为拼装整份
// 内容再做一次堆分配。writer 不得抛异常、不得走 message、不得加锁。
// 单独命名以避开数据版的 const char* 重载歧义。
template <typename Writer>
inline bool exit_write_file_callback(const char* path, Writer writer, bool append) noexcept {
    if (path == nullptr || *path == '\0') return false;
    std::FILE* handle = std::fopen(path, append ? "ab" : "wb");
    if (handle == nullptr) return false;
    writer(handle);
    bool ok = (std::fflush(handle) == 0);
    if (std::fclose(handle) != 0) ok = false;
    return ok;
}

} // namespace detail
} // namespace debug

/**
 * @file format_engine.cpp
 * @brief 格式化引擎实现：内置占位符注册与替换
 */

#include "message/fmt/message_fmt.h"
#include "message/print.hpp"

#include <mutex>
#include <chrono>
#include <ctime>
#include <filesystem>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <versionhelpers.h>
#elif defined(__APPLE__)
#include <unistd.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <climits>
#else
#include <unistd.h>
#include <sys/utsname.h>
#include <sys/syscall.h>
#include <climits>
#endif

namespace MES::fmt {

namespace {

    std::map<std::string, PlaceholderResolver>& get_resolver_map() {
        static std::map<std::string, PlaceholderResolver> resolvers;
        return resolvers;
    }

    std::mutex& get_mutex() {
        static std::mutex mtx;
        return mtx;
    }

    void ensure_initialized() {
        static bool initialized = []() {
            // {EXE_PATH} → 当前可执行文件所在目录
            register_placeholder("EXE_PATH", []() -> std::string {
                auto path = MES::detail::get_executable_path();
                return path.empty() ? std::string() : path.parent_path().string();
            });

            // {SYSTEM_TYPE} → 操作系统类型和版本
            register_placeholder("SYSTEM_TYPE", []() -> std::string {
#ifdef _WIN32
#if defined(NTDDI_WIN10_RS1)
                if (IsWindows10OrGreater()) {
                    return "Windows 10+";
                }
#endif
                return "Windows";
#elif defined(__linux__)
                struct utsname uts;
                if (uname(&uts) == 0) {
                    return std::string(uts.sysname) + " " + uts.release;
                }
                return "Linux";
#elif defined(__APPLE__)
                struct utsname uts;
                if (uname(&uts) == 0) {
                    return std::string(uts.sysname) + " " + uts.release;
                }
                return "macOS";
#else
                return "Unknown";
#endif
            });

            // {DATE} → YYYY-MM-DD
            register_placeholder("DATE", []() -> std::string {
                auto now = std::chrono::system_clock::now();
                auto time = std::chrono::system_clock::to_time_t(now);
                std::tm tm{};
#ifdef _WIN32
                localtime_s(&tm, &time);
#else
                localtime_r(&time, &tm);
#endif
                char buf[32];
                std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
                return buf;
            });

            // {TIME} → HH:MM:SS
            register_placeholder("TIME", []() -> std::string {
                auto now = std::chrono::system_clock::now();
                auto time = std::chrono::system_clock::to_time_t(now);
                std::tm tm{};
#ifdef _WIN32
                localtime_s(&tm, &time);
#else
                localtime_r(&time, &tm);
#endif
                char buf[32];
                std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
                return buf;
            });

            // {TIMESTAMP} → YYYY-MM-DD HH:MM:SS
            register_placeholder("TIMESTAMP", []() -> std::string {
                auto now = std::chrono::system_clock::now();
                auto time = std::chrono::system_clock::to_time_t(now);
                std::tm tm{};
#ifdef _WIN32
                localtime_s(&tm, &time);
#else
                localtime_r(&time, &tm);
#endif
                char buf[64];
                std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
                return buf;
            });

            // {PID} → 当前进程ID
            register_placeholder("PID", []() -> std::string {
#ifdef _WIN32
                return std::to_string(GetCurrentProcessId());
#else
                return std::to_string(getpid());
#endif
            });

            // {TID} → 当前线程ID
            register_placeholder("TID", []() -> std::string {
#ifdef _WIN32
                return std::to_string(GetCurrentThreadId());
#elif defined(__APPLE__)
                uint64_t tid = 0;
                pthread_threadid_np(nullptr, &tid);
                return std::to_string(tid);
#else
                return std::to_string(syscall(SYS_gettid));
#endif
            });

            return true;
        }();
        (void)initialized;
    }

} // anonymous namespace

void register_placeholder(const std::string& name, PlaceholderResolver resolver) {
    std::lock_guard<std::mutex> lock(get_mutex());
    get_resolver_map()[name] = std::move(resolver);
}

const std::map<std::string, PlaceholderResolver>& get_placeholders() {
    return get_resolver_map();
}

std::string replace_placeholders(const std::string& input) {
    ensure_initialized();

    std::lock_guard<std::mutex> lock(get_mutex());
    std::string result = input;

    for (const auto& [name, resolver] : get_resolver_map()) {
        std::string placeholder = "{" + name + "}";
        size_t pos = 0;
        while ((pos = result.find(placeholder, pos)) != std::string::npos) {
            std::string value = resolver();
            result.replace(pos, placeholder.length(), value);
            pos += value.length();
        }
    }

    return result;
}

} // namespace MES::fmt

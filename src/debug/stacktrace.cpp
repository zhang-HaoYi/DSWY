#include <debug/stacktrace.hpp>
#include <debug/symbol.hpp>

#include <cstdio>
#include <cstdarg>
#include <cstring>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace debug {

// ── 平台捕获函数声明（由 *_win.cpp / *_posix.cpp 实现） ──
void capture_stack_frames(std::vector<stack_frame>& out_frames,
                          int skip_frames, int max_frames);

// ── stack_trace ──

stack_trace::stack_trace(int skip_frames, int max_frames) {
    capture_stack_frames(m_frames, skip_frames, max_frames);
}

std::string stack_trace::to_string() const {
    if (m_frames.empty()) {
        return {};
    }

    std::string result;
    result.reserve(512);

    for (std::size_t i = 0; i < m_frames.size(); ++i) {
        // 惰性解析符号
        symbol_info info;
        resolve_symbol(m_frames[i].address, info);

        char line_buf[256];
        if (!info.file_name.empty()) {
            std::snprintf(line_buf, sizeof(line_buf),
                "  [%zu] %s\n         (%s:%u)\n",
                i,
                info.function_name.empty() ? "??" : info.function_name.c_str(),
                info.file_name.c_str(),
                info.line);
        } else if (!info.function_name.empty()) {
            std::snprintf(line_buf, sizeof(line_buf),
                "  [%zu] %s\n",
                i,
                info.function_name.c_str());
        } else {
            std::snprintf(line_buf, sizeof(line_buf),
                "  [%zu] %p\n",
                i,
                m_frames[i].address);
        }
        result += line_buf;
    }

    return result;
}

void stack_trace::print() const {
    auto str = to_string();
    if (!str.empty()) {
        std::fprintf(stderr, "%s", str.c_str());
        std::fflush(stderr);
    }
}

// ── 便利函数 ──

void print_stack_trace(int skip_frames) {
    stack_trace trace(skip_frames + 1);
    trace.print();
}

// ── crash-safe 输出（用于断言处理器内部） ──

namespace detail {

void crash_safe_print(const char* msg) {
    if (!msg) return;
#ifdef _WIN32
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE),
              msg, static_cast<DWORD>(std::strlen(msg)),
              &written, nullptr);
#else
    ::write(STDERR_FILENO, msg, std::strlen(msg));
#endif
}

void crash_safe_vprintf(const char* fmt, ...) {
    char buf[4096];
    std::va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    crash_safe_print(buf);
}

} // namespace detail

} // namespace debug

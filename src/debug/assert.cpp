#include <debug/assert.hpp>
#include <debug/stacktrace.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace debug {

namespace {

    assert_callback* s_handler = nullptr;

    // ── 默认断言处理器 ──
    bool default_handler(const char* expression, const char* file,
                         int line, const char* message) {
        // crash-safe 输出：直接写 stderr，避免依赖任何可能损坏的设施
        detail::crash_safe_vprintf(
            "[ASSERT] %s", message ? message : "assertion failed");

        if (expression && expression[0]) {
            detail::crash_safe_vprintf(" (%s)", expression);
        }
        if (file) {
            detail::crash_safe_vprintf("\n         at %s:%d", file, line);
        }
        detail::crash_safe_print("\n[STACKTRACE]\n");

        // 用 stack_trace 打印调用栈（堆分配风险可接受）
        stack_trace trace(2); // 跳过本函数 + default_handler
        trace.print();

        return true; // 继续执行
    }

#ifdef _MSC_VER
    // ── MSVC CRT 断言钩子 ──
    int msvc_hook(int reportType, char* message, int* returnValue) {
        if (reportType != _CRT_ASSERT || !message) {
            *returnValue = 0;
            return TRUE;
        }

        if (s_handler) {
            // 从 CRT 消息中提取字段
            // 典型格式:
            //   Assertion failed: <expr>\nFile: <path>\nLine: <N>\n\n[msg]
            const char* expr   = "";
            const char* msg    = message;
            const char* fname  = "";
            int         lnum   = 0;

            const char* after_expr = std::strstr(message, "failed: ");
            const char* file_pos   = std::strstr(message, "\nFile: ");
            const char* line_pos   = std::strstr(message, "\nLine: ");

            if (after_expr) {
                after_expr += 8; // skip "failed: "
                expr = after_expr;
            }
            if (file_pos) {
                file_pos += 7; // skip "\nFile: "
                fname = file_pos;
            }
            if (line_pos) {
                line_pos += 7; // skip "\nLine: "
                lnum = std::atoi(line_pos);
            }

            // 提取消息体（双换行后）
            const char* body = std::strstr(message, "\n\n");
            if (body) {
                body += 2;
                if (body[0]) msg = body;
            }

            bool cont = s_handler(expr, fname, lnum, msg);
            *returnValue = cont ? 0 : 1;
        }

        return TRUE; // 已处理，不弹对话框
    }
#endif

    // ── POSIX __assert_fail 拦截 ──
    // 暂不实现，保留扩展点

} // anonymous namespace

// ── 公共 API ──

assert_callback* set_assert_handler(assert_callback* handler) {
    assert_callback* old = s_handler;
    s_handler = handler;

#ifndef NDEBUG
#  ifdef _MSC_VER
    _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, msvc_hook);
#  endif
#endif
    return old;
}

void install_default_assert_handler() {
    set_assert_handler(default_handler);
}

void debug_assertion_failed(const char* expression,
                            const char* file,
                            int         line,
                            const char* message) {
    bool cont = true;
    if (s_handler) {
        cont = s_handler(expression, file, line, message);
    }
    if (!cont) {
#ifdef _MSC_VER
        __debugbreak();
#else
        std::abort();
#endif
    }
}

} // namespace debug

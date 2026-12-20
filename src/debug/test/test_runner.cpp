#include <debug/test/test_runner.h>
#include <debug/test/test_assertions.h>
#include <debug/test/test_case.h>
#include <debug/assert.hpp>
#include <debug/stacktrace.hpp>

#include <algorithm>
#include <cctype>
#include <csetjmp>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <regex>
#include <sstream>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace debug::test {

namespace {

// ── 命令行过滤匹配（简单通配符：* 匹配任意字符，? 匹配单个字符） ──
bool wildcard_match(const std::string& pattern, const std::string& text) {
    std::size_t p = 0, t = 0;
    std::size_t star = std::string::npos, match = 0;

    while (t < text.size()) {
        if (p < pattern.size() &&
            (pattern[p] == text[t] || pattern[p] == '?')) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            match = t;
        } else if (star != std::string::npos) {
            p = star + 1;
            t = ++match;
        } else {
            return false;
        }
    }

    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

// ── 测试全名：suite.test ──
std::string full_name(const test_info& info) {
    return info.suite_name + "." + info.test_name;
}

// ── 崩溃信息格式化 ──
std::string format_crash_message(const std::string& what) {
    return "CRASH: " + what;
}

// ── 运行单个测试（包含致命异常捕获） ──
void run_test_case(test_case* tc, test_result& result) {
    set_current_test_result(&result);

    try {
        tc->set_up();
        tc->test_body();
        tc->tear_down();
    } catch (const fatal_exception&) {
        // 致命断言已记录，只需继续执行 tear_down
        try {
            tc->tear_down();
        } catch (...) {
            // tear_down 中的异常也视为失败
            assertion_result ar;
            ar.success = false;
            ar.message = "TearDown threw exception";
            result.failures.push_back(ar);
        }
    } catch (const std::exception& e) {
        assertion_result ar;
        ar.success = false;
        ar.message = std::string("Unexpected exception: ") + e.what();
        result.failures.push_back(ar);
        // 补 tear_down：set_up 成功后 test_body 抛出的普通异常同样不得泄漏夹具
        // 状态（compute_context 等单例若不 shutdown 会污染后续测试——2026-10-17
        // test_fp16_ops DX12 反射异常泄漏到后续 GL 用例实测）。
        try {
            tc->tear_down();
        } catch (...) {
            // tear_down 再抛只记不崩（已在失败态）
        }
    } catch (...) {
        assertion_result ar;
        ar.success = false;
        ar.message = "Unexpected non-standard exception";
        result.failures.push_back(ar);
        try {
            tc->tear_down();
        } catch (...) {
            // 同上：tear_down 再抛只记不崩
        }
    }

    set_current_test_result(nullptr);
}

// ── Windows SEH 崩溃拦截 ──
#ifdef _WIN32

LONG WINAPI global_exception_filter(EXCEPTION_POINTERS* info) {
    // 全局兜底：打印崩溃堆栈后退出进程
    std::cerr << "\n[ UNHANDLED EXCEPTION ]\n";
    debug::stack_trace trace(2);
    trace.print();
    return EXCEPTION_EXECUTE_HANDLER;
}

thread_local char g_crash_buffer[256];

// 在 SEH 过滤表达式中使用，仅操作线程局部 POD 缓冲区，避免堆分配
DWORD capture_exception_message(DWORD code) {
    const char* msg = "unknown exception";
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:          msg = "access violation"; break;
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:     msg = "array bounds exceeded"; break;
        case EXCEPTION_BREAKPOINT:                msg = "breakpoint"; break;
        case EXCEPTION_DATATYPE_MISALIGNMENT:     msg = "datatype misalignment"; break;
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_INT_DIVIDE_BY_ZERO:        msg = "divide by zero"; break;
        case EXCEPTION_ILLEGAL_INSTRUCTION:       msg = "illegal instruction"; break;
        case EXCEPTION_IN_PAGE_ERROR:             msg = "in page error"; break;
        case EXCEPTION_INVALID_DISPOSITION:       msg = "invalid disposition"; break;
        case EXCEPTION_NONCONTINUABLE_EXCEPTION:  msg = "noncontinuable exception"; break;
        case EXCEPTION_PRIV_INSTRUCTION:          msg = "privileged instruction"; break;
        case EXCEPTION_STACK_OVERFLOW:            msg = "stack overflow"; break;
        default: break;
    }
    std::size_t len = std::strlen(msg);
    if (len >= sizeof(g_crash_buffer)) {
        len = sizeof(g_crash_buffer) - 1;
    }
    std::memcpy(g_crash_buffer, msg, len);
    g_crash_buffer[len] = '\0';
    return EXCEPTION_EXECUTE_HANDLER;
}

// SEH 保护函数不能包含需要栈展开的 C++ 对象，因此参数使用原始 void*
void run_test_seh_body_raw(void* tc_void, void* result_void) {
    run_test_case(static_cast<test_case*>(tc_void),
                *static_cast<test_result*>(result_void));
}

void run_test_with_seh_raw(void* tc_void, void* result_void) {
    __try {
        run_test_seh_body_raw(tc_void, result_void);
    } __except (capture_exception_message(GetExceptionCode())) {
        auto* result = static_cast<test_result*>(result_void);
        result->crashed = true;
    }
}

#else // POSIX

// POSIX 崩溃拦截扩展点：使用 sigsetjmp/longjmp
// 当前保留结构，完整实现可在需要时补充
void run_test_with_signal(test_case* tc, test_result& result) {
    run_test_case(tc, result);
}

#endif

} // anonymous namespace

// ── 命令行解析 ──
runner_config init(int* argc, char** argv) {
    runner_config config;
    if (!argc || !argv) {
        return config;
    }

    int write = 1;
    for (int read = 1; read < *argc; ++read) {
        const char* arg = argv[read];
        const char* prefix_filter = "--debug_filter=";
        const char* prefix_msg_filter = "--debug_filter_msg=";

        if (std::strncmp(arg, prefix_filter, std::strlen(prefix_filter)) == 0) {
            config.filter = arg + std::strlen(prefix_filter);
        } else if (std::strncmp(arg, prefix_msg_filter,
                                std::strlen(prefix_msg_filter)) == 0) {
            // 保留兼容旧参数名（不强制要求）
            config.filter = arg + std::strlen(prefix_msg_filter);
        } else if (std::strcmp(arg, "--debug_list_tests") == 0) {
            config.list_tests = true;
        } else if (std::strcmp(arg, "--debug_no_stacktrace") == 0) {
            config.no_stacktrace = true;
        } else {
            // 未识别参数保留
            argv[write++] = argv[read];
        }
    }

    *argc = write;
    return config;
}

// ── 运行所有测试 ──
int run_all_tests() {
    return run_all_tests(runner_config{});
}

int run_all_tests(const runner_config& config) {
    // 注册全局未处理异常过滤器（Windows）
#ifdef _WIN32
    SetUnhandledExceptionFilter(global_exception_filter);
#endif

    // 安装默认断言处理器，让 DEBUG_ASSERT 进入框架钩子
    install_default_assert_handler();

    // 根据配置决定是否输出堆栈
    set_stacktrace_enabled(!config.no_stacktrace);

    const auto& registry = test_registry::instance();
    const auto& tests = registry.get_tests();

    // 仅列出测试名
    if (config.list_tests) {
        for (const auto& info : tests) {
            std::cout << full_name(info) << "\n";
        }
        return 0;
    }

    std::size_t total = 0;
    std::size_t passed = 0;
    std::size_t failed = 0;
    std::size_t crashed = 0;

    for (const auto& info : tests) {
        const std::string full = full_name(info);

        // 应用过滤
        if (!config.filter.empty() && !wildcard_match(config.filter, full)) {
            continue;
        }

        ++total;
        std::unique_ptr<test_case> tc(info.factory());
        tc->suite_name_ = info.suite_name;
        tc->test_name_ = info.test_name;

        test_result result;

        std::cout << "[ RUN      ] " << full << "\n";

#ifdef _WIN32
        run_test_with_seh_raw(tc.get(), &result);
#else
        run_test_with_signal(tc.get(), result);
#endif

        if (result.crashed) {
            ++crashed;
            result.crash_message = format_crash_message(g_crash_buffer);
            std::cerr << result.crash_message << "\n";
            debug::stack_trace trace(2);
            trace.print();
            std::cout << "[  CRASHED ] " << full << "\n";
        } else if (!result.failures.empty()) {
            ++failed;
            for (const auto& f : result.failures) {
                std::cerr << f.message << "\n";
                if (!f.stacktrace.empty()) {
                    std::cerr << f.stacktrace << "\n";
                }
            }
            std::cout << "[  FAILED  ] " << full << " (" << result.failures.size()
                      << " failure" << (result.failures.size() > 1 ? "s" : "")
                      << ")\n";
        } else {
            ++passed;
            std::cout << "[       OK ] " << full << "\n";
        }
    }

    std::cout << "\n[==========] " << total << " test" << (total > 1 ? "s" : "")
              << " ran\n";
    std::cout << "[  PASSED  ] " << passed << "\n";
    if (failed > 0) {
        std::cout << "[  FAILED  ] " << failed << "\n";
    }
    if (crashed > 0) {
        std::cout << "[  CRASHED ] " << crashed << "\n";
    }

    return (failed + crashed) > 0 ? 1 : 0;
}

} // namespace debug::test

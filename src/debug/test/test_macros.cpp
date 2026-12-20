#include <debug/test/test_assertions.h>
#include <debug/assert.hpp>
#include <debug/stacktrace.hpp>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <regex>
#include <sstream>
#include <typeinfo>

namespace debug::test {

// ── 当前用例结果上下文 ──
thread_local test_result* g_current_result = nullptr;
thread_local bool g_stacktrace_enabled = true;

test_result* current_test_result() noexcept {
    return g_current_result;
}

void set_current_test_result(test_result* result) noexcept {
    g_current_result = result;
}

bool is_stacktrace_enabled() noexcept {
    return g_stacktrace_enabled;
}

void set_stacktrace_enabled(bool enabled) noexcept {
    g_stacktrace_enabled = enabled;
}

// ── 失败记录 ──
void record_failure(const assertion_result& result) {
    if (g_current_result) {
        g_current_result->failures.push_back(result);
    }
    // 即使无上下文也打印到 stderr，避免静默失败
    std::cerr << result.message << "\n";
    if (g_stacktrace_enabled && !result.stacktrace.empty()) {
        std::cerr << result.stacktrace << "\n";
    }
}

[[noreturn]] void record_fatal_failure(const assertion_result& result) {
    record_failure(result);
    throw fatal_exception(result.message);
}

// ── 内部辅助：构建带堆栈的失败结果 ──
namespace {

assertion_result make_failure(const std::string& message,
                              const char* file, int line) {
    assertion_result result;
    result.success = false;
    std::ostringstream oss;
    oss << message << "\n         at " << (file ? file : "?") << ":" << line;
    result.message = oss.str();

    if (g_stacktrace_enabled) {
        // 跳过本函数 + make_failure 调用方（expect_xxx_impl）+ 宏内部帧
        debug::stack_trace trace(3);
        result.stacktrace = trace.to_string();
    }
    return result;
}

} // anonymous namespace

// ── 内部辅助：尝试将字符串解析为 double，失败返回 false ──
namespace {

bool try_parse_double(const std::string& s, double& out) {
    try {
        size_t pos = 0;
        out = std::stod(s, &pos);
        // 要求整个字符串都是有效数值
        return pos == s.size();
    } catch (...) {
        return false;
    }
}

} // anonymous namespace

// ── 比较断言实现 ──
assertion_result expect_eq_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line) {
    if (actual1 == actual2) {
        return assertion_result{true, "", ""};
    }
    // 数值相等时做数值回退比较（处理 1.0 vs 1.0000 或科学计数法差异）
    double v1 = 0.0, v2 = 0.0;
    if (try_parse_double(actual1, v1) && try_parse_double(actual2, v2)) {
        if (v1 == v2) {
            return assertion_result{true, "", ""};
        }
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " == " << expr2
        << "\n  Actual: " << actual1 << " vs " << actual2;
    return make_failure(oss.str(), file, line);
}

assertion_result expect_ne_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line) {
    if (actual1 != actual2) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " != " << expr2
        << "\n  Actual: " << actual1 << " vs " << actual2;
    return make_failure(oss.str(), file, line);
}

assertion_result expect_lt_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line) {
    // 两边都能解析成数值时，必须走数值比较；绝不能再回退字典序。
    // 反例：DEBUG_EXPECT_LT(120004, 5000) 按字符串比较是 "120004" < "5000" → '1'<'5' → 真，
    // 会把「等满 120s 超时」误判成通过。字符串比较只在至少一边不是数值时才有意义。
    double v1 = 0.0, v2 = 0.0;
    if (try_parse_double(actual1, v1) && try_parse_double(actual2, v2)) {
        if (v1 < v2) {
            return assertion_result{true, "", ""};
        }
    } else if (actual1 < actual2) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " < " << expr2
        << "\n  Actual: " << actual1 << " vs " << actual2;
    return make_failure(oss.str(), file, line);
}

assertion_result expect_le_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line) {
    double v1 = 0.0, v2 = 0.0;
    if (try_parse_double(actual1, v1) && try_parse_double(actual2, v2)) {
        if (v1 <= v2) {
            return assertion_result{true, "", ""};
        }
    } else if (actual1 <= actual2) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " <= " << expr2
        << "\n  Actual: " << actual1 << " vs " << actual2;
    return make_failure(oss.str(), file, line);
}

assertion_result expect_gt_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line) {
    double v1 = 0.0, v2 = 0.0;
    if (try_parse_double(actual1, v1) && try_parse_double(actual2, v2)) {
        if (v1 > v2) {
            return assertion_result{true, "", ""};
        }
    } else if (actual1 > actual2) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " > " << expr2
        << "\n  Actual: " << actual1 << " vs " << actual2;
    return make_failure(oss.str(), file, line);
}

assertion_result expect_ge_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line) {
    double v1 = 0.0, v2 = 0.0;
    if (try_parse_double(actual1, v1) && try_parse_double(actual2, v2)) {
        if (v1 >= v2) {
            return assertion_result{true, "", ""};
        }
    } else if (actual1 >= actual2) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " >= " << expr2
        << "\n  Actual: " << actual1 << " vs " << actual2;
    return make_failure(oss.str(), file, line);
}

// ── 布尔断言实现 ──
assertion_result expect_true_impl(const std::string& expr, bool value,
                                  const char* file, int line) {
    if (value) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr << " is true\n  Actual: false";
    return make_failure(oss.str(), file, line);
}

assertion_result expect_false_impl(const std::string& expr, bool value,
                                   const char* file, int line) {
    if (!value) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr << " is false\n  Actual: true";
    return make_failure(oss.str(), file, line);
}

// ── 字符串断言实现 ──
assertion_result expect_str_eq_impl(const std::string& expr1, const std::string& expr2,
                                    const char* s1, const char* s2,
                                    const char* file, int line) {
    const char* a = s1 ? s1 : "";
    const char* b = s2 ? s2 : "";
    if (std::strcmp(a, b) == 0) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " == " << expr2
        << "\n  Actual: \"" << a << "\" vs \"" << b << "\"";
    return make_failure(oss.str(), file, line);
}

assertion_result expect_str_ne_impl(const std::string& expr1, const std::string& expr2,
                                    const char* s1, const char* s2,
                                    const char* file, int line) {
    const char* a = s1 ? s1 : "";
    const char* b = s2 ? s2 : "";
    if (std::strcmp(a, b) != 0) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: " << expr1 << " != " << expr2
        << "\n  Actual: \"" << a << "\" vs \"" << b << "\"";
    return make_failure(oss.str(), file, line);
}

// ── 浮点断言实现 ──
assertion_result expect_float_eq_impl(const std::string& expr1, const std::string& expr2,
                                      double v1, double v2, double eps,
                                      const char* file, int line) {
    if (std::fabs(v1 - v2) <= eps) {
        return assertion_result{true, "", ""};
    }
    std::ostringstream oss;
    oss << "Expected: |" << expr1 << " - " << expr2 << "| <= " << eps
        << "\n  Actual: |" << v1 << " - " << v2 << "| = " << std::fabs(v1 - v2);
    return make_failure(oss.str(), file, line);
}

// ── 异常断言实现 ──
assertion_result expect_throw_impl(void (*stmt)(), const char* stmt_text,
                                   const char* expected_type,
                                   const char* file, int line) {
    try {
        stmt();
    } catch (const std::exception& e) {
        // 简单按类型名子串匹配（例如 std::runtime_error）
        const char* actual = typeid(e).name();
        if (std::strstr(actual, expected_type) != nullptr) {
            return assertion_result{true, "", ""};
        }
        std::ostringstream oss;
        oss << "Expected: " << stmt_text << " throws " << expected_type
            << "\n  Actual: threw " << actual << " (" << e.what() << ")";
        return make_failure(oss.str(), file, line);
    } catch (...) {
        std::ostringstream oss;
        oss << "Expected: " << stmt_text << " throws " << expected_type
            << "\n  Actual: threw non-standard exception";
        return make_failure(oss.str(), file, line);
    }
    std::ostringstream oss;
    oss << "Expected: " << stmt_text << " throws " << expected_type
        << "\n  Actual: no exception thrown";
    return make_failure(oss.str(), file, line);
}

assertion_result expect_no_throw_impl(void (*stmt)(), const char* stmt_text,
                                      const char* file, int line) {
    try {
        stmt();
        return assertion_result{true, "", ""};
    } catch (const std::exception& e) {
        std::ostringstream oss;
        oss << "Expected: " << stmt_text << " does not throw"
            << "\n  Actual: threw " << typeid(e).name() << " (" << e.what() << ")";
        return make_failure(oss.str(), file, line);
    } catch (...) {
        std::ostringstream oss;
        oss << "Expected: " << stmt_text << " does not throw"
            << "\n  Actual: threw non-standard exception";
        return make_failure(oss.str(), file, line);
    }
}

// ── 死亡测试实现 ──

namespace {

// 死亡测试全局状态（单线程使用）
struct death_test_state {
    bool triggered = false;
    std::string message;
};

thread_local death_test_state g_death_state;

bool death_assert_handler(const char* expression,
                          const char* file,
                          int line,
                          const char* message) {
    g_death_state.triggered = true;
    std::ostringstream oss;
    oss << (message ? message : "assertion failed");
    if (expression && expression[0]) {
        oss << " (" << expression << ")";
    }
    if (file) {
        oss << " at " << file << ":" << line;
    }
    g_death_state.message = oss.str();
    // 继续执行，让 expect_death_impl 检测并安全返回
    return true;
}

} // anonymous namespace

assertion_result expect_death_impl(void (*stmt)(), const char* stmt_text,
                                   const char* expected_msg,
                                   const char* file, int line) {
    // 安装临时断言钩子
    auto* old_handler = ::debug::set_assert_handler(death_assert_handler);
    g_death_state.triggered = false;
    g_death_state.message.clear();

    try {
        stmt();
    } catch (...) {
        // 任何未处理异常都视为死亡触发
        g_death_state.triggered = true;
        if (g_death_state.message.empty()) {
            g_death_state.message = "unhandled exception";
        }
    }

    // 恢复旧处理器
    ::debug::set_assert_handler(old_handler);

    if (!g_death_state.triggered) {
        std::ostringstream oss;
        oss << "Expected: " << stmt_text << " dies"
            << "\n  Actual: did not die";
        return make_failure(oss.str(), file, line);
    }

    if (expected_msg && expected_msg[0] &&
        g_death_state.message.find(expected_msg) == std::string::npos) {
        std::ostringstream oss;
        oss << "Expected: " << stmt_text << " dies with message containing \""
            << expected_msg << "\""
            << "\n  Actual: died with \"" << g_death_state.message << "\"";
        return make_failure(oss.str(), file, line);
    }

    return assertion_result{true, "", ""};
}

} // namespace debug::test

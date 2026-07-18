#pragma once

/// @file test_assertions.h
/// @brief 断言宏族与底层实现声明

#include <debug/assert.hpp>

#include <sstream>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <vector>

namespace debug::test {

/// @brief 单个断言结果
struct assertion_result {
    bool success = true;
    std::string message;
    std::string stacktrace;
};

/// @brief 致命断言异常，ASSERT_* 失败后抛出
struct fatal_exception : public std::runtime_error {
    explicit fatal_exception(const std::string& msg) : std::runtime_error(msg) {}
};

/// @brief 当前用例结果上下文（运行器持有）
struct test_result {
    std::vector<assertion_result> failures;  ///< 非致命失败列表
    bool crashed = false;                    ///< 是否发生崩溃
    std::string crash_message;               ///< 崩溃描述信息
};

/// @brief 获取当前线程正在写入的测试结果（运行器设置）
test_result* current_test_result() noexcept;

/// @brief 设置当前线程的测试结果上下文
void set_current_test_result(test_result* result) noexcept;

/// @brief 记录一次非致命失败
void record_failure(const assertion_result& result);

/// @brief 记录一次致命失败并抛出 fatal_exception
[[noreturn]] void record_fatal_failure(const assertion_result& result);

/// @brief 判断当前是否启用堆栈输出
bool is_stacktrace_enabled() noexcept;

/// @brief 设置是否启用堆栈输出（运行器调用）
void set_stacktrace_enabled(bool enabled) noexcept;

// ── 比较断言底层实现 ──
assertion_result expect_eq_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line);
assertion_result expect_ne_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line);
assertion_result expect_lt_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line);
assertion_result expect_le_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line);
assertion_result expect_gt_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line);
assertion_result expect_ge_impl(const std::string& expr1, const std::string& expr2,
                                const std::string& actual1, const std::string& actual2,
                                const char* file, int line);

// ── 布尔/空/真值断言底层实现 ──
assertion_result expect_true_impl(const std::string& expr, bool value,
                                  const char* file, int line);
assertion_result expect_false_impl(const std::string& expr, bool value,
                                   const char* file, int line);

// ── 字符串断言底层实现 ──
assertion_result expect_str_eq_impl(const std::string& expr1, const std::string& expr2,
                                    const char* s1, const char* s2,
                                    const char* file, int line);
assertion_result expect_str_ne_impl(const std::string& expr1, const std::string& expr2,
                                    const char* s1, const char* s2,
                                    const char* file, int line);

// ── 浮点断言底层实现 ──
assertion_result expect_float_eq_impl(const std::string& expr1, const std::string& expr2,
                                      double v1, double v2, double eps,
                                      const char* file, int line);

// ── 异常与死亡测试底层实现 ──
assertion_result expect_throw_impl(void (*stmt)(), const char* stmt_text,
                                   const char* expected_type,
                                   const char* file, int line);
assertion_result expect_no_throw_impl(void (*stmt)(), const char* stmt_text,
                                      const char* file, int line);
assertion_result expect_death_impl(void (*stmt)(), const char* stmt_text,
                                   const char* expected_msg,
                                   const char* file, int line);

// ── 内部辅助：将任意值转为字符串 ──
template<typename T>
std::string debug_test_to_string(const T& value) {
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

} // namespace debug::test

// ── 通用比较宏实现 ──
#define _debug_test_record_expect(result)                                       \
    do {                                                                        \
        if (!(result).success) {                                                \
            ::debug::test::record_failure(result);                              \
        }                                                                       \
    } while (false)

#define _debug_test_record_assert(result)                                       \
    do {                                                                        \
        if (!(result).success) {                                                \
            ::debug::test::record_fatal_failure(result);                        \
        }                                                                       \
    } while (false)

#define _debug_expect_binary(op, a, b)                                          \
    do {                                                                        \
        const auto& _debug_a = (a);                                             \
        const auto& _debug_b = (b);                                             \
        auto _debug_res = ::debug::test::expect_##op##_impl(                    \
            #a, #b,                                                             \
            ::debug::test::debug_test_to_string(_debug_a),                      \
            ::debug::test::debug_test_to_string(_debug_b),                      \
            __FILE__, __LINE__);                                                \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define _debug_assert_binary(op, a, b)                                          \
    do {                                                                        \
        const auto& _debug_a = (a);                                             \
        const auto& _debug_b = (b);                                             \
        auto _debug_res = ::debug::test::expect_##op##_impl(                    \
            #a, #b,                                                             \
            ::debug::test::debug_test_to_string(_debug_a),                      \
            ::debug::test::debug_test_to_string(_debug_b),                      \
            __FILE__, __LINE__);                                                \
        _debug_test_record_assert(_debug_res);                                  \
    } while (false)

// ── 布尔断言 ──
#define DEBUG_EXPECT_TRUE(cond)                                                 \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_true_impl(                      \
            #cond, static_cast<bool>(cond), __FILE__, __LINE__);                \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define DEBUG_ASSERT_TRUE(cond)                                                 \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_true_impl(                      \
            #cond, static_cast<bool>(cond), __FILE__, __LINE__);                \
        _debug_test_record_assert(_debug_res);                                  \
    } while (false)

#define DEBUG_EXPECT_FALSE(cond)                                                \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_false_impl(                     \
            #cond, static_cast<bool>(cond), __FILE__, __LINE__);                \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define DEBUG_ASSERT_FALSE(cond)                                                \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_false_impl(                     \
            #cond, static_cast<bool>(cond), __FILE__, __LINE__);                \
        _debug_test_record_assert(_debug_res);                                  \
    } while (false)

// ── 比较断言 ──
#define DEBUG_EXPECT_EQ(a, b) _debug_expect_binary(eq, a, b)
#define DEBUG_EXPECT_NE(a, b) _debug_expect_binary(ne, a, b)
#define DEBUG_EXPECT_LT(a, b) _debug_expect_binary(lt, a, b)
#define DEBUG_EXPECT_LE(a, b) _debug_expect_binary(le, a, b)
#define DEBUG_EXPECT_GT(a, b) _debug_expect_binary(gt, a, b)
#define DEBUG_EXPECT_GE(a, b) _debug_expect_binary(ge, a, b)

#define DEBUG_ASSERT_EQ(a, b) _debug_assert_binary(eq, a, b)
#define DEBUG_ASSERT_NE(a, b) _debug_assert_binary(ne, a, b)
#define DEBUG_ASSERT_LT(a, b) _debug_assert_binary(lt, a, b)
#define DEBUG_ASSERT_LE(a, b) _debug_assert_binary(le, a, b)
#define DEBUG_ASSERT_GT(a, b) _debug_assert_binary(gt, a, b)
#define DEBUG_ASSERT_GE(a, b) _debug_assert_binary(ge, a, b)

// ── 字符串断言 ──
#define DEBUG_EXPECT_STREQ(a, b)                                                \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_str_eq_impl(                    \
            #a, #b, (a), (b), __FILE__, __LINE__);                              \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define DEBUG_ASSERT_STREQ(a, b)                                                \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_str_eq_impl(                    \
            #a, #b, (a), (b), __FILE__, __LINE__);                              \
        _debug_test_record_assert(_debug_res);                                  \
    } while (false)

#define DEBUG_EXPECT_STRNE(a, b)                                                \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_str_ne_impl(                    \
            #a, #b, (a), (b), __FILE__, __LINE__);                              \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define DEBUG_ASSERT_STRNE(a, b)                                                \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_str_ne_impl(                    \
            #a, #b, (a), (b), __FILE__, __LINE__);                              \
        _debug_test_record_assert(_debug_res);                                  \
    } while (false)

// ── 浮点断言 ──
#define DEBUG_EXPECT_FLOAT_EQ(a, b, eps)                                        \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_float_eq_impl(                  \
            #a, #b, static_cast<double>(a), static_cast<double>(b),             \
            static_cast<double>(eps), __FILE__, __LINE__);                      \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define DEBUG_ASSERT_FLOAT_EQ(a, b, eps)                                        \
    do {                                                                        \
        auto _debug_res = ::debug::test::expect_float_eq_impl(                  \
            #a, #b, static_cast<double>(a), static_cast<double>(b),             \
            static_cast<double>(eps), __FILE__, __LINE__);                      \
        _debug_test_record_assert(_debug_res);                                  \
    } while (false)

// ── 异常断言 ──
#define DEBUG_EXPECT_THROW(stmt, ex_type)                                       \
    do {                                                                        \
        auto _debug_lambda = []() { stmt; };                                   \
        auto _debug_res = ::debug::test::expect_throw_impl(                     \
            +_debug_lambda, #stmt, #ex_type, __FILE__, __LINE__);               \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

#define DEBUG_EXPECT_NO_THROW(stmt)                                             \
    do {                                                                        \
        auto _debug_lambda = []() { stmt; };                                   \
        auto _debug_res = ::debug::test::expect_no_throw_impl(                  \
            +_debug_lambda, #stmt, __FILE__, __LINE__);                         \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

// ── 死亡测试 ──
#define DEBUG_EXPECT_DEATH(stmt, msg)                                           \
    do {                                                                        \
        auto _debug_lambda = []() { stmt; };                                   \
        auto _debug_res = ::debug::test::expect_death_impl(                     \
            +_debug_lambda, #stmt, msg, __FILE__, __LINE__);                    \
        _debug_test_record_expect(_debug_res);                                  \
    } while (false)

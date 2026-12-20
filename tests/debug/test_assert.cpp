#include <debug/test.hpp>

#include <debug/assert.hpp>

#include <string>

namespace {

// ── 断言处理器调用记录（命名空间级全局，g_ 前缀，STANDARDS §1.1） ──
struct AssertRecord {
    int         calls        = 0;
    std::string expression;
    std::string file;
    int         line         = 0;
    std::string message;
};

AssertRecord g_record;

bool recording_handler(const char* expression, const char* file,
                       int line, const char* message) {
    ++g_record.calls;
    g_record.expression = expression ? expression : "";
    g_record.file       = file ? file : "";
    g_record.line       = line;
    g_record.message    = message ? message : "";
    return true; // 继续执行
}

void reset_record() {
    g_record = AssertRecord{};
}

} // namespace

// ── debug_assertion_failed 把字段原样传给已注册处理器 ──
DEBUG_TEST(assert_suite, handler_receives_fields) {
    reset_record();
    auto* old_handler = debug::set_assert_handler(recording_handler);

    debug::debug_assertion_failed("1 > 2", "fake.cpp", 42, "boom");

    DEBUG_EXPECT_EQ(g_record.calls, 1);
    DEBUG_EXPECT_STREQ(g_record.expression.c_str(), "1 > 2");
    DEBUG_EXPECT_STREQ(g_record.file.c_str(), "fake.cpp");
    DEBUG_EXPECT_EQ(g_record.line, 42);
    DEBUG_EXPECT_STREQ(g_record.message.c_str(), "boom");

    debug::set_assert_handler(old_handler); // 恢复现场，避免污染其它用例
}

// ── set_assert_handler 返回旧处理器，卸载后触发断言不崩溃也不回调 ──
DEBUG_TEST(assert_suite, set_handler_returns_previous_and_unload) {
    reset_record();
    auto* old_handler = debug::set_assert_handler(recording_handler);
    auto* previous = debug::set_assert_handler(nullptr); // 卸载
    DEBUG_EXPECT_TRUE(previous == recording_handler);

    debug::debug_assertion_failed("x", "f.cpp", 1, "m");
    DEBUG_EXPECT_EQ(g_record.calls, 0); // 槽位为空：函数直接返回（手册 §5 易错点）

    auto* restored = debug::set_assert_handler(old_handler); // 装回原处理器链
    DEBUG_EXPECT_TRUE(restored == nullptr);
}

// ── message 为空指针时处理器收到空串，不读野指针 ──
DEBUG_TEST(assert_suite, null_message_is_safe) {
    reset_record();
    auto* old_handler = debug::set_assert_handler(recording_handler);

    debug::debug_assertion_failed("expr", "file.cpp", 7, nullptr);

    DEBUG_EXPECT_EQ(g_record.calls, 1);
    DEBUG_EXPECT_TRUE(g_record.message.empty());

    debug::set_assert_handler(old_handler);
}

// ── DEBUG_ASSERT 宏：NDEBUG 下为空实现，仅 Debug 构建可测 ──
#ifndef NDEBUG
DEBUG_TEST(assert_suite, debug_assert_macro_fires_handler) {
    reset_record();
    auto* old_handler = debug::set_assert_handler(recording_handler);

    DEBUG_ASSERT(1 > 2, "macro should fire");

    DEBUG_EXPECT_EQ(g_record.calls, 1);
    DEBUG_EXPECT_STREQ(g_record.expression.c_str(), "1 > 2");
    DEBUG_EXPECT_STREQ(g_record.message.c_str(), "macro should fire");

    debug::set_assert_handler(old_handler);
}
#endif

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

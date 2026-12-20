#include <debug/test.hpp>

#include <debug/stacktrace.hpp>

#include <string>

// ── 栈捕获：Debug 捕获真实帧，Release（NDEBUG）按实现为空（手册 §4 对照表） ──
DEBUG_TEST(stacktrace_suite, capture_frames) {
    debug::stack_trace trace(0, 16);
#ifdef NDEBUG
    DEBUG_EXPECT_TRUE(trace.frames().empty());
    DEBUG_EXPECT_TRUE(trace.to_string().empty());
#else
    DEBUG_EXPECT_FALSE(trace.frames().empty());
    DEBUG_EXPECT_TRUE(trace.frames().size() <= 16);
    for (const auto& frame : trace.frames()) {
        DEBUG_EXPECT_TRUE(frame.address != nullptr);
    }
#endif
}

// ── to_string 输出按 "[index]" 帧序格式化（实现见 src/debug/stacktrace.cpp） ──
DEBUG_TEST(stacktrace_suite, to_string_format) {
    debug::stack_trace trace(0, 16);
    const std::string text = trace.to_string();
#ifdef NDEBUG
    DEBUG_EXPECT_TRUE(text.empty());
#else
    DEBUG_EXPECT_FALSE(text.empty());
    DEBUG_EXPECT_TRUE(text.find("[0]") != std::string::npos);
#endif
}

// ── print / print_stack_trace 冒烟：写 stderr，不崩溃即通过 ──
DEBUG_TEST(stacktrace_suite, print_smoke) {
    debug::stack_trace trace(1, 4);
    trace.print();
    debug::print_stack_trace(1);
#ifdef NDEBUG
    // Release 空实现同样不得崩溃
    DEBUG_EXPECT_TRUE(trace.frames().empty());
#else
    DEBUG_EXPECT_FALSE(trace.frames().empty());
#endif
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

#include <debug/debug_config.hpp>
#include <debug/env.hpp>
#include <debug/test.hpp>
#include <debug/test/asan_pipeline.hpp>
#include <debug/test/test_runner.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

void set_test_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

} // namespace

DEBUG_TEST(asan_pipeline, directive_parse_from_init) {
    char arg0[] = "test_asan_pipeline";
    char arg1[] = "ASAN-TEST-test_asan_pipeline";
    char arg2[] = "ASAN-TEST-";
    char arg3[] = "--debug_filter=sample.*";
    char* argv[] = {arg0, arg1, arg2, arg3, nullptr};
    int argc = 4;

    const debug::test::runner_config config = debug::test::init(&argc, argv);
    DEBUG_EXPECT_EQ(config.asan_test_target, std::string("test_asan_pipeline"));
    DEBUG_EXPECT_EQ(config.filter, std::string("sample.*"));
    DEBUG_EXPECT_EQ(argc, 2);
    DEBUG_EXPECT_STREQ(argv[1], "ASAN-TEST-");

    char* clean_argv[] = {arg0, nullptr};
    int clean_argc = 1;
    const debug::test::runner_config clean = debug::test::init(&clean_argc, clean_argv);
    DEBUG_EXPECT_TRUE(clean.asan_test_target.empty());
    DEBUG_EXPECT_EQ(clean_argc, 1);
}

DEBUG_TEST(asan_pipeline, report_detection) {
#if DSWY_ASAN_ACTIVE
    DEBUG_EXPECT_TRUE(debug::test::asan_contains_report(
        "==123==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x1234"));
    DEBUG_EXPECT_TRUE(debug::test::asan_contains_report(
        "ERROR: AddressSanitizer: stack-use-after-return"));
    DEBUG_EXPECT_FALSE(debug::test::asan_contains_report("[       OK ] sample.one"));
    DEBUG_EXPECT_FALSE(debug::test::asan_contains_report(""));
#endif
}

DEBUG_TEST(asan_pipeline, injected_fault_detection) {
#if DSWY_ASAN_ACTIVE
    // 由 CTest 的 test_asan_pipeline_injected 用例打开门控，避免普通运行递归自拉起。
    std::string gate;
    if (!mylib::debug::env_on(DSWY_ASAN_PIPELINE_TEST_LIVE, gate) || gate != "1") {
        return;
    }
    set_test_env(DSWY_ASAN_PIPELINE_TEST_LIVE, "0");
    DEBUG_EXPECT_TRUE(debug::test::asan_pipeline_installed());

    set_test_env(DSWY_ASAN_TEST_INJECT_REPORT, "0");
    const int clean_rc = debug::test::asan_run_parent_pipeline(
        "test_asan_pipeline", {"--debug_filter=asan_pipeline.directive_parse_from_init"});
    DEBUG_EXPECT_EQ(clean_rc, 0);

    set_test_env(DSWY_ASAN_TEST_INJECT_REPORT, "1");
    const int injected_rc = debug::test::asan_run_parent_pipeline(
        "test_asan_pipeline", {"--debug_filter=asan_pipeline.directive_parse_from_init"});
    DEBUG_EXPECT_EQ(injected_rc, 1);
    set_test_env(DSWY_ASAN_TEST_INJECT_REPORT, "0");
#endif
}

int main(int argc, char** argv) {
    const auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
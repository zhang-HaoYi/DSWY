// ==============================================================================
// test_rhi_compat_perf_legacy.cpp
// DSWY_PERF_TIMELINE 单一派生来源与 MYLIB_PERF_TIMELINE 旧键优先级验收。
//
// 本 TU 刻意先包含 include/rhi/debug/perf_timeline.h，再包含 debug_config.hpp，
// 以验证不同包含顺序下不会再出现双份派生/宏重定义；期望值由 CMake 以
// RHI_COMPAT_EXPECT_PERF_TIMELINE 注入（与 MYLIB_PERF_TIMELINE 同值）。
// ==============================================================================
#include "rhi/debug/perf_timeline.h"
#include "debug/debug_config.hpp"
#include "debug/test.hpp"

#ifndef RHI_COMPAT_EXPECT_PERF_TIMELINE
#  error "RHI_COMPAT_EXPECT_PERF_TIMELINE 必须由 CMake 注入"
#endif
#if !defined(DSWY_PERF_TIMELINE)
#  error "DSWY_PERF_TIMELINE 未由 debug_config.hpp 统合定义"
#endif
#if DSWY_PERF_TIMELINE != RHI_COMPAT_EXPECT_PERF_TIMELINE
#  error "DSWY_PERF_TIMELINE 必须优先采用外部 MYLIB_PERF_TIMELINE 旧键值"
#endif
#if MYLIB_PERF_TIMELINE != DSWY_PERF_TIMELINE
#  error "MYLIB_PERF_TIMELINE 旧别名必须与 DSWY_PERF_TIMELINE 同值"
#endif

DEBUG_TEST(rhi_compat_perf_legacy, old_key_priority_and_include_order) {
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_PERF_TIMELINE), static_cast<int>(RHI_COMPAT_EXPECT_PERF_TIMELINE));
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_PERF_TIMELINE), static_cast<int>(DSWY_PERF_TIMELINE));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}

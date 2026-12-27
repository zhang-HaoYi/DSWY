// test_cv_config.cpp
// CV 配置兼容验收：DSWY_*/MYLIB_* 宏别名、mylib 结果类型别名与诊断环境键优先级。

#include "CV/capture/screenshot/screenshot.h"
#include "CV/camera/realsense_camera.h"
#include "CV/gpu/gpu.h"
#include "debug/debug_config.hpp"
#include "debug/env.hpp"
#include "debug/test.hpp"
#include "dswy/result.hpp"

#include <cstdlib>
#include <string>
#include <type_traits>
#include <utility>

namespace {

void set_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value == nullptr ? "" : value);
#else
    if (value == nullptr) {
        unsetenv(name);
    } else {
        setenv(name, value, 1);
    }
#endif
}

} // namespace

DEBUG_TEST(cv_config, opencv_macro_alias) {
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_CV_HAS_OPENCV), static_cast<int>(DSWY_CV_HAS_OPENCV));
#if DSWY_CV_HAS_OPENCV
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_CV_HAS_OPENCV), 1);
#else
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_CV_HAS_OPENCV), 0);
#endif
}

DEBUG_TEST(cv_config, realsense_macro_alias) {
#if defined(DSWY_HAS_REALSENSE)
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_HAS_REALSENSE), 1);
#  if defined(MYLIB_HAS_REALSENSE)
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_HAS_REALSENSE), 1);
#  else
    DEBUG_ASSERT_TRUE(false);
#  endif
#else
    DEBUG_EXPECT_TRUE(true);
#endif
}

DEBUG_TEST(cv_config, debug_config_registered) {
    DEBUG_EXPECT_EQ(DSWY_DEBUG_CONFIG_LOADED, 1);
}

DEBUG_TEST(cv_config, env_key_constants) {
    DEBUG_EXPECT_STREQ(DSWY_CENSUS_DIAG, "DSWY_CENSUS_DIAG");
    DEBUG_EXPECT_STREQ(DSWY_CENSUS_DIAG_EVERY, "DSWY_CENSUS_DIAG_EVERY");
    DEBUG_EXPECT_STREQ(DSWY_SCREENSHOT_TEST_OUTPUT, "DSWY_SCREENSHOT_TEST_OUTPUT");
    DEBUG_EXPECT_STREQ(MYLIB_CENSUS_DIAG, "MYLIB_CENSUS_DIAG");
    DEBUG_EXPECT_STREQ(MYLIB_CENSUS_DIAG_EVERY, "MYLIB_CENSUS_DIAG_EVERY");
    DEBUG_EXPECT_STREQ(MYLIB_SCREENSHOT_TEST_OUTPUT, "MYLIB_SCREENSHOT_TEST_OUTPUT");
}

DEBUG_TEST(cv_config, env_canonical_key_preferred) {
    set_env(MYLIB_SCREENSHOT_TEST_OUTPUT, "legacy_out");
    set_env(DSWY_SCREENSHOT_TEST_OUTPUT, "canonical_out");
    std::string output;
    DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_SCREENSHOT_TEST_OUTPUT, output));
    DEBUG_EXPECT_STREQ(output.c_str(), "canonical_out");
    set_env(DSWY_SCREENSHOT_TEST_OUTPUT, nullptr);
    set_env(MYLIB_SCREENSHOT_TEST_OUTPUT, nullptr);
}

DEBUG_TEST(cv_config, env_legacy_key_fallback) {
    set_env(DSWY_SCREENSHOT_TEST_OUTPUT, nullptr);
    set_env(MYLIB_SCREENSHOT_TEST_OUTPUT, "legacy_out");
    std::string output;
    DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_SCREENSHOT_TEST_OUTPUT, output));
    DEBUG_EXPECT_STREQ(output.c_str(), "legacy_out");
    set_env(DSWY_SCREENSHOT_TEST_OUTPUT, nullptr);
    set_env(MYLIB_SCREENSHOT_TEST_OUTPUT, nullptr);
}

DEBUG_TEST(cv_config, census_diag_truth_table) {
    set_env(DSWY_CENSUS_DIAG, nullptr);
    set_env(MYLIB_CENSUS_DIAG, nullptr);
    DEBUG_EXPECT_FALSE(dswy::debug::env_on(DSWY_CENSUS_DIAG));
    set_env(MYLIB_CENSUS_DIAG, "1");
    DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_CENSUS_DIAG));
    set_env(DSWY_CENSUS_DIAG, "0");
    DEBUG_EXPECT_FALSE(dswy::debug::env_on(DSWY_CENSUS_DIAG));
    set_env(DSWY_CENSUS_DIAG, nullptr);
    set_env(MYLIB_CENSUS_DIAG, nullptr);
}

DEBUG_TEST(cv_config, gpu_convenience_header_visible) {
    static_assert(std::is_same_v<decltype(CV::gpu::initialize()), bool>);
    static_assert(std::is_same_v<decltype(CV::gpu::is_initialized()), bool>);
    static_assert(std::is_same_v<decltype(CV::gpu::get_current_backend()), CV::gpu::gpu_backend_type>);
    static_assert(std::is_same_v<
        decltype(CV::gpu::upscale(std::declval<const cv::Mat&>(), 1, 1)), cv::Mat>);
    DEBUG_EXPECT_TRUE((std::is_class_v<CV::gpu::GpuBackend>));
    DEBUG_EXPECT_TRUE((std::is_class_v<CV::gpu::ComputeManager>));
}

DEBUG_TEST(cv_config, result_type_alias) {
    static_assert(std::is_same_v<dswy::result<int>, mylib::result<int>>);
    static_assert(std::is_same_v<dswy::error_code, mylib::error_code>);
    const auto success = mylib::result<int>::success(7);
    DEBUG_ASSERT_TRUE(success.ok());
    DEBUG_EXPECT_EQ(success.value(), 7);
    const auto failure = dswy::result<void>::failure(dswy::error_code::unsupported, "unsupported");
    DEBUG_EXPECT_FALSE(failure.ok());
    DEBUG_EXPECT_TRUE(failure.error() == mylib::error_code::unsupported);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

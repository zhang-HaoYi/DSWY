// test_cv_gpu_header.cpp
// CV/gpu/gpu_backend.h 默认（header-only）分支的真实编译覆盖：
// 公开类 GpuBackend / ComputeManager 的声明、导出可见性与关键成员签名。
// 注意：本目标不链接 dswy_CV，避免 header-only 内联成员与库内 gpu_backend.obj
// 的重复定义（LNK2005）；全部断言为编译期类型/签名断言 + 运行期类型断言。

#include "CV/gpu/gpu_backend.h"
#include "debug/test.hpp"

#include <type_traits>
#include <utility>

static_assert(std::is_class_v<CV::gpu::GpuBackend>);
static_assert(std::is_default_constructible_v<CV::gpu::GpuBackend>);
static_assert(std::is_class_v<CV::gpu::ComputeManager>);
static_assert(std::is_same_v<
    decltype(CV::gpu::ComputeManager::instance()), CV::gpu::ComputeManager&>);
static_assert(std::is_same_v<
    decltype(std::declval<CV::gpu::GpuBackend&>().initialize()), bool>);
static_assert(std::is_same_v<
    decltype(std::declval<CV::gpu::GpuBackend&>().upscale(
        std::declval<const cv::Mat&>(), 1, 1)), cv::Mat>);
static_assert(std::is_same_v<
    decltype(std::declval<CV::gpu::ComputeManager&>().upscale(
        std::declval<const cv::Mat&>(), 1, 1)), cv::Mat>);
static_assert(std::is_same_v<
    decltype(CV::gpu::ComputeManager::instance().get_backend()), CV::gpu::GpuBackend&>);

DEBUG_TEST(cv_gpu_header, header_only_types_and_signatures) {
    DEBUG_EXPECT_TRUE((std::is_class_v<CV::gpu::GpuBackend>));
    DEBUG_EXPECT_TRUE((std::is_class_v<CV::gpu::ComputeManager>));
    DEBUG_EXPECT_TRUE((std::is_default_constructible_v<CV::gpu::GpuBackend>));
    DEBUG_EXPECT_TRUE(sizeof(CV::gpu::GpuBackend) > 0);
    DEBUG_EXPECT_TRUE(sizeof(CV::gpu::ComputeManager) > 0);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

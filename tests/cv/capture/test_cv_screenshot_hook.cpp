// tests/cv/capture/test_cv_screenshot_hook.cpp
// 联合聚合库 mylib_cv_screenshot_hook 验收测试：六 scheme 切换、范围透传、
// context* 注入、rhi 覆盖工厂经 TypeRegistry 分派。不依赖真实 GPU。
// 用 debug::test 框架；产物落 build/tests 目录（已被 .gitignore 的 build/ 覆盖）。

#include "debug/test.hpp"
#include "CV/capture/screenshot_hook/screenshot_hook.h"
#include "CV/capture/screenshot/screenshot.h"
#include "CV/capture/screenshot/screenshot_scheme.h"
#include "rhi/hook/rhi_hook_config.h"

#if RHI_HOOK_ENABLE
#include "rhi/hook/rhi_hook.h"
#include "rhi/hook/rhi_hook_types.h"
#endif

#include <cstdint>
#include <string>
#include <vector>

using CV::capture::screenshot::capture_request;
using CV::capture::screenshot::capture_scheme;
using CV::capture::screenshot::capture_scope;
using CV::capture::screenshot::strategy_registry;
namespace hook_api = CV::capture::screenshot_hook;

DEBUG_TEST(cv_screenshot_hook, install_overrides_is_idempotent) {
    const auto first = hook_api::install_rhi_overrides();
    DEBUG_EXPECT_TRUE(first.ok());
    DEBUG_EXPECT_TRUE(hook_api::rhi_overrides_installed());

    const auto second = hook_api::install_rhi_overrides();
    DEBUG_EXPECT_TRUE(second.ok());
    DEBUG_EXPECT_EQ(strategy_registry::strategy_count(), 6u);
    for (int value = 0; value < 6; ++value) {
        DEBUG_EXPECT_TRUE(strategy_registry::has_strategy(static_cast<capture_scheme>(value)));
    }
}

DEBUG_TEST(cv_screenshot_hook, six_schemes_are_selectable_via_unified_api) {
    // 同一 grab_screenshot API 传不同 scheme：六值均可分派并拿到可判定的 result。
    const capture_scheme schemes[] = {
        capture_scheme::gdi, capture_scheme::gdi_plus, capture_scheme::bitblt,
        capture_scheme::dx12, capture_scheme::opengl, capture_scheme::vulkan,
    };
    for (const auto scheme : schemes) {
        const auto result = hook_api::grab_screenshot(scheme, capture_scope::full());
        if (!result.ok()) {
            const int code = static_cast<int>(result.error());
            const bool known = code == static_cast<int>(mylib::error_code::unsupported) ||
                               code == static_cast<int>(mylib::error_code::io_error) ||
                               code == static_cast<int>(mylib::error_code::not_initialized);
            DEBUG_EXPECT_TRUE(known);
        }
    }
}

DEBUG_TEST(cv_screenshot_hook, rhi_scheme_uses_override_factory_not_builtin) {
    // 未注入 context 时，dx12/opengl/vulkan 经本库覆盖工厂返回其专属提示，
    // 而非 T1 内置 unsupported 工厂的提示——钉住覆盖工厂真被调用。
    hook_api::set_active_context(nullptr);
    for (const auto scheme : {capture_scheme::dx12, capture_scheme::opengl, capture_scheme::vulkan}) {
        const auto result = hook_api::grab_screenshot(scheme, capture_scope::full());
        DEBUG_EXPECT_FALSE(result.ok());
        if (!result.ok()) {
            DEBUG_EXPECT_EQ(static_cast<int>(result.error()),
                            static_cast<int>(mylib::error_code::unsupported));
            const std::string msg = result.message();
            DEBUG_EXPECT_TRUE(msg.find("rhi::context") != std::string::npos ||
                              msg.find("RHI_HOOK_ENABLE") != std::string::npos);
        }
    }
}

DEBUG_TEST(cv_screenshot_hook, context_injection_through_setter) {
    auto* fake = reinterpret_cast<rhi::context*>(static_cast<std::uintptr_t>(0x1234));
    hook_api::set_active_context(fake);
    DEBUG_EXPECT_TRUE(hook_api::get_active_context() == fake);
    hook_api::set_active_context(nullptr);
    DEBUG_EXPECT_TRUE(hook_api::get_active_context() == nullptr);
}

DEBUG_TEST(cv_screenshot_hook, scope_and_context_are_passed_to_dispatched_factory) {
    // 用 sentinel 覆盖 vulkan 键：验证窗口/全屏范围与注入的 context* 均透传到
    // 被分派的无参工厂。工厂无参，scope 由捕获请求参数传入，ctx 由进程槽读取。
    cv::Mat sentinel(2, 3, CV_8UC3, cv::Scalar(11, 22, 33));
    capture_scope::kind observed_kind = capture_scope::kind::full_screen;
    void* observed_handle = nullptr;
    rhi::context* observed_ctx = nullptr;
    int call_count = 0;

    const auto override_result = strategy_registry::register_strategy(
        capture_scheme::vulkan,
        [&](const capture_scope& scope) {
            ++call_count;
            observed_kind = scope.scope_kind;
            observed_handle = scope.handle;
            observed_ctx = hook_api::get_active_context();
            return mylib::result<cv::Mat>::success(sentinel.clone());
        },
        true);
    DEBUG_EXPECT_TRUE(override_result.ok());

    auto* fake = reinterpret_cast<rhi::context*>(static_cast<std::uintptr_t>(0x5678));
    const auto window = capture_scope::for_window(reinterpret_cast<void*>(0x9abc));
    const auto result = hook_api::grab_screenshot_with_context(
        capture_scheme::vulkan, window, fake);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(call_count, 1);
    DEBUG_EXPECT_EQ(static_cast<int>(observed_kind),
                    static_cast<int>(capture_scope::kind::window));
    DEBUG_EXPECT_TRUE(observed_handle == reinterpret_cast<void*>(0x9abc));
    DEBUG_EXPECT_TRUE(observed_ctx == fake);
    if (result.ok()) {
        DEBUG_EXPECT_EQ(result.value().rows, 2);
        DEBUG_EXPECT_EQ(result.value().cols, 3);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[0]), 11);
    }

    // 恢复：清掉注入槽，并把 vulkan 键重新交给本库的 rhi 覆盖工厂，
    // 避免哨兵覆盖影响同进程内后续用例。
    hook_api::set_active_context(nullptr);
    const auto restored = strategy_registry::register_strategy(
        capture_scheme::vulkan,
        [](const capture_scope&) {
            return mylib::result<cv::Mat>::failure(
                mylib::error_code::unsupported, "rhi::context 测试哨兵已释放");
        },
        true);
    DEBUG_EXPECT_TRUE(restored.ok());
}

DEBUG_TEST(cv_screenshot_hook, system_schemes_still_dispatch_through_t1) {
    // 联合构建下系统三值仍走 T1 内置实现：其错误信息不应含联合库覆盖工厂标记。
    // 有显示环境时 trio 通常返回 ok；无显示环境时返回 T1 的 io_error/unsupported，
    // 且信息不含本库覆盖工厂的 rhi 相关提示。
    for (const auto scheme : {capture_scheme::gdi, capture_scheme::gdi_plus, capture_scheme::bitblt}) {
        const auto result = hook_api::grab_screenshot(scheme, capture_scope::full());
        if (!result.ok()) {
            const std::string msg = result.message();
            DEBUG_EXPECT_TRUE(msg.find("rhi::context") == std::string::npos);
            DEBUG_EXPECT_TRUE(msg.find("RHI_HOOK_ENABLE") == std::string::npos);
        }
    }
}

DEBUG_TEST(cv_screenshot_hook, frame_number_monotonically_increases) {
    const auto a = hook_api::next_frame_number();
    const auto b = hook_api::next_frame_number();
    DEBUG_EXPECT_TRUE(b > a);
}

#if RHI_HOOK_ENABLE
DEBUG_TEST(cv_screenshot_hook, installed_hook_feeds_conversion_pipeline) {
    // 无 GPU 下用假钩子钉住完整 rhi 抓帧→cv::Mat 转换链路：
    // 注入 fake context，安装返回 2x1 BGRA 像素的 present 钩子，dx12 scheme
    // 应经覆盖工厂走钩子拿到帧并转成 BGR（验证颜色通道语义）。
    rhi::hook::frame_capture fake;
    fake.status = rhi::hook::capture_status::ok;
    fake.width = 2;
    fake.height = 1;
    fake.backend = rhi::backend_type::directx12;
    // 像素0 BGRA=(10,20,30,255) → BGR=(10,20,30)
    // 像素1 BGRA=(40,50,60,255) → BGR=(40,50,60)
    fake.pixels = {10, 20, 30, 255, 40, 50, 60, 255};

    rhi::hook::install_present_hook(
        [fake](rhi::context*, std::uint64_t) { return fake; });

    auto* fake_ctx = reinterpret_cast<rhi::context*>(static_cast<std::uintptr_t>(0x2468));
    const auto result = hook_api::grab_screenshot_with_context(
        capture_scheme::dx12, capture_scope::full(), fake_ctx);
    DEBUG_EXPECT_TRUE(result.ok());
    if (result.ok()) {
        DEBUG_EXPECT_EQ(result.value().rows, 1);
        DEBUG_EXPECT_EQ(result.value().cols, 2);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[0]), 10);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[1]), 20);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[2]), 30);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 1)[0]), 40);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 1)[2]), 60);
    }

    // 卸载钩子、清空注入槽，避免影响同进程后续用例。
    rhi::hook::install_present_hook(nullptr);
    hook_api::set_active_context(nullptr);
}
#endif

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

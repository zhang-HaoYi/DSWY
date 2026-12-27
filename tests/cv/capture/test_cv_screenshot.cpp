// tests/cv/capture/test_cv_screenshot.cpp
// CV 截图库验收测试：枚举齐全、字符串/键映射、软失败、范围参数、TypeRegistry 分派。
// 用 debug::test 框架；截图运行产物落 build/tests 目录（已被 .gitignore 的 build/ 覆盖）。

#include "debug/test.hpp"
#include "debug/debug_config.hpp"
#include "debug/env.hpp"
#include "CV/capture/screenshot/screenshot.h"
#include "CV/capture/screenshot/screenshot_scheme.h"
#include "runtime/thread_pool.hpp"

#include <opencv2/imgcodecs.hpp>

#include <cstdlib>
#include <string>

using CV::capture::screenshot::capture_scheme;
using CV::capture::screenshot::capture_scope;
using CV::capture::screenshot::strategy_registry;

DEBUG_TEST(cv_screenshot, enum_has_six_schemes) {
    // 六值齐全且互不相等（蛇形小写由源码审查覆盖）。
    const capture_scheme values[] = {
        capture_scheme::gdi, capture_scheme::gdi_plus, capture_scheme::bitblt,
        capture_scheme::dx12, capture_scheme::opengl, capture_scheme::vulkan,
    };
    for (int i = 0; i < 6; ++i) {
        for (int j = i + 1; j < 6; ++j) {
            DEBUG_EXPECT_NE(static_cast<int>(values[i]), static_cast<int>(values[j]));
        }
    }
    DEBUG_EXPECT_EQ(static_cast<int>(capture_scheme::gdi), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(capture_scheme::vulkan), 5);
}

DEBUG_TEST(cv_screenshot, scheme_string_roundtrip) {
    const char* names[] = {"gdi", "gdi_plus", "bitblt", "dx12", "opengl", "vulkan"};
    for (int i = 0; i < 6; ++i) {
        const auto scheme = static_cast<capture_scheme>(i);
        DEBUG_EXPECT_STREQ(CV::capture::screenshot::to_string(scheme), names[i]);
        capture_scheme parsed = capture_scheme::gdi;
        DEBUG_EXPECT_TRUE(CV::capture::screenshot::parse_scheme(names[i], parsed));
        DEBUG_EXPECT_EQ(static_cast<int>(parsed), i);
    }
    capture_scheme parsed = capture_scheme::gdi;
    DEBUG_EXPECT_FALSE(CV::capture::screenshot::parse_scheme("no_such_scheme", parsed));
}

DEBUG_TEST(cv_screenshot, registry_key_has_screenshot_prefix) {
    const char* names[] = {"gdi", "gdi_plus", "bitblt", "dx12", "opengl", "vulkan"};
    for (int i = 0; i < 6; ++i) {
        const auto scheme = static_cast<capture_scheme>(i);
        const std::string key = CV::capture::screenshot::registry_key(scheme);
        DEBUG_EXPECT_TRUE(key.rfind("screenshot.", 0) == 0);
        DEBUG_EXPECT_EQ(key, std::string("screenshot.") + names[i]);
    }
}

DEBUG_TEST(cv_screenshot, scope_full_and_window_are_orthogonal_to_scheme) {
    // 范围与 scheme 正交：每个 scheme 都能配全屏/窗口两种范围参数。
    const auto full = capture_scope::full();
    DEBUG_EXPECT_EQ(static_cast<int>(full.scope_kind),
                    static_cast<int>(capture_scope::kind::full_screen));
    DEBUG_EXPECT_TRUE(full.handle == nullptr);

    const auto window = capture_scope::for_window(reinterpret_cast<void*>(0x1234));
    DEBUG_EXPECT_EQ(static_cast<int>(window.scope_kind),
                    static_cast<int>(capture_scope::kind::window));
    DEBUG_EXPECT_TRUE(window.handle == reinterpret_cast<void*>(0x1234));

    for (int i = 0; i < 6; ++i) {
        const auto scheme = static_cast<capture_scheme>(i);
        CV::capture::screenshot::capture_request req;
        req.scheme = scheme;
        req.scope = full;
        DEBUG_EXPECT_EQ(static_cast<int>(req.scheme), i);
        req.scope = window;
        DEBUG_EXPECT_EQ(static_cast<int>(req.scope.scope_kind),
                        static_cast<int>(capture_scope::kind::window));
    }
}

DEBUG_TEST(cv_screenshot, type_registry_dispatch_presence) {
    // 六值均经 TypeRegistry 注册（无参工厂，键名带 screenshot. 前缀）。
    DEBUG_EXPECT_EQ(strategy_registry::strategy_count(), 6u);
    for (int i = 0; i < 6; ++i) {
        DEBUG_EXPECT_TRUE(strategy_registry::has_strategy(static_cast<capture_scheme>(i)));
    }
}

DEBUG_TEST(cv_screenshot, factory_override_is_dispatched) {
    // 钉住 C14：scheme 必须经 TypeRegistry 工厂分派，而非硬编码内置实现。
    // dx12 独立构建下内置恒 unsupported；覆盖其键为自定义工厂后，
    // grab_screenshot 必须返回该工厂的值（2x3 三通道 sentinel）。
    cv::Mat sentinel(2, 3, CV_8UC3, cv::Scalar(11, 22, 33));
    auto override_result = strategy_registry::register_strategy(
        capture_scheme::dx12,
        [sentinel](const capture_scope&) {
            return dswy::result<cv::Mat>::success(sentinel.clone());
        },
        true);
    DEBUG_EXPECT_TRUE(override_result.ok());

    const auto result = CV::capture::screenshot::grab_screenshot(
        capture_scheme::dx12, capture_scope::full());
    DEBUG_EXPECT_TRUE(result.ok());
    if (result.ok()) {
        DEBUG_EXPECT_EQ(result.value().rows, 2);
        DEBUG_EXPECT_EQ(result.value().cols, 3);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[0]), 11);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[1]), 22);
        DEBUG_EXPECT_EQ(static_cast<int>(result.value().at<cv::Vec3b>(0, 0)[2]), 33);
    }
}

DEBUG_TEST(cv_screenshot, grab_scheme_returns_supported_or_software_failure) {
    // 独立构建下：Windows 系统三值可抓屏（有显示环境时）或软失败；
    // rhi 三值与 Linux/非 WIN32 一律 unsupported。测试只断言返回可判定的 result，
    // 不把无显示环境的软失败当作缺陷。
    const auto result = CV::capture::screenshot::grab_screenshot(
        capture_scheme::vulkan, capture_scope::full());
    // 失败时错误码须为 unsupported（独立构建下 rhi 三值恒 unsupported）。
    if (!result.ok()) {
        DEBUG_EXPECT_EQ(static_cast<int>(result.error()),
                        static_cast<int>(dswy::error_code::unsupported));
    } else {
        DEBUG_EXPECT_TRUE(!result.value().empty());
    }
}

DEBUG_TEST(cv_screenshot, capture_full_screen_writes_artifact) {
    // 有显示环境时抓一张全屏图并落 build/tests 目录（已被 .gitignore 的 build/ 覆盖）。
    // 无显示环境/软失败时不判失败，只记录原因。
    const auto result = CV::capture::screenshot::grab_screenshot(
        capture_scheme::gdi, capture_scope::full());
    if (result.ok() && !result.value().empty()) {
        // 规范键优先；未设置或为空时由 env_on 显式回退 MYLIB_SCREENSHOT_TEST_OUTPUT 旧键
        std::string output;
        if (!dswy::debug::env_on(DSWY_SCREENSHOT_TEST_OUTPUT, output)) {
            output = "build/tests";
        }
        const std::string path = output + "/test_cv_screenshot_full.bmp";
        const bool written = cv::imwrite(path, result.value());
        DEBUG_EXPECT_TRUE(written);
    } else {
        // 软失败属合法路径（无显示环境或不支持），不把环境限制当缺陷。
        DEBUG_EXPECT_TRUE(result.error() == dswy::error_code::unsupported ||
                          result.error() == dswy::error_code::io_error ||
                          result.error() == dswy::error_code::not_initialized);
    }
}

DEBUG_TEST(cv_screenshot, async_guard_when_pool_not_initialized) {
    // 线程池未初始化时异步入口返回无效句柄（不自行 init）；
    // 已初始化时返回有效句柄。两种情况下调用本身都不抛异常。
    CV::capture::screenshot::capture_request req;
    req.scheme = capture_scheme::gdi;
    req.scope = capture_scope::full();
    const bool pool_ready = runtime::get_pool().is_initialized();
    const auto frame = CV::capture::screenshot::grab_screenshot_async(req);
    DEBUG_EXPECT_EQ(frame.valid(), pool_ready);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

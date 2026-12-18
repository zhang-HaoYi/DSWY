/**
 * @file screenshot_unsupported.cpp
 * @brief 无 OpenCV 或非 WIN32 平台软失败实现
 *
 * 接口存在但所有 scheme 均返回 unsupported，输出空 cv::Mat。
 * 不引入 X11 依赖，不引用任何平台截图 SDK。
 * 本 TU 仅在无 OpenCV 或非 _WIN32 下参与构建（与 Windows 真路径布尔互补）。
 */

#include "CV/capture/screenshot/screenshot.h"

#if !defined(_WIN32) || !MYLIB_CV_HAS_OPENCV

#include "runtime/registry/type_registry.hpp"
#include "runtime/thread_pool.hpp"

#include <future>
#include <utility>

namespace CV::capture::screenshot {

namespace {

// 无参工厂类型：与 register_strategy 写入的工厂一致，供 TypeRegistry 分派。
using capture_factory =
    std::function<mylib::result<cv::Mat>(const capture_scope&)>;

// 无 OpenCV 或非 WIN32 下所有 scheme 的工厂恒 unsupported 软失败（不引 X11）。
capture_factory make_unsupported_factory() {
    return [](const capture_scope&) {
        return mylib::result<cv::Mat>::failure(
            mylib::error_code::unsupported,
            "系统截图需要 OpenCV 且仅支持 Windows 平台（当前无 OpenCV 或非 WIN32，未引入 X11）");
    };
}

// 无 OpenCV 或非 Windows 下把六值工厂注册进 TypeRegistry，scheme 统一经 create_typed 分派。
bool ensure_registered() {
    static bool registered = [] {
        auto& registry = runtime::registry::type_registry_index();
        auto factory = make_unsupported_factory();
        for (int value = 0; value < 6; ++value) {
            const auto scheme = static_cast<capture_scheme>(value);
            registry.register_creator(
                registry_key(scheme),
                [factory]() -> std::shared_ptr<void> {
                    return std::make_shared<capture_factory>(factory);
                },
                true);
        }
        return true;
    }();
    return registered;
}

mylib::result<cv::Mat> dispatch(capture_scheme scheme,
                                 const capture_scope& scope) {
    ensure_registered();
    auto& registry = runtime::registry::type_registry_index();
    auto factory = registry.create_typed<capture_factory>(registry_key(scheme));
    if (!factory.ok()) {
        return mylib::result<cv::Mat>::failure(factory.error(), factory.message());
    }
    if (!(*factory.value())) {
        return mylib::result<cv::Mat>::failure(mylib::error_code::internal_error,
                                                "scheme 工厂为空");
    }
    return (*factory.value())(scope);
}

}  // namespace

mylib::result<cv::Mat> grab_screenshot(const capture_request& request) {
    return dispatch(request.scheme, request.scope);
}

mylib::result<cv::Mat> grab_screenshot(capture_scheme scheme,
                                        const capture_scope& scope) {
    capture_request request;
    request.scheme = scheme;
    request.scope = scope;
    return grab_screenshot(request);
}

async_frame grab_screenshot_async(const capture_request& request) {
    ensure_registered();
    if (!runtime::get_pool().is_initialized()) {
        return async_frame();
    }
    auto token = runtime::get_pool().submit(
        [request]() { return grab_screenshot(request); });
    return async_frame(std::make_shared<async_frame::token_type>(std::move(token)));
}

mylib::result<void> strategy_registry::register_strategy(
    capture_scheme scheme,
    std::function<mylib::result<cv::Mat>(const capture_scope&)> factory,
    bool overwrite) {
    if (!factory) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "截图策略工厂为空");
    }
    ensure_registered();
    return runtime::registry::type_registry_index().register_creator(
        registry_key(scheme),
        [factory]() -> std::shared_ptr<void> {
            return std::make_shared<
                std::function<mylib::result<cv::Mat>(const capture_scope&)>>(factory);
        },
        overwrite);
}

bool strategy_registry::has_strategy(capture_scheme scheme) {
    ensure_registered();
    return runtime::registry::type_registry_index().has(registry_key(scheme));
}

std::size_t strategy_registry::strategy_count() {
    ensure_registered();
    std::size_t count = 0;
    for (int value = 0; value < 6; ++value) {
        if (runtime::registry::type_registry_index().has(
                registry_key(static_cast<capture_scheme>(value)))) {
            ++count;
        }
    }
    return count;
}

}  // namespace CV::capture::screenshot

#endif  // !defined(_WIN32) || !MYLIB_CV_HAS_OPENCV

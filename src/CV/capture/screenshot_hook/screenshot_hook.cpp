// ==============================================================================
// screenshot_hook.cpp - CV 与 rhi::hook 联合截图聚合入口
// ==============================================================================
// 方案：docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md
// §6 T3 / C5 / C9 / C14；用户裁定 Q2（同一 API 仅传不同 scheme 即切换六值）。
//
// 本 TU 不含任何业务桥接实现（C9）：系统三值直接转发 T1 的 grab_screenshot；
// rhi 三值经 strategy_registry::register_strategy(overwrite=true) 覆盖为「调
// rhi present 钩子抓帧转 cv::Mat」的无参工厂。工厂无参，context* 经进程级原子
// 槽 set_active_context 注入（参照 rhi::context_provider_slot / active_device）。
// 六 scheme 统一经 T1 的 TypeRegistry 工厂分派，键名沿用 screenshot. 前缀。
//
// RHI_HOOK_ENABLE 关闭态（Release / MYLIB_DEBUG_LAYER=OFF）：钩子整头为空，
// 本 TU 的 rhi 调用全部在 #if 内，关闭态覆盖工厂仍注册、但走软失败分支
// 返回 unsupported，不产生对钩子符号的引用（编译通过）。
// ==============================================================================

#include "CV/capture/screenshot_hook/screenshot_hook.h"

#include "CV/capture/screenshot/screenshot.h"
#include "CV/capture/screenshot/screenshot_scheme.h"
#include "rhi/hook/rhi_hook_config.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>

#if RHI_HOOK_ENABLE
#include "rhi/hook/rhi_hook.h"
#include "rhi/hook/rhi_hook_types.h"
#include "rhi/types.h"
#endif

namespace CV {
namespace capture {
namespace screenshot_hook {

namespace {

std::once_flag g_install_once;
bool g_installed = false;
bool g_install_error = false;
std::atomic<std::uint64_t> g_frame_counter{0};

mylib::result<cv::Mat> soft_failure(const char* reason) {
    return mylib::result<cv::Mat>::failure(mylib::error_code::unsupported, reason);
}

#if RHI_HOOK_ENABLE
bool scheme_to_backend(capture_scheme scheme, rhi::backend_type& out) {
    switch (scheme) {
        case capture_scheme::dx12:   out = rhi::backend_type::directx12; return true;
        case capture_scheme::opengl: out = rhi::backend_type::opengl; return true;
        case capture_scheme::vulkan: out = rhi::backend_type::vulkan; return true;
        default: return false;
    }
}
#endif

// 无参覆盖工厂：从进程级注入槽取 context*，按 scheme 映射后端，安装默认钩子
// 并抓一帧 present 快照，再把后端原生像素（BGRA/RGBA 8 位）转成 BGR cv::Mat。
mylib::result<cv::Mat> rhi_capture_factory(capture_scheme scheme,
                                           const capture_scope& /*scope*/) {
#if RHI_HOOK_ENABLE
    rhi::context* ctx = get_active_context();
    rhi::backend_type backend = rhi::backend_type::none;
    if (ctx == nullptr || !scheme_to_backend(scheme, backend)) {
        return soft_failure("联合截图需要注入有效的 rhi::context 与后端 scheme");
    }

    // 尊重宿主已显式安装的钩子（默认透明、显式安装纪律）：已有钩子直接用；
    // 否则按 scheme 后端安装默认钩子。Vulkan swapchain 未实现，install_default_hook
    // 恒返回 false，走软失败。
    if (!rhi::hook::is_present_hook_installed() &&
        !rhi::hook::install_default_hook(backend)) {
        return soft_failure("该后端无可用 present 抓帧钩子（Vulkan 或未注册后端）");
    }

    const std::uint64_t frame_number = next_frame_number();
    const rhi::hook::frame_capture frame =
        rhi::hook::capture_present_frame(ctx, frame_number);
    if (frame.status != rhi::hook::capture_status::ok ||
        frame.width == 0 || frame.height == 0 ||
        frame.pixels.size() < static_cast<std::size_t>(frame.width) *
                                  static_cast<std::size_t>(frame.height) * 4u) {
        return soft_failure("rhi present 抓帧未返回可用像素");
    }

#if !MYLIB_CV_HAS_OPENCV
    return soft_failure("本构型无 OpenCV，无法交付 cv::Mat");
#else
    const int width = static_cast<int>(frame.width);
    const int height = static_cast<int>(frame.height);
    cv::Mat image(height, width, CV_8UC3);
    // 后端原生布局为 BGRA（DX12）或 RGBA（GL）8 位；两源通道顺序不同，
    // 这里按 backend 选源通道并转成 BGR 目标通道，避免颜色错置。
    const bool bgra_source = (frame.backend == rhi::backend_type::directx12);
    for (int row = 0; row < height; ++row) {
        const std::uint8_t* src =
            frame.pixels.data() + static_cast<std::size_t>(row) * width * 4u;
        std::uint8_t* dst = image.ptr<std::uint8_t>(row);
        for (int col = 0; col < width; ++col) {
            const std::uint8_t b = bgra_source ? src[col * 4u + 0u] : src[col * 4u + 2u];
            const std::uint8_t g = src[col * 4u + 1u];
            const std::uint8_t r = bgra_source ? src[col * 4u + 2u] : src[col * 4u + 0u];
            dst[col * 3u + 0u] = b;
            dst[col * 3u + 1u] = g;
            dst[col * 3u + 2u] = r;
        }
    }
    return mylib::result<cv::Mat>::success(std::move(image));
#endif
#else
    (void)scheme;
    return soft_failure("RHI_HOOK_ENABLE=0：钩子整头为空，联合截图走软失败分支");
#endif
}

}  // namespace

void set_active_context(rhi::context* ctx) noexcept {
    active_context_slot().store(ctx, std::memory_order_release);
}

rhi::context* get_active_context() noexcept {
    return active_context_slot().load(std::memory_order_acquire);
}

std::uint64_t next_frame_number() noexcept {
    return g_frame_counter.fetch_add(1, std::memory_order_relaxed) + 1u;
}

bool rhi_overrides_installed() noexcept {
    return g_installed;
}

mylib::result<void> install_rhi_overrides() {
    std::call_once(g_install_once, [] {
        const capture_scheme rhi_schemes[] = {
            capture_scheme::dx12,
            capture_scheme::opengl,
            capture_scheme::vulkan,
        };
        for (const auto scheme : rhi_schemes) {
            const auto result = screenshot::strategy_registry::register_strategy(
                scheme,
                [scheme](const capture_scope& scope) {
                    return rhi_capture_factory(scheme, scope);
                },
                true);
            if (!result.ok()) {
                g_install_error = true;
                return;
            }
        }
        g_installed = true;
    });
    if (g_install_error) {
        return mylib::result<void>::failure(mylib::error_code::internal_error,
                                            "安装 rhi scheme 覆盖工厂失败");
    }
    return mylib::result<void>::success();
}

mylib::result<cv::Mat> grab_screenshot(const capture_request& request) {
    const auto setup = install_rhi_overrides();
    if (!setup.ok()) {
        return mylib::result<cv::Mat>::failure(setup.error(), setup.message());
    }
    return screenshot::grab_screenshot(request);
}

mylib::result<cv::Mat> grab_screenshot(capture_scheme scheme,
                                       const capture_scope& scope) {
    capture_request request;
    request.scheme = scheme;
    request.scope = scope;
    return screenshot_hook::grab_screenshot(request);
}

mylib::result<cv::Mat> grab_screenshot_with_context(capture_scheme scheme,
                                                    const capture_scope& scope,
                                                    rhi::context* ctx) {
    set_active_context(ctx);
    return screenshot_hook::grab_screenshot(scheme, scope);
}

}  // namespace screenshot_hook
}  // namespace capture
}  // namespace CV

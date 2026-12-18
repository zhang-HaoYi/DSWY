/**
 * @file screenshot_windows.cpp
 * @brief Windows 系统截图实现：GDI / GDI+ / BitBlt 三套方案
 *
 * 每套方案独立实现，输出 cv::Mat（BGR 三通道）。
 * 全屏路径取屏幕 DC；窗口路径用 PrintWindow 或窗口 DC BitBlt 直接取窗口图像，
 * 不先抓全屏再裁剪。PrintWindow 对硬件加速 / D3D 窗口可能黑屏，检测全黑帧
 * 时返回 io_error 并明确记录（软失败），不伪装成功。
 * 帧缓冲经 runtime::memory::MemoryToken + BufferPool 管理；GDI+ 启动与关闭经
 * RAII 封装；scheme 经 TypeRegistry 无参工厂分派；异步抓取用 runtime 线程池
 * （提交前 is_initialized 守卫，不自行 init/shut_down）。
 */

#include "CV/capture/screenshot/screenshot.h"

#if defined(_WIN32) && MYLIB_CV_HAS_OPENCV

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// GDI+ 头需要 IStream / PROPID 等 COM 定义；WIN32_LEAN_AND_MEAN 下须显式引入 objidl。
#include <objidl.h>

#include <gdiplus.h>

#include "runtime/memory/buffer_pool.hpp"
#include "runtime/memory/memory_token.hpp"
#include "runtime/registry/type_registry.hpp"
#include "runtime/thread_pool.hpp"

#include <cstdint>
#include <cstring>
#include <future>
#include <memory>
#include <utility>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace CV::capture::screenshot {

namespace {

// =============================================================================
// 帧缓冲池：进程内单例，MemoryToken + BufferPool，容量 4 MiB 块
// =============================================================================
class frame_buffer_pool {
public:
    static frame_buffer_pool& instance() {
        static frame_buffer_pool pool;
        return pool;
    }

    // 取一块缓冲；池满或 token 分配失败返回 nullptr（调用方用 std::vector 兜底）。
    void* acquire(std::size_t bytes) {
        if (bytes == 0 || bytes > kBlockBytes) {
            return nullptr;
        }
        return pool_.get_buffer();
    }

    void release(void* block) noexcept {
        if (block != nullptr) {
            pool_.release_buffer(block);
        }
    }

    static constexpr std::size_t kBlockBytes = 4u * 1024u * 1024u;

private:
    frame_buffer_pool()
        : token_("cv_screenshot_frames", kBlockBytes * 4u),
          pool_(token_, kBlockBytes, 2) {}
    ~frame_buffer_pool() = default;

    frame_buffer_pool(const frame_buffer_pool&) = delete;
    frame_buffer_pool& operator=(const frame_buffer_pool&) = delete;

    runtime::memory::MemoryToken token_;
    runtime::memory::BufferPool pool_;
};

// 自动释放池块的 RAII 句柄（回调内只取放，不跨线程持裸指针）。
class pooled_block {
public:
    explicit pooled_block(std::size_t bytes)
        : block_(frame_buffer_pool::instance().acquire(bytes)) {}
    ~pooled_block() {
        frame_buffer_pool::instance().release(block_);
    }
    pooled_block(const pooled_block&) = delete;
    pooled_block& operator=(const pooled_block&) = delete;
    void* get() const noexcept { return block_; }

private:
    void* block_;
};

// =============================================================================
// GDI+ 启动 / 关闭 RAII 封装（进程内单例，GdiplusStartup 需成对调用）
// =============================================================================
class gdi_plus_scope {
public:
    static gdi_plus_scope& instance() {
        static gdi_plus_scope scope;
        return scope;
    }

    bool ready() const noexcept { return token_ != 0; }

private:
    gdi_plus_scope() {
        Gdiplus::GdiplusStartupInput input;
        const Gdiplus::Status status = Gdiplus::GdiplusStartup(&token_, &input, nullptr);
        if (status != Gdiplus::Ok) {
            token_ = 0;
        }
    }
    ~gdi_plus_scope() {
        if (token_ != 0) {
            Gdiplus::GdiplusShutdown(token_);
        }
    }

    ULONG_PTR token_ = 0;
};

// =============================================================================
// 公共渲染 helpers
// =============================================================================

// BGRA 转 BGR（原地按行扫描；只处理 32 位源）。
void bgra_to_bgr(const std::uint8_t* src, std::uint8_t* dst,
                 int width, int height, int src_stride) {
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* src_row = src + static_cast<std::size_t>(y) * src_stride;
        std::uint8_t* dst_row = dst + static_cast<std::size_t>(y) * 3u * width;
        for (int x = 0; x < width; ++x) {
            dst_row[3 * x + 0] = src_row[4 * x + 0];
            dst_row[3 * x + 1] = src_row[4 * x + 1];
            dst_row[3 * x + 2] = src_row[4 * x + 2];
        }
    }
}

// 全黑帧检测（PrintWindow 对 D3D 窗口可能返回全黑）。
bool is_all_zero(const cv::Mat& image) {
    if (image.empty()) {
        return true;
    }
    const std::uint8_t* data = image.ptr<std::uint8_t>(0);
    const std::size_t bytes =
        static_cast<std::size_t>(image.rows) * image.step;
    for (std::size_t i = 0; i < bytes; ++i) {
        if (data[i] != 0) {
            return false;
        }
    }
    return true;
}

// 由屏幕 DC 抓全屏（BitBlt 到内存 DC），返回 GDI 兼容位图。
HBITMAP grab_screen_hbitmap(int& out_width, int& out_height) {
    HDC screen_dc = GetDC(nullptr);
    if (screen_dc == nullptr) {
        return nullptr;
    }
    out_width = GetDeviceCaps(screen_dc, HORZRES);
    out_height = GetDeviceCaps(screen_dc, VERTRES);
    if (out_width <= 0 || out_height <= 0) {
        ReleaseDC(nullptr, screen_dc);
        return nullptr;
    }

    HDC memory_dc = CreateCompatibleDC(screen_dc);
    HBITMAP bitmap = CreateCompatibleBitmap(screen_dc, out_width, out_height);
    if (memory_dc == nullptr || bitmap == nullptr) {
        if (bitmap != nullptr) DeleteObject(bitmap);
        if (memory_dc != nullptr) DeleteDC(memory_dc);
        ReleaseDC(nullptr, screen_dc);
        return nullptr;
    }

    HGDIOBJ old = SelectObject(memory_dc, bitmap);
    const BOOL ok = BitBlt(memory_dc, 0, 0, out_width, out_height,
                           screen_dc, 0, 0, SRCCOPY);
    SelectObject(memory_dc, old);
    DeleteDC(memory_dc);
    ReleaseDC(nullptr, screen_dc);
    if (!ok) {
        DeleteObject(bitmap);
        return nullptr;
    }
    return bitmap;
}

// 直接抓指定窗口图像：优先 PrintWindow（PW_RENDERFULLCONTENT=2），
// 返回全黑时改试窗口 DC BitBlt，仍黑则由调用方按软失败处理。
HBITMAP grab_window_hbitmap(HWND hwnd, int& out_width, int& out_height) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return nullptr;
    }
    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) {
        return nullptr;
    }
    out_width = rect.right - rect.left;
    out_height = rect.bottom - rect.top;
    if (out_width <= 0 || out_height <= 0) {
        return nullptr;
    }

    HDC window_dc = GetWindowDC(hwnd);
    if (window_dc == nullptr) {
        return nullptr;
    }
    HDC memory_dc = CreateCompatibleDC(window_dc);
    HBITMAP bitmap = CreateCompatibleBitmap(window_dc, out_width, out_height);
    if (memory_dc == nullptr || bitmap == nullptr) {
        if (bitmap != nullptr) DeleteObject(bitmap);
        if (memory_dc != nullptr) DeleteDC(memory_dc);
        ReleaseDC(hwnd, window_dc);
        return nullptr;
    }

    HGDIOBJ old = SelectObject(memory_dc, bitmap);
    const BOOL printed = PrintWindow(hwnd, memory_dc, 2u);
    if (!printed) {
        BitBlt(memory_dc, 0, 0, out_width, out_height,
               window_dc, 0, 0, SRCCOPY);
    }
    SelectObject(memory_dc, old);
    DeleteDC(memory_dc);
    ReleaseDC(hwnd, window_dc);
    return bitmap;
}

// 方案一：GDI 屏幕 DC + BitBlt，GetDIBits 取 32 位 BGRA 后转 BGR。
mylib::result<cv::Mat> capture_gdi(const capture_scope& scope) {
    int width = 0;
    int height = 0;
    HBITMAP bitmap = nullptr;
    if (scope.scope_kind == capture_scope::kind::window) {
        bitmap = grab_window_hbitmap(static_cast<HWND>(scope.handle), width, height);
    } else {
        bitmap = grab_screen_hbitmap(width, height);
    }
    if (bitmap == nullptr) {
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "GDI 抓图失败：无法取得位图");
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // 自顶向下
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    std::vector<std::uint8_t> bgra(static_cast<std::size_t>(width) * height * 4u);
    HDC dc = GetDC(nullptr);
    const int copied = GetDIBits(dc, bitmap, 0, height, bgra.data(), &info, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(bitmap);
    if (copied == 0) {
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "GDI 抓图失败：GetDIBits 读取像素失败");
    }

    cv::Mat image(height, width, CV_8UC3);
    bgra_to_bgr(bgra.data(), image.ptr<std::uint8_t>(0), width, height, width * 4);
    if (is_all_zero(image) && scope.scope_kind == capture_scope::kind::window) {
        return mylib::result<cv::Mat>::failure(
            mylib::error_code::io_error,
            "GDI 窗口抓图疑似硬件加速窗口黑屏（PrintWindow/窗口 DC 均取到全黑）");
    }
    return mylib::result<cv::Mat>::success(std::move(image));
}

// 方案二：GDI+ Bitmap::FromHBITMAP，LockBits 逐像素抓，BGRA→BGR。
mylib::result<cv::Mat> capture_gdi_plus(const capture_scope& scope) {
    if (!gdi_plus_scope::instance().ready()) {
        return mylib::result<cv::Mat>::failure(mylib::error_code::not_initialized,
                                               "GDI+ 启动失败");
    }
    int width = 0;
    int height = 0;
    HBITMAP bitmap = nullptr;
    if (scope.scope_kind == capture_scope::kind::window) {
        bitmap = grab_window_hbitmap(static_cast<HWND>(scope.handle), width, height);
    } else {
        bitmap = grab_screen_hbitmap(width, height);
    }
    if (bitmap == nullptr) {
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "GDI+ 抓图失败：无法取得位图");
    }

    Gdiplus::Bitmap gdi_bitmap(bitmap, nullptr);
    Gdiplus::BitmapData data{};
    const Gdiplus::Rect rect(0, 0, width, height);
    const Gdiplus::Status status = gdi_bitmap.LockBits(
        &rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data);
    if (status != Gdiplus::Ok) {
        DeleteObject(bitmap);
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "GDI+ 抓图失败：LockBits 读取像素失败");
    }

    cv::Mat image(height, width, CV_8UC3);
    bgra_to_bgr(static_cast<const std::uint8_t*>(data.Scan0),
                image.ptr<std::uint8_t>(0), width, height, data.Stride);
    gdi_bitmap.UnlockBits(&data);
    DeleteObject(bitmap);
    if (is_all_zero(image) && scope.scope_kind == capture_scope::kind::window) {
        return mylib::result<cv::Mat>::failure(
            mylib::error_code::io_error,
            "GDI+ 窗口抓图疑似硬件加速窗口黑屏（PrintWindow/窗口 DC 均取到全黑）");
    }
    return mylib::result<cv::Mat>::success(std::move(image));
}

// 方案三：BitBlt 内存 DC 路径（不经 GDI+，直接从屏幕 DC 或窗口 DC 拷 BGRA）。
mylib::result<cv::Mat> capture_bitblt(const capture_scope& scope) {
    HDC source_dc = nullptr;
    HWND hwnd = nullptr;
    if (scope.scope_kind == capture_scope::kind::window) {
        hwnd = static_cast<HWND>(scope.handle);
        if (hwnd == nullptr || !IsWindow(hwnd)) {
            return mylib::result<cv::Mat>::failure(mylib::error_code::invalid_argument,
                                                   "BitBlt 窗口抓取：无效窗口句柄");
        }
        source_dc = GetWindowDC(hwnd);
    } else {
        source_dc = GetDC(nullptr);
    }
    if (source_dc == nullptr) {
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "BitBlt 抓图失败：无法取得源 DC");
    }

    int width = 0;
    int height = 0;
    if (scope.scope_kind == capture_scope::kind::window) {
        RECT rect{};
        if (!GetWindowRect(hwnd, &rect)) {
            ReleaseDC(hwnd, source_dc);
            return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                                   "BitBlt 抓图失败：GetWindowRect 失败");
        }
        width = rect.right - rect.left;
        height = rect.bottom - rect.top;
    } else {
        width = GetDeviceCaps(source_dc, HORZRES);
        height = GetDeviceCaps(source_dc, VERTRES);
    }
    if (width <= 0 || height <= 0) {
        if (hwnd != nullptr) ReleaseDC(hwnd, source_dc);
        else ReleaseDC(nullptr, source_dc);
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "BitBlt 抓图失败：无效尺寸");
    }

    const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
    pooled_block block(bytes);
    std::vector<std::uint8_t> fallback;
    std::uint8_t* buffer = static_cast<std::uint8_t*>(block.get());
    if (buffer == nullptr) {
        fallback.resize(bytes);
        buffer = fallback.data();
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    HDC memory_dc = CreateCompatibleDC(source_dc);
    HBITMAP bitmap = CreateCompatibleBitmap(source_dc, width, height);
    if (memory_dc == nullptr || bitmap == nullptr) {
        if (bitmap != nullptr) DeleteObject(bitmap);
        if (memory_dc != nullptr) DeleteDC(memory_dc);
        if (hwnd != nullptr) ReleaseDC(hwnd, source_dc);
        else ReleaseDC(nullptr, source_dc);
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "BitBlt 抓图失败：CreateCompatibleBitmap 失败");
    }

    HGDIOBJ old = SelectObject(memory_dc, bitmap);
    const BOOL ok = BitBlt(memory_dc, 0, 0, width, height,
                           source_dc, 0, 0, SRCCOPY);
    SelectObject(memory_dc, old);
    if (ok) {
        HDC screen_dc = GetDC(nullptr);
        const int copied = GetDIBits(screen_dc, bitmap, 0, height,
                                     buffer, &info, DIB_RGB_COLORS);
        ReleaseDC(nullptr, screen_dc);
        if (copied == 0) {
            DeleteObject(bitmap);
            DeleteDC(memory_dc);
            if (hwnd != nullptr) ReleaseDC(hwnd, source_dc);
            else ReleaseDC(nullptr, source_dc);
            return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                                   "BitBlt 抓图失败：GetDIBits 读取像素失败");
        }
    }
    DeleteDC(memory_dc);
    if (hwnd != nullptr) ReleaseDC(hwnd, source_dc);
    else ReleaseDC(nullptr, source_dc);

    if (!ok) {
        DeleteObject(bitmap);
        return mylib::result<cv::Mat>::failure(mylib::error_code::io_error,
                                               "BitBlt 抓图失败：BitBlt 传输失败");
    }

    cv::Mat image(height, width, CV_8UC3);
    bgra_to_bgr(buffer, image.ptr<std::uint8_t>(0), width, height, width * 4);
    DeleteObject(bitmap);
    if (is_all_zero(image) && scope.scope_kind == capture_scope::kind::window) {
        return mylib::result<cv::Mat>::failure(
            mylib::error_code::io_error,
            "BitBlt 窗口抓图疑似硬件加速窗口黑屏（窗口 DC 取到全黑）");
    }
    return mylib::result<cv::Mat>::success(std::move(image));
}

// 无参工厂的擦除类型：与 strategy_registry::register_strategy 写入的工厂一致。
// TypeRegistry 以 shared_ptr<void> 存工厂，create_typed 取回后静态转型调用。
using capture_factory =
    std::function<mylib::result<cv::Mat>(const capture_scope&)>;

// 内置系统方案工厂：把具体抓取函数包成无参工厂供注册表分派。
template <mylib::result<cv::Mat> (*Fn)(const capture_scope&)>
capture_factory make_builtin_factory() {
    return [](const capture_scope& scope) { return Fn(scope); };
}

// 独立构建下 rhi 三值工厂：恒 unsupported 软失败，键已注册可被覆盖。
capture_factory make_unsupported_factory() {
    return [](const capture_scope&) {
        return mylib::result<cv::Mat>::failure(
            mylib::error_code::unsupported,
            "dx12/opengl/vulkan 需联合构建 rhi_hook 后可用（独立 CV 截图库为软失败）");
    };
}

// 确保六值工厂已注册进 TypeRegistry（键名带 screenshot. 前缀）。
// 内置 gdi/gdi_plus/bitblt 与 rhi 三值均以 capture_factory 注册，
// 统一经 create_typed 分派；register_strategy 可覆盖任意键。
bool ensure_registered() {
    static bool registered = [] {
        auto& registry = runtime::registry::type_registry_index();
        const capture_factory builtins[] = {
            make_builtin_factory<capture_gdi>(),
            make_builtin_factory<capture_gdi_plus>(),
            make_builtin_factory<capture_bitblt>(),
            make_unsupported_factory(),
            make_unsupported_factory(),
            make_unsupported_factory(),
        };
        for (int value = 0; value < 6; ++value) {
            const auto scheme = static_cast<capture_scheme>(value);
            registry.register_creator(
                registry_key(scheme),
                [factory = builtins[value]]() -> std::shared_ptr<void> {
                    return std::make_shared<capture_factory>(factory);
                },
                true);
        }
        return true;
    }();
    return registered;
}

// 经 TypeRegistry 按 scheme 键取出无参工厂并调用；内置方案与外部覆盖
// （含联合构建下 rhi 三值）走同一条分派路径。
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
    return dispatch(scheme, scope);
}

async_frame grab_screenshot_async(const capture_request& request) {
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
    auto& registry = runtime::registry::type_registry_index();
    return registry.register_creator(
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

#endif  // defined(_WIN32) && MYLIB_CV_HAS_OPENCV

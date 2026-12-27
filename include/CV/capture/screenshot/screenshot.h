/**
 * @file screenshot.h
 * @brief CV 侧统一系统截图 API
 *
 * 提供统一截图入口 grab_screenshot / grab_screenshot_async：
 * 按 capture_scheme 选择 GDI / GDI+ / BitBlt 三套系统实现之一，
 * 按 capture_scope 选择全屏或指定窗口抓取（两者正交）。
 * 输出 cv::Mat（BGR，8 位三通道），系统路径内部做 BGRA 到 BGR 转换。
 * dx12 / opengl / vulkan 在本库独立构建下软失败返回 unsupported；
 * Linux / 非 WIN32 下全部 scheme 软失败返回 unsupported，不引 X11。
 *
 * 依赖：结果用 dswy::result<>；scheme 经 runtime::registry::TypeRegistry
 * 无参工厂分派（键名带 screenshot. 前缀）；异步走 runtime::get_pool()（提交前
 * is_initialized 守卫，进程级单源初始化归宿主）；帧缓冲经 runtime::memory
 * 的 MemoryToken + BufferPool 管理，回调内只取放、不跨线程持裸指针。
 */

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../../config.hpp"
// OpenCV 存在性宏：CMake 以 DSWY_CV_HAS_OPENCV 下发（0/1），此处提供缺省值；
// 旧输入宏 MYLIB_CV_HAS_OPENCV 优先归一化到规范名。
#ifndef DSWY_CV_HAS_OPENCV
#  ifdef MYLIB_CV_HAS_OPENCV
#    define DSWY_CV_HAS_OPENCV MYLIB_CV_HAS_OPENCV
#  else
#    define DSWY_CV_HAS_OPENCV 0
#  endif
#endif

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif
#ifndef MYLIB_CV_HAS_OPENCV
#  define MYLIB_CV_HAS_OPENCV DSWY_CV_HAS_OPENCV
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include "CV/capture/screenshot/screenshot_scheme.h"
#include "dswy/result.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <utility>

#include "runtime/task_token.hpp"

// OpenCV 缺失时仍保留 API 声明：cv::Mat 用空壳占位，使声明可编译；
// 库实现在无 OpenCV 时提供软失败空实现，返回 unsupported。
#if DSWY_CV_HAS_OPENCV
#include <opencv2/core.hpp>
#else
namespace cv {
class Mat {};
}
#endif

namespace CV::capture::screenshot {

// 截图请求：scheme 与 scope 正交，可任意组合。
struct capture_request {
    capture_scheme scheme = capture_scheme::gdi;
    capture_scope scope = capture_scope::full();
};

// 同步抓取：成功返回 cv::Mat（BGR），失败返回错误码与文本。
// 平台不支持（Linux / 非 WIN32）或 scheme 为 rhi 三值（独立构建）时
// 返回 error_code::unsupported，out 为空 Mat。
DSWY_API dswy::result<cv::Mat> grab_screenshot(const capture_request& request);

// 便捷重载：直接指定 scheme 与范围。
DSWY_API dswy::result<cv::Mat> grab_screenshot(capture_scheme scheme,
                                        const capture_scope& scope);

// 异步抓取：仅当 runtime::get_pool().is_initialized() 为真时提交任务，
// 返回 task_token 包装的结果句柄；线程池未初始化时返回空句柄
// （调用方用 valid() 判空），不自行 init/shut_down。
// 用 shared_ptr<task_token> 持有，使句柄可拷贝、可跨线程传递。
class DSWY_API async_frame {
public:
    using result_type = dswy::result<cv::Mat>;
    using token_type = runtime::task_token<result_type>;

    async_frame() = default;
    bool valid() const noexcept { return token_ != nullptr; }
    result_type get() const { return token_->get(); }
    void wait() const { token_->wait(); }

private:
    friend async_frame grab_screenshot_async(const capture_request& request);
    explicit async_frame(std::shared_ptr<token_type> token) : token_(std::move(token)) {}
    std::shared_ptr<token_type> token_;
};

DSWY_API async_frame grab_screenshot_async(const capture_request& request);

// 当前进程内 scheme 工厂注册表（含 screenshot. 前缀键）。
// 供测试与联合构建扩展使用；不初始化也不关闭线程池。
class DSWY_API strategy_registry {
public:
    // 注册无参工厂，重名默认返回 already_exists；overwrite=true 可覆盖。
    static dswy::result<void> register_strategy(
        capture_scheme scheme,
        std::function<dswy::result<cv::Mat>(const capture_scope&)> factory,
        bool overwrite = false);

    // scheme 是否已注册工厂（含内置系统方案）。
    static bool has_strategy(capture_scheme scheme);

    // 查询已注册 scheme 数量，供测试核对分派存在性。
    static std::size_t strategy_count();
};

}  // namespace CV::capture::screenshot

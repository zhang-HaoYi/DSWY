// 默认感知适配器：agent 目录下唯一允许引用 CV 头 / OpenCV 头的文件
//
// 分工：
//   screen_grabber   —— Windows 上委托 CV::capture::screenshot 统一截图 API
//                       （CV::capture::screenshot::grab_screenshot），同步抓整屏；
//                       不再使用旧捕获类的 start() 轮询与竞态规避。
//   foreground_prober —— 仓库内没有前台窗口 API（全仓无 GetForegroundWindow 类调用），
//                       默认实现返回空 + error，且只打一次 _war，不阻断轮转。
//
// 平台门禁：全部 CV / OpenCV 引用都包在 #ifdef _WIN32 内，非 Windows 下本文件退化成
// 两个恒失败的默认实现，可正常编译链接。
//
// 替换指引：用户增强 CV 截图能力或补上前台窗口 API 后，只改本文件，不动 perception.hpp。

#include "AI/agent/perception.hpp"

#include "message/print.hpp"

#include <atomic>
#include <cstring>
#include <exception>
#include <string>

#ifdef _WIN32
#include "CV/capture/screenshot/screenshot.h" // 全仓 agent 目录内唯一 CV 头引用点
#include <opencv2/core.hpp>                   // cv::Mat / CV_8UC3（经 screenshot.h 也已传递引入）
#endif

namespace AI::agent {

    namespace {

        // 感知失败统一出口：空结果 + 错误文本，不抛异常
        ScreenImage fail_image(std::string msg) {
            ScreenImage r;
            r.ok = false;
            r.error = std::move(msg);
            return r;
        }

        // 默认前台窗口适配器：仓库内无前台窗口 API，恒返回空，_war 只打一次
        class default_foreground_prober final : public foreground_prober {
        public:
            ForegroundWindow probe() noexcept override {
                try {
                    // 一次性告警：首个探测调用打 _war，之后静默返回错误文本
                    static std::atomic<bool> warned{false};
                    bool expected = false;
                    if (warned.compare_exchange_strong(expected, true)) {
                        print(MES::_war,
                              "<AI_Agent_Perception>前台窗口查询未实现：仓库内没有前台窗口 "
                              "API，焦点窗口恒为空；增强 CV 后替换 src/AI/agent/perception_cv.cpp "
                              "即可启用");
                    }
                } catch (...) {
                    // 日志失败不影响返回值
                }
                ForegroundWindow r;
                r.ok = false;
                r.error = "前台窗口查询未实现：仓库内没有前台窗口 API";
                return r;
            }
        };

#ifdef _WIN32
        // Windows 默认屏幕抓取：直接调新截图 API 同步取帧，不轮询、不规避 start() 竞态。
        ScreenImage grab_with_cv() noexcept {
            try {
                CV::capture::screenshot::capture_request request;
                request.scheme = CV::capture::screenshot::capture_scheme::gdi;
                request.scope = CV::capture::screenshot::capture_scope::full();
                const auto captured = CV::capture::screenshot::grab_screenshot(request);
                if (!captured.ok()) {
                    return fail_image("屏幕抓取失败: " + captured.error_string());
                }
                const cv::Mat& frame = captured.value();
                if (frame.empty()) {
                    return fail_image("屏幕抓取返回空画面帧");
                }
                if (frame.type() != CV_8UC3) {
                    return fail_image("画面帧类型异常（type=" + std::to_string(frame.type()) +
                                      "），期望 CV_8UC3");
                }
                cv::Mat continuous = frame.isContinuous() ? frame : frame.clone();
                ScreenImage r;
                r.ok = true;
                r.width = continuous.cols;
                r.height = continuous.rows;
                const std::size_t bytes =
                    static_cast<std::size_t>(continuous.cols) *
                    static_cast<std::size_t>(continuous.rows) * 3u;
                r.bgr.resize(bytes);
                std::memcpy(r.bgr.data(), continuous.data, bytes);
                return r;
            } catch (const std::exception& e) {
                return fail_image(std::string("屏幕抓取异常: ") + e.what());
            } catch (...) {
                return fail_image("屏幕抓取未知异常");
            }
        }

        // Windows 默认屏幕抓取适配器
        class cv_screen_grabber final : public screen_grabber {
        public:
            ScreenImage grab() noexcept override { return grab_with_cv(); }
        };
#else
        // 非 Windows：CV 截图 API 在平台软失败路径下恒返回 unsupported，
        // 这里提供恒失败降级实现，不引 X11。
        class unsupported_screen_grabber final : public screen_grabber {
        public:
            ScreenImage grab() noexcept override {
                return fail_image("屏幕抓取仅支持 Windows（当前构建为非 WIN32，截图 API 软失败）");
            }
        };
#endif

    }

    std::shared_ptr<screen_grabber> make_default_screen_grabber() {
#ifdef _WIN32
        return std::make_shared<cv_screen_grabber>();
#else
        return std::make_shared<unsupported_screen_grabber>();
#endif
    }

    std::shared_ptr<foreground_prober> make_default_foreground_prober() {
        return std::make_shared<default_foreground_prober>();
    }

}

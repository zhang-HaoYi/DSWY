// 默认感知适配器：agent 目录下唯一允许引用 CV 头 / OpenCV 头的文件
//
// 分工：
//   screen_grabber   —— Windows 上委托 CV::capture::ScreenCapture 抓整屏；每次调用新建实例，
//                       start() 后按「短暂等待再取图」轮询，规避 CV 手册登记的 start() 竞态
//                       （线程创建先于 m_running 置位，线程可能立刻退出、get_image 恒空）。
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
#include <chrono>
#include <cstring>
#include <exception>
#include <thread>

#ifdef _WIN32
#include "CV/capture/screen_capture.h" // 全仓 agent 目录内唯一 CV 头引用点
#include <opencv2/core.hpp>            // cv::Mat / CV_8UC3（经 screen_capture.h 也已传递引入，显式写明）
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
        // 规避 start() 竞态的抓帧参数：
        //   单次尝试最多 kPollTimes × kPollWait = 300ms 轮询，start() 返回后先等一帧再判空；
        //   kAttempts 次全新实例重试 —— ScreenCapture 的 init 失败不可重入（m_is_init 不清），
        //   每次新建实例可绕开该限制。
        constexpr int kPollTimes = 12;
        constexpr std::chrono::milliseconds kPollWait{25};
        constexpr int kAttempts = 3;

        // Windows 默认屏幕抓取：委托 CV::capture::ScreenCapture
        ScreenImage grab_with_cv() noexcept {
            std::string last_error = "屏幕抓取未开始";
            try {
                for (int attempt = 1; attempt <= kAttempts; ++attempt) {
                    CV::capture::ScreenCapture cap;
                    cap.init(0, 30, false); // show=false：感知层不弹预览窗
                    if (!cap.start()) {
                        last_error = "第 " + std::to_string(attempt) + " 次尝试 start() 失败";
                        continue;
                    }

                    // start() 后短暂等待再取图：CV 手册登记的竞态会让捕获线程立刻退出，
                    // 此时 get_image() 恒空，只能靠轮询超时发现并重试
                    cv::Mat frame;
                    for (int i = 0; i < kPollTimes; ++i) {
                        frame = cap.get_image();
                        if (!frame.empty()) {
                            break;
                        }
                        std::this_thread::sleep_for(kPollWait);
                    }
                    cap.stop();

                    if (frame.empty()) {
                        last_error = "第 " + std::to_string(attempt) + " 次尝试 300ms 内无画面帧";
                        continue;
                    }
                    if (frame.type() != CV_8UC3) {
                        // 期望 DXGI 路径输出 CV_8UC3；其他通道布局不在本适配器契约内
                        return fail_image("画面帧类型异常（type=" + std::to_string(frame.type()) +
                                          "），期望 CV_8UC3");
                    }
                    if (!frame.isContinuous()) {
                        frame = frame.clone();
                    }

                    ScreenImage r;
                    r.ok = true;
                    r.width = frame.cols;
                    r.height = frame.rows;
                    const std::size_t bytes =
                        static_cast<std::size_t>(frame.cols) * static_cast<std::size_t>(frame.rows) * 3u;
                    r.bgr.resize(bytes);
                    std::memcpy(r.bgr.data(), frame.data, bytes);
                    return r;
                }
                return fail_image(last_error + "（已重试 " + std::to_string(kAttempts) + " 次全新实例）");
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
        // 非 Windows：CV 模块的 ScreenCapture 仅在 Windows 可用，这里提供恒失败降级实现
        class unsupported_screen_grabber final : public screen_grabber {
        public:
            ScreenImage grab() noexcept override {
                return fail_image("屏幕抓取仅支持 Windows（默认适配器依赖 CV::capture::ScreenCapture）");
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

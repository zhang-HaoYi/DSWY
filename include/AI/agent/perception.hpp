#pragma once
// 屏幕与焦点窗口感知接口（纯抽象）
// 智能体框架的两个感知入口：截图（screen_grabber）与前台窗口（foreground_prober）。
// 宿主可以注入自己的实现替换默认适配器；默认适配器集中在 src/AI/agent/perception_cv.cpp
// 一个文件里，是 agent 目录下唯一允许引用 CV 头的文件。
//
// 设计要点：
//   1. 本头文件零 CV 头、零平台头：只依赖最轻量的标准头，任何平台任何宿主都能直接
//      include 而不引入 OpenCV / Win32 依赖。
//   2. 两个接口都是纯虚类，工厂函数 make_default_* 只是给出默认实现，宿主完全可以用
//      自己的类替换（注入 shared_ptr 即可），框架只认这两个抽象。
//   3. grab()/probe() 声明为 noexcept：感知失败一律落在返回结构里（ok=false + error
//      文本），不向调用方抛异常，轮转不因感知失败中断。
//   4. 图像走 BGR 原始字节 + 宽高，不走 base64：base64 编码属于多模态消息组装侧，
//      由上层按需编码，感知层只负责把画面取回来。

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace AI::agent {

    /// 截图结果：BGR 三通道原始字节
    ///
    /// 成功时 bgr 恰为 width * height * 3 字节，行优先、无行填充（等价连续内存布局），
    /// 与 CV 模块的 CV_8UC3 输出布局一致；失败时 bgr 为空、width/height 为 0。
    struct ScreenImage {
        bool ok = false;          ///< 是否取到画面
        int width = 0;            ///< 像素宽；失败恒 0
        int height = 0;           ///< 像素高；失败恒 0
        std::vector<std::uint8_t> bgr; ///< 行优先 BGR 字节，长度 = width * height * 3
        std::string error;        ///< 失败原因文本；ok=true 时为空
    };

    /// 窗口矩形（屏幕坐标，单位像素，右/下边界开区间）
    struct WindowRect {
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
    };

    /// 焦点窗口查询结果
    ///
    /// 默认适配器当前恒返回 ok=false（仓库内没有前台窗口 API），宿主注入自实现后字段才有值。
    struct ForegroundWindow {
        bool ok = false;          ///< 是否查到前台窗口
        std::string title;        ///< 窗口标题（UTF-8）
        std::string class_name;   ///< 窗口类名（UTF-8）
        std::int32_t pid = 0;     ///< 所属进程 id；查不到为 0
        WindowRect rect;          ///< 窗口矩形；查不到时全 0
        std::string error;        ///< 失败原因文本；ok=true 时为空
    };

    /// 屏幕抓取接口（纯抽象，宿主可注入替换）
    ///
    /// 失败语义：返回 ok=false 且 error 非空，绝不抛异常。
    /// 默认实现在 Windows 上经 CV::capture::screenshot 的 grab_screenshot 抓帧，
    /// 其余平台返回空 + error（新 API 见 include/CV/capture/screenshot/screenshot.h）。
    class screen_grabber {
    public:
        virtual ~screen_grabber() = default;

        /// 抓取一帧整屏画面；任何失败都折叠进返回值，不向外抛异常
        virtual ScreenImage grab() noexcept = 0;
    };

    /// 前台窗口查询接口（纯抽象，宿主可注入替换）
    ///
    /// 失败语义：返回 ok=false 且 error 非空，绝不抛异常；
    /// 默认实现当前恒失败（仓库内无前台窗口 API），只打一次 _war。
    class foreground_prober {
    public:
        virtual ~foreground_prober() = default;

        /// 查询当前前台（焦点）窗口；任何失败都折叠进返回值，不向外抛异常
        virtual ForegroundWindow probe() noexcept = 0;
    };

    /// 默认屏幕抓取适配器工厂（实现在 src/AI/agent/perception_cv.cpp）
    /// Windows：每次调用直接 grab_screenshot(gdi, full()) 同步取一帧，
    /// 不再轮询、无 start() 竞态；非 Windows：返回一个恒失败（空 + error 文本）的实现。
    std::shared_ptr<screen_grabber> make_default_screen_grabber();

    /// 默认前台窗口适配器工厂（实现在 src/AI/agent/perception_cv.cpp）
    /// 当前恒返回 ok=false + error 文本，首次调用打一次 _war；待前台窗口能力补齐后
    /// 只需改 perception_cv.cpp 这一个文件。
    std::shared_ptr<foreground_prober> make_default_foreground_prober();

}

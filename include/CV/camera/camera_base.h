// camera_base.h
// 相机基类，提供相机操作的基本框架和通用功能
#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

#include <string>
#include <vector>
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <exception>    // 采集线程异常捕获与可读文本落盘
#include <future>       // probe_index_with_timeout：promise/future 超时保险
#include <algorithm>    // std::min / std::sort（预筛上界收缩 + 结果防御性排序）
#include <memory>       // shared_ptr：detach 线程与主线程共享 probe_out/promise
#include <opencv2/opencv.hpp>
#include "message/print.hpp"
#include "thread/pool.hpp"
#include "CV/camera/camera_backend_utils.h"   // ensure_msmf_fast_open / backend_candidates（真机提速与候选序列权威实现）

#ifdef _WIN32
// 本头是对外安装的 public header：外部使用方若未定义 NOMINMAX，windows.h 的
// min/max 宏会破坏其代码里的 std::min/std::max 调用；LEAN_AND_MEAN 减少无关头膨胀。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// MF 预筛（数系统视频输入设备）需要 Media Foundation；头紧跟在 opencv 之后即可，
// 包在 _WIN32 内保持最小侵入。pragma comment 为 belt-and-braces，CMake 侧同步链接 mfplat/mfuuid
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mf.lib")   // MFEnumDeviceSources 在 Mf.lib（SDK 10.0.26100 无独立 mfidl.lib，编译实测 mfidl.lib 会 LNK1181）
#endif

namespace CV {

// stop() 有界等待总超时（ms）：刻意做成可调运行时变量（同 k_use_fast_probe 口径），
// 单测可缩短以验证超时取证路径。超时后禁止 detach/析构仍访问 this 的采集线程。
inline int k_stop_timeout_ms = 5000;

// ========== 相机内参与深度单位（两个深度相机共用的公共类型） ==========

/// 相机内参（针孔模型，像素单位）
///
/// 字段顺序、类型与默认值同 include/engine/core/depth_backproject.h 里的
/// engine::core::camera_intrinsics 逐字段一致，二者由 engine 侧适配头
/// depth_backproject_cv.h 以逐字段 operator= 互转，改动本结构时必须同步另一侧。
///
/// 注意两者类型名不同：CV 侧为新建类型，按规范用大驼峰；engine 侧
/// engine::core::camera_intrinsics 属存量代码（已被 examples/Robot Control 使用），
/// 按存量容忍原则保持蛇形不改，不要因对齐字段而把名字改成一致。
struct CameraIntrinsics {
    float fx = 0.0f;   ///< 焦距 x（像素）
    float fy = 0.0f;   ///< 焦距 y（像素）
    float cx = 0.0f;   ///< 主点 x（像素）
    float cy = 0.0f;   ///< 主点 y（像素）
    int   width = 0;   ///< 图像宽（像素）
    int   height = 0;  ///< 图像高（像素）

    /// 有效内参判定（尺寸与焦距均为正）
    bool valid() const {
        return width > 0 && height > 0 && fx > 0.0f && fy > 0.0f;
    }
};

/// 深度图像单位（消费方据此解释 get_depth_image 的像素值）
///
/// 双目未标定时缓存里是视差（像素，无效哨兵 -1000.0f）；标定有效时与
/// RealSense 都是公制米（CV_32FC1，无效哨兵 0.0f）。两种相机都必须让本
/// 枚举与实际写入缓存的值严格一致。
enum class DepthUnit {
    disparity,  ///< 视差（像素单位，双目未标定时）
    meters      ///< 公制深度（米）
};

/**
 * @brief 视差 → 公制深度的唯一换算实现：Z(m) = fx * baseline_m / d
 *
 * 生产侧（StereoCamera::depth_compute_once 的逐像素换算）与单元测试共用本函数：
 * 公式或无效判据只要写错一处，两侧同时暴露，不会出现"测试对着自写的参考实现
 * 自说自话、生产公式改错却全绿"的假绿。
 *
 * 无效判据统一为 d <= 0：零视差与负视差都算不出距离（无穷远/负距离均无物理
 * 意义），SGBM 与 GPU 路径共用的 -1000.0f 无效哨兵同样落在 d <= 0 内。无效
 * 一律返回 0.0f——这是米制口径的无效值，与 RealSense 侧 SDK 的 Z16 原生 0 乘
 * 出的 0.0f 同口径，两种相机的消费方都只需判 z > 0。
 *
 * 边界：baseline_m 或 fx 非正时本函数仍按公式返回（可能为负或 0），有效性由
 * StereoCamera::stereo_calibration::valid() 在调用点前置把关，本函数不重复判。
 *
 * @param fx         单目内参焦距（像素）
 * @param baseline_m 双目基线（米）
 * @param disparity  视差（像素，无效哨兵 -1000.0f）
 * @return 公制深度（米）；视差 d <= 0 时返回 0.0f
 */
inline float disparity_to_meters(float fx, float baseline_m, float disparity) {
    return disparity > 0.0f ? fx * baseline_m / disparity : 0.0f;
}

/**
 * @class CameraBase
 * @brief 相机基类，提供相机操作的基本框架和通用功能
 * 
 * 该类是所有相机实现的基类，定义了相机操作的通用接口和功能，
 * 包括初始化、启动/停止采集、获取图像等操作。
 * 派生类需要实现具体的设备初始化和帧采集逻辑。
 */
class DSWY_API CameraBase {
public:
    /**
     * @brief 析构函数，停止采集并释放资源
     */
    virtual ~CameraBase() {
        stop();
        if (m_loop_active.load()) {
            print(MES::_err, "<CameraBase> [ERR] 析构时采集循环仍未退出（stop() 已超时）："
                  "采集线程仍可能访问 this，存在 UAF 风险；"
                  "按 stop() 口径应在超时后保持对象存活并由进程退出结束");
        }
    }

    /**
     * @brief 初始化相机设备
     * @param device_id 设备ID
     * @param fps 帧率，默认为30
     * @param show 是否显示预览窗口，默认为false
     * @return 初始化是否成功
     * 
     * 派生类需要实现具体的设备打开和初始化逻辑。
     */
    virtual bool init(int device_id, int fps = 30, bool show = false) = 0;

    /**
     * @brief 启动采集线程
     * @return 启动是否成功
     * 
     * 启动相机采集线程，开始持续获取图像。
     * 线程池必须已初始化，相机必须已初始化。
     */
    bool start() {
        // 检查线程池是否初始化
        if (!thread::get_pool().is_initialized()) {
            print(MES::_err, "<CameraBase> 线程池未初始化");
            return false;
        }
        // 检查相机是否初始化
        if (!m_is_initialized) {
            print(MES::_err, "<CameraBase> 未初始化");
            return false;
        }
        // 检查是否已经在运行
        if (is_running()) {
            print(MES::_war, "<CameraBase> 已经在运行");
            return true;
        }
        // 启动采集线程
        m_running = true;
        // 先置活跃标志再提交任务：避免 stop() 在任务尚未进入循环时抢先返回，
        // 令随后析构的对象被仍排队的采集任务访问（UAF）。
        m_loop_active = true;
        try {
            m_capture_token_ = std::make_unique<thread::task_token<void>>(
                thread::get_pool().submit([this]() { this->cap_ture_loop(); }));
        } catch (const std::exception& e) {
            m_running = false;
            m_loop_active = false;
            m_capture_token_.reset();
            print(MES::_err, "<CameraBase> 采集线程提交失败: {}", e.what());
            return false;
        } catch (...) {
            m_running = false;
            m_loop_active = false;
            m_capture_token_.reset();
            print(MES::_err, "<CameraBase> 采集线程提交失败（未知异常）");
            return false;
        }
        return true;
    }

    /**
     * @brief 停止采集线程
     *
     * 置停标志并有界等待采集循环真正退出，超时打 [ERR] 取证。
     * 超时口径（严禁 UAF）：绝不 detach 仍访问 this 的采集线程，也不清除
     * m_loop_active 或释放 m_capture_token_ 伪装成"已退出"；调用方必须保持本对象存活
     * 直至采集线程自然结束，或由进程退出一并终止，不得在超时后析构本对象。
     */
    void stop() {
        if (!is_running()) return;
        m_running = false;
        // 等待采集循环真正退出：stop 仅置标志，若调用方随即析构本对象，
        // 采集线程仍可能访问悬空 this（UAF），导致后续相机异常退出/卡死。
        // 采集循环按帧间隔轮询 m_running，此等待通常不超过一帧时间；
        // 异常路径由循环 RAII 守卫清 m_loop_active，故不会永久自旋。
        // k_stop_timeout_ms 是可调的运行时上限（与 k_probe_timeout_ms 同款口径），
        // 同时约束 m_loop_active 轮询与令牌收尾，绝不做无界 wait()。
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(k_stop_timeout_ms);
        while (m_loop_active.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (m_loop_active.load()) {
            print(MES::_err,
                  "<CameraBase> [ERR] stop() 等待采集循环退出超时（{}ms）："
                  "采集线程仍可能访问 this，严禁 detach 或析构本对象；"
                  "请保持对象存活并由进程退出结束，或排除 SDK/驱动阻塞后重试 stop()",
                  k_stop_timeout_ms);
            // 保留 m_capture_token_ 与 m_loop_active 作为仍在运行的见证：
            // 不 detach、不 reset、不伪装退出，防止调用方误判为安全析构时机（UAF）。
            return;
        }
        // 循环退出守卫已在 cap_ture_loop 末尾清 m_loop_active，任务函数即将返回；
        // 仅在有剩余预算时 wait() 收尾（确认异常路径也已完全结束），不做无界等待。
        if (m_capture_token_ && std::chrono::steady_clock::now() < deadline) {
            try {
                m_capture_token_->wait();
            } catch (...) {
                // 任务从未真正入队时 future 无效，wait 会抛；不影响退出
            }
            m_capture_token_.reset();
        }
    }

    /**
     * @brief 获取当前彩色图像
     * @param output 输出图像
     * @return 获取是否成功
     * 
     * 如果采集线程正在运行，返回最新的彩色图像；
     * 如果采集线程未运行，尝试单次采集一帧图像。
     */
    bool get_color_image(cv::Mat& output) {
        if (m_running) {
            // 线程运行时，从缓存中获取图像
            std::lock_guard<std::mutex> lock(m_color_mutex);
            if (m_color_image.empty()) return false;
            output = m_color_image;
            return true;
        } else {
            // 线程未运行时，尝试单次采集
            if (cap_ture_frame(m_color_image, m_depth_image)) {
                output = m_color_image;
                return true;
            } else {
                return false;
            }
        }
    }

    /**
     * @brief 获取当前深度图像
     * @param output 输出深度图像
     * @return 获取是否成功
     * 
     * 基类默认返回false，派生类可重写此方法以支持深度图像获取。
     */
    virtual bool get_depth_image([[maybe_unused]] cv::Mat& output) {
        return false;
    }

    /**
     * @brief 检查相机是否正在运行
     * @return 是否正在运行
     */
    bool is_running() const { return m_running; }

    /**
     * @brief 检查是否显示预览窗口
     * @return 是否显示预览窗口
     */
    bool is_show() const { return m_show_flag; }

    /**
     * @brief 设置是否显示预览窗口
     * @param show 是否显示预览窗口
     */
    void set_show(bool show) { m_show_flag = show; }

protected:
    /**
     * @brief 采集一帧图像
     * @param color 输出彩色图像
     * @param depth 输出深度图像
     * @return 采集是否成功
     * 
     * 派生类需要实现具体的帧采集逻辑，获取彩色图像和可能的深度图像。
     */
    virtual bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) = 0;

    /**
     * @brief 预览钩子，每帧在缓存更新之后、帧率控制之前被调用一次
     *
     * 这是留给派生类的扩展点：默认实现就是单窗显示彩色图（改造前
     * cap_ture_loop 里的那段 imshow 块逐字迁入），因此不覆写的派生类
     * （RgbCamera / StereoCamera）行为与改造前完全一致。
     *
     * 覆写契约：
     *  - 由采集线程调用，与 cap_ture_frame 同线程，不可假定在 UI 线程；
     *  - 是否显示由 m_show_flag 决定，实现应自行判断并保持 ESC 关窗语义
     *    （destroyWindow + set_show(false)），否则用户无法关闭预览；
     *  - 窗口名一律基于 m_window_name，避免多实例互相覆盖；
     *  - 读取缓存需自行加锁：默认实现沿用改造前不加锁读 m_color_image 的
     *    写法（既有行为，刻意不变），覆写方若需要一致性快照应自行加
     *    m_color_mutex / m_depth_mutex；
     *  - 本函数抛出的异常会被 cap_ture_loop 捕获并记录可读日志后结束采集循环，
     *    覆写方仍应自行兜底以免中断采集。
     */
    virtual void on_preview() {
        // 显示预览窗口
        if (m_show_flag && !m_color_image.empty()) {
            cv::imshow(m_window_name, m_color_image);
            // 检查是否按下ESC键关闭窗口
            if (cv::waitKey(1) == 27) {
                cv::destroyWindow(m_window_name);
                set_show(false);
            }
        }
    }

    /**
     * @brief 采集线程主循环
     * 
     * 持续采集图像，控制帧率，更新图像缓存，显示预览窗口。
     */
    void cap_ture_loop() {
        print(MES::_inf, "<CameraBase> 采集线程启动");
        m_loop_active = true;   // 供 stop() 等待本循环退出（防 UAF）
        // 退出守卫：正常退出与任意异常路径都清活跃标志并落运行状态，
        // 保证 stop() 不会因异常路径永久自旋。
        struct loop_exit_guard {
            CameraBase* self;
            ~loop_exit_guard() {
                self->m_running = false;
                self->m_loop_active = false;
            }
        } exit_guard{this};

        using clock = std::chrono::steady_clock;
        auto last_time = clock::now();
        const char* stage = "启动";
        std::uint64_t frame_count = 0;

        try {
            // 主循环
            while (m_running) {
                cv::Mat color, depth;
                stage = "cap_ture_frame";
                // 采集一帧图像
                if (!cap_ture_frame(color, depth)) {
                    // 采集失败，短暂休眠后重试
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }

                stage = "更新图像缓存";
                // 更新彩色图像缓存
                if (!color.empty()) {
                    std::lock_guard<std::mutex> lock(m_color_mutex);
                    std::swap(m_color_image, color); // 使用交换避免拷贝，提高性能
                }

                // 更新深度图像缓存
                if (!depth.empty()) {
                    std::lock_guard<std::mutex> lock(m_depth_mutex);
                    std::swap(m_depth_image, depth); // 使用交换避免拷贝，提高性能
                }

                stage = "on_preview";
                // 预览：交给虚钩子，默认实现即改造前的单窗 imshow 块
                on_preview();

                stage = "帧率控制";
                // 帧率控制
                auto now = clock::now();
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_time);
                if (elapsed < m_frame_interval) {
                    // 休眠以控制帧率
                    std::this_thread::sleep_for(m_frame_interval - elapsed);
                }
                last_time = clock::now();
                ++frame_count;
                stage = "下一帧";
            }
        } catch (const cv::Exception& e) {
            print(MES::_err, "<CameraBase> 采集线程异常 stage={} frames={} type=cv::Exception: {}",
                  stage, frame_count, e.what());
        } catch (const std::exception& e) {
            print(MES::_err, "<CameraBase> 采集线程异常 stage={} frames={} type=std::exception: {}",
                  stage, frame_count, e.what());
        } catch (...) {
            print(MES::_err, "<CameraBase> 采集线程未知异常 stage={} frames={}",
                  stage, frame_count);
        }
        print(MES::_inf, "<CameraBase> 采集线程退出 frames={}", frame_count);
    }

    bool m_is_initialized = false;     ///< 相机是否初始化
    std::string m_window_name;         ///< 预览窗口名称
    std::chrono::milliseconds m_frame_interval; ///< 帧间隔时间，用于控制帧率

    std::atomic<bool> m_running{false}; ///< 采集线程是否运行
    std::atomic<bool> m_loop_active{false}; ///< 采集循环是否仍在执行（stop 等待用，防 UAF）
    std::atomic<bool> m_show_flag{false}; ///< 是否显示预览窗口
    std::unique_ptr<thread::task_token<void>> m_capture_token_; ///< 采集任务令牌（stop 等待任务结束）

    cv::Mat m_color_image; ///< 彩色图像缓存
    cv::Mat m_depth_image; ///< 深度图像缓存
    std::mutex m_color_mutex; ///< 彩色图像缓存的互斥锁
    std::mutex m_depth_mutex; ///< 深度图像缓存的互斥锁
};

// ========== enumerate_cameras 探测辅助（纯头文件，全部 inline） ==========

// 回滚开关：置 false 可关闭 MF 预筛（探测上界回到 max_probe），MSMF 提速、读帧
// 异常接、单索引超时等安全增强仍生效——刻意做成非 constexpr 全局变量，
// 便于调试器/运行时翻转回退（预筛误漏设备时的兜底手段）。
inline bool k_use_fast_probe = true;

// 单索引探测超时（ms）：正常 DSHOW 打开数百 ms、MSMF 提速后 <1s，3s 足够兜底；
// 超过视为设备卡死/被占用独占，跳过该索引避免整个枚举无限阻塞。
inline constexpr int k_probe_timeout_ms = 3000;

#ifdef _WIN32
// 数系统视频输入设备个数（MF 枚举，无句柄打开，毫秒级）——用于收缩探测上界：
// 不存在的索引走 MSMF 完整枚举路径也要秒级，MF 计数可提前知道"系统只有几个相机"。
// 返回 0 表示数不到（非 Windows/COM 或 MF 初始化失败/权限问题），调用方保守不收缩。
inline int count_video_inputs_win_mf() {
    const HRESULT hr_startup = ::MFStartup(MF_VERSION);
    if (FAILED(hr_startup)) return 0;
    int count = 0;
    // COM 初始化：主/工作线程都安全。S_OK 时本函数负责 CoUninitialize（配平）；
    // S_FALSE 已初始化不配平；RPC_E_CHANGED_MODE（STA 已存在）不配平也不失败
    const HRESULT hr_co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool we_inited_com = (hr_co == S_OK);
    IMFAttributes* attrs = nullptr;
    if (SUCCEEDED(::MFCreateAttributes(&attrs, 1))) {
        attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                       MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        IMFActivate** devices = nullptr;
        UINT32 num = 0;
        if (SUCCEEDED(::MFEnumDeviceSources(attrs, &devices, &num))) {
            count = static_cast<int>(num);
            for (UINT32 i = 0; i < num; ++i) if (devices[i]) devices[i]->Release();
            ::CoTaskMemFree(devices);
        }
        attrs->Release();
    }
    if (we_inited_com) ::CoUninitialize();
    ::MFShutdown();
    return count;
}
#else
// 非 Windows 无 MF：返回 0 = 不收缩探测上界（语义与"数不到"一致）
inline int count_video_inputs_win_mf() { return 0; }
#endif

// 单索引探测：打开成功即视为设备存在（与旧语义一致），has_frame_out 回传出帧情况。
// 与旧实现的差异：不再 set 分辨率——stereo 真机教训显示分辨率 set 会触发流重协商
// （FOURCC 被重置回 YUY2 掉档甚至 initStream 失败），探测只读一帧无需协商。
inline bool probe_camera_index(int index, bool& has_frame_out) {
    // Windows 下 DSHOW 打开快（数百 ms）优先，CAP_ANY（MSMF）兜底；非 Windows 仅 CAP_ANY
    for (int backend_id : camera_backend::backend_candidates()) {
        // 构造与 isOpened 一并纳入 try：VideoCapture 构造同样可能抛 cv::Exception，
        // 本函数会被 detached 探测线程直接调用，异常逃逸出线程入口会触发 std::terminate 崩进程。
        // 构造抛异常时对象不存在，catch 后直接 continue 语义等同"该后端打开失败"，无需 release
        cv::VideoCapture cap;
        try {
            cap.open(index, backend_id);
        } catch (const cv::Exception& e) {
            (void)e;
            continue;   // 该后端打开时异常，尝试下一候选
        }
        if (!cap.isOpened()) continue;   // 本后端失败，尝试下一候选
        has_frame_out = false;
        try {
            cv::Mat frame;
            has_frame_out = cap.read(frame) && !frame.empty();
        } catch (const cv::Exception& e) {
            // 流死掉时 OpenCV 读帧抛断言异常（camera_backend_utils 真机教训），
            // 接住转"无帧"，避免 terminate 崩进程
            has_frame_out = false;
            (void)e;
        }
        return true;  // 打开成功即视为设备存在（与旧语义一致）
    }
    return false;
}

struct probe_out { bool exists = false; bool has_frame = false; };

// 单索引探测 + 超时保险。必须 detach + shared promise，禁用 std::async——
// std::async 的 future 析构会阻塞等待任务完成，超时保护将完全失效。
// 超时返回 false（此时探测线程仍在后台运行，完成后自行释放资源）；
// 正常返回 true 且 out 已填充。
inline bool probe_index_with_timeout(int index, std::chrono::milliseconds timeout, probe_out& out) {
    auto sp = std::make_shared<probe_out>();
    auto pf = std::make_shared<std::promise<probe_out>>();
    std::future<probe_out> fut = pf->get_future();
    std::thread([sp, pf, index]() {
        // lambda 主体整体兜底：std::thread 入口函数若抛出未捕获异常会直接 std::terminate 崩进程，
        // 探测内部（打开/读帧/后端库）任何异常都不允许逃逸出线程入口。
        // 若异常导致 set_value 未执行，主线程 wait_for 只会超时返回，不会悬挂
        try {
            sp->exists = probe_camera_index(index, sp->has_frame);
            try { pf->set_value(*sp); } catch (...) {}  // 已超时弃用的 promise 会抛，接住
        } catch (...) {
            // 兜底吞掉一切异常：后台探测线程崩溃代价远大于丢弃该索引的探测结果
        }
    }).detach();
    if (fut.wait_for(timeout) != std::future_status::ready) return false;  // 超时
    out = fut.get();
    return true;
}

/**
 * @brief 枚举设备上可打开的相机（自由函数，结果缓存）
 *
 * 依次探测设备索引 0..upper-1（upper 见下），尝试打开相机：
 *  - 打开成功（isOpened）即视为存在相机，记录其索引后立即 release；
 *  - 部分虚拟设备 isOpened 但读不出帧：设备确实存在，仍记录索引，
 *    仅打一条 war 提示该索引可能无法正常采集；
 *  - 打开失败的索引不打日志，避免刷屏。
 *
 * 新探测机制（接口与记录语义不变）：
 *  - MSMF 提速：循环前调 camera_backend::ensure_msmf_fast_open()，消除 21s/设备
 *    慢路径（真机教训，变量名须含 HW_）；
 *  - MF 预筛：Windows 下先用 MFEnumDeviceSources 数系统视频设备数 n（毫秒级、
 *    无句柄打开），探测上界收缩为 min(max_probe, n+1)（n>0 时才收缩，+1 余量防
 *    MF/DSHOW 计数差异）——不存在的索引不再逐个走 MSMF 秒级枚举路径；
 *    k_use_fast_probe=false 或 n=0/非 Windows 时上界保持 max_probe（回滚开关）；
 *  - 后端候选：DSHOW（打开快）优先、CAP_ANY（MSMF）兜底，不再 set 分辨率
 *    （避免流重协商），读帧接 cv::Exception 转"无帧"（否则 terminate 崩进程）；
 *  - 超时保险：单索引探测包在 detach 线程内，k_probe_timeout_ms 超时即跳过该索引
 *    并告警（设备可能被占用），枚举不再被单个卡死索引无限阻塞。
 * 注意：探测全程持锁，多线程并发首次调用会串行等待。
 * 结果缓存于函数内 static 缓存（std::mutex 保护），命中缓存直接返回；
 * refresh = true 时强制重新探测并刷新缓存（原返回的引用随之失效），
 * 跨线程长期持有返回引用并在 refresh 后继续遍历存在数据竞争，建议每次调用重新获取。
 *
 * @param max_probe 探测的最大设备索引数（探测 0..upper-1，upper<=max_probe），默认 10；
 *                  <= 0 时不探测任何索引，返回空列表
 * @param refresh   是否强制重新探测，默认 false
 * @return 可用相机设备索引列表的只读引用（指向函数内 static 缓存）
 */
inline const std::vector<int>& enumerate_cameras(int max_probe = 10, bool refresh = false) {
    static std::mutex s_mutex;
    static std::vector<int> s_indices;
    static bool s_probed = false;

    std::lock_guard<std::mutex> lock(s_mutex);
    if (s_probed && !refresh) return s_indices;

    const auto total_start = std::chrono::steady_clock::now();

    // MSMF 提速：必须在任何 VideoCapture 创建之前（进程内首次生效，幂等）
    camera_backend::ensure_msmf_fast_open();

    // MF 预筛：n<=0 表示数不到（非 Windows/失败），保守不收缩，仍按 max_probe 探测
    const int n = count_video_inputs_win_mf();
    int upper = max_probe;
    if (k_use_fast_probe && n > 0) upper = std::min(max_probe, n + 1);

    s_indices.clear();
    for (int index = 0; index < upper; ++index) {
        const auto idx_start = std::chrono::steady_clock::now();
        probe_out r;
        if (!probe_index_with_timeout(index, std::chrono::milliseconds(k_probe_timeout_ms), r)) {
            // 超时：不记录该索引，继续探测下一索引（后台线程完成后自行释放资源）
            print(MES::_war, "<enumerate_cameras> 索引 {} 探测超时 {} ms，跳过（设备可能被占用）",
                  index, k_probe_timeout_ms);
            continue;
        }
        if (!r.exists) continue;  // 不存在的索引不打日志，避免刷屏
        s_indices.push_back(index);
        if (!r.has_frame) {
            // 部分虚拟设备 isOpened 但读不出帧：设备确实存在，仍记录索引，仅告警提示
            print(MES::_war, "<enumerate_cameras> 索引 {} 已打开但读不出帧，仍记录", index);
        }
        print(MES::_log, "<enumerate_cameras> 索引 {} 探测结果：存在={} 有帧={}（候选后端 {} 个，耗时 {} ms）",
              index, r.exists, r.has_frame,
              camera_backend::backend_candidates().size(),
              camera_backend::elapsed_ms(idx_start));
    }

    std::sort(s_indices.begin(), s_indices.end());  // 防御性排序（本实现按序探测，保证正确性）

    std::string index_list;
    for (size_t i = 0; i < s_indices.size(); ++i) {
        index_list += std::to_string(s_indices[i]);
        if (i + 1 < s_indices.size()) index_list += ", ";
    }
    print(MES::_inf, "<enumerate_cameras> 探测完成：找到 {} 个相机，索引 [{}]（探测范围 0..{}，总耗时 {} ms，MF预筛设备数 {}）",
          s_indices.size(), index_list, upper - 1,
          camera_backend::elapsed_ms(total_start),
          n > 0 ? std::to_string(n) : std::string("0(预筛失败,未收缩)"));
    s_probed = true;
    return s_indices;
}

} // namespace CV

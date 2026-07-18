#pragma once

/**
 * @file screencap.hpp
 * @brief ADB 屏幕截图功能
 * @details 通过 ADB 实时获取 Android 设备屏幕画面，支持 OpenCV 图像处理
 * 
 * 功能特点：
 * - 实时屏幕捕获
 * - 帧率控制
 * - 自动重连机制
 * - 线程安全
 * 
 * @note 此模块依赖 OpenCV，需要定义 MYLIB_ADB_WITH_OPENCV 宏启用
 *       并在 CMake 中设置 MYLIB_ADB_WITH_OPENCV=ON
 * 
 * 使用示例：
 * @code
 * #include <mylib/adb/screencap.hpp>
 * 
 * // 启用 OpenCV 支持
 * #define MYLIB_ADB_WITH_OPENCV
 * 
 * adb::ScreenCap cap("res/ADB/adb.exe");
 * cap.set_device("emulator-5554");
 * cap.set_fps(30);
 * cap.start();
 * 
 * cv::Mat img;
 * cap.get_screen_img(img);
 * @endcode
 */

#include "adb_device.hpp"
#include "../communication/process_pipe.hpp"

#ifdef MYLIB_ADB_WITH_OPENCV
#include <opencv2/opencv.hpp>
#endif

#include <mutex>
#include <thread>
#include <vector>
#include <atomic>
#include <cstdint>

namespace adb {

#ifdef MYLIB_ADB_WITH_OPENCV

/**
 * @brief 屏幕截图类
 * @details 实时获取 Android 设备屏幕画面，支持帧率控制
 * 
 * 该类通过 ADB 的 screencap 命令持续获取屏幕数据，
 * 并转换为 OpenCV Mat 格式供后续处理。
 * 
 * 特性：
 * - 支持自定义帧率
 * - 自动检测并重连断开的设备
 * - 线程安全的图像获取
 * - 帧同步机制，防止图像撕裂
 */
class MYLIB_API ScreenCap : public AdbDevice {
public:
    /**
     * @brief 构造函数
     * @param adb_path ADB 可执行文件路径
     * @param timeout 读取超时时间（毫秒），默认 10000ms
     */
    explicit ScreenCap(const std::string& adb_path = "adb.exe", int timeout = 10000);

    /**
     * @brief 析构函数
     * @details 自动停止截图线程并释放资源
     */
    ~ScreenCap();

    /**
     * @brief 开始截图
     * @details 启动后台线程持续获取屏幕画面
     * 
     * 前置条件：
     * - 已设置帧率（set_fps）
     * - 已设置设备（set_device）
     * 
     * @code
     * cap.set_device("emulator-5554");
     * cap.set_fps(30);
     * cap.start();
     * @endcode
     */
    void start();

    /**
     * @brief 设置帧率
     * @param fps_value 目标帧率（1-60）
     * 
     * 实际帧率可能受设备性能和网络影响
     */
    void set_fps(int fps_value);

    /**
     * @brief 获取屏幕图像
     * @param img 输出图像（BGR 格式）
     * 
     * 线程安全，可在任意线程调用
     * 
     * @code
     * cv::Mat img;
     * cap.get_screen_img(img);
     * if (!img.empty()) {
     *     cv::imshow("Screen", img);
     * }
     * @endcode
     */
    void get_screen_img(cv::Mat& img);

private:
    int timeout_;                                    ///< 读取超时时间（毫秒）
    int fps_ = 0;                                    ///< 目标帧率
    cv::Mat screen_img_;                             ///< 屏幕图像缓存
    int h_ = 0, w_ = 0;                              ///< 图像尺寸
    std::mutex mtx_img_;                             ///< 图像互斥锁
    comm::ProcessPipe adb_pipe_;                     ///< ADB 命令管道
    std::thread capture_thread_;                     ///< 截图线程
    bool running_ = false;                           ///< 运行状态
    std::mutex mtx_run_;                             ///< 运行状态互斥锁
    std::vector<char> frame_buffer_;                 ///< 帧数据缓冲区
    std::atomic<int64_t> last_frame_time_{0};        ///< 上次帧时间戳
    const int64_t max_frame_gap_ms_ = 5000;          ///< 最大帧间隔（超时重连）
    bool frame_processed_ = false;                   ///< 帧处理标志

    /// 截图线程主循环
    void capture();
    /// 检查帧头有效性
    bool is_valid_header(const char* data, size_t len);
    /// 重启截图服务
    void restart();
};

#endif // MYLIB_ADB_WITH_OPENCV

} // namespace adb

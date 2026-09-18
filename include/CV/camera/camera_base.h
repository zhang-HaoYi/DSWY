// camera_base.h
// 相机基类，提供相机操作的基本框架和通用功能
#pragma once
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <opencv2/opencv.hpp>
#include "message/print.hpp"
#include "thread/pool.hpp"

namespace CV {

/**
 * @class CameraBase
 * @brief 相机基类，提供相机操作的基本框架和通用功能
 * 
 * 该类是所有相机实现的基类，定义了相机操作的通用接口和功能，
 * 包括初始化、启动/停止采集、获取图像等操作。
 * 派生类需要实现具体的设备初始化和帧采集逻辑。
 */
class CameraBase {
public:
    /**
     * @brief 析构函数，停止采集并释放资源
     */
    virtual ~CameraBase() { stop(); }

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
        thread::get_pool().submit([this]() { this->cap_ture_loop(); });
        return true;
    }

    /**
     * @brief 停止采集线程
     *
     * 停止相机采集线程，并等待采集循环真正退出后返回，
     * 释放相关资源。
     */
    void stop() {
        if (!is_running()) return;
        m_running = false;
        // 等待采集循环真正退出：stop 仅置标志，若调用方随即析构本对象，
        // 采集线程仍可能访问悬空 this（UAF），导致后续相机异常退出/卡死。
        // 采集循环按帧间隔轮询 m_running，此等待通常不超过一帧时间
        while (m_loop_active.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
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
     * @brief 采集线程主循环
     * 
     * 持续采集图像，控制帧率，更新图像缓存，显示预览窗口。
     */
    void cap_ture_loop() {
        print(MES::_inf, "<CameraBase> 采集线程启动");
        m_loop_active = true;   // 供 stop() 等待本循环退出（防 UAF）
        using clock = std::chrono::steady_clock;
        auto last_time = clock::now();

        // 主循环
        while (m_running) {
            cv::Mat color, depth;
            // 采集一帧图像
            if (!cap_ture_frame(color, depth)) {
                // 采集失败，短暂休眠后重试
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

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

            // 显示预览窗口
            if (m_show_flag && !m_color_image.empty()) {
                cv::imshow(m_window_name, m_color_image);
                // 检查是否按下ESC键关闭窗口
                if (cv::waitKey(1) == 27) {
                    cv::destroyWindow(m_window_name);
                    set_show(false);
                }
            }

            // 帧率控制
            auto now = clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_time);
            if (elapsed < m_frame_interval) {
                // 休眠以控制帧率
                std::this_thread::sleep_for(m_frame_interval - elapsed);
            }
            last_time = clock::now();
        }
        print(MES::_inf, "<CameraBase> 采集线程退出");
        m_loop_active = false;  // 最后清除：保证 stop() 返回时本对象仍有效
    }

    bool m_is_initialized = false;     ///< 相机是否初始化
    std::string m_window_name;         ///< 预览窗口名称
    std::chrono::milliseconds m_frame_interval; ///< 帧间隔时间，用于控制帧率

    std::atomic<bool> m_running{false}; ///< 采集线程是否运行
    std::atomic<bool> m_loop_active{false}; ///< 采集循环是否仍在执行（stop 等待用，防 UAF）
    std::atomic<bool> m_show_flag{false}; ///< 是否显示预览窗口

    cv::Mat m_color_image; ///< 彩色图像缓存
    cv::Mat m_depth_image; ///< 深度图像缓存
    std::mutex m_color_mutex; ///< 彩色图像缓存的互斥锁
    std::mutex m_depth_mutex; ///< 深度图像缓存的互斥锁
};

} // namespace CV

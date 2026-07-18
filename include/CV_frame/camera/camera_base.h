// camera_base.h
// 相机基类，提供相机操作的基本框架和通用功能
#pragma once
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <opencv2/opencv.hpp>
#include "../../message/print.hpp"
#include"../../thread/pool.hpp"

namespace CV {

/**
 * @class camera_base
 * @brief 相机基类，提供相机操作的基本框架和通用功能
 * 
 * 该类是所有相机实现的基类，定义了相机操作的通用接口和功能，
 * 包括初始化、启动/停止采集、获取图像等操作。
 * 派生类需要实现具体的设备初始化和帧采集逻辑。
 */
class camera_base {
public:
    /**
     * @brief 析构函数，停止采集并释放资源
     */
    virtual ~camera_base() { stop(); }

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
            print(MES::_err, "<camera_base> 线程池未初始化");
            return false;
        }
        // 检查相机是否初始化
        if (!is_initialized_) {
            print(MES::_err, "<camera_base> 未初始化");
            return false;
        }
        // 检查是否已经在运行
        if (is_running()) {
            print(MES::_war, "<camera_base> 已经在运行");
            return true;
        }
        // 启动采集线程
        running_ = true;
        thread::get_pool().submit([this]() { this->cap_ture_loop(); });
        return true;
    }

    /**
     * @brief 停止采集线程
     * 
     * 停止相机采集线程，释放相关资源。
     */
    void stop() {
        if (!is_running()) return;
        running_ = false;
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
        if (running_) {
            // 线程运行时，从缓存中获取图像
            std::lock_guard<std::mutex> lock(color_mutex_);
            if (color_image_.empty()) return false;
            output = color_image_;
            return true;
        } else {
            // 线程未运行时，尝试单次采集
            if (cap_ture_frame(color_image_, depth_image_)) {
                output = color_image_;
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
    bool is_running() const { return running_; }

    /**
     * @brief 检查是否显示预览窗口
     * @return 是否显示预览窗口
     */
    bool is_show() const { return show_flag_; }

    /**
     * @brief 设置是否显示预览窗口
     * @param show 是否显示预览窗口
     */
    void set_show(bool show) { show_flag_ = show; }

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
        print(MES::_inf, "<camera_base> 采集线程启动");
        using clock = std::chrono::steady_clock;
        auto last_time = clock::now();

        // 主循环
        while (running_) {
            cv::Mat color, depth;
            // 采集一帧图像
            if (!cap_ture_frame(color, depth)) {
                // 采集失败，短暂休眠后重试
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            // 更新彩色图像缓存
            if (!color.empty()) {
                std::lock_guard<std::mutex> lock(color_mutex_);
                std::swap(color_image_, color); // 使用交换避免拷贝，提高性能
            }

            // 更新深度图像缓存
            if (!depth.empty()) {
                std::lock_guard<std::mutex> lock(depth_mutex_);
                std::swap(depth_image_, depth); // 使用交换避免拷贝，提高性能
            }

            // 显示预览窗口
            if (show_flag_ && !color_image_.empty()) {
                cv::imshow(window_name_, color_image_);
                // 检查是否按下ESC键关闭窗口
                if (cv::waitKey(1) == 27) {
                    cv::destroyWindow(window_name_);
                    set_show(false);
                }
            }

            // 帧率控制
            auto now = clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_time);
            if (elapsed < frame_interval_) {
                // 休眠以控制帧率
                std::this_thread::sleep_for(frame_interval_ - elapsed);
            }
            last_time = clock::now();
        }
        print(MES::_inf, "<camera_base> 采集线程退出");
    }

    bool is_initialized_ = false;     ///< 相机是否初始化
    std::string window_name_;         ///< 预览窗口名称
    std::chrono::milliseconds frame_interval_; ///< 帧间隔时间，用于控制帧率

    std::atomic<bool> running_{false}; ///< 采集线程是否运行
    std::atomic<bool> show_flag_{false}; ///< 是否显示预览窗口

    cv::Mat color_image_; ///< 彩色图像缓存
    cv::Mat depth_image_; ///< 深度图像缓存
    std::mutex color_mutex_; ///< 彩色图像缓存的互斥锁
    std::mutex depth_mutex_; ///< 深度图像缓存的互斥锁
};

} // namespace CV
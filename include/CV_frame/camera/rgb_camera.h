// rgb_camera.h
// RGB 相机实现，基于 OpenCV 的 VideoCapture
#pragma once
#include "camera_base.h"
#include <memory>

namespace CV {

/**
 * @class RGB_Camera
 * @brief RGB 相机实现，基于 OpenCV 的 VideoCapture
 * 
 * 该类继承自 camera_base，实现了基于 OpenCV 的 RGB 相机操作，
 * 支持从本地摄像头获取彩色图像。
 */
class RGB_Camera : public camera_base {
public:
    /**
     * @brief 构造函数
     */
    RGB_Camera() = default;

    /**
     * @brief 析构函数，停止采集并释放资源
     */
    ~RGB_Camera() override { stop(); }

    /**
     * @brief 初始化相机设备
     * @param device_id 设备ID
     * @param fps 帧率，默认为30
     * @param show 是否显示预览窗口，默认为false
     * @return 初始化是否成功
     * 
     * 打开指定的相机设备，设置帧率和预览窗口。
     */
    bool init(int device_id, int fps = 30, bool show = false) override {
        // 检查是否已经初始化
        if (is_initialized_) {
            print(MES::_err, "<RGB_Camera> 已经初始化");
            return false;
        }
        
        // 保存设备ID
        device_id_ = device_id;
        // 设置帧间隔时间
        frame_interval_ = std::chrono::milliseconds(1000 / fps);
        // 设置是否显示预览窗口
        show_flag_ = show;
        // 设置窗口名称
        window_name_ = "RGB Camera " + std::to_string(device_id);

        // 创建 VideoCapture 对象并打开设备
        cap_ = std::make_unique<cv::VideoCapture>(device_id);
        if (!cap_->isOpened()) {
            print(MES::_err, "<RGB_Camera> 无法打开设备 ", device_id);
            cap_.reset();
            return false;
        }
        
        // 标记为已初始化
        is_initialized_ = true;
        print(MES::_inf, "<RGB_Camera> 初始化成功");
        return true;
    }

protected:
    /**
     * @brief 采集一帧图像
     * @param color 输出彩色图像
     * @param depth 输出深度图像（RGB相机不支持深度，故为空）
     * @return 采集是否成功
     * 
     * 从相机读取一帧彩色图像，深度图像设为空。
     */
    bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override {
        // 检查设备是否打开
        if (!cap_ || !cap_->isOpened()) return false;
        // 读取图像
        if (!cap_->read(color) || color.empty()) return false;
        // RGB相机不支持深度，释放深度图像
        depth.release();
        return true;
    }

private:
    int device_id_ = 0; ///< 设备ID
    std::unique_ptr<cv::VideoCapture> cap_; ///< OpenCV 视频捕获对象
};

/**
 * @brief 为兼容旧代码，将 camera 别名到 RGB_Camera
 */
using camera = RGB_Camera;

} // namespace CV
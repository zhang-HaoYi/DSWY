// rgb_camera.h
// RGB 相机实现，基于 OpenCV 的 VideoCapture
#pragma once
#include "camera_base.h"
#include <memory>

namespace CV {

/**
 * @class RgbCamera
 * @brief RGB 相机实现，基于 OpenCV 的 VideoCapture
 * 
 * 该类继承自 CameraBase，实现了基于 OpenCV 的 RGB 相机操作，
 * 支持从本地摄像头获取彩色图像。
 */
class RgbCamera : public CameraBase {
public:
    /**
     * @brief 构造函数
     */
    RgbCamera() = default;

    /**
     * @brief 析构函数，停止采集并释放资源
     */
    ~RgbCamera() override { stop(); }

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
        if (m_is_initialized) {
            print(MES::_err, "<RgbCamera> 已经初始化");
            return false;
        }
        
        // 保存设备ID
        m_device_id = device_id;
        // 设置帧间隔时间
        m_frame_interval = std::chrono::milliseconds(1000 / fps);
        // 设置是否显示预览窗口
        m_show_flag = show;
        // 设置窗口名称
        m_window_name = "RGB Camera " + std::to_string(device_id);

        // 创建 VideoCapture 对象并打开设备
        m_cap = std::make_unique<cv::VideoCapture>(device_id);
        if (!m_cap->isOpened()) {
            print(MES::_err, "<RgbCamera> 无法打开设备 ", device_id);
            m_cap.reset();
            return false;
        }
        
        // 标记为已初始化
        m_is_initialized = true;
        print(MES::_inf, "<RgbCamera> 初始化成功");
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
        if (!m_cap || !m_cap->isOpened()) return false;
        // 读取图像
        if (!m_cap->read(color) || color.empty()) return false;
        // RGB相机不支持深度，释放深度图像
        depth.release();
        return true;
    }

private:
    int m_device_id = 0; ///< 设备ID
    std::unique_ptr<cv::VideoCapture> m_cap; ///< OpenCV 视频捕获对象
};

/**
 * @brief 为兼容旧代码，将 Camera 别名到 RgbCamera
 */
using Camera = RgbCamera;

} // namespace CV

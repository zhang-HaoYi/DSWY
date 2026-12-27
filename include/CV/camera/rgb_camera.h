// rgb_camera.h
// RGB 相机实现，基于 OpenCV 的 VideoCapture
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

#include "camera_base.h"
#include "camera_backend_utils.h"
#include <memory>

namespace CV {

/**
 * @class RgbCamera
 * @brief RGB 相机实现，基于 OpenCV 的 VideoCapture
 * 
 * 该类继承自 CameraBase，实现了基于 OpenCV 的 RGB 相机操作，
 * 支持从本地摄像头获取彩色图像。
 */
class DSWY_API RgbCamera : public CameraBase {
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
        // 帧率请求口径与验收基准一致（fps<=0 按 30 处理，同时消除 1000/fps 除零隐患）
        const double request_fps = (fps > 0 ? fps : 30);
        // 设置帧间隔时间
        m_frame_interval = std::chrono::milliseconds(1000 / (fps > 0 ? fps : 30));
        // 设置是否显示预览窗口
        m_show_flag = show;
        // 设置窗口名称
        m_window_name = "RGB Camera " + std::to_string(device_id);

        // 后端候选 + 实测帧率验收 + 兜底回退（MSMF 提速、DSHOW 优先、探测帧验证、
        // 实测 fps 验收——与 stereo_camera.cpp 同源逻辑，权威实现在 camera_backend_utils.h）
        double measured_fps = 0.0;
        if (!camera_backend::open_with_backend_fallback(m_cap, device_id, request_fps,
                                                         "<RgbCamera>", measured_fps)) {
            // 具体失败原因（全候选失败/兜底重开失败）已在工具内按日志级别打印
            return false;
        }

        // 标记为已初始化
        m_is_initialized = true;
        print(MES::_inf, "<RgbCamera> 初始化成功: 后端 {} 实测 fps {:.1f}（请求 {}）",
              m_cap->getBackendName(), measured_fps, static_cast<int>(request_fps));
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

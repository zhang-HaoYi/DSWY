/**
 * @file test_cv_frame_gpu.cpp
 * @brief CV_frame GPU 后端模块测试
 * 
 * 测试内容：
 * 1. GPU 后端初始化
 * 2. RHI 后端注册状态
 * 3. GPU 图像放大功能
 * 4. 屏幕捕获功能（Windows DXGI）
 */

#define WIN32_LEAN_AND_MEAN
#include <iostream>

#include "message/print.hpp"

#ifdef CV_FRAME_GPU_ENABLED
#include <opencv2/opencv.hpp>
#include "CV_frame/gpu/gpu.h"
#include "CV_frame/gpu/gpu_backend.h"
#include "rhi/rhi.h"

#ifdef _WIN32
#include "CV_frame/screen_capture.h"
#endif
#endif

int main() {
    print(MES::_inf, "<test_cv_frame_gpu> CV_frame GPU 后端模块测试");

#ifdef CV_FRAME_GPU_ENABLED
    // ==================== 测试 RHI 后端注册状态 ====================
    print(MES::_inf, "<test_cv_frame_gpu> 检查 RHI 后端注册状态...");

    auto& registry = rhi::backend_registry::instance();
    
#ifdef _WIN32
    bool dx12_registered = registry.is_backend_registered(rhi::backend_type::directx12);
    std::cout << "DirectX12 后端已注册: " << (dx12_registered ? "是" : "否") << std::endl;
#endif

    bool opengl_registered = registry.is_backend_registered(rhi::backend_type::opengl);
    std::cout << "OpenGL 后端已注册: " << (opengl_registered ? "是" : "否") << std::endl;

    // ==================== 测试 GPU 后端初始化 ====================
    print(MES::_inf, "<test_cv_frame_gpu> 测试 GPU 后端初始化...");

    // 尝试初始化 GPU 计算管理器
    if (CV::gpu::initialize()) {
        print(MES::_inf, "<test_cv_frame_gpu> GPU 后端初始化成功");
        
        // 获取后端信息
        std::string backend_info = CV::gpu::get_backend_info();
        std::cout << backend_info << std::endl;

        // 获取当前后端类型
        CV::gpu::gpu_backend_type backend_type = CV::gpu::get_current_backend();
        std::cout << "当前后端类型: ";
        switch (backend_type) {
            case CV::gpu::gpu_backend_type::directx12:
                std::cout << "DirectX12" << std::endl;
                break;
            case CV::gpu::gpu_backend_type::opengl:
                std::cout << "OpenGL" << std::endl;
                break;
            case CV::gpu::gpu_backend_type::vulkan:
                std::cout << "Vulkan" << std::endl;
                break;
            default:
                std::cout << "None" << std::endl;
                break;
        }

        // ==================== 测试 GPU 图像放大 ====================
        print(MES::_inf, "<test_cv_frame_gpu> 测试 GPU 图像放大...");

        // 创建测试图像（渐变色）
        cv::Mat test_image(256, 256, CV_8UC3);
        for (int y = 0; y < 256; ++y) {
            for (int x = 0; x < 256; ++x) {
                test_image.at<cv::Vec3b>(y, x) = cv::Vec3b(x, y, 128);
            }
        }

        // 使用 GPU 放大
        CV::gpu::scaling_config config;
        config.lanczos_window = 3;
        config.use_lanczos = true;

        cv::Mat upscaled = CV::gpu::upscale(test_image, 512, 512, config);

        if (!upscaled.empty()) {
            print(MES::_inf, "<test_cv_frame_gpu> GPU 图像放大成功");
            std::cout << "原始尺寸: " << test_image.cols << "x" << test_image.rows << std::endl;
            std::cout << "放大后尺寸: " << upscaled.cols << "x" << upscaled.rows << std::endl;
        } else {
            print(MES::_war, "<test_cv_frame_gpu> GPU 图像放大失败，可能回退到 CPU 处理");
        }

        // 关闭 GPU 后端
        CV::gpu::shutdown();
        print(MES::_inf, "<test_cv_frame_gpu> GPU 后端已关闭");
    } else {
        print(MES::_err, "<test_cv_frame_gpu> GPU 后端初始化失败");
        print(MES::_inf, "<test_cv_frame_gpu> 请确保 RHI 后端已正确注册");
    }

    // ==================== 测试屏幕捕获（Windows） ====================
#ifdef _WIN32
    print(MES::_inf, "<test_cv_frame_gpu> 测试屏幕捕获功能（DXGI Desktop Duplication）...");

    CV::screen_capture capturer;  // 使用默认构造函数
    capturer.init(0, 30, false);  // 初始化，30 FPS，不显示窗口

    // 获取显示器信息
    auto monitors = capturer.get_monitors();
    std::cout << "检测到 " << monitors.size() << " 个显示器:" << std::endl;
    for (const auto& m : monitors) {
        std::cout << "  显示器 " << m.index << ": " << m.device_name 
                  << " (" << m.width << "x" << m.height << ")"
                  << (m.is_primary ? " [主显示器]" : "") << std::endl;
    }

    // 启动捕获
    if (capturer.start()) {
        print(MES::_inf, "<test_cv_frame_gpu> 屏幕捕获启动成功");

        // 等待一帧
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // 获取一帧
        cv::Mat frame = capturer.get_image();
        if (!frame.empty()) {
            print(MES::_inf, "<test_cv_frame_gpu> 成功捕获屏幕帧");
            std::cout << "帧尺寸: " << frame.cols << "x" << frame.rows << std::endl;
        } else {
            print(MES::_war, "<test_cv_frame_gpu> 捕获屏幕帧为空");
        }

        // 停止捕获
        capturer.stop();
    } else {
        print(MES::_err, "<test_cv_frame_gpu> 屏幕捕获启动失败");
    }
#endif

#else
    print(MES::_war, "<test_cv_frame_gpu> CV_frame GPU 后端未启用");
    print(MES::_inf, "<test_cv_frame_gpu> 请安装 OpenCV, OpenGL, GLFW 后重新编译");
#endif

    print(MES::_inf, "<test_cv_frame_gpu> 测试完成");
    return 0;
}

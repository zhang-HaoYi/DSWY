// test_cv_camera_upscale.cpp
// 实时相机超分 demo：RgbCamera 采集 + CV::gpu::upscale_by_ratio 放大显示
// 交互式 GUI 程序，主要用于手动运行观察超分效果（无摄像头时打印提示后退出，不算失败）
#include "CV/camera/rgb_camera.h"
#include "CV/gpu/gpu.h"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <opencv2/opencv.hpp>
#include "camera_probe.h"

#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>

// 超分倍率：每帧放大 k_upscale_scale 倍，可直接修改观察效果
constexpr float k_upscale_scale = 2.0f;

// 窗口名称常量
constexpr const char* k_window_raw = "原始帧";   // 窗口1：显示原始帧
constexpr const char* k_window_upscale = "超分 2x"; // 窗口2：显示放大结果

int main(int argc, char** argv) {
    // 相机采集线程依赖线程池，先初始化
    thread::get_pool().init(4);

    // 1. 相机探测：无可用相机则打印提示后退出（环境可能无摄像头，不算失败）
    std::vector<int> available_ids = cv_demo::probe_available_cameras();
    if (available_ids.empty()) {
        print(MES::_inf, "<CV_CAM_UPSCALE> 无可用相机，demo 退出");
        thread::get_pool().shut_down();
        return 0;
    }

    // 2. 选择设备：默认用第一台，argv[1] 可选指定相机 id
    int device_id = available_ids.front();
    if (argc > 1) {
        device_id = std::atoi(argv[1]);
        print(MES::_inf, "<CV_CAM_UPSCALE> 使用命令行指定的相机 id: {}", device_id);
    }

    // 3. 初始化 GPU：失败时超分接口内部自动走 CPU 回退
    if (CV::gpu::initialize()) {
        print(MES::_inf, "<CV_CAM_UPSCALE> 后端: {}", CV::gpu::get_backend_info());
    } else {
        print(MES::_war, "<CV_CAM_UPSCALE> GPU 初始化失败，超分将走 CPU 回退");
    }

    // 4. 初始化并启动相机（内部采集线程缓存最新帧）
    CV::RgbCamera camera;
    if (!camera.init(device_id, 30, false) || !camera.start()) {
        print(MES::_err, "<CV_CAM_UPSCALE> 相机启动失败，demo 退出");
        CV::gpu::shutdown();
        thread::get_pool().shut_down();
        return 1;
    }

    // 5. 主循环：取最新帧 → 超分放大 → 双窗口显示
    long long frame_count = 0; // 完成超分的帧数
    cv::Size raw_size;         // 记录首帧分辨率，退出时汇总打印
    cv::Size upscaled_size;
    const auto loop_start = std::chrono::steady_clock::now();
    bool quit = false;
    while (!quit) {
        cv::Mat frame;
        if (!camera.get_color_image(frame) || frame.empty()) {
            if (cv::waitKey(1) == 27) quit = true; // 等帧间隙也响应 ESC
            continue;
        }

        // 超分放大（GPU 失败自动 CPU 回退），结果为空时跳过显示防崩溃
        cv::Mat upscaled = CV::gpu::upscale_by_ratio(frame, k_upscale_scale);
        if (upscaled.empty()) {
            print(MES::_war, "<CV_CAM_UPSCALE> 超分结果为空，跳过本帧");
            if (cv::waitKey(1) == 27) quit = true;
            continue;
        }

        // 记录一次分辨率信息（以首帧为准）
        if (frame_count == 0) {
            raw_size = frame.size();
            upscaled_size = upscaled.size();
        }

        // 双窗口显示
        cv::imshow(k_window_raw, frame);
        cv::imshow(k_window_upscale, upscaled);
        ++frame_count;

        if (cv::waitKey(1) == 27) quit = true; // ESC 退出
    }

    // 6. 退出清理与统计：平均处理帧率 + 分辨率信息
    camera.stop();
    CV::gpu::shutdown();
    cv::destroyAllWindows();
    const double elapsed_sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
    if (elapsed_sec > 0.0) {
        print(MES::_inf, "<CV_CAM_UPSCALE> 共处理 {} 帧，平均处理帧率 {:.1f} FPS",
              frame_count, static_cast<double>(frame_count) / elapsed_sec);
    }
    if (raw_size.area() > 0) {
        print(MES::_inf, "<CV_CAM_UPSCALE> 分辨率: 原始 {}x{} → 放大 {}x{}",
              raw_size.width, raw_size.height, upscaled_size.width, upscaled_size.height);
    }
    thread::get_pool().shut_down();
    return 0;
}

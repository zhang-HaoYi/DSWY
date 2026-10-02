// test_cv_camera_interpolation.cpp
// 实时相机插帧 demo：RgbCamera 采集 + CV::gpu::interpolate_frames 生成中间帧
// 交互式 GUI 程序，主要用于手动运行观察插帧效果（无摄像头时打印提示后退出，不算失败）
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

// 插帧倍率：相邻两帧之间生成 k_interpolate_factor - 1 张中间帧，可直接修改观察效果
constexpr int k_interpolate_factor = 3;

// 窗口名称常量
constexpr const char* k_window_raw = "原始帧";     // 窗口1：显示最新原始帧
constexpr const char* k_window_interp = "插帧 3x"; // 窗口2：依次刷新本批中间帧

int main(int argc, char** argv) {
    // 相机采集线程依赖线程池，先初始化
    thread::get_pool().init(4);

    // 1. 相机探测：无可用相机则打印提示后退出（环境可能无摄像头，不算失败）
    std::vector<int> available_ids = cv_demo::probe_available_cameras();
    if (available_ids.empty()) {
        print(MES::_inf, "<CV_CAM_INTERP> 无可用相机，demo 退出");
        thread::get_pool().shut_down();
        return 0;
    }

    // 2. 选择设备：默认用第一台，argv[1] 可选指定相机 id
    int device_id = available_ids.front();
    if (argc > 1) {
        device_id = std::atoi(argv[1]);
        print(MES::_inf, "<CV_CAM_INTERP> 使用命令行指定的相机 id: {}", device_id);
    }

    // 3. 初始化 GPU：失败时插帧接口内部自动走 CPU 回退
    if (CV::gpu::initialize()) {
        print(MES::_inf, "<CV_CAM_INTERP> 后端: {}", CV::gpu::get_backend_info());
    } else {
        print(MES::_war, "<CV_CAM_INTERP> GPU 初始化失败，插帧将走 CPU 回退");
    }

    // 4. 初始化并启动相机（内部采集线程缓存最新帧）
    CV::RgbCamera camera;
    if (!camera.init(device_id, 30, false) || !camera.start()) {
        print(MES::_err, "<CV_CAM_INTERP> 相机启动失败，demo 退出");
        CV::gpu::shutdown();
        thread::get_pool().shut_down();
        return 1;
    }

    // 5. 主循环：新帧到来时 prev<-curr, curr<-新帧，对 prev/curr 插帧并显示
    cv::Mat prev;  // 上一帧
    cv::Mat curr;  // 当前帧
    long long batch_count = 0; // 完成插帧的批次数
    const auto loop_start = std::chrono::steady_clock::now();
    bool quit = false;
    while (!quit) {
        cv::Mat frame;
        if (!camera.get_color_image(frame) || frame.empty()) {
            if (cv::waitKey(1) == 27) quit = true; // 等帧间隙也响应 ESC
            continue;
        }
        if (curr.empty()) {
            curr = frame; // 首帧仅入缓存，凑齐 prev/curr 后才开始插帧
            continue;
        }

        // 新帧判定：相机采集线程未更新缓存时，get_color_image 返回的 frame
        // 与 curr 共享同一缓冲（data 指针相同），对相同 prev/curr 重复插帧
        // 纯属浪费算力；此时跳过插帧，窗口保持显示上一批结果，仅响应 ESC
        if (frame.data == curr.data) {
            if (cv::waitKey(1) == 27) quit = true; // 等新帧间隙也响应 ESC
            continue;
        }

        prev = curr;
        curr = frame;

        // 防御：prev/curr 尺寸不一致时跳过本轮插帧（相机分辨率恒定，一般不会触发）
        if (prev.size() != curr.size()) {
            print(MES::_war, "<CV_CAM_INTERP> 帧尺寸不一致，跳过本轮插帧");
            continue;
        }

        // 插帧：得到 factor-1 张中间帧（GPU 失败自动 CPU 回退）
        std::vector<cv::Mat> middle_frames =
            CV::gpu::interpolate_frames(prev, curr, k_interpolate_factor);

        // 双窗口显示：窗口1 显示最新原始帧；窗口2 依次刷新本批中间帧
        cv::imshow(k_window_raw, curr);
        for (const auto& middle : middle_frames) {
            if (middle.empty()) continue;
            cv::imshow(k_window_interp, middle);
            if (cv::waitKey(1) == 27) { // ESC 退出
                quit = true;
                break;
            }
        }
        ++batch_count;

        if (cv::waitKey(1) == 27) quit = true; // ESC 退出
    }

    // 6. 退出清理与统计：汇总打印平均处理帧率（每秒完成插帧的批次数）
    camera.stop();
    CV::gpu::shutdown();
    cv::destroyAllWindows();
    const double elapsed_sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
    if (elapsed_sec > 0.0) {
        print(MES::_inf, "<CV_CAM_INTERP> 共处理 {} 批，平均处理帧率 {:.1f} FPS",
              batch_count, static_cast<double>(batch_count) / elapsed_sec);
    }
    thread::get_pool().shut_down();
    return 0;
}

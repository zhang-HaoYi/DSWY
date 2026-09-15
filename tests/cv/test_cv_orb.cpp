/**
 * @file test_cv_orb.cpp
 * @brief ORB 特征检测测试：合成图基准 + 实时摄像头演示
 *
 * 流程: 合成图基准计时 → 拉起摄影机 → 逐帧 ORB → 画关键点 → 窗口刷新
 * 按 ESC 退出
 */

#include "CV/algo/orb.h"
#include <opencv2/opencv.hpp>
#include <chrono>
#include <iostream>

int main() {
    std::cout << "========== ORB 合成图基准 ==========" << std::endl;

    // 合成低纹理图：渐变背景 + 少量方块，验证默认参数的低纹理检出
    cv::Mat synthetic(480, 640, CV_8UC3);
    cv::randu(synthetic, cv::Scalar(90, 90, 90), cv::Scalar(110, 110, 110));
    cv::rectangle(synthetic, {100, 100, 80, 80}, {255, 255, 255}, -1);
    cv::rectangle(synthetic, {400, 250, 60, 60}, {0, 0, 0}, -1);
    cv::circle(synthetic, {320, 240}, 40, {128, 128, 128}, -1);
    cv::GaussianBlur(synthetic, synthetic, {9, 9}, 3.0);   // 模糊模拟低纹理

    // 默认配置（均匀网格 + 低阈值）
    auto t0 = std::chrono::steady_clock::now();
    auto r1 = CV::algo::orb_detect_and_compute(synthetic);
    auto t1 = std::chrono::steady_clock::now();
    if (!r1.ok()) {
        std::cerr << "默认配置失败: " << r1.error_string() << std::endl;
        return 1;
    }
    std::cout << "默认配置: 检出 " << r1.value().detected_count
              << " 点, 耗时 "
              << std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count()
              << " us" << std::endl;

    // 均匀性检查：网格覆盖统计（4x4 网格中有点的格子数）
    {
        int covered[4][4] = {};
        for (const auto& kp : r1.value().key_points) {
            int gx = std::min(3, static_cast<int>(kp.pt.x) / 160);
            int gy = std::min(3, static_cast<int>(kp.pt.y) / 120);
            covered[gy][gx] = 1;
        }
        int total = 0;
        for (auto& row : covered)
            for (int c : row) total += c;
        std::cout << "4x4 网格覆盖: " << total << "/16 格" << std::endl;
    }

    // CLAHE + LSD 配置驱动
    CV::algo::OrbConfig cfg2;
    cfg2.clahe_clip = 2.0f;
    cfg2.enable_lsd = true;
    t0 = std::chrono::steady_clock::now();
    auto r2 = CV::algo::orb_detect_and_compute(synthetic, cfg2);
    t1 = std::chrono::steady_clock::now();
    if (!r2.ok()) {
        std::cerr << "CLAHE+LSD 配置失败: " << r2.error_string() << std::endl;
        return 1;
    }
    std::cout << "CLAHE+LSD: 检出 " << r2.value().detected_count << " 点, "
              << r2.value().line_segments.size() << " 线段, 耗时 "
              << std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count()
              << " us" << std::endl;

    // 描述子匹配一致性验证：同图匹配应接近全对全
    const cv::Mat& desc = r1.value().descriptors;
    auto m1 = CV::algo::orb_match(desc, desc);
    auto m2 = CV::algo::orb_match_good(desc, desc);
    auto m3 = CV::algo::orb_match_flann(desc, desc);
    std::cout << "匹配验证: BF=" << (m1.ok() ? m1.value().size() : 0)
              << ", good=" << (m2.ok() ? m2.value().size() : 0)
              << ", FLANN=" << (m3.ok() ? m3.value().size() : 0)
              << " (描述子数 " << desc.rows << ")" << std::endl;

    // 复用实例逐帧调用一致性（10 次，验证日志去重与缓冲复用路径）
    CV::algo::OrbDetector detector;
    int last_count = -1;
    bool stable = true;
    for (int i = 0; i < 10; ++i) {
        auto r = detector.detect_and_compute(synthetic);
        if (!r.ok() || r.value().detected_count != r1.value().detected_count) stable = false;
        last_count = r.value().detected_count;
    }
    std::cout << "复用实例 10 次调用: 检出 " << last_count
              << (stable ? " (稳定)" : " (不稳定!)") << std::endl;

    // ── 实时摄像头演示 ──
    std::cout << "\n========== ORB 实时摄像头检测 ==========" << std::endl;
    std::cout << "请输入摄像头代号 (0=默认摄像头, -1=跳过): ";
    int cam_index = 0;
    std::cin >> cam_index;
    if (cam_index < 0) {
        std::cout << "跳过摄像头演示" << std::endl;
        return 0;
    }

    cv::VideoCapture cap(cam_index);
    if (!cap.isOpened()) {
        std::cerr << "无法打开摄像头 " << cam_index << std::endl;
        return 1;
    }

    int width = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_WIDTH));
    int height = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_HEIGHT));
    double fps = cap.get(cv::CAP_PROP_FPS);
    std::cout << "摄像头已打开: " << width << "x" << height
              << " @ " << fps << " FPS" << std::endl;
    std::cout << "按 ESC 退出" << std::endl;

    const std::string win_name = "ORB Feature Detection";
    cv::namedWindow(win_name, cv::WINDOW_AUTOSIZE);

    cv::Mat frame, display;
    int frame_count = 0;
    CV::algo::OrbDetector cam_detector;   // 复用实例逐帧调用

    while (true) {
        cap >> frame;
        if (frame.empty()) {
            std::cerr << "读取帧失败" << std::endl;
            break;
        }
        frame_count++;

        auto result = cam_detector.detect_and_compute(frame);
        display = frame.clone();

        if (result.ok() && result.value().detected_count > 0) {
            const auto& kp = result.value().key_points;
            cv::drawKeypoints(frame, kp, display,
                              cv::Scalar(0, 255, 0),
                              cv::DrawMatchesFlags::DRAW_RICH_KEYPOINTS);
            std::string info = "ORB: " + std::to_string(kp.size()) + " features";
            cv::putText(display, info, cv::Point(10, 30),
                        cv::FONT_HERSHEY_SIMPLEX, 0.8,
                        cv::Scalar(0, 255, 255), 2);
        } else {
            cv::putText(display, "ORB: 0 features", cv::Point(10, 30),
                        cv::FONT_HERSHEY_SIMPLEX, 0.8,
                        cv::Scalar(0, 0, 255), 2);
        }

        std::string fps_info = "Frame: " + std::to_string(frame_count);
        cv::putText(display, fps_info, cv::Point(10, 60),
                    cv::FONT_HERSHEY_SIMPLEX, 0.6,
                    cv::Scalar(200, 200, 200), 1);

        cv::imshow(win_name, display);

        int key = cv::waitKey(1);
        if (key == 27) {
            std::cout << "\nESC 按下，退出" << std::endl;
            break;
        }
    }

    cap.release();
    cv::destroyAllWindows();

    std::cout << "共处理 " << frame_count << " 帧" << std::endl;
    std::cout << "========== ORB 演示结束 ==========" << std::endl;
    return 0;
}

/**
 * @file test_cv_orb.cpp
 * @brief ORB 实时摄像头特征点检测演示
 *
 * 流程: 拉起摄影机 → 逐帧 ORB → 画关键点 → 窗口刷新
 * 按 ESC 退出
 */

#include "CV/algo/orb.h"
#include <opencv2/opencv.hpp>
#include "message/print.hpp"
#include <iostream>

int main() {
    MES::get_console().set_console_utf8();

    std::cout << "========== ORB 实时摄像头检测 ==========" << std::endl;
    std::cout << "请输入摄像头代号 (0=默认摄像头): ";

    int cam_index = 0;
    std::cin >> cam_index;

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

    CV::algo::OrbConfig cfg;
    cfg.n_features = 500;
    cfg.scale_factor = 1.2f;
    cfg.n_levels = 8;

    cv::Mat frame, gray, display;
    int frame_count = 0;

    while (true) {
        cap >> frame;
        if (frame.empty()) {
            std::cerr << "读取帧失败" << std::endl;
            break;
        }

        frame_count++;

        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);

        auto result = CV::algo::orb_detect_and_compute(gray, cfg);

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

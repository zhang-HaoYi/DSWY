// infer_loop.cpp - 实时检测循环实现

#include "infer_loop.h"

#include <chrono>
#include <cstdio>
#include <thread>

#include "CV_frame/camera/rgb_camera.h"
#include "message/print.hpp"

namespace yolov8_demo {

AI::inference::tensor_data mat_to_tensor(const cv::Mat& bgr) {
    AI::inference::tensor_data t;
    const int h = bgr.rows;
    const int w = bgr.cols;
    if (h <= 0 || w <= 0) return t;

    t.shape = {h, w, 3};
    t.data.assign(static_cast<size_t>(3) * w * h, 0.0f);

    auto* plane0 = t.data.data();                // R 平面
    auto* plane1 = plane0 + static_cast<size_t>(w) * h;  // G 平面
    auto* plane2 = plane1 + static_cast<size_t>(w) * h;  // B 平面

    if (bgr.channels() == 3) {
        // 逐行拷贝并完成 BGR → RGB 平面重排
        for (int y = 0; y < h; ++y) {
            const uchar* row = bgr.ptr<uchar>(y);
            size_t row_offset = static_cast<size_t>(y) * w;
            for (int x = 0; x < w; ++x) {
                size_t idx = row_offset + static_cast<size_t>(x);
                plane0[idx] = row[x * 3 + 2]; // R
                plane1[idx] = row[x * 3 + 1]; // G
                plane2[idx] = row[x * 3 + 0]; // B
            }
        }
    } else {
        // 灰度或其他：三平面取同一通道
        for (int y = 0; y < h; ++y) {
            const uchar* row = bgr.ptr<uchar>(y);
            size_t row_offset = static_cast<size_t>(y) * w;
            for (int x = 0; x < w; ++x) {
                size_t idx = row_offset + static_cast<size_t>(x);
                uchar v = row[x]; // 单通道（灰度）
                plane0[idx] = v;
                plane1[idx] = v;
                plane2[idx] = v;
            }
        }
    }
    return t;
}

int run_infer_loop(const yolov8_config& cfg, AI::inference::inference_builder builder) {
    using clock = std::chrono::steady_clock;

    // 应用推理后端与阈值
    builder.device(cfg.device);
    builder.conf_threshold(cfg.conf_threshold);
    builder.iou_threshold(cfg.iou_threshold);

    // 打开相机（相机线程由 CV 模块内部线程池驱动，产帧到缓存）
    CV::RGB_Camera cam;
    if (!cam.init(cfg.camera_id, cfg.fps, false)) {
        print(MES::_err, "<yolov8_demo> 相机初始化失败，编号 {}", cfg.camera_id);
        return -1;
    }
    if (!cam.start()) {
        print(MES::_err, "<yolov8_demo> 相机采集线程启动失败");
        return -1;
    }
    print(MES::_inf, "<yolov8_demo> 相机就绪: 设备#{} {}fps；按 ESC 或 q 退出", cfg.camera_id, cfg.fps);

    const std::string win_name = "YOLOv8 实时检测";
    cv::namedWindow(win_name, cv::WINDOW_NORMAL);

    // 推理耗时滚动平均值（近 30 帧）
    double avg_ms = 0.0;
    int frame_count = 0;

    while (true) {
        cv::Mat frame;
        if (!cam.get_color_image(frame) || frame.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        auto t0 = clock::now();
        auto tensor = mat_to_tensor(frame);
        auto res = builder.run(tensor); // 触发首次模型加载与后续推理
        auto t1 = clock::now();
        double el_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        // 滚动平均耗时
        if (frame_count < 30) {
            avg_ms = (avg_ms * frame_count + el_ms) / (frame_count + 1);
            ++frame_count;
        } else {
            avg_ms = avg_ms * 0.95 + el_ms * 0.05;
        }

        if (res.ok()) {
            const auto dr = res.detections();
            for (const auto& d : dr.detections) {
                cv::rectangle(frame,
                    cv::Point(static_cast<int>(d.x1), static_cast<int>(d.y1)),
                    cv::Point(static_cast<int>(d.x2), static_cast<int>(d.y2)),
                    cv::Scalar(0, 0, 255), 2);
                std::string label =
                    d.label.empty() ? std::to_string(d.class_id) : d.label;
                label += " " + std::to_string(static_cast<int>(d.confidence * 100)) + "%";
                cv::putText(frame, label,
                    cv::Point(static_cast<int>(d.x1), std::max(0, static_cast<int>(d.y1) - 5)),
                    cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(0, 255, 0), 1);
            }
        }

        char info[64];
        std::snprintf(info, sizeof(info), "Infer: %.1f ms  (%.1f fps)", el_ms,
                      avg_ms > 0.0 ? 1000.0 / avg_ms : 0.0);
        cv::putText(frame, info, cv::Point(8, 20), cv::FONT_HERSHEY_SIMPLEX,
                    0.55, cv::Scalar(0, 255, 255), 1);

        cv::imshow(win_name, frame);
        int key = cv::waitKey(1);
        if (key == 27 || key == 'q' || key == 'Q') break; // ESC / q 退出
    }

    cv::destroyWindow(win_name);
    cam.stop();
    print(MES::_inf, "<yolov8_demo> 实时检测结束");
    return 0;
}

} // namespace yolov8_demo
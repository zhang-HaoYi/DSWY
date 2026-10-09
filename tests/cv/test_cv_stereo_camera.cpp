// test_cv_stereo_camera.cpp
// 双目相机交互式 demo：StereoCamera 以左右拼接模式采集（设备输出 2560×720 拼接
// 帧，内部拆分为两个 1280×720 单目），视差深度图由专用深度线程异步计算（GPU
// 计算着色器优先、CPU SGBM 回退），早期帧可能为空/全零。主循环取左目/右目/
// 深度图组装 640×360（16:9）的"倒立品字形" 3 拼图预览画布（相机帧 1280×720
// 降采样 1/4 后贴入）：上排左/右目，下排深度图居中——视差图为
// CV_32FC1，对视差>0 的有效像素做 min-max 归一化后 COLORMAP_JET 伪彩显示。
// 注意：init 的 show 传 false——基类预览只显示左目单窗口，本 demo 用自己的
// 3 拼图预览替代它，故关闭基类预览避免重复窗口。
// 交互式 GUI 程序，主要用于手动运行观察双目+深度效果（ESC 退出）。
// 调试热键：'1' 唯一性检验开关 '2' 散斑过滤开关 '3' 左右一致性开关（仅 GPU 路径）
// '4' GPU/CPU 路径切换——定位真机过度剔除用，画布左下角 OSD 实时显示四项参数状态
#include "CV/camera/stereo_camera.h"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <opencv2/opencv.hpp>

#include <chrono>
#include <cstdlib>

// 相机参数：左右拼接、单目 1280×720、30fps（设备按 2 倍请求 2560×720 拼接帧）
constexpr int k_mono_width = 1280;
constexpr int k_mono_height = 720;
constexpr int k_fps = 30;

// 3 拼图预览画布（倒立的品字形）：相机帧 1280×720 用 INTER_AREA 降采样 1/4
// 贴入面板，上排左右目各 320×180，下排深度 320×180 居中，画布 640×360（16:9）
constexpr int k_panel_width = k_mono_width / 4;     // 单面板宽 320
constexpr int k_panel_height = k_mono_height / 4;   // 单面板高 180
constexpr int k_canvas_width = 2 * k_panel_width;   // 640
constexpr int k_canvas_height = 2 * k_panel_height; // 360

// 面板标注边距：标注坐标 = 面板原点 + 边距
constexpr int k_label_margin_x = 8;  // 距面板左缘
constexpr int k_label_margin_y = 18; // 文字基线距面板顶缘

// 预览窗口名
constexpr const char* k_window_name = "Stereo 3-Panel";

int main(int argc, char** argv) {
    // 1. 设备 id：argv[1] 指定，未传默认 0 并打印用法提示
    int device_id = 0;
    if (argc > 1) {
        device_id = std::atoi(argv[1]);
    } else {
        print(MES::_inf, "<CV_STEREO> 未传设备 id，默认使用 0（用法: test_cv_stereo_camera.exe <device_id>）");
    }

    // 2. 采集/深度线程依赖线程池，先初始化（照抄插帧 demo）
    thread::get_pool().init(4);

    // 3. 初始化双目相机：左右拼接、单目 1280×720、30fps。show=false——基类
    //    预览只显示左目单窗口，本 demo 用自己的 3 拼图预览替代（见主循环）
    CV::StereoCamera camera;
    if (!camera.init(device_id, CV::StereoCamera::stereo_layout::left_right,
                     cv::Size(k_mono_width, k_mono_height), k_fps, false)) {
        print(MES::_err, "<CV_STEREO> 双目相机初始化失败（device_id={}），demo 退出", device_id);
        thread::get_pool().shut_down();
        return 1;
    }

    // 4. 布局校验（第一层）：init 成功后布局必须已解析为 left_right
    if (camera.layout() != CV::StereoCamera::stereo_layout::left_right) {
        print(MES::_err, "<CV_STEREO> 布局校验失败：期望 left_right，实际解析为其他布局，demo 退出");
        thread::get_pool().shut_down();
        return 1;
    }

    // 5. 深度默认参数：u=0（关唯一性检验，EMA 平滑后歧义已摊薄，真机 A/B 关收益更高）、
    //    s=100（散斑过滤）、lr=1（左右一致性开）——覆盖库默认 u=5，启动即为当前最佳视觉状态
    CV::StereoCamera::stereo_depth_params depth_cfg;
    depth_cfg.uniqueness_ratio = 0;
    depth_cfg.speckle_window_size = 100;
    depth_cfg.lr_check = true;
    camera.set_depth_params(depth_cfg);

    // 6. 启动采集线程（内部拆分左右目 + 唤醒深度线程）
    if (!camera.start()) {
        print(MES::_err, "<CV_STEREO> 相机启动失败，demo 退出");
        thread::get_pool().shut_down();
        return 1;
    }

    // 7. 主循环：取左目/右目/深度图 → 组装 3 拼图画布 → 显示
    bool size_validated = false; // 首批有效左右目帧的尺寸校验只做一次
    long long loop_frames = 0;   // 主循环帧计数（收尾统计用）
    const auto loop_start = std::chrono::steady_clock::now();
    bool quit = false;
    while (!quit) {
        cv::Mat left, right, depth; // 深拷贝出池的左右目与视差图快照
        const bool has_left = camera.get_left_image(left) && !left.empty();
        const bool has_right = camera.get_right_image(right) && !right.empty();
        // 视差图由专用深度线程异步计算，早期帧可能为空
        const bool has_depth = camera.get_depth_image(depth) && !depth.empty();

        // 每帧取一次深度参数快照（互斥拷贝）：左下角 OSD 实时显示与热键切换共用，
        // 热键以本快照为基底改字段后经 set_depth_params 整体写回
        const CV::StereoCamera::stereo_depth_params depth_pms = camera.depth_params();

        // 布局校验（第二层）：等到首批有效左右目帧后，校验左右目尺寸均为
        // 1280×720——即拼接帧 2560×720 被正确展开为两个 1280×720 单目。
        // 左右目为同帧成对缓存（单锁成对替换），首帧起即同时有效
        if (!size_validated && has_left && has_right) {
            if (left.size() == cv::Size(k_mono_width, k_mono_height) &&
                right.size() == cv::Size(k_mono_width, k_mono_height)) {
                size_validated = true;
                print(MES::_inf, "<CV_STEREO> 布局校验通过：拼接帧 2560×720 → 左右目各 1280×720");
            } else {
                print(MES::_err, "<CV_STEREO> 布局校验失败：左目 {}×{} / 右目 {}×{}，期望均为 1280×720，demo 退出",
                      left.cols, left.rows, right.cols, right.rows);
                camera.stop();
                cv::destroyAllWindows();
                thread::get_pool().shut_down();
                return 1;
            }
        }

        // 深度面板内容：视差图 CV_32FC1 → 有效像素（视差>0）min-max 归一化到
        // 0..255 → COLORMAP_JET 伪彩转 3 通道。视差<=0 的无效像素先清零再伪彩
        // （深蓝端）。深度为空或全零（早期帧常态）时
        // depth_view 保持空，下方深度面板画占位提示
        cv::Mat depth_view;
        if (has_depth) {
            // 仅统计视差>0 的有效像素范围（掩码无有效像素时由下方条件兜底走占位分支）
            double min_disp = 0.0, max_disp = 0.0;
            cv::minMaxLoc(depth, &min_disp, &max_disp, nullptr, nullptr, depth > 0);
            if (max_disp > 0.0 && max_disp > min_disp) {
                // [min_disp, max_disp] 线性映射到 [0, 255]：y = (x - min)·scale
                const double scale = 255.0 / (max_disp - min_disp);
                cv::Mat depth_u8;
                cv::convertScaleAbs(depth, depth_u8, scale, -min_disp * scale);
                depth_u8.setTo(0, depth <= 0); // 无效像素（视差<=0）清零，避免绝对值映射伪影
                cv::applyColorMap(depth_u8, depth_view, cv::COLORMAP_JET);
            }
        }

        // ===== 组装 3 拼图画布（倒立的品字形，画布初始化即全黑作缺帧填充） =====
        cv::Mat canvas(k_canvas_height, k_canvas_width, CV_8UC3, cv::Scalar::all(0));

        // 上排左目面板 (0,0)：1280×720 帧降采样 1/4 到 320×180 后贴入，缺失或
        // 尺寸异常时保持黑色，不崩溃
        cv::Mat left_panel = canvas(cv::Rect(0, 0, k_panel_width, k_panel_height));
        if (has_left) {
            cv::Mat left_small;
            cv::resize(left, left_small, left_panel.size(), 0, 0, cv::INTER_AREA);
            if (left_small.size() == left_panel.size()) {
                left_small.copyTo(left_panel); // 左右目为 BGR 3 通道，直接整块拷贝
            }
        }

        // 上排右目面板 (320,0)
        cv::Mat right_panel = canvas(cv::Rect(k_panel_width, 0, k_panel_width, k_panel_height));
        if (has_right) {
            cv::Mat right_small;
            cv::resize(right, right_small, right_panel.size(), 0, 0, cv::INTER_AREA);
            if (right_small.size() == right_panel.size()) {
                right_small.copyTo(right_panel);
            }
        }

        // 下排深度面板（x 居中，y=180）：伪彩深度降采样 1/4 到 320×180 后贴入，
        // 空/全零时画占位提示
        cv::Mat depth_panel = canvas(cv::Rect((k_canvas_width - k_panel_width) / 2,
                                              k_panel_height, k_panel_width, k_panel_height));
        if (!depth_view.empty()) {
            cv::Mat depth_small;
            cv::resize(depth_view, depth_small, depth_panel.size(), 0, 0, cv::INTER_AREA);
            if (depth_small.size() == depth_panel.size()) {
                depth_small.copyTo(depth_panel);
            }
        } else {
            cv::putText(depth_panel, "Depth: waiting...",
                        cv::Point(k_panel_width / 4, k_panel_height / 2 + 5),
                        cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(200, 200, 200), 1);
        }

        // 面板标注（贴图后叠加，保证可见）+ 角落操作提示：字号/边距随 1/4 画布
        // 缩小，标注坐标 = 面板原点 + (k_label_margin_x, k_label_margin_y)
        cv::putText(canvas, "Left", cv::Point(k_label_margin_x, k_label_margin_y),
                    cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 0), 1);
        cv::putText(canvas, "Right", cv::Point(k_panel_width + k_label_margin_x, k_label_margin_y),
                    cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 0), 1);
        cv::putText(canvas, "Depth",
                    cv::Point((k_canvas_width - k_panel_width) / 2 + k_label_margin_x,
                              k_panel_height + k_label_margin_y),
                    cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 0), 1);
        // 左下角参数状态 OSD（实时显示深度参数四项，调试过度剔除用）：
        // "U:10 S:100 LR:1 GPU:1" —— U=uniqueness_ratio（0=关唯一性检验）
        // S=speckle_window_size（0=关散斑）LR=lr_check（仅 GPU 路径消费）
        // GPU=prefer_gpu（0 时走 CPU SGBM 对照），位置在 ESC 提示上一行
        cv::putText(canvas,
                    cv::format("U:%d S:%d LR:%d GPU:%d",
                               depth_pms.uniqueness_ratio, depth_pms.speckle_window_size,
                               depth_pms.lr_check ? 1 : 0, depth_pms.prefer_gpu ? 1 : 0),
                    cv::Point(k_label_margin_x, k_canvas_height - k_label_margin_x - 14),
                    cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(0, 255, 255), 1);
        cv::putText(canvas, "ESC: quit",
                    cv::Point(k_label_margin_x, k_canvas_height - k_label_margin_x),
                    cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(255, 255, 255), 1);

        // 显示（imshow/waitKey 必须主线程调用，HighGUI 限制）
        cv::imshow(k_window_name, canvas);
        ++loop_frames;
        // 30ms 轮询即可满足预览刷新节奏，避免 waitKey(1) 每秒约千次的 CPU 空转
        const int key = cv::waitKey(30);
        if (key == 27) {
            quit = true; // ESC 退出
        } else if (key >= '1' && key <= '4') {
            // 调试热键（逐层定位真机过度剔除）：'1' 唯一性检验 10↔0、'2' 散斑过滤
            // 100↔0、'3' 左右一致性 true↔false（仅 GPU 路径消费）、'4' GPU↔CPU SGBM 对照。
            // set_depth_params 会整体覆盖参数结构体，故以本帧快照为基底改单字段再写回
            CV::StereoCamera::stereo_depth_params pms = depth_pms;
            const char* switched = "";
            switch (key) {
            case '1':
                // 恢复值与新默认 5 一致（R2.3：视差轴平滑后 5% 足够，10% 真机过度剔除）
                pms.uniqueness_ratio = pms.uniqueness_ratio > 0 ? 0 : 5;
                switched = "uniqueness_ratio";
                break;
            case '2':
                pms.speckle_window_size = pms.speckle_window_size > 0 ? 0 : 100;
                switched = "speckle_window_size";
                break;
            case '3':
                pms.lr_check = !pms.lr_check;
                switched = "lr_check";
                break;
            case '4':
                pms.prefer_gpu = !pms.prefer_gpu;
                switched = "prefer_gpu";
                break;
            default:
                break;
            }
            camera.set_depth_params(pms);
            // 写回后重取快照打日志，展示真实生效的四项参数状态（bool 以 0/1 打印）
            const auto latest = camera.depth_params();
            print(MES::_inf, "<CV_STEREO> 切换 {}，当前参数: uniqueness_ratio={} speckle_window_size={} lr_check={} prefer_gpu={}",
                  switched, latest.uniqueness_ratio, latest.speckle_window_size,
                  latest.lr_check ? 1 : 0, latest.prefer_gpu ? 1 : 0);
        }
    }

    // 8. 收尾：停采集（深度线程与 RHI 资源由析构兜底 join/释放）→ 关 GUI → 关线程池
    camera.stop();
    cv::destroyAllWindows();

    // 9. 统计：运行秒数与主循环帧率（仿照插帧 demo 结尾，简化版）
    const double elapsed_sec =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - loop_start).count();
    if (elapsed_sec > 0.0) {
        print(MES::_inf, "<CV_STEREO> 运行 {:.1f} 秒，主循环 {} 帧（{:.1f} FPS）",
              elapsed_sec, loop_frames, static_cast<double>(loop_frames) / elapsed_sec);
    }
    thread::get_pool().shut_down();
    return 0;
}

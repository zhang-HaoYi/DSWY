// test_cv_stereo_camera.cpp
// 双目相机交互式 demo：StereoCamera 以左右拼接模式采集（设备输出 2560×720 拼接
// 帧，内部拆分为两个 1280×720 单目），深度图由专用深度线程异步计算（GPU
// 计算着色器优先、CPU SGBM 回退），早期帧可能为空/全零。主循环取左目/右目/
// 深度图组装 640×360（16:9）的"倒立品字形" 3 拼图预览画布（相机帧 1280×720
// 降采样 1/4 后贴入）：上排左/右目，下排深度图居中——深度图为 CV_32FC1，
// 单位由 camera.depth_unit() 给出：默认内置标定有效时为公制米（无效像素 0.0f），
// 标定被置无效时退回视差（无效哨兵 -1000.0f）。深度伪彩经库内 CV::depth_to_colormap
// 渲染：有效像素按 1%/99% 百分位裁剪后归一化，近处暖色/远处冷色，无效像素纯黑；
// 深度面板底部叠加该函数返回的实际渲染区间（与伪彩映射同一口径），左下角 OSD 末尾
// 标出当前单位。历史实现用全图 min/max 归一化，米制双曲线下一个 600 m 的噪声像素
// 就把整幅图压成 JET(0) 深蓝（真机"深度图全蓝"），故改为库内百分位方案。
// 注意：init 的 show 传 false——基类预览只显示左目单窗口，本 demo 用自己的
// 3 拼图预览替代它，故关闭基类预览避免重复窗口。
// 交互式 GUI 程序，主要用于手动运行观察双目+深度效果（ESC 退出）。
// 调试热键：'1' 唯一性检验开关 '2' 散斑过滤开关 '3' 左右一致性开关（仅 GPU 路径）
// '4' GPU/CPU 路径切换——定位真机过度剔除用，画布左下角 OSD 实时显示四项参数状态
#include "CV/camera/depth_colormap.h"   // 深度伪彩：百分位裁剪 + 近暖远冷（库内公用实现）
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
        cv::Mat left, right, depth; // 深拷贝出池的左右目与深度图快照
        const bool has_left = camera.get_left_image(left) && !left.empty();
        const bool has_right = camera.get_right_image(right) && !right.empty();
        // 深度图由专用深度线程异步计算，早期帧可能为空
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

        // 深度面板内容：深度图 CV_32FC1 → CV::depth_to_colormap 伪彩转 3 通道。
        //
        // 有效判据统一取 z > 0：米制无效值是 0.0f，视差模式的无效哨兵是
        // -1000.0f，两者都落在 z > 0 之外。注意这不是"原实现按视差写 > -999
        // 过滤"的修正——原实现从米制改造起用的就是 depth > 0 掩码，本次只是把
        // 该判据收进库函数（DepthColormapParams::valid_requires_positive_），
        // 调用点不再自己写掩码。
        //
        // 为什么不再手写 min/max 归一化（真机缺陷）：米制深度 Z = fx*B/d = 60/d
        // 是双曲线，视差趋零时深度趋于无穷——一个视差 0.1 的噪声像素就是 600 m。
        // 全图 min/max 归一化下 max 变 600、scale 约 0.42，真实场景 2 m 的像素算出
        // 0.58 取整为 0，整幅图落到 JET(0) 深蓝，真机表现为"深度图全蓝、看不出
        // 结构"。库函数改用 1%/99% 百分位裁剪 + 固定量程钳制，并用近暖远冷的
        // 反转色表（深度图惯例），同时把无效像素置纯黑以区别于最近的深度。
        // 视差模式（标定无效）必须置 invert=false：视差越大越近，方向与米制相反。
        const CV::DepthUnit depth_unit = camera.depth_unit();
        const bool depth_is_meters = (depth_unit == CV::DepthUnit::meters);
        // 单位标签与数值格式随 depth_unit() 切换，OSD 与伪彩图永远同一口径
        const char* unit_label = depth_is_meters ? "m" : "px";
        cv::Mat depth_view;
        // 伪彩图实际使用的归一化区间（无有效像素时保持 0，供 OSD 兜底）
        double min_depth = 0.0, max_depth = 0.0;
        if (has_depth) {
            // 米制：近处暖色；视差：远处暖色（数值越大越近，故关闭反转）
            CV::DepthColormapParams cmap_params;
            cmap_params.invert_ = depth_is_meters;
            // 米制深度给一个 20 m 的观察上限：双目在 1280x720、96 视差下，20 m
            // 对应视差 3 像素，再远已是不可靠的歧义匹配，钳掉可避免偶尔的
            // 中等离群值（如 30 m）把整幅图的动态范围吃掉一半。
            // 整个场景都比 20 m 远时（室外）库内会回退到百分位原区间，不会整帧
            // 失败，因此这个上限只影响"能看到多远"，不会让深度面板停摆。
            cmap_params.max_range_ = depth_is_meters ? 20.0f : 0.0f;
            const auto cmap = CV::depth_to_colormap(depth, depth_view, cmap_params);
            if (cmap.ok()) {
                // OSD 显示伪彩图的实际渲染区间，而不是全图 min/max：文字读数与
                // 颜色映射同一口径，看图时不会被离群值造成的假范围误导
                min_depth = cmap.value().lo_;
                max_depth = cmap.value().hi_;
            } else {
                // 无有效像素（早期帧常态）：depth_view 保持空，下方画占位提示
                depth_view.release();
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
            // 深度面板底部叠加有效范围：米制按 z=%.2fm 显示（视差模式退回像素）。
            // 单位随 depth_unit() 走，数值与伪彩图的归一化口径一致
            const char* range_text = depth_is_meters
                ? "z=%.2f..%.2fm"
                : "d=%.1f..%.1fpx";
            cv::putText(depth_panel, cv::format(range_text, min_depth, max_depth),
                        cv::Point(k_label_margin_x, k_panel_height - 8),
                        cv::FONT_HERSHEY_SIMPLEX, 0.4, cv::Scalar(255, 255, 255), 1);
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
        // 深度面板标注带单位：米制 "Depth (m)"、视差 "Depth (px)"，
        // 与 depth_unit() 一致，避免看图时把米当像素（或反之）
        cv::putText(canvas, depth_is_meters ? "Depth (m)" : "Depth (px)",
                    cv::Point((k_canvas_width - k_panel_width) / 2 + k_label_margin_x,
                              k_panel_height + k_label_margin_y),
                    cv::FONT_HERSHEY_SIMPLEX, 0.45, cv::Scalar(0, 255, 0), 1);
        // 左下角参数状态 OSD（实时显示深度参数四项，调试过度剔除用）：
        // "U:10 S:100 LR:1 GPU:1" —— U=uniqueness_ratio（0=关唯一性检验）
        // S=speckle_window_size（0=关散斑）LR=lr_check（仅 GPU 路径消费）
        // GPU=prefer_gpu（0 时走 CPU SGBM 对照），末尾追加深度单位（m/px），
        // 位置在 ESC 提示上一行
        cv::putText(canvas,
                    cv::format("U:%d S:%d LR:%d GPU:%d %s",
                               depth_pms.uniqueness_ratio, depth_pms.speckle_window_size,
                               depth_pms.lr_check ? 1 : 0, depth_pms.prefer_gpu ? 1 : 0,
                               unit_label),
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

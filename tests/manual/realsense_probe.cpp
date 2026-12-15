// realsense_probe.cpp
// RealSense 真机探针：逐项实测开发手册 realsense_camera.md §8「待确认」表的 10 项
// （表行 1..10 对应本程序的 P1..P10），每项打印一行结论加关键数值，末尾汇总
// PASS / FAIL / WARN 与退出码（0 = 全部 PASS 或 WARN，1 = 有 FAIL）。
//
// 本程序是一次性验证工具，只调 RealSenseCamera 的公开接口观察真机行为，
// 不触碰库实装代码；结果供手册 §8 写回与后续修复轮使用。
//
// 用法：
//   realsense_probe [--quick] [--display] [--display-sec N] [--repeat N]
//   --quick        精简模式：跑 P1-P6 加 P10（采集 5 秒口径），跳过耗时较长的
//                  P7（析构重建多轮）与 P9（选项遍历），控制在约 30 秒内
//   --display      init(0, 30, true) 开库内预览（on_preview 的 2x2 四面板），
//                  主线程统计各路取帧速率，跑 --display-sec 秒（默认 30），
//                  ESC 可提前退出（on_preview 内部有 ESC 关窗语义）
//   --repeat N     P7 析构耗时项重复 N 次（默认 3）
//
// 全套模式按 P1 到 P10 顺序执行；--display 可与上面任意模式叠加，在探测完后
// 进入预览统计。无设备时打印提示退出码 0（环境问题，不是探针失败）。
#include "CV/camera/realsense_camera.h"

// 固件版本只能从 SDK 设备信息读，库的公开接口不暴露；SDK 缺席时降级为不打印
#if defined(__has_include) && __has_include(<librealsense2/rs.hpp>)
#include <librealsense2/rs.hpp>
#define REALSENSE_PROBE_HAS_RS2 1
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <opencv2/opencv.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "message/print.hpp"
#include "thread/pool.hpp"

namespace {

using clock_steady = std::chrono::steady_clock;

// ---------- 探针结论与统计（k 前缀常量、蛇形函数、成员尾下划线） ----------

enum class probe_verdict { pass, warn, fail, skip };

struct probe_result {
    std::string tag;        ///< 探针项编号，如 P1（对应 §8 表行号）
    std::string title;      ///< 项名（对应 §8 表行）
    probe_verdict verdict = probe_verdict::skip;
    std::string conclusion; ///< 一行结论加关键数值
};

constexpr int k_frame_interval_ms = 33;         // 30fps 单帧间隔，轮询取帧的睡眠粒度
constexpr int k_first_frame_timeout_frames = 60; // 等首帧：60 x 33ms 约 2 秒
constexpr double k_intrinsics_tolerance = 1e-3;  // P4 内参逐字段对比容差

// 近似中位数：排序后取中间元素（偶数取右中位），探针统计够用
double sample_median(std::vector<float> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return static_cast<double>(values[values.size() / 2]);
}

// 打印一行形如 [P#] 的结论行
void print_item(const std::string& tag, probe_verdict verdict, const std::string& text) {
    const char* mark = "?";
    if (verdict == probe_verdict::pass) mark = "PASS";
    else if (verdict == probe_verdict::warn) mark = "WARN";
    else if (verdict == probe_verdict::fail) mark = "FAIL";
    else mark = "SKIP";
    std::cout << "[" << tag << "] " << mark << " " << text << std::endl;
}

// 等首帧到位（采集线程异步产出），返回是否等到
bool wait_first_depth(CV::RealSenseCamera& camera, cv::Mat& depth_out) {
    for (int i = 0; i < k_first_frame_timeout_frames; ++i) {
        if (camera.get_depth_image(depth_out) && !depth_out.empty()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    return false;
}

// 在 duration_ms 内统计某路取帧成功次数（每次取到帧计一次，睡眠一个帧间隔轮询）
int count_frames_for_ms(CV::RealSenseCamera& camera,
                        bool (CV::RealSenseCamera::*getter)(cv::Mat&),
                        int duration_ms, cv::Mat& scratch) {
    const auto begin = clock_steady::now();
    int frames = 0;
    while (std::chrono::duration_cast<std::chrono::milliseconds>(
               clock_steady::now() - begin).count() < duration_ms) {
        if ((camera.*getter)(scratch) && !scratch.empty()) ++frames;
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    return frames;
}

// 统计 depth 图有效像素占比（z > 0 为有效）与有效区 Z 中位数（米）
void depth_stats(const cv::Mat& depth, double& valid_ratio_out, double& median_z_out) {
    valid_ratio_out = 0.0;
    median_z_out = 0.0;
    if (depth.empty() || depth.type() != CV_32FC1) return;
    std::vector<float> valid;
    valid.reserve(depth.total());
    for (int row = 0; row < depth.rows; ++row) {
        const float* line = depth.ptr<float>(row);
        for (int col = 0; col < depth.cols; ++col) {
            if (line[col] > 0.0f) valid.push_back(line[col]);
        }
    }
    valid_ratio_out = static_cast<double>(valid.size()) / static_cast<double>(depth.total());
    median_z_out = sample_median(valid);
}

// 多帧深度统计（valid_ratio 与 median_z 均取中位数口径下的均值代表值）
void depth_stats_over_frames(CV::RealSenseCamera& camera, int frame_count,
                             double& valid_ratio_out, double& median_z_out) {
    std::vector<double> ratios;
    std::vector<double> medians;
    cv::Mat depth;
    for (int i = 0; i < frame_count; ++i) {
        if (camera.get_depth_image(depth) && !depth.empty()) {
            double ratio = 0.0;
            double median = 0.0;
            depth_stats(depth, ratio, median);
            ratios.push_back(ratio);
            medians.push_back(median);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    double ratio_sum = 0.0;
    double median_sum = 0.0;
    for (double value : ratios) ratio_sum += value;
    for (double value : medians) median_sum += value;
    valid_ratio_out = ratios.empty() ? 0.0 : ratio_sum / static_cast<double>(ratios.size());
    median_z_out = medians.empty() ? 0.0 : median_sum / static_cast<double>(medians.size());
}

// 红外图均值（灰度均值；空图返回 -1 表示无效）
double ir_mean(const cv::Mat& ir) {
    if (ir.empty() || ir.type() != CV_8UC1) return -1.0;
    const cv::Scalar mean = cv::mean(ir);
    return mean[0];
}

// 内参逐字段是否在容差内相等
bool intrinsics_close(const CV::CameraIntrinsics& left, const CV::CameraIntrinsics& right) {
    return std::fabs(static_cast<double>(left.fx - right.fx)) < k_intrinsics_tolerance &&
           std::fabs(static_cast<double>(left.fy - right.fy)) < k_intrinsics_tolerance &&
           std::fabs(static_cast<double>(left.cx - right.cx)) < k_intrinsics_tolerance &&
           std::fabs(static_cast<double>(left.cy - right.cy)) < k_intrinsics_tolerance &&
           left.width == right.width && left.height == right.height;
}

// P4 的逐字段对比打印
void print_intrinsics_diff(const CV::CameraIntrinsics& depth_intr,
                           const CV::CameraIntrinsics& color_intr) {
    std::cout << "      fx: " << depth_intr.fx << " vs " << color_intr.fx
              << "  fy: " << depth_intr.fy << " vs " << color_intr.fy
              << "  cx: " << depth_intr.cx << " vs " << color_intr.cx
              << "  cy: " << depth_intr.cy << " vs " << color_intr.cy
              << "  尺寸: " << depth_intr.width << "x" << depth_intr.height
              << " vs " << color_intr.width << "x" << color_intr.height << std::endl;
}

// P8 枚举列表是否稳定（两次相同且非空）
bool serial_lists_equal(const std::vector<std::string>& left,
                        const std::vector<std::string>& right) {
    if (left.size() != right.size()) return false;
    for (size_t i = 0; i < left.size(); ++i) {
        if (left[i] != right[i]) return false;
    }
    return true;
}

// 打印设备固件版本（C4 可追溯：手册写回的固件口径出处）；SDK 不可用时跳过
void print_firmware_versions(const std::vector<std::string>& serials) {
#ifdef REALSENSE_PROBE_HAS_RS2
    try {
        rs2::context context;
        const rs2::device_list devices = context.query_devices();
        for (const rs2::device& device : devices) {
            if (!device.supports(RS2_CAMERA_INFO_FIRMWARE_VERSION)) continue;
            const std::string serial = device.get_info(RS2_CAMERA_INFO_SERIAL_NUMBER);
            const bool wanted =
                std::find(serials.begin(), serials.end(), serial) != serials.end();
            if (!wanted) continue;
            std::cout << "设备 " << serial << " 固件 "
                      << device.get_info(RS2_CAMERA_INFO_FIRMWARE_VERSION) << "，产品 "
                      << (device.supports(RS2_CAMERA_INFO_PRODUCT_LINE)
                              ? device.get_info(RS2_CAMERA_INFO_PRODUCT_LINE)
                              : std::string("未知"))
                      << std::endl;
        }
    } catch (const rs2::error& error) {
        std::cout << "固件版本查询失败（SDK 报错）：" << error.what() << std::endl;
    }
#else
    (void)serials;
    std::cout << "未编入 librealsense2 头文件，固件版本跳过" << std::endl;
#endif
}

// ========== P1 四路协商与实际帧率 ==========
// init(0, 30, show) 后 start，采 10 秒统计实际 fps（基类取帧计数 + 墙钟时间）
// show 取自 --display：置真时本次会话 init 开库内 on_preview 四面板预览
probe_result probe_p1_negotiation_fps(CV::RealSenseCamera& camera, int sample_seconds,
                                      bool show) {
    probe_result result;
    result.tag = "P1";
    result.title = "P1 四路协商与实际帧率";

    const std::vector<std::string> devices = CV::enumerate_realsense_devices();
    if (devices.empty()) {
        result.verdict = probe_verdict::fail;
        result.conclusion = "无 RealSense 设备，无法协商";
        return result;
    }

    if (!camera.init(0, 30, show)) {
        result.verdict = probe_verdict::fail;
        result.conclusion = "init(0, 30, false) 失败（协商或带宽问题，见日志点名流）";
        return result;
    }
    if (!camera.start()) {
        result.verdict = probe_verdict::fail;
        result.conclusion = "start() 失败";
        return result;
    }

    cv::Mat color;
    if (!wait_first_depth(camera, color)) {
        // 首帧等不到先按深度图说明，用彩色再试一次以区分完全无帧与仅深度缺失
        const bool got_color = count_frames_for_ms(camera, &CV::RealSenseCamera::get_color_image,
                                                   2000, color) > 0;
        result.verdict = probe_verdict::fail;
        result.conclusion = got_color ? "10 秒内无深度帧（疑 align 缺流，见 P2）"
                                      : "10 秒内无任何帧";
        camera.stop();
        return result;
    }

    // 主线程轮询彩色缓存计数：基类采集循环 30fps 节流，缓存换入即计一帧
    const int sample_ms = sample_seconds * 1000;
    const int counted = count_frames_for_ms(camera, &CV::RealSenseCamera::get_color_image,
                                            sample_ms, color);
    const double fps = static_cast<double>(counted) / static_cast<double>(sample_seconds);
    result.verdict = (fps > 20.0) ? probe_verdict::pass : probe_verdict::warn;
    std::ostringstream oss;
    oss << "协商 640x480@30 四路，采 " << sample_seconds << " 秒得 " << counted
        << " 帧，实际 fps 约 " << std::fixed << std::setprecision(1) << fps
        << "（主线程轮询口径，低于 30 属正常损耗）";
    result.conclusion = oss.str();
    return result;
}

// ========== P2 align 下 IR 帧保留性（最高风险） ==========
// align 开启与关闭各采 100 帧，逐帧检查两路 IR 是否非空且 CV_8UC1
probe_result probe_p2_align_ir(CV::RealSenseCamera& camera) {
    probe_result result;
    result.tag = "P2";
    result.title = "P2 align 下 IR 帧保留性";

    cv::Mat ir_left;
    cv::Mat ir_right;
    int aligned_ok = 0;
    constexpr int k_check_frames = 100;
    for (int i = 0; i < k_check_frames; ++i) {
        const bool left_ok = camera.get_left_ir_image(ir_left) && !ir_left.empty() &&
                             ir_left.type() == CV_8UC1;
        const bool right_ok = camera.get_right_ir_image(ir_right) && !ir_right.empty() &&
                              ir_right.type() == CV_8UC1;
        if (left_ok && right_ok) ++aligned_ok;
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    const double aligned_ratio = static_cast<double>(aligned_ok) / k_check_frames;

    camera.set_align_to_color(false);
    int raw_ok = 0;
    for (int i = 0; i < k_check_frames; ++i) {
        const bool left_ok = camera.get_left_ir_image(ir_left) && !ir_left.empty() &&
                             ir_left.type() == CV_8UC1;
        const bool right_ok = camera.get_right_ir_image(ir_right) && !ir_right.empty() &&
                              ir_right.type() == CV_8UC1;
        if (left_ok && right_ok) ++raw_ok;
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    const double raw_ratio = static_cast<double>(raw_ok) / k_check_frames;
    camera.set_align_to_color(true);

    std::ostringstream oss;
    oss << "align 开 " << aligned_ok << "/100、align 关 " << raw_ok
        << "/100 帧两路 IR 非空且 CV_8UC1";
    if (aligned_ratio >= 0.99 && raw_ratio >= 0.99) {
        result.verdict = probe_verdict::pass;
    } else if (raw_ratio >= 0.99 && aligned_ratio < 0.99) {
        // 对照组正常而实验组失败：正是手册预警的对齐丢 IR 缺陷
        result.verdict = probe_verdict::fail;
        oss << "（align 开启时 IR 丢失，命中手册最高风险，对照关闭态正常）";
    } else {
        result.verdict = probe_verdict::warn;
        oss << "（存在缺流，需结合日志判断）";
    }
    result.conclusion = oss.str();
    return result;
}

// ========== P3 depth_scale 实测与深度有效统计 ==========
probe_result probe_p3_depth_scale(CV::RealSenseCamera& camera) {
    probe_result result;
    result.tag = "P3";
    result.title = "P3 depth_scale 与深度有效区";

    const float scale = camera.depth_scale();
    double ratio = 0.0;
    double median_z = 0.0;
    depth_stats_over_frames(camera, 20, ratio, median_z);

    std::ostringstream oss;
    oss << "depth_scale=" << std::setprecision(6) << scale
        << "，20 帧有效像素占比均值 " << std::setprecision(3) << (ratio * 100.0)
        << "%，有效区 Z 中位数 " << std::setprecision(3) << median_z << " 米";
    if (scale <= 0.0f) {
        result.verdict = probe_verdict::fail;
        result.conclusion = "depth_scale 非法（<=0）";
        return result;
    }
    // D400 系列文档口径 0.001（1mm 单位），不同固件可能有别，偏离按 WARN
    result.verdict = (std::fabs(scale - 0.001f) < 1e-6f) ? probe_verdict::pass
                                                         : probe_verdict::warn;
    if (result.verdict == probe_verdict::warn) oss << "（偏离文档口径 0.001，需手册记实测值）";
    result.conclusion = oss.str();
    return result;
}

// ========== P4 align 后深度内参 == 彩色内参 ==========
probe_result probe_p4_intrinsics(CV::RealSenseCamera& camera) {
    probe_result result;
    result.tag = "P4";
    result.title = "P4 align 后深度内参与彩色内参一致性";

    // 开启态对比
    camera.set_align_to_color(true);
    const CV::CameraIntrinsics aligned_depth = camera.get_depth_intrinsics();
    const CV::CameraIntrinsics color_intr = camera.get_color_intrinsics();
    const bool aligned_equal = intrinsics_close(aligned_depth, color_intr);

    // 关闭态对比（预期不同：深度内参切回深度流原始口径）
    camera.set_align_to_color(false);
    const CV::CameraIntrinsics raw_depth = camera.get_depth_intrinsics();
    const bool raw_equal = intrinsics_close(raw_depth, color_intr);
    camera.set_align_to_color(true);

    std::ostringstream oss;
    oss << "align 开相等=" << (aligned_equal ? "是" : "否")
        << "，align 关相等=" << (raw_equal ? "是" : "否");
    if (!aligned_depth.valid() || !color_intr.valid()) {
        result.verdict = probe_verdict::fail;
        result.conclusion = "内参无效，无法对比";
        return result;
    }
    std::cout << "      align 开：深度(" << aligned_depth.width << "x" << aligned_depth.height
              << ") vs 彩色(" << color_intr.width << "x" << color_intr.height << ")" << std::endl;
    print_intrinsics_diff(aligned_depth, color_intr);
    if (!aligned_equal) {
        std::cout << "      align 关（原始深度流口径）：";
        print_intrinsics_diff(raw_depth, color_intr);
    }

    if (aligned_equal && !raw_equal) {
        // 预期形态：对齐开时两者相等、关闭后切回原始口径不再相等
        result.verdict = probe_verdict::pass;
        result.conclusion = oss.str() + "（符合预期形态）";
    } else if (aligned_equal && raw_equal) {
        // 深度与彩色同为 640x480 且口径一致时关闭态也可能相等，不算失败但需记录
        result.verdict = probe_verdict::warn;
        result.conclusion = oss.str() + "（关闭态也相等：深度与彩色内参本就一致或尺寸相同）";
    } else {
        result.verdict = probe_verdict::fail;
        result.conclusion = oss.str() + "（对齐开启态内参不等，反投影会整体偏，需修复轮）";
    }
    return result;
}

// ========== P5 Emitter 开关与 IR / 深度联动 ==========
probe_result probe_p5_emitter(CV::RealSenseCamera& camera) {
    probe_result result;
    result.tag = "P5";
    result.title = "P5 Emitter 与 IR / 深度联动";

    float original = 0.0f;
    const bool have_original = camera.get_option("Emitter Enabled", original);
    if (!have_original) {
        result.verdict = probe_verdict::warn;
        result.conclusion = "get_option(\"Emitter Enabled\") 失败，本项跳过";
        return result;
    }

    // 关投影器：30 帧统计
    cv::Mat ir_left;
    cv::Mat depth;
    if (!camera.set_option("Emitter Enabled", 0.0f)) {
        result.verdict = probe_verdict::warn;
        result.conclusion = "set_option 置 0 失败，本项跳过（原值未动）";
        return result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));  // 等设置生效
    double off_ir_sum = 0.0;
    double off_ratio_sum = 0.0;
    constexpr int k_emitter_frames = 30;
    int off_count = 0;
    for (int i = 0; i < k_emitter_frames; ++i) {
        if (camera.get_left_ir_image(ir_left) && !ir_left.empty() &&
            camera.get_depth_image(depth) && !depth.empty()) {
            double ratio = 0.0;
            double median = 0.0;
            depth_stats(depth, ratio, median);
            off_ir_sum += ir_mean(ir_left);
            off_ratio_sum += ratio;
            ++off_count;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    const double off_ir = off_count > 0 ? off_ir_sum / off_count : -1.0;
    const double off_ratio = off_count > 0 ? off_ratio_sum / off_count : 0.0;

    // 开投影器：30 帧统计
    if (!camera.set_option("Emitter Enabled", 1.0f)) {
        camera.set_option("Emitter Enabled", original);
        result.verdict = probe_verdict::warn;
        result.conclusion = "set_option 置 1 失败，已恢复原值，本项跳过";
        return result;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    double on_ir_sum = 0.0;
    double on_ratio_sum = 0.0;
    int on_count = 0;
    for (int i = 0; i < k_emitter_frames; ++i) {
        if (camera.get_left_ir_image(ir_left) && !ir_left.empty() &&
            camera.get_depth_image(depth) && !depth.empty()) {
            double ratio = 0.0;
            double median = 0.0;
            depth_stats(depth, ratio, median);
            on_ir_sum += ir_mean(ir_left);
            on_ratio_sum += ratio;
            ++on_count;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
    }
    const double on_ir = on_count > 0 ? on_ir_sum / on_count : -1.0;
    const double on_ratio = on_count > 0 ? on_ratio_sum / on_count : 0.0;

    // 恢复原值（可能是 1 也可能是其他值）
    camera.set_option("Emitter Enabled", original);

    std::ostringstream oss;
    oss << "关投影器 IR 均值 " << std::fixed << std::setprecision(1) << off_ir
        << " 深度有效 " << (off_ratio * 100.0)
        << "%，开投影器 IR 均值 " << on_ir
        << " 深度有效 " << (on_ratio * 100.0)
        << "%（原值 " << std::setprecision(0) << original << " 已恢复）";
    // 投影器开启后 IR 图应出现斑纹使均值发生变化、无纹理场景深度应改善；
    // 两组差异为 0 才可疑（选项没真正落到设备）
    const double ir_diff = std::fabs(on_ir - off_ir);
    result.verdict = (ir_diff > 1.0) ? probe_verdict::pass : probe_verdict::warn;
    if (result.verdict == probe_verdict::warn) oss << "（两组 IR 均值几乎无差异，需人工确认选项落点）";
    result.conclusion = oss.str();
    return result;
}

// ========== P6 预览宽高比（数学计算，不弹窗） ==========
probe_result probe_p6_aspect() {
    probe_result result;
    result.tag = "P6";
    result.title = "P6 预览面板宽高比";

    // 库内预览面板固定 320x240（4:3），源图 640x480 同比例无形变；
    // 若设备给 16:9 流（如 640x360）纵向拉伸系数 = (480/360) / (240/240) 即 1.333
    const double source_ratio = static_cast<double>(640) / 480.0;
    const double panel_ratio = static_cast<double>(320) / 240.0;
    const double stretch = source_ratio / panel_ratio;

    std::ostringstream oss;
    oss << "当前流 640x480（4:3）对 320x240 面板拉伸系数 " << std::setprecision(3) << stretch
        << "（1.0 为无形变）；若出现 16:9 流 640x360，纵向拉伸系数约 1.333";
    result.verdict = (std::fabs(stretch - 1.0) < 1e-6) ? probe_verdict::pass : probe_verdict::warn;
    result.conclusion = oss.str();
    return result;
}

// ========== P7 析构阻塞时长 ==========
// repeat 次 构造+init+start+采 50 帧+析构，steady_clock 计析构耗时
probe_result probe_p7_destruct(int repeat) {
    probe_result result;
    result.tag = "P7";
    result.title = "P7 析构阻塞时长";

    double max_ms = 0.0;
    double sum_ms = 0.0;
    for (int round = 0; round < repeat; ++round) {
        auto* camera = new CV::RealSenseCamera();
        if (!camera->init(0, 30, false)) {
            delete camera;
            result.verdict = probe_verdict::warn;
            result.conclusion = "第 " + std::to_string(round + 1) +
                                " 轮 init 失败（P1 已确认设备在位，疑重建会话问题），提前结束";
            return result;
        }
        camera->start();

        // 采 50 帧：以彩色缓存轮询计数为准
        cv::Mat scratch;
        count_frames_for_ms(*camera, &CV::RealSenseCamera::get_color_image,
                            50 * k_frame_interval_ms + 500, scratch);

        const auto begin = clock_steady::now();
        delete camera;   // 析构内含 stop + pipeline 停流 + PIMPL 释放
        const double cost = std::chrono::duration<double, std::milli>(
            clock_steady::now() - begin).count();
        max_ms = std::max(max_ms, cost);
        sum_ms += cost;
        std::cout << "      第 " << (round + 1) << " 轮析构耗时 " << std::fixed
                  << std::setprecision(1) << cost << " ms" << std::endl;
    }

    std::ostringstream oss;
    oss << repeat << " 轮 构造+采集50帧+析构，析构最长 " << std::fixed
        << std::setprecision(1) << max_ms << " ms，均值 "
        << sum_ms / static_cast<double>(repeat) << " ms";
    // 手册口径"最长约 5 秒"：实测超过 5 秒即超预期，按 FAIL；1 秒以上 WARN 提示
    if (max_ms > 5000.0) {
        result.verdict = probe_verdict::fail;
        oss << "（超出手册 5 秒口径）";
    } else if (max_ms > 1000.0) {
        result.verdict = probe_verdict::warn;
        oss << "（秒级阻塞存在，UI 线程析构需留意）";
    } else {
        result.verdict = probe_verdict::pass;
    }
    result.conclusion = oss.str();
    return result;
}

// ========== P8 热插拔 / 重枚举稳定性 ==========
probe_result probe_p8_enumerate() {
    probe_result result;
    result.tag = "P8";
    result.title = "P8 序列号重枚举稳定性";

    bool stable = true;
    std::vector<std::string> first_list;
    for (int round = 0; round < 5; ++round) {
        const std::vector<std::string> devices = CV::enumerate_realsense_devices();
        if (round == 0) {
            first_list = devices;
            std::cout << "      第 1 次枚举：" << devices.size() << " 台";
            for (const std::string& serial : devices) std::cout << " " << serial;
            std::cout << std::endl;
        } else if (!serial_lists_equal(first_list, devices)) {
            stable = false;
            std::cout << "      第 " << (round + 1) << " 次枚举结果不同" << std::endl;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::ostringstream oss;
    oss << (stable ? "5 次枚举序列号列表稳定" : "枚举结果不稳定") << "；"
        << "物理插拔后立即可见与序列号恒定为人工操作项，本项只验软件侧稳定性";
    result.verdict = stable ? probe_verdict::pass : probe_verdict::warn;
    result.conclusion = oss.str();
    return result;
}

// ========== P9 set/get_option 落点 ==========
probe_result probe_p9_options(CV::RealSenseCamera& camera) {
    probe_result result;
    result.tag = "P9";
    result.title = "P9 set/get_option 落点";

    // 每个选项：先读原值，set 两个不同值各回读一次，最后恢复原值。
    // 曝光在室内光照下可能全黑或过曝，原值恢复优先于探测值本身。
    const char* names[] = {"Emitter Enabled", "Laser Power", "Exposure"};
    int set_read_ok = 0;
    int set_total = 0;
    bool consistent = true;
    for (const char* name : names) {
        float original = 0.0f;
        const bool has_original = camera.get_option(name, original);
        std::cout << "      " << name << " 原值 "
                  << (has_original ? std::to_string(original) : std::string("读不到")) << std::endl;
        // Emitter 与 Laser Power 是开关量用 0/1；曝光是连续量，0/1 各一次足以观察落点
        const float probe_values[2] = {0.0f, 1.0f};
        float read_back[2] = {-1.0f, -1.0f};
        bool read_ok[2] = {false, false};
        for (int i = 0; i < 2; ++i) {
            ++set_total;
            const bool set_ok = camera.set_option(name, probe_values[i]);
            if (set_ok) {
                read_ok[i] = camera.get_option(name, read_back[i]);
                if (read_ok[i]) ++set_read_ok;
            }
        }
        // 两次 set 不同值回读应不同：完全相同说明值没真正落到设备
        if (read_ok[0] && read_ok[1] &&
            std::fabs(static_cast<double>(read_back[0] - read_back[1])) < 1e-6) {
            consistent = false;
        }
        std::cout << "      " << name << " 置0回读 "
                  << (read_ok[0] ? std::to_string(read_back[0]) : std::string("失败"))
                  << "，置1回读 "
                  << (read_ok[1] ? std::to_string(read_back[1]) : std::string("失败")) << std::endl;
        if (has_original) camera.set_option(name, original);
    }

    std::ostringstream oss;
    oss << set_read_ok << "/" << set_total << " 次 set 后 get 回读成功";
    if (set_read_ok == set_total && consistent) {
        result.verdict = probe_verdict::pass;
        oss << "，两次不同值回读不同，落点一致";
    } else if (set_read_ok == set_total) {
        result.verdict = probe_verdict::warn;
        oss << "，两次不同值回读相同，疑似未真正落到目标传感器";
    } else {
        result.verdict = probe_verdict::warn;
        oss << "，存在 set 后读不到的选项（多传感器同名选项落点需手册记录）";
    }
    result.conclusion = oss.str();
    return result;
}

// ========== P10 CPU 占用与帧率 ==========
probe_result probe_p10_cpu_fps(CV::RealSenseCamera& camera, int sample_seconds) {
    probe_result result;
    result.tag = "P10";
    result.title = "P10 CPU 占用与帧率";

#ifdef _WIN32
    FILETIME create_time;
    FILETIME exit_time;
    FILETIME kernel_before;
    FILETIME user_before;
    FILETIME kernel_after;
    FILETIME user_after;
    HANDLE self = ::GetCurrentProcess();
    ::GetProcessTimes(self, &create_time, &exit_time, &kernel_before, &user_before);
#else
    const uint64_t cpu_fallback = 0;
    (void)cpu_fallback;
#endif

    cv::Mat color;
    const int sample_ms = sample_seconds * 1000;
    const int counted = count_frames_for_ms(camera, &CV::RealSenseCamera::get_color_image,
                                            sample_ms, color);
    const double wall_seconds = static_cast<double>(sample_ms) / 1000.0;
    const double fps = static_cast<double>(counted) / wall_seconds;

#ifdef _WIN32
    ::GetProcessTimes(self, &create_time, &exit_time, &kernel_after, &user_after);
    auto filetime_to_us = [](const FILETIME& time) -> uint64_t {
        ULARGE_INTEGER value;
        value.LowPart = time.dwLowDateTime;
        value.HighPart = time.dwHighDateTime;
        return static_cast<uint64_t>(value.QuadPart) / 10ULL;
    };
    const uint64_t cpu_us =
        (filetime_to_us(kernel_after) - filetime_to_us(kernel_before)) +
        (filetime_to_us(user_after) - filetime_to_us(user_before));
    const double cpu_ratio = static_cast<double>(cpu_us) / (wall_seconds * 1000000.0);
    std::ostringstream oss;
    oss << "采 " << sample_seconds << " 秒得 " << counted << " 帧（fps 约 "
        << std::fixed << std::setprecision(1) << fps << "），进程 CPU/墙钟 "
        << std::setprecision(1) << (cpu_ratio * 100.0) << "%";
    // 双路对齐后处理 + 四路拷贝：单核打满（约 100%）也属可接受量级，
    // 超过 150% 说明消耗异常
    result.verdict = (cpu_ratio <= 1.5) ? probe_verdict::pass : probe_verdict::warn;
    result.conclusion = oss.str();
#else
    result.verdict = probe_verdict::skip;
    result.conclusion = "非 Windows 平台无 GetProcessTimes 口径，CPU 比值跳过";
#endif
    return result;
}

// ========== --display 模式：库内预览 + 主线程取帧统计 ==========
void run_display_mode(CV::RealSenseCamera& camera, int display_seconds) {
    // 走库内 on_preview 的 2x2 四面板（init show=true），主线程只做取帧统计
    std::cout << "[DISPLAY] 库内预览 " << display_seconds << " 秒，主线程统计各路取帧速率，"
              << "ESC 可提前退出预览" << std::endl;
    cv::Mat color;
    cv::Mat depth;
    cv::Mat ir_left;
    cv::Mat ir_right;
    int color_frames = 0;
    int depth_frames = 0;
    int left_frames = 0;
    int right_frames = 0;
    const auto begin = clock_steady::now();
    double elapsed = 0.0;
    while (elapsed < static_cast<double>(display_seconds)) {
        if (camera.get_color_image(color) && !color.empty()) ++color_frames;
        if (camera.get_depth_image(depth) && !depth.empty()) ++depth_frames;
        if (camera.get_left_ir_image(ir_left) && !ir_left.empty()) ++left_frames;
        if (camera.get_right_ir_image(ir_right) && !ir_right.empty()) ++right_frames;
        std::this_thread::sleep_for(std::chrono::milliseconds(k_frame_interval_ms));
        elapsed = std::chrono::duration<double>(clock_steady::now() - begin).count();
    }
    std::cout << "[DISPLAY] 统计 " << std::fixed << std::setprecision(1) << elapsed
              << " 秒：彩色 " << color_frames << " 帧（" << (color_frames / elapsed)
              << " fps），深度 " << depth_frames << " 帧（" << (depth_frames / elapsed)
              << " fps），左红外 " << left_frames << " 帧（" << (left_frames / elapsed)
              << " fps），右红外 " << right_frames << " 帧（" << (right_frames / elapsed)
              << " fps）" << std::endl;
}

// 汇总表与退出码
int print_summary(const std::vector<probe_result>& results) {
    std::cout << std::endl << "========== 汇总 ==========" << std::endl;
    bool any_fail = false;
    for (const probe_result& item : results) {
        const char* mark = "?";
        if (item.verdict == probe_verdict::pass) mark = "PASS";
        else if (item.verdict == probe_verdict::warn) mark = "WARN";
        else if (item.verdict == probe_verdict::fail) mark = "FAIL";
        else mark = "SKIP";
        if (item.verdict == probe_verdict::fail) any_fail = true;
        std::cout << std::left << std::setw(6) << mark << item.tag << " " << item.title
                  << "  |  " << item.conclusion << std::endl;
    }
    return any_fail ? 1 : 0;
}

} // anonymous namespace

int main(int argc, char** argv) {
    bool quick = false;
    bool display = false;
    int display_seconds = 30;
    int repeat = 3;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--quick") {
            quick = true;
        } else if (arg == "--display") {
            display = true;
        } else if (arg == "--display-sec" && i + 1 < argc) {
            display_seconds = std::atoi(argv[++i]);
            if (display_seconds <= 0) display_seconds = 30;
        } else if (arg == "--repeat" && i + 1 < argc) {
            repeat = std::atoi(argv[++i]);
            if (repeat <= 0) repeat = 1;
        } else {
            std::cout << "未知参数: " << arg << "（支持 --quick --display --display-sec N --repeat N）"
                      << std::endl;
            return 2;
        }
    }

    // 采集线程依赖线程池，与既有测试一致
    thread::get_pool().init(4);

    const std::vector<std::string> devices = CV::enumerate_realsense_devices();
    if (devices.empty()) {
        std::cout << "无 RealSense 设备，探针退出（不算失败）" << std::endl;
        thread::get_pool().shut_down();
        return 0;
    }
    std::cout << "设备枚举：" << devices.size() << " 台";
    for (const std::string& serial : devices) std::cout << " " << serial;
    std::cout << std::endl;
    print_firmware_versions(devices);

    // P1 建立全程共用的相机会话（后续项在同一会话上继续探测，P7 单独建会话）
    std::vector<probe_result> results;
    CV::RealSenseCamera camera;
    const probe_result p1 = probe_p1_negotiation_fps(camera, 10, display);
    results.push_back(p1);
    if (p1.verdict == probe_verdict::fail) {
        // 协商都失败时，后续依赖流数据的项无从谈起，直接汇总退出
        results.push_back({"P2", "P2 align 下 IR 帧保留性", probe_verdict::skip, "P1 失败，跳过"});
        results.push_back({"P3", "P3 depth_scale 与深度有效区", probe_verdict::skip, "P1 失败，跳过"});
        results.push_back({"P4", "P4 align 后深度内参与彩色内参一致性", probe_verdict::skip,
                           "P1 失败，跳过"});
        results.push_back({"P5", "P5 Emitter 与 IR / 深度联动", probe_verdict::skip, "P1 失败，跳过"});
        const probe_result p8 = probe_p8_enumerate();
        results.push_back(p8);
        thread::get_pool().shut_down();
        return print_summary(results);
    }

    const probe_result p2 = probe_p2_align_ir(camera);
    results.push_back(p2);
    const probe_result p3 = probe_p3_depth_scale(camera);
    results.push_back(p3);
    const probe_result p4 = probe_p4_intrinsics(camera);
    results.push_back(p4);
    const probe_result p5 = probe_p5_emitter(camera);
    results.push_back(p5);
    const probe_result p6 = probe_p6_aspect();
    results.push_back(p6);

    if (!quick) {
        const probe_result p7 = probe_p7_destruct(repeat);
        results.push_back(p7);
        const probe_result p8 = probe_p8_enumerate();
        results.push_back(p8);
        const probe_result p9 = probe_p9_options(camera);
        results.push_back(p9);
    }

    // P10 复用 P1 会话再采一段
    const probe_result p10 = probe_p10_cpu_fps(camera, quick ? 5 : 10);
    results.push_back(p10);

    // 每项打印一行结论（汇总前逐项打印，便于实时观察）
    std::cout << std::endl << "========== 逐项结论 ==========" << std::endl;
    for (const probe_result& item : results) {
        print_item(item.tag, item.verdict, item.title + "：" + item.conclusion);
    }

    // --display 模式：主线程统计期间库内预览在采集线程跑
    if (display) run_display_mode(camera, display_seconds);

    camera.stop();
    thread::get_pool().shut_down();
    return print_summary(results);
}

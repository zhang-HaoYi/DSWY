/**
 * @file realsense_camera.cpp
 * @brief RealSense 深度相机实装（RealSense SDK 四路硬件同步流）
 *
 * 本 TU 只在 CMake 找到 realsense2 时编入（见 src/CV/CMakeLists.txt 的条件源列表）。
 * 未找到 SDK 时由 realsense_camera_stub.cpp 顶替，两个 TU 提供完全相同的符号且
 * 互斥编入，绝不可同时加入源列表。
 *
 * 四路流默认全 640x480@30：彩色 BGR8、深度 Z16、红外1 Y8、红外2 Y8。任一路在
 * 设备上不存在该配置即在 init 阶段点名失败并返回 false，不做静默降档。
 *
 * 深度语义：Z16 原始值乘深度比例得到米，写入 CV_32FC1；原始值 0（SDK 的无效
 * 哨兵）乘比例后仍是 0.0f，天然满足"无效像素 0.0f"的约定，与 depth_unit()
 * 恒返回 meters 严格一致。
 */

#include "CV/camera/realsense_camera.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <librealsense2/rs.hpp>

#include <opencv2/imgproc.hpp>   // resize / applyColorMap / putText / minMaxLoc

#include "message/print.hpp"

namespace CV {

namespace {

// ========== 四路流请求与预览参数（匿名命名空间） ==========

// 默认流参数：四路同分辨率带宽最省，且对齐后深度也是 640x480，三图尺寸一致，
// 消费方最省心。改这里等于改对外承诺的默认分辨率，需同步手册。
constexpr int k_stream_width = 640;
constexpr int k_stream_height = 480;
constexpr int k_default_fps = 30;

// 等帧超时：正常 30fps 下 wait_for_frames 数十毫秒返回；5 秒还没凑齐一帧说明
// 设备掉线或某路流已死，交给上层按"采集失败"重试（基类 10ms 后重试），
// 不用无限等待把采集线程钉死在 SDK 里。
constexpr unsigned int k_wait_timeout_ms = 5000;

// 设备枚举超时（ms）：rs2::context 构造与 query_devices() 在 USB/驱动异常或被其他
// 进程独占时会无界阻塞（质量轮实测节点停在「线程池已初始化」后、
// test_cv_realsense_camera.exe 挂起在同一调用）。口径参照 include/CV/camera/camera_base.h
// 的 k_probe_timeout_ms 与 probe_index_with_timeout：独立工作线程持自己的 rs2::context，
// 主线程有界等待；超时打 [ERR] 并返回空列表让调用方 failfast，绝不继续构造 rs2::context。
// 可按现场 USB 枚举耗时调整本常量（3000–5000ms 建议区间）。
constexpr int k_enum_timeout_ms = 4000;

// 预览四面板：每格 320x240，画布 2x2 = 640x480。三张图源分辨率可能不同
// （对齐开启时深度等于彩色分辨率，红外始终保持红外分辨率），故一律 resize
// 到固定格位，宽高比差异由拉伸吸收——预览只求"四路都能看到"，不做信箱式留边。
constexpr int k_panel_width = 320;
constexpr int k_panel_height = 240;
constexpr int k_canvas_width = k_panel_width * 2;
constexpr int k_canvas_height = k_panel_height * 2;
constexpr int k_label_margin_x = 8;   // 面板标注距左缘
constexpr int k_label_margin_y = 18;  // 面板标注基线距顶缘

// 单路流请求描述：把"彩色/深度/左红外/右红外"的名称、流类型、流索引、像素格式
// 绑在一处，失败日志才能点出具体是哪一路（C6：不得静默少流，且必须报出流名）。
struct stream_request {
    const char* label;   ///< 日志用中文流名
    rs2_stream stream;   ///< 流类型
    int index;           ///< 流索引（-1 = 不限定；红外用 1/2）
    rs2_format format;   ///< 期望像素格式
};

// 顺序即日志与面板的叙述顺序：彩色、深度、左红外、右红外
constexpr stream_request k_requests[] = {
    {"彩色",   RS2_STREAM_COLOR,    -1, RS2_FORMAT_BGR8},
    {"深度",   RS2_STREAM_DEPTH,    -1, RS2_FORMAT_Z16},
    {"左红外", RS2_STREAM_INFRARED,  1, RS2_FORMAT_Y8},
    {"右红外", RS2_STREAM_INFRARED,  2, RS2_FORMAT_Y8},
};

// ========== SDK 配置核对辅助 ==========

// 设备上是否存在与请求逐项匹配（流类型/索引/格式/宽高/帧率）的视频流配置。
// 为什么在 pipeline.start 之前逐路核对：start 失败只抛一条笼统的 SDK 错误，
// 拿不到"到底是哪一路协商不上"；逐路核对能把失败流名和该流实际可用的配置
// 一起报出来，这正是 C6 要求的可诊断性。
bool device_supports_profile(const rs2::device& device, const stream_request& request, int fps) {
    for (auto&& sensor : device.query_sensors()) {
        for (auto&& profile : sensor.get_stream_profiles()) {
            if (profile.stream_type() != request.stream) continue;
            if (request.index >= 0 && profile.stream_index() != request.index) continue;
            if (profile.format() != request.format) continue;
            if (profile.fps() != fps) continue;
            const auto video = profile.as<rs2::video_stream_profile>();
            if (!video) continue;
            if (video.width() != k_stream_width || video.height() != k_stream_height) continue;
            return true;
        }
    }
    return false;
}

// 汇总某一路流在设备上实际支持的 宽x高@帧率 格式 组合（最多 6 条），
// 供失败日志提示可用配置，省去用户翻 SDK 文档。
std::string collect_stream_support(const rs2::device& device, const stream_request& request) {
    std::string result;
    int shown = 0;
    for (auto&& sensor : device.query_sensors()) {
        for (auto&& profile : sensor.get_stream_profiles()) {
            if (profile.stream_type() != request.stream) continue;
            if (request.index >= 0 && profile.stream_index() != request.index) continue;
            const auto video = profile.as<rs2::video_stream_profile>();
            if (!video) continue;
            std::ostringstream oss;
            oss << video.width() << "x" << video.height() << "@" << profile.fps()
                << " " << rs2_format_to_string(profile.format());
            const std::string item = oss.str();
            if (result.find(item) != std::string::npos) continue;
            if (shown > 0) result += "；";
            result += item;
            if (++shown >= 6) return result;
        }
    }
    return result.empty() ? std::string("无") : result;
}

// 生效配置复核：start 之后按 pipeline_profile 的实际流列表再核一遍流类型/索引/
// 格式/宽高。pre-check 通过而这里不通过，说明设备在组合协商时把某一路降档了，
// 必须报出来而不是当成"少一路也能跑"。
bool active_profile_has(const rs2::pipeline_profile& profile, const stream_request& request,
                        int fps, std::string& actual_desc) {
    for (auto&& stream_profile : profile.get_streams()) {
        if (stream_profile.stream_type() != request.stream) continue;
        if (request.index >= 0 && stream_profile.stream_index() != request.index) continue;
        const auto video = stream_profile.as<rs2::video_stream_profile>();
        if (!video) continue;
        std::ostringstream oss;
        oss << video.width() << "x" << video.height() << "@" << stream_profile.fps()
            << " " << rs2_format_to_string(stream_profile.format());
        // 帧率同样要核：设备把 30 降到 15 也属于"协商结果不符"，静默接受会让
        // 上层按 30fps 设计的帧率控制变成每两帧空转一次。
        if (stream_profile.format() != request.format ||
            video.width() != k_stream_width || video.height() != k_stream_height ||
            stream_profile.fps() != fps) {
            actual_desc = oss.str();
            return false;
        }
        return true;
    }
    actual_desc = "缺失";
    return false;
}

// rs2_intrinsics 到 CV::CameraIntrinsics 的字段搬运：主点 SDK 叫 ppx/ppy，
// 本库统一叫 cx/cy；其余字段同名同义。逐字段赋值不用 memcpy，字段顺序变动时
// 会编译失败而不是静默错值。
CameraIntrinsics to_intrinsics(const rs2::video_stream_profile& video) {
    CameraIntrinsics result;
    const rs2_intrinsics raw = video.get_intrinsics();
    result.fx = raw.fx;
    result.fy = raw.fy;
    result.cx = raw.ppx;
    result.cy = raw.ppy;
    result.width = raw.width;
    result.height = raw.height;
    return result;
}

// ========== 帧数据到 cv::Mat 的转换 ==========

// Y8 灰度帧到 CV_8UC1。SDK 的行跨度可能大于宽度（stride >= width），故用带
// stride 的视图包一层再 copyTo，由 copyTo 产出连续内存——直接 memcpy 会在
// stride > width 时把行尾填充字节混进下一行。
void copy_y8(const rs2::video_frame& frame, cv::Mat& output) {
    const int width = frame.get_width();
    const int height = frame.get_height();
    const int stride = frame.get_stride_in_bytes();
    const void* data = frame.get_data();
    if (width <= 0 || height <= 0 || stride < width || data == nullptr) {
        output.release();
        return;
    }
    const cv::Mat view(height, width, CV_8UC1, const_cast<void*>(data),
                       static_cast<size_t>(stride));
    view.copyTo(output);
}

// BGR8 彩色帧到 CV_8UC3（通道顺序 BGR，与 OpenCV 默认一致，无需转换）
void copy_bgr8(const rs2::video_frame& frame, cv::Mat& output) {
    const int width = frame.get_width();
    const int height = frame.get_height();
    const int stride = frame.get_stride_in_bytes();
    const void* data = frame.get_data();
    // 用 int64 计算每字节宽，防止异常帧宽导致 width * 3 溢出绕回小值
    if (width <= 0 || height <= 0 ||
        static_cast<std::int64_t>(stride) < static_cast<std::int64_t>(width) * 3 ||
        data == nullptr) {
        output.release();
        return;
    }
    const cv::Mat view(height, width, CV_8UC3, const_cast<void*>(data),
                       static_cast<size_t>(stride));
    view.copyTo(output);
}

// Z16 深度帧到 CV_32FC1 米：原始值乘深度比例。原始值 0 是 SDK 的无效像素，
// 乘任何比例仍是 0.0f，正好是本库约定的米制无效哨兵，不需要额外分支。
void copy_depth_meters(const rs2::depth_frame& frame, float depth_scale, cv::Mat& output) {
    const int width = frame.get_width();
    const int height = frame.get_height();
    const int stride = frame.get_stride_in_bytes();
    const void* data = frame.get_data();
    if (width <= 0 || height <= 0 || depth_scale <= 0.0f ||
        static_cast<std::int64_t>(stride) < static_cast<std::int64_t>(width) * 2 ||
        data == nullptr) {
        output.release();
        return;
    }
    const cv::Mat view(height, width, CV_16U, const_cast<void*>(data),
                       static_cast<size_t>(stride));
    view.convertTo(output, CV_32FC1, static_cast<double>(depth_scale));
}

// ========== 预览辅助 ==========

// 深度图到 JET 伪彩：只在有效像素（z > 0）上做 min-max 归一化，无效像素
// （0.0f）直接压黑。无效像素若参与归一化，近处大片空洞会把整幅图的动态范围
// 拉到 0 附近，有效区域全挤成同一色。
cv::Mat depth_to_pseudo_color(const cv::Mat& depth) {
    if (depth.empty() || depth.type() != CV_32FC1) return cv::Mat();
    const cv::Mat valid_mask = depth > 0.0f;
    if (cv::countNonZero(valid_mask) == 0) {
        // 整帧无有效深度（遮挡/超出量程）：给纯黑面板而不是让归一化除零
        return cv::Mat(depth.size(), CV_8UC3, cv::Scalar(0, 0, 0));
    }
    double min_value = 0.0;
    double max_value = 0.0;
    cv::minMaxLoc(depth, &min_value, &max_value, nullptr, nullptr, valid_mask);
    // 全帧同一深度时 max == min，分母兜成 1 避免除零；此时整幅图取中间色
    const double range = (max_value > min_value) ? (max_value - min_value) : 1.0;
    cv::Mat normalized;
    depth.convertTo(normalized, CV_8U, 255.0 / range, -min_value * 255.0 / range);
    cv::Mat colored;
    cv::applyColorMap(normalized, colored, cv::COLORMAP_JET);
    colored.setTo(cv::Scalar(0, 0, 0), ~valid_mask);
    return colored;
}

// 把一个源图贴进画布指定格位（源为空则保持黑格），左上角写英文标签。
// 标签用英文：cv::putText 的 Hershey 字体不含中文字形，写中文只会出方块。
//
// 通道数必须按源图实际通道判断后再转：画布是 CV_8UC3，而两路红外是 CV_8UC1
// （Y8 灰度）。单通道 Mat 直接 copyTo 进三通道画布的 ROI 会抛 OpenCV(-215)
// channels() == CV_MAT_CN(dtype) 断言，异常被 on_preview 的 catch 吞掉后
// imshow 永不执行，预览窗连关都关不掉。深度伪彩经 applyColorMap 已是三通道，
// 走同一分支也安全——按通道数判断而非按面板硬编码，将来加 8 位单通道面板不会重蹈覆辙。
//
// 但只解决了通道数，没解决位深：cvtColor(GRAY2BGR) 只对 8 位灰度做值搬运，非 8 位
// 单通道源会被静默饱和截断（实测 CV_16UC1 的 1000 被压成 255、CV_32FC1 的 1.5
// 被压成 2），不抛异常但画面全白，比断言难查得多。故这里显式断言源为 CV_8U：
// 当前四个调用点（彩色 CV_8UC3、深度伪彩 CV_8UC3、两路红外 CV_8UC1）全是 8 位，
// 断言不会误伤；将来真接 16 位面板时，宁可在这里立刻失败，也不静默画出一块白板。
void blit_panel(cv::Mat& canvas, const cv::Mat& source, int origin_x, int origin_y,
                const char* label) {
    if (!source.empty()) {
        CV_Assert(source.depth() == CV_8U);
        cv::Mat bgr_source;
        if (source.channels() == 1) {
            cv::cvtColor(source, bgr_source, cv::COLOR_GRAY2BGR);
        } else {
            bgr_source = source;
        }
        cv::Mat resized;
        cv::resize(bgr_source, resized, cv::Size(k_panel_width, k_panel_height), 0.0, 0.0,
                   cv::INTER_AREA);
        resized.copyTo(canvas(cv::Rect(origin_x, origin_y, k_panel_width, k_panel_height)));
    }
    cv::putText(canvas, label, cv::Point(origin_x + k_label_margin_x, origin_y + k_label_margin_y),
                cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 255, 255), 1, cv::LINE_AA);
}

// 按序列号在设备列表里找设备（索引口径不稳定，序列号稳定，一切内部路径都走序列号）
bool find_device_by_serial(const rs2::context& ctx, const std::string& serial,
                           rs2::device& device_out) {
    for (auto&& device : ctx.query_devices()) {
        if (!device.supports(RS2_CAMERA_INFO_SERIAL_NUMBER)) continue;
        if (serial == device.get_info(RS2_CAMERA_INFO_SERIAL_NUMBER)) {
            device_out = device;
            return true;
        }
    }
    return false;
}

} // anonymous namespace

// ==================== PIMPL 定义 ====================

// RealSense SDK 的类型只在这里出现：公有头前向声明本结构，消费方 include 公有头
// 不需要 SDK 的 include 路径，也不需要 MYLIB_HAS_REALSENSE 宏。
struct RealSenseCamera::impl {
    rs2::context context_;                                   ///< SDK 上下文（设备枚举与查询）
    rs2::pipeline pipeline_;                                 ///< 采集管线（init 时 start，析构前 stop）
    rs2::align aligner_{RS2_STREAM_COLOR};                   ///< 深度对齐到彩色的处理块
    rs2::device device_;                                     ///< 本次打开的物理设备（选项透传用）

    bool started_ = false;                                   ///< pipeline 是否已 start（析构时据此 stop）
    bool align_enabled_ = true;                              ///< 是否把深度对齐到彩色（默认开）
    float depth_scale_ = 0.0f;                               ///< Z16 原始值到米的乘数
    CameraIntrinsics depth_intrinsics_;                      ///< 深度流原始内参（未对齐口径）
    CameraIntrinsics aligned_depth_intrinsics_;              ///< 对齐后深度内参（等于彩色内参）
    CameraIntrinsics color_intrinsics_;                      ///< 彩色流内参
    std::string serial_;                                     ///< 设备序列号
    std::string device_name_;                                ///< 设备型号名（日志用）

    // 运行期故障日志去重：采集循环每帧都会重试，同一故障每帧打一条会把日志刷爆，
    // 真正的错误反而被淹没。只在"故障首次出现"时打一条，恢复后复位。
    bool frame_error_logged_ = false;                        ///< 等帧/对齐异常是否已报过
    bool preview_error_logged_ = false;                      ///< 预览异常是否已报过
};

// ==================== 设备枚举 ====================

std::vector<std::string> enumerate_realsense_devices() {
    const auto started = std::chrono::steady_clock::now();
    print(MES::_inf, "<RealSenseCamera> [stage] 枚举设备进入（独立工作线程，超时 {}ms）",
          k_enum_timeout_ms);

    // shared_ptr 保证主线程超时返回后，后台线程仍持有的 promise/结果对象存活，
    // 不共享任何主线程栈对象；禁止 std::async（future 析构会阻塞，超时保护失效）。
    auto serials_out = std::make_shared<std::vector<std::string>>();
    auto done = std::make_shared<std::promise<bool>>();
    std::future<bool> fut = done->get_future();

    std::thread([serials_out, done]() {
        // 线程入口整体兜底：异常逃逸出 std::thread 会触发 std::terminate 崩进程
        try {
            rs2::context context;   // 仅属于本工作线程：主线程超时后不接触它
            for (auto&& device : context.query_devices()) {
                // 不支持序列号的设备用空串占位：跳过会让索引塌缩，调用方传的
                // device_id 与实际设备错位，比报错更难排查
                if (device.supports(RS2_CAMERA_INFO_SERIAL_NUMBER)) {
                    serials_out->emplace_back(device.get_info(RS2_CAMERA_INFO_SERIAL_NUMBER));
                } else {
                    serials_out->emplace_back();
                }
            }
            try { done->set_value(true); } catch (...) {}  // 已超时弃用的 promise 会抛
        } catch (const rs2::error& e) {
            // SDK 未初始化/驱动异常：按"无设备"处理，由调用方决定提示文案
            print(MES::_war, "<RealSenseCamera> 枚举设备时 SDK 报错: {}", e.what());
            serials_out->clear();
            try { done->set_value(false); } catch (...) {}
        } catch (const std::exception& e) {
            print(MES::_war, "<RealSenseCamera> 枚举设备时异常: {}", e.what());
            serials_out->clear();
            try { done->set_value(false); } catch (...) {}
        } catch (...) {
            print(MES::_war, "<RealSenseCamera> 枚举设备时未知异常");
            serials_out->clear();
            try { done->set_value(false); } catch (...) {}
        }
    }).detach();

    if (fut.wait_for(std::chrono::milliseconds(k_enum_timeout_ms)) != std::future_status::ready) {
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        print(MES::_err,
              "<RealSenseCamera> [ERR] 枚举设备超时（上限 {}ms，实测 {}ms）："
              "rs2::context/query_devices 无响应；请检查 USB3 连接与 RealSense 驱动，"
              "或关闭其他占用相机的进程。返回空列表让调用方 failfast，主流程不再构造 rs2::context",
              k_enum_timeout_ms, elapsed_ms);
        return {};
    }
    (void)fut.get();
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count();
    print(MES::_inf, "<RealSenseCamera> [stage] 枚举设备完成: {} 台，耗时 {}ms",
          serials_out->size(), elapsed_ms);
    return *serials_out;
}

// ==================== 构造 / 析构 ====================

RealSenseCamera::RealSenseCamera() {
    // SDK 上下文构造本身就可能抛（驱动缺失、SDK 版本不匹配）。构造函数不抛：
    // 抛出去会让"构造一个相机对象"变成可能终止进程的操作，调用方也无从降级。
    // 失败时留空 m_impl_，后续 init 返回 false 并给出明确日志。
    try {
        m_impl_ = std::make_unique<impl>();
    } catch (const rs2::error& e) {
        print(MES::_err, "<RealSenseCamera> SDK 上下文创建失败: {}", e.what());
        m_impl_.reset();
    } catch (const std::exception& e) {
        print(MES::_err, "<RealSenseCamera> SDK 上下文创建失败: {}", e.what());
        m_impl_.reset();
    }
}

RealSenseCamera::~RealSenseCamera() {
    // 顺序不可调换：先停采集线程并等它真正退出，再停 pipeline，最后释放 impl。
    // 若先析构 pipeline，仍在 wait_for_frames 里的采集线程会访问已析构对象（UAF，
    // 直接崩进程）。stop() 内部会等到 cap_ture_loop 退出才返回。
    stop();
    if (m_impl_ && m_impl_->started_) {
        // 析构路径不允许抛异常：pipe.stop 失败也只记录，继续走释放
        try {
            m_impl_->pipeline_.stop();
        } catch (const rs2::error& e) {
            print(MES::_war, "<RealSenseCamera> 停止 pipeline 失败: {}", e.what());
        }
        m_impl_->started_ = false;
    }
    m_impl_.reset();
}

// ==================== 初始化 ====================

bool RealSenseCamera::init(int device_id, int fps, bool show) {
    if (m_is_initialized) {
        print(MES::_err, "<RealSenseCamera> 已经初始化");
        return false;
    }
    if (device_id < 0) {
        print(MES::_err, "<RealSenseCamera> 设备索引非法: {}", device_id);
        return false;
    }

    // 索引口径 = enumerate_realsense_devices() 的返回顺序；内部一律转成序列号
    // 再打开，因为索引会随 USB 口与上下电顺序变化，序列号不会。
    const std::vector<std::string> serials = enumerate_realsense_devices();
    if (serials.empty()) {
        print(MES::_err, "<RealSenseCamera> 未发现任何 RealSense 设备（检查 USB 连接与驱动，或先跑 enumerate_realsense_devices 确认）");
        return false;
    }
    if (device_id >= static_cast<int>(serials.size())) {
        print(MES::_err, "<RealSenseCamera> 设备索引越界: {}（当前枚举到 {} 台）",
              device_id, serials.size());
        return false;
    }
    if (serials[static_cast<size_t>(device_id)].empty()) {
        print(MES::_err, "<RealSenseCamera> 索引 {} 的设备不提供序列号，无法按索引打开；请改用其他索引或序列号重载",
              device_id);
        return false;
    }
    print(MES::_inf, "<RealSenseCamera> 索引 {} 对应序列号 {}", device_id,
          serials[static_cast<size_t>(device_id)]);
    return init(serials[static_cast<size_t>(device_id)], fps, show);
}

bool RealSenseCamera::init(const std::string& serial, int fps, bool show) {
    if (m_is_initialized) {
        print(MES::_err, "<RealSenseCamera> 已经初始化");
        return false;
    }
    if (!m_impl_) {
        print(MES::_err, "<RealSenseCamera> SDK 句柄不可用，无法初始化（见构造时的错误日志）");
        return false;
    }
    if (serial.empty()) {
        print(MES::_err, "<RealSenseCamera> 序列号为空，无法初始化");
        return false;
    }

    // 帧率口径与基类一致：fps <= 0 按 30 处理，同时消除 1000/fps 除零隐患
    const int request_fps = (fps > 0 ? fps : k_default_fps);

    bool started = false;   // catch 里据此决定要不要补一次 stop
    try {
        // ---------- 1 按序列号定位设备 ----------
        rs2::device device;
        if (!find_device_by_serial(m_impl_->context_, serial, device)) {
            print(MES::_err, "<RealSenseCamera> 未找到序列号为 {} 的设备（可能已拔出）", serial);
            return false;
        }

        // ---------- 2 逐路核对设备是否真的支持所请求的配置 ----------
        // 先于 start 做，是为了能把"哪一路协商失败"点出来；start 失败只有一条
        // 笼统的 SDK 错误，无法定位到流。
        for (auto&& request : k_requests) {
            if (device_supports_profile(device, request, request_fps)) continue;
            print(MES::_err, "<RealSenseCamera> 流协商失败：{} 流不支持 {}x{}@{} {}（设备实际可用：{}）",
                  request.label, k_stream_width, k_stream_height, request_fps,
                  rs2_format_to_string(request.format), collect_stream_support(device, request));
            return false;
        }

        // ---------- 3 组装四路流配置 ----------
        rs2::config config;
        config.enable_device(serial);
        for (auto&& request : k_requests) {
            // 6 参数重载的 index 传 -1 等价于"任意索引"，与 4 参数重载语义一致；
            // 红外两路必须给 1/2，否则拿到的是同一路红外。
            config.enable_stream(request.stream, request.index, k_stream_width, k_stream_height,
                                 request.format, request_fps);
        }

        // ---------- 4 组合可行性预判 ----------
        // 单路各自可行不等于四路能同时开（USB 带宽/传感器共用同一条链路）。
        // can_resolve 为 false 时 start 必然失败，提前报"四路组合"失败，
        // 与上面的单路失败区分开，便于判断是不是带宽问题。
        if (!config.can_resolve(m_impl_->pipeline_)) {
            print(MES::_err, "<RealSenseCamera> 四路流组合无法解析（彩色/深度/左红外/右红外同时 {}x{}@{} 可能超出 USB 带宽或设备能力）",
                  k_stream_width, k_stream_height, request_fps);
            return false;
        }

        // ---------- 5 启动管线 ----------
        const rs2::pipeline_profile profile = m_impl_->pipeline_.start(config);
        started = true;
        m_impl_->started_ = true;

        // ---------- 6 复核生效配置 ----------
        for (auto&& request : k_requests) {
            std::string actual;
            if (active_profile_has(profile, request, request_fps, actual)) continue;
            print(MES::_err, "<RealSenseCamera> 流协商结果不符：{} 流请求 {}x{}@{} {}，实际 {}",
                  request.label, k_stream_width, k_stream_height, request_fps,
                  rs2_format_to_string(request.format), actual);
            m_impl_->pipeline_.stop();
            m_impl_->started_ = false;
            return false;
        }

        // ---------- 7 采集深度比例与内参 ----------
        m_impl_->device_ = device;
        m_impl_->serial_ = serial;
        m_impl_->device_name_ = device.supports(RS2_CAMERA_INFO_NAME)
            ? device.get_info(RS2_CAMERA_INFO_NAME) : std::string("RealSense");

        // 深度比例来自深度传感器；拿不到就无法把 Z16 换算成米，此时必须失败而不是
        // 返回一张全 0 的"深度图"让调用方以为拍到了空白场景。
        const rs2::depth_sensor depth_sensor = device.first<rs2::depth_sensor>();
        m_impl_->depth_scale_ = depth_sensor.get_depth_scale();
        if (m_impl_->depth_scale_ <= 0.0f) {
            print(MES::_err, "<RealSenseCamera> 深度比例为非法值 {}，无法换算公制深度", m_impl_->depth_scale_);
            m_impl_->pipeline_.stop();
            m_impl_->started_ = false;
            return false;
        }

        const auto color_profile = profile.get_stream(RS2_STREAM_COLOR).as<rs2::video_stream_profile>();
        const auto depth_profile = profile.get_stream(RS2_STREAM_DEPTH).as<rs2::video_stream_profile>();
        m_impl_->color_intrinsics_ = to_intrinsics(color_profile);
        m_impl_->depth_intrinsics_ = to_intrinsics(depth_profile);
        // 对齐开启时深度帧由 SDK 重投影到彩色相机坐标系，其内参即彩色内参。
        // 这是 SDK 文档口径，本机无真机，未实测核对（见手册待确认章节）。
        m_impl_->aligned_depth_intrinsics_ = m_impl_->color_intrinsics_;
    } catch (const rs2::error& e) {
        print(MES::_err, "<RealSenseCamera> 初始化时 SDK 报错: {}", e.what());
        if (started && m_impl_) {
            try {
                m_impl_->pipeline_.stop();
            } catch (const rs2::error& stop_error) {
                print(MES::_war, "<RealSenseCamera> 回滚停止 pipeline 失败: {}", stop_error.what());
            }
            m_impl_->started_ = false;
        }
        return false;
    } catch (const std::exception& e) {
        print(MES::_err, "<RealSenseCamera> 初始化时非 SDK 异常: {}", e.what());
        if (started && m_impl_) {
            try {
                m_impl_->pipeline_.stop();
            } catch (...) {
                // 回滚停止不允许抛
            }
            m_impl_->started_ = false;
        }
        return false;
    } catch (...) {
        print(MES::_err, "<RealSenseCamera> 初始化时未知异常");
        if (started && m_impl_) {
            try {
                m_impl_->pipeline_.stop();
            } catch (...) {
                // 回滚停止不允许抛
            }
            m_impl_->started_ = false;
        }
        return false;
    }

    // ---------- 8 基类状态落位 ----------
    m_frame_interval = std::chrono::milliseconds(1000 / request_fps);
    m_show_flag = show;
    // 窗口名带序列号：同一进程开多台设备时窗口不互相覆盖
    m_window_name = "RealSense Camera " + serial;
    m_is_initialized = true;

    print(MES::_inf, "<RealSenseCamera> 初始化成功: {} 序列号 {} 深度比例 {:.6f} 对齐彩色 {} 四路 {}x{}@{}",
          m_impl_->device_name_, serial, m_impl_->depth_scale_,
          m_impl_->align_enabled_ ? "开" : "关", k_stream_width, k_stream_height, request_fps);
    return true;
}

// ==================== 图像获取 ====================

bool RealSenseCamera::get_depth_image(cv::Mat& output) {
    // 深度缓存由采集循环换入（基类 m_depth_image），未 start() 时缓存为空，
    // 直接返回 false——与 StereoCamera 同款语义：深度图依赖采集线程产出。
    std::lock_guard<std::mutex> lock(m_depth_mutex);
    if (m_depth_image.empty()) return false;
    output = m_depth_image.clone();
    return true;
}

bool RealSenseCamera::get_left_ir_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_ir_mutex_);
    if (m_ir_left_image_.empty()) return false;
    output = m_ir_left_image_.clone();
    return true;
}

bool RealSenseCamera::get_right_ir_image(cv::Mat& output) {
    std::lock_guard<std::mutex> lock(m_ir_mutex_);
    if (m_ir_right_image_.empty()) return false;
    output = m_ir_right_image_.clone();
    return true;
}

// ==================== 参数查询 ====================

float RealSenseCamera::depth_scale() const {
    std::lock_guard<std::mutex> lock(m_state_mutex_);
    return m_impl_ ? m_impl_->depth_scale_ : 0.0f;
}

CameraIntrinsics RealSenseCamera::get_depth_intrinsics() const {
    std::lock_guard<std::mutex> lock(m_state_mutex_);
    if (!m_impl_) return CameraIntrinsics{};
    // 对齐开关直接决定深度图的几何：开启时深度已被重投影到彩色相机，内参与
    // 尺寸都是彩色的；关闭时是深度流原始口径。两者必须成对返回，否则调用方
    // 用彩色内参去反投影原始深度图会整体偏。
    return m_impl_->align_enabled_ ? m_impl_->aligned_depth_intrinsics_ : m_impl_->depth_intrinsics_;
}

CameraIntrinsics RealSenseCamera::get_color_intrinsics() const {
    std::lock_guard<std::mutex> lock(m_state_mutex_);
    return m_impl_ ? m_impl_->color_intrinsics_ : CameraIntrinsics{};
}

void RealSenseCamera::set_align_to_color(bool enable) {
    std::lock_guard<std::mutex> lock(m_state_mutex_);
    if (!m_impl_) return;
    if (m_impl_->align_enabled_ == enable) return;
    m_impl_->align_enabled_ = enable;
    // 只切开关不重建管线：对齐是帧后处理，下一帧起生效。已缓存的深度图仍是
    // 旧口径，get_depth_intrinsics 立即切到新口径，两者会短暂不一致——手册
    // 易错点里写明这一点。
    print(MES::_inf, "<RealSenseCamera> 深度对齐彩色 {}（下一帧起生效）", enable ? "开启" : "关闭");
}

bool RealSenseCamera::align_to_color() const {
    std::lock_guard<std::mutex> lock(m_state_mutex_);
    return m_impl_ ? m_impl_->align_enabled_ : true;
}

DepthUnit RealSenseCamera::depth_unit() const {
    // 恒为米：本类所有写缓存路径都乘过深度比例，没有任何视差路径
    return DepthUnit::meters;
}

// ==================== SDK 选项透传 ====================

bool RealSenseCamera::set_option(const std::string& name, float value) {
    if (!m_impl_ || !m_impl_->started_) {
        print(MES::_war, "<RealSenseCamera> 未初始化，无法设置选项 {}", name);
        return false;
    }
    // 选项名区分大小写；未知名字返回 RS2_OPTION_COUNT 而不是抛异常
    const rs2_option option = rs2_option_from_string(name.c_str());
    if (option == RS2_OPTION_COUNT) {
        print(MES::_war, "<RealSenseCamera> 未知的选项名: {}", name);
        return false;
    }
    try {
        // 一个选项可能挂在多个传感器上（如深度传感器与 RGB 传感器各有自己的
        // 曝光），逐传感器尝试，第一个"支持且可写"的接受设置即成功。
        for (auto&& sensor : m_impl_->device_.query_sensors()) {
            if (!sensor.supports(option)) continue;
            if (sensor.is_option_read_only(option)) continue;
            sensor.set_option(option, value);
            return true;
        }
    } catch (const rs2::error& e) {
        print(MES::_err, "<RealSenseCamera> 设置选项 {} = {} 时 SDK 报错: {}", name, value, e.what());
        return false;
    }
    print(MES::_war, "<RealSenseCamera> 没有可写传感器支持选项 {}（或该选项只读）", name);
    return false;
}

bool RealSenseCamera::get_option(const std::string& name, float& out) const {
    if (!m_impl_ || !m_impl_->started_) return false;
    const rs2_option option = rs2_option_from_string(name.c_str());
    if (option == RS2_OPTION_COUNT) {
        print(MES::_war, "<RealSenseCamera> 未知的选项名: {}", name);
        return false;
    }
    try {
        for (auto&& sensor : m_impl_->device_.query_sensors()) {
            if (!sensor.supports(option)) continue;
            out = sensor.get_option(option);
            return true;
        }
    } catch (const rs2::error& e) {
        print(MES::_err, "<RealSenseCamera> 读取选项 {} 时 SDK 报错: {}", name, e.what());
        return false;
    }
    print(MES::_war, "<RealSenseCamera> 没有传感器支持选项 {}", name);
    return false;
}

// ==================== 采集 ====================

bool RealSenseCamera::cap_ture_frame(cv::Mat& color, cv::Mat& depth) {
    // started_ 与下面的 depth_scale_ 是免锁读：两者只在 init 里写入（started_ 另在
    // 析构里、stop() 之后清一次，此时采集线程已退出，与读取不并发），而 init 在
    // start() 之前完成（start 之后才可能有采集线程），写入完成到首次读之间不存在
    // 并发写，故不构成数据竞争。加锁反而会让每帧取帧多两次无关的锁开销。
    if (!m_impl_ || !m_impl_->started_) return false;

    // 对齐开关每帧取一次快照：不在整个采集过程中持锁，否则一次对齐处理（数十
    // 毫秒）会把 set_align_to_color / 内参查询一起阻塞。开关在帧中途翻转时本帧
    // 仍按旧口径处理，下一帧生效——这与 set_align_to_color 的"下一帧起生效"一致。
    bool align_enabled = false;
    {
        std::lock_guard<std::mutex> lock(m_state_mutex_);
        align_enabled = m_impl_->align_enabled_;
    }

    // 沿用原有去重口径：frame_error_logged_ 首次故障打一条，本帧成功即复位。
    // 异常文本包含阶段名，方便从子进程日志文件定位卡死/崩溃发生在取帧还是拷贝链。
    auto log_once = [this](const std::string& message) {
        std::lock_guard<std::mutex> lock(m_state_mutex_);
        if (!m_impl_ || m_impl_->frame_error_logged_) return;
        m_impl_->frame_error_logged_ = true;
        print(MES::_war, "<RealSenseCamera> {}（后续同类故障不再重复打印）", message);
    };

    rs2::frameset frames;
    try {
        // 取一帧时间同步的帧集：四路流各一帧。超时抛 rs2::error，按采集失败返回，
        // 由基类 10ms 后重试，不在这里无限等待。
        frames = m_impl_->pipeline_.wait_for_frames(k_wait_timeout_ms);
        if (align_enabled) {
            // 深度重投影到彩色相机坐标系。SDK 只支持 depth 与 color 之间的对齐，
            // 红外两路无法对齐到彩色（物理上 IR 与 RGB 是不同光轴的成像器），
            // 故红外始终保持红外分辨率——三图尺寸可能不一致，代码不做同尺寸假设。
            frames = m_impl_->aligner_.process(frames);
        }
    } catch (const rs2::error& e) {
        log_once("取帧失败: " + std::string(e.what()));
        return false;
    } catch (const std::exception& e) {
        log_once("取帧阶段异常: " + std::string(e.what()));
        return false;
    } catch (...) {
        log_once("取帧阶段未知异常");
        return false;
    }

    // 拆帧、空帧校验与拷贝链整体纳入异常防护：get_*_frame / cv::Mat 构造与拷贝
    // 都可能抛 rs2::error 或 cv::Exception，异常逃出采集线程会直接终止进程。
    try {
        const rs2::video_frame color_frame = frames.get_color_frame();
        const rs2::depth_frame depth_frame = frames.get_depth_frame();
        const rs2::video_frame ir_left_frame = frames.get_infrared_frame(1);
        const rs2::video_frame ir_right_frame = frames.get_infrared_frame(2);

        // 四路必须齐全才算有效帧：少任何一路都返回失败，不静默降级成"只有彩色"
        if (!color_frame || !depth_frame || !ir_left_frame || !ir_right_frame) {
            char b[160];
            std::snprintf(b, sizeof(b),
                          "帧集缺流（彩色 %s 深度 %s 左红外 %s 右红外 %s）",
                          color_frame ? "有" : "缺", depth_frame ? "有" : "缺",
                          ir_left_frame ? "有" : "缺", ir_right_frame ? "有" : "缺");
            log_once(b);
            return false;
        }

        cv::Mat color_mat;
        cv::Mat depth_mat;
        cv::Mat ir_left_mat;
        cv::Mat ir_right_mat;
        copy_bgr8(color_frame, color_mat);
        copy_depth_meters(depth_frame, m_impl_->depth_scale_, depth_mat);
        copy_y8(ir_left_frame, ir_left_mat);
        copy_y8(ir_right_frame, ir_right_mat);
        if (color_mat.empty() || depth_mat.empty() || ir_left_mat.empty() || ir_right_mat.empty()) {
            log_once("帧数据拷贝得到空图或非法尺寸（彩色/深度/左红外/右红外）");
            return false;
        }
        // 尺寸与像素格式防护：防止 SDK 降档或异常 stride 把错误口径交给发送定时器
        if (color_mat.type() != CV_8UC3 || depth_mat.type() != CV_32FC1 ||
            ir_left_mat.type() != CV_8UC1 || ir_right_mat.type() != CV_8UC1) {
            log_once("帧数据格式异常（期望彩色 CV_8UC3 / 深度 CV_32FC1 / 红外 CV_8UC1）");
            return false;
        }
        if (align_enabled &&
            (color_mat.cols != depth_mat.cols || color_mat.rows != depth_mat.rows)) {
            log_once("对齐开启但深度尺寸与彩色不一致");
            return false;
        }
        // 红外两路坐标系与彩色不同，尺寸可独立（见手册 §3.1），不做同尺寸假设。

        // 彩色与深度交给基类换入 m_color_image / m_depth_image（基类负责加锁 swap），
        // 这里只交出局部 Mat。红外两路没有基类缓存位，写本类自己的成员缓存。
        color = std::move(color_mat);
        depth = std::move(depth_mat);
        {
            std::lock_guard<std::mutex> lock(m_ir_mutex_);
            m_ir_left_image_ = std::move(ir_left_mat);
            m_ir_right_image_ = std::move(ir_right_mat);
        }
    } catch (const rs2::error& e) {
        log_once("拆帧/拷贝阶段 SDK 报错: " + std::string(e.what()));
        return false;
    } catch (const cv::Exception& e) {
        log_once("拷贝阶段 OpenCV 报错: " + std::string(e.what()));
        return false;
    } catch (const std::exception& e) {
        log_once("拆帧/拷贝阶段异常: " + std::string(e.what()));
        return false;
    } catch (...) {
        log_once("拆帧/拷贝阶段未知异常");
        return false;
    }

    // 本帧成功即复位故障日志开关，下次再出故障重新打一条
    {
        std::lock_guard<std::mutex> lock(m_state_mutex_);
        m_impl_->frame_error_logged_ = false;
    }
    return true;
}

// ==================== 预览 ====================

void RealSenseCamera::on_preview() {
    if (!m_show_flag) return;

    // 四面板要读三份缓存（彩色 / 深度 / 两路红外），各自加锁拷贝一份再拼图：
    // 加锁只为避免读到正在被采集线程 swap 的 Mat（撕裂），拿不到"同一帧"的保证。
    // 基类 cap_ture_loop 本身就是先后两次独立加锁 swap color 与 depth，color 与
    // depth 仍可能来自相邻两帧——这是基类采集循环的既有性质，本模块无法消除，
    // 也不该在本模块假装消除。基类默认实现不加锁读 m_color_image 是既有行为
    // （刻意不变），四面板沿用会连撕裂都挡不住，故这里必须自己加锁。
    // 锁内只做浅拷贝：cv::Mat 引用计数保证数据在拼图期间存活，不必深拷贝。
    cv::Mat color;
    cv::Mat depth;
    cv::Mat ir_left;
    cv::Mat ir_right;
    {
        std::lock_guard<std::mutex> lock(m_color_mutex);
        color = m_color_image;
    }
    {
        std::lock_guard<std::mutex> lock(m_depth_mutex);
        depth = m_depth_image;
    }
    {
        std::lock_guard<std::mutex> lock(m_ir_mutex_);
        ir_left = m_ir_left_image_;
        ir_right = m_ir_right_image_;
    }
    if (color.empty() && depth.empty() && ir_left.empty() && ir_right.empty()) return;

    try {
        // 2x2 四面板：左上 RGB、右上深度伪彩、左下 IR1、右下 IR2
        cv::Mat canvas(k_canvas_height, k_canvas_width, CV_8UC3, cv::Scalar(0, 0, 0));
        blit_panel(canvas, color, 0, 0, "RGB");
        blit_panel(canvas, depth_to_pseudo_color(depth), k_panel_width, 0, "DEPTH JET (m)");
        blit_panel(canvas, ir_left, 0, k_panel_height, "IR1");
        blit_panel(canvas, ir_right, k_panel_width, k_panel_height, "IR2");

        cv::imshow(m_window_name, canvas);
        // ESC 关窗语义与基类默认实现保持一致：destroyWindow + set_show(false)，
        // 只关窗口不退出采集循环
        if (cv::waitKey(1) == 27) {
            cv::destroyWindow(m_window_name);
            set_show(false);
        }
        // 本帧预览成功即复位去重开关：故障若是瞬时的（例如某帧尺寸异常），
        // 恢复后再次出问题仍能重新打一条，不会被一条历史记录永久静音。
        if (m_impl_) {
            std::lock_guard<std::mutex> lock(m_state_mutex_);
            m_impl_->preview_error_logged_ = false;
        }
    } catch (const cv::Exception& e) {
        // 预览失败不能让异常逃出采集线程（std::thread 入口抛异常直接 terminate）。
        // 同款故障只报一次：GUI 不可用时每帧都会抛，不节流会刷爆日志。
        if (m_impl_) {
            std::lock_guard<std::mutex> lock(m_state_mutex_);
            if (m_impl_->preview_error_logged_) return;
            m_impl_->preview_error_logged_ = true;
        }
        print(MES::_war, "<RealSenseCamera> 预览失败（后续同类故障不再重复打印）: {}", e.what());
    }
}

} // namespace CV

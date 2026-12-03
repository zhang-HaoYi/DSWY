/**
 * @file realsense_camera_stub.cpp
 * @brief RealSense 深度相机降级实装（本构建未找到 RealSense SDK）
 *
 * 本 TU 只在 CMake 未找到 realsense2 时编入（见 src/CV/CMakeLists.txt 的条件源
 * 列表），与 realsense_camera.cpp 提供完全相同的符号且互斥编入。这样消费方
 * （examples、tests）无需任何条件编译即可引用 RealSenseCamera，代价是无 SDK 时
 * 所有方法返回 false 或零值。
 *
 * 本 TU 严禁 include librealsense 的任何头文件：降级构建下 SDK 根本不在磁盘上，
 * 一旦引入就编不过，降级的意义（无 SDK 也能构建）随之消失。
 */

#include "CV/camera/realsense_camera.h"

#include <atomic>

#include "message/print.hpp"

namespace CV {

namespace {

// 降级构建的一次性提示：构造与 init 各打一条，其余方法只在首次被调用时补一条，
// 避免调用方在循环里反复取帧把日志刷满。
void log_stub_notice(const char* where) {
    print(MES::_war, "<RealSenseCamera> {}：RealSense SDK 未编译进本构建，本类所有方法返回 false（降级实装 realsense_camera_stub.cpp）", where);
}

// 其余方法共用的一次性提示开关（首次调用打印，之后静默返回 false）
bool log_first_accessor_notice() {
    static std::atomic<bool> logged{false};
    if (logged.exchange(true)) return false;
    return true;
}

} // anonymous namespace

// ==================== 设备枚举 ====================

std::vector<std::string> enumerate_realsense_devices() {
    // 降级构建没有任何设备可枚举。这里不打日志：调用方通常在探测阶段就会调用，
    // 打日志会和构造/init 的降级提示重复。
    return {};
}

// ==================== PIMPL 占位 ====================

// 实装 TU 在这里放的是 SDK 类型。降级构建也必须给出完整类型定义：公有头持有
// std::unique_ptr<impl>，其析构函数需要完整类型才能实例化，只前向声明会编不过。
struct RealSenseCamera::impl {
    int unused_ = 0;   ///< 占位字段：空结构体在部分标准库实现里触发零尺寸告警
};

// ==================== 构造 / 析构 ====================

RealSenseCamera::RealSenseCamera() {
    // 不创建 m_impl_：降级构建下没有任何 SDK 状态需要持有，空指针即"不可用"判据，
    // 所有方法据此直接返回 false。
    log_stub_notice("构造");
}

RealSenseCamera::~RealSenseCamera() {
    // 采集线程若被误启动过也要先停：stop() 内部幂等，未运行时立即返回
    stop();
    m_impl_.reset();
}

// ==================== 初始化 ====================

bool RealSenseCamera::init(int device_id, int fps, bool show) {
    (void)device_id;
    (void)fps;
    (void)show;
    log_stub_notice("init（按索引）");
    return false;
}

bool RealSenseCamera::init(const std::string& serial, int fps, bool show) {
    (void)serial;
    (void)fps;
    (void)show;
    log_stub_notice("init（按序列号）");
    return false;
}

// ==================== 图像获取 ====================

bool RealSenseCamera::get_depth_image(cv::Mat& output) {
    if (log_first_accessor_notice()) log_stub_notice("get_depth_image");
    output.release();
    return false;
}

bool RealSenseCamera::get_left_ir_image(cv::Mat& output) {
    if (log_first_accessor_notice()) log_stub_notice("get_left_ir_image");
    output.release();
    return false;
}

bool RealSenseCamera::get_right_ir_image(cv::Mat& output) {
    if (log_first_accessor_notice()) log_stub_notice("get_right_ir_image");
    output.release();
    return false;
}

// ==================== 参数查询 ====================

float RealSenseCamera::depth_scale() const {
    // 零值而非 1.0f：调用方若拿它去乘原始深度，得到全 0 明显是"没数据"，
    // 而 1.0f 会让错误看起来像合法值。
    return 0.0f;
}

CameraIntrinsics RealSenseCamera::get_depth_intrinsics() const {
    return CameraIntrinsics{};   // 全 0，valid() 为 false
}

CameraIntrinsics RealSenseCamera::get_color_intrinsics() const {
    return CameraIntrinsics{};   // 全 0，valid() 为 false
}

void RealSenseCamera::set_align_to_color(bool enable) {
    (void)enable;
    if (log_first_accessor_notice()) log_stub_notice("set_align_to_color");
}

bool RealSenseCamera::align_to_color() const {
    // 默认口径与实装一致（默认开），即便无 SDK 也不改变调用方看到的默认语义
    return true;
}

DepthUnit RealSenseCamera::depth_unit() const {
    // 单位口径与实装一致：本类不存在视差路径，恒为米
    return DepthUnit::meters;
}

// ==================== SDK 选项透传 ====================

bool RealSenseCamera::set_option(const std::string& name, float value) {
    (void)value;
    if (log_first_accessor_notice()) log_stub_notice("set_option");
    print(MES::_war, "<RealSenseCamera> 降级构建不支持设置选项 {}", name);
    return false;
}

bool RealSenseCamera::get_option(const std::string& name, float& out) const {
    (void)out;
    if (log_first_accessor_notice()) log_stub_notice("get_option");
    print(MES::_war, "<RealSenseCamera> 降级构建不支持读取选项 {}", name);
    return false;
}

// ==================== 采集与预览 ====================

bool RealSenseCamera::cap_ture_frame(cv::Mat& color, cv::Mat& depth) {
    // 降级构建永远采集不到帧。返回 false 会让基类采集循环 10ms 后重试，
    // 因此这里不打日志（否则每秒 100 条）；调用方的 init 已经失败过，
    // 正常情况下不会走到这里。
    color.release();
    depth.release();
    return false;
}

void RealSenseCamera::on_preview() {
    // 降级构建没有四路画面可拼，且 init 必然失败（不会 start 采集线程），
    // 本钩子实际不会被调用；保留定义只为符号完整。
}

} // namespace CV

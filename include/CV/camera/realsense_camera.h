// realsense_camera.h
// RealSense 深度相机实现：Intel RealSense SDK 四路流（彩色 + 深度 + 左红外 + 右红外）
//
// 对外 API 形状对齐 StereoCamera（init / get_depth_image / get_left_ir_image /
// get_right_ir_image），内部改用 SDK 的 pipeline 拉取硬件同步流，深度直出公制米
// （CV_32FC1，无效像素 0.0f）。
//
// 本头是零 SDK 泄漏的公有头：RealSense SDK 的类型全部藏在 PIMPL（struct impl）
// 之后，消费方 include 本头不需要 SDK 的 include 路径，也不需要定义任何 SDK 宏。
// 实装 TU 是 src/CV/camera/realsense_camera.cpp（找到 SDK 时编入），降级 TU 是
// src/CV/camera/realsense_camera_stub.cpp（未找到 SDK 时编入）。两个 TU 提供完全
// 相同的符号，由 src/CV/CMakeLists.txt 保证互斥编入——绝不可同时加入源列表，
// 否则同名符号重复定义导致链接失败。
#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范宏；导出宏 DSWY_API 来自 include/config.hpp）
// ==============================================================================
#include "../../config.hpp"

// ==============================================================================
// 变量别名向后兼容区（MYLIB_* 旧名映射到 DSWY_* 规范名）
// ==============================================================================
#ifndef MYLIB_API
#  define MYLIB_API DSWY_API
#endif
// RealSense SDK 存在性宏：MYLIB_HAS_REALSENSE 旧名与 DSWY_HAS_REALSENSE 规范名互通
#if defined(MYLIB_HAS_REALSENSE) && !defined(DSWY_HAS_REALSENSE)
#  define DSWY_HAS_REALSENSE 1
#endif
#if defined(DSWY_HAS_REALSENSE) && !defined(MYLIB_HAS_REALSENSE)
#  define MYLIB_HAS_REALSENSE 1
#endif

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================

#include "camera_base.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace CV {

// ========== 设备枚举（索引口径的权威来源） ==========

/**
 * @brief 枚举当前可见的 RealSense 设备，返回其序列号列表
 *
 * 返回顺序即 init(int device_id) 的索引口径：第 N 个序列号就是 device_id = N
 * 打开的那台设备。
 *
 * 索引口径不稳定，序列号稳定：枚举顺序会随 USB 口、上下电顺序、重插而改变，
 * 而序列号在设备生命周期内恒定。因此交互式选择设备用索引重载，长期运行的
 * 产线代码一律用 init(const std::string& serial) 重载。
 *
 * 每次调用都重新查询、不缓存，便于热插拔后立刻看到新设备（单次查询毫秒级）。
 * 无设备时返回空列表。降级构建（未编入 RealSense SDK）恒返回空列表。
 *
 * @return 设备序列号列表；不支持序列号信息的设备以空串占位，保证索引不塌缩
 */
DSWY_API std::vector<std::string> enumerate_realsense_devices();

// ========== RealSenseCamera ==========

/**
 * @class RealSenseCamera
 * @brief RealSense 深度相机，基于 RealSense SDK 的四路硬件同步流
 *
 * 继承 CameraBase，采集循环内从 pipeline 取一帧同步帧集，拆出彩色 / 深度 /
 * 左红外 / 右红外四路：彩色与深度按基类约定交给 cap_ture_loop 换入
 * m_color_image / m_depth_image 缓存，两路红外写入本类自带的成员缓存。
 *
 * 深度语义（与 depth_unit() 恒一致）：
 *  - get_depth_image 输出 CV_32FC1，像素值单位是米；
 *  - 无效像素为 0.0f（SDK 原生 Z16 的 0 乘深度比例后仍是 0.0f，天然就是哨兵）；
 *  - 消费方的有效判据统一为 z > 0。
 *
 * 对齐语义：align_to_color 默认 true，深度图与彩色图逐像素配准，此时深度图
 * 尺寸等于彩色分辨率、get_depth_intrinsics 返回彩色内参。红外流无法对齐到
 * 彩色（SDK 只支持深度与彩色之间的对齐），故红外两路始终保持红外分辨率——
 * 三张图的尺寸可能不一致，消费方不得假设同尺寸。
 */
class DSWY_API RealSenseCamera : public CameraBase {
public:
    RealSenseCamera();

    /**
     * @brief 析构函数：先停采集线程，再停 pipeline，最后释放 PIMPL
     *
     * 顺序不可调换：pipeline 必须在采集线程完全退出之后才析构，否则等帧中的
     * 采集线程会访问已析构的 pipeline（悬空访问直接崩进程）。
     */
    ~RealSenseCamera() override;

    /**
     * @brief 按枚举索引初始化
     * @param device_id 设备索引，口径来自 enumerate_realsense_devices() 的返回顺序
     * @param fps 帧率，默认 30（<=0 按 30 处理）
     * @param show 是否显示预览窗口，默认 false
     * @return 初始化是否成功
     *
     * 索引越界、无任何设备、目标设备不提供序列号时返回 false 并打日志。
     */
    bool init(int device_id, int fps = 30, bool show = false) override;

    /**
     * @brief 按序列号初始化（推荐：重插后索引会变，序列号不变）
     * @param serial 设备序列号，来自 enumerate_realsense_devices() 的返回值
     * @param fps 帧率，默认 30（<=0 按 30 处理）
     * @param show 是否显示预览窗口，默认 false
     * @return 初始化是否成功
     *
     * 四路流（彩色 BGR8 / 深度 Z16 / 红外1 Y8 / 红外2 Y8，默认全 640x480）
     * 任一路协商失败都会点名失败流并返回 false，不会静默少流。
     */
    bool init(const std::string& serial, int fps = 30, bool show = false);

    /**
     * @brief 获取深度图（CV_32FC1，单位米，无效像素 0.0f）
     *
     * 读基类的 m_depth_image 缓存（采集循环换入），加锁后深拷贝返回。
     */
    bool get_depth_image(cv::Mat& output) override;

    /**
     * @brief 获取左红外图（CV_8UC1，Y8）
     *
     * 红外缓存是本类自带的成员（基类没有红外缓存位），加锁后深拷贝返回。
     */
    bool get_left_ir_image(cv::Mat& output);

    /**
     * @brief 获取右红外图（CV_8UC1，Y8）
     */
    bool get_right_ir_image(cv::Mat& output);

    /**
     * @brief 深度比例：Z16 原始值乘本值得到米（来自深度传感器，典型值 0.001）
     *
     * 未初始化时返回 0.0f。
     */
    float depth_scale() const;

    /**
     * @brief 当前深度图对应的内参
     *
     * align_to_color 开启时返回彩色内参（尺寸为彩色分辨率），关闭时返回深度流
     * 原始内参。开关切换后本函数立即反映新口径，但已缓存的深度图要等下一帧
     * 才换成新尺寸。
     */
    CameraIntrinsics get_depth_intrinsics() const;

    /** @brief 彩色流内参（未初始化时返回全 0，valid() 为 false） */
    CameraIntrinsics get_color_intrinsics() const;

    /**
     * @brief 开关深度到彩色的对齐（默认开）
     *
     * 开启后深度图与彩色图逐像素配准，深度图尺寸变为彩色分辨率；关闭后深度图
     * 保持深度流原始分辨率。红外两路不受本开关影响。
     */
    void set_align_to_color(bool enable);

    /** @brief 当前是否开启深度到彩色的对齐 */
    bool align_to_color() const;

    /**
     * @brief 按选项名透传 SDK 选项（扩展接口，为将来留口子）
     * @param name SDK 选项名，区分大小写（如 Emitter Enabled、Laser Power）
     * @param value 目标值
     * @return 是否设置成功
     *
     * 逐传感器尝试：第一个声明支持该选项且可写的传感器接受设置即返回 true。
     * 选项名未知、无传感器支持、选项只读或 SDK 报错时返回 false 并打日志。
     * 刻意不做完整的参数结构体（空间/时域/空洞填充等滤镜参数不在本轮范围）。
     */
    bool set_option(const std::string& name, float value);

    /**
     * @brief 按选项名读取 SDK 选项值
     * @param name SDK 选项名，区分大小写
     * @param out 读出值（仅成功时写入）
     * @return 是否读取成功
     */
    bool get_option(const std::string& name, float& out) const;

    /**
     * @brief 深度单位恒为米
     *
     * 注意：CameraBase 只有 DepthUnit 枚举类型，没有同名虚函数，故本函数是本类
     * 自己的成员函数，不加 override。
     */
    DepthUnit depth_unit() const;

protected:
    /**
     * @brief 采集一帧：等同步帧集 → 可选对齐 → 拆四路 → 转 cv::Mat → 写缓存
     * @param color 输出彩色图（CV_8UC3，BGR），基类会换入 m_color_image
     * @param depth 输出深度图（CV_32FC1，米），基类会换入 m_depth_image
     * @return 采集是否成功
     *
     * 两路红外没有基类缓存位，直接写入本类的红外成员缓存（自带互斥锁）。
     * 四路必须齐全才算一帧有效：缺任何一路都返回 false，不静默少流。
     */
    bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override;

    /**
     * @brief 预览钩子覆写：2x2 四面板（左上 RGB、右上深度伪彩、左下 IR1、右下 IR2）
     *
     * 四面板要读三个缓存，各自加锁拷贝后再拼图：加锁只保证不读到正在被 swap 的
     * Mat，不保证三图同帧——基类采集循环先后两次 swap color 与 depth 是既有性质。
     * 保留 ESC 关窗语义（waitKey(1) == 27 → destroyWindow → set_show(false)）。
     */
    void on_preview() override;

private:
    struct impl;                    ///< PIMPL：RealSense SDK 类型全部藏在这里
    std::unique_ptr<impl> m_impl_;  ///< 实装句柄（降级构建恒为空）

    mutable std::mutex m_state_mutex_;  ///< 保护内参/深度比例/对齐开关等小状态
    std::mutex m_ir_mutex_;             ///< 两路红外缓存的互斥锁
    cv::Mat m_ir_left_image_;           ///< 左红外缓存（CV_8UC1，m_ir_mutex_ 保护）
    cv::Mat m_ir_right_image_;          ///< 右红外缓存（CV_8UC1，m_ir_mutex_ 保护）
};

} // namespace CV

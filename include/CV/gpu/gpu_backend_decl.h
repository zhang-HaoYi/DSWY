/**
 * @file gpu_backend_decl.h
 * @brief CV GPU 后端声明
 * 
 * 仅包含类和函数声明，不包含实现
 * 用于编译库模式
 */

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

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名与 dswy:: 命名空间）
// ==============================================================================


#include "compute_shaders.h"
#include "../../rhi/rhi.h"
#include "../../rhi/compute_shader.h"
#include "../scaling/scaling_config.h"
#include "../interpolation/interpolation_config.h"
#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <opencv2/opencv.hpp>

namespace CV {
namespace gpu {

// GPU 后端类型枚举（在 compute_shaders.h 中定义）
// enum class gpu_backend_type { none, directx12, opengl, vulkan, cpu };

// 纹理/staging 缓存（R3：LRU；R9：容量 64 + 插帧中间纹理独立槽位段，完整定义
// 在 gpu_backend.cpp CV::gpu 命名空间，此处仅前置声明——避免公有头引入后端具体
// 类型）。缓存键含槽位字段区分同一次调用内并存的资源：GL 槽位 = 绑定点（0/1
// 通用，光流 refine 另用 2/3）；DX12 槽位 = 绑定点<<1 | 读回位；插帧中间纹理
// 另用 64+（逐层段）/128+（逐中间帧段）/160+（R10 可见性图段）独立编码段
//（编码细节与最大并存键数验证见 gpu_backend.cpp make_layer_slot/make_frame_slot/
// make_vis_slot）
struct gpu_texture_cache;

// GPU 设备信息
struct GpuDeviceInfo {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};

// GPU 后端类声明
class DSWY_API GpuBackend {
public:
    GpuBackend() = default;
    ~GpuBackend();

    GpuBackend(const GpuBackend&) = delete;
    GpuBackend& operator=(const GpuBackend&) = delete;

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    bool is_initialized() const { return m_initialized; }
    gpu_backend_type get_backend_type() const { return m_backend_type; }
    rhi::device* get_device() const { return m_device.get(); }
    const GpuDeviceInfo& get_device_info() const { return m_device_info; }

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const CV::scaling::config& config = {});
    cv::Mat compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr,
                                  const CV::interpolation::config& config = {});
    cv::Mat motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
    cv::Mat blend_frames(const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio);
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const CV::interpolation::config& config = {});
    // 多中间帧插值（R7）：光流全链路只算一次，warp/blend 按 time_ratio = i/factor
    // （i = 1..factor-1）批内展开，一次同步序列产出 factor-1 张中间帧；
    // factor < 2 或输入无效返回空向量（调用方回退 CPU）
    std::vector<cv::Mat> generate_interpolated_frames(const cv::Mat& prev, const cv::Mat& curr,
                                                      int factor,
                                                      const CV::interpolation::config& config = {});
    // CAS 锐化（R3：激活 m_cas_dispatcher；强度/对比度取 config.sharpness / config.contrast）
    cv::Mat cas_sharpen(const cv::Mat& input, const CV::scaling::config& config = {});

    std::string get_backend_summary() const;

private:
    // 内部辅助（实现在 gpu_backend.cpp）
    bool create_pipelines();
    gpu_backend_type select_backend(gpu_backend_type preferred);
    void update_device_info();

    // 纹理/staging 缓存访问器（仅实现单元内各 impl 自由函数经成员方法传引用使用；
    // 定义在 gpu_backend.cpp——头文件中 gpu_texture_cache 为不完整类型不能解引用）
    gpu_texture_cache& tex_cache();

    // 简单工具方法（inline）
    bool is_dx12_available() {
#ifdef _WIN32
        return rhi::backend_registry::instance().is_backend_registered(rhi::backend_type::directx12);
#else
        return false;
#endif
    }

    bool is_opengl_available() {
        return rhi::backend_registry::instance().is_backend_registered(rhi::backend_type::opengl);
    }

    std::unique_ptr<rhi::context> create_context(gpu_backend_type type) {
        switch (type) {
#ifdef _WIN32
            case gpu_backend_type::directx12:
                return rhi::create_context(rhi::backend_type::directx12);
#endif
            case gpu_backend_type::opengl:
                return rhi::create_context(rhi::backend_type::opengl);
            default:
                return nullptr;
        }
    }

    static std::string backend_type_to_string(gpu_backend_type type) {
        switch (type) {
            case gpu_backend_type::directx12: return "DirectX12";
            case gpu_backend_type::opengl: return "OpenGL";
            case gpu_backend_type::vulkan: return "Vulkan";
            default: return "None";
        }
    }

    // 成员变量
    bool m_initialized = false;
    gpu_backend_type m_backend_type = gpu_backend_type::none;
    std::unique_ptr<rhi::context> m_context;
    std::shared_ptr<rhi::device> m_device;
    GpuDeviceInfo m_device_info;

    // 纹理/staging 缓存（R3：LRU；R9 起容量 64：插帧 levels=3/N=4 最大并存 30 键，
    // 其余为全库共享时其他算子残留键的余量，避免驱逐在用对象；
    // 声明在 dispatchers 之前，析构时 dispatchers 先销毁、缓存后清空，保证批内/
    // 调用栈上引用缓存的命令缓冲不悬垂）
    std::unique_ptr<gpu_texture_cache> m_tex_cache;

#ifdef _WIN32
    // DX12 命令池复用（R3）：各 DX12 impl 共用，命令缓冲仍每次新建
    //（D3D12 要求录制态干净；分配器在命令缓冲析构时归还池内复用）
    std::unique_ptr<rhi::command_pool> m_dx12_cmd_pool;

    // R4：TypedUAVLoadAdditionalFormats 特性缓存（initialize 检测一次，避免每次
    // 光流调用重复查询）。false 时 refine 层对 initial_flow 的 R32G32_FLOAT
    // UAV load 非保证行为（老设备静默返 0），compute_optical_flow 强制单层
    // full-search；仅 DX12 后端使用
    bool m_dx12_uav_load_additional_formats = false;
#endif

    std::unique_ptr<rhi::compute_shader_dispatcher> m_lanczos_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_cas_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_dispatcher;
    // 光流金字塔细化管线（R4）：非顶层以初值邻域 ±search_radius 局部搜索，
    // 与 m_flow_dispatcher（顶层全搜索）配对使用
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_refine_dispatcher;
    // 光流初值上采样管线（R5）：上层 flow ×2 双线性上采样为本层初值流，
    // 层间流转全程 GPU 内完成（替代 CPU readback→resize→upload 往返），
    // 供 DX12 合并插帧路径（generate_interpolated_frame_dx12_impl）使用
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_upsample_dispatcher;
    // 光流初值上采样·倍率自适应管线（R1）：任意整数倍率（dst = src × k）
    // 上采样，供 DX12 合并插帧 low_res_backward 的反向整图 upsample 批使用
    //（2× 专用算子写死 ×2，levels>=3 时采样坐标/幅值倍率错误）
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_upsample_scale_dispatcher;
    // 光流场中值滤波管线（R8）：L0 最终层流 3×3 中值滤波（edge-preserving），
    // 抑制块匹配整数量化 + 逐像素独立 SAD 的孤立噪点（实机边缘抖动根因），
    // 滤波后的流再进 warp
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_median_dispatcher;
    // 光流前后向一致性管线（R10）：由正反流一致性检测一次产出正反两张
    // 可见性图（r32_float，DX12 保证可 typed UAV load），供遮挡感知混合
    // 按可见性自适应 blend 权重（DX12 合并插帧路径专用，occlusion_aware
    // 且设备支持 TypedUAVLoadAdditionalFormats 时使用）
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_consistency_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_warp_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_blend_dispatcher;
    // 遮挡感知混合管线（R10）：blend 权重按可见性图自适应，消除运动边缘
    // 拖尾伪影（面条）；occlusion_aware=false 时不使用（走 m_blend_dispatcher
    // 固定权重混合，零新增开销）
    std::unique_ptr<rhi::compute_shader_dispatcher> m_blend_occlusion_dispatcher;
};

// GPU 计算管理器声明
class DSWY_API ComputeManager {
public:
    static ComputeManager& instance();

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    GpuBackend& get_backend() { return m_backend; }
    bool is_initialized() const { return m_initialized; }

    std::string get_info() const;

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const CV::scaling::config& config = {});
    cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                             const CV::scaling::config& config = {});
    // CAS 锐化转发（R3）
    cv::Mat cas_sharpen(const cv::Mat& input, const CV::scaling::config& config = {});
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const CV::interpolation::config& config = {});
    // 多中间帧插值转发（R7，语义见 GpuBackend::generate_interpolated_frames）
    std::vector<cv::Mat> generate_interpolated_frames(const cv::Mat& prev, const cv::Mat& curr,
                                                      int factor,
                                                      const CV::interpolation::config& config = {});

    // ========== All-or-Nothing 模板化API声明 ==========

    // All-or-Nothing 超分 - GPU优先，自动回退CPU
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_auto(const Src& src, int dst_width, int dst_height,
                     const CV::scaling::config& config = CV::scaling::config());

    // All-or-Nothing 超分（按比例） - GPU优先，自动回退CPU
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_by_ratio_auto(const Src& src, float scale,
                              const CV::scaling::config& config = CV::scaling::config());

    // All-or-Nothing 插帧 - GPU优先，自动回退CPU
    template<typename Img, typename Dst = cv::Mat>
    std::vector<Dst> interpolate_auto(const Img& prev, const Img& curr,
                                       float time_ratio,
                                       const CV::interpolation::config& config = CV::interpolation::config());

private:
    ComputeManager() = default;
    ~ComputeManager() = default;
    ComputeManager(const ComputeManager&) = delete;
    ComputeManager& operator=(const ComputeManager&) = delete;

    GpuBackend m_backend;
    bool m_initialized = false;
};

} // namespace gpu
} // namespace CV
/**
 * @file gpu_backend_decl.h
 * @brief CV_frame GPU 后端声明
 * 
 * 仅包含类和函数声明，不包含实现
 * 用于编译库模式
 */

#pragma once

#include "compute_shaders.h"
#include "../../rhi/rhi.h"
#include "../../rhi/compute_shader.h"
#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <opencv2/opencv.hpp>

namespace CV {
namespace gpu {

// GPU 后端类型枚举（在 compute_shaders.h 中定义）
// enum class gpu_backend_type { none, directx12, opengl, vulkan, cpu };

// 图像放大配置
struct scaling_config {
    float sharpness = 0.0f;
    float contrast = 0.0f;
    bool use_lanczos = true;
    bool use_cas = true;
    int lanczos_window = 3;
};

// 帧插值配置
struct interpolation_config {
    bool use_bidirectional = true;
    float pyr_scale = 0.5f;
    int levels = 2;
    int winsize = 15;
    int iterations = 2;
    int poly_n = 5;
    double poly_sigma = 1.1;
};

// GPU 设备信息
struct gpu_device_info {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};

// GPU 后端类声明
class gpu_backend {
public:
    gpu_backend() = default;
    ~gpu_backend();

    gpu_backend(const gpu_backend&) = delete;
    gpu_backend& operator=(const gpu_backend&) = delete;

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    bool is_initialized() const { return m_initialized; }
    gpu_backend_type get_backend_type() const { return m_backend_type; }
    rhi::device* get_device() const { return m_device.get(); }
    const gpu_device_info& get_device_info() const { return m_device_info; }

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const scaling_config& config = {});
    cv::Mat compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr,
                                  const interpolation_config& config = {});
    cv::Mat motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
    cv::Mat blend_frames(const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio);
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const interpolation_config& config = {});

    std::string get_backend_summary() const;

private:
    // 内部辅助（实现在 gpu_backend.cpp）
    bool create_pipelines();
    gpu_backend_type select_backend(gpu_backend_type preferred);
    void update_device_info();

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
    gpu_device_info m_device_info;

    std::unique_ptr<rhi::compute_shader_dispatcher> m_lanczos_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_cas_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_warp_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_blend_dispatcher;
};

// GPU 计算管理器声明
class gpu_compute_manager {
public:
    static gpu_compute_manager& instance();

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    gpu_backend& get_backend() { return m_backend; }
    bool is_initialized() const { return m_initialized; }

    std::string get_info() const;

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const scaling_config& config = {});
    cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                             const scaling_config& config = {});
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const interpolation_config& config = {});

    // ========== All-or-Nothing 模板化API声明 ==========

    // All-or-Nothing 超分 - GPU优先，自动回退CPU
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_auto(const Src& src, int dst_width, int dst_height,
                     const scaling_config& config = scaling_config());

    // All-or-Nothing 超分（按比例） - GPU优先，自动回退CPU
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_by_ratio_auto(const Src& src, float scale,
                              const scaling_config& config = scaling_config());

    // All-or-Nothing 插帧 - GPU优先，自动回退CPU
    template<typename Img, typename Dst = cv::Mat>
    std::vector<Dst> interpolate_auto(const Img& prev, const Img& curr,
                                       float time_ratio,
                                       const interpolation_config& config = interpolation_config());

private:
    gpu_compute_manager() = default;
    ~gpu_compute_manager() = default;
    gpu_compute_manager(const gpu_compute_manager&) = delete;
    gpu_compute_manager& operator=(const gpu_compute_manager&) = delete;

    gpu_backend m_backend;
    bool m_initialized = false;
};

} // namespace gpu
} // namespace CV

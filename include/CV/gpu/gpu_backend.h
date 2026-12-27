/**
 * @file gpu_backend.h
 * @brief CV GPU 后端
 * 
 * 提供 GPU 加速的图像处理功能
 * 
 * 编译模式：
 * - 当定义 CV_FRAME_GPU_COMPILATION 时，只包含声明
 * - 否则包含完整实现（header-only 模式）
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


// 在编译模式下，只包含声明
#ifdef CV_FRAME_GPU_COMPILATION
#include "gpu_backend_decl.h"
#else

// Header-only 模式，包含完整实现
#include "compute_shaders.h"
#include "../../rhi/rhi.h"
#include "../../rhi/compute_shader.h"
#include "../../message/print.hpp"
#include "../concepts/image_concepts.h"
#include "../scaling/image_scaling.h"
#include "../interpolation/frame_interpolation.h"
#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <opencv2/opencv.hpp>
#include <type_traits>

// 后端具体头文件已移至 gpu_backend.cpp（编译单元隔离）

namespace CV {
namespace gpu {

struct GpuDeviceInfo {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};

class DSWY_API GpuBackend {
public:
    GpuBackend() = default;
    ~GpuBackend();

    GpuBackend(const GpuBackend&) = delete;
    GpuBackend& operator=(const GpuBackend&) = delete;

    // 生命周期
    bool initialize(gpu_backend_type preferred = gpu_backend_type::none);
    void shutdown();

    // 状态查询（inline，简单 getter）
    bool is_initialized() const { return m_initialized; }
    gpu_backend_type get_backend_type() const { return m_backend_type; }
    rhi::device* get_device() const { return m_device.get(); }
    const GpuDeviceInfo& get_device_info() const { return m_device_info; }

    // GPU 加速操作（实现在 gpu_backend.cpp）
    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const CV::scaling::config& config = {});
    cv::Mat compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr,
                                  const CV::interpolation::config& config = {});
    cv::Mat motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
    cv::Mat blend_frames(const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio);
    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const CV::interpolation::config& config = {});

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
    GpuDeviceInfo m_device_info;

    std::unique_ptr<rhi::compute_shader_dispatcher> m_lanczos_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_cas_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_flow_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_warp_dispatcher;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_blend_dispatcher;
};

class DSWY_API ComputeManager {
public:
    static ComputeManager& instance() {
        static ComputeManager mgr;
        return mgr;
    }

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none) {
        if (!m_backend.initialize(preferred)) {
            print(MES::_err, "<CV_GPU_Manager> GPU计算管理器初始化失败");
            return false;
        }

        m_initialized = true;
        print(MES::_inf, "<CV_GPU_Manager> GPU计算管理器初始化成功");
        return true;
    }

    void shutdown() {
        m_backend.shutdown();
        m_initialized = false;
    }

    GpuBackend& get_backend() { return m_backend; }
    bool is_initialized() const { return m_initialized; }

    std::string get_info() const {
        return m_backend.get_backend_summary();
    }

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const CV::scaling::config& config = {}) {
        if (!m_initialized || input.empty()) return cv::Mat();
        return m_backend.upscale(input, dst_width, dst_height, config);
    }

    cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                             const CV::scaling::config& config = {}) {
        if (!m_initialized || input.empty()) return cv::Mat();
        int dst_w = static_cast<int>(std::round(input.cols * scale));
        int dst_h = static_cast<int>(std::round(input.rows * scale));
        return upscale(input, dst_w, dst_h, config);
    }

    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const CV::interpolation::config& config = {}) {
        if (!m_initialized || prev.empty() || curr.empty()) return cv::Mat();
        return m_backend.generate_interpolated_frame(prev, curr, time_ratio, config);
    }

    // ========== All-or-Nothing 模板化API ==========

    // All-or-Nothing 超分 - GPU优先，自动回退CPU
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_auto(const Src& src, int dst_width, int dst_height,
                     const CV::scaling::config& config = CV::scaling::config()) {
        if (!m_initialized || src.rows() == 0 || src.cols() == 0) return Dst{};

        // GPU路径
        cv::Mat mat_src = interpolation_image_to_mat(src);
        cv::Mat gpu_result = m_backend.upscale(mat_src, dst_width, dst_height, config);

        if (!gpu_result.empty()) {
            if constexpr (std::is_same_v<Dst, cv::Mat>) {
                return gpu_result;
            } else {
                return Dst(gpu_result);
            }
        }

        // CPU回退 - 全量重算
        print(MES::_war, "<upscale_auto> GPU失败，回退CPU");
        return scale_image_templated<Src, Dst>(src, dst_width, dst_height, config);
    }

    // All-or-Nothing 超分（按比例） - GPU优先，自动回退CPU
    template<typename Src, typename Dst = cv::Mat>
    Dst upscale_by_ratio_auto(const Src& src, float scale,
                              const CV::scaling::config& config = CV::scaling::config()) {
        if (!m_initialized || src.rows() == 0 || src.cols() == 0) return Dst{};

        int dst_w = static_cast<int>(std::round(src.cols() * scale));
        int dst_h = static_cast<int>(std::round(src.rows() * scale));
        return upscale_auto<Src, Dst>(src, dst_w, dst_h, config);
    }

    // All-or-Nothing 插帧 - GPU优先，自动回退CPU
    template<typename Img, typename Dst = cv::Mat>
    std::vector<Dst> interpolate_auto(const Img& prev, const Img& curr,
                                       float time_ratio,
                                       const CV::interpolation::config& config = CV::interpolation::config()) {
        if (!m_initialized || prev.rows() == 0 || curr.rows() == 0) {
            return std::vector<Dst>{};
        }

        cv::Mat mat_prev = interpolation_image_to_mat(prev);
        cv::Mat mat_curr = interpolation_image_to_mat(curr);

        // GPU路径 - All-or-Nothing
        cv::Mat gpu_result = m_backend.generate_interpolated_frame(
            mat_prev, mat_curr, time_ratio, config);

        if (!gpu_result.empty()) {
            std::vector<Dst> result;
            if constexpr (std::is_same_v<Dst, cv::Mat>) {
                result.push_back(gpu_result);
            } else {
                result.push_back(Dst(gpu_result));
            }
            return result;
        }

        // CPU回退 - 全量重算，不使用GPU中间态
        print(MES::_war, "<interpolate_auto> GPU失败，回退CPU");
        return interpolate_frames_templated<Img, Dst>(prev, curr, 2, config);
    }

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

#endif // CV_FRAME_GPU_COMPILATION
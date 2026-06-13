/**
 * @file gpu_backend.h
 * @brief CV_frame GPU 后端
 * 
 * 提供 GPU 加速的图像处理功能
 * 
 * 编译模式：
 * - 当定义 CV_FRAME_GPU_COMPILATION 时，只包含声明
 * - 否则包含完整实现（header-only 模式）
 */

#pragma once

// 在编译模式下，只包含声明
#ifdef CV_FRAME_GPU_COMPILATION
#include "gpu_backend_decl.h"
#else

// Header-only 模式，包含完整实现
#include "compute_shaders.h"
#include "../../rhi/rhi.h"
#include "../../rhi/compute_shader.h"
#include "../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>
#include <chrono>
#include <opencv2/opencv.hpp>

#include "../../rhi/opengl/gl_context.h"

#ifdef _WIN32
#include "../../rhi/directx12/dx12_device.h"
#include "../../rhi/directx12/dx12_command.h"
#include "../../rhi/directx12/dx12_texture_staging.h"
#endif

namespace CV {
namespace gpu {

struct scaling_config {
    float sharpness = 0.0f;
    float contrast = 0.0f;
    bool use_lanczos = true;
    bool use_cas = true;
    int lanczos_window = 3;
};

struct interpolation_config {
    int interpolation_factor = 2;
    bool use_adaptive = false;
    float motion_threshold = 5.0f;
    bool use_temporal_filter = false;
    bool use_bidirectional = true;
    float pyr_scale = 0.5f;
    int levels = 2;
    int winsize = 15;
    int iterations = 2;
    int poly_n = 5;
    double poly_sigma = 1.1;
};

struct gpu_device_info {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};

class gpu_backend {
public:
    gpu_backend() = default;
    ~gpu_backend() { shutdown(); }

    gpu_backend(const gpu_backend&) = delete;
    gpu_backend& operator=(const gpu_backend&) = delete;

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none) {
        if (m_initialized) {
            print(MES::_war, "<CV_GPU> GPU后端已初始化");
            return true;
        }

        m_backend_type = select_backend(preferred);
        if (m_backend_type == gpu_backend_type::none) {
            print(MES::_err, "<CV_GPU> 没有可用的GPU后端");
            return false;
        }

        m_context = create_context(m_backend_type);
        if (!m_context) {
            print(MES::_err, "<CV_GPU> 创建上下文失败");
            return false;
        }

        if (!m_context->initialize()) {
            print(MES::_err, "<CV_GPU> 上下文初始化失败");
            return false;
        }

        m_device = m_context->get_device();
        if (!m_device) {
            print(MES::_err, "<CV_GPU> 创建设备失败");
            return false;
        }

        if (!create_pipelines()) {
            print(MES::_err, "<CV_GPU> 创建管线失败");
            return false;
        }

        update_device_info();
        m_initialized = true;

        print(MES::_inf, "<CV_GPU> GPU后端初始化成功: " + backend_type_to_string(m_backend_type));
        return true;
    }

    void shutdown() {
        if (!m_initialized) return;

        m_lanczos_dispatcher.reset();
        m_cas_dispatcher.reset();
        m_flow_dispatcher.reset();
        m_warp_dispatcher.reset();
        m_blend_dispatcher.reset();
        m_device.reset();
        m_context.reset();
        m_initialized = false;

        print(MES::_inf, "<CV_GPU> GPU后端已关闭");
    }

    bool is_initialized() const { return m_initialized; }
    gpu_backend_type get_backend_type() const { return m_backend_type; }
    rhi::device* get_device() const { return m_device.get(); }
    const gpu_device_info& get_device_info() const { return m_device_info; }

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const scaling_config& config = {}) {
        if (!m_initialized || input.empty()) {
            return cv::Mat();
        }

        if (m_backend_type == gpu_backend_type::opengl) {
            return upscale_opengl(input, dst_width, dst_height, config);
        }
#ifdef _WIN32
        else if (m_backend_type == gpu_backend_type::directx12) {
            return upscale_dx12(input, dst_width, dst_height, config);
        }
#endif

        return cv::Mat();
    }

    cv::Mat compute_optical_flow(const cv::Mat& prev, const cv::Mat& curr,
                                  const interpolation_config& config = {}) {
        if (!m_initialized || prev.empty() || curr.empty()) {
            return cv::Mat();
        }

        if (m_backend_type == gpu_backend_type::opengl) {
            return compute_optical_flow_opengl(prev, curr, config);
        }

        return cv::Mat();
    }

    cv::Mat motion_compensate(const cv::Mat& frame, const cv::Mat& flow, float time_ratio) {
        if (!m_initialized || frame.empty() || flow.empty()) {
            return cv::Mat();
        }

        if (m_backend_type == gpu_backend_type::opengl) {
            return motion_compensate_opengl(frame, flow, time_ratio);
        }

        return cv::Mat();
    }

    cv::Mat blend_frames(const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio) {
        if (!m_initialized || frame1.empty() || frame2.empty()) {
            return cv::Mat();
        }

        if (m_backend_type == gpu_backend_type::opengl) {
            return blend_frames_opengl(frame1, frame2, time_ratio);
        }

        return cv::Mat();
    }

    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const interpolation_config& config = {}) {
        cv::Mat flow = compute_optical_flow(prev, curr, config);
        if (flow.empty()) return cv::Mat();

        cv::Mat warped_prev = motion_compensate(prev, flow, time_ratio);
        
        cv::Mat flow_back = compute_optical_flow(curr, prev, config);
        cv::Mat warped_curr = motion_compensate(curr, flow_back, 1.0f - time_ratio);

        return blend_frames(warped_prev, warped_curr, time_ratio);
    }

    std::string get_backend_summary() const {
        if (!m_initialized) {
            return "GPU后端未初始化";
        }

        std::string summary = "GPU后端信息:\n";
        summary += "  后端类型: " + backend_type_to_string(m_backend_type) + "\n";
        summary += "  设备名称: " + m_device_info.device_name + "\n";
        summary += "  最大工作组: " + std::to_string(m_device_info.max_work_group_size) + "\n";

        return summary;
    }

private:
    bool create_pipelines() {
        m_lanczos_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_lanczos_dispatcher->initialize(m_device)) return false;

        rhi::compute_shader_config lanczos_config;
        lanczos_config.shader_source = shaders::get_lanczos_shader(m_backend_type);
        lanczos_config.local_size_x = 16;
        lanczos_config.local_size_y = 16;
        lanczos_config.name = "lanczos_upscale";
        if (!m_lanczos_dispatcher->set_shader(lanczos_config)) return false;

        m_cas_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_cas_dispatcher->initialize(m_device)) return false;

        rhi::compute_shader_config cas_config;
        cas_config.shader_source = shaders::get_cas_shader(m_backend_type);
        cas_config.local_size_x = 16;
        cas_config.local_size_y = 16;
        cas_config.name = "cas_sharpen";
        if (!m_cas_dispatcher->set_shader(cas_config)) return false;

        m_flow_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_flow_dispatcher->initialize(m_device)) return false;

        rhi::compute_shader_config flow_config;
        flow_config.shader_source = shaders::get_optical_flow_shader(m_backend_type);
        flow_config.local_size_x = 8;
        flow_config.local_size_y = 8;
        flow_config.name = "optical_flow";
        if (!m_flow_dispatcher->set_shader(flow_config)) return false;

        m_warp_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_warp_dispatcher->initialize(m_device)) return false;

        rhi::compute_shader_config warp_config;
        warp_config.shader_source = shaders::get_motion_compensate_shader(m_backend_type);
        warp_config.local_size_x = 16;
        warp_config.local_size_y = 16;
        warp_config.name = "motion_compensate";
        if (!m_warp_dispatcher->set_shader(warp_config)) return false;

        m_blend_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_blend_dispatcher->initialize(m_device)) return false;

        rhi::compute_shader_config blend_config;
        blend_config.shader_source = shaders::get_frame_blend_shader(m_backend_type);
        blend_config.local_size_x = 16;
        blend_config.local_size_y = 16;
        blend_config.name = "frame_blend";
        if (!m_blend_dispatcher->set_shader(blend_config)) return false;

        return true;
    }

    gpu_backend_type select_backend(gpu_backend_type preferred) {
        if (preferred != gpu_backend_type::none) {
            return preferred;
        }

#ifdef _WIN32
        if (is_dx12_available()) {
            print(MES::_inf, "<CV_GPU> 检测到DirectX 12支持，优先使用DX12");
            return gpu_backend_type::directx12;
        }
#endif

        if (is_opengl_available()) {
            print(MES::_inf, "<CV_GPU> 使用OpenGL后端");
            return gpu_backend_type::opengl;
        }

        return gpu_backend_type::none;
    }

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

    void update_device_info() {
        m_device_info.backend = m_backend_type;
        m_device_info.is_initialized = true;

        auto info = m_device->get_device_info();
        m_device_info.device_name = info.device_name;
        m_device_info.max_work_group_size = info.max_compute_work_group_size;
        m_device_info.vram_mb = static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024));
    }

    static std::string backend_type_to_string(gpu_backend_type type) {
        switch (type) {
            case gpu_backend_type::directx12: return "DirectX12";
            case gpu_backend_type::opengl: return "OpenGL";
            case gpu_backend_type::vulkan: return "Vulkan";
            default: return "None";
        }
    }

    cv::Mat upscale_opengl(const cv::Mat& input, int dst_width, int dst_height,
                           const scaling_config& config);
    cv::Mat upscale_dx12(const cv::Mat& input, int dst_width, int dst_height,
                         const scaling_config& config);
    cv::Mat compute_optical_flow_opengl(const cv::Mat& prev, const cv::Mat& curr,
                                         const interpolation_config& config);
    cv::Mat motion_compensate_opengl(const cv::Mat& frame, const cv::Mat& flow, float time_ratio);
    cv::Mat blend_frames_opengl(const cv::Mat& frame1, const cv::Mat& frame2, float time_ratio);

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

class gpu_compute_manager {
public:
    static gpu_compute_manager& instance() {
        static gpu_compute_manager mgr;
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

    gpu_backend& get_backend() { return m_backend; }
    bool is_initialized() const { return m_initialized; }

    std::string get_info() const {
        return m_backend.get_backend_summary();
    }

    cv::Mat upscale(const cv::Mat& input, int dst_width, int dst_height,
                    const scaling_config& config = {}) {
        if (!m_initialized || input.empty()) return cv::Mat();
        return m_backend.upscale(input, dst_width, dst_height, config);
    }

    cv::Mat upscale_by_ratio(const cv::Mat& input, float scale,
                             const scaling_config& config = {}) {
        if (!m_initialized || input.empty()) return cv::Mat();
        int dst_w = static_cast<int>(std::round(input.cols * scale));
        int dst_h = static_cast<int>(std::round(input.rows * scale));
        return upscale(input, dst_w, dst_h, config);
    }

    cv::Mat generate_interpolated_frame(const cv::Mat& prev, const cv::Mat& curr,
                                         float time_ratio, const interpolation_config& config = {}) {
        if (!m_initialized || prev.empty() || curr.empty()) return cv::Mat();
        return m_backend.generate_interpolated_frame(prev, curr, time_ratio, config);
    }

private:
    gpu_compute_manager() = default;
    ~gpu_compute_manager() = default;
    gpu_compute_manager(const gpu_compute_manager&) = delete;
    gpu_compute_manager& operator=(const gpu_compute_manager&) = delete;

    gpu_backend m_backend;
    bool m_initialized = false;
};

inline cv::Mat gpu_backend::upscale_opengl(const cv::Mat& input, int dst_width, int dst_height,
                                            const scaling_config& config) {
    if (input.empty() || dst_width <= 0 || dst_height <= 0) {
        return cv::Mat();
    }

    GLuint input_tex, output_tex;

    glGenTextures(1, &input_tex);
    glBindTexture(GL_TEXTURE_2D, input_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    cv::Mat rgba;
    if (input.channels() == 3) {
        cv::cvtColor(input, rgba, cv::COLOR_BGR2RGBA);
    } else if (input.channels() == 1) {
        cv::cvtColor(input, rgba, cv::COLOR_GRAY2RGBA);
    } else {
        rgba = input;
    }

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, input.cols, input.rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data);

    glGenTextures(1, &output_tex);
    glBindTexture(GL_TEXTURE_2D, output_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dst_width, dst_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    m_lanczos_dispatcher->set_uniform_int("src_width", input.cols);
    m_lanczos_dispatcher->set_uniform_int("src_height", input.rows);
    m_lanczos_dispatcher->set_uniform_int("dst_width", dst_width);
    m_lanczos_dispatcher->set_uniform_int("dst_height", dst_height);
    m_lanczos_dispatcher->set_uniform_int("window_size", config.lanczos_window);

    glBindImageTexture(0, input_tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    glBindImageTexture(1, output_tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);

    auto result = m_lanczos_dispatcher->dispatch_global(dst_width, dst_height);
    if (!result.success) {
        print(MES::_err, "<CV_GPU> Lanczos dispatch failed: " + result.error_message);
        glDeleteTextures(1, &input_tex);
        glDeleteTextures(1, &output_tex);
        return cv::Mat();
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(dst_height, dst_width, CV_8UC4);
    glBindTexture(GL_TEXTURE_2D, output_tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, output.data);

    glDeleteTextures(1, &input_tex);
    glDeleteTextures(1, &output_tex);

    if (input.channels() == 3) {
        cv::Mat bgr;
        cv::cvtColor(output, bgr, cv::COLOR_RGBA2BGR);
        return bgr;
    } else if (input.channels() == 1) {
        cv::Mat gray;
        cv::cvtColor(output, gray, cv::COLOR_RGBA2GRAY);
        return gray;
    }

    return output;
}

#ifdef _WIN32
inline cv::Mat gpu_backend::upscale_dx12(const cv::Mat& input, int dst_width, int dst_height,
                                          const scaling_config& config) {
    if (input.empty() || dst_width <= 0 || dst_height <= 0) {
        return cv::Mat();
    }

    constexpr int MAX_TEXTURE_DIMENSION = 16384;
    
    if (dst_width > MAX_TEXTURE_DIMENSION || dst_height > MAX_TEXTURE_DIMENSION ||
        input.cols > MAX_TEXTURE_DIMENSION || input.rows > MAX_TEXTURE_DIMENSION) {
        print(MES::_war, "<CV_GPU> 图像尺寸超过GPU限制(" + std::to_string(MAX_TEXTURE_DIMENSION) + 
              ")，回退到CPU处理: " + std::to_string(dst_width) + "x" + std::to_string(dst_height));
        return cv::Mat();
    }

    try {
        auto* dx12_dev = dynamic_cast<rhi::directx12::dx12_device*>(m_device.get());
        if (!dx12_dev) {
            print(MES::_err, "<CV_GPU> DX12设备转换失败");
            return cv::Mat();
        }

        auto cmd_pool = m_device->create_command_pool();
        auto cmd_buffer = cmd_pool->create_command_buffer();
        auto* dx12_cmd = dynamic_cast<rhi::directx12::dx12_command_buffer*>(cmd_buffer.get());
        if (!dx12_cmd) {
            print(MES::_err, "<CV_GPU> DX12命令缓冲区转换失败");
            return cv::Mat();
        }

        cv::Mat rgba;
        if (input.channels() == 3) {
            cv::cvtColor(input, rgba, cv::COLOR_BGR2RGBA);
        } else if (input.channels() == 1) {
            cv::cvtColor(input, rgba, cv::COLOR_GRAY2RGBA);
        } else {
            rgba = input;
        }

        rhi::directx12::texture_staging_desc src_desc;
        src_desc.width = input.cols;
        src_desc.height = input.rows;
        src_desc.format = rhi::texture_format::r8g8b8a8_unorm;
        src_desc.staging_type = rhi::directx12::texture_staging_type::upload;

        rhi::directx12::texture_staging_desc dst_desc;
        dst_desc.width = dst_width;
        dst_desc.height = dst_height;
        dst_desc.format = rhi::texture_format::r8g8b8a8_unorm;
        dst_desc.staging_type = rhi::directx12::texture_staging_type::readback;

        auto src_staging = std::make_unique<rhi::directx12::dx12_texture_staging>(
            dx12_dev->get_d3d12_device(), src_desc);
        auto dst_staging = std::make_unique<rhi::directx12::dx12_texture_staging>(
            dx12_dev->get_d3d12_device(), dst_desc);

        void* mapped = src_staging->map_upload_buffer();
        if (!mapped) {
            print(MES::_err, "<CV_GPU> 映射上传缓冲区失败");
            return cv::Mat();
        }

        size_t row_pitch = src_staging->get_upload_row_pitch();
        for (int y = 0; y < input.rows; ++y) {
            memcpy(static_cast<uint8_t*>(mapped) + y * row_pitch,
                   rgba.data + y * rgba.cols * 4, rgba.cols * 4);
        }
        src_staging->unmap_upload_buffer();

        auto src_tex = src_staging->create_texture_view(m_device.get());
        auto dst_tex = dst_staging->create_texture_view(m_device.get());

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_image, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        if (!m_lanczos_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<CV_GPU> 创建描述符集失败");
            return cv::Mat();
        }

        m_lanczos_dispatcher->bind_storage_image(0, &src_tex);
        m_lanczos_dispatcher->bind_storage_image(1, &dst_tex);

        std::vector<uint32_t> push_constants = {
            static_cast<uint32_t>(input.cols),
            static_cast<uint32_t>(input.rows),
            static_cast<uint32_t>(dst_width),
            static_cast<uint32_t>(dst_height),
            static_cast<uint32_t>(config.lanczos_window)
        };
        m_lanczos_dispatcher->set_push_constants(push_constants);

        cmd_buffer->begin();
        src_staging->upload_to_gpu(dx12_cmd->get_command_list());
        src_staging->transition_to_shader_resource(dx12_cmd->get_command_list());
        dst_staging->transition_to_unordered_access(dx12_cmd->get_command_list());

        auto result = m_lanczos_dispatcher->dispatch_global(dst_width, dst_height);
        if (!result.success) {
            print(MES::_err, "<CV_GPU> Lanczos dispatch failed: " + result.error_message);
            cmd_buffer->end();
            return cv::Mat();
        }

        dst_staging->transition_from_unordered_access(dx12_cmd->get_command_list(), 
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        dst_staging->download_from_gpu(dx12_cmd->get_command_list());
        cmd_buffer->end();

        if (!dx12_cmd->submit_and_wait()) {
            print(MES::_err, "<CV_GPU> DX12提交命令失败");
            return cv::Mat();
        }

        const void* output_data = dst_staging->map_readback_buffer();
        if (!output_data) {
            print(MES::_err, "<CV_GPU> 映射回读缓冲区失败");
            return cv::Mat();
        }

        cv::Mat output(dst_height, dst_width, CV_8UC4);
        size_t download_row_pitch = dst_staging->get_readback_row_pitch();
        for (int y = 0; y < dst_height; ++y) {
            memcpy(output.data + y * output.cols * 4,
                   static_cast<const uint8_t*>(output_data) + y * download_row_pitch,
                   dst_width * 4);
        }
        dst_staging->unmap_readback_buffer();

        if (input.channels() == 3) {
            cv::Mat bgr;
            cv::cvtColor(output, bgr, cv::COLOR_RGBA2BGR);
            return bgr;
        } else if (input.channels() == 1) {
            cv::Mat gray;
            cv::cvtColor(output, gray, cv::COLOR_RGBA2GRAY);
            return gray;
        }

        return output;
    }
    catch (const std::exception& e) {
        print(MES::_err, "<CV_GPU> DX12 upscale异常: " + std::string(e.what()));
        return cv::Mat();
    }
    catch (...) {
        print(MES::_err, "<CV_GPU> DX12 upscale发生未知异常");
        return cv::Mat();
    }
}
#endif

inline cv::Mat gpu_backend::compute_optical_flow_opengl(const cv::Mat& prev, const cv::Mat& curr,
                                                         const interpolation_config& config) {
    if (prev.empty() || curr.empty() || prev.size() != curr.size()) {
        return cv::Mat();
    }

    int width = prev.cols;
    int height = prev.rows;

    cv::Mat prev_rgba, curr_rgba;
    if (prev.channels() == 3) {
        cv::cvtColor(prev, prev_rgba, cv::COLOR_BGR2RGBA);
        cv::cvtColor(curr, curr_rgba, cv::COLOR_BGR2RGBA);
    } else {
        prev_rgba = prev;
        curr_rgba = curr;
    }

    GLuint prev_tex, curr_tex, flow_tex;

    glGenTextures(1, &prev_tex);
    glBindTexture(GL_TEXTURE_2D, prev_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, prev_rgba.data);

    glGenTextures(1, &curr_tex);
    glBindTexture(GL_TEXTURE_2D, curr_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, curr_rgba.data);

    glGenTextures(1, &flow_tex);
    glBindTexture(GL_TEXTURE_2D, flow_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, width, height, 0, GL_RG, GL_HALF_FLOAT, nullptr);

    m_flow_dispatcher->set_uniform_int("width", width);
    m_flow_dispatcher->set_uniform_int("height", height);
    m_flow_dispatcher->set_uniform_int("block_size", 8);
    m_flow_dispatcher->set_uniform_float("max_disp", 16.0f);

    glBindImageTexture(0, prev_tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    glBindImageTexture(1, curr_tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    glBindImageTexture(2, flow_tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RG16F);

    auto result = m_flow_dispatcher->dispatch_global(width, height);
    if (!result.success) {
        glDeleteTextures(1, &prev_tex);
        glDeleteTextures(1, &curr_tex);
        glDeleteTextures(1, &flow_tex);
        return cv::Mat();
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat flow(height, width, CV_32FC2);
    glBindTexture(GL_TEXTURE_2D, flow_tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RG, GL_FLOAT, flow.data);

    glDeleteTextures(1, &prev_tex);
    glDeleteTextures(1, &curr_tex);
    glDeleteTextures(1, &flow_tex);

    return flow;
}

inline cv::Mat gpu_backend::motion_compensate_opengl(const cv::Mat& frame, const cv::Mat& flow,
                                                      float time_ratio) {
    if (frame.empty() || flow.empty()) {
        return cv::Mat();
    }

    int width = frame.cols;
    int height = frame.rows;

    cv::Mat frame_rgba;
    if (frame.channels() == 3) {
        cv::cvtColor(frame, frame_rgba, cv::COLOR_BGR2RGBA);
    } else {
        frame_rgba = frame;
    }

    GLuint frame_tex, flow_tex, output_tex;

    glGenTextures(1, &frame_tex);
    glBindTexture(GL_TEXTURE_2D, frame_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, frame_rgba.data);

    glGenTextures(1, &flow_tex);
    glBindTexture(GL_TEXTURE_2D, flow_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32F, width, height, 0, GL_RG, GL_FLOAT, flow.data);

    glGenTextures(1, &output_tex);
    glBindTexture(GL_TEXTURE_2D, output_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    m_warp_dispatcher->set_uniform_int("width", width);
    m_warp_dispatcher->set_uniform_int("height", height);
    m_warp_dispatcher->set_uniform_float("time_ratio", time_ratio);

    glBindImageTexture(0, frame_tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    glBindImageTexture(1, flow_tex, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RG32F);
    glBindImageTexture(2, output_tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);

    auto result = m_warp_dispatcher->dispatch_global(width, height);
    if (!result.success) {
        glDeleteTextures(1, &frame_tex);
        glDeleteTextures(1, &flow_tex);
        glDeleteTextures(1, &output_tex);
        return cv::Mat();
    }

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(height, width, CV_8UC4);
    glBindTexture(GL_TEXTURE_2D, output_tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, output.data);

    glDeleteTextures(1, &frame_tex);
    glDeleteTextures(1, &flow_tex);
    glDeleteTextures(1, &output_tex);

    if (frame.channels() == 3) {
        cv::Mat bgr;
        cv::cvtColor(output, bgr, cv::COLOR_RGBA2BGR);
        return bgr;
    }

    return output;
}

inline cv::Mat gpu_backend::blend_frames_opengl(const cv::Mat& frame1, const cv::Mat& frame2,
                                                 float time_ratio) {
    if (frame1.empty() || frame2.empty() || frame1.size() != frame2.size()) {
        return cv::Mat();
    }

    int width = frame1.cols;
    int height = frame1.rows;

    cv::Mat frame1_rgba, frame2_rgba;
    if (frame1.channels() == 3) {
        cv::cvtColor(frame1, frame1_rgba, cv::COLOR_BGR2RGBA);
        cv::cvtColor(frame2, frame2_rgba, cv::COLOR_BGR2RGBA);
    } else {
        frame1_rgba = frame1;
        frame2_rgba = frame2;
    }

    GLuint tex1, tex2, output_tex;

    glGenTextures(1, &tex1);
    glBindTexture(GL_TEXTURE_2D, tex1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, frame1_rgba.data);

    glGenTextures(1, &tex2);
    glBindTexture(GL_TEXTURE_2D, tex2);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, frame2_rgba.data);

    glGenTextures(1, &output_tex);
    glBindTexture(GL_TEXTURE_2D, output_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    float weight1 = 1.0f - time_ratio;
    float weight2 = time_ratio;

    m_blend_dispatcher->set_uniform_int("width", width);
    m_blend_dispatcher->set_uniform_int("height", height);
    m_blend_dispatcher->set_uniform_float("weight1", weight1);
    m_blend_dispatcher->set_uniform_float("weight2", weight2);

    glBindImageTexture(0, tex1, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    glBindImageTexture(1, tex2, 0, GL_FALSE, 0, GL_READ_ONLY, GL_RGBA8);
    glBindImageTexture(2, output_tex, 0, GL_FALSE, 0, GL_WRITE_ONLY, GL_RGBA8);

    m_blend_dispatcher->dispatch_global(width, height);

    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    cv::Mat output(height, width, CV_8UC4);
    glBindTexture(GL_TEXTURE_2D, output_tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, output.data);

    glDeleteTextures(1, &tex1);
    glDeleteTextures(1, &tex2);
    glDeleteTextures(1, &output_tex);

    if (frame1.channels() == 3) {
        cv::Mat bgr;
        cv::cvtColor(output, bgr, cv::COLOR_RGBA2BGR);
        return bgr;
    }

    return output;
}

} // namespace gpu
} // namespace CV

#endif // CV_FRAME_GPU_COMPILATION

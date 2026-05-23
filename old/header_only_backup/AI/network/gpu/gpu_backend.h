#pragma once

#include "../../../rhi/rhi.h"
#include "../../../rhi/compute_shader.h"
#include "../../../rhi/descriptor_set.h"
#include "../core/parallel.h"
#include "../../../message/print.h"
#include "compute_shaders.h"
#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <chrono>
#include <unordered_map>
#include <random>
#include <cstring>

namespace AI {
namespace network {
namespace gpu {

enum class compute_backend {
    CPU,
    GPU
};

struct gpu_device_info {
    gpu_backend_type backend = gpu_backend_type::none;
    std::string device_name;
    size_t vram_mb = 0;
    uint32_t compute_units = 0;
    uint32_t max_work_group_size = 0;
    bool is_initialized = false;
};

class gpu_buffer {
public:
    std::unique_ptr<rhi::buffer> buffer;
    size_t element_count = 0;
    std::vector<float> host_data;

    gpu_buffer() = default;
    ~gpu_buffer() = default;

    gpu_buffer(gpu_buffer&& other) noexcept
        : buffer(std::move(other.buffer)),
          element_count(other.element_count),
          host_data(std::move(other.host_data))
    {
        other.element_count = 0;
    }

    gpu_buffer& operator=(gpu_buffer&& other) noexcept {
        if (this != &other) {
            buffer = std::move(other.buffer);
            element_count = other.element_count;
            host_data = std::move(other.host_data);
            other.element_count = 0;
        }
        return *this;
    }

    gpu_buffer(const gpu_buffer&) = delete;
    gpu_buffer& operator=(const gpu_buffer&) = delete;

    size_t size_bytes() const { return element_count * sizeof(float); }
};

class gpu_backend {
public:
    gpu_backend() = default;
    ~gpu_backend() { shutdown(); }

    gpu_backend(const gpu_backend&) = delete;
    gpu_backend& operator=(const gpu_backend&) = delete;

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none) {
        if (m_initialized) {
            print(MES::_war, "<AI_GPU_Backend> GPU后端已初始化");
            return true;
        }

        m_backend_type = select_backend(preferred);
        if (m_backend_type == gpu_backend_type::none) {
            print(MES::_err, "<AI_GPU_Backend> 没有可用的GPU后端");
            return false;
        }

        m_context = create_context(m_backend_type);
        if (!m_context) {
            print(MES::_err, "<AI_GPU_Backend> 创建上下文失败");
            return false;
        }

        if (!m_context->initialize()) {
            print(MES::_err, "<AI_GPU_Backend> 上下文初始化失败");
            return false;
        }

        m_device = m_context->get_device();
        if (!m_device) {
            print(MES::_err, "<AI_GPU_Backend> 创建设备失败");
            return false;
        }

        m_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!m_dispatcher->initialize(m_device)) {
            print(MES::_err, "<AI_GPU_Backend> 计算着色器调度器初始化失败");
            return false;
        }

        update_device_info();
        m_initialized = true;

        print(MES::_inf, "<AI_GPU_Backend> GPU后端初始化成功: " + backend_type_to_string(m_backend_type));
        return true;
    }

    void shutdown() {
        if (!m_initialized) return;

        m_dispatcher.reset();
        m_device.reset();
        m_context.reset();
        m_initialized = false;

        print(MES::_inf, "<AI_GPU_Backend> GPU后端已关闭");
    }

    bool is_initialized() const { return m_initialized; }
    gpu_backend_type get_backend_type() const { return m_backend_type; }
    rhi::device* get_device() const { return m_device.get(); }
    const gpu_device_info& get_device_info() const { return m_device_info; }

    gpu_buffer create_buffer(size_t element_count) {
        gpu_buffer buf;
        buf.element_count = element_count;
        buf.host_data.resize(element_count, 0.0f);

        if (!m_initialized || !m_device) {
            print(MES::_err, "<AI_GPU_Backend> GPU后端未初始化");
            return buf;
        }

        buf.buffer = m_device->create_staging_buffer(
            buf.size_bytes(),
            rhi::buffer_type::storage,
            rhi::staging_direction::bidirectional
        );

        if (!buf.buffer) {
            print(MES::_err, "<AI_GPU_Backend> GPU缓冲区创建失败");
        }

        return buf;
    }

    bool upload_to_gpu(gpu_buffer& buf) {
        if (!buf.buffer || buf.host_data.empty()) {
            return false;
        }

        return m_device->upload_buffer_to_gpu(
            buf.buffer.get(), buf.host_data.data(), buf.size_bytes());
    }

    bool download_from_gpu(gpu_buffer& buf) {
        if (!buf.buffer || buf.host_data.empty()) {
            return false;
        }

        return m_device->download_buffer_from_gpu(
            buf.buffer.get(), buf.host_data.data(), buf.size_bytes());
    }

    bool run_matmul(int M, int N, int K,
                   gpu_buffer& A, gpu_buffer& B, gpu_buffer& C) {
        if (!m_initialized) return false;

        upload_to_gpu(A);
        upload_to_gpu(B);

        rhi::compute_shader_config config;
        config.shader_source = shaders::get_matmul_shader(m_backend_type);
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "matmul";
        config.push_constants = {
            static_cast<uint32_t>(M),
            static_cast<uint32_t>(N),
            static_cast<uint32_t>(K),
            0
        };

        if (!m_dispatcher->set_shader(config)) {
            print(MES::_err, "<AI_GPU_Backend> 设置矩阵乘法着色器失败");
            return false;
        }

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<AI_GPU_Backend> 创建描述符集失败");
            return false;
        }

        m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

        auto result = m_dispatcher->dispatch_global(M, N, 1);
        if (!result.success) {
            print(MES::_err, "<AI_GPU_Backend> 矩阵乘法调度失败: " + result.error_message);
            return false;
        }

        if (!download_from_gpu(C)) {
            print(MES::_err, "<AI_GPU_Backend> 矩阵乘法结果下载失败");
            return false;
        }
        return true;
    }

    bool run_elementwise_add(size_t count, gpu_buffer& A, gpu_buffer& B, gpu_buffer& C) {
        if (!m_initialized) return false;

        upload_to_gpu(A);
        upload_to_gpu(B);

        rhi::compute_shader_config config;
        config.shader_source = shaders::get_elementwise_add_shader(m_backend_type);
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "elem_add";
        config.push_constants = { static_cast<uint32_t>(count), 0, 0, 0 };

        if (!m_dispatcher->set_shader(config)) {
            return false;
        }

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
            return false;
        }

        m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

        uint32_t groups = (static_cast<uint32_t>(count) + 255) / 256;
        auto result = m_dispatcher->dispatch_global(groups, 1, 1);

        if (!result.success) {
            return false;
        }

        if (!download_from_gpu(C)) {
            print(MES::_err, "<AI_GPU_Backend> 逐元素加法结果下载失败");
            return false;
        }
        return true;
    }

    bool run_elementwise_mul(size_t count, gpu_buffer& A, gpu_buffer& B, gpu_buffer& C) {
        if (!m_initialized) return false;

        upload_to_gpu(A);
        upload_to_gpu(B);

        rhi::compute_shader_config config;
        config.shader_source = shaders::get_elementwise_mul_shader(m_backend_type);
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "elem_mul";
        config.push_constants = { static_cast<uint32_t>(count), 0, 0, 0 };

        if (!m_dispatcher->set_shader(config)) {
            return false;
        }

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
            return false;
        }

        m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

        uint32_t groups = (static_cast<uint32_t>(count) + 255) / 256;
        auto result = m_dispatcher->dispatch_global(groups, 1, 1);

        if (!result.success) {
            return false;
        }

        if (!download_from_gpu(C)) {
            print(MES::_err, "<AI_GPU_Backend> 逐元素乘法结果下载失败");
            return false;
        }
        return true;
    }

    bool run_activation(size_t count, gpu_buffer& input, gpu_buffer& output, int act_type) {
        if (!m_initialized) return false;

        upload_to_gpu(input);

        rhi::compute_shader_config config;
        config.shader_source = shaders::get_activation_shader_by_type(act_type, m_backend_type);
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "activation";

        // 推送常量：element_count, param1(alpha), param2(scale), padding
        float alpha = 0.0f, scale = 0.0f;
        switch (act_type) {
            case 1: alpha = 0.01f; break;      // leaky_relu
            case 4: alpha = 1.0f; break;       // elu
            case 5: alpha = 1.67326f; scale = 1.0507f; break; // selu
        }
        uint32_t alpha_bits, scale_bits;
        std::memcpy(&alpha_bits, &alpha, sizeof(alpha_bits));
        std::memcpy(&scale_bits, &scale, sizeof(scale_bits));
        config.push_constants = {
            static_cast<uint32_t>(count),
            alpha_bits,
            scale_bits,
            0
        };

        if (!m_dispatcher->set_shader(config)) {
            print(MES::_err, "<AI_GPU_Backend> 设置激活函数着色器失败");
            return false;
        }

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<AI_GPU_Backend> 创建描述符集失败");
            return false;
        }

        m_dispatcher->bind_buffer(0, &input.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(1, &output.buffer, rhi::descriptor_type::storage_buffer);

        uint32_t groups = (static_cast<uint32_t>(count) + 255) / 256;
        auto result = m_dispatcher->dispatch_global(groups, 1, 1);

        if (!result.success) {
            print(MES::_err, "<AI_GPU_Backend> 激活函数调度失败: " + result.error_message);
            return false;
        }

        if (!download_from_gpu(output)) {
            print(MES::_err, "<AI_GPU_Backend> 激活函数结果下载失败");
            return false;
        }
        return true;
    }

    bool run_conv2d(int batch, int in_channels, int out_channels,
                   int height, int width, int kernel_size, int stride, int padding,
                   gpu_buffer& input, gpu_buffer& weights, gpu_buffer& bias, gpu_buffer& output) {
        if (!m_initialized) return false;

        upload_to_gpu(input);
        upload_to_gpu(weights);
        if (bias.buffer) {
            upload_to_gpu(bias);
        }

        int out_h = (height + 2 * padding - kernel_size) / stride + 1;
        int out_w = (width + 2 * padding - kernel_size) / stride + 1;

        rhi::compute_shader_config config;
        config.shader_source = shaders::get_conv2d_shader(m_backend_type);
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "conv2d";
        config.push_constants = {
            static_cast<uint32_t>(batch),
            static_cast<uint32_t>(in_channels),
            static_cast<uint32_t>(out_channels),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(kernel_size),
            static_cast<uint32_t>(stride),
            static_cast<uint32_t>(padding),
            static_cast<uint32_t>(out_h),
            static_cast<uint32_t>(out_w),
            0, 0
        };

        if (!m_dispatcher->set_shader(config)) {
            return false;
        }

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0},
            {3, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
            return false;
        }

        m_dispatcher->bind_buffer(0, &input.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(1, &weights.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(2, &bias.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(3, &output.buffer, rhi::descriptor_type::storage_buffer);

        auto result = m_dispatcher->dispatch_global(
            static_cast<uint32_t>(out_w),
            static_cast<uint32_t>(out_h),
            static_cast<uint32_t>(out_channels)
        );

        if (!result.success) {
            return false;
        }

        download_from_gpu(output);
        return true;
    }

    float benchmark_matmul(int size, int iterations = 10) {
        if (!m_initialized) return 0.0f;

        gpu_buffer A = create_buffer(size * size);
        gpu_buffer B = create_buffer(size * size);
        gpu_buffer C = create_buffer(size * size);

        std::mt19937 rng(42);
        std::uniform_real_distribution<float> dist(-1.0f, 1.0f);

        for (int i = 0; i < size * size; ++i) {
            A.host_data[i] = dist(rng);
            B.host_data[i] = dist(rng);
        }

        // Setup: 编译着色器、创建描述符集、绑定缓冲区（不计时）
        rhi::compute_shader_config config;
        config.shader_source = shaders::get_matmul_shader(m_backend_type);
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "matmul_bench";
        config.push_constants = {
            static_cast<uint32_t>(size),
            static_cast<uint32_t>(size),
            static_cast<uint32_t>(size),
            0
        };

        if (!m_dispatcher->set_shader(config)) {
            print(MES::_err, "<AI_GPU_Backend> 基准测试设置着色器失败");
            return 0.0f;
        }

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, 0},
            {1, rhi::descriptor_type::storage_buffer, 1, 0},
            {2, rhi::descriptor_type::storage_buffer, 1, 0}
        };

        if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<AI_GPU_Backend> 基准测试创建描述符集失败");
            return 0.0f;
        }

        m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
        m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

        // 计时循环：仅 dispatch + 传输
        auto start = std::chrono::high_resolution_clock::now();

        for (int i = 0; i < iterations; ++i) {
            upload_to_gpu(A);
            upload_to_gpu(B);

            auto result = m_dispatcher->dispatch_global(size, size, 1);
            if (!result.success) {
                print(MES::_err, "<AI_GPU_Backend> 基准测试调度失败: " + result.error_message);
                return 0.0f;
            }

            if (!download_from_gpu(C)) {
                print(MES::_err, "<AI_GPU_Backend> 基准测试下载失败");
                return 0.0f;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();

        return static_cast<float>(duration) / iterations / 1000.0f;
    }

    std::string get_backend_summary() const {
        if (!m_initialized) {
            return "GPU后端未初始化";
        }

        std::string summary = "GPU后端信息:\n";
        summary += "  后端类型: " + backend_type_to_string(m_backend_type) + "\n";
        summary += "  设备名称: " + m_device_info.device_name + "\n";
        summary += "  显存大小: " + std::to_string(m_device_info.vram_mb) + " MB\n";
        summary += "  计算单元: " + std::to_string(m_device_info.compute_units) + "\n";
        summary += "  最大工作组: " + std::to_string(m_device_info.max_work_group_size) + "\n";

        return summary;
    }

private:
    gpu_backend_type select_backend(gpu_backend_type preferred) {
        if (preferred != gpu_backend_type::none) {
            return preferred;
        }

#ifdef _WIN32
        if (is_dx12_available()) {
            print(MES::_inf, "<AI_GPU_Backend> 检测到DirectX 12支持，优先使用DX12");
            return gpu_backend_type::directx12;
        }
#endif

        if (is_opengl_available()) {
            print(MES::_inf, "<AI_GPU_Backend> 使用OpenGL后端");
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
                print(MES::_err, "<AI_GPU_Backend> 不支持的后端类型");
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

        print(MES::_inf, "<AI_GPU_Backend> 设备信息: " + m_device_info.device_name);
    }

    static std::string backend_type_to_string(gpu_backend_type type) {
        switch (type) {
            case gpu_backend_type::directx12: return "DirectX12";
            case gpu_backend_type::opengl: return "OpenGL";
            case gpu_backend_type::vulkan: return "Vulkan";
            case gpu_backend_type::metal: return "Metal";
            default: return "None";
        }
    }

    bool m_initialized = false;
    gpu_backend_type m_backend_type = gpu_backend_type::none;
    std::unique_ptr<rhi::context> m_context;
    std::shared_ptr<rhi::device> m_device;
    std::unique_ptr<rhi::compute_shader_dispatcher> m_dispatcher;
    gpu_device_info m_device_info;
};

class gpu_layer_data {
public:
    gpu_buffer weights;
    gpu_buffer bias;
    gpu_buffer input;
    gpu_buffer output;
    gpu_buffer gradients;
    gpu_buffer weight_gradients;
    gpu_buffer bias_gradients;

    size_t input_size = 0;
    size_t output_size = 0;
    size_t weight_size = 0;

    void upload_weights(gpu_backend& backend) {
        backend.upload_to_gpu(weights);
        if (bias.buffer) {
            backend.upload_to_gpu(bias);
        }
    }

    void download_output(gpu_backend& backend) {
        backend.download_from_gpu(output);
    }

    void download_gradients(gpu_backend& backend) {
        backend.download_from_gpu(weight_gradients);
        if (bias_gradients.buffer) {
            backend.download_from_gpu(bias_gradients);
        }
    }
};

class gpu_compute_manager {
public:
    static gpu_compute_manager& instance() {
        static gpu_compute_manager mgr;
        return mgr;
    }

    bool initialize(gpu_backend_type preferred = gpu_backend_type::none) {
        if (!m_backend.initialize(preferred)) {
            print(MES::_err, "<AI_GPU_Compute> GPU计算管理器初始化失败");
            return false;
        }

        m_initialized = true;
        print(MES::_inf, "<AI_GPU_Compute> GPU计算管理器初始化成功");
        return true;
    }

    void shutdown() {
        m_backend.shutdown();
        m_initialized = false;
        print(MES::_inf, "<AI_GPU_Compute> GPU计算管理器已关闭");
    }

    gpu_backend& get_backend() { return m_backend; }
    bool is_initialized() const { return m_initialized; }

    std::string get_info() const {
        return m_backend.get_backend_summary();
    }

    float benchmark(int matmul_size = 1024, int iterations = 10) {
        return m_backend.benchmark_matmul(matmul_size, iterations);
    }

private:
    gpu_compute_manager() = default;
    ~gpu_compute_manager() = default;
    gpu_compute_manager(const gpu_compute_manager&) = delete;
    gpu_compute_manager& operator=(const gpu_compute_manager&) = delete;

    gpu_backend m_backend;
    bool m_initialized = false;
};

}
}
}

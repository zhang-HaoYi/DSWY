// gpu_dispatch.h - GPU dispatch辅助类
// 封装RHI计算着色器调度器的使用，为兼容层提供GPU加速
//
// 功能：
// - 池化操作GPU dispatch
// - 拼接操作GPU dispatch
// - DFL解码GPU dispatch
// - 激活函数GPU dispatch
// - 逐元素运算GPU dispatch
//
// 使用方式：
//   gpu_dispatcher dispatcher;
//   dispatcher.initialize(gpu_backend);
//   dispatcher.dispatch_max_pool2d_same(input, output, ...);

#pragma once

#include "../gpu/gpu_backend.h"
#include "gpu/compatible_shaders.h"
#include "../../../rhi/compute_shader.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <chrono>

namespace AI {
namespace network {
namespace compatible {

// 使用gpu命名空间中的类型
using ::AI::network::gpu::gpu_backend;
using ::AI::network::gpu::gpu_buffer;
using ::AI::network::gpu::gpu_backend_type;

// GPU dispatch辅助类
// 封装RHI调度器的使用，提供便捷的GPU计算接口
class gpu_dispatcher {
public:
    gpu_dispatcher() = default;
    ~gpu_dispatcher() = default;

    // 初始化dispatcher
    bool initialize(gpu_backend& backend) {
        backend_ = &backend;
        backend_type_ = backend.get_backend_type();

        if (backend_type_ == gpu_backend_type::none) {
            print(MES::_war, "<GPU_Dispatcher> GPU后端为none，使用CPU回退");
            return true;
        }

        // 获取设备的shared_ptr
        device_ = backend.get_device_shared();
        if (!device_) {
            print(MES::_war, "<GPU_Dispatcher> 无法获取设备共享指针，使用CPU回退");
            return true;
        }

        // 初始化compute_shader_dispatcher
        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device_)) {
            print(MES::_war, "<GPU_Dispatcher> compute_shader_dispatcher初始化失败，使用CPU回退");
            dispatcher_.reset();
            return true;
        }

        print(MES::_inf, "<GPU_Dispatcher> GPU dispatcher初始化成功");
        return true;
    }

    // ========== 池化操作 ==========

    // MaxPool2d Same Padding
    bool dispatch_max_pool2d_same(
        const std::vector<float>& input,
        std::vector<float>& output,
        int batch_size,
        int channels,
        int height,
        int width,
        int pool_size
    ) {
        if (!is_ready()) {
            return false;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        size_t input_size = input.size();
        gpu_buffer input_buf = backend_->create_buffer(input_size);
        input_buf.host_data = input;
        if (!backend_->upload_to_gpu(input_buf)) {
            print(MES::_err, "<GPU_Dispatcher> 上传输入数据失败");
            return false;
        }

        // 创建输出缓冲区
        size_t output_size = batch_size * channels * height * width;
        gpu_buffer output_buf = backend_->create_buffer(output_size);

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::MAX_POOL2D_SAME,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "max_pool2d_same";
        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(pool_size)
        };

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        bool success = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (success) {
            // 下载结果
            success = backend_->download_from_gpu(output_buf);
            if (success) {
                output = output_buf.host_data;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (success) {
            print(MES::_inf, "<GPU_Dispatcher> MaxPool2d Same执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return success;
    }

    // ========== 拼接操作 ==========

    // Concat 2个张量
    bool dispatch_concat_2(
        const std::vector<float>& tensor_a,
        const std::vector<float>& tensor_b,
        std::vector<float>& output,
        int batch_size,
        int channels_a,
        int channels_b,
        int height,
        int width
    ) {
        if (!is_ready()) {
            return false;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer buf_a = backend_->create_buffer(tensor_a.size());
        buf_a.host_data = tensor_a;
        if (!backend_->upload_to_gpu(buf_a)) {
            return false;
        }

        gpu_buffer buf_b = backend_->create_buffer(tensor_b.size());
        buf_b.host_data = tensor_b;
        if (!backend_->upload_to_gpu(buf_b)) {
            return false;
        }

        // 创建输出缓冲区
        size_t output_size = batch_size * (channels_a + channels_b) * height * width;
        gpu_buffer output_buf = backend_->create_buffer(output_size);

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::CONCAT_2,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "concat_2";
        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(channels_a),
            static_cast<uint32_t>(channels_b),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width)
        };

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // tensor_a
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // tensor_b
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        bool success = execute_compute_shader(
            config,
            bindings,
            {&buf_a, &buf_b, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (success) {
            success = backend_->download_from_gpu(output_buf);
            if (success) {
                output = output_buf.host_data;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (success) {
            print(MES::_inf, "<GPU_Dispatcher> Concat2执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return success;
    }

    // ========== DFL解码 ==========

    // DFL解码
    bool dispatch_dfl_decode(
        const std::vector<float>& feature_map,
        std::vector<float>& decoded,
        int batch_size,
        int height,
        int width,
        int channels,
        int reg_max,
        int stride
    ) {
        if (!is_ready()) {
            return false;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(feature_map.size());
        input_buf.host_data = feature_map;
        if (!backend_->upload_to_gpu(input_buf)) {
            return false;
        }

        // 创建输出缓冲区
        size_t output_size = batch_size * height * width * 4;  // 4个边界框参数
        gpu_buffer output_buf = backend_->create_buffer(output_size);

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::DFL_COMPLETE_DECODE,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "dfl_decode";
        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(reg_max),
            static_cast<uint32_t>(stride)
        };

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        bool success = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (success) {
            success = backend_->download_from_gpu(output_buf);
            if (success) {
                decoded = output_buf.host_data;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (success) {
            print(MES::_inf, "<GPU_Dispatcher> DFL解码执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return success;
    }

    // ========== 激活函数 ==========

    // Sigmoid激活函数
    bool dispatch_sigmoid(
        const std::vector<float>& input,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return false;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (!backend_->upload_to_gpu(input_buf)) {
            return false;
        }

        // 创建输出缓冲区
        gpu_buffer output_buf = backend_->create_buffer(input.size());

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::SIGMOID,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "sigmoid";
        config.push_constants = {static_cast<uint32_t>(input.size())};

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        bool success = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(input.size()),
                config.local_size_x
            )
        );

        if (success) {
            success = backend_->download_from_gpu(output_buf);
            if (success) {
                output = output_buf.host_data;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (success) {
            print(MES::_inf, "<GPU_Dispatcher> Sigmoid执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return success;
    }

    // SiLU激活函数
    bool dispatch_silu(
        const std::vector<float>& input,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return false;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (!backend_->upload_to_gpu(input_buf)) {
            return false;
        }

        // 创建输出缓冲区
        gpu_buffer output_buf = backend_->create_buffer(input.size());

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::SILU,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "silu";
        config.push_constants = {static_cast<uint32_t>(input.size())};

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // input
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        bool success = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(input.size()),
                config.local_size_x
            )
        );

        if (success) {
            success = backend_->download_from_gpu(output_buf);
            if (success) {
                output = output_buf.host_data;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (success) {
            print(MES::_inf, "<GPU_Dispatcher> SiLU执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return success;
    }

    // ========== 逐元素运算 ==========

    // 逐元素加法
    bool dispatch_elementwise_add(
        const std::vector<float>& a,
        const std::vector<float>& b,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return false;
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer buf_a = backend_->create_buffer(a.size());
        buf_a.host_data = a;
        if (!backend_->upload_to_gpu(buf_a)) {
            return false;
        }

        gpu_buffer buf_b = backend_->create_buffer(b.size());
        buf_b.host_data = b;
        if (!backend_->upload_to_gpu(buf_b)) {
            return false;
        }

        // 创建输出缓冲区
        gpu_buffer output_buf = backend_->create_buffer(a.size());

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::ELEMENTWISE_ADD,
            backend_type_
        );

        // 配置计算着色器
        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "elementwise_add";
        config.push_constants = {static_cast<uint32_t>(a.size())};

        // 创建描述符绑定
        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // a
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},  // b
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}   // output
        };

        // 执行计算着色器
        bool success = execute_compute_shader(
            config,
            bindings,
            {&buf_a, &buf_b, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(a.size()),
                config.local_size_x
            )
        );

        if (success) {
            success = backend_->download_from_gpu(output_buf);
            if (success) {
                output = output_buf.host_data;
            }
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (success) {
            print(MES::_inf, "<GPU_Dispatcher> ElementwiseAdd执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return success;
    }

    // ========== 辅助函数 ==========

    bool is_ready() const {
        return backend_ != nullptr && device_ != nullptr && dispatcher_ != nullptr;
    }

    gpu_backend_type get_backend_type() const {
        return backend_type_;
    }

private:
    // 执行计算着色器
    bool execute_compute_shader(
        const rhi::compute_shader_config& config,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_buffer*>& buffers,
        const rhi::compute_dispatch_dims& dispatch_dims
    ) {
        // 设置计算着色器
        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatcher> 设置着色器失败: " + config.name);
            return false;
        }

        // 绑定缓冲区
        for (size_t i = 0; i < buffers.size(); ++i) {
            dispatcher_->bind_buffer(
                static_cast<uint32_t>(i),
                &buffers[i]->buffer,
                rhi::descriptor_type::storage_buffer
            );
        }

        // 调度计算着色器
        auto result = dispatcher_->dispatch(dispatch_dims);

        if (!result.success) {
            print(MES::_err, "<GPU_Dispatcher> 调度失败: " + result.error_message);
            return false;
        }

        return true;
    }

    // GPU后端类型转字符串
    static std::string gpu_backend_type_to_string(gpu_backend_type type) {
        switch (type) {
            case gpu_backend_type::none: return "none";
            case gpu_backend_type::opengl: return "OpenGL";
            case gpu_backend_type::directx12: return "DirectX12";
            case gpu_backend_type::vulkan: return "Vulkan";
            case gpu_backend_type::metal: return "Metal";
            default: return "unknown";
        }
    }

    gpu_backend* backend_ = nullptr;
    std::shared_ptr<rhi::device> device_;
    std::unique_ptr<rhi::compute_shader_dispatcher> dispatcher_;
    gpu_backend_type backend_type_ = gpu_backend_type::none;
};

} // namespace compatible
} // namespace network
} // namespace AI

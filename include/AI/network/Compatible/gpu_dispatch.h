// gpu_dispatch.h - GPU计算着色器dispatch实现
// 实现RHI调度器集成，为兼容模块提供真正的GPU加速
//
// 功能：
// - 池化操作GPU dispatch
// - 拼接操作GPU dispatch
// - DFL解码GPU dispatch
// - 激活函数GPU dispatch
// - 逐元素运算GPU dispatch

#pragma once

#include "../gpu/gpu_backend.h"
#include "gpu/compatible_shaders.h"
#include "../../../rhi/compute_shader.h"
#include "../../../message/print.hpp"
#include <memory>
#include <vector>
#include <string>

namespace AI {
namespace network {
namespace compatible {

// 使用命名空间类型
using ::AI::network::gpu::gpu_backend_type;
using ::AI::network::gpu::gpu_buffer;
using ::rhi::compute_shader_dispatcher;
using ::rhi::compute_shader_config;
using ::rhi::compute_dispatch_dims;
using ::rhi::compute_result;
using ::rhi::descriptor_binding;
using ::rhi::descriptor_type;

// GPU dispatch辅助类
// 封装RHI调度器的使用，简化GPU操作调用
class gpu_dispatch_helper {
public:
    gpu_dispatch_helper() = default;
    ~gpu_dispatch_helper() = default;

    // 初始化调度器
    bool initialize(std::shared_ptr<rhi::device> device) {
        if (!device) {
            print(MES::_err, "<GPU_Dispatch> 设备为空");
            return false;
        }

        dispatcher_ = std::make_unique<compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device)) {
            print(MES::_err, "<GPU_Dispatch> 调度器初始化失败");
            return false;
        }

        device_ = device;
        initialized_ = true;
        print(MES::_inf, "<GPU_Dispatch> GPU dispatch初始化成功");
        return true;
    }

    // 执行池化操作GPU dispatch
    bool dispatch_max_pool2d_same(
        const std::vector<float>& input,
        std::vector<float>& output,
        int batch_size, int channels, int height, int width, int pool_size,
        gpu_backend_type backend_type
    ) {
        if (!initialized_) {
            print(MES::_err, "<GPU_Dispatch> 未初始化");
            return false;
        }

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::MAX_POOL2D_SAME, backend_type);
        if (!shader_code) {
            print(MES::_err, "<GPU_Dispatch> 获取池化着色器失败");
            return false;
        }

        // 配置着色器
        compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.local_size_z = 1;
        config.name = "max_pool2d_same";

        // 设置推送常量（参数）
        int out_height = height;
        int out_width = width;
        int stride = 1;
        int pad = pool_size / 2;

        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(pool_size),
            static_cast<uint32_t>(stride),
            static_cast<uint32_t>(pad),
            static_cast<uint32_t>(out_height),
            static_cast<uint32_t>(out_width)
        };

        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatch> 设置池化着色器失败");
            return false;
        }

        // 创建输入缓冲区
        auto input_buffer = device_->create_buffer(
            input.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        if (!input_buffer) {
            print(MES::_err, "<GPU_Dispatch> 创建输入缓冲区失败");
            return false;
        }

        // 上传数据
        void* mapped = input_buffer->map();
        std::memcpy(mapped, input.data(), input.size() * sizeof(float));
        input_buffer->unmap();

        // 创建输出缓冲区
        output.resize(input.size());
        auto output_buffer = device_->create_buffer(
            output.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        if (!output_buffer) {
            print(MES::_err, "<GPU_Dispatch> 创建输出缓冲区失败");
            return false;
        }

        // 绑定描述符集
        std::vector<descriptor_binding> bindings = {
            {0, descriptor_type::storage_buffer, &input_buffer},
            {1, descriptor_type::storage_buffer, &output_buffer}
        };

        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatch> 绑定描述符集失败");
            return false;
        }

        // 计算调度维度
        uint32_t global_x = static_cast<uint32_t>(out_width);
        uint32_t global_y = static_cast<uint32_t>(out_height);
        uint32_t global_z = static_cast<uint32_t>(batch_size * channels);

        compute_dispatch_dims dims = compute_dispatch_dims::from_global(
            global_x, config.local_size_x,
            global_y, config.local_size_y,
            global_z, config.local_size_z
        );

        // 执行调度
        compute_result result = dispatcher_->dispatch(dims);
        if (!result.success) {
            print(MES::_err, "<GPU_Dispatch> 池化调度失败: " + result.error_message);
            return false;
        }

        // 下载结果
        void* output_mapped = output_buffer->map();
        std::memcpy(output.data(), output_mapped, output.size() * sizeof(float));
        output_buffer->unmap();

        return true;
    }

    // 执行拼接操作GPU dispatch
    bool dispatch_concat_2(
        const std::vector<float>& tensor_a,
        const std::vector<float>& tensor_b,
        std::vector<float>& output,
        int batch_size, int channels_a, int channels_b, int height, int width,
        gpu_backend_type backend_type
    ) {
        if (!initialized_) {
            print(MES::_err, "<GPU_Dispatch> 未初始化");
            return false;
        }

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::CONCAT_2, backend_type);
        if (!shader_code) {
            print(MES::_err, "<GPU_Dispatch> 获取拼接着色器失败");
            return false;
        }

        // 配置着色器
        compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "concat_2";

        int total_channels = channels_a + channels_b;
        int spatial_size = height * width;

        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(channels_a),
            static_cast<uint32_t>(channels_b),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(total_channels),
            static_cast<uint32_t>(spatial_size)
        };

        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatch> 设置拼接着色器失败");
            return false;
        }

        // 创建缓冲区
        auto buffer_a = device_->create_buffer(
            tensor_a.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        auto buffer_b = device_->create_buffer(
            tensor_b.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        output.resize(batch_size * total_channels * spatial_size);
        auto output_buffer = device_->create_buffer(
            output.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        if (!buffer_a || !buffer_b || !output_buffer) {
            print(MES::_err, "<GPU_Dispatch> 创建缓冲区失败");
            return false;
        }

        // 上传数据
        void* mapped_a = buffer_a->map();
        std::memcpy(mapped_a, tensor_a.data(), tensor_a.size() * sizeof(float));
        buffer_a->unmap();

        void* mapped_b = buffer_b->map();
        std::memcpy(mapped_b, tensor_b.data(), tensor_b.size() * sizeof(float));
        buffer_b->unmap();

        // 绑定描述符集
        std::vector<descriptor_binding> bindings = {
            {0, descriptor_type::storage_buffer, &buffer_a},
            {1, descriptor_type::storage_buffer, &buffer_b},
            {2, descriptor_type::storage_buffer, &output_buffer}
        };

        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatch> 绑定描述符集失败");
            return false;
        }

        // 调度
        uint32_t total_elements = static_cast<uint32_t>(output.size());
        compute_dispatch_dims dims = compute_dispatch_dims::from_global(
            total_elements, config.local_size_x
        );

        compute_result result = dispatcher_->dispatch(dims);
        if (!result.success) {
            print(MES::_err, "<GPU_Dispatch> 拼接调度失败: " + result.error_message);
            return false;
        }

        // 下载结果
        void* output_mapped = output_buffer->map();
        std::memcpy(output.data(), output_mapped, output.size() * sizeof(float));
        output_buffer->unmap();

        return true;
    }

    // 执行DFL解码GPU dispatch
    bool dispatch_dfl_decode(
        const std::vector<float>& feature_map,
        std::vector<float>& decoded,
        int batch_size, int height, int width, int channels,
        int reg_max, int stride,
        gpu_backend_type backend_type
    ) {
        if (!initialized_) {
            print(MES::_err, "<GPU_Dispatch> 未初始化");
            return false;
        }

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::DFL_COMPLETE_DECODE, backend_type);
        if (!shader_code) {
            // 回退到分步解码
            shader_code = gpu::get_shader(
                gpu::shader_type::DFL_DECODE, backend_type);
            if (!shader_code) {
                print(MES::_err, "<GPU_Dispatch> 获取DFL解码着色器失败");
                return false;
            }
        }

        // 配置着色器
        compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "dfl_decode";

        int spatial_size = height * width;

        config.push_constants = {
            static_cast<uint32_t>(batch_size),
            static_cast<uint32_t>(height),
            static_cast<uint32_t>(width),
            static_cast<uint32_t>(channels),
            static_cast<uint32_t>(reg_max),
            static_cast<uint32_t>(stride),
            static_cast<uint32_t>(spatial_size)
        };

        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatch> 设置DFL解码着色器失败");
            return false;
        }

        // 创建缓冲区
        auto input_buffer = device_->create_buffer(
            feature_map.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        int num_boxes = batch_size * spatial_size;
        decoded.resize(num_boxes * 4);
        auto output_buffer = device_->create_buffer(
            decoded.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        if (!input_buffer || !output_buffer) {
            print(MES::_err, "<GPU_Dispatch> 创建缓冲区失败");
            return false;
        }

        // 上传数据
        void* mapped = input_buffer->map();
        std::memcpy(mapped, feature_map.data(), feature_map.size() * sizeof(float));
        input_buffer->unmap();

        // 绑定描述符集
        std::vector<descriptor_binding> bindings = {
            {0, descriptor_type::storage_buffer, &input_buffer},
            {1, descriptor_type::storage_buffer, &output_buffer}
        };

        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatch> 绑定描述符集失败");
            return false;
        }

        // 调度
        uint32_t total_elements = static_cast<uint32_t>(num_boxes);
        compute_dispatch_dims dims = compute_dispatch_dims::from_global(
            total_elements, config.local_size_x
        );

        compute_result result = dispatcher_->dispatch(dims);
        if (!result.success) {
            print(MES::_err, "<GPU_Dispatch> DFL解码调度失败: " + result.error_message);
            return false;
        }

        // 下载结果
        void* output_mapped = output_buffer->map();
        std::memcpy(decoded.data(), output_mapped, decoded.size() * sizeof(float));
        output_buffer->unmap();

        return true;
    }

    // 执行激活函数GPU dispatch
    bool dispatch_activation(
        const std::vector<float>& input,
        std::vector<float>& output,
        gpu::shader_type act_type,
        gpu_backend_type backend_type
    ) {
        if (!initialized_) {
            print(MES::_err, "<GPU_Dispatch> 未初始化");
            return false;
        }

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(act_type, backend_type);
        if (!shader_code) {
            print(MES::_err, "<GPU_Dispatch> 获取激活函数着色器失败");
            return false;
        }

        // 配置着色器
        compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = gpu::shader_type_to_string(act_type);

        config.push_constants = {
            static_cast<uint32_t>(input.size())
        };

        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatch> 设置激活函数着色器失败");
            return false;
        }

        // 创建缓冲区
        auto input_buffer = device_->create_buffer(
            input.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        output.resize(input.size());
        auto output_buffer = device_->create_buffer(
            output.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        if (!input_buffer || !output_buffer) {
            print(MES::_err, "<GPU_Dispatch> 创建缓冲区失败");
            return false;
        }

        // 上传数据
        void* mapped = input_buffer->map();
        std::memcpy(mapped, input.data(), input.size() * sizeof(float));
        input_buffer->unmap();

        // 绑定描述符集
        std::vector<descriptor_binding> bindings = {
            {0, descriptor_type::storage_buffer, &input_buffer},
            {1, descriptor_type::storage_buffer, &output_buffer}
        };

        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatch> 绑定描述符集失败");
            return false;
        }

        // 调度
        uint32_t total_elements = static_cast<uint32_t>(input.size());
        compute_dispatch_dims dims = compute_dispatch_dims::from_global(
            total_elements, config.local_size_x
        );

        compute_result result = dispatcher_->dispatch(dims);
        if (!result.success) {
            print(MES::_err, "<GPU_Dispatch> 激活函数调度失败: " + result.error_message);
            return false;
        }

        // 下载结果
        void* output_mapped = output_buffer->map();
        std::memcpy(output.data(), output_mapped, output.size() * sizeof(float));
        output_buffer->unmap();

        return true;
    }

    // 执行逐元素加法GPU dispatch
    bool dispatch_elementwise_add(
        const std::vector<float>& a,
        const std::vector<float>& b,
        std::vector<float>& output,
        gpu_backend_type backend_type
    ) {
        if (!initialized_) {
            print(MES::_err, "<GPU_Dispatch> 未初始化");
            return false;
        }

        // 获取着色器代码
        const char* shader_code = gpu::get_shader(
            gpu::shader_type::ELEMENTWISE_ADD, backend_type);
        if (!shader_code) {
            print(MES::_err, "<GPU_Dispatch> 获取逐元素加法着色器失败");
            return false;
        }

        // 配置着色器
        compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "elementwise_add";

        config.push_constants = {
            static_cast<uint32_t>(a.size())
        };

        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatch> 设置逐元素加法着色器失败");
            return false;
        }

        // 创建缓冲区
        auto buffer_a = device_->create_buffer(
            a.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        auto buffer_b = device_->create_buffer(
            b.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        output.resize(a.size());
        auto output_buffer = device_->create_buffer(
            output.size() * sizeof(float),
            rhi::buffer_type::storage,
            rhi::buffer_usage::storage_buffer,
            rhi::memory_property::host_visible
        );

        if (!buffer_a || !buffer_b || !output_buffer) {
            print(MES::_err, "<GPU_Dispatch> 创建缓冲区失败");
            return false;
        }

        // 上传数据
        void* mapped_a = buffer_a->map();
        std::memcpy(mapped_a, a.data(), a.size() * sizeof(float));
        buffer_a->unmap();

        void* mapped_b = buffer_b->map();
        std::memcpy(mapped_b, b.data(), b.size() * sizeof(float));
        buffer_b->unmap();

        // 绑定描述符集
        std::vector<descriptor_binding> bindings = {
            {0, descriptor_type::storage_buffer, &buffer_a},
            {1, descriptor_type::storage_buffer, &buffer_b},
            {2, descriptor_type::storage_buffer, &output_buffer}
        };

        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatch> 绑定描述符集失败");
            return false;
        }

        // 调度
        uint32_t total_elements = static_cast<uint32_t>(a.size());
        compute_dispatch_dims dims = compute_dispatch_dims::from_global(
            total_elements, config.local_size_x
        );

        compute_result result = dispatcher_->dispatch(dims);
        if (!result.success) {
            print(MES::_err, "<GPU_Dispatch> 逐元素加法调度失败: " + result.error_message);
            return false;
        }

        // 下载结果
        void* output_mapped = output_buffer->map();
        std::memcpy(output.data(), output_mapped, output.size() * sizeof(float));
        output_buffer->unmap();

        return true;
    }

    // 是否已初始化
    bool is_initialized() const { return initialized_; }

    // 清理着色器缓存
    void clear_cache() {
        if (dispatcher_) {
            dispatcher_->clear_shader_cache();
        }
    }

    // 获取缓存大小
    size_t get_cache_size() const {
        return dispatcher_ ? dispatcher_->get_shader_cache_size() : 0;
    }

private:
    bool initialized_ = false;
    std::shared_ptr<rhi::device> device_;
    std::unique_ptr<compute_shader_dispatcher> dispatcher_;
};

} // namespace compatible
} // namespace network
} // namespace AI

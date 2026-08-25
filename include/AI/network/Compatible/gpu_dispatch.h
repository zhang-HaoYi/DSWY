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
#include <cmath>
#include <algorithm>
#include <numeric>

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
    result<void> initialize(gpu_backend& backend) {
        backend_ = &backend;
        backend_type_ = backend.get_backend_type();

        if (backend_type_ == gpu_backend_type::none) {
            print(MES::_war, "<GPU_Dispatcher> GPU后端为none，使用CPU回退");
            return result<void>::success();
        }

        // 获取设备的shared_ptr
        device_ = backend.get_device_shared();
        if (!device_) {
            print(MES::_war, "<GPU_Dispatcher> 无法获取设备共享指针，使用CPU回退");
            return result<void>::success();
        }

        // 初始化compute_shader_dispatcher
        dispatcher_ = std::make_unique<rhi::compute_shader_dispatcher>();
        if (!dispatcher_->initialize(device_)) {
            print(MES::_war, "<GPU_Dispatcher> compute_shader_dispatcher初始化失败，使用CPU回退");
            dispatcher_.reset();
            return result<void>::success();
        }

        print(MES::_inf, "<GPU_Dispatcher> GPU dispatcher初始化成功");
        return result<void>::success();
    }

    // ========== 池化操作 ==========

    // MaxPool2d Same Padding
    result<void> dispatch_max_pool2d_same(
        const std::vector<float>& input,
        std::vector<float>& output,
        int batch_size,
        int channels,
        int height,
        int width,
        int pool_size
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        size_t input_size = input.size();
        gpu_buffer input_buf = backend_->create_buffer(input_size);
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            print(MES::_err, "<GPU_Dispatcher> 上传输入数据失败");
            return r;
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
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            // 下载结果
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> MaxPool2d Same执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 拼接操作 ==========

    // Concat 2个张量
    result<void> dispatch_concat_2(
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
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer buf_a = backend_->create_buffer(tensor_a.size());
        buf_a.host_data = tensor_a;
        if (auto r = backend_->upload_to_gpu(buf_a); !r.ok()) {
            return r;
        }

        gpu_buffer buf_b = backend_->create_buffer(tensor_b.size());
        buf_b.host_data = tensor_b;
        if (auto r = backend_->upload_to_gpu(buf_b); !r.ok()) {
            return r;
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
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&buf_a, &buf_b, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> Concat2执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== DFL解码 ==========

    // DFL解码
    result<void> dispatch_dfl_decode(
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
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(feature_map.size());
        input_buf.host_data = feature_map;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            return r;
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
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(output_size),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            decoded = output_buf.host_data;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> DFL解码执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 激活函数 ==========

    // Sigmoid激活函数
    result<void> dispatch_sigmoid(
        const std::vector<float>& input,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            return r;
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
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(input.size()),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> Sigmoid执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // SiLU激活函数
    result<void> dispatch_silu(
        const std::vector<float>& input,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) {
            return r;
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
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&input_buf, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(input.size()),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> SiLU执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 逐元素运算 ==========

    // 逐元素加法
    result<void> dispatch_elementwise_add(
        const std::vector<float>& a,
        const std::vector<float>& b,
        std::vector<float>& output
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        auto start = std::chrono::high_resolution_clock::now();

        // 创建输入缓冲区
        gpu_buffer buf_a = backend_->create_buffer(a.size());
        buf_a.host_data = a;
        if (auto r = backend_->upload_to_gpu(buf_a); !r.ok()) {
            return r;
        }

        gpu_buffer buf_b = backend_->create_buffer(b.size());
        buf_b.host_data = b;
        if (auto r = backend_->upload_to_gpu(buf_b); !r.ok()) {
            return r;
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
        auto exec_result = execute_compute_shader(
            config,
            bindings,
            {&buf_a, &buf_b, &output_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(a.size()),
                config.local_size_x
            )
        );

        if (exec_result.ok()) {
            if (auto r = backend_->download_from_gpu(output_buf); !r.ok()) {
                return r;
            }
            output = output_buf.host_data;
        }

        auto end = std::chrono::high_resolution_clock::now();
        float elapsed_ms = std::chrono::duration<float, std::milli>(end - start).count();

        if (exec_result.ok()) {
            print(MES::_inf, "<GPU_Dispatcher> ElementwiseAdd执行成功，耗时: " +
                  std::to_string(elapsed_ms) + " ms");
        }

        return exec_result;
    }

    // ========== 反向传播操作 ==========

    // Conv2d 反向传播
    result<void> dispatch_conv2d_backward(
        const std::vector<float>& input,
        const std::vector<float>& weights,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        std::vector<float>& grad_weights,
        std::vector<float>& grad_bias,
        int batch, int in_channels, int out_channels,
        int height, int width, int kernel_size, int stride, int padding,
        int out_height, int out_width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        // 上传输入数据
        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer weights_buf = backend_->create_buffer(weights.size());
        weights_buf.host_data = weights;
        if (auto r = backend_->upload_to_gpu(weights_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        // 创建输出缓冲区
        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        gpu_buffer grad_w_buf = backend_->create_buffer(grad_weights.size());
        gpu_buffer grad_b_buf = backend_->create_buffer(grad_bias.size());

        std::string shader_code = AI::network::gpu::shaders::get_conv2d_backward_shader(backend_type_);

        // grad_input (mode=0)
        {
            rhi::compute_shader_config config;
            config.shader_source = shader_code;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "conv2d_backward_input";
            config.push_constants = {
                static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
                0u
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
            };

            auto ok = execute_compute_shader(config, bindings,
                {&input_buf, &weights_buf, &grad_out_buf, &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(width), config.local_size_x,
                    static_cast<uint32_t>(height), config.local_size_y,
                    static_cast<uint32_t>(in_channels), 1));

            if (ok.ok()) {
                if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
                grad_input = grad_in_buf.host_data;
            } else {
                return ok;
            }
        }

        // grad_weights (mode=1)
        {
            rhi::compute_shader_config config;
            config.shader_source = shader_code;
            config.entry_point = "main";
            config.local_size_x = 16;
            config.local_size_y = 16;
            config.name = "conv2d_backward_weights";
            config.push_constants = {
                static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
                1u
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
            };

            auto ok = execute_compute_shader(config, bindings,
                {&input_buf, &weights_buf, &grad_out_buf, &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(kernel_size), config.local_size_x,
                    static_cast<uint32_t>(kernel_size), config.local_size_y,
                    static_cast<uint32_t>(out_channels), 1));

            if (ok.ok()) {
                if (auto r = backend_->download_from_gpu(grad_w_buf); !r.ok()) return r;
                grad_weights = grad_w_buf.host_data;
            } else {
                return ok;
            }
        }

        // grad_bias (mode=2)
        {
            rhi::compute_shader_config config;
            config.shader_source = shader_code;
            config.entry_point = "main";
            config.local_size_x = 256;
            config.name = "conv2d_backward_bias";
            config.push_constants = {
                static_cast<uint32_t>(batch), static_cast<uint32_t>(in_channels),
                static_cast<uint32_t>(out_channels), static_cast<uint32_t>(height),
                static_cast<uint32_t>(width), static_cast<uint32_t>(kernel_size),
                static_cast<uint32_t>(stride), static_cast<uint32_t>(padding),
                static_cast<uint32_t>(out_height), static_cast<uint32_t>(out_width),
                2u
            };

            std::vector<rhi::descriptor_binding> bindings = {
                {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
                {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
            };

            auto ok = execute_compute_shader(config, bindings,
                {&input_buf, &weights_buf, &grad_out_buf, &grad_in_buf, &grad_w_buf, &grad_b_buf},
                rhi::compute_dispatch_dims::from_global(
                    static_cast<uint32_t>(out_channels),
                    config.local_size_x));

            if (ok.ok()) {
                if (auto r = backend_->download_from_gpu(grad_b_buf); !r.ok()) return r;
                grad_bias = grad_b_buf.host_data;
            } else {
                return ok;
            }
        }

        return result<void>::success();
    }

    // MaxPool2d 反向传播
    result<void> dispatch_maxpool_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
        if (auto r = backend_->upload_to_gpu(grad_in_buf); !r.ok()) return r;

        std::string shader_code = AI::network::gpu::shaders::get_pool_backward_shader(true, backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "maxpool_backward";
        config.push_constants = {
            static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
            static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
            static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
            static_cast<uint32_t>(out_width),
            static_cast<uint32_t>(grad_input.size())  // grad_in_size: 越界保护
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&input_buf, &grad_out_buf, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), config.local_size_x,
                static_cast<uint32_t>(out_height), config.local_size_y,
                static_cast<uint32_t>(channels), 1));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;
        }
        return ok;
    }

    // AvgPool2d 反向传播
    result<void> dispatch_avgpool_backward(
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int channels, int height, int width,
        int pool_size, int stride, int out_height, int out_width
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        std::fill(grad_in_buf.host_data.begin(), grad_in_buf.host_data.end(), 0.0f);
        if (auto r = backend_->upload_to_gpu(grad_in_buf); !r.ok()) return r;

        std::string shader_code = AI::network::gpu::shaders::get_pool_backward_shader(false, backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 16;
        config.local_size_y = 16;
        config.name = "avgpool_backward";
        config.push_constants = {
            static_cast<uint32_t>(channels), static_cast<uint32_t>(height),
            static_cast<uint32_t>(width), static_cast<uint32_t>(pool_size),
            static_cast<uint32_t>(stride), static_cast<uint32_t>(out_height),
            static_cast<uint32_t>(out_width),
            static_cast<uint32_t>(grad_input.size())  // grad_in_size: 越界保护
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&grad_out_buf, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(out_width), config.local_size_x,
                static_cast<uint32_t>(out_height), config.local_size_y,
                static_cast<uint32_t>(channels), 1));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;
        }
        return ok;
    }

    // BatchNorm 反向传播
    result<void> dispatch_batchnorm_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        const std::vector<float>& gamma,
        const std::vector<float>& mean,
        const std::vector<float>& variance,
        std::vector<float>& grad_input,
        std::vector<float>& grad_gamma,
        std::vector<float>& grad_beta,
        int num_features, int element_count
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer gamma_buf = backend_->create_buffer(gamma.size());
        gamma_buf.host_data = gamma;
        if (auto r = backend_->upload_to_gpu(gamma_buf); !r.ok()) return r;

        gpu_buffer mean_buf = backend_->create_buffer(mean.size());
        mean_buf.host_data = mean;
        if (auto r = backend_->upload_to_gpu(mean_buf); !r.ok()) return r;

        gpu_buffer var_buf = backend_->create_buffer(variance.size());
        var_buf.host_data = variance;
        if (auto r = backend_->upload_to_gpu(var_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());
        gpu_buffer grad_gamma_buf = backend_->create_buffer(grad_gamma.size());
        gpu_buffer grad_beta_buf = backend_->create_buffer(grad_beta.size());

        std::string shader_code = AI::network::gpu::shaders::get_norm_backward_shader(true, backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "batchnorm_backward";
        config.push_constants = {
            static_cast<uint32_t>(num_features),
            static_cast<uint32_t>(element_count),
            *reinterpret_cast<const uint32_t*>(&element_count)
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {3, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {4, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {5, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {6, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {7, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&input_buf, &grad_out_buf, &gamma_buf, &mean_buf, &var_buf,
             &grad_in_buf, &grad_gamma_buf, &grad_beta_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(num_features),
                config.local_size_x));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            if (auto r = backend_->download_from_gpu(grad_gamma_buf); !r.ok()) return r;
            if (auto r = backend_->download_from_gpu(grad_beta_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;
            grad_gamma = grad_gamma_buf.host_data;
            grad_beta = grad_beta_buf.host_data;
        }
        return ok;
    }

    // Activation 反向传播
    result<void> dispatch_activation_backward(
        const std::vector<float>& input,
        const std::vector<float>& grad_output,
        std::vector<float>& grad_input,
        int element_count, int act_type, float alpha = 0.01f
    ) {
        if (!is_ready()) {
            return result<void>::failure(
                network_error::gpu_unavailable, "GPU dispatcher未就绪");
        }

        gpu_buffer input_buf = backend_->create_buffer(input.size());
        input_buf.host_data = input;
        if (auto r = backend_->upload_to_gpu(input_buf); !r.ok()) return r;

        gpu_buffer grad_out_buf = backend_->create_buffer(grad_output.size());
        grad_out_buf.host_data = grad_output;
        if (auto r = backend_->upload_to_gpu(grad_out_buf); !r.ok()) return r;

        gpu_buffer grad_in_buf = backend_->create_buffer(grad_input.size());

        std::string shader_code = AI::network::gpu::shaders::get_activation_backward_shader(backend_type_);

        rhi::compute_shader_config config;
        config.shader_source = shader_code;
        config.entry_point = "main";
        config.local_size_x = 256;
        config.name = "activation_backward";
        config.push_constants = {
            static_cast<uint32_t>(element_count),
            static_cast<uint32_t>(act_type),
            *reinterpret_cast<const uint32_t*>(&alpha)
        };

        std::vector<rhi::descriptor_binding> bindings = {
            {0, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {1, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)},
            {2, rhi::descriptor_type::storage_buffer, 1, static_cast<uint32_t>(rhi::shader_stage::compute)}
        };

        auto ok = execute_compute_shader(config, bindings,
            {&input_buf, &grad_out_buf, &grad_in_buf},
            rhi::compute_dispatch_dims::from_global(
                static_cast<uint32_t>(element_count),
                config.local_size_x));

        if (ok.ok()) {
            if (auto r = backend_->download_from_gpu(grad_in_buf); !r.ok()) return r;
            grad_input = grad_in_buf.host_data;
        }
        return ok;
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
    result<void> execute_compute_shader(
        const rhi::compute_shader_config& config,
        const std::vector<rhi::descriptor_binding>& bindings,
        const std::vector<gpu_buffer*>& buffers,
        const rhi::compute_dispatch_dims& dispatch_dims
    ) {
        // 设置计算着色器
        if (!dispatcher_->set_shader(config)) {
            print(MES::_err, "<GPU_Dispatcher> 设置着色器失败: " + config.name);
            return result<void>::failure(
                network_error::gpu_error, "设置着色器失败: " + config.name);
        }

        // 诊断：打印 push constants 和调度信息
        {
            std::string push_info;
            for (size_t i = 0; i < config.push_constants.size(); ++i) {
                push_info += std::to_string(config.push_constants[i]);
                if (i + 1 < config.push_constants.size()) push_info += ",";
            }
            print(MES::_inf, "<GPU_Dispatcher> [" + config.name +
                  "] buf=" + std::to_string(buffers.size()) +
                  " grp=" + std::to_string(dispatch_dims.group_count_x) + "x" +
                  std::to_string(dispatch_dims.group_count_y) + "x" +
                  std::to_string(dispatch_dims.group_count_z) +
                  " pc=[" + push_info + "](" +
                  std::to_string(config.push_constants.size()) + ")");
        }

        // 创建并绑定描述符集（资源绑定的关键步骤）
        if (!dispatcher_->create_and_bind_descriptor_set(bindings)) {
            print(MES::_err, "<GPU_Dispatcher> 创建描述符集失败: " + config.name);
            return result<void>::failure(
                network_error::gpu_error, "创建描述符集失败: " + config.name);
        }

        // 绑定缓冲区
        for (size_t i = 0; i < buffers.size(); ++i) {
            dispatcher_->bind_buffer(
                static_cast<uint32_t>(i),
                &buffers[i]->buffer,
                rhi::descriptor_type::storage_buffer
            );

            // 诊断：打印每个缓冲区的大小信息
            if (buffers[i] && buffers[i]->buffer) {
                print(MES::_inf, "<GPU_Dispatcher> [" + config.name +
                      "] buf[" + std::to_string(i) + "] sz=" +
                      std::to_string(buffers[i]->buffer->get_size()) +
                      " el=" + std::to_string(buffers[i]->element_count));
            }
        }

        // 调度计算着色器
        auto dispatch_result = dispatcher_->dispatch(dispatch_dims);

        if (!dispatch_result.success) {
            print(MES::_err, "<GPU_Dispatcher> 调度失败: " + dispatch_result.error_message);
            return result<void>::failure(
                network_error::gpu_error, "调度失败: " + dispatch_result.error_message);
        }

        return result<void>::success();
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

#define WIN32_LEAN_AND_MEAN
#include <iostream>
#include <vector>
#include <cmath>

#include "rhi/force_register_all.h"
#include "rhi/compute_shader.h"
#include "rhi/context.h"
#include "message/print.hpp"

int main() {
    print(MES::_inf, "<test_rhi_dx12> RHI DirectX12 最小计算着色器测试");

    int n = rhi::force_register_all();
    std::cout << "Registered " << n << " backend(s)" << std::endl;

    auto context = rhi::context_factory::create(rhi::backend_type::directx12);
    if (!context || !context->initialize()) {
        std::cerr << "DX12 上下文初始化失败" << std::endl;
        return 1;
    }

    auto device = context->get_device();
    if (!device) {
        std::cerr << "获取设备失败" << std::endl;
        return 1;
    }

    rhi::compute_shader_dispatcher dispatcher;
    if (!dispatcher.initialize(device)) {
        std::cerr << "调度器初始化失败" << std::endl;
        return 1;
    }

    const size_t count = 64;
    std::vector<float> a(count), b(count), out(count, 0.0f);
    for (size_t i = 0; i < count; ++i) {
        a[i] = static_cast<float>(i);
        b[i] = static_cast<float>(count - i);
    }

    auto buf_a = device->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_b = device->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);
    auto buf_out = device->create_staging_buffer(count * sizeof(float), rhi::buffer_type::storage, rhi::staging_direction::bidirectional);

    device->upload_buffer_to_gpu(buf_a.get(), a.data(), a.size() * sizeof(float));
    device->upload_buffer_to_gpu(buf_b.get(), b.data(), b.size() * sizeof(float));

    rhi::compute_shader_config config;
    config.shader_source = rhi::compute_add_template;
    config.entry_point = "main";
    config.local_size_x = 256;
    config.name = "minimal_add";
    config.push_constants = { static_cast<uint32_t>(count), 0, 0, 0 };

    if (!dispatcher.set_shader(config)) {
        std::cerr << "设置着色器失败" << std::endl;
        return 1;
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!dispatcher.create_and_bind_descriptor_set(bindings)) {
        std::cerr << "创建描述符集失败" << std::endl;
        return 1;
    }

    dispatcher.bind_buffer(0, &buf_a, rhi::descriptor_type::storage_buffer);
    dispatcher.bind_buffer(1, &buf_b, rhi::descriptor_type::storage_buffer);
    dispatcher.bind_buffer(2, &buf_out, rhi::descriptor_type::storage_buffer);

    auto result = dispatcher.dispatch_global(count);
    if (!result.success) {
        std::cerr << "调度失败: " << result.error_message << std::endl;
        return 1;
    }

    device->download_buffer_from_gpu(buf_out.get(), out.data(), out.size() * sizeof(float));

    bool ok = true;
    for (size_t i = 0; i < count; ++i) {
        float expected = a[i] + b[i];
        if (std::abs(out[i] - expected) > 1e-5f) {
            std::cerr << "Mismatch at " << i << ": " << out[i] << " vs " << expected << std::endl;
            ok = false;
            break;
        }
    }

    if (ok) {
        std::cout << "Minimal DX12 compute add test PASSED" << std::endl;
    } else {
        std::cout << "Minimal DX12 compute add test FAILED" << std::endl;
        return 1;
    }

    return 0;
}

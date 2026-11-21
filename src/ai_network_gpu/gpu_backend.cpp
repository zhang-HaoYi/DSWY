// gpu_backend.cpp - GPU 计算后端实现
// 实现 GPU 加速的神经网络计算
//
// 功能：
// - 矩阵乘法
// - 逐元素运算
// - 激活函数
// - 卷积运算
// - 性能基准测试

#include "AI/network/gpu/gpu_backend.h"
#include "rhi/buffer_pool.h"
#include "rhi/opengl/gl_buffer_pool.h"
#ifdef _WIN32
#include "rhi/directx12/dx12_staging_buffer.h"
#include "rhi/directx12/dx12_context.h"
#endif
#include <cstring>

// 调试开关：定义 MYLIB_GPU_DEBUG_SYNC 时，run_* 输出恢复每算子强制下载（旧行为），
// 便于断点调试与 GPU/CPU 数值对拍；默认关闭走惰性驻留（输出仅置 device_only）
#ifdef MYLIB_GPU_DEBUG_SYNC
#define GPU_SYNC_OUTPUT(buf) return download_from_gpu(buf)
#else
#define GPU_SYNC_OUTPUT(buf) do { (buf).state = residency::device_only; \
                                  return result<void>::success(); } while (0)
#endif

namespace AI {
namespace network {
namespace gpu {

// ========== gpu_backend 实现 ==========

result<void> gpu_backend::initialize(gpu_backend_type preferred) {
    if (m_initialized) {
        print(MES::_war, "<AI_GPU_Backend> GPU后端已初始化");
        return result<void>::success();
    }

    m_backend_type = select_backend(preferred);
    if (m_backend_type == gpu_backend_type::none) {
        print(MES::_err, "<AI_GPU_Backend> 没有可用的GPU后端");
        return result<void>::failure(
            network_error::gpu_unavailable, "没有可用的GPU后端");
    }

    m_context = create_context(m_backend_type);
    if (!m_context) {
        print(MES::_err, "<AI_GPU_Backend> 创建上下文失败");
        return result<void>::failure(
            network_error::gpu_error, "创建GPU上下文失败");
    }

    if (!m_context->initialize()) {
        print(MES::_err, "<AI_GPU_Backend> 上下文初始化失败");
        return result<void>::failure(
            network_error::gpu_error, "GPU上下文初始化失败");
    }

    m_device = m_context->get_device();
    if (!m_device) {
        print(MES::_err, "<AI_GPU_Backend> 创建设备失败");
        return result<void>::failure(
            network_error::gpu_error, "创建GPU设备失败");
    }

    m_dispatcher = std::make_unique<rhi::compute_shader_dispatcher>();
    if (!m_dispatcher->initialize(m_device)) {
        print(MES::_err, "<AI_GPU_Backend> 计算着色器调度器初始化失败");
        return result<void>::failure(
            network_error::gpu_error, "计算着色器调度器初始化失败");
    }

    update_device_info();

    // 创建 RHI 显存缓冲池：GL 后端已实现，其余后端暂无实现时保持 nullptr 回退直接创建
    if (m_backend_type == gpu_backend_type::opengl) {
        m_buffer_pool = std::make_shared<rhi::opengl::gl_buffer_pool>();
        // Task 10：本路径（deprecated gpu_backend，非批处理）走单算子同步模型——
        // 每次 submit_and_wait 后推进提交序号并全量退役，保持池复用（与 T14 行为一致）
        m_dispatcher->set_pool_linkage(
            [pool = m_buffer_pool]() { pool->advance_submit_seq(); },
            [pool = m_buffer_pool]() { pool->retire_until(pool->current_submit_seq()); },
            [pool = m_buffer_pool]() -> size_t {
                uint64_t seq = pool->current_submit_seq();
                if (seq > 0) return pool->retire_until(seq - 1);
                return 0;
            },
            // T7 P1-1：池纪元入描述符缓存完整键（GL 池不推进纪元，恒 0 零行为变化）
            [pool = m_buffer_pool]() -> uint64_t { return pool->generation(); });
    }
#ifdef _WIN32
    // DX12 后端：同样创建显存缓冲池并联动 dispatcher（与 GL 分支对称）。
    // 从 DX12 上下文取 ID3D12Device* 传给池；GPU 完成确认仍由 dispatcher 的
    // submit_and_wait（内部 wait_for_gpu）保证，retire 语义与 GL 一致。
    else if (m_backend_type == gpu_backend_type::directx12) {
        auto* dx12_ctx = dynamic_cast<rhi::directx12::dx12_context*>(m_context.get());
        if (dx12_ctx && dx12_ctx->get_dx12_device()) {
            m_buffer_pool = std::make_shared<rhi::directx12::dx12_buffer_pool>(
                dx12_ctx->get_dx12_device());
            m_dispatcher->set_pool_linkage(
                [pool = m_buffer_pool]() { pool->advance_submit_seq(); },
                [pool = m_buffer_pool]() { pool->retire_until(pool->current_submit_seq()); },
                [pool = m_buffer_pool]() -> size_t {
                    uint64_t seq = pool->current_submit_seq();
                    if (seq > 0) return pool->retire_until(seq - 1);
                    return 0;
                },
                // T7 P1-1：池纪元入描述符缓存完整键（DX12 物理驱逐后跨调度器防线）
                [pool = m_buffer_pool]() -> uint64_t { return pool->generation(); });
        } else {
            print(MES::_war, "<AI_GPU_Backend> DX12 上下文无可用设备，缓冲池未创建，回退直接创建");
        }
    }
#endif

    m_initialized = true;

    print(MES::_inf, "<AI_GPU_Backend> GPU后端初始化成功: " + backend_type_to_string(m_backend_type));
    return result<void>::success();
}

void gpu_backend::shutdown() {
    if (!m_initialized) return;

    // 清理着色器缓存
    m_shader_cache.clear();
    m_current_pipeline_key.clear();

    // 退役全部待回收缓冲后释放缓冲池（GL 上下文仍存活，可安全 glDeleteBuffers）
    if (m_buffer_pool) {
        m_buffer_pool->retire_until(~uint64_t{0});
        m_buffer_pool.reset();
    }

    m_dispatcher.reset();
    m_device.reset();
    m_context.reset();
    m_initialized = false;

    print(MES::_inf, "<AI_GPU_Backend> GPU后端已关闭");
}

gpu_buffer gpu_backend::create_buffer(size_t element_count) {
    gpu_buffer buf;
    buf.element_count = element_count;
    buf.host_data.resize(element_count, 0.0f);

    if (!m_initialized || !m_device) {
        print(MES::_err, "<AI_GPU_Backend> GPU后端未初始化");
        return buf;
    }

    // 优先走 RHI 缓冲池：复用池化显存，避免每次 dispatch 新建/释放
    if (m_buffer_pool) {
        // Task 10 批处理安全规则：批次录制期间，本批释放的缓冲（release_seq=当前提交
        // 序号）仍被「已录制未执行」的算子引用，不可退役复用（否则上传覆盖会破坏
        // 已录制算子的输入数据）。仅可退役更早批次确认完成的缓冲（序号-1 及以前）；
        // 批次录制外（seq=0）不做任何退役，批内复用彻底禁止。跨批次复用由批尾
        // retire_batch（end_batch_submit 内 retire_until(seq-1)）统一放行。
        uint64_t seq = m_buffer_pool->current_submit_seq();
        if (seq > 0) {
            m_buffer_pool->retire_until(seq - 1);
        }
        // T10.2（G3）：池只产出 rhi::buffer_handle（AI 类型已解耦）——本层把句柄
        // 适配回 gpu_buffer：buffer 取句柄底层对象，element_count/host_data 已在上面备好。
        // 语义不变：池在 OOM 时返回空句柄（告警由池打出），本路径同样返回空 buffer，
        // 不额外回退直接创建（与改前逐字一致）。
        rhi::buffer_handle handle = m_buffer_pool->acquire(buf.size_bytes());
        buf.buffer = std::move(handle.buffer);
        return buf;
    }

    // 回退：直接创建暂存缓冲（DX12 等未接入池的后端）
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

result<void> gpu_backend::upload_to_gpu(gpu_buffer& buf) {
    if (!buf.buffer || buf.host_data.empty()) {
        return result<void>::failure(
            network_error::invalid_argument, "上传缓冲区无效或为空");
    }

    if (!m_device->upload_buffer_to_gpu(
            buf.buffer.get(), buf.host_data.data(), buf.size_bytes())) {
        return result<void>::failure(
            network_error::gpu_error, "上传数据到GPU失败");
    }
    // 上传成功：两侧一致
    buf.state = residency::synced;
    return result<void>::success();
}

result<void> gpu_backend::ensure_resident(gpu_buffer& buf) {
    // 设备一致性：算子假定输入已在 GPU 侧。
    // 仅当 GPU 数据不存在，或 host 侧更新过（host_only）时触发一次上传
    if (!buf.buffer || buf.state == residency::host_only) {
        return upload_to_gpu(buf);
    }
    // synced / device_only：GPU 侧数据已是最新，无传输
    return result<void>::success();
}

result<void> gpu_backend::sync_to_host(gpu_buffer& buf) {
    // 惰性回读：仅当数据仅存在于 GPU 侧时下载一次
    if (!buf.buffer || buf.state != residency::device_only) {
        return result<void>::success();
    }
    return download_from_gpu(buf);
}

result<void> gpu_backend::download_from_gpu(gpu_buffer& buf) {
    if (!buf.buffer) {
        return result<void>::failure(
            network_error::invalid_argument, "下载缓冲区无效");
    }

    // D4 瘦身：host_data 可能已被清空（GPU 常驻缓存保存后 clear），
    // 空则先按 element_count 重填，下载后即恢复 CPU 镜像
    if (buf.host_data.empty() && buf.element_count > 0) {
        buf.host_data.resize(buf.element_count, 0.0f);
    }

    if (!m_device->download_buffer_from_gpu(
            buf.buffer.get(), buf.host_data.data(), buf.size_bytes())) {
        return result<void>::failure(
            network_error::gpu_error, "从GPU下载数据失败");
    }
    // 下载成功：两侧一致
    buf.state = residency::synced;
    return result<void>::success();
}

result<void> gpu_backend::run_matmul(int M, int N, int K,
               gpu_buffer& A, gpu_buffer& B, gpu_buffer& C) {
    if (!m_initialized) {
        return result<void>::failure(
            network_error::gpu_unavailable, "GPU后端未初始化");
    }

    // 惰性驻留：仅当输入 GPU 数据不存在或 host 更新过时才上传
    if (auto r = ensure_resident(A); !r.ok()) return r;
    if (auto r = ensure_resident(B); !r.ok()) return r;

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
        return result<void>::failure(
            network_error::gpu_error, "设置矩阵乘法着色器失败");
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<AI_GPU_Backend> 创建描述符集失败");
        return result<void>::failure(
            network_error::gpu_error, "矩阵乘法创建描述符集失败");
    }

    m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

    auto dispatch_result = m_dispatcher->dispatch_global(M, N, 1);
    if (!dispatch_result.success) {
        print(MES::_err, "<AI_GPU_Backend> 矩阵乘法调度失败: " + dispatch_result.error_message);
        return result<void>::failure(
            network_error::gpu_error, "矩阵乘法调度失败: " + dispatch_result.error_message);
    }

    // 惰性驻留：输出不自动回读，仅标记 GPU 侧有效（调试开关恢复旧行为）
    GPU_SYNC_OUTPUT(C);
}

result<void> gpu_backend::run_elementwise_add(size_t count, gpu_buffer& A, gpu_buffer& B, gpu_buffer& C) {
    if (!m_initialized) {
        return result<void>::failure(
            network_error::gpu_unavailable, "GPU后端未初始化");
    }

    // 惰性驻留：仅当输入 GPU 数据不存在或 host 更新过时才上传
    if (auto r = ensure_resident(A); !r.ok()) return r;
    if (auto r = ensure_resident(B); !r.ok()) return r;

    rhi::compute_shader_config config;
    config.shader_source = shaders::get_elementwise_add_shader(m_backend_type);
    config.entry_point = "main";
    config.local_size_x = 256;
    config.name = "elem_add";
    config.push_constants = { static_cast<uint32_t>(count), 0, 0, 0 };

    if (!m_dispatcher->set_shader(config)) {
        return result<void>::failure(
            network_error::gpu_error, "设置逐元素加法着色器失败");
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
        return result<void>::failure(
            network_error::gpu_error, "逐元素加法创建描述符集失败");
    }

    m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

    auto dispatch_result = m_dispatcher->dispatch_global(static_cast<uint32_t>(count), 1, 1);

    if (!dispatch_result.success) {
        return result<void>::failure(
            network_error::gpu_error, "逐元素加法调度失败: " + dispatch_result.error_message);
    }

    // 惰性驻留：输出不自动回读，仅标记 GPU 侧有效（调试开关恢复旧行为）
    GPU_SYNC_OUTPUT(C);
}

result<void> gpu_backend::run_elementwise_mul(size_t count, gpu_buffer& A, gpu_buffer& B, gpu_buffer& C) {
    if (!m_initialized) {
        return result<void>::failure(
            network_error::gpu_unavailable, "GPU后端未初始化");
    }

    // 惰性驻留：仅当输入 GPU 数据不存在或 host 更新过时才上传
    if (auto r = ensure_resident(A); !r.ok()) return r;
    if (auto r = ensure_resident(B); !r.ok()) return r;

    rhi::compute_shader_config config;
    config.shader_source = shaders::get_elementwise_mul_shader(m_backend_type);
    config.entry_point = "main";
    config.local_size_x = 256;
    config.name = "elem_mul";
    config.push_constants = { static_cast<uint32_t>(count), 0, 0, 0 };

    if (!m_dispatcher->set_shader(config)) {
        return result<void>::failure(
            network_error::gpu_error, "设置逐元素乘法着色器失败");
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
        return result<void>::failure(
            network_error::gpu_error, "逐元素乘法创建描述符集失败");
    }

    m_dispatcher->bind_buffer(0, &A.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(1, &B.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(2, &C.buffer, rhi::descriptor_type::storage_buffer);

    auto dispatch_result = m_dispatcher->dispatch_global(static_cast<uint32_t>(count), 1, 1);

    if (!dispatch_result.success) {
        return result<void>::failure(
            network_error::gpu_error, "逐元素乘法调度失败: " + dispatch_result.error_message);
    }

    // 惰性驻留：输出不自动回读，仅标记 GPU 侧有效（调试开关恢复旧行为）
    GPU_SYNC_OUTPUT(C);
}

result<void> gpu_backend::run_activation(size_t count, gpu_buffer& input, gpu_buffer& output, int act_type) {
    if (!m_initialized) {
        return result<void>::failure(
            network_error::gpu_unavailable, "GPU后端未初始化");
    }

    // 惰性驻留：仅当输入 GPU 数据不存在或 host 更新过时才上传
    if (auto r = ensure_resident(input); !r.ok()) return r;

    rhi::compute_shader_config config;
    config.shader_source = shaders::get_activation_shader_by_type(act_type, m_backend_type);
    config.entry_point = "main";
    config.local_size_x = 256;
    config.name = "activation";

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
        return result<void>::failure(
            network_error::gpu_error, "设置激活函数着色器失败");
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
        print(MES::_err, "<AI_GPU_Backend> 创建描述符集失败");
        return result<void>::failure(
            network_error::gpu_error, "激活函数创建描述符集失败");
    }

    m_dispatcher->bind_buffer(0, &input.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(1, &output.buffer, rhi::descriptor_type::storage_buffer);

    auto dispatch_result = m_dispatcher->dispatch_global(static_cast<uint32_t>(count), 1, 1);

    if (!dispatch_result.success) {
        print(MES::_err, "<AI_GPU_Backend> 激活函数调度失败: " + dispatch_result.error_message);
        return result<void>::failure(
            network_error::gpu_error, "激活函数调度失败: " + dispatch_result.error_message);
    }

    // 惰性驻留：输出不自动回读，仅标记 GPU 侧有效（调试开关恢复旧行为）
    GPU_SYNC_OUTPUT(output);
}

result<void> gpu_backend::run_conv2d(int batch, int in_channels, int out_channels,
               int height, int width, int kernel_size, int stride, int padding,
               gpu_buffer& input, gpu_buffer& weights, gpu_buffer& bias, gpu_buffer& output) {
    if (!m_initialized) {
        return result<void>::failure(
            network_error::gpu_unavailable, "GPU后端未初始化");
    }

    // 惰性驻留：仅当输入 GPU 数据不存在或 host 更新过时才上传
    if (auto r = ensure_resident(input); !r.ok()) return r;
    if (auto r = ensure_resident(weights); !r.ok()) return r;
    if (bias.buffer) {
        if (auto r = ensure_resident(bias); !r.ok()) return r;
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
        return result<void>::failure(
            network_error::gpu_error, "设置卷积着色器失败");
    }

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0},
        {3, rhi::descriptor_type::storage_buffer, 1, 0}
    };

    if (!m_dispatcher->create_and_bind_descriptor_set(bindings)) {
        return result<void>::failure(
            network_error::gpu_error, "卷积创建描述符集失败");
    }

    m_dispatcher->bind_buffer(0, &input.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(1, &weights.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(2, &bias.buffer, rhi::descriptor_type::storage_buffer);
    m_dispatcher->bind_buffer(3, &output.buffer, rhi::descriptor_type::storage_buffer);

    auto dispatch_result = m_dispatcher->dispatch_global(
        static_cast<uint32_t>(out_w),
        static_cast<uint32_t>(out_h),
        static_cast<uint32_t>(out_channels)
    );

    if (!dispatch_result.success) {
        return result<void>::failure(
            network_error::gpu_error, "卷积调度失败: " + dispatch_result.error_message);
    }

    // 惰性驻留：输出不自动回读，仅标记 GPU 侧有效（调试开关恢复旧行为）
    GPU_SYNC_OUTPUT(output);
}

float gpu_backend::benchmark_matmul(int size, int iterations) {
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

    auto start = std::chrono::high_resolution_clock::now();

    for (int i = 0; i < iterations; ++i) {
        auto upload_a = upload_to_gpu(A);
        auto upload_b = upload_to_gpu(B);
        if (!upload_a.ok() || !upload_b.ok()) {
            print(MES::_err, "<AI_GPU_Backend> 基准测试上传失败");
            return 0.0f;
        }

        auto dispatch_result = m_dispatcher->dispatch_global(size, size, 1);
        if (!dispatch_result.success) {
            print(MES::_err, "<AI_GPU_Backend> 基准测试调度失败: " + dispatch_result.error_message);
            return 0.0f;
        }

        if (auto r = download_from_gpu(C); !r.ok()) {
            print(MES::_err, "<AI_GPU_Backend> 基准测试下载失败");
            return 0.0f;
        }
    }

    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();

    return static_cast<float>(duration) / iterations / 1000.0f;
}

std::string gpu_backend::get_backend_summary() const {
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

// ========== 私有方法实现 ==========

gpu_backend_type gpu_backend::select_backend(gpu_backend_type preferred) {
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

bool gpu_backend::is_dx12_available() {
#ifdef _WIN32
    return rhi::backend_registry::instance().is_backend_registered(rhi::backend_type::directx12);
#else
    return false;
#endif
}

bool gpu_backend::is_opengl_available() {
    return rhi::backend_registry::instance().is_backend_registered(rhi::backend_type::opengl);
}

std::unique_ptr<rhi::context> gpu_backend::create_context(gpu_backend_type type) {
    switch (type) {
#ifdef _WIN32
        case gpu_backend_type::directx12:
            return rhi::context_factory::create(rhi::backend_type::directx12);
#endif
        case gpu_backend_type::opengl:
            return rhi::context_factory::create(rhi::backend_type::opengl);
        default:
            print(MES::_err, "<AI_GPU_Backend> 不支持的后端类型");
            return nullptr;
    }
}

void gpu_backend::update_device_info() {
    m_device_info.backend = m_backend_type;
    m_device_info.is_initialized = true;

    auto info = m_device->get_device_info();
    m_device_info.device_name = info.device_name;
    m_device_info.max_work_group_size = info.max_compute_work_group_size;
    m_device_info.vram_mb = static_cast<uint32_t>(info.dedicated_video_memory / (1024 * 1024));

    print(MES::_inf, "<AI_GPU_Backend> 设备信息: " + m_device_info.device_name);
}

std::string gpu_backend::backend_type_to_string(gpu_backend_type type) {
    switch (type) {
        case gpu_backend_type::directx12: return "DirectX12";
        case gpu_backend_type::opengl: return "OpenGL";
        case gpu_backend_type::vulkan: return "Vulkan";
        case gpu_backend_type::metal: return "Metal";
        default: return "None";
    }
}

// ========== gpu_compute_manager 实现 ==========

result<void> gpu_compute_manager::initialize(gpu_backend_type preferred) {
    auto res = m_backend.initialize(preferred);
    if (!res.ok()) {
        print(MES::_err, "<AI_GPU_Compute> GPU计算管理器初始化失败");
        return res;
    }

    m_initialized = true;
    print(MES::_inf, "<AI_GPU_Compute> GPU计算管理器初始化成功");
    return result<void>::success();
}

void gpu_compute_manager::shutdown() {
    m_backend.shutdown();
    m_initialized = false;
    print(MES::_inf, "<AI_GPU_Compute> GPU计算管理器已关闭");
}

std::string gpu_compute_manager::get_info() const {
    return m_backend.get_backend_summary();
}

float gpu_compute_manager::benchmark(int matmul_size, int iterations) {
    return m_backend.benchmark_matmul(matmul_size, iterations);
}

// ========== 着色器管线缓存实现 ==========

std::string gpu_backend::make_shader_cache_key(const std::string& name,
                                                 const std::vector<uint32_t>& push_constants) const {
    // 使用着色器名称作为主键（push_constants 通常不影响管线本身）
    return name;
}

result<void> gpu_backend::get_or_create_shader_pipeline(const std::string& cache_key,
                                                  const rhi::compute_shader_config& config,
                                                  const std::vector<rhi::descriptor_binding>& bindings) {
    // 检查缓存
    auto it = m_shader_cache.find(cache_key);
    if (it != m_shader_cache.end() && it->second.is_valid) {
        // 缓存命中，直接使用
        m_current_pipeline_key = cache_key;
        return result<void>::success();
    }

    // 缓存未命中，创建新管线
    print(MES::_log, "<AI_GPU_Backend> 编译着色器管线: " + cache_key);

    // 创建着色器
    auto shader = m_device->create_shader(config.shader_source, config.entry_point);
    if (!shader) {
        print(MES::_err, "<AI_GPU_Backend> 创建着色器失败: " + cache_key);
        return result<void>::failure(
            network_error::gpu_error, "创建着色器失败: " + cache_key);
    }

    // 创建管线布局
    auto layout = m_device->create_pipeline_layout();
    if (!layout) {
        print(MES::_err, "<AI_GPU_Backend> 创建管线布局失败: " + cache_key);
        return result<void>::failure(
            network_error::gpu_error, "创建管线布局失败: " + cache_key);
    }

    // 创建计算管线
    auto pipeline = m_device->create_compute_pipeline(shader.get(), layout.get());
    if (!pipeline) {
        print(MES::_err, "<AI_GPU_Backend> 创建计算管线失败: " + cache_key);
        return result<void>::failure(
            network_error::gpu_error, "创建计算管线失败: " + cache_key);
    }

    // 存入缓存
    shader_pipeline_cache_entry entry;
    entry.shader = std::move(shader);
    entry.layout = std::move(layout);
    entry.pipeline = std::move(pipeline);
    entry.bindings = bindings;
    entry.is_valid = true;

    m_shader_cache[cache_key] = std::move(entry);
    m_current_pipeline_key = cache_key;

    return result<void>::success();
}

result<void> gpu_backend::ensure_shader_pipeline_ready(const std::string& cache_key) {
    auto it = m_shader_cache.find(cache_key);
    if (it == m_shader_cache.end() || !it->second.is_valid) {
        print(MES::_err, "<AI_GPU_Backend> 着色器管线未就绪: " + cache_key);
        return result<void>::failure(
            network_error::gpu_error, "着色器管线未就绪: " + cache_key);
    }

    // 设置 dispatcher 使用缓存的管线
    m_dispatcher->get_pipeline() = std::move(it->second.pipeline);
    m_dispatcher->get_layout() = std::move(it->second.layout);

    // 将管线移回缓存（dispatcher 只是借用）
    it->second.pipeline = std::move(m_dispatcher->get_pipeline());
    it->second.layout = std::move(m_dispatcher->get_layout());

    m_current_pipeline_key = cache_key;
    return result<void>::success();
}

void gpu_backend::clear_shader_cache() {
    m_shader_cache.clear();
    m_current_pipeline_key.clear();
    print(MES::_inf, "<AI_GPU_Backend> 着色器缓存已清空");
}

}
}
}

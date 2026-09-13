// test_gpu_channel_slice.cpp - 通道区间拷贝算子 GPU/CPU 数值对拍测试
//
// 验证：
// - ChannelSlice(GPU) 与 CPU 切片结果一致（含 batch>1、偏移非零）
// - 【C1 硬化·确定性】目标缓冲预先填满毒值后调度：整缓冲逐元素断言，含 [0, dst_off) 必须为 0
//   （GPU 新分配缓冲内容未定义，若 shader 只写切片区间则该区残留毒值 → 立即失败）
//   **并额外多分配 64 个元素作"越界写检测窗口"**：[total, total+64) 必须仍为毒值，
//   以揭盖边界守卫写错方向（`gid >= total` 误写 `gid > total`）的 over-write（I1）
//   GL 与 DX12（原生 HLSL）各跑一次，保证两套 shader 都被确定性覆盖
// - backward 输出宽度 = 前向输入通道数（切片不达尾部时 ≠ src_off+count）
// - backward 未执行过前向 → 显式失败（I2 修复：不再静默退化为宽度 src_off+count）
// - 【部分写·确定性】copy_into_gpu（k_channel_slice_into_*）：在**两端都有保留区**的配置下，
//   区间内 = 源对应通道，区间外仍为毒值（目标缓冲原值），GL 与 DX12 各一项
// - 配置驱动合规（registry 注册）+ 设备=CPU 时静默回退
// - GPU 输入缺 4D shape 时（M1）：有 CPU 数据 → 降级 CPU 路径；无兜底数据 → 显式失败
// - DX12 后端：手写 HLSL 至少被编译并真实执行一次
//
// 编译：cmake --build build --config Release --target test_gpu_channel_slice

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/channel_slice_operator.h"
#include "AI/neural_network/gpu/shaders/channel_slice_shader.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <vector>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-6f;
// 毒值：与任何真实数据/零都不同，便于"未写入区残留脏值"一眼可辨
static constexpr float k_poison = 777.0f;
// 越界写（over-write）检测窗口：目标缓冲比实际元素数多出 k_pad 个元素（见
// check_shader_covers_whole_dst 注释）。与 test_gpu_elementwise_add.cpp 保持同一写法。
static constexpr size_t k_pad = 64;

// 两个后端各一套夹具（fixture 决定后端；ctx.initialize 已初始化时为 no-op）
class gpu_channel_slice_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_channel_slice_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 构造 [B, C, H, W] 序列化填充（值 = 线性索引，便于校验拷贝位置正确）
static Tensor make_seq(const std::vector<size_t>& shape) {
    Tensor t(shape);
    for (size_t i = 0; i < t.size(); ++i) t.data()[i] = static_cast<float>(i);
    return t;
}

// 分配一块同尺寸缓冲并写满毒值后释放（best-effort 污染：在启用缓冲池联动的路径——如训练循环——
// 算子随后的输出分配会复用这块脏存储）。注意：compute_context 直连路径不保证复用发生
// （实测用 pre-fix shader 反跑时算子输出仍落在干净存储上），因此"整缓冲覆盖"的确定性验证
// 由 shader_zerofills_unwritten_dst_channels 用例承担（该用例自己持有目标缓冲）。
static void poison_reusable_buffer(compute::compute_context& ctx, size_t elements) {
    gpu::GpuTensor scratch;
    if (!ctx.allocate_gpu_tensor(scratch, elements, LayoutKind::image)) return;
    scratch.set_host(std::vector<float>(elements, k_poison), LayoutKind::image);
    if (!ctx.upload_to_gpu(scratch)) return;
    gpu::GpuTensor probe = scratch.share_buffer();
    if (ctx.download_from_gpu(probe)) {
        size_t dirty = 0;
        for (float v : probe.host_data()) if (v == k_poison) ++dirty;
        std::cout << "[poison] 同尺寸缓冲 " << elements << " 元素，上传后毒值命中 " << dirty
                  << std::endl;
    }
    // scratch 析构 → 缓冲释放（可能回池 / 被驱动复用）
}

// 算子级 GPU/CPU 对拍（GL 与 DX12 用例共用）：
// 整缓冲逐元素比较 + [0, dst_off) 前缀必须为 0
static void check_operator_slice_matches_cpu(compute::compute_context& ctx,
                                             const std::vector<size_t>& src_shape,
                                             size_t src_off, size_t dst_off, size_t count,
                                             const char* tag) {
    operators::ChannelSliceOperator op;
    op.set_slice(src_off, dst_off, count);

    auto in = make_seq(src_shape);
    auto cpu_r = op.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());

    op.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.ok() || !gpu_r.value().has_gpu()) return;  // 失败已记录，避免后续越界

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& gpu_out = gt.host_data();

    DEBUG_EXPECT_EQ(gpu_out.size(), cpu_r.value().size());
    const size_t n = std::min(gpu_out.size(), cpu_r.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        max_diff = std::max(max_diff, std::fabs(gpu_out[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[" << tag << "] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // 未写入区 [0, dst_off) 逐元素必须为 0（CPU 期望此处为 0，整缓冲一致即已覆盖；
    // 这里再显式点名，便于失败时一眼定位到 C1 语义）
    const size_t B = src_shape[0], H = src_shape[2], W = src_shape[3];
    const size_t C_dst = dst_off + count, HW = H * W;
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < dst_off; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(gpu_out[(b * C_dst + c) * HW], 0.0f, k_diff_threshold);
        }
    }
}

// ── 用例 1：GPU 对拍（batch>1 + 双偏移）+ 手算位置锚定 ──
DEBUG_TEST_F(gpu_channel_slice_fixture, slice_gpu_vs_cpu_with_offset) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // src [2, 6, 2, 2] → 取 [src_off=2, count=3) 写入 dst [2, 4, 2, 2] 的 [dst_off=1, ...)
    // 输出 2*4*4 = 32 元素；先污染一块同尺寸缓冲，令算子输出大概率复用脏存储
    poison_reusable_buffer(ctx, 2 * 4 * 2 * 2);

    check_operator_slice_matches_cpu(ctx, {2, 6, 2, 2}, /*src_off=*/2, /*dst_off=*/1,
                                     /*count=*/3, "ChannelSlice offset");

    // 位置级锚定：CPU/GPU 对拍只能证明二者一致，若两边索引映射同时错则仍会通过；
    // 故按手算索引钉住语义（dst[b, 1+c, s] = src[b, 2+c, s]，c ∈ [0,3)，dst[b,0,s] = 0）
    operators::ChannelSliceOperator op;
    op.set_slice(2, 1, 3);
    op.set_compute_device(compute::compute_device::RHI);
    auto in = make_seq({2, 6, 2, 2});
    auto gpu_r = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok() || !gpu_r.value().has_gpu()) return;
    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& o = gt.host_data();

    DEBUG_EXPECT_FLOAT_EQ(o[0], 0.0f, k_diff_threshold);    // dst[b0,c0,s0] 未写入 → 0
    DEBUG_EXPECT_FLOAT_EQ(o[4], 8.0f, k_diff_threshold);    // dst[b0,c1,s0] ← src[b0,c2,s0]
    DEBUG_EXPECT_FLOAT_EQ(o[15], 19.0f, k_diff_threshold);  // dst[b0,c3,s3] ← src[b0,c4,s3]
    DEBUG_EXPECT_FLOAT_EQ(o[16], 0.0f, k_diff_threshold);   // dst[b1,c0,s0] 未写入 → 0
    DEBUG_EXPECT_FLOAT_EQ(o[20], 32.0f, k_diff_threshold);  // dst[b1,c1,s0] ← src[b1,c2,s0]
    DEBUG_EXPECT_FLOAT_EQ(o[31], 43.0f, k_diff_threshold);  // dst[b1,c3,s3] ← src[b1,c4,s3]
}

// ── C1 硬化（确定性）：目标缓冲由测试持有并预先填满毒值 ──
// 修复前 shader 只写 [dst_off, dst_off+count)，[0, dst_off) 会保留毒值 777 → 必失败；
// 修复后整缓冲被覆盖（切片区拷贝 + 其余写 0）→ 逐元素与 CPU 期望一致。
// 说明：与算子共用同一份 shader 源码与 push constant 契约，但目标缓冲由测试持有并预脏，
// 因此零断言是**确定性**的（算子自身的输出缓冲在算子内部新分配，调用方无法预置毒值，
// 故"预脏目标缓冲"这类断言只能在 shader 级做；算子级由 CPU/GPU 对拍 + 前缀逐元素断言覆盖）。
//
// 【目标缓冲额外 padding k_pad 个元素（I1 修复：补上"越界写"方向的盲区）】
// 只断言 [0, total) 对**越界写（over-write）**方向是盲的：本 shader 的边界守卫是
// `gid >= total`，若写成 `gid > total`，线程 gid == total 会去写 dst[total] —— 那恰好越过
// "恰好 total 个元素"的缓冲末尾；而 D3D12 会**丢弃**越界 UAV 写、GL 会把越界 SSBO 写
// **clamp** 掉，于是 [0, total) 上的全部断言（max_diff / 未写入区为 0）仍然全绿。
// 故把目标缓冲**分配为 total + k_pad 个元素**且全部预填毒值，而 push_constants 里的 total
// 仍是**真实的 total**（shader 只应写 [0, total)）：这样 dst[total] 落进 padding 区，从 API
// 视角看是合法写入（GL 用 glBindBufferBase 绑整块缓冲、DX12 的 UAV NumElements = 字节数/4），
// 越界写因此**可观测**。断言分两段：
//   ① [0, total)       ：逐元素与 CPU 期望一致（揭盖 under-write / 未写入区未清零）
//   ② [total, total+k_pad) ：逐元素必须**仍为毒值 k_poison**（揭盖 over-write）
// 与 test_gpu_elementwise_add.cpp 的 check_shader_covers_whole_buffer 保持同一写法。
static void check_shader_covers_whole_dst(compute::compute_context& ctx, const char* tag) {
    const size_t B = 2, C_src = 6, C_dst = 4, H = 2, W = 2, HW = H * W;
    const size_t src_off = 2, dst_off = 1, count = 3;
    const size_t src_elems = B * C_src * HW;
    const size_t total = B * C_dst * HW;  // 目标缓冲的真实元素数（线程数 = 此值）
    const size_t alloc = total + k_pad;   // 实际分配量（多出越界写检测窗口）

    auto in = make_seq({B, C_src, H, W});
    // CPU 期望：切片区拷贝，其余（含 [0, dst_off)）为 0
    std::vector<float> expect(total, 0.0f);
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < count; ++c) {
            for (size_t s = 0; s < HW; ++s) {
                expect[(b * C_dst + dst_off + c) * HW + s] =
                    in.data()[(b * C_src + src_off + c) * HW + s];
            }
        }
    }

    // 源缓冲（真实数据）与目标缓冲（毒值）
    gpu::GpuTensor src_g, dst_g;
    if (!ctx.allocate_gpu_tensor(src_g, src_elems, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    src_g.set_host(in.values(), LayoutKind::image);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(src_g));

    // 目标缓冲刻意多分配 k_pad 个元素：真实元素区 [0, total) + 越界写检测窗口 [total, total+k_pad)
    if (!ctx.allocate_gpu_tensor(dst_g, alloc, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    dst_g.set_host(std::vector<float>(alloc, k_poison), LayoutKind::image);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(dst_g));

    // 前提确认：调度前目标缓冲确实全是毒值（"确定性"的立足点，含 padding 窗口）
    {
        gpu::GpuTensor probe = dst_g.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(probe));
        size_t dirty = 0;
        for (float v : probe.host_data()) if (v == k_poison) ++dirty;
        std::cout << "[" << tag << "] 调度前毒值命中 " << dirty << "/" << alloc << "（含 padding "
                  << k_pad << "）" << std::endl;
        DEBUG_EXPECT_EQ(dirty, alloc);
    }

    // 直接以算子同源的 shader + push constant 契约调度（目标缓冲归测试所有 → 零断言确定有效）
    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_channel_slice_hlsl
        : gpu::shaders::k_channel_slice_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "channel_slice_direct";
    cfg.push_constants = {
        static_cast<uint32_t>(B), static_cast<uint32_t>(C_src),
        static_cast<uint32_t>(C_dst), static_cast<uint32_t>(HW),
        static_cast<uint32_t>(src_off), static_cast<uint32_t>(dst_off),
        static_cast<uint32_t>(count), static_cast<uint32_t>(total)
    };
    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
    DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
    disp->bind_buffer(0, &src_g.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &dst_g.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(total), 1, 1);
    DEBUG_EXPECT_TRUE(dr.success);

    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(dst_g));
    auto& got = dst_g.host_data();
    DEBUG_EXPECT_EQ(got.size(), alloc);
    float max_diff = 0.0f;
    const size_t n = std::min(got.size(), expect.size());
    for (size_t i = 0; i < n; ++i) {
        max_diff = std::max(max_diff, std::fabs(got[i] - expect[i]));
    }
    // ② 越界写检测窗口 [total, total+k_pad)：每一个元素都必须**仍是毒值**（揭盖 over-write）
    //    —— 守卫写成 `gid > total` 时线程 gid == total 会写 dst[total]，在此变红。
    size_t poison_pad = 0;
    for (size_t i = total; i < alloc; ++i) {
        if (got[i] == k_poison) ++poison_pad;
        DEBUG_EXPECT_FLOAT_EQ(got[i], k_poison, 0.0f);
    }
    std::cout << "[" << tag << "] max_diff=" << max_diff << "；越界写窗口 [" << total << "," << alloc
              << ") 保留毒值 " << poison_pad << "/" << k_pad << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    DEBUG_EXPECT_EQ(poison_pad, k_pad);
    DEBUG_EXPECT_FLOAT_EQ(got[total], k_poison, 0.0f);         // 首字节：`gid > total` 的误写靶点
    DEBUG_EXPECT_FLOAT_EQ(got[alloc - 1], k_poison, 0.0f);     // 尾字节（I1：原用例对 over-write 是盲的）
    // 未写入区逐元素为 0（若为毒值则直接暴露 C1）
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < dst_off; ++c) {
            DEBUG_EXPECT_FLOAT_EQ(got[(b * C_dst + c) * HW], 0.0f, k_diff_threshold);
        }
    }
}

// ── 用例 2a：OpenGL 后端 shader 整缓冲覆盖（确定性，见上方 helper 注释） ──
DEBUG_TEST_F(gpu_channel_slice_fixture, shader_zerofills_unwritten_dst_channels) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_shader_covers_whole_dst(ctx, "shader-level(GL)");
}

// ── 部分写（k_channel_slice_into_*）的确定性验证 ──
// 关键：dst_off > 0 **且** dst_off + count < C_dst（两端都有保留区）。
// 若退化为"区间外写 0"（即误用整缓冲覆盖 shader），区间外会变成 0 而不是毒值 777 → 必失败。
// 目标缓冲由测试持有并预置毒值，故断言是确定性的（不依赖分配器是否复用脏存储）。
static void check_copy_into_preserves_outside(compute::compute_context& ctx, const char* tag) {
    // 【已知覆盖局限·I1】此处**不宜**用"目标缓冲加 padding"法检测越界写：copy_into_gpu 内部
    // 用 `C_dst = dst.element_count() / (batch * hw)` 反推目标通道数（channel_slice_operator.cpp:257），
    // 一旦把 dst 缓冲加大，反推出的 C_dst 就错了，用例会变成无意义的。故本 helper 只覆盖
    // "保留区不被覆盖"（写入语义），不覆盖"越界写"方向（该方向由 check_shader_covers_whole_dst 覆盖）。
    const size_t B = 2, C_src = 6, C_dst = 6, H = 2, W = 2, HW = H * W;
    const size_t src_off = 2, dst_off = 1, count = 2;
    const size_t src_elems = B * C_src * HW;
    const size_t dst_elems = B * C_dst * HW;

    // 前置条件：两端都有保留区（否则测的是退化情形，验证不了"保留其余通道"）
    const size_t prefix = dst_off;                    // [0, dst_off)
    const size_t suffix = C_dst - (dst_off + count);  // [dst_off+count, C_dst)
    std::cout << "[" << tag << "] 配置：dst_off=" << dst_off << " count=" << count
              << " C_dst=" << C_dst << " → 保留区 前缀 " << prefix << " 通道 / 后缀 "
              << suffix << " 通道" << std::endl;
    DEBUG_EXPECT_GT(prefix, 0);
    DEBUG_EXPECT_GT(suffix, 0);

    auto src_cpu = make_seq({B, C_src, H, W});

    gpu::GpuTensor src_g, dst_g;
    if (!ctx.allocate_gpu_tensor(src_g, src_elems, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    src_g.set_host(src_cpu.values(), LayoutKind::image);
    src_g.set_shape({B, C_src, H, W});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(src_g));

    if (!ctx.allocate_gpu_tensor(dst_g, dst_elems, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    dst_g.set_host(std::vector<float>(dst_elems, k_poison), LayoutKind::image);
    dst_g.set_shape({B, C_dst, H, W});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(dst_g));

    // 前提确认：调度前目标缓冲确实全是毒值（"区间外保留原值"断言的立足点）
    {
        gpu::GpuTensor probe = dst_g.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(probe));
        size_t dirty = 0;
        for (float v : probe.host_data()) if (v == k_poison) ++dirty;
        std::cout << "[" << tag << "] copy_into 调度前毒值命中 " << dirty << "/" << dst_elems
                  << std::endl;
        DEBUG_EXPECT_EQ(dirty, dst_elems);
    }

    operators::ChannelSliceOperator op;
    op.set_compute_device(compute::compute_device::RHI);
    auto r = op.copy_into_gpu(src_g, dst_g, src_off, dst_off, count, B, HW);
    DEBUG_EXPECT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[" << tag << "] copy_into_gpu 失败: " << r.message() << std::endl;
        return;
    }

    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(dst_g));
    auto& got = dst_g.host_data();
    DEBUG_EXPECT_EQ(got.size(), dst_elems);
    if (got.size() != dst_elems) return;

    // 逐元素断言：区间内 = 源 [src_off, src_off+count)；区间外仍为毒值 777
    size_t n_in = 0, n_out = 0;
    float max_diff_in = 0.0f;
    size_t n_out_dirty = 0;
    for (size_t b = 0; b < B; ++b) {
        for (size_t c = 0; c < C_dst; ++c) {
            for (size_t s = 0; s < HW; ++s) {
                const size_t d = (b * C_dst + c) * HW + s;
                if (c >= dst_off && c < dst_off + count) {
                    const size_t src_c = src_off + (c - dst_off);
                    const float want = src_cpu.data()[(b * C_src + src_c) * HW + s];
                    max_diff_in = std::max(max_diff_in, std::fabs(got[d] - want));
                    DEBUG_EXPECT_FLOAT_EQ(got[d], want, k_diff_threshold);
                    ++n_in;
                } else {
                    // 保留区：必须还是毒值（若为 0 说明误用了整缓冲覆盖 shader）
                    if (got[d] == k_poison) ++n_out_dirty;
                    DEBUG_EXPECT_FLOAT_EQ(got[d], k_poison, k_diff_threshold);
                    ++n_out;
                }
            }
        }
    }
    std::cout << "[" << tag << "] 区间内写入 " << n_in << " 元素 max_diff=" << max_diff_in
              << "；区间外保留毒值 " << n_out_dirty << "/" << n_out << std::endl;
    DEBUG_EXPECT_EQ(n_in, B * count * HW);
    DEBUG_EXPECT_EQ(n_out_dirty, n_out);
}

// ── 用例 2b：部分写 shader（GL）──
DEBUG_TEST_F(gpu_channel_slice_fixture, copy_into_gpu_writes_region_only) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_copy_into_preserves_outside(ctx, "copy_into(GL)");
}

// ── 用例 3：backward 输出宽度 = 前向输入通道数（切片不达尾部的反例） ──
DEBUG_TEST_F(gpu_channel_slice_fixture, backward_cpu_gradient_width) {
    operators::ChannelSliceOperator op;
    op.set_slice(/*src_off=*/2, /*dst_off=*/1, /*count=*/3);

    // 前向输入 6 通道；切片 [2,5) 不达尾部（2+3=5 < 6）→ 梯度宽度必须是 6 而非 5
    auto in = make_seq({1, 6, 2, 2});
    auto fwd = op.forward(in);
    DEBUG_EXPECT_TRUE(fwd.ok());
    DEBUG_EXPECT_EQ(fwd.value().shape()[1], static_cast<size_t>(4));  // dst_off + count

    // 梯度（dst 布局 [1,4,2,2]）线性填充：ch1=4..7, ch2=8..11, ch3=12..15
    auto grad = make_seq({1, 4, 2, 2});
    auto bwd = op.backward(grad);
    DEBUG_EXPECT_TRUE(bwd.ok());
    DEBUG_EXPECT_EQ(bwd.value().shape()[1], static_cast<size_t>(6));  // 前向输入通道数
    DEBUG_EXPECT_EQ(bwd.value().size(), static_cast<size_t>(24));
    if (!bwd.ok()) return;
    auto& g = bwd.value();

    // 期望：[0,2) 与 [5,6) 为 0；[2,5) ← grad[1,4)
    DEBUG_EXPECT_FLOAT_EQ(g.data()[0], 0.0f, k_diff_threshold);    // ch0
    DEBUG_EXPECT_FLOAT_EQ(g.data()[7], 0.0f, k_diff_threshold);    // ch1 尾
    DEBUG_EXPECT_FLOAT_EQ(g.data()[8], 4.0f, k_diff_threshold);    // ch2 ← grad ch1 s0
    DEBUG_EXPECT_FLOAT_EQ(g.data()[11], 7.0f, k_diff_threshold);   // ch2 ← grad ch1 s3
    DEBUG_EXPECT_FLOAT_EQ(g.data()[12], 8.0f, k_diff_threshold);   // ch3 ← grad ch2 s0
    DEBUG_EXPECT_FLOAT_EQ(g.data()[16], 12.0f, k_diff_threshold);  // ch4 ← grad ch3 s0
    DEBUG_EXPECT_FLOAT_EQ(g.data()[19], 15.0f, k_diff_threshold);  // ch4 ← grad ch3 s3
    DEBUG_EXPECT_FLOAT_EQ(g.data()[20], 0.0f, k_diff_threshold);   // ch5（尾部未参与）必须为 0
    DEBUG_EXPECT_FLOAT_EQ(g.data()[23], 0.0f, k_diff_threshold);
}

// ── 用例 3b：backward 未执行前向 → 显式失败（I2：不再静默按 src_off+count 猜宽度） ──
DEBUG_TEST_F(gpu_channel_slice_fixture, backward_without_forward_fails) {
    // 切片不达源尾部（2+3=5 < 6）：旧行为会静默产出宽度 5 的梯度，而真实输入宽度是 6
    operators::ChannelSliceOperator op;
    op.set_slice(/*src_off=*/2, /*dst_off=*/1, /*count=*/3);

    auto grad = make_seq({1, 4, 2, 2});
    auto bwd = op.backward(grad);
    DEBUG_EXPECT_FALSE(bwd.ok());
    if (!bwd.ok()) {
        std::cout << "[backward 无前向] 显式失败: " << bwd.message() << std::endl;
    }

    // 正确用法：先跑前向（缓存输入通道数），backward 随即成功且宽度正确
    auto in = make_seq({1, 6, 2, 2});
    DEBUG_EXPECT_TRUE(op.forward(in).ok());
    auto bwd2 = op.backward(grad);
    DEBUG_EXPECT_TRUE(bwd2.ok());
    if (bwd2.ok()) {
        DEBUG_EXPECT_EQ(bwd2.value().shape()[1], static_cast<size_t>(6));
    }
}

// ── 用例 4：配置驱动合规（经 registry 注册）+ 设备=CPU 时静默回退 ──
DEBUG_TEST_F(gpu_channel_slice_fixture, slice_cpu_fallback) {
    // 注册生效："_channel_slice" 由 builtin_registry 经 OperatorRegistry 注册，可被 create 构造
    ensure_built_in_registered();
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("_channel_slice"));
    auto created = registry::OperatorRegistry::create("_channel_slice");
    DEBUG_EXPECT_TRUE(created.ok());
    if (created.ok()) {
        DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "_channel_slice");
    }

    operators::ChannelSliceOperator op;
    op.set_slice(0, 0, 2);
    op.set_compute_device(compute::compute_device::CPU);

    auto in = make_seq({1, 4, 2, 2});
    auto res = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
}

// ── 用例 5：DX12 后端（原生 HLSL 编译并真实执行；无 DX12 设备时安全跳过） ──
DEBUG_TEST_F(gpu_channel_slice_dx12_fixture, slice_gpu_hlsl_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    poison_reusable_buffer(ctx, 2 * 4 * 2 * 2);
    check_operator_slice_matches_cpu(ctx, {2, 6, 2, 2}, /*src_off=*/2, /*dst_off=*/1,
                                     /*count=*/3, "ChannelSlice offset(DX12)");
}

// ── 用例 6：DX12 后端 shader 整缓冲覆盖（原生 HLSL 的确定性 C1 守护） ──
DEBUG_TEST_F(gpu_channel_slice_dx12_fixture, shader_zerofills_unwritten_dst_channels_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_shader_covers_whole_dst(ctx, "shader-level(DX12)");
}

// ── 用例 6b：部分写 shader（DX12 原生 HLSL，与 GLSL 逐行语义一致的守护） ──
DEBUG_TEST_F(gpu_channel_slice_dx12_fixture, copy_into_gpu_writes_region_only_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_copy_into_preserves_outside(ctx, "copy_into(DX12)");
}

// ── 用例 7：GPU 输入缺 4D shape（M1：有 CPU 数据则降级 CPU 路径，而不是让前向失败） ──
DEBUG_TEST_F(gpu_channel_slice_fixture, gpu_input_without_shape_falls_back_to_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::ChannelSliceOperator op;
    op.set_slice(/*src_off=*/2, /*dst_off=*/1, /*count=*/3);
    op.set_compute_device(compute::compute_device::RHI);

    auto cpu_in = make_seq({1, 6, 2, 2});

    // 构造带 GPU 缓冲但**不携带 shape** 的输入（模拟无 shape 的 GPU 常驻链）
    gpu::GpuTensor raw;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(raw, cpu_in.size(), LayoutKind::image));
    raw.set_host(cpu_in.values(), LayoutKind::image);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(raw));
    DEBUG_EXPECT_FALSE(raw.has_shape());

    // 同时携带 CPU 数据 → 允许降级：必须返回 CPU 结果，而不是整体失败
    gpu::ComputeInput in;
    in.device = compute::compute_device::RHI;
    in.layout = LayoutKind::image;
    in.gpu = raw;      // 无 shape
    in.cpu = cpu_in;   // 降级依据
    auto res = op.forward_device(in);
    DEBUG_EXPECT_TRUE(res.ok());
    if (!res.ok()) return;
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());

    // 降级结果的形状与数值须与 CPU 前向一致（dst [1,4,2,2]）
    auto cpu_ref = op.forward(cpu_in);
    DEBUG_EXPECT_TRUE(cpu_ref.ok());
    if (!cpu_ref.ok()) return;
    DEBUG_EXPECT_EQ(res.value().cpu.shape().size(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(res.value().cpu.shape()[1], static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(res.value().cpu.size(), cpu_ref.value().size());
    float max_diff = 0.0f;
    const size_t n = std::min(res.value().cpu.size(), cpu_ref.value().size());
    for (size_t i = 0; i < n; ++i) {
        max_diff = std::max(max_diff,
                            std::fabs(res.value().cpu.data()[i] - cpu_ref.value().data()[i]));
    }
    std::cout << "[M1 fallback] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // 反面：只有 GPU 数据（无 CPU 兜底）时，缺 shape 必须显式失败而非静默使用未定义形状
    gpu::ComputeInput only_gpu;
    only_gpu.device = compute::compute_device::RHI;
    only_gpu.layout = LayoutKind::image;
    only_gpu.gpu = raw;
    auto bad = op.forward_device(only_gpu);
    DEBUG_EXPECT_FALSE(bad.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

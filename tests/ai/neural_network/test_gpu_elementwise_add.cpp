// test_gpu_elementwise_add.cpp - 逐元素相加（_elementwise_add）GPU/CPU 数值对拍测试
//
// 验证：
// - 【契约】CPU 输入（ComputeInput::from_cpu，has_gpu()==false）经 forward_multi_device
//   后**必须**产出 GPU 结果（has_gpu()==true）：本层自行分配+上传一次后跑 shader，
//   而不是回退 CPU。这是与 ConcatOperator 的"非全 GPU 则回退 CPU"刻意不同的叶子原语契约
//   （与姊妹原语 ChannelSliceOperator::forward_device 一致）
// - 【数值】GPU 结果与 CPU forward_multi 逐元素一致（max_diff < 1e-6），含 batch>1 形状
// - 【锚定】手算向量（含负数与零）钉住逐元素语义：CPU/GPU 对拍只能证明二者一致，
//   若两侧索引映射同时错（整体错位）仍会通过，故必须另设位置级期望值
// - 【NaN/inf 防护】a=[NaN,+inf,2,NaN] + b=[1,0,3,1] → [0,0,5,0]（GPU 与 CPU 同源）；
//   并断言静态助手 add_gpu(空, 空) 失败（不静默产出垃圾缓冲）
// - 【C1 硬化·确定性】毒值模式（见下方 check_shader_covers_whole_buffer 注释）：
//   GL 与 DX12（原生 HLSL）各跑一次，能同时揭盖"dispatch 静默未执行"、
//   "边界保护 off-by-one 漏写尾部（under-write）"与"边界守卫写错方向越界写
//   （over-write：目标缓冲多分配 64 元素，[n, n+64) 必须仍为毒值）"三类错误
// - 【I2】多输入算子的单输入设备入口是硬失败点：forward_device(单输入) 必须 !ok()
//   （不静默退化到 forward 的 sanitize(a)：形状对、值错、success、无日志），
//   提示改走 forward_multi_device
// - 【配置驱动合规 + 设备一致性契约】registry 注册 "_elementwise_add"，可由 create 构造且
//   type() 一致；设备=CPU 时输出 CPU 结果（has_cpu()==true / has_gpu()==false）；
//   **CPU 分支的对称语义**：输入只有 GPU 数据时本层自行下载一次后走 CPU 计算
//   （与 GPU 分支"缺 GPU 数据就自行上传一次"对称，照 ConcatOperator 的回退写法）；
//   两个源都没有数据的输入仍显式失败
// - 【DX12】手写 HLSL 至少被编译并真实执行（对拍 + 确定性毒值 + NaN 防护三项）
//
// 【为什么毒值模式是"确定性"的】
// GPU 存储缓冲**新分配时内容未定义**（GL glBufferData(..., nullptr, ...) 与 DX12
// DEFAULT-heap UAV 都不保证清零），而驱动会把刚刚释放的脏块直接复用。若某 shader 因
// dispatch 未执行 / 边界保护漏写尾部 / 索引写偏而没被写到的元素，残留值在"恰好为 0"时
// 会让断言侥幸变绿 —— 新分配缓冲事实上常常是 0。唯一可靠的守法是**测试自己持有目标缓冲 +
// 预置毒值 777 + 调度前先断言毒值命中数 == 元素总数 + 调度后逐元素与手算期望比较**：
// 这样每条断言都不依赖分配器是否复用脏存储，也不依赖新缓冲是否恰好为 0。
// 算子自身的输出缓冲由算子内部新分配、调用方无法预置毒值，故该模式只能在 shader 级做；
// 算子级由"CPU/GPU 对拍 + has_gpu 契约断言"覆盖。
//
// 编译：cmake --build build --config Release --target test_gpu_elementwise_add

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/elementwise_add_operator.h"
#include "AI/neural_network/gpu/shaders/elementwise_add_shader.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-6f;
// 毒值：与任何真实数据/零都不同，便于"未写入元素残留脏值"一眼可辨
static constexpr float k_poison = 777.0f;

// 两个后端各一套夹具（fixture 决定后端；ctx.initialize 已初始化时为 no-op）
class gpu_elementwise_add_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_elementwise_add_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 与 shader / 算子里 sanitize 同语义的期望值计算（非有限 → 0）
static float sanitize_ref(float v) {
    return (std::isnan(v) || std::isinf(v)) ? 0.0f : v;
}

// 确定性填充：a[i] = 0.5i - 1（含负数与恰好为 0 的元素）
static Tensor make_a(const std::vector<size_t>& shape) {
    Tensor t(shape);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = static_cast<float>(i) * 0.5f - 1.0f;
    }
    return t;
}

// 确定性填充：b[i] = 0.25i - 2（与 a 尺度不同，便于暴露"只加了 a 或只加了 b"之类的错）
static Tensor make_b(const std::vector<size_t>& shape) {
    Tensor t(shape);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = static_cast<float>(i) * 0.25f - 2.0f;
    }
    return t;
}

// 算子级 GPU/CPU 对拍（GL 与 DX12 用例共用）：
// 整缓冲逐元素比较 + 显式断言 CPU 输入经设备路径后落在 GPU（引导决策的直接断言）
static void check_operator_add_matches_cpu(compute::compute_context& ctx,
                                           const std::vector<size_t>& shape,
                                           const char* tag) {
    operators::ElementwiseAddOperator op;
    auto a = make_a(shape);
    auto b = make_b(shape);

    auto cpu_r = op.forward_multi({a, b});
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    op.set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> ins = {
        gpu::ComputeInput::from_cpu(a, LayoutKind::image),
        gpu::ComputeInput::from_cpu(b, LayoutKind::image)
    };
    auto gpu_r = op.forward_multi_device(ins);
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    // 【契约】from_cpu 输入（has_gpu()==false）也必须产出 GPU 结果：本层上传一次后跑 shader
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.ok() || !gpu_r.value().has_gpu()) return;  // 失败已记录，避免后续越界

    auto gt = gpu_r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));

    DEBUG_EXPECT_EQ(gt.host_data().size(), cpu_r.value().size());
    const size_t n = std::min(gt.host_data().size(), cpu_r.value().size());
    float max_diff = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        max_diff = std::max(max_diff, std::fabs(gt.host_data()[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[" << tag << "] 元素数=" << n << " max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// NaN/inf 防护（GL 与 DX12 用例共用）：非有限值置 0，CPU 与 GPU 同源同结果
static void check_nan_inf_guard(compute::compute_context& ctx, const char* tag) {
    const float nan_v = std::numeric_limits<float>::quiet_NaN();
    const float inf_v = std::numeric_limits<float>::infinity();

    Tensor a({1, 1, 4});
    Tensor b({1, 1, 4});
    a.data()[0] = nan_v;  b.data()[0] = 1.0f;   // NaN + 1  → 0
    a.data()[1] = inf_v;  b.data()[1] = 0.0f;   // inf + 0  → 0
    a.data()[2] = 2.0f;   b.data()[2] = 3.0f;   // 正常     → 5
    a.data()[3] = nan_v;  b.data()[3] = 1.0f;   // NaN + 1  → 0

    // 静态助手：空输入必须显式失败（否则会分配 0 元素缓冲并静默返回）
    auto bad = operators::ElementwiseAddOperator::add_gpu(gpu::GpuTensor(), gpu::GpuTensor());
    DEBUG_EXPECT_FALSE(bad.ok());

    // CPU 路径同源
    operators::ElementwiseAddOperator op;
    std::vector<Tensor> cpu_ins = {a, b};
    auto cpu_r = op.forward_multi(cpu_ins);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (cpu_r.ok()) {
        DEBUG_EXPECT_EQ(cpu_r.value().size(), static_cast<size_t>(4));
        if (cpu_r.value().size() == 4) {
            DEBUG_EXPECT_FLOAT_EQ(cpu_r.value().data()[0], 0.0f, k_diff_threshold);
            DEBUG_EXPECT_FLOAT_EQ(cpu_r.value().data()[1], 0.0f, k_diff_threshold);
            DEBUG_EXPECT_FLOAT_EQ(cpu_r.value().data()[2], 5.0f, k_diff_threshold);
            DEBUG_EXPECT_FLOAT_EQ(cpu_r.value().data()[3], 0.0f, k_diff_threshold);
        }
    }

    op.set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> ins = {
        gpu::ComputeInput::from_cpu(a, LayoutKind::image),
        gpu::ComputeInput::from_cpu(b, LayoutKind::image)
    };
    auto r = op.forward_multi_device(ins);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(r.value().has_gpu());
    if (!r.ok() || !r.value().has_gpu()) return;

    auto gt = r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    DEBUG_EXPECT_EQ(gt.host_data().size(), static_cast<size_t>(4));
    if (gt.host_data().size() != 4) return;
    std::cout << "[" << tag << "] NaN/inf 防护 out=" << gt.host_data()[0] << ","
              << gt.host_data()[1] << "," << gt.host_data()[2] << ","
              << gt.host_data()[3] << std::endl;
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[0], 0.0f, k_diff_threshold);  // NaN → 0
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[1], 0.0f, k_diff_threshold);  // inf → 0
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[2], 5.0f, k_diff_threshold);  // 2+3
    DEBUG_EXPECT_FLOAT_EQ(gt.host_data()[3], 0.0f, k_diff_threshold);  // NaN → 0
}

// ── C1 硬化（确定性）：目标缓冲由测试持有并预先填满毒值 ──
// 直接以与算子同源的 shader + push constant 契约调度；目标缓冲归测试所有，故断言确定有效。
// n=1000 刻意取非 256 倍数：4 组 × 256 = 1024 线程，尾部 24 个线程必须被边界保护挡下，
// 且元素 999 必须被写过 —— 这同时揭盖"dispatch 静默未执行"与"off-by-one 漏写尾部"。
//
// 【目标缓冲额外 padding k_pad 个元素（I1 修复：补上"越界写"方向的盲区）】
// 只断言 [0, n) 对**越界写（over-write）**方向是盲的：若边界守卫写错方向（把 `i >= n`
// 写成 `i > n`），线程 i == n 会去写 out[n] —— 那恰好越过"恰好 n 个元素"的缓冲末尾，
// 而 D3D12 会**丢弃**越界 UAV 写、GL 会把越界 SSBO 写 **clamp** 掉，于是 [0, n) 上的
// 全部断言（max_diff / 残留毒值 / got[0] / got[n-1]）仍然全绿 —— 原反例实验只证明了
// "漏写（under-write）"方向会红，没有覆盖这一方向。故把目标缓冲**分配为 n + k_pad 个元素**
// 且全部预填毒值，而 push_constants 里的 n 仍是**真实的 n**（shader 只应写 [0, n)）：
// 这样 out[n] 落在 padding 区，从 API 视角看是合法写入（GL 用 glBindBufferBase 绑整块缓冲、
// DX12 的 UAV NumElements = 缓冲字节数/4），越界写因此变得**可观测**。断言分两段：
//   ① [0, n)       ：逐元素等于手算期望、且无残留毒值（揭盖 under-write / 漏写尾部）
//   ② [n, n+k_pad) ：逐元素必须**仍为毒值 k_poison**（揭盖 over-write / 越界写）
// 于是 `i > n`（线程 1000 误写 out[1000]）与 `i >= n + k_pad`（越界写 [n, n+k_pad) 整段，
// 且 a/b 缓冲只有 n 个元素、读越界只会得到 0/脏值而不会是毒值）都会被 ② 抓住。
// 注：n 保持非 256 倍数（1000），故最后一线程组的尾部守卫仍被真实走到。
static constexpr size_t k_pad = 64;  // 越界写检测窗口（元素）；push_constants 仍传真实 n
static void check_shader_covers_whole_buffer(compute::compute_context& ctx, const char* tag) {
    const size_t n = 1000;
    const size_t alloc = n + k_pad;  // 目标缓冲实际分配量（比 n 多 k_pad 个元素）
    std::vector<size_t> shape = {n};

    auto a_cpu = make_a(shape);
    auto b_cpu = make_b(shape);

    // 手算期望（不经算子，独立复算）
    std::vector<float> expect(n);
    for (size_t i = 0; i < n; ++i) {
        expect[i] = sanitize_ref(a_cpu.data()[i] + b_cpu.data()[i]);
    }

    gpu::GpuTensor a_g, b_g, out_g;
    if (!ctx.allocate_gpu_tensor(a_g, n, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    a_g.set_host(a_cpu.values(), LayoutKind::image);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(a_g));

    if (!ctx.allocate_gpu_tensor(b_g, n, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    b_g.set_host(b_cpu.values(), LayoutKind::image);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(b_g));

    // 目标缓冲刻意多分配 k_pad 个元素：真实元素区 [0, n) + 越界写检测窗口 [n, n+k_pad)
    if (!ctx.allocate_gpu_tensor(out_g, alloc, LayoutKind::image)) {
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    out_g.set_host(std::vector<float>(alloc, k_poison), LayoutKind::image);
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(out_g));

    // 前提确认：调度前目标缓冲确实全是毒值（"确定性"的立足点，含 padding 窗口）
    {
        gpu::GpuTensor probe = out_g.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(probe));
        size_t dirty = 0;
        for (float v : probe.host_data()) {
            if (v == k_poison) ++dirty;
        }
        std::cout << "[" << tag << "] 调度前毒值命中 " << dirty << "/" << alloc << "（含 padding "
                  << k_pad << "）" << std::endl;
        DEBUG_EXPECT_EQ(dirty, alloc);
    }

    auto* disp = ctx.dispatcher();
    rhi::compute_shader_config cfg;
    cfg.shader_source = (ctx.backend() == rhi::backend_type::directx12)
        ? gpu::shaders::k_elementwise_add_hlsl
        : gpu::shaders::k_elementwise_add_glsl;
    cfg.entry_point = "main";
    cfg.local_size_x = 256;
    cfg.name = "elementwise_add_direct";
    cfg.push_constants = { static_cast<uint32_t>(n) };

    std::vector<rhi::descriptor_binding> bindings = {
        {0, rhi::descriptor_type::storage_buffer, 1, 0},
        {1, rhi::descriptor_type::storage_buffer, 1, 0},
        {2, rhi::descriptor_type::storage_buffer, 1, 0}
    };
    DEBUG_EXPECT_TRUE(disp->set_shader(cfg));
    DEBUG_EXPECT_TRUE(disp->create_and_bind_descriptor_set(bindings));
    disp->bind_buffer(0, &a_g.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(1, &b_g.buffer(), rhi::descriptor_type::storage_buffer);
    disp->bind_buffer(2, &out_g.buffer(), rhi::descriptor_type::storage_buffer);

    auto dr = disp->dispatch_global(static_cast<uint32_t>(n), 1, 1);
    DEBUG_EXPECT_TRUE(dr.success);

    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(out_g));
    auto& got = out_g.host_data();
    DEBUG_EXPECT_EQ(got.size(), alloc);
    if (got.size() != alloc) return;

    // ① 真实元素区 [0, n)：逐元素与手算期望一致且无残留毒值（揭盖 under-write）
    float max_diff = 0.0f;
    size_t poison_left = 0;
    for (size_t i = 0; i < n; ++i) {
        max_diff = std::max(max_diff, std::fabs(got[i] - expect[i]));
        if (got[i] == k_poison) ++poison_left;
    }
    // ② 越界写检测窗口 [n, n+k_pad)：每一个元素都必须**仍是毒值**（揭盖 over-write）
    //    —— 守卫写成 `i > n` 时线程 i == n 会写 out[n]；写成 `i >= n + k_pad` 时
    //    [n, n+k_pad) 整段被写（且 a/b 缓冲只有 n 个元素，读越界得不到毒值）。两者都在此变红。
    size_t poison_pad = 0;
    for (size_t i = n; i < alloc; ++i) {
        if (got[i] == k_poison) ++poison_pad;
        DEBUG_EXPECT_FLOAT_EQ(got[i], k_poison, 0.0f);
    }
    std::cout << "[" << tag << "] 逐元素 max_diff=" << max_diff << "，[0,n) 残留毒值 "
              << poison_left << "/" << n << "；越界写窗口 [" << n << "," << alloc << ") 保留毒值 "
              << poison_pad << "/" << k_pad << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
    // 每个真实元素都必须被写过（残留毒值即"没写"）
    DEBUG_EXPECT_EQ(poison_left, static_cast<size_t>(0));
    // 越界写窗口必须一字未动（I1：原用例对 over-write 是盲的）
    DEBUG_EXPECT_EQ(poison_pad, k_pad);
    DEBUG_EXPECT_FLOAT_EQ(got[n], k_poison, 0.0f);          // 首字节：`i > n` 的误写靶点
    DEBUG_EXPECT_FLOAT_EQ(got[alloc - 1], k_poison, 0.0f);  // 尾字节：整段越界写的靶点
    // 尾部元素单独点名：边界保护 off-by-one 只会漏掉尾部，逐元素循环失败时不便定位
    DEBUG_EXPECT_FLOAT_EQ(got[n - 1], expect[n - 1], k_diff_threshold);
    DEBUG_EXPECT_FLOAT_EQ(got[0], expect[0], k_diff_threshold);
}

// ── 用例 1：GPU 对拍（batch>1，GL） ──
DEBUG_TEST_F(gpu_elementwise_add_fixture, add_gpu_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_operator_add_matches_cpu(ctx, {2, 3, 4, 4}, "ElementwiseAdd(GL)");
}

// ── 用例 2：手算位置锚定（GL） ──
DEBUG_TEST_F(gpu_elementwise_add_fixture, add_manual_anchor_indices) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // 已知向量（含负数与零）：期望值手算后逐索引断言，防止"两侧索引映射同时错而仍对拍通过"
    Tensor a({6});
    Tensor b({6});
    const float av[6] = { 1.0f, -2.0f, 0.0f, 3.5f, -4.0f, 2.0f };
    const float bv[6] = { -1.0f, 5.0f, 0.0f, -3.5f, 1.0f, -2.0f };
    for (size_t i = 0; i < 6; ++i) {
        a.data()[i] = av[i];
        b.data()[i] = bv[i];
    }

    operators::ElementwiseAddOperator op;
    op.set_compute_device(compute::compute_device::RHI);
    std::vector<gpu::ComputeInput> ins = {
        gpu::ComputeInput::from_cpu(a, LayoutKind::image),
        gpu::ComputeInput::from_cpu(b, LayoutKind::image)
    };
    auto r = op.forward_multi_device(ins);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(r.value().has_gpu());
    if (!r.ok() || !r.value().has_gpu()) return;

    auto gt = r.value().gpu.share_buffer();
    DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
    auto& o = gt.host_data();
    DEBUG_EXPECT_EQ(o.size(), static_cast<size_t>(6));
    if (o.size() != 6) return;

    DEBUG_EXPECT_FLOAT_EQ(o[0], 0.0f, k_diff_threshold);    // 1 + (-1)
    DEBUG_EXPECT_FLOAT_EQ(o[1], 3.0f, k_diff_threshold);    // -2 + 5
    DEBUG_EXPECT_FLOAT_EQ(o[2], 0.0f, k_diff_threshold);    // 0 + 0
    DEBUG_EXPECT_FLOAT_EQ(o[3], 0.0f, k_diff_threshold);    // 3.5 + (-3.5)
    DEBUG_EXPECT_FLOAT_EQ(o[4], -3.0f, k_diff_threshold);   // -4 + 1
    DEBUG_EXPECT_FLOAT_EQ(o[5], 0.0f, k_diff_threshold);    // 2 + (-2)
}

// ── 用例 3：NaN/inf 防护（GL） ──
DEBUG_TEST_F(gpu_elementwise_add_fixture, add_nan_inf_guard) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_nan_inf_guard(ctx, "GL");
}

// ── 用例 4：shader 整缓冲覆盖（确定性毒值模式，GL） ──
DEBUG_TEST_F(gpu_elementwise_add_fixture, shader_covers_whole_buffer) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_shader_covers_whole_buffer(ctx, "shader-level(GL)");
}

// ── 用例 5：纯 CPU 契约与梯度（无需 GPU） ──
DEBUG_TEST_F(gpu_elementwise_add_fixture, add_cpu_contract_and_gradients) {
    const float nan_v = std::numeric_limits<float>::quiet_NaN();
    const float inf_v = std::numeric_limits<float>::infinity();

    operators::ElementwiseAddOperator op;

    // 单输入 forward 退化为逐元素 sanitize（保持 OperatorBase 契约可用）
    Tensor x({4});
    x.data()[0] = nan_v;
    x.data()[1] = inf_v;
    x.data()[2] = -3.0f;
    x.data()[3] = 0.0f;
    auto f = op.forward(x);
    DEBUG_EXPECT_TRUE(f.ok());
    if (f.ok()) {
        DEBUG_EXPECT_EQ(f.value().size(), static_cast<size_t>(4));
        DEBUG_EXPECT_FLOAT_EQ(f.value().data()[0], 0.0f, k_diff_threshold);
        DEBUG_EXPECT_FLOAT_EQ(f.value().data()[1], 0.0f, k_diff_threshold);
        DEBUG_EXPECT_FLOAT_EQ(f.value().data()[2], -3.0f, k_diff_threshold);
        DEBUG_EXPECT_FLOAT_EQ(f.value().data()[3], 0.0f, k_diff_threshold);
    }

    // 输入个数非法 / 元素数不一致 → 显式失败（不静默按第一个输入算）
    auto only_one = op.forward_multi({x});
    DEBUG_EXPECT_FALSE(only_one.ok());
    Tensor y({5});
    auto mismatch = op.forward_multi({x, y});
    DEBUG_EXPECT_FALSE(mismatch.ok());

    // add 对任一支路的偏导均为 1：grad_output 原样传回，且两条支路各得一份
    Tensor grad({4});
    for (size_t i = 0; i < grad.size(); ++i) grad.data()[i] = static_cast<float>(i) + 0.5f;
    auto b1 = op.backward(grad);
    DEBUG_EXPECT_TRUE(b1.ok());
    if (b1.ok()) {
        DEBUG_EXPECT_EQ(b1.value().size(), static_cast<size_t>(4));
        for (size_t i = 0; i < 4; ++i) {
            DEBUG_EXPECT_FLOAT_EQ(b1.value().data()[i], grad.data()[i], k_diff_threshold);
        }
    }
    auto b2 = op.backward_multi(grad);
    DEBUG_EXPECT_TRUE(b2.ok());
    if (b2.ok()) {
        DEBUG_EXPECT_EQ(b2.value().size(), static_cast<size_t>(2));
        if (b2.value().size() == 2) {
            for (size_t i = 0; i < 4; ++i) {
                DEBUG_EXPECT_FLOAT_EQ(b2.value()[0].data()[i], grad.data()[i], k_diff_threshold);
                DEBUG_EXPECT_FLOAT_EQ(b2.value()[1].data()[i], grad.data()[i], k_diff_threshold);
            }
        }
    }
}

// ── 用例 5b：单输入的设备入口必须硬失败（I2：不得静默退化为 sanitize(a)） ──
// ElementwiseAddOperator 是**多输入算子**（恰好 2 个输入）。若只 override forward_multi_device
// 而不 override 单输入的 forward_device，OperatorBase 的默认实现会把单输入退化为
// forward(in.cpu) —— 而本算子的单输入 forward 语义是"逐元素 sanitize"，于是产出
// **形状对、值错、success、无日志**的结果，把路由失误变成难查的错值。
// 该用例只看"是否显式失败"这一契约，不依赖 GPU 上下文，故不设 ctx.available() 跳过保护。
DEBUG_TEST_F(gpu_elementwise_add_fixture, single_input_device_entry_fails) {
    operators::ElementwiseAddOperator op;
    op.set_compute_device(compute::compute_device::RHI);  // 即便设备=RHI：契约校验先于一切

    Tensor t({4});
    for (size_t i = 0; i < t.size(); ++i) t.data()[i] = static_cast<float>(i) + 0.25f;

    // 单输入设备入口 → 必须失败（而不是静默返回 sanitize(a)）
    auto single = op.forward_device(gpu::ComputeInput::from_cpu(t, LayoutKind::image));
    DEBUG_EXPECT_FALSE(single.ok());
    if (!single.ok()) {
        std::cout << "[ElementwiseAdd 单输入设备入口] 显式失败: " << single.message() << std::endl;
    }

    // 对照：同样的数据经多输入设备入口（恰好 2 个输入）即可正常产出
    std::vector<gpu::ComputeInput> two = {
        gpu::ComputeInput::from_cpu(t, LayoutKind::image),
        gpu::ComputeInput::from_cpu(t, LayoutKind::image)
    };
    auto pair = op.forward_multi_device(two);
    DEBUG_EXPECT_TRUE(pair.ok());
    if (pair.ok()) {
        DEBUG_EXPECT_TRUE(pair.value().has_cpu() || pair.value().has_gpu());
    }
}

// ── 用例 6：配置驱动合规（registry 注册）+ 设备=CPU 时的 CPU 分支语义 ──
// 前半段只走 registry 与 device=CPU 的 CPU 分支（不触碰 GPU），故不需要 ctx.available() 跳过保护：
// ctx 不可用时 want_gpu 恒为 false，那些断言依旧成立（照 channel_slice 的 slice_cpu_fallback）。
// 后半段的"输入只有 GPU 数据"对称语义用例需要一个可用的 GPU 上下文 → 单独加跳过保护。
DEBUG_TEST_F(gpu_elementwise_add_fixture, add_registry_and_cpu_fallback) {
    ensure_built_in_registered();
    DEBUG_EXPECT_TRUE(registry::OperatorRegistry::is_registered("_elementwise_add"));
    auto created = registry::OperatorRegistry::create("_elementwise_add");
    DEBUG_EXPECT_TRUE(created.ok());
    if (created.ok()) {
        DEBUG_EXPECT_STREQ(created.value()->type().c_str(), "_elementwise_add");
        DEBUG_EXPECT_TRUE(created.value()->supports_gpu());
    }

    operators::ElementwiseAddOperator op;
    op.set_compute_device(compute::compute_device::CPU);

    auto a = make_a({1, 4, 2, 2});
    auto b = make_b({1, 4, 2, 2});
    std::vector<gpu::ComputeInput> ins = {
        gpu::ComputeInput::from_cpu(a, LayoutKind::image),
        gpu::ComputeInput::from_cpu(b, LayoutKind::image)
    };
    auto res = op.forward_multi_device(ins);
    DEBUG_EXPECT_TRUE(res.ok());
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
    if (!res.ok()) return;

    // 回退结果与 CPU forward_multi 逐元素一致
    auto cpu_ref = op.forward_multi({a, b});
    DEBUG_EXPECT_TRUE(cpu_ref.ok());
    if (!cpu_ref.ok()) return;
    DEBUG_EXPECT_EQ(res.value().cpu.size(), cpu_ref.value().size());
    float max_diff = 0.0f;
    const size_t n = std::min(res.value().cpu.size(), cpu_ref.value().size());
    for (size_t i = 0; i < n; ++i) {
        max_diff = std::max(max_diff, std::fabs(res.value().cpu.data()[i] - cpu_ref.value().data()[i]));
    }
    std::cout << "[ElementwiseAdd CPU 回退] max_diff=" << max_diff << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);

    // 反面：输入既无 CPU 数据也无 GPU 缓冲 → 显式失败（不静默产出结果）
    std::vector<gpu::ComputeInput> no_data(2);
    no_data[0].layout = LayoutKind::image;
    no_data[1].layout = LayoutKind::image;
    auto bad = op.forward_multi_device(no_data);
    DEBUG_EXPECT_FALSE(bad.ok());
    if (!bad.ok()) {
        std::cout << "[ElementwiseAdd 两个源都无数据] 显式失败: " << bad.message() << std::endl;
    }

    // 反面：输入个数非法 → 显式失败（在设备路径入口即拦下）
    std::vector<gpu::ComputeInput> one = { gpu::ComputeInput::from_cpu(a, LayoutKind::image) };
    DEBUG_EXPECT_FALSE(op.forward_multi_device(one).ok());

    // ── 对称语义：device=CPU 且输入**只有 GPU 数据** → 本层自行下载一次后走 CPU 计算 ──
    // （"cpu 同理"：与 GPU 分支"缺 GPU 数据就自行上传一次"对称；缺 CPU 数据不再直接失败）
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用，无法构造仅有 GPU 数据的输入" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    gpu::GpuTensor ga, gb;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(ga, a.size(), LayoutKind::image));
    ga.set_host(a.values(), LayoutKind::image);
    ga.set_shape({1, 4, 2, 2});  // 携带形状 → 走"按形状重建张量"分支
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(ga));
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gb, b.size(), LayoutKind::image));
    gb.set_host(b.values(), LayoutKind::image);  // 不设形状 → 走"退化为元素数一维"分支
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gb));
    DEBUG_EXPECT_FALSE(gb.has_shape());

    std::vector<gpu::ComputeInput> gpu_only = {
        gpu::ComputeInput::from_gpu(ga, LayoutKind::image),
        gpu::ComputeInput::from_gpu(gb, LayoutKind::image)
    };
    DEBUG_EXPECT_TRUE(gpu_only[0].has_gpu());
    DEBUG_EXPECT_FALSE(gpu_only[0].has_cpu());
    auto dl = op.forward_multi_device(gpu_only);  // op 的设备仍为 CPU
    DEBUG_EXPECT_TRUE(dl.ok());
    DEBUG_EXPECT_TRUE(dl.value().has_cpu());
    DEBUG_EXPECT_FALSE(dl.value().has_gpu());
    if (!dl.ok()) return;
    DEBUG_EXPECT_EQ(dl.value().cpu.size(), cpu_ref.value().size());
    float dl_diff = 0.0f;
    const size_t m = std::min(dl.value().cpu.size(), cpu_ref.value().size());
    for (size_t i = 0; i < m; ++i) {
        dl_diff = std::max(dl_diff,
                           std::fabs(dl.value().cpu.data()[i] - cpu_ref.value().data()[i]));
    }
    std::cout << "[ElementwiseAdd CPU 分支下载 GPU 输入] max_diff=" << dl_diff << std::endl;
    DEBUG_EXPECT_TRUE(dl_diff < k_diff_threshold);
}

// ── 用例 7：DX12 后端算子级对拍（原生 HLSL 编译并真实执行） ──
DEBUG_TEST_F(gpu_elementwise_add_dx12_fixture, add_gpu_hlsl_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_operator_add_matches_cpu(ctx, {2, 3, 4, 4}, "ElementwiseAdd offset(DX12)");
}

// ── 用例 8：DX12 shader 整缓冲覆盖（原生 HLSL 的确定性守护） ──
DEBUG_TEST_F(gpu_elementwise_add_dx12_fixture, shader_covers_whole_buffer_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_shader_covers_whole_buffer(ctx, "shader-level(DX12)");
}

// ── 用例 9：DX12 NaN/inf 防护（HLSL 与 GLSL 语义一致性守护） ──
DEBUG_TEST_F(gpu_elementwise_add_dx12_fixture, add_nan_inf_guard_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    check_nan_inf_guard(ctx, "DX12");
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

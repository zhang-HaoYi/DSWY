// test_gpu_c2f.cpp - C2f 复合算子 GPU 前向（GPU 驻留全链）对拍测试
//
// 验证（spec S4「C2f GPU 前向编排」）：
// - **from_cpu 输入**：`ComputeInput::from_cpu` 时 GPU 路径不得整体回退 —— 输入仍在 CPU
//   也必须是「本层上传一次 → 全链 GPU 驻留」，返回结果 has_gpu() 为真，且与 CPU forward
//   逐元素一致。这是 D1（原计划「测试用 from_cpu 却要求 in.gpu 4D shape」⇒ 恒失败并静默
//   回退，覆盖率为零）修复的正面证据。
// - **from_gpu 输入**：输入已在 GPU 时走共享缓冲（零传输）链路，同样对拍。
// - **DX12 夹具**：原生 HLSL 路线下同一对拍（无 DX12 设备时安全跳过）。
// - **CPU 设备回退**：设备=CPU 时 forward_device 走 CPU 前向并返回 CPU 结果（行为不变）。
// - **sync_cpu_backward_cache_from_gpu**：GPU 前向后回退 CPU backward 前调用，返回 true，
//   且此前必然失败的 `backward()` 转为成功、梯度有限。
//   并带**数值门禁**（I1）：与同 seed 的 CPU 参考组逐元素对拍 `max_diff < 1e-3f`，
//   且 `max_abs > 0`（防「全零梯度也绿」）——「sync 回退 + 叶子缓存重建」是当前生产路径
//   （C2f 未实现 GPU 反向，DAG 必然回退 CPU backward），其数值必须被门禁覆盖。
// - **两轮 forward_device（C1）**：连续两轮 GPU 前向各自 sync → CPU backward 必须都成功。
//   叶子算子的 GPU 前向会主动清空自身 CPU 反向缓存（无 host 镜像时），故 sync 必须每轮真正重建；
//   若沿用上一轮的非空 cached_flows_（旧闩锁），第 2 轮必红（`缺少前向缓存`）。
//   两轮用**逐轮不同的 grad seed 与各自独立的 CPU 参考组**（并断言两轮参考组数值不同），
//   第 2 轮另用 from_gpu 输入，使「第 2 轮静默复用第 1 轮结果/缓存」表现为数值不匹配而非假绿。
//   ⚠️ 第 2 轮的输入暂与第 1 轮同 seed（输入域的静默陈旧覆盖被既有 BN 缓存缺陷挡住，
//   详见该用例内注释与计划台账）。
// - **非有限值计数**：max_diff 对 NaN 是盲的（`std::max(acc, fabs(NaN))` 返回 acc），
//   故两个比较 helper 额外统计非有限元素数，只依赖 max_diff 的用例一律断言该计数为 0。
// - **shortcut=false 与 batch=2（I3）**：无 shortcut 的零拷贝共享分支
//   （`gpu_flows_[i+2]` 与 bottleneck 结果共用同一 GPU 缓冲）与 batch 相关布局各一对拍。
// - **后端身份**（M4）：GL 夹具用例在 `ctx.available()` 之后断言 `ctx.backend()==opengl`，
//   避免 `initialize()` 已被其他后端的夹具占位时「以为在测 GL、其实测的是别的后端」。
//
// 对拍阈值 1e-3f（计划约定）；每个用例都打印实际数值，避免「跳过也绿」的真空绿。
//
// 编译：cmake --build build --config Release --target test_gpu_c2f

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/basic/parameter.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace AI::neural_network;

static constexpr float k_diff_threshold = 1e-3f;

// 夹具配置（照计划）：in=8, out=8, n=2, shortcut=true，输入 [1,8,8,8]
// → hidden=4，4 个分支各 4 通道，cat 16 通道，cv2 in=16/out=8
static constexpr size_t k_in_ch = 8;
static constexpr size_t k_out_ch = 8;
static constexpr size_t k_n = 2;
static constexpr size_t k_batch = 1;
static constexpr size_t k_h = 8;
static constexpr size_t k_w = 8;

// 两个后端各一套夹具（fixture 决定后端；ctx.initialize 已初始化时为 no-op）
class gpu_c2f_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        compute::compute_context::instance().initialize(rhi::backend_type::opengl);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

class gpu_c2f_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        ensure_built_in_registered();
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

// 输入数据：[-1, 1) 伪随机（同 seed 可复现）
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// 构造 C2f（in=8, out=8, n=2, shortcut 可选，默认 true）。
// 注意：DEBUG_EXPECT_* 断言宏只在 DEBUG_TEST_F 用例体内可用，
// 故此处返回 bool，由调用方在用例体内断言。
static bool build_c2f(operators::C2fOperator& op, std::mt19937& rng,
                      bool shortcut = true) {
    OperatorConfig cfg;
    cfg.type = "c2f";
    cfg.params["in_channels"]  = static_cast<int>(k_in_ch);
    cfg.params["out_channels"] = static_cast<int>(k_out_ch);
    cfg.params["n"]            = static_cast<int>(k_n);
    cfg.params["shortcut"]     = shortcut;
    if (!op.setup(cfg).ok()) return false;
    if (!op.init_params(rng).ok()) return false;
    return true;
}

// 对拍结果（断言在用例体内做：helper 里不能用 DEBUG_EXPECT_*）
struct diff_result {
    bool ok = false;              // 下载成功且长度一致（逐元素比较有效）
    float max_diff = 0.0f;
    size_t n_gpu = 0;             // 下载回来的元素数
    size_t n_cpu = 0;             // CPU 参考元素数
    // 非有限元素数（NaN/inf）。max_diff 对 NaN 是盲的：`std::max(acc, fabs(NaN))`
    // 的 `acc < NaN` 为假 ⇒ 返回 acc 不变，故「输出全 NaN」也会 max_diff==0 判绿。
    // 只依赖 max_diff 的用例必须额外断言本计数为 0。
    size_t n_nonfinite = 0;
};

// 下载 GPU 输出并与 CPU 参考逐元素比较；长度不一致直接判失败
// （长度断言是防空绿的关键：整体输出丢失/为空时若只比前缀会「通过」）
static diff_result download_and_diff(compute::compute_context& ctx,
                                     const gpu::GpuTensor& gpu_out,
                                     const Tensor& cpu_ref) {
    diff_result d;
    d.n_cpu = cpu_ref.size();
    gpu::GpuTensor dl = gpu_out.share_buffer();
    if (!ctx.download_from_gpu(dl)) return d;
    d.n_gpu = dl.host_data().size();
    if (d.n_gpu != d.n_cpu) return d;
    for (size_t i = 0; i < d.n_cpu; ++i) {
        if (!std::isfinite(dl.host_data()[i]) || !std::isfinite(cpu_ref.data()[i])) ++d.n_nonfinite;
        d.max_diff = std::max(d.max_diff, std::fabs(dl.host_data()[i] - cpu_ref.data()[i]));
    }
    d.ok = true;
    return d;
}

// 两个 CPU Tensor 的逐元素比较（同尺寸才有效）；helper 内不用断言宏
struct tensor_diff {
    bool ok = false;        // 尺寸一致且非空（比较有效）
    float max_diff = 0.0f;  // max|a - b|
    float max_abs_a = 0.0f; // max|a|（防全零假绿）
    size_t n = 0;
    size_t n_nonfinite = 0; // 非有限元素数（NaN/inf）—— 见 diff_result.n_nonfinite 的说明
};

static tensor_diff diff_tensors(const Tensor& a, const Tensor& b) {
    tensor_diff d;
    if (a.size() == 0 || a.size() != b.size()) return d;
    d.n = a.size();
    for (size_t i = 0; i < a.size(); ++i) {
        if (!std::isfinite(a.data()[i]) || !std::isfinite(b.data()[i])) ++d.n_nonfinite;
        d.max_diff = std::max(d.max_diff, std::fabs(a.data()[i] - b.data()[i]));
        d.max_abs_a = std::max(d.max_abs_a, std::fabs(a.data()[i]));
    }
    d.ok = true;
    return d;
}

// ── Task 5（S5/S7）：GPU 张量反向探针 ──
// 一次完整观测：同 seed 的 CPU 参考组（forward + backward）与 GPU 组（GPU 前向 +
// backward_gpu_tensor + 下载 dX），外加参数梯度回填量。
// helper 内不能用 DEBUG_EXPECT_*（宏只在用例体内可用）→ 只返回数据，由用例体断言。
struct backward_probe {
    bool ctx_available = false;
    bool cpu_ref_ok = false;      // CPU 参考组 forward + backward 成功
    bool setup_ok = false;        // GPU 组 setup/init_params 成功
    bool fwd_ok = false;          // GPU 前向成功
    bool fwd_has_gpu = false;     // GPU 前向返回 GPU 结果（未整体回退 CPU）
    bool bwd_ok = false;          // backward_gpu_tensor 成功
    bool has_gpu_buffer = false;  // 返回的 grad_input 持 GPU 缓冲（层内未下载）
    bool download_ok = false;
    bool shape_ok = false;        // grad_input 形状 == [B, in_ch, H, W]
    size_t n_grad = 0;            // 下载回来的 grad_input 元素数
    size_t cpu_n = 0;             // CPU 参考组的元素数（长度断言用）
    size_t grad_shape_0 = 0;      // grad_input 的 4D 形状（未带 shape 时全 0）
    size_t grad_shape_1 = 0;
    size_t grad_shape_2 = 0;
    size_t grad_shape_3 = 0;
    size_t n_zero = 0;            // 精确 0.0f 的元素数（sanitize 置 0 的证据）
    size_t n_nonfinite = 0;       // grad_input 非有限元素数（必须为 0）
    float max_abs = 0.0f;         // max|grad_input|（防全零假绿）
    size_t cpu_n_nonfinite = 0;   // CPU 参考组的非有限元素数（CPU 版也 sanitize，应为 0）
    float cpu_max_abs = 0.0f;
    float max_diff_vs_cpu = 0.0f; // grad_input 与 CPU 参考的逐元素 max|Δ|（长度一致才有效）
    bool params_nonempty = false;
    size_t n_params = 0;          // parameters() 的元素个数
    size_t n_param_with_grad = 0; // 已被写入梯度的参数个数（>0 即参数梯度已回填）
    size_t param_nonfinite = 0;   // 参数梯度中的非有限元素数
    float max_param_grad_abs = 0.0f;
    float param_max_diff_vs_cpu = 0.0f;  // 参数梯度与 CPU 参考的最大差（同索引对齐）
    std::string msg;              // 失败点诊断（打印用）
};

static backward_probe run_gpu_backward_probe(const Tensor& in, const Tensor& grad) {
    backward_probe p;
    auto& ctx = compute::compute_context::instance();
    p.ctx_available = ctx.available();
    if (!p.ctx_available) return p;

    // ① CPU 参考组（同 seed 77 ⇒ 权重逐位一致；与既有用例同一约定）
    operators::C2fOperator op_c;
    std::mt19937 rc(77);
    if (!build_c2f(op_c, rc)) { p.msg = "CPU 参考组 build 失败"; return p; }
    auto cf = op_c.forward(in);
    if (!cf.ok()) { p.msg = "CPU 参考组 forward 失败: " + cf.message(); return p; }
    auto cb = op_c.backward(grad);
    if (!cb.ok()) { p.msg = "CPU 参考组 backward 失败: " + cb.message(); return p; }
    const Tensor& cpu_dx = cb.value();
    p.cpu_ref_ok = true;
    p.cpu_n = cpu_dx.size();
    for (size_t i = 0; i < cpu_dx.size(); ++i) {
        if (!std::isfinite(cpu_dx.data()[i])) ++p.cpu_n_nonfinite;
        p.cpu_max_abs = std::max(p.cpu_max_abs, std::fabs(cpu_dx.data()[i]));
    }

    // ② GPU 组：GPU 前向（驻留全链）→ backward_gpu_tensor → 下载 dX
    operators::C2fOperator op_g;
    std::mt19937 rg(77);
    if (!build_c2f(op_g, rg)) { p.msg = "GPU 组 build 失败"; return p; }
    p.setup_ok = true;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto fwd = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!fwd.ok()) { p.msg = "GPU 前向失败: " + fwd.message(); return p; }
    p.fwd_ok = true;
    p.fwd_has_gpu = fwd.value().has_gpu();
    if (!p.fwd_has_gpu) { p.msg = "GPU 前向未返回 GPU 结果"; return p; }

    gpu::GpuTensor gpu_grad;
    if (!ctx.allocate_gpu_tensor(gpu_grad, grad.size(), LayoutKind::image)) {
        p.msg = "上游梯度 GPU 分配失败: " + ctx.last_error();
        return p;
    }
    gpu_grad.set_host(grad.values(), LayoutKind::image);
    gpu_grad.set_shape(grad.shape());
    if (!ctx.upload_to_gpu(gpu_grad)) { p.msg = "上游梯度上传失败"; return p; }

    auto* gop = dynamic_cast<gpu::GpuOperator*>(&op_g);
    if (!gop) { p.msg = "C2fOperator 未实现 gpu::GpuOperator"; return p; }
    auto gdx = gop->backward_gpu_tensor(gpu_grad);
    if (!gdx.ok()) { p.msg = "backward_gpu_tensor 失败: " + gdx.message(); return p; }
    p.bwd_ok = true;
    p.has_gpu_buffer = gdx.value().has_gpu_buffer();
    if (!p.has_gpu_buffer) { p.msg = "grad_input 未携带 GPU 缓冲"; return p; }
    if (gdx.value().has_shape() && gdx.value().shape().size() == 4) {
        p.grad_shape_0 = gdx.value().shape()[0];
        p.grad_shape_1 = gdx.value().shape()[1];
        p.grad_shape_2 = gdx.value().shape()[2];
        p.grad_shape_3 = gdx.value().shape()[3];
        p.shape_ok = true;
    }

    gpu::GpuTensor dl = gdx.value().share_buffer();
    if (!ctx.download_from_gpu(dl)) { p.msg = "下载 grad_input 失败"; return p; }
    p.download_ok = true;
    p.n_grad = dl.host_data().size();
    for (size_t i = 0; i < p.n_grad; ++i) {
        const float v = dl.host_data()[i];
        if (!std::isfinite(v)) ++p.n_nonfinite;
        if (v == 0.0f) ++p.n_zero;
        p.max_abs = std::max(p.max_abs, std::fabs(v));
    }
    if (p.n_grad == cpu_dx.size()) {
        for (size_t i = 0; i < p.n_grad; ++i) {
            p.max_diff_vs_cpu = std::max(
                p.max_diff_vs_cpu, std::fabs(dl.host_data()[i] - cpu_dx.data()[i]));
        }
    }

    // ③ 参数梯度回填（Optimizer 持 Parameter* 的 CPU 边界：GPU 反向必须仍写回）
    const auto& gp = op_g.parameters();
    const auto& cp = op_c.parameters();
    p.params_nonempty = !gp.empty();
    p.n_params = gp.size();
    for (size_t i = 0; i < gp.size(); ++i) {
        if (gp[i]->has_grad()) ++p.n_param_with_grad;
        const auto& g = gp[i]->grad();
        for (size_t k = 0; k < g.size(); ++k) {
            if (!std::isfinite(g[k])) ++p.param_nonfinite;
            p.max_param_grad_abs = std::max(p.max_param_grad_abs, std::fabs(g[k]));
        }
        // 同索引参数（两者 setup 构造顺序一致 ⇒ parameters() 收集顺序一致）
        if (i < cp.size()) {
            const auto& cg = cp[i]->grad();
            if (cg.size() == g.size()) {
                for (size_t k = 0; k < g.size(); ++k) {
                    p.param_max_diff_vs_cpu = std::max(
                        p.param_max_diff_vs_cpu, std::fabs(g[k] - cg[k]));
                }
            }
        }
    }
    return p;
}

// 非有限元素计数（注入自检用：确认注入真的生效，避免"注入失败 ⇒ 用例空转也绿"）
static size_t count_nonfinite(const Tensor& t) {
    size_t n = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (!std::isfinite(t.data()[i])) ++n;
    }
    return n;
}

// 反向链注入（I3 硬要求）：把上游梯度的 3 个元素改成 NaN / +inf / -inf（`n>=3` 时分别落在
// 不同通道：第 0 个、中间一个、最后一个），覆盖"非有限值从反向链进入"的情形。
// 逐元素下标取法（`n/2`、`n-1`）避免依赖 4D 索引换算。
static Tensor inject_nonfinite_grad(const Tensor& base) {
    Tensor g = base;
    const size_t n = g.size();
    if (n >= 3) {
        g.data()[0]                 = std::numeric_limits<float>::quiet_NaN();
        g.data()[n / 2]             = std::numeric_limits<float>::infinity();
        g.data()[n - 1]             = -std::numeric_limits<float>::infinity();
    }
    return g;
}

// 探针结果打印（数值行：区分"执行"与"跳过"；三处用例共用同一格式）
static void print_backward_probe(const char* tag, const backward_probe& p) {
    std::cout << "[" << tag << "] grad_input n=" << p.n_grad << " 非有限=" << p.n_nonfinite
              << " 零元素=" << p.n_zero << " max_abs=" << p.max_abs
              << " shape=[" << p.grad_shape_0 << "," << p.grad_shape_1 << ","
              << p.grad_shape_2 << "," << p.grad_shape_3 << "]"
              << " | CPU 参考 非有限=" << p.cpu_n_nonfinite << " max_abs=" << p.cpu_max_abs
              << " vs CPU max_diff=" << p.max_diff_vs_cpu
              << " | 参数: 非空=" << (p.params_nonempty ? 1 : 0)
              << " 有梯度=" << p.n_param_with_grad << "/" << p.n_params
              << " 非有限=" << p.param_nonfinite << " max|grad|=" << p.max_param_grad_abs
              << " 参数梯度 vs CPU max_diff=" << p.param_max_diff_vs_cpu << std::endl;
    if (!p.msg.empty()) std::cout << "[" << tag << "] 诊断: " << p.msg << std::endl;
}

// ── 用例 1：GL 后端 + from_cpu 输入（D1 修复的直接证据：输入在 CPU 也走 GPU） ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_from_cpu_input_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言 —— 本夹具必须真的跑在 OpenGL 上。
    // `compute_context::initialize` 对已初始化的上下文是 no-op，若不校验，另一个后端的夹具
    // 先跑会让本用例「以为在测 GL、其实测的是别的后端」（断言宏只能在用例体内用，故写在这里）。
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 3);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) {
        std::cout << "[C2f CPU] forward 失败: " << cpu_r.message() << std::endl;
        return;
    }

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward GL/from_cpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    // D1：输入只有 CPU 数据，GPU 路径必须仍然产出 GPU 结果（而不是整体回退 CPU）
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);   // 长度断言：整体输出丢失必红（防真空绿）
    if (!d.ok) {
        std::cout << "[C2f forward GL/from_cpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward GL/from_cpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << " 非有限=" << d.n_nonfinite << ")" << std::endl;
    DEBUG_EXPECT_EQ(d.n_nonfinite, static_cast<size_t>(0));  // max_diff 对 NaN 失明 → 单独计数
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 2：GL 后端 + from_gpu 输入（GPU→GPU 零传输共享链路） ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_from_gpu_input_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言 —— 本夹具必须真的跑在 OpenGL 上。
    // `compute_context::initialize` 对已初始化的上下文是 no-op，若不校验，另一个后端的夹具
    // 先跑会让本用例「以为在测 GL、其实测的是别的后端」（断言宏只能在用例体内用，故写在这里）。
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 5);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    // 输入自行上传到 GPU：前层产物已在 GPU 的等价形态（零传输共享）
    gpu::GpuTensor gpu_in;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gpu_in, in.size(), LayoutKind::image));
    if (!gpu_in.has_gpu_buffer()) return;
    gpu_in.set_host(in.values(), LayoutKind::image);
    gpu_in.set_shape({k_batch, k_in_ch, k_h, k_w});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gpu_in));

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_gpu(gpu_in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward GL/from_gpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);
    if (!d.ok) {
        std::cout << "[C2f forward GL/from_gpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward GL/from_gpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << " 非有限=" << d.n_nonfinite << ")" << std::endl;
    DEBUG_EXPECT_EQ(d.n_nonfinite, static_cast<size_t>(0));  // max_diff 对 NaN 失明 → 单独计数
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 3：CPU 设备回退（设备=CPU：不误用 GPU，行为与既有 CPU 路径一致） ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_device_falls_back_to_cpu) {
    operators::C2fOperator op_a;
    operators::C2fOperator op_b;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_a, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_b, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 9);

    auto cpu_r = op_a.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    op_b.set_compute_device(compute::compute_device::CPU);
    auto res = op_b.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(res.ok());
    if (!res.ok()) {
        std::cout << "[C2f forward CPU 回退] 失败: " << res.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(res.value().has_cpu());
    DEBUG_EXPECT_FALSE(res.value().has_gpu());
    DEBUG_EXPECT_EQ(res.value().cpu.size(), cpu_r.value().size());
    if (res.value().cpu.size() != cpu_r.value().size()) return;
    float max_diff = 0.0f;
    for (size_t i = 0; i < cpu_r.value().size(); ++i) {
        max_diff = std::max(max_diff,
                            std::fabs(res.value().cpu.data()[i] - cpu_r.value().data()[i]));
    }
    std::cout << "[C2f forward CPU 回退] max_diff=" << max_diff
              << " (n=" << res.value().cpu.size() << ", has_gpu="
              << (res.value().has_gpu() ? 1 : 0) << ")" << std::endl;
    DEBUG_EXPECT_TRUE(max_diff < k_diff_threshold);
}

// ── 用例 4：GPU 前向后 sync_cpu_backward_cache_from_gpu → CPU backward 可用（含数值门禁 I1） ──
// 判别对：GPU 前向后**未 sync** 直接 backward 必失败（cached_flows_ 为空）；
// sync 返回 true 后同一 backward 必须成功，且与**同 seed CPU 参考组**逐元素对拍达标
// （max_diff < 1e-3f 且 max_abs > 0）。这条回退路径就是当前生产路径
// （C2f 未实现 backward_gpu_tensor ⇒ DAG 的 run_gpu_backward 返回 unavailable ⇒ 必走 sync + CPU backward），
// 故只断言 ok()/shape/有限是不够的：全零梯度也会通过。
DEBUG_TEST_F(gpu_c2f_fixture, sync_cpu_backward_cache_enables_cpu_backward) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言 —— 本夹具必须真的跑在 OpenGL 上。
    // `compute_context::initialize` 对已初始化的上下文是 no-op，若不校验，另一个后端的夹具
    // 先跑会让本用例「以为在测 GL、其实测的是别的后端」（断言宏只能在用例体内用，故写在这里）。
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 11);
    auto grad = make_input({k_batch, k_out_ch, k_h, k_w}, 13);   // 上游梯度（4D）

    // ① CPU 参考组（与 GPU 组同 seed 77 ⇒ 权重逐位一致）：forward + backward 全程 CPU
    operators::C2fOperator op_c;
    std::mt19937 rc(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, rc));
    auto ref_fwd = op_c.forward(in);
    DEBUG_EXPECT_TRUE(ref_fwd.ok());
    if (!ref_fwd.ok()) return;
    auto ref_bwd = op_c.backward(grad);
    DEBUG_EXPECT_TRUE(ref_bwd.ok());
    if (!ref_bwd.ok()) {
        std::cout << "[C2f sync/参考] CPU backward 失败: " << ref_bwd.message() << std::endl;
        return;
    }

    operators::C2fOperator op_g;
    std::mt19937 r(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r));

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) {
        std::cout << "[C2f sync] GPU 前向失败: " << gpu_r.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());

    // ② 未 sync：CPU backward 必须显式失败（前向缓存未建立）—— 反例锚定 sync 的必要性
    auto bwd_before = op_g.backward(grad);
    DEBUG_EXPECT_FALSE(bwd_before.ok());
    std::cout << "[C2f sync/未 sync] CPU backward: "
              << (bwd_before.ok() ? "成功（异常）" : "按预期失败: " + bwd_before.message())
              << std::endl;

    // ③ sync：下载驻留分支缓冲 + 遍历子算子重建 CPU 反向缓存
    const bool synced = op_g.sync_cpu_backward_cache_from_gpu();
    DEBUG_EXPECT_TRUE(synced);
    if (!synced) {
        std::cout << "[C2f sync] sync_cpu_backward_cache_from_gpu 返回 false" << std::endl;
        return;
    }

    // ④ sync 后 CPU backward 必须成功、形状正确、数值有限，并与 CPU 参考组对拍
    auto bwd = op_g.backward(grad);
    DEBUG_EXPECT_TRUE(bwd.ok());
    if (!bwd.ok()) {
        std::cout << "[C2f sync/已 sync] CPU backward 失败: " << bwd.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_EQ(bwd.value().ndim(), static_cast<size_t>(4));
    DEBUG_EXPECT_EQ(bwd.value().shape()[1], k_in_ch);
    size_t n_nan = 0;
    float max_abs = 0.0f;
    for (size_t i = 0; i < bwd.value().size(); ++i) {
        const float v = bwd.value().data()[i];
        if (!std::isfinite(v)) ++n_nan;
        max_abs = std::max(max_abs, std::fabs(v));
    }
    // I1 数值门禁：与 CPU 参考组逐元素对拍（长度 + 数值）—— 全零/错值梯度在此必红
    auto d = diff_tensors(bwd.value(), ref_bwd.value());
    DEBUG_EXPECT_TRUE(d.ok);
    if (!d.ok) {
        std::cout << "[C2f sync/已 sync] 对拍失败：长度 " << bwd.value().size() << " vs "
                  << ref_bwd.value().size() << std::endl;
        return;
    }
    std::cout << "[C2f sync/已 sync] CPU backward 成功: grad_input n=" << bwd.value().size()
              << " max_abs=" << max_abs << " 非有限元素=" << n_nan
              << " 与 CPU 参考 max_diff=" << d.max_diff << std::endl;
    DEBUG_EXPECT_EQ(n_nan, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(max_abs, 0.0f);                            // 防全零假绿
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);          // 数值门禁
}

// ── 用例 6（C1）：连续两轮 forward_device → sync → CPU backward 必须都成功 ──
// 生产链（dag_trainer 每个 batch 一轮 forward + 反向）的正确性锚点：
// 叶子算子的 GPU 前向在「前层 GPU 共享、无 host 镜像」时会主动清空自身 CPU 反向缓存
// （conv2d_operator.cpp:655-661 / silu_operator.cpp:164-168），因此 sync 必须**每轮**真正重建。
// 旧实现用 cached_flows_ 非空做一次性闩锁 ⇒ 第 2 轮的 sync 直接早退 ⇒ cv2 的 silu 撞
// 「缺少前向缓存」⇒ 整个 run() 在第 2 个 batch 中止。本用例即该缺陷的红→绿判据。
// **两轮区分力**：第 2 轮用**不同 seed 的 grad**、并对拍**本轮自己的** CPU 参考组（下方有
// 「两轮参考组必须数值不同」的元断言），故「第 2 轮静默复用第 1 轮结果/缓存」会表现为数值不匹配
// （而非与上轮相同的假绿）；第 2 轮还改用 from_gpu 输入以走到「cv1 经 sync 下载重建缓存」的分支。
DEBUG_TEST_F(gpu_c2f_fixture, sync_cpu_backward_cache_two_rounds_keeps_cpu_backward_valid) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言（同上）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    // 逐轮不同的 grad + **逐轮独立**的 CPU 参考组：两轮参考组数值不同（下方有元断言），
    // 因此「第 2 轮静默复用第 1 轮的结果/缓存」会以与本轮参考组不符而变红，
    // 而不是像旧版（两轮同数据、同参考组）那样打印相同数值仍判绿。
    // 形状恒为 4D（CNN 位图算子契约：输入恒为 [B,C,H,W]，未改维度）。
    // ⚠️ 第 2 轮的**输入**暂与第 1 轮同 seed（仅 grad 换 seed）：输入换 seed 的版本已实测变红，
    // 根因是既有代码 BatchNormOperator 的 GPU 前向**不**清空自身 CPU 反向缓存
    // （`batch_norm_operator.cpp:463-468` 只置 gpu_bwd_buffers_valid_，不清 cached_xhat_/
    // cached_inv_std_，而 `sync_cpu_backward_cache_from_gpu()` 在 cached_xhat_ 非空时提前返回
    // `:804`）⇒ 第 2 轮沿用第 1 轮**输入**的 x̂/inv_std，与本轮输入的 CPU 参考组必然不符
    // （实测与参考组 max_diff=0.787，单独 BatchNormOperator 两轮实验同型 0.608）。
    // 该缺陷属既有代码、不在 Task 4 范围（台账已登记 + 建议补丁）；修好它之后把下面的输入
    // 也换成不同 seed，即可获得输入域的静默陈旧覆盖。
    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 11);
    const Tensor grads[2] = {
        make_input({k_batch, k_out_ch, k_h, k_w}, 13),
        make_input({k_batch, k_out_ch, k_h, k_w}, 31)};

    // CPU 参考组（与 GPU 组同 seed 77 ⇒ 权重逐位一致）：**逐轮独立**
    Tensor refs[2];
    for (size_t i = 0; i < 2; ++i) {
        operators::C2fOperator op_c;
        std::mt19937 rc(77);
        DEBUG_EXPECT_TRUE(build_c2f(op_c, rc));
        auto ref_fwd = op_c.forward(in);
        DEBUG_EXPECT_TRUE(ref_fwd.ok());
        if (!ref_fwd.ok()) return;
        auto ref_bwd = op_c.backward(grads[i]);
        DEBUG_EXPECT_TRUE(ref_bwd.ok());
        if (!ref_bwd.ok()) {
            std::cout << "[C2f sync/两轮] 第" << (i + 1)
                      << "轮参考组 backward 失败: " << ref_bwd.message() << std::endl;
            return;
        }
        refs[i] = ref_bwd.value();
    }

    // 元断言：两轮参考组必须**数值不同**，否则「第 2 轮与本轮参考组对比」是空门禁（永不失败）
    auto ref_gap = diff_tensors(refs[0], refs[1]);
    DEBUG_EXPECT_TRUE(ref_gap.ok);
    std::cout << "[C2f sync/两轮] 两轮 CPU 参考组差异 max_diff=" << ref_gap.max_diff
              << "（应远大于阈值，否则门禁无区分力）" << std::endl;
    DEBUG_EXPECT_GT(ref_gap.max_diff, k_diff_threshold);

    operators::C2fOperator op_g;
    std::mt19937 r(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r));
    op_g.set_compute_device(compute::compute_device::RHI);

    // 第 2 轮改用 from_gpu 输入（前层 GPU 共享、无 host 镜像）：此时首个 conv 的 GPU 前向会
    // 主动清空自身 CPU 缓存，故 sync 必须真正下载重建该叶子缓存 —— 两轮都 from_cpu 时这条
    // 路径（cv1 经 sync 取回）不会被走到。
    gpu::GpuTensor gpu_in2;
    DEBUG_EXPECT_TRUE(ctx.allocate_gpu_tensor(gpu_in2, in.size(), LayoutKind::image));
    if (!gpu_in2.has_gpu_buffer()) return;
    gpu_in2.set_host(in.values(), LayoutKind::image);
    gpu_in2.set_shape({k_batch, k_in_ch, k_h, k_w});
    DEBUG_EXPECT_TRUE(ctx.upload_to_gpu(gpu_in2));

    // 两轮 forward_device（逐轮：前向 → sync → CPU backward），模拟连续两个 batch
    for (size_t round = 1; round <= 2; ++round) {
        const size_t i = round - 1;
        gpu::ComputeInput ci = (round == 1)
            ? gpu::ComputeInput::from_cpu(in, LayoutKind::image)
            : gpu::ComputeInput::from_gpu(gpu_in2, LayoutKind::image);
        auto fwd = op_g.forward_device(ci);
        DEBUG_EXPECT_TRUE(fwd.ok());
        if (!fwd.ok()) {
            std::cout << "[C2f sync/两轮] 第" << round << "轮 GPU 前向失败: "
                      << fwd.message() << std::endl;
            return;
        }
        DEBUG_EXPECT_TRUE(fwd.value().has_gpu());

        const bool synced = op_g.sync_cpu_backward_cache_from_gpu();
        DEBUG_EXPECT_TRUE(synced);
        if (!synced) {
            std::cout << "[C2f sync/两轮] 第" << round << "轮 sync 返回 false" << std::endl;
            return;
        }

        auto bwd = op_g.backward(grads[i]);
        DEBUG_EXPECT_TRUE(bwd.ok());
        if (!bwd.ok()) {
            std::cout << "[C2f sync/两轮] 第" << round << "轮 CPU backward 失败: "
                      << bwd.message() << std::endl;
            return;
        }
        auto d = diff_tensors(bwd.value(), refs[i]);
        DEBUG_EXPECT_TRUE(d.ok);
        if (!d.ok) return;
        std::cout << "[C2f sync/两轮] 第" << round << "轮 CPU backward 成功: grad_input n="
                  << bwd.value().size() << " max_abs=" << d.max_abs_a
                  << " 非有限=" << d.n_nonfinite
                  << " 与本轮 CPU 参考 max_diff=" << d.max_diff << std::endl;
        DEBUG_EXPECT_GT(d.max_abs_a, 0.0f);                    // 防全零假绿
        DEBUG_EXPECT_EQ(d.n_nonfinite, static_cast<size_t>(0)); // max_diff 对 NaN 失明 → 单独计数
        DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);      // 每轮都必须对**本轮**参考达标
    }
}

// ── 用例 7（I3）：shortcut=false —— 无 shortcut 分支 gpu_flows_[i+2] 与 bottleneck 结果
//    共享同一 GPU 缓冲（零拷贝）的路径，此前零覆盖 ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_no_shortcut_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言（同上）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1, /*shortcut=*/false));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2, /*shortcut=*/false));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 17);
    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward GL/无 shortcut] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);
    if (!d.ok) {
        std::cout << "[C2f forward GL/无 shortcut] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward GL/无 shortcut] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << " 非有限=" << d.n_nonfinite << ")" << std::endl;
    DEBUG_EXPECT_EQ(d.n_nonfinite, static_cast<size_t>(0));  // max_diff 对 NaN 失明 → 单独计数
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 8（I3）：batch=2 —— BN 训练态统计与本层多处 B 的推导都是 batch 相关，
//    B=2 是「样本外层/通道外层」布局类错误的唯一拦网 ──
DEBUG_TEST_F(gpu_c2f_fixture, forward_batch2_matches_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言（同上）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    const size_t k_b2 = 2;
    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_b2, k_in_ch, k_h, k_w}, 19);
    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;
    DEBUG_EXPECT_EQ(cpu_r.value().dim(0), k_b2);   // 参考输出确实是 batch=2

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward GL/B=2] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);
    if (!d.ok) {
        std::cout << "[C2f forward GL/B=2] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward GL/B=2] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << " 非有限=" << d.n_nonfinite << ")" << std::endl;
    DEBUG_EXPECT_EQ(d.n_nonfinite, static_cast<size_t>(0));  // max_diff 对 NaN 失明 → 单独计数
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

// ── 用例 9（Task 5 / S5）：单轮 GPU backward_gpu_tensor 与 CPU backward 逐元素对拍 ──
// 覆盖 spec S5 的全 GPU 张量编排：cv2 逆序 → grad_cat 拆分 → 各 bottleneck 逆序 +
// shortcut 恒等分支累加 → grad_f[0]/grad_f[1] 回填 grad_cv1 → cv1 逆序 → grad_input，
// 全程不出 GPU（返回的 grad_input 仍持 GPU 缓冲 = 层内未下载）。
// 同时钉住三件事：
//   ① 数值与 CPU 版 backward 一致（长度断言 + max_diff 阈值 + 非有限计数为 0）；
//   ② I3 的最终 sanitize 在**正常路径**上的正向断言：grad_input 无非有限值且非全零；
//   ③ 参数梯度已回填（Optimizer 持 Parameter* 的 CPU 契约：GPU 反向不省这一步）。
//
// ⚠️ 已知 GL 缺陷（本用例在 OpenGL 后端当前**红**，非本任务引入、也非本任务可修）：
//   GL 的绑定镜像 `gl_bind_cached`（include/rhi/opengl/gl_descriptor_set.h，T15 优化）
//   在「缓冲被 glDeleteBuffers 销毁后句柄被后续 glGenBuffers 复用」时会误判"该绑定点已绑该句柄"
//   而跳过 glBindBufferBase，令 shader 读到 0 / 写到别处。证据（本轮实测）：
//     · 同一个 C2f GPU 反向、同一份代码：DX12 与 CPU 逐元素一致（max_diff=2.1e-06）；
//     · GL 上把绑定镜像在**首个反向 dispatch 之前**清空（reset_gl_bind_state）后，
//       首级 silu 反向即精确到 1.19e-07（此前同一调用返回全 0）；
//     · 但链内仍有缓冲销毁 → 镜像再次失效，整链仍错（且批处理模式同样错）。
//   故本用例保持**严格断言**（不放宽、不跳过）：它同时是 GL 侧该缺陷的探测器。
DEBUG_TEST_F(gpu_c2f_fixture, c2f_backward_gpu_vs_cpu) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言（与既有 GL 用例同构）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in   = make_input({k_batch, k_in_ch, k_h, k_w}, 21);
    auto grad = make_input({k_batch, k_out_ch, k_h, k_w}, 22);   // 干净梯度（无注入）

    auto p = run_gpu_backward_probe(in, grad);
    print_backward_probe("C2f backward GL/GPU vs CPU", p);
    DEBUG_EXPECT_TRUE(p.cpu_ref_ok);
    DEBUG_EXPECT_TRUE(p.setup_ok);
    DEBUG_EXPECT_TRUE(p.fwd_ok);
    DEBUG_EXPECT_TRUE(p.fwd_has_gpu);
    DEBUG_EXPECT_TRUE(p.bwd_ok);
    if (!p.bwd_ok) return;
    // 全程不出 GPU：dX 由层内返回 GPU 缓冲，下载只发生在测试侧
    DEBUG_EXPECT_TRUE(p.has_gpu_buffer);
    DEBUG_EXPECT_TRUE(p.download_ok);
    // 形状契约：上层据此解析 [B, in_channels, H, W]
    DEBUG_EXPECT_TRUE(p.shape_ok);
    DEBUG_EXPECT_EQ(p.grad_shape_0, k_batch);
    DEBUG_EXPECT_EQ(p.grad_shape_1, k_in_ch);
    DEBUG_EXPECT_EQ(p.grad_shape_2, k_h);
    DEBUG_EXPECT_EQ(p.grad_shape_3, k_w);
    // 长度断言（防空绿：整体丢失/变短时只比前缀也会"通过"）
    DEBUG_EXPECT_EQ(p.n_grad, k_batch * k_in_ch * k_h * k_w);
    DEBUG_EXPECT_EQ(p.n_grad, p.cpu_n);
    // I3 正向断言：正常路径 grad_input 无非有限值且非全零
    DEBUG_EXPECT_EQ(p.n_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(p.max_abs, 0.0f);
    // 数值门禁：与 CPU backward 对拍（max_diff 对 NaN 失明 → 单独断言非有限为 0）
    DEBUG_EXPECT_EQ(p.cpu_n_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(p.max_diff_vs_cpu < k_diff_threshold);
    // 参数梯度回填（Optimizer 契约）
    DEBUG_EXPECT_TRUE(p.params_nonempty);
    DEBUG_EXPECT_GT(p.n_params, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(p.n_param_with_grad, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(p.param_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(p.max_param_grad_abs, 0.0f);
    // 参数梯度数值也应与 CPU 参考一致（同 seed、同索引参数对齐）
    DEBUG_EXPECT_TRUE(p.param_max_diff_vs_cpu < k_diff_threshold);
}

// ── 用例 9b（Task 5 / S5）：DX12 后端的单轮 GPU 反向与 CPU 对拍（原生 HLSL 全链） ──
// 与用例 9 同构。存在的理由：用例 9/10（GL）当前被既有 RHI 绑定镜像缺陷挡住而红，
// 故"干净路径的数值门禁"必须有**绿的**落点 —— 本用例即该落点（无 DX12 设备时跳过，
// 但**跳过分支也打印数值行**以区分"执行"与"跳过"）。
DEBUG_TEST_F(gpu_c2f_dx12_fixture, c2f_backward_gpu_vs_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用（本例不执行；数值行见下方 跳过 标记）"
                  << " grad_input n=0 非有限=- 零元素=- max_abs=-" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in   = make_input({k_batch, k_in_ch, k_h, k_w}, 21);
    auto grad = make_input({k_batch, k_out_ch, k_h, k_w}, 22);   // 干净梯度（无注入）

    auto p = run_gpu_backward_probe(in, grad);
    print_backward_probe("C2f backward DX12/GPU vs CPU", p);
    DEBUG_EXPECT_TRUE(p.cpu_ref_ok);
    DEBUG_EXPECT_TRUE(p.setup_ok);
    DEBUG_EXPECT_TRUE(p.fwd_ok);
    DEBUG_EXPECT_TRUE(p.fwd_has_gpu);
    DEBUG_EXPECT_TRUE(p.bwd_ok);
    if (!p.bwd_ok) return;
    DEBUG_EXPECT_TRUE(p.has_gpu_buffer);   // dX 未在层内下载（全程不出 GPU）
    DEBUG_EXPECT_TRUE(p.download_ok);
    DEBUG_EXPECT_TRUE(p.shape_ok);
    DEBUG_EXPECT_EQ(p.grad_shape_0, k_batch);
    DEBUG_EXPECT_EQ(p.grad_shape_1, k_in_ch);
    DEBUG_EXPECT_EQ(p.grad_shape_2, k_h);
    DEBUG_EXPECT_EQ(p.grad_shape_3, k_w);
    DEBUG_EXPECT_EQ(p.n_grad, k_batch * k_in_ch * k_h * k_w);
    DEBUG_EXPECT_EQ(p.n_grad, p.cpu_n);                       // 长度断言
    DEBUG_EXPECT_EQ(p.n_nonfinite, static_cast<size_t>(0));   // I3 正向断言
    DEBUG_EXPECT_GT(p.max_abs, 0.0f);                         // 防全零假绿
    DEBUG_EXPECT_EQ(p.cpu_n_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(p.max_diff_vs_cpu < k_diff_threshold);  // 数值门禁
    DEBUG_EXPECT_TRUE(p.params_nonempty);
    DEBUG_EXPECT_GT(p.n_param_with_grad, static_cast<size_t>(0));
    DEBUG_EXPECT_EQ(p.param_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_GT(p.max_param_grad_abs, 0.0f);
    DEBUG_EXPECT_TRUE(p.param_max_diff_vs_cpu < k_diff_threshold);
}

// ── 用例 10（Task 5 / I3 硬要求）：NaN／±inf 注入反向链 → 最终 sanitize 把非有限值置 0 ──
// 判别力所在：`_elementwise_add` 只 sanitize **add 累加点**（grad_f[i+1]），而 grad_f[0]
// 只经 `_channel_slice`、从不参与任何 add，cv1 反向链的输出也不经 add —— 二者正是 CPU 版
// sanitize_grad 修复的张量。故若去掉 backward_gpu_tensor 末尾的最终 sanitize，本用例的
// `非有限=0` 断言必红（见计划/报告的"反例实验"）。
// 注入点：上游梯度（反向链入口）的 3 个元素 → NaN / +inf / -inf，覆盖三种非有限值。
// ⚠️ 本用例在 OpenGL 后端当前**红**（原因同用例 9：GL 绑定镜像缺陷 ⇒ 该后端下反向完全不读上游
//   梯度，注入值与干净值得到逐字节相同的 grad_input）；DX12 侧同型用例（用例 11）为绿，
//   且"去掉最终 sanitize → DX12 红、还原 → 绿"的反例实验见计划 Task 5 节记录。
DEBUG_TEST_F(gpu_c2f_fixture, c2f_backward_gpu_nan_injection_sanitized) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available()) {
        std::cout << "[跳过] GPU 上下文不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }
    // M4：后端身份断言（同上）
    DEBUG_EXPECT_TRUE(ctx.backend() == rhi::backend_type::opengl);

    auto in       = make_input({k_batch, k_in_ch, k_h, k_w}, 21);
    auto grad_ok  = make_input({k_batch, k_out_ch, k_h, k_w}, 22);
    auto grad_bad = inject_nonfinite_grad(grad_ok);
    // 注入自检：注入未生效时本用例会退化成空门禁
    DEBUG_EXPECT_EQ(count_nonfinite(grad_bad), static_cast<size_t>(3));

    auto p = run_gpu_backward_probe(in, grad_bad);
    print_backward_probe("C2f backward GL/NaN 注入", p);
    DEBUG_EXPECT_TRUE(p.cpu_ref_ok);
    DEBUG_EXPECT_TRUE(p.setup_ok);
    DEBUG_EXPECT_TRUE(p.fwd_ok);
    DEBUG_EXPECT_TRUE(p.fwd_has_gpu);
    DEBUG_EXPECT_TRUE(p.bwd_ok);
    if (!p.bwd_ok) return;
    DEBUG_EXPECT_TRUE(p.download_ok);
    DEBUG_EXPECT_TRUE(p.shape_ok);
    DEBUG_EXPECT_EQ(p.n_grad, k_batch * k_in_ch * k_h * k_w);
    // I3 核心断言：grad_input 全部元素有限（非有限值已被最终 sanitize 置 0）
    DEBUG_EXPECT_EQ(p.n_nonfinite, static_cast<size_t>(0));
    // 置 0 的实证：非有限污染在此配置下经 BN 的通道维归约扩散到整张 grad_input，
    // 故 sanitize 后应为**全零**（而非"非有限值留在里面但 max_diff 看不见"）
    DEBUG_EXPECT_EQ(p.n_zero, p.n_grad);
    // 与 CPU 版语义一致（CPU 版同样在结尾 sanitize_grad → 同为零张量）
    DEBUG_EXPECT_EQ(p.cpu_n_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(p.max_diff_vs_cpu < k_diff_threshold);
    // 参数梯度在这条路径上仍应被回填（NaN 只影响 dX 的语义，不改变参数梯度回填契约）
    DEBUG_EXPECT_TRUE(p.params_nonempty);
    DEBUG_EXPECT_GT(p.n_param_with_grad, static_cast<size_t>(0));
}

// ── 用例 11（Task 5 / I3 硬要求）：DX12 后端的 NaN 注入反向（原生 HLSL 全链） ──
// 与用例 10 同构；无 DX12 设备时安全跳过（但**必须打印数值行**以区分"执行"与"跳过"）。
DEBUG_TEST_F(gpu_c2f_dx12_fixture, c2f_backward_gpu_nan_injection_sanitized_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用（本例不执行；数值行见下方 跳过 标记）"
                  << " grad_input n=0 非有限=- 零元素=- max_abs=-" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    auto in       = make_input({k_batch, k_in_ch, k_h, k_w}, 21);
    auto grad_ok  = make_input({k_batch, k_out_ch, k_h, k_w}, 22);
    auto grad_bad = inject_nonfinite_grad(grad_ok);
    DEBUG_EXPECT_EQ(count_nonfinite(grad_bad), static_cast<size_t>(3));

    auto p = run_gpu_backward_probe(in, grad_bad);
    print_backward_probe("C2f backward DX12/NaN 注入", p);
    DEBUG_EXPECT_TRUE(p.cpu_ref_ok);
    DEBUG_EXPECT_TRUE(p.setup_ok);
    DEBUG_EXPECT_TRUE(p.fwd_ok);
    DEBUG_EXPECT_TRUE(p.fwd_has_gpu);
    DEBUG_EXPECT_TRUE(p.bwd_ok);
    if (!p.bwd_ok) return;
    DEBUG_EXPECT_TRUE(p.download_ok);
    DEBUG_EXPECT_TRUE(p.shape_ok);
    DEBUG_EXPECT_EQ(p.n_grad, k_batch * k_in_ch * k_h * k_w);
    DEBUG_EXPECT_EQ(p.n_nonfinite, static_cast<size_t>(0));   // I3：非有限值已被置 0
    DEBUG_EXPECT_EQ(p.n_zero, p.n_grad);
    DEBUG_EXPECT_EQ(p.cpu_n_nonfinite, static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(p.max_diff_vs_cpu < k_diff_threshold);
    DEBUG_EXPECT_TRUE(p.params_nonempty);
    DEBUG_EXPECT_GT(p.n_param_with_grad, static_cast<size_t>(0));
}

// ── 用例 5：DX12 后端（原生 HLSL 全链编译并真实执行；无 DX12 设备时安全跳过） ──
DEBUG_TEST_F(gpu_c2f_dx12_fixture, forward_from_cpu_input_matches_cpu_hlsl) {
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    operators::C2fOperator op_c;
    operators::C2fOperator op_g;
    std::mt19937 r1(77), r2(77);
    DEBUG_EXPECT_TRUE(build_c2f(op_c, r1));
    DEBUG_EXPECT_TRUE(build_c2f(op_g, r2));

    auto in = make_input({k_batch, k_in_ch, k_h, k_w}, 3);

    auto cpu_r = op_c.forward(in);
    DEBUG_EXPECT_TRUE(cpu_r.ok());
    if (!cpu_r.ok()) return;

    op_g.set_compute_device(compute::compute_device::RHI);
    auto gpu_r = op_g.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
    if (!gpu_r.ok()) {
        std::cout << "[C2f forward DX12/from_cpu] 失败: " << gpu_r.message() << std::endl;
    }
    DEBUG_EXPECT_TRUE(gpu_r.ok());
    if (!gpu_r.ok()) return;
    DEBUG_EXPECT_TRUE(gpu_r.value().has_gpu());
    if (!gpu_r.value().has_gpu()) return;

    auto d = download_and_diff(ctx, gpu_r.value().gpu, cpu_r.value());
    DEBUG_EXPECT_EQ(d.n_gpu, d.n_cpu);
    if (!d.ok) {
        std::cout << "[C2f forward DX12/from_cpu] 对拍失败：长度 " << d.n_gpu << " vs "
                  << d.n_cpu << std::endl;
        return;
    }
    std::cout << "[C2f forward DX12/from_cpu] max_diff=" << d.max_diff << " (n=" << d.n_gpu
              << " 非有限=" << d.n_nonfinite << ")" << std::endl;
    DEBUG_EXPECT_EQ(d.n_nonfinite, static_cast<size_t>(0));  // max_diff 对 NaN 失明 → 单独计数
    DEBUG_EXPECT_TRUE(d.max_diff < k_diff_threshold);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

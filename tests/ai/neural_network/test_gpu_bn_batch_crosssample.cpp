// test_gpu_bn_batch_crosssample.cpp - DX12 BatchNorm 训练态「批内跨样本依赖」定案测试
//
// 背景（唯一要回答的问题）：
//   YOLOv8 多图训练「模型不学」（单图过拟合正常、CPU 四算子 batch=4 对拍全绿），
//   关键分界线是 batch=1 能学 / batch>1 不学 ⇒ 最可疑的是批内跨样本依赖，
//   而全网络唯一有跨样本依赖的层是 BatchNorm 的 training 模式统计。
//   此前所有 batch 测试都在 CPU 路径，实际训练走 DX12 GPU 路径 ⇒ CPU 对拍通过
//   不能保证 DX12 BN training 行为正确。
//
// 定案问题：
//   DX12 上 BN 在 training 模式下，batch 内样本的输出是否真的互相影响？
//   影响方式与 CPU 一致吗？
//
// 判据（定性行为模式，非高精度对拍）：
//   1) batch=[x1,x1]（同一数据复制两份）DX12 前向 → y1_a, y1_b：
//      training 正确则 y1_a == y1_b（共享同一批统计 + 输入相同 ⇒ 近逐位一致，阈 1e-5）
//   2) batch=[x1,x2]（不同数据）DX12 前向 → y1', y2'：
//      y1' 与 y1_a 不同（>1e-3，实测标定见下）⇒ BN 确实用了 batch 统计（样本互相影响）
//      y1' 与 y1_a 完全相同 ⇒ BN 退化（per-sample 统计 / 没进 training / 缓存单样本统计）
//        —— 即定案的「坏结果」，本用例保留红
//   3) CPU 对照（已知正确的参照系）：同样两组 batch 走 CPU forward，断言
//      「重复样本一致 + 混样本变化」的模式与 DX12 相同，且 DX12 与 CPU 数值对拍 <1e-3
//   4) 三值互异交叉断言（区分三种可能的统计口径）：
//      - training batch 统计（正确）  : DX12 batch=[x1,x2] 的 y1'
//      - per-sample 统计（退化假设） : CPU batch=[x1] 训练态输出（= 只用 x1 自身统计）
//      - eval running 统计（未进训练态假设）: CPU 推理态 batch=[x1] 输出（running 初始 mean=0,var=1）
//      三者两两 >1e-3 才能证明 y1' 落在「training batch 统计」假设上
//
// 阈值依据（实测标定，运行输出全量 max_diff 供人工判读）：
//   - 同批内重复样本: 共享同一份 mean/var 缓冲 + 输入相同 ⇒ 期望近逐位，取 1e-5
//   - 混样本变化 / 三值互异: x1、x2 为独立 seed 均匀随机（[-1,1)，每通道 18 样本），
//     混合均值与单样本均值差为 O(σ/√n) 量级、输出经 gamma 缩放 ⇒ 变化量级 ≫1e-3；
//     若实测变化极小，数值本身即结论（如实报告）
//   - DX12 vs CPU 数值对拍: 沿用 test_gpu_batch_norm 惯例 1e-3
//
// DX12 不可用处理: 跟 test_gpu_batch_norm 惯例——打印「[跳过]」+ DEBUG_EXPECT_TRUE(true)
//   守卫返回（CPU 参照组仍完整执行，GPU 断言不假红也不假绿；报告须写明跳过）。
//
// 编译：cmake --build build --config Release --target test_gpu_bn_batch_crosssample
// 运行：build/tests/Release/neural_network/test_gpu_bn_batch_crosssample.exe

#include "rhi/force_register_all.h"
#include "debug/test.hpp"
#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <string>
#include <vector>

using namespace AI::neural_network;

// ── 阈值（见文件头注释的标定依据）──
static constexpr float k_identical_threshold = 1e-5f;   // 同批重复样本一致性（近逐位）
static constexpr float k_pattern_threshold   = 1e-3f;   // 「变化/互异」的显著性下限
static constexpr float k_gput_cpu_threshold  = 1e-3f;   // DX12 vs CPU 数值对拍（沿用既有惯例）

static constexpr size_t kC = 4;
static constexpr size_t kH = 6;
static constexpr size_t kW = 3;
static const std::vector<size_t> k_sample_shape = {1, kC, kH, kW};          // 单样本
static const std::vector<size_t> k_batch_shape  = {2, kC, kH, kW};          // batch=2
static constexpr size_t k_sample_elems = kC * kH * kW;                      // 72

// 随机输入（与 test_gpu_batch_norm 同款：[-1,1) 均匀量化）
static Tensor make_input(const std::vector<size_t>& shape, unsigned seed) {
    Tensor t(shape);
    std::mt19937 rng(seed);
    for (size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = (static_cast<float>(rng() % 2000) / 1000.0f) - 1.0f;
    }
    return t;
}

// 把两份单样本拼成 batch（NCHW 连续、N 主序）
static Tensor make_batch(const Tensor& s0, const Tensor& s1) {
    Tensor b(k_batch_shape);
    std::copy(s0.data(), s0.data() + k_sample_elems, b.data());
    std::copy(s1.data(), s1.data() + k_sample_elems, b.data() + k_sample_elems);
    return b;
}

// 取 batch 输出第 n 个样本的切片
static const float* sample_ptr(const float* out, size_t n) { return out + n * k_sample_elems; }

// 两个样本切片间 / 两个缓冲间的最大绝对差
static float max_diff(const float* a, const float* b, size_t n = k_sample_elems) {
    float md = 0.0f;
    for (size_t i = 0; i < n; ++i) md = std::max(md, std::fabs(a[i] - b[i]));
    return md;
}

// CPU 前向（每次全新算子 ⇒ gamma=1/beta=0/running 恒等初始，互不污染）
// train=true  训练态 batch 统计（batch=[x1] 时等价于「per-sample 统计」假设）
// train=false 推理态 running 统计（初始 mean=0,var=1，等价于「未进训练态」假设）
static Tensor cpu_forward(const Tensor& in, bool train, const char* what) {
    operators::BatchNormOperator op(kC);
    op.set_training(train);
    auto r = op.forward(in);
    DEBUG_EXPECT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[CPU] " << what << " 前向失败: " << r.message() << std::endl;
        return Tensor();
    }
    return r.value();
}

// ── 核心测试体：CPU 参照组（恒执行）+ DX12 实验组（不可用则跳过）──
static void run_crosssample(const char* tag) {
    // ================= 1. 构造输入 =================
    const Tensor x1 = make_input(k_sample_shape, 11);   // 样本 1
    const Tensor x2 = make_input(k_sample_shape, 29);   // 样本 2（独立 seed）
    const Tensor batch_id  = make_batch(x1, x1);        // batch=[x1,x1] 重复样本
    const Tensor batch_mix = make_batch(x1, x2);        // batch=[x1,x2] 混样本

    // 输入自检：x1、x2 必须确实不同，否则全部「混样本变化」门禁空转
    const float x_gap = max_diff(x1.data(), x2.data(), k_sample_elems);
    std::cout << "[" << tag << "] 输入自检: x1 vs x2 max_diff=" << x_gap << std::endl;
    DEBUG_EXPECT_TRUE(x_gap > k_pattern_threshold);

    // ================= 2. CPU 参照组（已知正确） =================
    const Tensor cy_id  = cpu_forward(batch_id,  true,  "batch[x1,x1]训练");
    const Tensor cy_mix = cpu_forward(batch_mix, true,  "batch[x1,x2]训练");
    const Tensor cy_sgl = cpu_forward(x1,        true,  "batch=[x1]训练");
    const Tensor cy_evl = cpu_forward(x1,        false, "batch=[x1]推理(running恒等)");
    if (cy_id.size() == 0) return;   // cpu_forward 已报错，避免后续越界

    const float* cy_id_a  = sample_ptr(cy_id.data(),  0);
    const float* cy_id_b  = sample_ptr(cy_id.data(),  1);
    const float* cy_mix0  = sample_ptr(cy_mix.data(), 0);
    const float* cy_mix1  = sample_ptr(cy_mix.data(), 1);

    // CPU 判据 a: 重复样本一致
    const float cpu_id_diff = max_diff(cy_id_a, cy_id_b);
    // CPU 判据 b: 混样本后 y1' ≠ 重复批的 y1_a（CPU 用了 batch 统计）
    const float cpu_mix_diff = max_diff(cy_mix0, cy_id_a);
    // CPU 判据 c: 重复批统计 ≈ 单样本统计（有偏方差下数学上同值，仅浮点求和序噪声）
    const float cpu_id_vs_sgl = max_diff(cy_id_a, cy_sgl.data());
    // 三值互异（参照系自检: per-sample / eval running / 混样本 training 三口径可区分）
    const float cpu_persample_vs_eval = max_diff(cy_sgl.data(), cy_evl.data());

    std::cout << "[" << tag << "] CPU: 重复样本 y1_a vs y1_b max_diff=" << cpu_id_diff
              << "（期望≤" << k_identical_threshold << "）" << std::endl;
    std::cout << "[" << tag << "] CPU: 混样本 y1' vs 重复批 y1_a max_diff=" << cpu_mix_diff
              << "（期望>" << k_pattern_threshold << "，batch统计生效）" << std::endl;
    std::cout << "[" << tag << "] CPU: 重复批 y1_a vs 单样本 y1 max_diff=" << cpu_id_vs_sgl
              << "（有偏方差下应≈0）" << std::endl;
    std::cout << "[" << tag << "] CPU: 三值参照 per-sample vs eval-running max_diff="
              << cpu_persample_vs_eval << "（须>" << k_pattern_threshold << "，否则三值判据无区分力）"
              << std::endl;

    DEBUG_EXPECT_TRUE(cpu_id_diff  <= k_identical_threshold);
    DEBUG_EXPECT_TRUE(cpu_mix_diff >  k_pattern_threshold);
    DEBUG_EXPECT_TRUE(cpu_persample_vs_eval > k_pattern_threshold);
    // 防全零假绿：输出必须有真实量级
    float cy_absmax = 0.0f;
    for (size_t i = 0; i < cy_mix.size(); ++i)
        cy_absmax = std::max(cy_absmax, std::fabs(cy_mix.data()[i]));
    std::cout << "[" << tag << "] CPU: 混样本输出 |y|max=" << cy_absmax << std::endl;
    DEBUG_EXPECT_TRUE(cy_absmax > 0.0f);

    // ================= 3. DX12 实验组 =================
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() || ctx.backend() != rhi::backend_type::directx12) {
        std::cout << "[跳过] DX12 后端不可用——仅完成 CPU 参照组，"
                  << "定案问题（DX12 BN training 批内跨样本依赖）无法判定" << std::endl;
        DEBUG_EXPECT_TRUE(true);
        return;
    }

    // 下载 GPU 输出并取样本切片（fresh op ⇒ 状态隔离）
    auto gpu_forward = [&](const Tensor& in, bool train, std::vector<float>& out_storage,
                           const char* what) -> bool {
        operators::BatchNormOperator op(kC);
        op.set_training(train);
        op.set_compute_device(compute::compute_device::RHI);
        auto gr = op.forward_device(gpu::ComputeInput::from_cpu(in, LayoutKind::image));
        DEBUG_EXPECT_TRUE(gr.ok());
        if (!gr.ok()) {
            std::cout << "[DX12] " << what << " 前向失败: " << gr.message() << std::endl;
            return false;
        }
        DEBUG_EXPECT_TRUE(gr.value().has_gpu());
        auto gt = gr.value().gpu.share_buffer();
        DEBUG_EXPECT_TRUE(ctx.download_from_gpu(gt));
        out_storage.assign(gt.host_data().begin(), gt.host_data().end());
        DEBUG_EXPECT_EQ(out_storage.size(), in.size());
        return true;
    };

    std::vector<float> gy_id, gy_mix;
    if (!gpu_forward(batch_id,  true, gy_id,  "batch[x1,x1]训练")) return;
    if (!gpu_forward(batch_mix, true, gy_mix, "batch[x1,x2]训练")) return;

    const float* gy_id_a = sample_ptr(gy_id.data(),  0);
    const float* gy_id_b = sample_ptr(gy_id.data(),  1);
    const float* gy_mix0 = sample_ptr(gy_mix.data(), 0);
    const float* gy_mix1 = sample_ptr(gy_mix.data(), 1);

    // ── DX12 判据 1: 重复样本一致（同批共享统计 + 输入同 ⇒ 近逐位）──
    const float dx_id_diff = max_diff(gy_id_a, gy_id_b);
    std::cout << "[" << tag << "] DX12: 重复样本 y1_a vs y1_b max_diff=" << dx_id_diff
              << "（期望≤" << k_identical_threshold << "）" << std::endl;
    DEBUG_EXPECT_TRUE(dx_id_diff <= k_identical_threshold);

    // ── DX12 判据 2（定案核心）: 混样本后 y1' ≠ y1_a ⇒ batch 统计生效 ──
    const float dx_mix_diff = max_diff(gy_mix0, gy_id_a);
    std::cout << "[" << tag << "] DX12: 混样本 y1' vs 重复批 y1_a max_diff=" << dx_mix_diff
              << "（期望>" << k_pattern_threshold
              << "；若≤则 BN 退化 = 定案坏结果）" << std::endl;
    DEBUG_EXPECT_TRUE(dx_mix_diff > k_pattern_threshold);

    // ── DX12 判据 3: 与 CPU 行为模式一致 + 数值对拍 ──
    const float dx_vs_cpu_id  = max_diff(gy_id_a,  cy_id_a);
    const float dx_vs_cpu_m0  = max_diff(gy_mix0,  cy_mix0);
    const float dx_vs_cpu_m1  = max_diff(gy_mix1,  cy_mix1);
    std::cout << "[" << tag << "] DX12 vs CPU: 重复批 y1_a max_diff=" << dx_vs_cpu_id
              << "（期望<" << k_gput_cpu_threshold << "）" << std::endl;
    std::cout << "[" << tag << "] DX12 vs CPU: 混样本 y1' max_diff=" << dx_vs_cpu_m0
              << "（期望<" << k_gput_cpu_threshold << "）" << std::endl;
    std::cout << "[" << tag << "] DX12 vs CPU: 混样本 y2' max_diff=" << dx_vs_cpu_m1
              << "（期望<" << k_gput_cpu_threshold << "）" << std::endl;
    DEBUG_EXPECT_TRUE(dx_vs_cpu_id < k_gput_cpu_threshold);
    DEBUG_EXPECT_TRUE(dx_vs_cpu_m0 < k_gput_cpu_threshold);
    DEBUG_EXPECT_TRUE(dx_vs_cpu_m1 < k_gput_cpu_threshold);

    // ── DX12 判据 4: 三值互异（区分 training batch 统计 / per-sample / eval running）──
    // ① y1' ≠ per-sample 统计（= CPU batch=[x1] 训练态输出）
    const float d_persample = max_diff(gy_mix0, cy_sgl.data());
    // ② y1' ≠ eval running 统计（= CPU batch=[x1] 推理态输出，running 恒等初始）
    const float d_eval = max_diff(gy_mix0, cy_evl.data());
    // ③ 交叉断言: 重复批 y1_a ≈ CPU 单样本输出（同统计口径：有偏方差下 [x1,x1] 统计 == [x1] 统计）
    const float d_id_vs_sgl = max_diff(gy_id_a, cy_sgl.data());
    std::cout << "[" << tag << "] DX12 三值判据: 混样本 y1' vs per-sample 假设 max_diff="
              << d_persample << "（期望>" << k_pattern_threshold << "）" << std::endl;
    std::cout << "[" << tag << "] DX12 三值判据: 混样本 y1' vs eval-running 假设 max_diff="
              << d_eval << "（期望>" << k_pattern_threshold << "）" << std::endl;
    std::cout << "[" << tag << "] DX12 交叉断言: 重复批 y1_a vs CPU 单样本 max_diff="
              << d_id_vs_sgl << "（期望<" << k_gput_cpu_threshold << "，同统计口径）" << std::endl;
    DEBUG_EXPECT_TRUE(d_persample > k_pattern_threshold);
    DEBUG_EXPECT_TRUE(d_eval      > k_pattern_threshold);
    DEBUG_EXPECT_TRUE(d_id_vs_sgl < k_gput_cpu_threshold);

    std::cout << "[" << tag << "] 模式比对: CPU 混样本变化=" << cpu_mix_diff
              << " / DX12 混样本变化=" << dx_mix_diff
              << "（两者均>" << k_pattern_threshold << " ⇒ 行为模式一致）" << std::endl;
}

// ==============================================================================
// DX12 夹具（训练实际后端；无 DX12 设备时用例内安全跳过）
// ==============================================================================
class gpu_bn_crosssample_dx12_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        compute::compute_context::instance().initialize(rhi::backend_type::directx12);
    }
    void tear_down() override {
        compute::compute_context::instance().shutdown();
    }
};

DEBUG_TEST_F(gpu_bn_crosssample_dx12_fixture, bn_training_crosssample_dx12_vs_cpu) {
    run_crosssample("BN批内跨样本(DX12)");
}

// ==============================================================================
// 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    ensure_built_in_registered();
    return debug::test::run_all_tests();
}

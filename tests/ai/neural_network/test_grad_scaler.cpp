// test_grad_scaler.cpp - fp16/fp32 混合精度 P1「loss scaling 先行」单测
//
// 覆盖（方案 docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md
// §9.2④ 四用例 + §10 P1 测试门 + P2-③ CPU 告警用例在 test_dag_trainer 内）：
//   1 OFF 轨恒等：configure(enabled=false) ⇒ S≡1——scale_buffer 对 denormal/±inf/NaN
//     位级不动（bit 比对）、unscale_and_check 零触碰直返 true（含全管线短路语义）；
//   2 微梯度下溢抬起：1e-8 经 fp16 round-trip 归零 → ×S 后 round-trip 非零且在
//     half 半 ulp 包络（2^-11）内 → ÷S 还原**位级**等于原值（S=2 幂精确）；
//   3 注入 inf/NaN → 丢步：返回 false、**全部** Parameter::grad 置零（不只坏的那块）、
//     S 减半、连续健康计数清零；
//   4 连续健康步 S 翻倍：达 growth_interval 才翻倍、中断重置、上限 2^24 封顶；
//   5 S 衰减下限 1 后扫描/增长保持（防 ON 轨卡死在 S=1——grad_scaler.h 设计注记）；
//   6 max_grad_norm 语义回归：人为 ×65536 缩放后经解除点 ÷S 再 step，
//     权重与「未缩放直接 step」**位级一致**；漏掉 ÷S 的反臂必须漂移（区分力）。
//
// 框架：debug::test fixture + DEBUG_EXPECT_*；纯 CPU 快测（S 机制与设备解耦，
// 不碰数据集、不初始化 GPU——P1 与 fp16 解耦的可测性正是本文件的存在理由）。

#include "debug/test.hpp"
#include "AI/neural_network/training/grad_scaler.h"
#include "AI/neural_network/training/optimizer.h"
#include "AI/neural_network/core/fp16.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>

using namespace AI::neural_network;
using AI::neural_network::training::internal::GradScaler;

class grad_scaler_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

namespace {

// 位级比对（NaN/±0/denormal 一律可判）
bool bits_equal(float a, float b) {
    uint32_t xa, xb;
    std::memcpy(&xa, &a, sizeof(xa));
    std::memcpy(&xb, &b, sizeof(xb));
    return xa == xb;
}

// 造一块带「病态值」的梯度（denormal / +inf / NaN / -0 / 普通值）
core::aligned_vector<float> make_pathological_grad() {
    core::aligned_vector<float> g;
    g.push_back(std::numeric_limits<float>::denorm_min());          // 1e-45 级 denormal
    g.push_back(std::numeric_limits<float>::infinity());            // +inf
    g.push_back(std::numeric_limits<float>::quiet_NaN());           // NaN
    g.push_back(-0.0f);                                             // 负零（符号位敏感）
    g.push_back(1.5f);                                              // 普通值
    return g;
}

// 用「有限健康梯度」填满参数（供健康步驱动）
void fill_finite_grad(AI::neural_network::Parameter& p, float base) {
    auto& g = p.grad();
    for (size_t i = 0; i < g.size(); ++i) g[i] = base + static_cast<float>(i);
}

// 造一块参数（值 + 同长梯度初值）
AI::neural_network::Parameter make_param(size_t n, float weight0,
                                         const std::vector<float>& grad_init) {
    std::vector<float> w(n, weight0);
    AI::neural_network::Parameter p(Tensor({n}, w));
    p.grad() = core::aligned_vector<float>(grad_init.begin(), grad_init.end());
    return p;
}

} // namespace

// ==============================================================================
// 用例 1：OFF 轨 S≡1 恒等（硬约束 1：autocast=0 短路、位级铁律）
// ==============================================================================
DEBUG_TEST_F(grad_scaler_fixture, off_track_scale1_identity) {
    GradScaler sc;
    sc.configure(/*loss_scale_init=*/0.0f, /*growth_interval=*/0, /*enabled=*/false);
    DEBUG_EXPECT_FALSE(sc.enabled());
    DEBUG_EXPECT_TRUE(sc.scale() == 1.0f);
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 0);

    // ① scale_buffer：病态梯度序列位级不动（若有人偷做 ×1 之外的运算/改序，bit 比对必红）
    core::aligned_vector<float> g = make_pathological_grad();
    core::aligned_vector<float> g_ref = g;
    sc.scale_buffer(g);
    DEBUG_EXPECT_EQ(g.size(), g_ref.size());
    for (size_t i = 0; i < g.size(); ++i) {
        DEBUG_EXPECT_TRUE(bits_equal(g[i], g_ref[i]));
    }

    // ② 指针重载同样位级不动
    float arr[3] = {std::numeric_limits<float>::denorm_min(), -0.0f, 42.0f};
    float arr_ref[3] = {arr[0], arr[1], arr[2]};
    sc.scale_buffer(arr, 3);
    for (int i = 0; i < 3; ++i) DEBUG_EXPECT_TRUE(bits_equal(arr[i], arr_ref[i]));

    // ③ unscale_and_check：enabled=false ⇒ 直返 true 且零触碰（NaN 梯度保持原样）
    Parameter p = make_param(3, 1.0f,
        {std::numeric_limits<float>::quiet_NaN(),
         std::numeric_limits<float>::infinity(), 7.0f});
    std::vector<Parameter*> params{&p};
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(std::isnan(p.grad()[0]));
    DEBUG_EXPECT_TRUE(std::isinf(p.grad()[1]));
    DEBUG_EXPECT_TRUE(p.grad()[2] == 7.0f);
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 0);
    DEBUG_EXPECT_TRUE(sc.scale() == 1.0f);
}

// ==============================================================================
// 用例 2：微梯度下溢抬起（§9.2④-1，纯 fp32 模拟：×S → fp16 round-trip → ÷S）
// ==============================================================================
DEBUG_TEST_F(grad_scaler_fixture, micro_grad_underflow_lifted_by_scale) {
    GradScaler sc;
    sc.configure(0.0f, 0, true);            // 默认 S=65536
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);

    // P2-3 防护：非有限 / 超上限 / <1 的 init 归一到默认（防 inf×S 永久丢步死锁）
    sc.configure(std::numeric_limits<float>::infinity(), 0, true);
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    sc.configure(std::numeric_limits<float>::quiet_NaN(), 0, true);
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    sc.configure(GradScaler::kMaxScale * 2.0f, 0, true);
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    sc.configure(0.5f, 0, true);            // <1 倒挂拒收
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    sc.configure(0.0f, 0, true);            // 回到正常默认，继续主用例
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);

    const float tiny = 1.0e-8f;             // < fp16 最小非规格数 5.96e-8 ⇒ 直通必归零

    // ① 未缩放：fp16 round-trip 归零（下溢实证）
    float rt_plain = core::half_bits_to_float(core::float_to_half_bits(tiny));
    DEBUG_EXPECT_TRUE(rt_plain == 0.0f);

    // ② ×S 抬起：65536 为 2 的幂 ⇒ 乘法位级精确；round-trip 非零且在 half 半 ulp 包络内
    core::aligned_vector<float> g(1, tiny);
    sc.scale_buffer(g);
    DEBUG_EXPECT_TRUE(g[0] == 65536.0f * tiny);   // 位级精确（2 幂缩放）
    float rt_scaled = core::half_bits_to_float(core::float_to_half_bits(g[0]));
    DEBUG_EXPECT_TRUE(rt_scaled != 0.0f);                              // 不再下溢
    const float envelope = g[0] * 4.8828125e-4f + 1e-12f;              // 2^-11 半 ulp 包络
    DEBUG_EXPECT_TRUE(std::fabs(rt_scaled - g[0]) <= envelope);

    // ③ ÷S 还原：把「已被 fp16 抬起过的量级」按真值恢复（本阶段无 fp16 链，
    //    缩放→解除整链在 fp32 内应位级还原原值 1e-8）
    Parameter p = make_param(1, 0.0f, {g[0]});
    std::vector<Parameter*> params{&p};
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(p.grad()[0] == tiny);        // 位级还原
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 1);        // 该步记为健康
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);     // 未达增长门槛，S 不变
}

// ==============================================================================
// 用例 3：注入 inf/NaN → 丢步 + S 减半（§9.2④-2）
// ==============================================================================
DEBUG_TEST_F(grad_scaler_fixture, inf_drops_step_and_halves_scale) {
    GradScaler sc;
    sc.configure(0.0f, /*growth_interval=*/5, true);
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);

    // 先走两步健康（确认失败会把计数清零）
    {
        Parameter hp = make_param(2, 0.0f, {1.0f, 2.0f});
        std::vector<Parameter*> hpv{&hp};
        DEBUG_EXPECT_TRUE(sc.unscale_and_check(hpv));
        DEBUG_EXPECT_TRUE(sc.unscale_and_check(hpv));
        DEBUG_EXPECT_EQ(sc.healthy_steps(), 2);
        DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    }

    // ① inf 注入（模拟 fp16 反向链溢出回 fp32）：丢步 + 减半 + 计数清零
    Parameter p1 = make_param(3, 1.0f, {1.0f, std::numeric_limits<float>::infinity(), 3.0f});
    Parameter p2 = make_param(2, 2.0f, {4.0f, 5.0f});   // 自身健康，但同批连坐
    std::vector<Parameter*> params{&p1, &p2};
    DEBUG_EXPECT_FALSE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.scale() == 32768.0f);
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 0);
    // 丢步语义：**全部**梯度置零（不只坏参数——整步作废），长度保持
    DEBUG_EXPECT_EQ(p1.grad().size(), static_cast<size_t>(3));
    DEBUG_EXPECT_EQ(p2.grad().size(), static_cast<size_t>(2));
    for (float v : p1.grad()) DEBUG_EXPECT_TRUE(v == 0.0f);
    for (float v : p2.grad()) DEBUG_EXPECT_TRUE(v == 0.0f);

    // ② NaN 注入：同款丢步（÷S 不会把 NaN 洗白）
    Parameter pn = make_param(2, 1.0f, {std::numeric_limits<float>::quiet_NaN(), 1.0f});
    std::vector<Parameter*> pnv{&pn};
    DEBUG_EXPECT_FALSE(sc.unscale_and_check(pnv));
    DEBUG_EXPECT_TRUE(sc.scale() == 16384.0f);
    for (float v : pn.grad()) DEBUG_EXPECT_TRUE(v == 0.0f);
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 0);

    // ③ 恢复健康后回到正轨：计数重新累积，S 不再掉
    Parameter okp = make_param(2, 1.0f, {0.5f, 0.25f});
    std::vector<Parameter*> okv{&okp};
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(okv));
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 1);
    DEBUG_EXPECT_TRUE(sc.scale() == 16384.0f);
}

// ==============================================================================
// 用例 4：连续健康步 S 翻倍（§9.2④-3）：达门槛才翻、中断重置、2^24 封顶
// ==============================================================================
DEBUG_TEST_F(grad_scaler_fixture, healthy_steps_grow_scale_with_cap) {
    Parameter p = make_param(2, 0.0f, {0.1f, 0.2f});
    std::vector<Parameter*> params{&p};

    GradScaler sc;
    sc.configure(0.0f, /*growth_interval=*/3, true);
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);

    // ① 未达门槛不翻：第 1、2 步保持；第 3 步翻倍并清零计数
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.scale() == 131072.0f);
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 0);

    // ② 中断重置：2 健康 + 1 失败 + 2 健康 ⇒ 仍不翻（第 3 次健康才翻）
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 2);
    Parameter bad = make_param(2, 0.0f, {std::numeric_limits<float>::infinity(), 1.0f});
    std::vector<Parameter*> badv{&bad};
    DEBUG_EXPECT_FALSE(sc.unscale_and_check(badv));
    DEBUG_EXPECT_EQ(sc.healthy_steps(), 0);
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);     // 131072 → 65536
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.scale() == 65536.0f);     // 2/3 健康，不翻
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(sc.scale() == 131072.0f);    // 3/3 健康，翻

    // ③ 2^24 封顶：初值即上限，健康翻倍请求被钳制不越界
    GradScaler cap;
    cap.configure(/*loss_scale_init=*/16777216.0f, /*growth_interval=*/1, true);
    DEBUG_EXPECT_TRUE(cap.scale() == 16777216.0f);
    DEBUG_EXPECT_TRUE(cap.unscale_and_check(params));
    DEBUG_EXPECT_TRUE(cap.scale() == 16777216.0f); // 不涨到 2^25
}

// ==============================================================================
// 用例 5：S 衰减到下限 1 后，ON 轨扫描/增长保持（防卡死；grad_scaler.h 设计注记）
// 行为链：4→2→1（下限）→ 连败停在 1 → S==1 仍扫描（连败可判）→ 连续健康翻回 2
// ==============================================================================
DEBUG_TEST_F(grad_scaler_fixture, scale_floor_keeps_scan_and_recovery) {
    GradScaler sc;
    sc.configure(/*loss_scale_init=*/4.0f, /*growth_interval=*/2, true);

    // 连败衰减到下限 1
    // 注意：丢步会把该参数梯度清零 ⇒ 每次调用前重新注入 inf，否则第二次起读到
    // 全零（有限）会走健康分支——这不是 scaler 缺陷，是丢步语义本身。
    auto fail_once = [&](Parameter& bad) {
        bad.grad()[0] = std::numeric_limits<float>::infinity();
        std::vector<Parameter*> v{&bad};
        return sc.unscale_and_check(v);
    };
    Parameter bad = make_param(1, 0.0f, {std::numeric_limits<float>::infinity()});
    DEBUG_EXPECT_FALSE(fail_once(bad));   // 4 → 2
    DEBUG_EXPECT_TRUE(sc.scale() == 2.0f);
    DEBUG_EXPECT_FALSE(fail_once(bad));   // 2 → 1（下限）
    DEBUG_EXPECT_TRUE(sc.scale() == 1.0f);
    DEBUG_EXPECT_FALSE(fail_once(bad));   // 已在 1：连败不再下探（下限守住）
    DEBUG_EXPECT_TRUE(sc.scale() == 1.0f);

    // S==1 且 enabled：÷S 短路但扫描仍在——NaN 依然判出丢步（不走 fail_once，
    // 直接注入 NaN 验证「扫描在 S==1 不被短路」）
    Parameter bad2 = make_param(1, 0.0f, {std::numeric_limits<float>::quiet_NaN()});
    std::vector<Parameter*> bad2v{&bad2};
    DEBUG_EXPECT_FALSE(sc.unscale_and_check(bad2v));
    DEBUG_EXPECT_TRUE(sc.scale() == 1.0f);
    for (float v : bad2.grad()) DEBUG_EXPECT_TRUE(v == 0.0f);

    // 连续健康 2 步 → 从 1 翻回 2（若扫描随 S==1 短路，此步永不可达 = 死锁）
    Parameter ok = make_param(1, 0.0f, {0.5f});
    std::vector<Parameter*> okv{&ok};
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(okv));
    DEBUG_EXPECT_TRUE(sc.scale() == 1.0f);          // 1/2 健康
    DEBUG_EXPECT_TRUE(sc.unscale_and_check(okv));
    DEBUG_EXPECT_TRUE(sc.scale() == 2.0f);          // 2/2 健康 → 翻倍恢复
}

// ==============================================================================
// 用例 6：max_grad_norm 语义回归（§9.2④-4 + §4.2 硬理由）
// 人为 ×65536 缩放 → 解除点 ÷S → step，权重与「未缩放直接 step」位级一致；
// 漏掉 ÷S 的反臂（直接拿 ×S 梯度 step）必须漂移 ⇒ 本用例有区分力、非假绿。
// ==============================================================================
DEBUG_TEST_F(grad_scaler_fixture, max_grad_norm_semantics_stable_after_unscale) {
    using training::Optimizer;
    using training::OptimizerConfig;
    using training::OptimizerKind;

    // 统一优化器配置：SGD 无动量、无权重衰减，只留 max_grad_norm 一个变量
    auto make_cfg = [](float max_norm) {
        OptimizerConfig oc;
        oc.kind = OptimizerKind::SGD;
        oc.learning_rate = 0.1f;
        oc.momentum = 0.0f;
        oc.weight_decay = 0.0f;
        oc.max_grad_norm = max_norm;
        return oc;
    };

    // 一条臂：(初值, 梯度, 是否经 scaler ×S→÷S, 是否漏解除) → 返回 step 后权重对
    auto run_arm = [&](float w0, const std::vector<float>& grad,
                       bool through_scaler, float max_norm,
                       std::vector<float>& w_out, std::vector<float>& g_out) {
        Parameter p(Tensor({grad.size()}, std::vector<float>(grad.size(), w0)));
        p.grad() = core::aligned_vector<float>(grad.begin(), grad.end());
        if (through_scaler) {
            GradScaler sc;
            sc.configure(0.0f, 0, true);            // S=65536
            sc.scale_buffer(p.grad());              // 缩放点
            // 解除点在 step 前（这里模拟调用方：true 才进 step）
            std::vector<Parameter*> params{&p};
            const bool go = sc.unscale_and_check(params);
            DEBUG_EXPECT_TRUE(go);                  // 有限梯度必须放行
            g_out.assign(p.grad().begin(), p.grad().end());
        }
        Optimizer opt(make_cfg(max_norm));
        (void)opt.add_parameters({&p});
        auto r = opt.step();
        DEBUG_EXPECT_TRUE(r.ok());
        w_out.assign(p.value().values().begin(), p.value().values().end());
        if (!through_scaler) g_out.assign(p.grad().begin(), p.grad().end());
    };

    // ── 场景 A：全局范数 5 > 阈值 1（裁剪生效）────────────────────────────
    // B 基准：原始梯度直接 step；A 臂：×S→÷S 后 step ⇒ 必须与 B 位级一致
    {
        std::vector<float> w_base, g_base, w_scaled, g_scaled;
        run_arm(10.0f, {3.0f, 4.0f}, /*through_scaler=*/false, 1.0f, w_base, g_base);
        run_arm(10.0f, {3.0f, 4.0f}, /*through_scaler=*/true,  1.0f, w_scaled, g_scaled);
        // ÷S 还原位级一致（裁剪阈值以真梯度范数计量 ⇒ 不随 S 漂移）
        DEBUG_EXPECT_TRUE(g_scaled[0] == g_base[0] && g_scaled[1] == g_base[1]);
        DEBUG_EXPECT_TRUE(w_scaled[0] == w_base[0] && w_scaled[1] == w_base[1]);
        std::cout << "[P1] 场景A(裁剪生效): base=" << w_base[0]
                  << " scaled=" << w_scaled[0] << " | 期望逐位相等" << std::endl;
    }

    // ── 场景 B：真梯度范数 0.5 < 阈值 1（基准臂不裁剪）──
    // 漏 ÷S 反臂：×65536 后范数=32768>1，裁剪会激活，但归一化后更新方向
    // 模长仍相对基准放大（残差 ×2：clip 出单位范数 vs 真梯度范数 0.5）⇒
    // 权重必漂移（9.97 vs 9.94），本用例对「解除缺失」有区分力、非假绿。
    // 正臂有 ÷S ⇒ 与基准位级一致。
    {
        const std::vector<float> grad{0.3f, 0.4f};   // 真范数 0.5 < 1：基准臂不裁剪
        std::vector<float> w_base, g_base, w_scaled, g_scaled, w_leak;
        run_arm(10.0f, grad, /*through_scaler=*/false, 1.0f, w_base, g_base);
        run_arm(10.0f, grad, /*through_scaler=*/true,  1.0f, w_scaled, g_scaled);

        // 漏解除反臂：×S 后不 ÷S 直接 step（模拟解除点缺失的缺陷形态）
        {
            Parameter p(Tensor({2}, std::vector<float>(2, 10.0f)));
            p.grad() = core::aligned_vector<float>(grad.begin(), grad.end());
            GradScaler sc;
            sc.configure(0.0f, 0, true);
            sc.scale_buffer(p.grad());               // ×65536
            Optimizer opt(make_cfg(1.0f));
            (void)opt.add_parameters({&p});
            auto r = opt.step();
            DEBUG_EXPECT_TRUE(r.ok());
            w_leak.assign(p.value().values().begin(), p.value().values().end());
        }

        // 正臂：位级一致（÷S 先于 step ⇒ 裁剪/更新语义与 OFF 完全相同）
        DEBUG_EXPECT_TRUE(g_scaled[0] == g_base[0] && g_scaled[1] == g_base[1]);
        DEBUG_EXPECT_TRUE(w_scaled[0] == w_base[0] && w_scaled[1] == w_base[1]);
        // 反臂：必须漂移（否则说明本用例没有区分力）
        DEBUG_EXPECT_TRUE(w_leak[0] != w_base[0]);
        std::cout << "[P1] 场景B(真范数0.5): base=" << w_base[0]
                  << " scaled=" << w_scaled[0]
                  << " 漏÷S反臂=" << w_leak[0]
                  << " | 期望 base==scaled 且 反臂漂移" << std::endl;
    }
}

// ==============================================================================
// main 入口
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

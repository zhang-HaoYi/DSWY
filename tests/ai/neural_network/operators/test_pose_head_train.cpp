// test_pose_head_train.cpp - pose_head 复合算子 CPU 训练态反向的数值梯度对拍
//
// 覆盖 T2：PoseHeadOperator::backward_multi 对三尺度输入的梯度与全部参数梯度（含
// 解码折叠 2*x+grid、vis sigmoid 的反向，以及 branch_depth-1 层 Conv-BN-SiLU + 1x1 尾
// conv 的逆序子链）。小尺寸确定性夹具，中心差分 vs 解析梯度逐参数张量抽样比对。

#include "debug/test.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/pose_head_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"

using namespace AI::neural_network;

namespace {

constexpr int kChannels = 9;  // K=3 -> 3K

float det_value(std::size_t seed) {
    // 确定性的小数值（不依赖随机库实现差异）
    return static_cast<float>(std::sin(static_cast<double>(seed) * 0.371 + 1.3) * 0.2);
}

void fill_deterministic(Tensor& t, std::size_t seed_base) {
    for (std::size_t i = 0; i < t.size(); ++i) {
        t.data()[i] = det_value(seed_base + i);
    }
}

struct Fixture {
    operators::PoseHeadOperator op;
    std::vector<Tensor> inputs;
    std::size_t anchors = 0;
    bool vis_logit_grad = false;  // true = vis 通道反向直通（logit 空间上游梯度）

    bool build() {
        ::AI::neural_network::ensure_built_in_registered();
        OperatorConfig cfg;
        cfg.type = "pose_head";
        cfg.name = "pose_head";
        cfg.params["kpt_channels"] = kChannels;
        cfg.params["kpt_shape"] = std::vector<int>{3, 3};
        cfg.params["strides"] = std::vector<int>{8, 16, 32};
        cfg.params["in_channels_list"] = std::vector<int>{4, 8, 16};
        cfg.params["decode_folded"] = true;
        cfg.params["branch_depth"] = 3;
        cfg.params["cbs_channels"] = std::vector<int>{4, 4, 9, 4, 4, 9, 4, 4, 9};
        cfg.params["kpt_vis_grad_logit_space"] = vis_logit_grad;
        auto setup_r = op.setup(cfg);
        if (!setup_r.ok()) {
            std::cout << "[pose-head] setup 失败: " << setup_r.message() << std::endl;
            return false;
        }
        op.set_training(true);
        // 三尺度输入 [1,C,H,W]
        inputs = {Tensor({1, 4, 8, 8}), Tensor({1, 8, 4, 4}), Tensor({1, 16, 2, 2})};
        std::size_t seed = 11;
        for (auto& t : inputs) {
            fill_deterministic(t, seed);
            seed += 1000;
        }
        anchors = 64 + 16 + 4;
        // 参数确定性初值
        std::size_t s = 500;
        for (Parameter* p : op.parameters()) {
            for (std::size_t i = 0; i < p->value().size(); ++i) {
                p->value().data()[i] = det_value(s + i);
            }
            p->zero_grad();
            s += 2000;
        }
        return true;
    }

    // L = Σ upstream * out（固定 upstream，线性读出）
    bool eval(const Tensor& upstream, float& loss) {
        auto out = op.forward_multi(inputs);
        if (!out.ok() || out.value().size() != upstream.size()) return false;
        double s = 0.0;
        for (std::size_t i = 0; i < out.value().size(); ++i) {
            s += static_cast<double>(out.value().data()[i]) *
                 static_cast<double>(upstream.data()[i]);
        }
        loss = static_cast<float>(s);
        return true;
    }

    // vis 通道直通模式的上游是 logit 空间梯度：读出 L = Σ up_xy*out_xy + Σ up_vis*logit(p)。
    bool eval_logit(const Tensor& upstream, float& loss) {
        auto out = op.forward_multi(inputs);
        if (!out.ok() || out.value().size() != upstream.size()) return false;
        double s = 0.0;
        const std::size_t kc = static_cast<std::size_t>(kChannels);
        for (std::size_t i = 0; i < out.value().size(); ++i) {
            const std::size_t c = i / anchors;
            const int dim = static_cast<int>(c % 3);
            const double val = static_cast<double>(out.value().data()[i]);
            double term = val;
            if (dim == 2) {
                if (!(val > 0.0) || !(val < 1.0)) return false;
                term = std::log(val / (1.0 - val));
            }
            s += static_cast<double>(upstream.data()[i]) * term;
        }
        (void)kc;
        loss = static_cast<float>(s);
        return true;
    }
};

} // namespace

DEBUG_TEST(pose_head_train, cpu_backward_matches_numeric) {
    Fixture fx;
    DEBUG_ASSERT_TRUE(fx.build());
    Tensor upstream({1, kChannels, fx.anchors});
    for (std::size_t i = 0; i < upstream.size(); ++i) {
        upstream.data()[i] = det_value(7000 + i);
    }
    for (Parameter* p : fx.op.parameters()) p->zero_grad();
    auto out = fx.op.forward_multi(fx.inputs);
    DEBUG_ASSERT_TRUE(out.ok());
    DEBUG_EXPECT_EQ(out.value().size(), static_cast<std::size_t>(kChannels) * fx.anchors);
    auto grads = fx.op.backward_multi(upstream);
    DEBUG_ASSERT_TRUE(grads.ok());
    DEBUG_EXPECT_EQ(grads.value().size(), fx.inputs.size());
    for (std::size_t s = 0; s < grads.value().size(); ++s) {
        DEBUG_EXPECT_EQ(grads.value()[s].size(), fx.inputs[s].size());
        for (float x : grads.value()[s].values()) {
            DEBUG_EXPECT_TRUE(std::isfinite(x));
        }
    }

    // 参数梯度：逐张量抽样中心差分
    const float eps = 5e-3f;
    std::size_t checked = 0;
    for (Parameter* p : fx.op.parameters()) {
        const std::size_t n = p->value().size();
        const std::size_t step = std::max<std::size_t>(1, n / 4);
        for (std::size_t idx = 0; idx < n; idx += step) {
            const float orig = p->value().data()[idx];
            float lp = 0.0f;
            float lm = 0.0f;
            p->value().data()[idx] = orig + eps;
            const bool okp = fx.eval(upstream, lp);
            p->value().data()[idx] = orig - eps;
            const bool okm = fx.eval(upstream, lm);
            p->value().data()[idx] = orig;
            DEBUG_ASSERT_TRUE(okp && okm);
            const float numeric = (lp - lm) / (2.0f * eps);
            const float analytic = p->grad()[idx];
            const float tol = 2e-2f * std::max(1.0f, std::fabs(numeric));
            DEBUG_EXPECT_TRUE(std::fabs(numeric - analytic) <= tol);
            if (std::fabs(numeric - analytic) > tol) {
                std::cout << "[pose-head-grad] idx=" << idx << " numeric=" << numeric
                          << " analytic=" << analytic << std::endl;
            }
            ++checked;
        }
    }
    DEBUG_EXPECT_TRUE(checked > 20);

    // 三尺度输入梯度：中心差分 vs backward_multi（此前只断言形状/有限）
    const float eps_in = 5e-3f;
    std::size_t checked_in = 0;
    for (std::size_t s = 0; s < fx.inputs.size(); ++s) {
        Tensor& in = fx.inputs[s];
        const std::size_t step = std::max<std::size_t>(1, in.size() / 8);
        for (std::size_t idx = 0; idx < in.size(); idx += step) {
            const float orig = in.data()[idx];
            float lp = 0.0f;
            float lm = 0.0f;
            in.data()[idx] = orig + eps_in;
            const bool okp = fx.eval(upstream, lp);
            in.data()[idx] = orig - eps_in;
            const bool okm = fx.eval(upstream, lm);
            in.data()[idx] = orig;
            DEBUG_ASSERT_TRUE(okp && okm);
            const float numeric = (lp - lm) / (2.0f * eps_in);
            const float analytic = grads.value()[s].data()[idx];
            const float tol = 3e-2f * std::max(1.0f, std::fabs(numeric));
            DEBUG_EXPECT_TRUE(std::fabs(numeric - analytic) <= tol);
            if (std::fabs(numeric - analytic) > tol) {
                std::cout << "[pose-head-in-grad] scale=" << s << " idx=" << idx
                          << " numeric=" << numeric << " analytic=" << analytic << std::endl;
            }
            ++checked_in;
        }
    }
    DEBUG_EXPECT_TRUE(checked_in > 20);
}

// vis 通道 logit 空间直通模式（训练 plan 注入 kpt_vis_grad_logit_space=1）：
// 上游是 p-v 形式的 logit 梯度，反向不再乘 v(1-v)；用 logit 读出做数值对拍。
DEBUG_TEST(pose_head_train, cpu_backward_logit_space_vis_matches_numeric) {
    Fixture fx;
    fx.vis_logit_grad = true;
    DEBUG_ASSERT_TRUE(fx.build());
    Tensor upstream({1, kChannels, fx.anchors});
    for (std::size_t i = 0; i < upstream.size(); ++i) {
        upstream.data()[i] = det_value(7100 + i);
    }
    for (Parameter* p : fx.op.parameters()) p->zero_grad();
    auto out = fx.op.forward_multi(fx.inputs);
    DEBUG_ASSERT_TRUE(out.ok());
    auto grads = fx.op.backward_multi(upstream);
    DEBUG_ASSERT_TRUE(grads.ok());
    const float eps = 5e-3f;
    std::size_t checked = 0;
    for (std::size_t s = 0; s < fx.inputs.size(); ++s) {
        Tensor& in = fx.inputs[s];
        const std::size_t step = std::max<std::size_t>(1, in.size() / 6);
        for (std::size_t idx = 0; idx < in.size(); idx += step) {
            const float orig = in.data()[idx];
            float lp = 0.0f;
            float lm = 0.0f;
            in.data()[idx] = orig + eps;
            const bool okp = fx.eval_logit(upstream, lp);
            in.data()[idx] = orig - eps;
            const bool okm = fx.eval_logit(upstream, lm);
            in.data()[idx] = orig;
            DEBUG_ASSERT_TRUE(okp && okm);
            const float numeric = (lp - lm) / (2.0f * eps);
            const float analytic = grads.value()[s].data()[idx];
            const float tol = 3e-2f * std::max(1.0f, std::fabs(numeric));
            DEBUG_EXPECT_TRUE(std::fabs(numeric - analytic) <= tol);
            ++checked;
        }
    }
    DEBUG_EXPECT_TRUE(checked > 12);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

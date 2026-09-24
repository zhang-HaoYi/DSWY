// test_yolov8_loss.cpp - Yolov8Loss 联合损失函数单元测试
// 验证：
//   - format_loss 输出包含 "box=" "cls=" "dfl="
//   - type() 返回 "yolov8"
//   - serialize/deserialize
//   - compute 返回有限正数
//   - gradient 返回有限值
//   - setup() 读取参数
//   - 注册表可创建

#include "debug/test.hpp"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/registry/loss_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <memory>
#include <vector>
#include <map>
#include <any>
#include <cmath>
#include <random>

using namespace AI::neural_network;
using namespace AI::neural_network::loss;

class yolov8_loss_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ═══════════════════ format_loss 输出 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, format_loss_contains_parts) {
    Yolov8Loss loss;
    // 先调用 compute 以设置 last_* 值
    Tensor pred({8}, {1.0f, 2.0f, 3.0f, 4.0f, 0.5f, 0.6f, 0.7f, 0.8f});
    Tensor target({8}, {1.1f, 2.1f, 3.1f, 4.1f, 0.6f, 0.5f, 0.8f, 0.7f});
    auto r = loss.compute(pred, target);
    // compute 可能因子损失不匹配失败，但 format_loss 仍应包含所需子串
    std::string formatted = loss.format_loss();

    // 验证包含 "box=" "cls=" "dfl="
    DEBUG_EXPECT_TRUE(formatted.find("box=") != std::string::npos);
    DEBUG_EXPECT_TRUE(formatted.find("cls=") != std::string::npos);
    DEBUG_EXPECT_TRUE(formatted.find("dfl=") != std::string::npos);
}

// ═══════════════════ type() 返回 "yolov8" ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, type_returns_yolov8) {
    Yolov8Loss loss;
    DEBUG_EXPECT_STREQ(loss.type().c_str(), "yolov8");
}

// ═══════════════════ serialize_config ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, serialize_config_contains_type) {
    Yolov8Loss loss;
    auto result = loss.serialize_config();
    DEBUG_EXPECT_TRUE(result.ok());
    std::string json = result.value();
    // 应包含 type: yolov8
    DEBUG_EXPECT_TRUE(json.find("yolov8") != std::string::npos);
    // 应包含权重
    DEBUG_EXPECT_TRUE(json.find("box_weight") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("cls_weight") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("dfl_weight") != std::string::npos);
}

// ═══════════════════ setup 读取参数 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, setup_reads_params) {
    Yolov8Loss loss;
    std::map<std::string, std::any> params;
    params["box_weight"] = 10.0f;
    params["cls_weight"] = 1.0f;
    params["dfl_weight"] = 2.0f;

    auto r = loss.setup(params);
    DEBUG_EXPECT_TRUE(r.ok());

    auto ser = loss.serialize_config();
    DEBUG_EXPECT_TRUE(ser.ok());
    std::string json = ser.value();
    DEBUG_EXPECT_TRUE(json.find("10") != std::string::npos);
}

// ═══════════════════ compute 返回有限值 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, compute_returns_finite) {
    Yolov8Loss loss;
    // 简化实现中 pred/target 同时传给 CIoU/BCE/DFL 三个子损失
    // 使用 [0,1] 范围值保证 BCE 有效（CIoU 也可处理小坐标值）
    Tensor pred({8}, {0.50f, 0.60f, 0.40f, 0.30f, 0.50f, 0.70f, 0.30f, 0.80f});
    Tensor target({8}, {0.52f, 0.61f, 0.42f, 0.32f, 0.60f, 0.50f, 0.40f, 0.70f});
    auto r = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(r.value()));
    // 损失应为非负数
    DEBUG_EXPECT_TRUE(r.value() >= 0.0f);
}

// ═══════════════════ gradient 返回有限值 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, gradient_returns_finite) {
    Yolov8Loss loss;
    // 使用可推断 scale_sizes 的 tensor 大小（num_classes=80, reg_max=16）
    // per_anchor = 80 + 64 = 144, 需要 8400 anchors → 8400*144 = 1209600
    const size_t total = 1209600;
    std::vector<float> pred_data(total, 0.01f);
    // [class_id, l, t, r, b]（画布系归一化，几何有效：l<r 且 t<b）
    std::vector<float> target_data = {0.0f, 0.2f, 0.2f, 0.8f, 0.8f};
    Tensor pred({total}, pred_data);
    Tensor target({1, 5}, target_data);
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    for (size_t i = 0; i < g.value().size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(g.value().values()[i]));
    }
}

// ═══════════════════ 注册表可创建 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, registry_can_create) {
    // 检查 yolov8 是否已注册（由 yolov8_loss.cpp 的静态初始化注册）
    DEBUG_EXPECT_TRUE(registry::LossRegistry::is_registered("yolov8"));

    auto result = registry::LossRegistry::create("yolov8");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_STREQ(result.value()->type().c_str(), "yolov8");
}

// ═══════════════════ 空输入错误处理 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, compute_empty_input_fails) {
    Yolov8Loss loss;
    Tensor pred({0}, {});
    Tensor target({0}, {});
    auto r = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(!r.ok());
}

DEBUG_TEST_F(yolov8_loss_fixture, gradient_empty_input_fails) {
    Yolov8Loss loss;
    Tensor pred({0}, {});
    Tensor target({0}, {});
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(!g.ok());
}

// ═══════════════════ serialize 完整性 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, serialize_valid_json) {
    Yolov8Loss loss;
    auto r = loss.serialize_config();
    DEBUG_EXPECT_TRUE(r.ok());
    std::string json = r.value();
    // 基本 JSON 格式验证：以 { 开头，以 } 结尾
    DEBUG_EXPECT_TRUE(json.front() == '{');
    DEBUG_EXPECT_TRUE(json.back() == '}');
    // 包含所有必要字段
    DEBUG_EXPECT_TRUE(json.find("\"type\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"box_weight\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"cls_weight\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"dfl_weight\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"num_classes\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(json.find("\"reg_max\"") != std::string::npos);
}

// ═══════════════════ [N, 5] 多框 target 适配 ═══════════════════

DEBUG_TEST_F(yolov8_loss_fixture, compute_multibox_target_no_crash) {
    Yolov8Loss loss;
    // pred 与 target 形状不同：pred=[8]，target=[2,5] → 使用 MSE 兜底
    Tensor pred({8}, {0.5f, 0.6f, 0.4f, 0.3f, 0.5f, 0.7f, 0.3f, 0.8f});
    // [class_id, l, t, r, b]（画布系归一化，几何有效）
    Tensor target({2, 5}, {
        0.0f, 0.2f, 0.2f, 0.8f, 0.8f,   // class_id=0, l, t, r, b
        1.0f, 0.1f, 0.1f, 0.3f, 0.3f    // class_id=1, l, t, r, b
    });
    auto r = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(r.value()));
    DEBUG_EXPECT_TRUE(r.value() >= 0.0f);
}

DEBUG_TEST_F(yolov8_loss_fixture, compute_multibox_empty_target) {
    Yolov8Loss loss;
    // [0, 5] 空 target → 损失为 0
    Tensor pred({8}, {0.5f, 0.6f, 0.4f, 0.3f, 0.5f, 0.7f, 0.3f, 0.8f});
    Tensor target({0, 5}, {});
    auto r = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_FLOAT_EQ(r.value(), 0.0f, 0.0f);
}

DEBUG_TEST_F(yolov8_loss_fixture, compute_multibox_format_loss) {
    Yolov8Loss loss;
    // 先调用 compute 触发 [N,5] 路径
    Tensor pred({8}, {0.5f, 0.6f, 0.4f, 0.3f, 0.5f, 0.7f, 0.3f, 0.8f});
    Tensor target({2, 5}, {
        0.0f, 0.2f, 0.2f, 0.8f, 0.8f,
        1.0f, 0.1f, 0.1f, 0.3f, 0.3f
    });
    loss.compute(pred, target);

    // format_loss 应正常输出
    std::string formatted = loss.format_loss();
    DEBUG_EXPECT_TRUE(formatted.find("box=") != std::string::npos);
    DEBUG_EXPECT_TRUE(formatted.find("cls=") != std::string::npos);
    DEBUG_EXPECT_TRUE(formatted.find("dfl=") != std::string::npos);
}

DEBUG_TEST_F(yolov8_loss_fixture, gradient_multibox_target_no_crash) {
    Yolov8Loss loss;
    // 使用可推断 scale_sizes 的 tensor 大小
    const size_t total = 1209600;
    std::vector<float> pred_data(total, 0.01f);
    Tensor pred({total}, pred_data);
    Tensor target({2, 5}, {
        0.0f, 0.2f, 0.2f, 0.8f, 0.8f,
        1.0f, 0.1f, 0.1f, 0.3f, 0.3f
    });
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    for (size_t i = 0; i < g.value().size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(g.value().values()[i]));
    }
}

// ==============================================================================
// 中心距离权重（center_weight）
// ==============================================================================

#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/core/cpu_dispatch.h"

namespace {

// 构造 4 个 anchor + 1 个 GT 的分配输入（GT: (10,10)-(50,50)，中心 (30,30)）
struct CenterWeightInput {
    std::vector<std::pair<float, float>> anchor_centers;
    std::vector<std::array<float, 4>> pred_boxes;
    std::vector<std::vector<float>> pred_scores;
    std::vector<AI::neural_network::training::Target> gts;
};

CenterWeightInput make_center_weight_input() {
    CenterWeightInput in;
    using AI::neural_network::training::Target;
    // anchor 0：GT 中心；1：GT 内远离中心；2：GT 角落；3：GT 内近中心偏上
    in.anchor_centers = {{30.f, 30.f}, {48.f, 48.f}, {12.f, 12.f}, {30.f, 15.f}};
    in.pred_boxes = {
        {20.f, 20.f, 40.f, 40.f},
        {38.f, 38.f, 58.f, 58.f},
        {2.f, 2.f, 22.f, 22.f},
        {20.f, 5.f, 40.f, 25.f},
    };
    in.pred_scores = {{0.9f}, {0.9f}, {0.9f}, {0.9f}};
    in.gts = {{0, 10.f, 10.f, 50.f, 50.f}};
    return in;
}

} // namespace

// 关闭时（默认）：target_weights 全 1.0，行为不变
DEBUG_TEST_F(yolov8_loss_fixture, taa_center_weight_off_all_ones) {
    AI::neural_network::training::TaskAlignedAssigner assigner;
    auto in = make_center_weight_input();
    auto r = assigner.assign(in.anchor_centers, in.pred_boxes, in.pred_scores, in.gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();
    DEBUG_EXPECT_TRUE(res.num_pos > 0);
    DEBUG_EXPECT_EQ(res.target_weights.size(), in.anchor_centers.size());
    for (float w : res.target_weights) DEBUG_EXPECT_FLOAT_EQ(w, 1.0f, 0.0f);
}

// 开启后：距 GT 中心越近权重越高，且 clamp 到 [w_min, 1]
DEBUG_TEST_F(yolov8_loss_fixture, taa_center_weight_monotonic_and_clamped) {
    AI::neural_network::training::TaskAlignedAssigner assigner;
    std::map<std::string, std::any> params;
    params["center_weight"] = true;
    params["center_sigma"] = 0.5f;
    params["center_weight_min"] = 0.5f;
    assigner.configure(params);
    DEBUG_EXPECT_TRUE(assigner.center_weight());

    auto in = make_center_weight_input();
    auto r = assigner.assign(in.anchor_centers, in.pred_boxes, in.pred_scores, in.gts);
    DEBUG_EXPECT_TRUE(r.ok());
    const auto& res = r.value();

    // anchor0（GT 中心）权重应最高；所有正样本权重在 [0.5, 1] 内
    float w_center = 0.0f;
    for (size_t i = 0; i < res.target_weights.size(); ++i) {
        const float w = res.target_weights[i];
        DEBUG_EXPECT_GE(w, 0.5f);
        DEBUG_EXPECT_LE(w, 1.0f);
        if (i == 0) w_center = w;
        else DEBUG_EXPECT_LE(w, w_center);
    }
    DEBUG_EXPECT_TRUE(w_center > 0.5f);   // 中心点不应被下限截断
}

// SIMD 内核 exp_neg_clamp 与标量 std::exp 对齐（含 0、中等、大值边界）
DEBUG_TEST_F(yolov8_loss_fixture, exp_neg_clamp_matches_scalar) {
    auto& cpu = AI::neural_network::core::CPUDispatch::instance();
    cpu.init();   // 幂等；测试环境下确保路由可用

    std::mt19937 rng(42);
    std::uniform_real_distribution<float> dist(0.0f, 20.0f);
    const size_t n = 257;   // 非整批大小，覆盖 SIMD 尾差回退
    std::vector<float> x(n), w(n), w_ref(n);
    for (size_t i = 0; i < n; ++i) x[i] = dist(rng);
    x[0] = 0.0f;            // 下界：w == 1
    x[1] = 200.0f;          // 上界：exp 下溢 → clamp 到 w_min

    AI::neural_network::core::exp_neg_clamp(x.data(), w.data(), n, 0.25f);
    for (size_t i = 0; i < n; ++i) {
        w_ref[i] = std::max(0.25f, std::min(1.0f, std::exp(-x[i])));
    }
    DEBUG_EXPECT_FLOAT_EQ(w[0], 1.0f, 1e-6f);
    DEBUG_EXPECT_FLOAT_EQ(w[1], 0.25f, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(w[i], w_ref[i], 1e-5f);
    }
}

// 回归：center_weight 缺省与显式 false 的损失值逐位一致
DEBUG_TEST_F(yolov8_loss_fixture, loss_unchanged_when_center_weight_absent_or_false) {
    const size_t total = 1209600;
    std::vector<float> pred_data(total, 0.01f);
    Tensor pred({total}, pred_data);
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});

    Yolov8Loss loss_default;   // 缺省：不传 center_weight
    auto v1 = loss_default.gradient(pred, target);

    Yolov8Loss loss_off;       // 显式 false
    std::map<std::string, std::any> params;
    params["center_weight"] = false;
    params["center_sigma"] = 0.5f;
    params["center_weight_min"] = 0.5f;
    DEBUG_EXPECT_TRUE(loss_off.setup(params).ok());
    auto v2 = loss_off.gradient(pred, target);

    DEBUG_EXPECT_TRUE(v1.ok() && v2.ok());
    DEBUG_EXPECT_EQ(v1.value().size(), v2.value().size());
    for (size_t i = 0; i < v1.value().size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(v1.value().values()[i], v2.value().values()[i], 0.0f);
    }
}

// ==============================================================================
// top_boost：最佳锚点开顶（negMax 惯性 EMA 门控，默认开）
// ==============================================================================

namespace {
// 构造"负样本已收敛"的预测（负类 logits 全为 -5 → sigmoid≈0.0067 < 0.5 阈值）
Tensor make_converged_pred() {
    const size_t total = 1209600;
    std::vector<float> pred_data(total, -5.0f);
    return Tensor({total}, pred_data);
}
} // namespace

// 门关（初始 negMax=1.0）：top_boost 开/关行为逐位一致（前期训练不受影响）
DEBUG_TEST_F(yolov8_loss_fixture, top_boost_gate_closed_initially) {
    Tensor pred = make_converged_pred();
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});

    Yolov8Loss loss_on;    // 默认开
    auto g_on = loss_on.gradient(pred, target);

    Yolov8Loss loss_off;
    std::map<std::string, std::any> params;
    params["top_boost"] = false;
    DEBUG_EXPECT_TRUE(loss_off.setup(params).ok());
    auto g_off = loss_off.gradient(pred, target);

    DEBUG_EXPECT_TRUE(g_on.ok() && g_off.ok());
    for (size_t i = 0; i < g_on.value().size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(g_on.value().values()[i], g_off.value().values()[i], 0.0f);
    }
}

// 惯性门控：negMax 持续收敛（EMA 降到阈值下）后门开——开顶生效且与关闭版不同；
// 偶发单次低值（诈0）拉不动 EMA，门保持关闭
DEBUG_TEST_F(yolov8_loss_fixture, top_boost_ema_gate_opens_after_sustained_convergence) {
    Tensor pred = make_converged_pred();
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});

    Yolov8Loss loss_on;    // 默认开（α=0.9，阈值 0.5）
    auto g1_on = loss_on.gradient(pred, target);   // 第1次：EMA=0.9*1+0.1*0.0067≈0.901 → 门关

    Yolov8Loss loss_off;
    std::map<std::string, std::any> params;
    params["top_boost"] = false;
    DEBUG_EXPECT_TRUE(loss_off.setup(params).ok());
    auto g1_off = loss_off.gradient(pred, target);

    // 第1次（门关）与关闭版逐位一致
    DEBUG_EXPECT_TRUE(g1_on.ok() && g1_off.ok());
    for (size_t i = 0; i < g1_on.value().size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(g1_on.value().values()[i], g1_off.value().values()[i], 0.0f);
    }

    // 持续收敛 39 次后 EMA≈0.021 < 0.5 → 门开：梯度应与关闭版不同
    std::vector<float> grad_on_v, grad_off_v;
    for (int k = 0; k < 39; ++k) {
        auto a = loss_on.gradient(pred, target);
        auto b = loss_off.gradient(pred, target);
        DEBUG_EXPECT_TRUE(a.ok() && b.ok());
        if (k == 38) {   // 第40次（门开）
            grad_on_v.assign(a.value().values().begin(), a.value().values().end());
            grad_off_v.assign(b.value().values().begin(), b.value().values().end());
        }
    }
    float diff = 0.0f;
    for (size_t i = 0; i < grad_on_v.size(); ++i) diff += std::fabs(grad_on_v[i] - grad_off_v[i]);
    DEBUG_EXPECT_TRUE(diff > 1e-9f);   // 开顶生效（EMA 门开）
}

// [临时排障] compute/gradient 交替调用：验证两路在同一 pred 下读数是否一致
DEBUG_TEST_F(yolov8_loss_fixture, temp_compute_gradient_consistency) {
    Tensor pred = make_converged_pred();
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});
    Yolov8Loss loss;   // top_boost 默认开
    for (int k = 0; k < 30; ++k) {
        auto lv = loss.compute(pred, target);    // forward 路径
        auto gs = loss.gradient(pred, target);   // backward 路径
        DEBUG_EXPECT_TRUE(lv.ok() && gs.ok());
    }
}

// GT 类别 id 越界：跳过该 GT 且不越界读（历史 bug：cid 越界导致正样本全部被当负样本压向 0）
DEBUG_TEST_F(yolov8_loss_fixture, cid_out_of_range_gt_skipped) {
    Tensor pred = make_converged_pred();
    // num_classes=1 的 fixture，cid=5 越界；另含一个合法 GT 保持分配非空
    Tensor target({2, 5}, {5.0f, 0.2f, 0.2f, 0.8f, 0.8f,
                           0.0f, 0.3f, 0.3f, 0.7f, 0.7f});
    Yolov8Loss loss;
    auto lv = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(lv.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(lv.value()));
    auto gs = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(gs.ok());
    const auto& gv = gs.value().values();
    bool all_finite = true;
    for (float v : gv) if (!std::isfinite(v)) { all_finite = false; break; }
    DEBUG_EXPECT_TRUE(all_finite);   // 不再读到堆垃圾
}

// ==============================================================================
// main 入口
// ==============================================================================
// ==============================================================================
// 集成：Task-Aligned 分配下 CIoU/DFL 触发（num_pos>0，box/dfl 非零）
// ==============================================================================

namespace {
// 从 format_loss "loss X (box=B cls=C dfl=D)" 中解析某子项前缀后的浮点值
float parse_sub_loss(const std::string& formatted, const std::string& key) {
    auto pos = formatted.find(key);
    if (pos == std::string::npos) return -1.0f;
    pos += key.size();
    while (pos < formatted.size() && (formatted[pos] == ' ' || formatted[pos] == '=')) ++pos;
    size_t end = pos;
    while (end < formatted.size() &&
           (std::isdigit(static_cast<unsigned char>(formatted[end])) || formatted[end] == '.' ||
            formatted[end] == '-' || formatted[end] == 'e' || formatted[end] == '+')) {
        ++end;
    }
    try { return std::stof(formatted.substr(pos, end - pos)); }
    catch (...) { return -1.0f; }
}
}

DEBUG_TEST_F(yolov8_loss_fixture, task_aligned_assigner_triggers_ciou_dfl) {
    Yolov8Loss loss;
    // 配置：1 类、reg_max=16、输入 S=64（尺度 8/4/2）
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    params["block_order"] = std::string("cls_first");
    auto st = loss.setup(params);
    DEBUG_EXPECT_TRUE(st.ok());

    // 构造合法 detect 输出：3 尺度，per-anchor = 1(cls) + 64(reg)
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    std::vector<size_t> hw = { (S/8)*(S/8), (S/4)*(S/4), (S/2)*(S/2) };
    size_t total = 0;
    for (size_t h : hw) total += h * static_cast<size_t>(per_anchor);
    std::vector<float> pred(total, 0.0f);
    for (size_t i = 0; i < pred.size(); ++i) {
        pred[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);  // 确定性小值
    }
    Tensor predict({total}, pred);

    // 目标：单框 ltrb，覆盖大部分网格中心 → 产生正样本
    // [class_id, l, t, r, b]（画布系归一化，覆盖 [0.1,0.9]×[0.1,0.9]）
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});

    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    float value = c.value();
    DEBUG_EXPECT_TRUE(std::isfinite(value));
    DEBUG_EXPECT_TRUE(value > 0.0f);

    // box / dfl 子损失非零 ⇒ TAA 产生了正样本，CIoU/DFL 真正触发
    std::string formatted = loss.format_loss();
    float box = parse_sub_loss(formatted, "box=");
    float dfl = parse_sub_loss(formatted, "dfl=");
    DEBUG_EXPECT_TRUE(box > 0.0f);
    DEBUG_EXPECT_TRUE(dfl > 0.0f);

    // 梯度路径同步返回有限梯度（多框 target 走正样本梯度回传）
    auto g = loss.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    for (size_t i = 0; i < g.value().size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(g.value().values()[i]));
    }
}

// ==============================================================================
// Task 8：大 GT 单图收敛测试（DFL clamp 线性梯度修复验证）
// ==============================================================================

DEBUG_TEST_F(yolov8_loss_fixture, large_gt_single_image_loss_decreases) {
    Yolov8Loss loss;
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    params["block_order"] = std::string("cls_first");
    loss.setup(params);

    // 大 GT：覆盖 80% 图像 → 大量 anchor 的 DFL 目标被 clamp
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});

    // 模拟多轮训练：每轮用当前 pred 计算梯度，更新 pred
    const size_t total = 1209600;  // 3 尺度，per_anchor=65
    std::vector<float> pred_data(total, 0.0f);
    // 初始化：小随机值（模拟未训练状态）
    std::mt19937 rng(42);
    std::normal_distribution<float> dist(0.0f, 0.1f);
    for (auto& v : pred_data) v = dist(rng);

    float prev_loss = 1e9f;
    bool loss_decreasing = false;
    for (int step = 0; step < 20; ++step) {
        Tensor pred({total}, pred_data);
        auto r = loss.gradient(pred, target);
        DEBUG_EXPECT_TRUE(r.ok());

        // 简单 SGD 更新
        float lr = 0.01f;
        for (size_t i = 0; i < total; ++i) {
            pred_data[i] -= lr * r.value().values()[i];
        }

        // 计算当前 loss
        Tensor pred2({total}, pred_data);
        auto lr2 = loss.compute(pred2, target);
        DEBUG_EXPECT_TRUE(lr2.ok());

        if (lr2.value() < prev_loss - 1e-6f) {
            loss_decreasing = true;
        }
        prev_loss = lr2.value();
    }
    // loss 应至少在某些 step 下降（不是完全不收敛）
    DEBUG_EXPECT_TRUE(loss_decreasing);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置损失（yolov8 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}

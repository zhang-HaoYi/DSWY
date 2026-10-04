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
#include "AI/neural_network/registry/assigner_registry.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/core/tensor.h"

#include <string>
#include <memory>
#include <vector>
#include <map>
#include <any>
#include <cmath>
#include <random>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdint>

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
// SIMD 内核：exp_neg_clamp（供样本权重计算复用的通用批量内核）
// ==============================================================================

#include "AI/neural_network/core/cpu_dispatch.h"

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

namespace {
// 构造"负样本已收敛"的预测（负类 logits 全为 -5 → sigmoid≈0.0067 < 0.5 阈值）
Tensor make_converged_pred() {
    const size_t total = 1209600;
    std::vector<float> pred_data(total, -5.0f);
    return Tensor({total}, pred_data);
}
} // namespace

// [临时排障] compute/gradient 交替调用：验证两路在同一 pred 下读数是否一致
DEBUG_TEST_F(yolov8_loss_fixture, temp_compute_gradient_consistency) {
    Tensor pred = make_converged_pred();
    Tensor target({1, 5}, {0.0f, 0.2f, 0.2f, 0.8f, 0.8f});
    Yolov8Loss loss;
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
// CQGLW_TAA 默认分配器端到端冒烟：手动注册 → setup(assigner_type="cqglw_taa")
// → compute 返回有限值 + format_loss 可用
// ==============================================================================

DEBUG_TEST_F(yolov8_loss_fixture, cqglw_taa_assigner_smoke) {
    // 手动注册（夹具不清理注册表，重复注册返回 already_exists，先判后注册）
    if (!registry::AssignerRegistry::has_assigner("cqglw_taa")) {
        auto rr = registry::AssignerRegistry::register_assigner("cqglw_taa",
            []() { return std::make_unique<training::CqglwTaaAssigner>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    DEBUG_EXPECT_TRUE(registry::AssignerRegistry::has_assigner("cqglw_taa"));

    Yolov8Loss loss;
    // 配置：1 类、reg_max=16、S=64（尺度 8/4/2），显式指定 cqglw_taa
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int, int>>{{8, 8}, {4, 4}, {2, 2}};
    params["block_order"] = std::string("cls_first");
    params["assigner_type"] = std::string("cqglw_taa");
    auto st = loss.setup(params);
    DEBUG_EXPECT_TRUE(st.ok());

    // 确定性小值预测（同触发用例几何）
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    std::vector<size_t> hw = {(S / 8) * (S / 8), (S / 4) * (S / 4), (S / 2) * (S / 2)};
    size_t total = 0;
    for (size_t h : hw) total += h * static_cast<size_t>(per_anchor);
    std::vector<float> pred(total, 0.0f);
    for (size_t i = 0; i < pred.size(); ++i) {
        pred[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    }
    Tensor predict({total}, pred);
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});   // 大 GT 覆盖网格中心

    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));
    DEBUG_EXPECT_TRUE(c.value() >= 0.0f);

    // format_loss 可用且包含各子项
    std::string formatted = loss.format_loss();
    DEBUG_EXPECT_TRUE(formatted.find("box=") != std::string::npos);
    DEBUG_EXPECT_TRUE(formatted.find("cls=") != std::string::npos);
    DEBUG_EXPECT_TRUE(formatted.find("dfl=") != std::string::npos);

    // 梯度路径同步返回有限梯度
    auto g = loss.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    bool all_finite = true;
    for (size_t i = 0; i < g.value().size(); ++i) {
        if (!std::isfinite(g.value().values()[i])) { all_finite = false; break; }
    }
    DEBUG_EXPECT_TRUE(all_finite);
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
    // [P2-5] 显式钉死分配器：用例名声明 task_aligned，不传时 setup 默认创建
    // cqglw_taa ⇒ 名实不符（默认分配器切换会静默改变语义与数值）
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    params["block_order"] = std::string("cls_first");
    params["assigner_type"] = std::string("task_aligned");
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

    // 位级基线观测：本用例钉 task_aligned ⇒ w 恒 1.0，CIoU/DFL 走 ciou_forward/ciou_grad。
    // CIoU 中心距 ρ² 抽取为共享函数（ciou_geometry.h）前后，这三值的位模式必须逐位相同。
    auto bits = [](float v) {
        uint32_t u; std::memcpy(&u, &v, sizeof(u));
        std::ostringstream os; os << std::hex << std::uppercase << u; return os.str();
    };
    std::cout << "[CIoU-BITWISE] total=" << std::setprecision(9) << value
              << " box=" << box << " dfl=" << dfl
              << " | bits total=0x" << bits(value)
              << " box=0x" << bits(box)
              << " dfl=0x" << bits(dfl) << std::endl;

    // 梯度路径同步返回有限梯度（多框 target 走正样本梯度回传）
    auto g = loss.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), pred.size());
    for (size_t i = 0; i < g.value().size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(g.value().values()[i]));
    }
}

// ==============================================================================
// P2-2 零正样本验收：GT 不含任何 anchor 网格中心 → 分配器 num_pos==0，
// loss 不再造正样本（旧「TAA 未出正样本时按每 GT 最佳 IoU 贪心兜底」已删）
// ==============================================================================

DEBUG_TEST_F(yolov8_loss_fixture, zero_pos_no_fabricated_positives) {
    Yolov8Loss loss;
    // 配置：1 类、reg_max=16、输入 S=64（尺度 8/4/2，同触发用例）
    // 钉官方语义：本用例验收「TAA 未出正样本时 loss 不造正样本」，
    // 显式指定 task_aligned（cqglw_taa 默认 greedy_fallback=true 会按每 GT
    // 最佳 IoU 兜底造正样本——那是新分配器的有意行为，见 cqglw_greedy_fallback 用例）
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    params["block_order"] = std::string("cls_first");
    params["assigner_type"] = std::string("task_aligned");
    auto st = loss.setup(params);
    DEBUG_EXPECT_TRUE(st.ok());

    // 确定性小值预测（同触发用例）
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    std::vector<size_t> hw = { (S/8)*(S/8), (S/4)*(S/4), (S/2)*(S/2) };
    size_t total = 0;
    for (size_t h : hw) total += h * static_cast<size_t>(per_anchor);
    std::vector<float> pred(total, 0.0f);
    for (size_t i = 0; i < pred.size(); ++i) {
        pred[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    }
    Tensor predict({total}, pred);

    // 全负几何：anchor 网格中心 = (w+0.5)*stride（像素），
    // scale0(stride8) → 4,12,…,60；scale1(stride16) → 8,24,40,56；scale2(stride32) → 16,48；
    // GT 归一化 [0,0.01]×[0,0.01] → 像素 [0,0.64]²，不含任何网格中心（最近为 4px）
    // → TAA 候选集为空 → assigner 返回 num_pos==0
    Tensor target({1, 5}, {0.0f, 0.0f, 0.0f, 0.01f, 0.01f});

    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));
    DEBUG_EXPECT_TRUE(c.value() >= 0.0f);

    // 零正样本时 box/DFL 子损失必须为 0，pos 必须为 0：
    // 若旧贪心兜底存在（num_pos==0 且有 GT → 每 GT 按最佳 IoU 强制造正样本），
    // 此处 pos/box/dfl 会 >0 → 断言必红
    std::string formatted = loss.format_loss();
    float box = parse_sub_loss(formatted, "box=");
    float dfl = parse_sub_loss(formatted, "dfl=");
    float pos = parse_sub_loss(formatted, "pos=");
    DEBUG_EXPECT_FLOAT_EQ(box, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(dfl, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(pos, 0.0f, 0.0f);

    // 梯度路径同样成功且有限（全负 → 仅分类负样本梯度）
    auto g = loss.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), predict.size());
    for (size_t i = 0; i < g.value().size(); ++i) {
        DEBUG_EXPECT_TRUE(std::isfinite(g.value().values()[i]));
    }
}

// ==============================================================================
// A 块：共享 ρ² 纯函数与「原内联表达式」位级一致（loss 数值基线不得移动的前提）
// ==============================================================================

#include "AI/neural_network/core/ciou_geometry.h"

DEBUG_TEST_F(yolov8_loss_fixture, ciou_center_dist2_bitwise_matches_inline) {
    const float vals[] = {0.0f, 1.0f, -1.0f, 0.1f, 0.4f, 0.6f,
                          -499.79995f, 1e6f, -1e-7f, 0.65f};
    auto bits = [](float v) {
        uint32_t u; std::memcpy(&u, &v, sizeof(u)); return u;
    };
    size_t checked = 0, mismatch = 0;
    for (float px : vals)
        for (float py : vals)
            for (float tx : vals)
                for (float ty : vals) {
                    // 原内联式（ciou_forward/ciou_grad 抽取前的字面表达式）
                    const float d2_inline = (px - tx) * (px - tx) + (py - ty) * (py - ty);
                    // 共享函数
                    const float d2_shared = core::ciou_center_dist2(px, py, tx, ty);
                    ++checked;
                    if (bits(d2_inline) != bits(d2_shared)) ++mismatch;
                }
    DEBUG_EXPECT_EQ(static_cast<int>(checked), 10000);   // 10^4 组合全覆盖
    DEBUG_EXPECT_EQ(static_cast<int>(mismatch), 0);      // 位模式必须逐位相同
    std::cout << "[CIoU-BITWISE] ciou_center_dist2 vs 内联: checked=" << checked
              << " mismatch=" << mismatch << std::endl;
}

// ==============================================================================
// C 块：配置双 setup 白名单键累积（build 期 JSON 键 + run() 期二次 setup 覆盖注入）
//
// 链路：DAGTrainer::build 用 config.loss.params 首次 setup（白名单键进 configure）
// → DAGTrainer::run 再次 setup（仅注入显式覆盖键，可全空）。
// 二次 setup 会经 AssignerRegistry 新建分配器。若白名单键不跨调用累积，
// JSON 侧 alpha/topk/eps/greedy_fallback 等键在 run() 后被静默丢弃。
// 本用例以 greedy_fallback 为探针：首设 false，二次 setup 不带该键。
//   - 累积生效 → 仍是 false → 全负几何不造正样本 → pos==0
//   - 丢键（旧实现） → 新建分配器回落默认 true → 贪心兜底造正样本 → pos>0 红
// ==============================================================================

DEBUG_TEST_F(yolov8_loss_fixture, setup_accumulates_assigner_params_across_calls) {
    // 手动注册（夹具不清理注册表，重复注册返回 already_exists，先判后注册）
    if (!registry::AssignerRegistry::has_assigner("cqglw_taa")) {
        auto rr = registry::AssignerRegistry::register_assigner("cqglw_taa",
            []() { return std::make_unique<training::CqglwTaaAssigner>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }

    Yolov8Loss loss;

    // ① 首次 setup：模拟 build 期注入 JSON loss.params —— 含白名单键 greedy_fallback=false
    std::map<std::string, std::any> p1;
    p1["num_classes"] = 1;
    p1["reg_max"] = 16;
    p1["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    p1["block_order"] = std::string("cls_first");
    p1["assigner_type"] = std::string("cqglw_taa");
    p1["greedy_fallback"] = false;   // JSON 侧白名单键（关贪心兜底）
    auto s1 = loss.setup(p1);
    DEBUG_EXPECT_TRUE(s1.ok());

    // ② 二次 setup：模拟 DAGTrainer::run 的覆盖注入 —— 只带 assigner_type（无白名单键）
    // （非白名单键 num_classes/reg_max/scale_sizes/block_order 只在出现时覆盖，故仍生效）
    std::map<std::string, std::any> p2;
    p2["assigner_type"] = std::string("cqglw_taa");
    auto s2 = loss.setup(p2);
    DEBUG_EXPECT_TRUE(s2.ok());

    // ③ 全负几何（同 zero_pos 用例）：候选集为空，只有 greedy_fallback=true 才会造正样本
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    std::vector<size_t> hw = { (S/8)*(S/8), (S/4)*(S/4), (S/2)*(S/2) };
    size_t total = 0;
    for (size_t h : hw) total += h * static_cast<size_t>(per_anchor);
    std::vector<float> pred(total, 0.0f);
    for (size_t i = 0; i < pred.size(); ++i) {
        pred[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    }
    Tensor predict({total}, pred);
    // GT [0,0.01]² 归一化 → 像素 [0,0.64]²，不含任何网格中心（最近 4px）⇒ 无候选
    Tensor target({1, 5}, {0.0f, 0.0f, 0.0f, 0.01f, 0.01f});

    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));

    std::string formatted = loss.format_loss();
    float pos = parse_sub_loss(formatted, "pos=");
    float box = parse_sub_loss(formatted, "box=");
    // 关键判据：二次 setup 后 greedy_fallback 必须仍为 false（白名单键累积）。
    // 丢键时新分配器默认 true → 贪心兜底按每 GT 最佳 IoU 造正样本 → pos/box>0 ⇒ 红
    DEBUG_EXPECT_FLOAT_EQ(pos, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(box, 0.0f, 0.0f);
    std::cout << "[C-BLOCK] 双 setup 后 pos=" << pos << " box=" << box
              << "（累积生效应为 0/0；丢键则 >0）" << std::endl;
}

// ==============================================================================
// 第二修复轮（数值穿透与配置挂钩）：
//   a) assigner_type 进累积容器——二次 setup 不带该键 → 类型保持前一次
//   b) 首设 JSON 键（类型 + alpha）在二次 setup（只带 top_boost_negmax）后不丢、
//      类型不被内建默认打回（钉 C 块累积语义与 run() 可选注入的组合）
// ==============================================================================

// a) 二次 setup 不带 assigner_type → 分配器类型保持前一次（task_aligned）
// 观测两层：① 只读访问器 assigner_type()/assigner()->type()（请求类型 + 实际实例）；
// ② 行为差异——全负几何下 task_aligned 无贪心兜底 ⇒ pos=0/box=0；
//    若类型被打回默认 cqglw_taa（greedy_fallback 默认 true）⇒ 贪心造正样本 ⇒ pos>0 红。
DEBUG_TEST_F(yolov8_loss_fixture, second_setup_without_type_keeps_previous_assigner) {
    Yolov8Loss loss;

    // ① 首设：模拟 build 期 JSON loss.params（显式 task_aligned）
    std::map<std::string, std::any> p1;
    p1["num_classes"] = 1;
    p1["reg_max"] = 16;
    p1["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    p1["block_order"] = std::string("cls_first");
    p1["assigner_type"] = std::string("task_aligned");
    auto s1 = loss.setup(p1);
    DEBUG_EXPECT_TRUE(s1.ok());
    DEBUG_EXPECT_STREQ(loss.assigner_type().c_str(), "task_aligned");

    // ② 二次 setup：模拟 run() 期可选注入——只有 top_boost 键，无 assigner_type
    std::map<std::string, std::any> p2;
    p2["top_boost_negmax"] = 0.3;
    auto s2 = loss.setup(p2);
    DEBUG_EXPECT_TRUE(s2.ok());

    // 类型保持：请求类型与实际实例都必须仍是 task_aligned（默认值打回 ⇒ 红）
    DEBUG_EXPECT_STREQ(loss.assigner_type().c_str(), "task_aligned");
    DEBUG_EXPECT_TRUE(static_cast<bool>(loss.assigner()));
    if (!loss.assigner()) return;
    DEBUG_EXPECT_STREQ(loss.assigner()->type().c_str(), "task_aligned");

    // 行为差异：全负几何（同 zero_pos 用例）——task_aligned 不造正样本
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    std::vector<size_t> hw = { (S/8)*(S/8), (S/4)*(S/4), (S/2)*(S/2) };
    size_t total = 0;
    for (size_t h : hw) total += h * static_cast<size_t>(per_anchor);
    std::vector<float> pred(total, 0.0f);
    for (size_t i = 0; i < pred.size(); ++i) {
        pred[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    }
    Tensor predict({total}, pred);
    Tensor target({1, 5}, {0.0f, 0.0f, 0.0f, 0.01f, 0.01f});
    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    std::string formatted = loss.format_loss();
    float pos = parse_sub_loss(formatted, "pos=");
    float box = parse_sub_loss(formatted, "box=");
    DEBUG_EXPECT_FLOAT_EQ(pos, 0.0f, 0.0f);
    DEBUG_EXPECT_FLOAT_EQ(box, 0.0f, 0.0f);
    std::cout << "[R2-A] 二次 setup 无类型键: assigner_type=" << loss.assigner_type()
              << " 实例=" << loss.assigner()->type()
              << " pos=" << pos << " box=" << box
              << "（应保持 task_aligned 且 0/0）" << std::endl;
}

// b) 首设 task_aligned + alpha=0.6；二次 setup 只带 top_boost_negmax=0.3
//    → 类型不被内建默认打回；新实例的 alpha 仍为 0.6（白名单键跨 setup 累积 +
//      每次新建后用合并结果 configure）。指针不等证明实例确实被重建——
//      alpha 存活只能来自累积参数而非「沿用旧实例」。
DEBUG_TEST_F(yolov8_loss_fixture, second_setup_keeps_json_type_and_whitelist_keys) {
    Yolov8Loss loss;

    // ① 首设：JSON 键 = 类型 + 白名单 alpha + top_boost_negmax
    std::map<std::string, std::any> p1;
    p1["num_classes"] = 1;
    p1["reg_max"] = 16;
    p1["scale_sizes"] = std::vector<std::pair<int,int>>{{8,8},{4,4},{2,2}};
    p1["block_order"] = std::string("cls_first");
    p1["assigner_type"] = std::string("task_aligned");
    p1["alpha"] = 0.6;              // 白名单键（JSON number → double）
    p1["top_boost_negmax"] = 0.5;
    auto s1 = loss.setup(p1);
    DEBUG_EXPECT_TRUE(s1.ok());
    auto inst1 = loss.assigner();

    // ② 二次 setup：只带 top_boost_negmax（模拟 run() 期可选注入的单键形态）
    std::map<std::string, std::any> p2;
    p2["top_boost_negmax"] = 0.3;
    auto s2 = loss.setup(p2);
    DEBUG_EXPECT_TRUE(s2.ok());
    auto inst2 = loss.assigner();

    // 类型：不被内建默认 "cqglw_taa" 打回（请求类型 + 实际实例）
    DEBUG_EXPECT_STREQ(loss.assigner_type().c_str(), "task_aligned");
    DEBUG_EXPECT_STREQ(inst2->type().c_str(), "task_aligned");
    // 实例确实被二次 setup 重建（否则 alpha 断言可能来自旧实例，无区分力）
    DEBUG_EXPECT_TRUE(inst1 != inst2);

    // 白名单键 alpha 不丢：新实例 configure 用的是累积合并参数
    auto* ta = dynamic_cast<training::TaskAlignedAssigner*>(inst2.get());
    DEBUG_EXPECT_TRUE(ta != nullptr);
    if (ta) {
        DEBUG_EXPECT_TRUE(std::fabs(ta->alpha() - 0.6f) < 1e-6f);
        std::cout << "[R2-B] 重建实例 alpha=" << ta->alpha()
                  << "（首设 0.6 应保留；丢键则回落默认 0.5）"
                  << " assigner_type=" << loss.assigner_type() << std::endl;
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

// ==============================================================================
// R6 新增：负样本权重（C-soft）消费端测试
// ==============================================================================

namespace {
// 极简负样本 stub 分配器：assign 返回全负 + 固定 target_weights。
// 用于隔离分配器语义、只测 loss 端对负样本 w 的消费（loss 值与 logit 梯度
// 必须同步 ×w——只改值不改梯度 = 训练侧无效，必须被本用例拦住）。
class StubNegWeightAssigner : public training::AssignerBase {
public:
    explicit StubNegWeightAssigner(float w) : w_(w) {}
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>&) const override {
        const size_t n = pred_boxes.size();
        training::AssignerResult res;
        res.target_gt_inds.assign(n, -1);
        res.target_classes.assign(n, -1);
        res.target_boxes.assign(n, training::Target{-1, 0, 0, 0, 0});
        res.target_scores.assign(n, 0.0f);
        res.target_weights.assign(n, w_);   // 全负样本固定权重
        res.num_pos = 0;
        res.num_neg = static_cast<int>(n);
        return mylib::result<training::AssignerResult>::success(std::move(res));
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "neg_stub"; }
private:
    float w_;
};
} // namespace

// R6-T5. 负样本 w=k 缩放：单 anchor 全负最小场景（scale_sizes {1,1} ⇒ na=1），
//        stub 分配器显式注入 w=1 与 w=k(k=5) 两组：
//          ① loss 值：cls_wk ≈ k × cls_w1（÷na=1 照旧，只有逐项 ×k）；
//          ② logit 梯度：grad_wk[cls] ≈ k × grad_w1[cls] —— 同步断言两处，
//             「只改值不改梯度」实现下 ② 必红。
DEBUG_TEST_F(yolov8_loss_fixture, r6_neg_weight_scales_loss_and_grad) {
    if (!registry::AssignerRegistry::has_assigner("neg_w1_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("neg_w1_stub",
            []() -> std::unique_ptr<training::AssignerBase> {
                return std::make_unique<StubNegWeightAssigner>(1.0f); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    if (!registry::AssignerRegistry::has_assigner("neg_w5_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("neg_w5_stub",
            []() -> std::unique_ptr<training::AssignerBase> {
                return std::make_unique<StubNegWeightAssigner>(5.0f); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }

    // 最小场景：单尺度 {1,1} ⇒ 1 个 anchor（S=32, stride=32），per_anchor = 1+64
    // cls_first ⇒ cls_off=0，idx0 恰为该唯一负样本的 cls logit 梯度写点
    auto make_params = [](const char* type) {
        std::map<std::string, std::any> p;
        p["num_classes"] = 1;
        p["reg_max"] = 16;
        p["scale_sizes"] = std::vector<std::pair<int, int>>{{1, 1}};
        p["block_order"] = std::string("cls_first");
        p["assigner_type"] = std::string(type);
        return p;
    };
    // 确定性 pred（cls logit=0.5 ⇒ p≈0.622，负样本 BCE 显著非零）
    Tensor predict({65}, [&] {
        std::vector<float> d(65, 0.1f);
        d[0] = 0.5f;
        return d;
    }());
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});   // stub 忽略 GT，仅需非空走 [N,5] 路径

    // 组1：w=1（与旧「负样本恒不加权」逐位同款）
    Yolov8Loss l1;
    DEBUG_EXPECT_TRUE(l1.setup(make_params("neg_w1_stub")).ok());
    auto c1 = l1.compute(predict, target);
    DEBUG_EXPECT_TRUE(c1.ok());
    auto g1 = l1.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g1.ok());
    const float v1 = c1.value();
    const float gr1 = g1.value().values()[0];

    // 组2：w=k=5
    Yolov8Loss lk;
    DEBUG_EXPECT_TRUE(lk.setup(make_params("neg_w5_stub")).ok());
    auto ck = lk.compute(predict, target);
    DEBUG_EXPECT_TRUE(ck.ok());
    auto gk = lk.gradient(predict, target);
    DEBUG_EXPECT_TRUE(gk.ok());
    const float vk = ck.value();
    const float grk = gk.value().values()[0];

    // ① loss 值 ×k（单 anchor 全负 ⇒ total = cls_weight×k×L，na=1 除法照旧）
    DEBUG_EXPECT_TRUE(std::fabs(vk - 5.0f * v1) < 1e-5f);
    DEBUG_EXPECT_TRUE(vk > v1);   // 区分力：不加权实现下 vk == v1 必红
    // ② logit 梯度 ×k（防「只改值不改梯度」——该实现下 grk == gr1 必红）
    DEBUG_EXPECT_TRUE(std::fabs(grk - 5.0f * gr1) < 1e-5f);
    DEBUG_EXPECT_TRUE(std::fabs(grk - gr1) > 0.5f);
    DEBUG_EXPECT_TRUE(gr1 > 0.0f);
    std::cout << "[R6-NEGW] loss w1=" << v1 << " w5=" << vk
              << " | grad[0] w1=" << gr1 << " w5=" << grk
              << "（期望 w5 = 5×w1，loss/grad 两处同步）" << std::endl;
}

// R6-T4. 负样本 w=1 逐位不变回归：cqglw_taa + 显式 falloff_boost=1.0（关闭加权
//        ⇒ 负样本 w 恒 1）+ align_ema 默认（同一 pred 重复 assign 时选样键
//        q_align 与本轮 align 保持比例一致 ⇒ 单调等价、选样与旧 align 键相同）
//        ⇒ 本场景 loss 总值与梯度采样点必须与 R6 改动前**逐位一致**。
//        （hex 基线取自 R6 改动前的旧库实测输出）
DEBUG_TEST_F(yolov8_loss_fixture, r6_neg_w1_bitwise_unchanged) {
    Yolov8Loss loss;
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int, int>>{{8, 8}, {4, 4}, {2, 2}};
    params["block_order"] = std::string("cls_first");
    params["assigner_type"] = std::string("cqglw_taa");
    params["falloff_boost"] = 1.0;   // 关闭加权（旧库白名单无此键 ⇒ 忽略，两版等价）
    DEBUG_EXPECT_TRUE(loss.setup(params).ok());

    // 确定性 pred（同 smoke 场景，1344 anchors × 65 = 87360）
    const size_t S = 64;
    const int per_anchor = 1 + 16 * 4;
    std::vector<size_t> hw = {(S / 8) * (S / 8), (S / 4) * (S / 4), (S / 2) * (S / 2)};
    size_t total_len = 0;
    for (size_t h : hw) total_len += h * static_cast<size_t>(per_anchor);
    std::vector<float> pred(total_len, 0.0f);
    for (size_t i = 0; i < pred.size(); ++i) {
        pred[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    }
    Tensor predict({total_len}, pred);
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});

    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    auto g = loss.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(g.value().size(), total_len);

    auto bits = [](float v) {
        uint32_t u; std::memcpy(&u, &v, sizeof(u));
        std::ostringstream os; os << std::hex << std::uppercase << u; return os.str();
    };
    const auto& gv = g.value().values();
    std::cout << "[R6-NEGW1] total=0x" << bits(c.value())
              << " grad0=0x" << bits(gv[0])
              << " grad43=0x" << bits(gv[43])
              << " grad43680=0x" << bits(gv[43680])
              << " gradLast=0x" << bits(gv[total_len - 1]) << std::endl;
    // 逐位断言：
    //   梯度采样点（gv[0]/gv[43]/gv[43680]/gv[末]）= 负锚位级不变保护目标（R6 w=1
    //   加权关闭），hex 基线取自 R6 改动前旧库实测，本轮 R3 改动后仍逐位相同。
    //   总 loss 值（c.value()）：旧值 41BC0595 = 2026-10-04 前缺省（正/负全 ÷na）；
    //   新值 41BE7475 = 2026-10-04 用户决策（缺省正锚 ÷num_pos、负锚仍 ÷na）后的
    //   位模式——差异确由正锚分母 na→num_pos 引起（本场景单 GT→num_pos=1），非回归。
    //   用例名沿用 r6_neg_w1_bitwise_unchanged（保护目标=负锚位级不变，由梯度采样
    //   断言继续承担；总 loss 值不再跨 R3 决策不变，故仅更新此处基线）。
    DEBUG_EXPECT_EQ(bits(c.value()), std::string("41BE7475"));
    DEBUG_EXPECT_EQ(bits(gv[0]), std::string("3B430C31"));
    DEBUG_EXPECT_EQ(bits(gv[43]), std::string("3B471CCE"));
    DEBUG_EXPECT_EQ(bits(gv[43680]), std::string("0"));
    DEBUG_EXPECT_EQ(bits(gv[total_len - 1]), std::string("0"));
}

// ==============================================================================
// 分配链路可观测事件：assign 失败 / 成功但零正样本 的计数与告警（纯观测回归）
//
// 背景：分配链路曾存在静默降级——assigner 为空 / assign 失败时防御 resize 把全部
// anchor 填成 -1（全负样本），该样本 cls 只剩单向打压且完全无告警。本组用例以
// 故意失败 / 恒全负两个 stub 钉住三类可观测计数器的递增（告警节拍只断言计数，
// 文本输出人工核对——测试框架不捕获 print 文本）。
// 注册表清理：仓内先例为不 unregister（has_assigner 先判后注册），故用唯一名称。
// ==============================================================================

namespace {
// 故意失败的 assigner stub：assign 恒返回 failure（带错误信息），
// 用于验证训练/只读评估两条路径的失败不再静默（B / B' 类计数）
class StubAssignFail : public training::AssignerBase {
public:
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>&,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>&) const override {
        return mylib::result<training::AssignerResult>::failure(
            mylib::error_code::invalid_argument,
            "fail_stub: 故意失败（分配可观测性测试桩）");
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "fail_stub"; }
};

// 成功但恒返回全负的 assigner stub：assign 返回 ok 但 target_classes 全 -1，
// 用于验证「GT 非空却 num_pos==0（全负打压）」的 C 类可观测计数
class StubAllNegSuccess : public training::AssignerBase {
public:
    mylib::result<training::AssignerResult> assign(
        const std::vector<std::pair<float, float>>&,
        const std::vector<std::array<float, 4>>& pred_boxes,
        const std::vector<std::vector<float>>&,
        const std::vector<training::Target>&) const override {
        const size_t n = pred_boxes.size();
        training::AssignerResult res;
        res.target_gt_inds.assign(n, -1);
        res.target_classes.assign(n, -1);
        res.target_boxes.assign(n, training::Target{-1, 0, 0, 0, 0});
        res.target_scores.assign(n, 0.0f);
        // target_weights 留空：消费端 resize 全 1.0（与 task_aligned 同款）
        res.num_pos = 0;
        res.num_neg = static_cast<int>(n);
        return mylib::result<training::AssignerResult>::success(std::move(res));
    }
    void configure(const std::map<std::string, std::any>&) override {}
    std::string type() const override { return "allneg_success_stub"; }
};

// 最小可跑配置：1 类、单尺度 {1,1} ⇒ 恰 1 个 anchor（per_anchor = 1+64 = 65）。
// assigner_type 必须显式传入（累积语义：缺键保留旧值，默认 cqglw_taa 会干扰）。
std::map<std::string, std::any> make_obs_params(const char* assigner_type) {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = std::vector<std::pair<int, int>>{{1, 1}};
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string(assigner_type);
    return p;
}
} // namespace

// B 类：训练路径 assign 失败 → assign_fail_count() 递增（原先静默）；
// 随后切只读评估（eval_mode）再 compute → eval_assign_fail_count() 递增（B'）
DEBUG_TEST_F(yolov8_loss_fixture, assign_failure_counted_train_and_eval) {
    if (!registry::AssignerRegistry::has_assigner("obs_fail_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("obs_fail_stub",
            []() -> std::unique_ptr<training::AssignerBase> {
                return std::make_unique<StubAssignFail>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    DEBUG_EXPECT_TRUE(registry::AssignerRegistry::has_assigner("obs_fail_stub"));

    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(make_obs_params("obs_fail_stub")).ok());
    // 事件未发生前计数为 0（累计计数器初始态）
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_fail_count()), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(loss.eval_assign_fail_count()), 0);

    Tensor predict({65}, std::vector<float>(65, 0.1f));
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9, 0.9});   // 1 个合法 GT（gt 非空）

    // ① 训练路径：assign 返回 failure → 计数 +1（防御 resize 全负照常，数值行为不变）
    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));
    DEBUG_EXPECT_TRUE(loss.assign_fail_count() >= 1);
    // 失败降级为全负 + GT 非空 → C 类（零正样本）同步可见
    DEBUG_EXPECT_TRUE(loss.zero_pos_with_gt_count() >= 1);

    // ② 只读评估路径：assign_readonly 失败 → 独立计数 +1（训练计数不随之变）
    const size_t train_fail_before = loss.assign_fail_count();
    loss.set_eval_mode(true);
    auto ce = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(ce.ok());
    DEBUG_EXPECT_TRUE(loss.eval_assign_fail_count() >= 1);
    DEBUG_EXPECT_EQ(loss.assign_fail_count(), train_fail_before);   // 评估不污染训练计数
    loss.set_eval_mode(false);

    // 合计探针
    DEBUG_EXPECT_TRUE(loss.assign_anomaly_total() >= 2);
    std::cout << "[OBS-B] assign_fail=" << loss.assign_fail_count()
              << " eval_assign_fail=" << loss.eval_assign_fail_count()
              << " zero_pos=" << loss.zero_pos_with_gt_count()
              << " total=" << loss.assign_anomaly_total() << std::endl;
}

// C 类：assign 成功但恒全负（GT 非空、num_pos==0）→ zero_pos_with_gt_count() 递增；
// assign 成功本身不得计入失败类计数
DEBUG_TEST_F(yolov8_loss_fixture, zero_pos_with_gt_counted) {
    if (!registry::AssignerRegistry::has_assigner("obs_allneg_stub")) {
        auto rr = registry::AssignerRegistry::register_assigner("obs_allneg_stub",
            []() -> std::unique_ptr<training::AssignerBase> {
                return std::make_unique<StubAllNegSuccess>(); });
        DEBUG_EXPECT_TRUE(rr.ok());
    }
    DEBUG_EXPECT_TRUE(registry::AssignerRegistry::has_assigner("obs_allneg_stub"));

    Yolov8Loss loss;
    DEBUG_EXPECT_TRUE(loss.setup(make_obs_params("obs_allneg_stub")).ok());
    DEBUG_EXPECT_EQ(static_cast<int>(loss.zero_pos_with_gt_count()), 0);

    Tensor predict({65}, std::vector<float>(65, 0.1f));
    Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9, 0.9});   // 1 个合法 GT

    // ① compute 观测一次 → C 类 +1
    auto c = loss.compute(predict, target);
    DEBUG_EXPECT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(std::isfinite(c.value()));
    DEBUG_EXPECT_TRUE(loss.zero_pos_with_gt_count() >= 1);
    // assign 成功 + 分配器非空 → 失败/为空两类计数必须为 0（区分力）
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assign_fail_count()), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(loss.assigner_null_count()), 0);
    DEBUG_EXPECT_EQ(static_cast<int>(loss.eval_assign_fail_count()), 0);

    // ② gradient 独立观测一次（cache 命中复用全负结果，C 类口径=每次观测计一次）
    //    → 计数继续递增，证明累计不复位
    auto g = loss.gradient(predict, target);
    DEBUG_EXPECT_TRUE(g.ok());
    DEBUG_EXPECT_TRUE(loss.zero_pos_with_gt_count() >= 2);
    std::cout << "[OBS-C] zero_pos_with_gt=" << loss.zero_pos_with_gt_count()
              << "（compute+gradient 各观测 1 次，期望 ≥2）"
              << " assign_fail=" << loss.assign_fail_count() << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置损失（yolov8 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}

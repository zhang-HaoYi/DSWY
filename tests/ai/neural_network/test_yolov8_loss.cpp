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
//        ⇒ 本场景正锚/box/DFL 分量必须与决策前**逐位一致**；负锚分量随缺省
//        负锚分母口径（neg_cls_denom）走，基线按预期语义变化更新（见断言处注释）。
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
    // 逐位断言（当前基线 = neg_cls_denom 缺省语义下的实测值，负锚 ÷max(num_pos,1)；
    //   本场景单 GT topk 分配后 num_pos=13 ⇒ 负锚 ÷13）：
    //   梯度采样点（gv[0]/gv[43]/gv[43680]/gv[末]）钉住该缺省语义下的位模式
    //   （g0 3C9D89D9、g43 3C51A0B2——R-Geo select_w_geo_gamma 默认 1.0 改选样序后
    //   2026-10-21 重标；g0 不随选样序变、g43 随分配锚变化）；
    //   总 loss 值（c.value()）历史位模式：41BC0595 = 2026-10-04 前缺省（正/负全 ÷na）；
    //   41BE7475 = 2026-10-04 用户决策（缺省正锚 ÷num_pos、负锚仍 ÷na）；
    //   41CB4D89 = 2026-10-05 neg_cls_denom 设计（负锚也改 ÷max(num_pos,1)=÷13）；
    //   41C81F2E = 2026-10-21 R-Geo 选样键（w_geo^1.0 默认开）改排序后重标——
    //   差异确由选样序变化引起，非回归。
    //   gv[43680]/gv[末] 在未解析零区（pred 长 87360 > 实际解析 84×65），恒 0 不随分母变。
    //   用例名沿用 r6_neg_w1_bitwise_unchanged（此处基线钉住缺省语义位模式；
    //   总值不跨口径承诺不变，随预期语义更新）。
    DEBUG_EXPECT_EQ(bits(c.value()), std::string("41C81F2E"));
    DEBUG_EXPECT_EQ(bits(gv[0]), std::string("3C9D89D9"));
    DEBUG_EXPECT_EQ(bits(gv[43]), std::string("3C51A0B2"));
    DEBUG_EXPECT_EQ(bits(gv[43680]), std::string("0"));
    DEBUG_EXPECT_EQ(bits(gv[total_len - 1]), std::string("0"));
}

// ==============================================================================
// r6_neg_w1_bitwise_unchanged 显式 V1 臂：params 只差 behavior_rev="V1"，
// 四处 hex 与缺省臂同值（V1 位级守护：等价推断 → 直接金标臂，2026-10-25）。
// 机制：behavior_rev 显式出现时 configure 播种 V1 展开表（逐值 = 内建默认），
// 结果与缺省（不播种）逐位相同。断言 41C81F2E / 3C9D89D9 / 3C51A0B2 / 0 / 0。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_fixture, r6_neg_w1_bitwise_unchanged_explicit_v1) {
    Yolov8Loss loss;
    std::map<std::string, std::any> params;
    params["num_classes"] = 1;
    params["reg_max"] = 16;
    params["scale_sizes"] = std::vector<std::pair<int, int>>{{8, 8}, {4, 4}, {2, 2}};
    params["block_order"] = std::string("cls_first");
    params["assigner_type"] = std::string("cqglw_taa");
    params["falloff_boost"] = 1.0;
    params["behavior_rev"] = std::string("V1");   // 唯一差异：显式 V1
    DEBUG_EXPECT_TRUE(loss.setup(params).ok());

    // 确定性 pred（同 r6 场景，1344 anchors × 65 = 87360）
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
    std::cout << "[R6-NEGW1][V1] total=0x" << bits(c.value())
              << " grad0=0x" << bits(gv[0])
              << " grad43=0x" << bits(gv[43]) << std::endl;
    // 与 r6_neg_w1_bitwise_unchanged 缺省臂同值（V1 播种 = 内建默认，位级等价）
    DEBUG_EXPECT_EQ(bits(c.value()), std::string("41C81F2E"));
    DEBUG_EXPECT_EQ(bits(gv[0]), std::string("3C9D89D9"));
    DEBUG_EXPECT_EQ(bits(gv[43]), std::string("3C51A0B2"));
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

// ==============================================================================
// neg_cls_denom 负锚分母三态（2026-10-04 pos_cls_denom 缺省改动致正负不对称、
// negMax 恒 ≥0.5 卡死 CQGLW_TAA 阶段B 的修复，用户定稿方案A变体）
// ==============================================================================

namespace {
// ─── 共用场景（与 r6_neg_w1_bitwise_unchanged 同构）：S=64、3 尺度、1 类、cls_first ───
// pred 总长 1344×65 = 87360（hw 为 (S/2^k)²：64+256+1024=1344）；
// 实际被 compute 解析的 anchor 数 na = 64+16+4 = 84（余量恒 0 梯度，gv[43680] 即此区）。
constexpr size_t k_denom_total = 87360;
const std::vector<std::pair<int, int>> k_denom_scales = {{8, 8}, {4, 4}, {2, 2}};

// cls 通道偏移（与 compute_loss_impl 解析循环同构：每尺度 [cls 块 H*W][reg 块 64*H*W]，
// cls_first ⇒ 锚 (h,w) 的 cls logit = 块基址 + h*W + w）。返回按 anchor 序（84 个）。
std::vector<size_t> make_cls_offsets_1cls() {
    std::vector<size_t> offs;
    size_t offset = 0;
    for (auto& sc : k_denom_scales) {
        const int H = sc.first, W = sc.second;
        for (int h = 0; h < H; ++h)
            for (int w = 0; w < W; ++w)
                offs.push_back(offset + static_cast<size_t>(h) * W + w);
        offset += static_cast<size_t>(H) * W + 64ull * H * W;
    }
    return offs;
}

// r6 逐位场景 pred（全通道 0.1·sin(i·0.01)，与 r6_neg_w1_bitwise_unchanged 完全一致）
Tensor make_r6_scene_pred() {
    std::vector<float> data(k_denom_total, 0.0f);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    return Tensor({k_denom_total}, data);
}

// cls 场景 pred：基底同 r6，但 cls 通道统一覆写为给定 logit（reg 仍 0.1·sin）
Tensor make_cls_logit_pred(float cls_logit) {
    std::vector<float> data(k_denom_total, 0.0f);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    for (size_t o : make_cls_offsets_1cls()) data[o] = cls_logit;
    return Tensor({k_denom_total}, data);
}

std::map<std::string, std::any> make_denom_params(const char* assigner_type) {
    std::map<std::string, std::any> p;
    p["num_classes"] = 1;
    p["reg_max"] = 16;
    p["scale_sizes"] = k_denom_scales;
    p["block_order"] = std::string("cls_first");
    p["assigner_type"] = std::string(assigner_type);
    return p;
}

std::string hex_of_float(float v) {
    uint32_t u;
    std::memcpy(&u, &v, sizeof(u));
    std::ostringstream os;
    os << std::hex << std::uppercase << u;
    return os.str();
}

// 单臂跑场：compute → 快照分配分组 → gradient；输出 net（全 anchor 同 class 通道梯度和 =
// 共享 bias 所见净方向）、num_pos、正锚平均目标 t̄=soft×w、指定梯度采样 hex。
struct NegDenomArm {
    float net = 0.0f;
    int num_pos = 0;
    float mean_t = 0.0f;
    std::vector<std::string> grad_hexes;   // 采样点 hex（打印核对）
    std::vector<int> cls_t;                // 分组快照（anchor 序，84）
    std::vector<size_t> pos_idx;           // 正锚下标
};

NegDenomArm run_neg_denom_arm(Yolov8Loss& loss, const Tensor& pred, const Tensor& target,
                              const std::vector<size_t>& sample_offs) {
    NegDenomArm a;
    auto c = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());
    const training::AssignerResult* res = loss.last_train_assign();
    DEBUG_EXPECT_TRUE(res != nullptr);
    if (!res) return a;
    a.cls_t = res->target_classes;                    // 快照（gradient 消费缓存后失效）
    std::vector<float> scores = res->target_scores;
    std::vector<float> weights = res->target_weights;
    float sum_t = 0.0f;
    for (size_t k = 0; k < a.cls_t.size(); ++k) {
        if (a.cls_t[k] >= 0) {
            a.pos_idx.push_back(k);
            // 缓存副本是消费端防御 resize 之前的原始分配结果：分配器未填充的
            // scores/weights 按消费端语义补默认（weights 空→全 1、scores 缺→0）
            const float s = (k < scores.size()) ? scores[k] : 0.0f;
            const float w = (k < weights.size()) ? weights[k] : 1.0f;
            sum_t += s * w;
        }
    }
    a.num_pos = static_cast<int>(a.pos_idx.size());
    a.mean_t = a.num_pos > 0 ? sum_t / static_cast<float>(a.num_pos) : 0.0f;

    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    const auto& gv = g.value().values();
    const auto offs = make_cls_offsets_1cls();
    for (size_t k = 0; k < offs.size() && k < a.cls_t.size(); ++k)
        a.net += gv[offs[k]];                          // 全 anchor（pos+neg）同通道求和
    for (size_t o : sample_offs)
        a.grad_hexes.push_back(hex_of_float(gv[o]));
    return a;
}
} // namespace

// ─── 1. 红绿判据·共享通道净梯度（核心回归钉子）───
// 符号推导（num_classes=1 ⇒ 唯一 class 通道即共享 bias 所见通道；每锚 logit 相同 L）：
//   正锚 d = cls_w·(p−t)/D_pos，t=soft×w>0 ⇒ 负（拉升）；
//   负锚 d = cls_w·p/D_neg ⇒ 正（压低）；
//   净 = cls_w·[Σ_pos(p−t)/D_pos + Σ_neg p/D_neg] = cls_w·[(p̄−t̄) + (nneg/D_neg)·p̄]。
//   修复前 D_pos=D=max(num_pos,1)、D_neg=na=84（num_pos=13 ⇒ nneg=71）⇒
//     net_old = cls_w·[(p̄−t̄) + 0.845·p̄]，要 <0 需 t̄ > 1.845·p̄；
//   修复后 D_neg=D=13 ⇒ 5.46·p̄ 项 ⇒ 要 >0 需 t̄ < 6.46·p̄。
//   实测（logit=−2 档）：t̄≈0.183 ⇒ p̄ 窗口 (t̄/6.46, t̄/1.845) = (0.028, 0.099)，
//   取 logit=−2.75 ⇒ p̄=sigmoid(−2.75)≈0.061 ∈ 窗口（1.845·0.061=0.112 < 0.183，
//   6.46·0.061=0.393 > 0.183，两侧留量；t̄ 实测打印核对）。窗口内两臂符号相反：
//   修复后净压负锚（≥0）；若有人改回 ÷na 不对称口径，net 即翻负 ⇒ 本钉必红。
DEBUG_TEST_F(yolov8_loss_fixture, neg_cls_denom_net_gradient_shared_channel) {
    const Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});
    const Tensor pred = make_cls_logit_pred(-2.75f);
    const std::vector<size_t> samples = {0, 43, 4160, 5200, k_denom_total - 1};

    // 臂A：缺省（修复后口径，neg 分母动态 max(num_pos,1)）
    Yolov8Loss loss_def;
    DEBUG_EXPECT_TRUE(loss_def.setup(make_denom_params("task_aligned")).ok());
    DEBUG_EXPECT_FLOAT_EQ(loss_def.neg_cls_denom(), -1.0f, 0.0f);   // 缺省哨兵
    auto arm_def = run_neg_denom_arm(loss_def, pred, target, samples);

    // 臂B：neg_cls_denom=0（修复前口径，负锚 ÷na——两臂分配必须一致，task_aligned 无状态）
    Yolov8Loss loss_old;
    auto p_old = make_denom_params("task_aligned");
    p_old["neg_cls_denom"] = 0;
    DEBUG_EXPECT_TRUE(loss_old.setup(p_old).ok());
    DEBUG_EXPECT_FLOAT_EQ(loss_old.neg_cls_denom(), 0.0f, 0.0f);
    auto arm_old = run_neg_denom_arm(loss_old, pred, target, samples);

    std::cout << "[NEG-DENOM-NET] num_pos=" << arm_def.num_pos
              << " mean_t=" << arm_def.mean_t
              << " | net(缺省)=" << arm_def.net
              << " net(0态÷na)=" << arm_old.net
              << " | 分组一致=" << (arm_def.cls_t == arm_old.cls_t) << std::endl;

    // 判据前提：num_pos>0 且存在大量负锚（两臂分组一致 ⇒ 对照有效）
    DEBUG_EXPECT_TRUE(arm_def.num_pos > 0);
    DEBUG_EXPECT_TRUE(arm_def.num_pos < 84);
    DEBUG_EXPECT_TRUE(arm_def.cls_t == arm_old.cls_t);
    // 红绿判据：修复后净 ≥0（净压负锚）；修复前口径净 <0（正锚拉升压过负锚打压
    // ⇒ 共享 bias 上移 ⇒ 负锚 conf 被顶高——卡门根因方向）
    DEBUG_EXPECT_TRUE(arm_def.net >= 0.0f);
    DEBUG_EXPECT_TRUE(arm_old.net < 0.0f);
    // 区分力：两臂必须真正走不同分母（同值 ⇒ 键未接线，必红）
    DEBUG_EXPECT_TRUE(arm_def.net != arm_old.net);
}

// ─── 2. neg_cls_denom 三态（缺省动态 / =0 回退旧行为 / =13 固定 / <0 拒收）───
// 0 态 = 修复前行为逐位一致：直接钉修复前实测 hex 基线（41BB3824 / 3B430C31 / 3C51A0B2——
// R-Geo select_w_geo_gamma 默认 1.0 改选样序后 2026-10-21 重标；r6_neg_w1_bitwise_unchanged
// 用例同批输出）。缺省态 neg÷max(num_pos,1)（本修复），
// 单 GT topk=13 ⇒ num_pos=13 ⇒ 与固定 13 逐位一致；<0 拒收保缺省 ⇒ 与缺省逐位一致。
DEBUG_TEST_F(yolov8_loss_fixture, neg_cls_denom_three_states) {
    const Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});
    const Tensor pred = make_r6_scene_pred();
    // 采样点与 r6 用例同源：0/43 在已解析区（anchor 序 0 与 43），43680/末位在
    // 未解析零区（恒 0，跨态不变）
    const std::vector<size_t> samples = {0, 43, 43680, k_denom_total - 1};

    auto run = [&](int mode, float* total, std::vector<std::string>* ghex, int* np) {
        Yolov8Loss loss;
        auto p = make_denom_params("cqglw_taa");
        p["falloff_boost"] = 1.0;                     // 同 r6：关闭负锚 w 加权
        if (mode == 1) p["neg_cls_denom"] = 0;
        else if (mode == 2) p["neg_cls_denom"] = 13;
        else if (mode == 3) p["neg_cls_denom"] = -5.0;
        DEBUG_EXPECT_TRUE(loss.setup(p).ok());
        if (mode == 1) DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), 0.0f, 0.0f);
        else if (mode == 2) DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), 13.0f, 0.0f);
        else if (mode == 3) DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), -1.0f, 0.0f);   // <0 拒收保缺省
        else DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), -1.0f, 0.0f);                   // 缺省哨兵
        auto c = loss.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        const training::AssignerResult* res = loss.last_train_assign();
        DEBUG_EXPECT_TRUE(res != nullptr);
        if (res) *np = res->num_pos;
        auto g = loss.gradient(pred, target);
        DEBUG_EXPECT_TRUE(g.ok());
        *total = c.value();
        const auto& gv = g.value().values();
        ghex->clear();
        for (size_t o : samples) ghex->push_back(hex_of_float(gv[o]));
    };

    float t_def, t_zero, t_13, t_neg;
    std::vector<std::string> g_def, g_zero, g_13, g_neg;
    int np_def = 0, np_zero = 0, np_13 = 0, np_neg = 0;
    run(0, &t_def, &g_def, &np_def);
    run(1, &t_zero, &g_zero, &np_zero);
    run(2, &t_13, &g_13, &np_13);
    run(3, &t_neg, &g_neg, &np_neg);

    std::cout << "[NEG-DENOM-3S] num_pos=" << np_def
              << " | 缺省 total=0x" << hex_of_float(t_def)
              << " g0=0x" << g_def[0] << " g43=0x" << g_def[1]
              << " g43680=0x" << g_def[2] << " gLast=0x" << g_def[3] << std::endl;
    std::cout << "[NEG-DENOM-3S] 0态 total=0x" << hex_of_float(t_zero)
              << " g0=0x" << g_zero[0] << " g43=0x" << g_zero[1]
              << " | 13态 total=0x" << hex_of_float(t_13)
              << " g0=0x" << g_13[0] << " | <0态 total=0x" << hex_of_float(t_neg) << std::endl;

    // 分配一致性前提（同 pred、cqglw 首次 assign 确定性 ⇒ 四臂 num_pos 必同）
    DEBUG_EXPECT_EQ(np_def, np_zero);
    DEBUG_EXPECT_EQ(np_def, np_13);
    DEBUG_EXPECT_EQ(np_def, np_neg);

    // ① 0 态 = 修复前行为逐位一致（旧 hex 基线取自修复前；R-Geo select_w_geo_gamma
    //    默认 1.0 改选样序后 2026-10-21 重标：0 态 total/g43 随分配锚变、
    //    g0=3B430C31 不变——缺省负锚分母 na→max(num_pos,1) 差异不涉及 0 态）
    DEBUG_EXPECT_EQ(hex_of_float(t_zero), std::string("41BB3824"));
    DEBUG_EXPECT_EQ(g_zero[0], std::string("3B430C31"));
    DEBUG_EXPECT_EQ(g_zero[1], std::string("3C51A0B2"));
    DEBUG_EXPECT_EQ(g_zero[2], std::string("0"));
    DEBUG_EXPECT_EQ(g_zero[3], std::string("0"));
    // ② 缺省（动态）≠ 0 态：缺省已改 ÷max(num_pos,1)，区分力（同值 ⇒ 键未接线必红）
    DEBUG_EXPECT_TRUE(hex_of_float(t_def) != hex_of_float(t_zero));
    DEBUG_EXPECT_TRUE(g_def[0] != g_zero[0]);
    // ③ 固定 13 == 缺省动态（单 GT topk=13 ⇒ 动态恰读出 13，数值关系逐位一致）
    DEBUG_EXPECT_EQ(np_def, 13);
    DEBUG_EXPECT_EQ(hex_of_float(t_13), hex_of_float(t_def));
    DEBUG_EXPECT_EQ(g_13[0], g_def[0]);
    DEBUG_EXPECT_EQ(g_13[1], g_def[1]);
    // ④ <0 拒收保缺省：与缺省臂逐位一致
    DEBUG_EXPECT_EQ(hex_of_float(t_neg), hex_of_float(t_def));
    DEBUG_EXPECT_EQ(g_neg[0], g_def[0]);
}

// ==============================================================================
// neg_cls_denom_three_states 显式 V1 臂：params 只差 behavior_rev="V1"，
// 0 态四处 hex 与缺省臂同值（V1 位级守护：等价推断 → 直接金标臂，2026-10-25）。
// 只跑 0 态（neg_cls_denom=0）——三态中唯一带 hex 金标断言的臂；
// 缺省/13/<0 三态的位级等价已由 test_assigner 三臂用例覆盖。
// 断言 41BB3824 / 3B430C31 / 3C51A0B2 / 0 / 0。
// ==============================================================================
DEBUG_TEST_F(yolov8_loss_fixture, neg_cls_denom_three_states_explicit_v1) {
    const Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});
    const Tensor pred = make_r6_scene_pred();

    Yolov8Loss loss;
    auto p = make_denom_params("cqglw_taa");
    p["falloff_boost"] = 1.0;
    p["neg_cls_denom"] = 0;                        // 0 态（与原用例 mode==1 同）
    p["behavior_rev"] = std::string("V1");         // 唯一差异：显式 V1
    DEBUG_EXPECT_TRUE(loss.setup(p).ok());
    DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), 0.0f, 0.0f);

    auto c = loss.compute(pred, target);
    DEBUG_EXPECT_TRUE(c.ok());
    auto g = loss.gradient(pred, target);
    DEBUG_EXPECT_TRUE(g.ok());
    const auto& gv = g.value().values();

    std::cout << "[NEG-DENOM-3S][V1] 0态 total=0x" << hex_of_float(c.value())
              << " g0=0x" << hex_of_float(gv[0]) << " g43=0x" << hex_of_float(gv[43]) << std::endl;
    // 与 neg_cls_denom_three_states 缺省 0 态臂同值（V1 播种 = 内建默认，位级等价）
    DEBUG_EXPECT_EQ(hex_of_float(c.value()), std::string("41BB3824"));
    DEBUG_EXPECT_EQ(hex_of_float(gv[0]), std::string("3B430C31"));
    DEBUG_EXPECT_EQ(hex_of_float(gv[43]), std::string("3C51A0B2"));
    DEBUG_EXPECT_EQ(hex_of_float(gv[43680]), std::string("0"));
    DEBUG_EXPECT_EQ(hex_of_float(gv[k_denom_total - 1]), std::string("0"));
}

// ─── 3. pos_cls_denom=0 回退不受影响（neg 键不得触碰 pos 路径，无位级漂移）───
// 对照臂：A 缺省 / B 显式 pos_cls_denom=0（与缺省同语义 ⇒ 逐位同）/
// C neg=13 / D neg=0（neg 三态任取）——正锚 cls 梯度只由 pos 路径决定 ⇒ B/C/D 的
// 正锚采样点必须与 A 逐位相同；neg 键的效力只允许出现在负锚与 neg 分项上。
DEBUG_TEST_F(yolov8_loss_fixture, pos_cls_denom0_fallback_unaffected) {
    const Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});
    const Tensor pred = make_cls_logit_pred(-1.5f);

    auto run = [&](int mode, std::vector<std::string>* pos_hex, std::string* total_hex) {
        Yolov8Loss loss;
        auto p = make_denom_params("task_aligned");   // 无状态 ⇒ 各臂分组严格一致
        if (mode == 1) p["pos_cls_denom"] = 0;        // 显式 0（回退缺省语义）
        else if (mode == 2) p["neg_cls_denom"] = 13;
        else if (mode == 3) p["neg_cls_denom"] = 0;
        DEBUG_EXPECT_TRUE(loss.setup(p).ok());
        auto c = loss.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        const training::AssignerResult* res = loss.last_train_assign();
        DEBUG_EXPECT_TRUE(res != nullptr);
        std::vector<int> cls_t = res ? res->target_classes : std::vector<int>{};
        auto g = loss.gradient(pred, target);
        DEBUG_EXPECT_TRUE(g.ok());
        const auto& gv = g.value().values();
        const auto offs = make_cls_offsets_1cls();
        pos_hex->clear();
        for (size_t k = 0; k < cls_t.size() && k < offs.size(); ++k) {
            if (cls_t[k] >= 0) pos_hex->push_back(hex_of_float(gv[offs[k]]));   // 正锚 cls 通道采样
        }
        *total_hex = hex_of_float(c.value());
        return cls_t;
    };

    std::vector<std::string> pos_a, pos_b, pos_c, pos_d;
    std::string tot_a, tot_b, tot_c, tot_d;
    auto cls_a = run(0, &pos_a, &tot_a);
    auto cls_b = run(1, &pos_b, &tot_b);
    auto cls_c = run(2, &pos_c, &tot_c);
    auto cls_d = run(3, &pos_d, &tot_d);

    std::cout << "[POS-FALLBACK] pos锚数=" << pos_a.size()
              << " | A缺省 total=0x" << tot_a << " B显式pos0=0x" << tot_b
              << " C neg13=0x" << tot_c << " D neg0=0x" << tot_d << std::endl;

    // 分组一致（各臂同 pred、task_aligned 无状态）
    DEBUG_EXPECT_TRUE(cls_a == cls_b && cls_a == cls_c && cls_a == cls_d);
    DEBUG_EXPECT_TRUE(!pos_a.empty());                 // 前提：存在正锚可比
    // ① 显式 pos_cls_denom=0 与缺省逐位一致（0=不设缺省语义，回退无漂移）
    DEBUG_EXPECT_EQ(tot_b, tot_a);
    DEBUG_EXPECT_TRUE(pos_b == pos_a);
    // ② pos 锚梯度在 neg 三态下逐位一致（neg 键只允许动负锚/neg 分项，正锚路径零漂移）
    DEBUG_EXPECT_TRUE(pos_c == pos_a);
    DEBUG_EXPECT_TRUE(pos_d == pos_a);
    // ③ neg 键数值关系：C 固定 13 == 缺省动态（单 GT num_pos=13 ⇒ 动态恰读 13，等值
    //    正是三态设计预期；键接线的区分力由 0 态与缺省的差异承担，见用例2）；
    //    D 回退 ÷na ⇒ total 必与缺省不同（同值 ⇒ neg 键未接线必红）
    DEBUG_EXPECT_EQ(tot_c, tot_a);
    DEBUG_EXPECT_TRUE(tot_d != tot_a);
}

// ─── 3b. 缺省态=动态 max(num_pos,1) 而非硬编码 13（2026-10-04 质量门 P1-2）───
// 既有新用例 num_pos 恒 13，若实现把缺省硬编码为 13 则全部仍绿——本用例用双 GT
// 构造 num_pos≠13 场景（实测打印核对），三臂区分力钉子：
//   A 缺省态 / B 固定 neg_cls_denom=13 / C 固定 neg_cls_denom=实测 num_pos。
// 判定：A == C（位级）且 A != B（位级）⇒ 缺省分母钉死为动态 max(num_pos,1)；
// 若实现硬编码 13 ⇒ A==B 必红（本用例核心区分力）。task_aligned 无状态 ⇒ 各臂分组一致。
DEBUG_TEST_F(yolov8_loss_fixture, neg_cls_denom_default_follows_num_pos_not_hardcoded) {
    const Tensor target({2, 5}, {0.0f, 0.1f, 0.1f, 0.4f, 0.4f,
                                 0.0f, 0.6f, 0.6f, 0.9f, 0.9f});   // 双 GT ⇒ num_pos≠13
    const Tensor pred = make_r6_scene_pred();
    const std::vector<size_t> samples = {0, 43, 4160, 5200};

    // 臂0：先跑缺省态读出实际 num_pos（以实测为准，不硬编码预期值）
    int np = 0;
    {
        Yolov8Loss loss;
        DEBUG_EXPECT_TRUE(loss.setup(make_denom_params("task_aligned")).ok());
        auto c = loss.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        const training::AssignerResult* res = loss.last_train_assign();
        DEBUG_EXPECT_TRUE(res != nullptr);
        if (res) np = res->num_pos;
    }
    std::cout << "[NEG-DENOM-NP] 双GT 实测 num_pos=" << np
              << "（期望 ≠13；=13 则本用例失去区分力，需改构造）" << std::endl;
    DEBUG_EXPECT_TRUE(np != 13);
    DEBUG_EXPECT_TRUE(np > 0);

    // 三臂：缺省 / 固定13 / 固定 np——同 pred 同 target、task_aligned 无状态 ⇒ 分组严格一致
    auto run = [&](int mode, float* total, std::vector<std::string>* ghex) {
        Yolov8Loss loss;
        auto p = make_denom_params("task_aligned");
        if (mode == 1) p["neg_cls_denom"] = 13;
        else if (mode == 2) p["neg_cls_denom"] = np;
        DEBUG_EXPECT_TRUE(loss.setup(p).ok());
        auto c = loss.compute(pred, target);
        DEBUG_EXPECT_TRUE(c.ok());
        auto g = loss.gradient(pred, target);
        DEBUG_EXPECT_TRUE(g.ok());
        *total = c.value();
        const auto& gv = g.value().values();
        ghex->clear();
        for (size_t o : samples) ghex->push_back(hex_of_float(gv[o]));
    };
    float t_def, t_13, t_np;
    std::vector<std::string> g_def, g_13, g_np;
    run(0, &t_def, &g_def);
    run(1, &t_13, &g_13);
    run(2, &t_np, &g_np);

    std::cout << "[NEG-DENOM-NP] num_pos=" << np
              << " | 缺省 total=0x" << hex_of_float(t_def) << " g0=0x" << g_def[0]
              << " | 13态 total=0x" << hex_of_float(t_13) << " g0=0x" << g_13[0]
              << " | np态 total=0x" << hex_of_float(t_np) << " g0=0x" << g_np[0] << std::endl;

    // ① 区分力钉子：缺省 ≠ 固定13（实现硬编码 13 ⇒ 此处相等必红）
    DEBUG_EXPECT_TRUE(hex_of_float(t_def) != hex_of_float(t_13));
    DEBUG_EXPECT_TRUE(g_def[0] != g_13[0]);
    // ② 动态语义钉死：缺省 == 固定 num_pos（位级逐项相等 ⇒ 分母实取 max(num_pos,1)）
    DEBUG_EXPECT_EQ(hex_of_float(t_np), hex_of_float(t_def));
    for (size_t i = 0; i < samples.size(); ++i) {
        DEBUG_EXPECT_EQ(g_np[i], g_def[i]);
    }
}

// ─── 4. negMax 可达性级联仿真：共享 bias 手写更新联跑 ⇒ 阶段B 开门 ───
// 每轮：gradient()（内含 cqglw assign 推进 ema_ 状态机）→ 对全 anchor 同 class 通道
// 求净方向 → 手写共享 bias：所有 cls logit += −lr·Σgrad（偏置为加性共享项，逐锚
// logit = feature + b ⇒ Δb 同步平移全部 logit）。修复后负锚 ÷max(num_pos,1) ⇒
// 负锚打压与正锚拉升同分母 ⇒ 净压负锚 ⇒ 负锚 conf 收敛到均衡点 p* = t̄/(1+nneg/D)
// < 0.5 ⇒ last_neg_max → ema_ < 0.5 ⇒ 阶段B 开门（in_phase_b()）。
//
// 对照设计（2026-10-04 质量门 P1-1）：共享 bias 使全锚 logit 均匀平移，任意负锚
// 分母下均衡点 p* = t̄/(1+nneg/D) 均 < t̄≈0.18 < 0.5 ⇒ 0 态（÷na 旧行为）对照
// 同样会开门，本用例对「neg_cls_denom 键是否被改回 ÷na」无区分力——定位为
// 「缺省路径接通 + 门机制可达」冒烟。修复的真实区分力由两个钉子承担：
//   ① neg_cls_denom_net_gradient_shared_channel（净梯度红绿：缺省 ≥0 / 0 态 <0）；
//   ② neg_cls_denom_three_states（0 态位级基线 41BE7475/3B430C31/3B471CCE）。
// 两臂同时打印 min_ema/开门轮次作对照：实测 0 态同样开门（质量门推导成立），
// 但缺省态均衡点更低 ⇒ min_ema 显著更低（结构性差异：p* = t̄/(1+nneg/D) 中
// D=13 vs D=84 ⇒ 0.028 vs 0.099，EMA 滞后故实测 0.05 vs 0.18），断言该序关系；
// 开门轮次缺省并不更早（实测 min 轮 119 vs 105），故不断言轮次、仅打印。
DEBUG_TEST_F(yolov8_loss_fixture, negmax_gate_opens_shared_bias_cascade) {
    const Tensor target({1, 5}, {0.0f, 0.1f, 0.1f, 0.9f, 0.9f});
    std::vector<float> data(k_denom_total, 0.0f);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = 0.1f * std::sin(static_cast<float>(i) * 0.01f);
    const auto offs = make_cls_offsets_1cls();
    for (size_t o : offs) data[o] = 1.0f;   // 初值 p≈0.73 > 0.5 ⇒ 起手门关（ema 初值 1.0）

    constexpr int k_rounds = 120;
    constexpr float k_lr = 0.25f;
    struct CascadeArm {
        float min_ema = 1.0f;
        int min_ema_round = -1;
        bool ever_phase_b = false;
        int phase_switch = 0;
        float final_logit = 0.0f;
    };
    // 单臂联跑：mode=缺省（修复后口径）/ mode=0（neg_cls_denom=0 旧行为 ÷na）
    auto run_arm = [&](int mode) {
        CascadeArm r;
        Yolov8Loss loss;
        auto p = make_denom_params("cqglw_taa");
        if (mode == 0) p["neg_cls_denom"] = 0;
        DEBUG_EXPECT_TRUE(loss.setup(p).ok());
        auto* asg = dynamic_cast<training::CqglwTaaAssigner*>(loss.assigner().get());
        DEBUG_EXPECT_TRUE(asg != nullptr);
        if (!asg) return r;
        if (mode == 0) DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), 0.0f, 0.0f);
        else DEBUG_EXPECT_FLOAT_EQ(loss.neg_cls_denom(), -1.0f, 0.0f);   // 缺省=修复后口径
        std::vector<float> d = data;
        for (int round = 0; round < k_rounds; ++round) {
            Tensor pred({k_denom_total}, d);
            auto g = loss.gradient(pred, target);
            DEBUG_EXPECT_TRUE(g.ok());
            if (!g.ok()) break;
            const auto& gv = g.value().values();
            float net = 0.0f;
            for (size_t o : offs) net += gv[o];            // 共享 bias 梯度 = 通道净和
            const float delta = -k_lr * net;               // b ← b − lr·Σgrad
            for (size_t o : offs) d[o] += delta;           // 同步平移全部 cls logit
            // 本轮 gradient 内 assign 已推进 ema_/last_neg_max_/in_phase_b_
            const float ema = asg->ema_value();
            if (ema < r.min_ema) { r.min_ema = ema; r.min_ema_round = round; }
            if (asg->in_phase_b()) r.ever_phase_b = true;
        }
        r.phase_switch = asg->phase_switch_count();
        r.final_logit = d[offs[0]];
        return r;
    };

    const CascadeArm arm_def = run_arm(-1);   // 缺省（÷max(num_pos,1)）
    const CascadeArm arm_zero = run_arm(0);   // 0 态（÷na 对照臂）
    std::cout << "[NEGMAX-CASCADE] 缺省 min_ema=" << arm_def.min_ema
              << " @round=" << arm_def.min_ema_round
              << " ever_phase_b=" << (arm_def.ever_phase_b ? 1 : 0)
              << " phase_switch=" << arm_def.phase_switch
              << " final_net_logit=" << arm_def.final_logit << std::endl;
    std::cout << "[NEGMAX-CASCADE] 0态  min_ema=" << arm_zero.min_ema
              << " @round=" << arm_zero.min_ema_round
              << " ever_phase_b=" << (arm_zero.ever_phase_b ? 1 : 0)
              << " phase_switch=" << arm_zero.phase_switch
              << " final_net_logit=" << arm_zero.final_logit << std::endl;

    // 缺省臂冒烟断言：ema 能跌破 0.5、阶段B 开门（缺省路径接通 + 门机制可达）
    DEBUG_EXPECT_TRUE(arm_def.min_ema < 0.5f);
    DEBUG_EXPECT_TRUE(arm_def.ever_phase_b);
    DEBUG_EXPECT_TRUE(arm_def.phase_switch >= 1);
    // 0 态对照（实证：共享 bias 均匀平移下两态均开门——无区分力，如实记录；
    // 若 0 态意外卡门不开则质量门推导被推翻，此断言转为双臂强断言的一半）
    DEBUG_EXPECT_TRUE(arm_zero.min_ema < 0.5f);
    DEBUG_EXPECT_TRUE(arm_zero.ever_phase_b);
    DEBUG_EXPECT_TRUE(arm_zero.phase_switch >= 1);
    // 两态结构性差异：缺省 ÷num_pos 负锚打压更强 ⇒ 均衡点更低 ⇒ min_ema 更低
    //（实测 0.052 vs 0.181；若此序翻转说明缺省分母口径异常）
    DEBUG_EXPECT_TRUE(arm_def.min_ema < arm_zero.min_ema);
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    // 注册内置损失（yolov8 等在 builtin_registry 中，幂等）
    AI::neural_network::ensure_built_in_registered();
    return debug::test::run_all_tests();
}

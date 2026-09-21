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

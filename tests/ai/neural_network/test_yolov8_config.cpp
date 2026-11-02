// test_yolov8_config.cpp - YOLOv8 配置驱动端到端测试
// 验证 YOLOv8n 预设配置的解析、网络构建、算子注册和前向传播
//
// 测试内容：
// - ConfigParser 解析 YOLOV8N_JSON 写出的临时配置文件，验证 name/version/operators 数量
// - NetworkBuilder from_config 构建网络，验证 operator_count > 0
// - OperatorRegistry 验证所有 YOLOv8 相关类型已注册
// - 从配置构建算子链，用小尺寸输入验证前向传播不崩溃

#include "debug/test.hpp"
#include "asset_skip.h"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/builder/network_builder.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/loss/yolov8_loss.h"
#include "AI/neural_network/training/cqglw_taa_assigner.h"
#include "AI/neural_network/training/task_aligned_assigner.h"
#include "AI/neural_network/operators/conv2d_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/silu_operator.h"
#include "AI/neural_network/operators/c2f_operator.h"
#include "AI/neural_network/operators/sppf_operator.h"
#include "AI/neural_network/operators/upsample_operator.h"
#include "AI/neural_network/operators/concat_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/operators/dense_operator.h"
#include "AI/neural_network/operators/activation_operator.h"
#include "AI/neural_network/operators/pooling_operator.h"
#include "AI/neural_network/core/tensor.h"
#include "message/print.hpp"

#include <string>
#include <memory>
#include <vector>
#include <random>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <any>

#include <nlohmann/json.hpp>

using namespace AI::neural_network;
using namespace AI::neural_network::operators;
using namespace AI::neural_network::registry;
using namespace AI::neural_network::builder;

// ==============================================================================
// 辅助：将 YOLOV8N_JSON 预设写入临时配置文件
// （原依赖的 tests/ai/neural_network/yolov8s_config.json 在 3af14c5a 重写
//   yolov8_presets.h 后已废弃、全仓不存在；改用现存的 YOLOV8N_JSON 预设）
// ==============================================================================

static std::string write_temp_config() {
    std::error_code ec;
    auto base = std::filesystem::temp_directory_path(ec);
    if (ec) base = std::filesystem::current_path();
    auto path = base / "yolov8n_test_config.json";
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return {};
    ofs << AI::neural_network::yolov8::presets::YOLOV8N_JSON;
    ofs.close();
    return path.string();
}

// ==============================================================================
// 测试夹具
// ==============================================================================

class yolov8_config_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        config_path = write_temp_config();
    }
    void tear_down() override {
        // 清理临时配置文件（失败不影响测试）
        if (!config_path.empty()) {
            std::error_code ec;
            std::filesystem::remove(config_path, ec);
        }
    }

    std::string config_path;
};

// ==============================================================================
// 1. ConfigParser 测试：解析 YOLOV8N_JSON 写出的临时配置文件
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, parse_config_file) {
    DEBUG_EXPECT_FALSE(config_path.empty());

    auto result = ConfigParser::parse_network(config_path);
    DEBUG_EXPECT_TRUE(result.ok());

    if (result.ok()) {
        auto& cfg = result.value();
        // 3af14c5a 后预设仅存 YOLOv8n（name="yolov8n"，原 yolov8s 已删）
        DEBUG_EXPECT_STREQ(cfg.name.c_str(), "yolov8n");
        DEBUG_EXPECT_STREQ(cfg.version.c_str(), "1.0");
        // 新架构（对齐官方 YAML）算子数 = 37（手数 YOLOV8N_JSON operators 段）
        DEBUG_EXPECT_EQ(cfg.operators.size(), static_cast<size_t>(37));
    }
}

// ==============================================================================
// 2. NetworkBuilder 测试：from_config 构建网络
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, build_network_from_config) {
    DEBUG_EXPECT_FALSE(config_path.empty());

    auto result = NetworkBuilder::from_config(config_path);
    DEBUG_EXPECT_TRUE(result.ok());

    if (result.ok()) {
        auto& network = result.value();
        DEBUG_EXPECT_STREQ(network->name().c_str(), "yolov8n");
        DEBUG_EXPECT_GT(network->operator_count(), static_cast<size_t>(0));
        // 验证算子数量与配置一致（BasicNetwork 按 config 逐条存储，不做融合折叠）
        DEBUG_EXPECT_EQ(network->operator_count(), static_cast<size_t>(37));
    }
}

// ==============================================================================
// 3. OperatorRegistry 测试：验证所有 YOLOv8 相关类型已注册
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, all_yolov8_types_registered) {
    // 验证所有 YOLOv8 相关算子类型已注册
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("conv2d"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("batch_norm"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("silu"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("c2f"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("sppf"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("upsample"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("concat"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("detect_head"));

    // 验证附加算子类型
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("relu"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("sigmoid"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("max_pool2d"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("avg_pool2d"));
    DEBUG_EXPECT_TRUE(OperatorRegistry::is_registered("dense"));
}

// ==============================================================================
// 4. OperatorRegistry 测试：从注册表创建每个算子
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, create_operators_from_registry) {
    std::vector<std::string> types = {
        "conv2d", "batch_norm", "silu", "c2f", "sppf",
        "upsample", "concat", "detect_head"
    };
    for (auto& type : types) {
        auto result = OperatorRegistry::create(type);
        DEBUG_EXPECT_TRUE(result.ok());
    }
}

// ==============================================================================
// 5. 前向传播测试：从配置构建算子链，验证前向传播不崩溃
//    测试 backbone 链：conv2d → batch_norm → silu → upsample
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_backbone_chain) {
    std::mt19937 rng(42);

    // --- 创建 stem_conv: Conv2d(3 -> 32, k=3, s=2, p=1) ---
    Conv2dOperator conv(3, 32, 3, 2, 1);
    auto init_ok = conv.init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 输入: [3, 8, 8] (C, H, W)
    Tensor input({3, 8, 8});
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = dist(rng);
    }

    auto conv_out = conv.forward(input);
    DEBUG_EXPECT_TRUE(conv_out.ok());
    // 输出形状: [32, 4, 4] (H_out = (8+2*1-3)/2+1 = 4)
    if (conv_out.ok()) {
        DEBUG_EXPECT_EQ(conv_out.value().dim(0), static_cast<size_t>(32));
        DEBUG_EXPECT_EQ(conv_out.value().dim(1), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(conv_out.value().dim(2), static_cast<size_t>(4));
    }

    // --- 创建 stem_bn: BatchNorm(32) ---
    BatchNormOperator bn(32);
    bn.set_training(false);  // 推理模式
    auto init_bn = bn.init_params(rng);
    DEBUG_EXPECT_TRUE(init_bn.ok());

    if (conv_out.ok()) {
        auto bn_out = bn.forward(conv_out.value());
        DEBUG_EXPECT_TRUE(bn_out.ok());
        if (bn_out.ok()) {
            DEBUG_EXPECT_EQ(bn_out.value().dim(0), static_cast<size_t>(32));
            DEBUG_EXPECT_EQ(bn_out.value().dim(1), static_cast<size_t>(4));
            DEBUG_EXPECT_EQ(bn_out.value().dim(2), static_cast<size_t>(4));

            // --- 创建 stem_silu: SiLU ---
            SiluOperator silu;
            auto silu_out = silu.forward(bn_out.value());
            DEBUG_EXPECT_TRUE(silu_out.ok());
            if (silu_out.ok()) {
                DEBUG_EXPECT_EQ(silu_out.value().dim(0), static_cast<size_t>(32));
                DEBUG_EXPECT_EQ(silu_out.value().dim(1), static_cast<size_t>(4));
                DEBUG_EXPECT_EQ(silu_out.value().dim(2), static_cast<size_t>(4));

                // --- 测试 upsample: Upsample(scale=2, nearest) ---
                UpsampleOperator upsample(2, "nearest");
                auto up_out = upsample.forward(silu_out.value());
                DEBUG_EXPECT_TRUE(up_out.ok());
                if (up_out.ok()) {
                    DEBUG_EXPECT_EQ(up_out.value().dim(0), static_cast<size_t>(32));
                    DEBUG_EXPECT_EQ(up_out.value().dim(1), static_cast<size_t>(8));
                    DEBUG_EXPECT_EQ(up_out.value().dim(2), static_cast<size_t>(8));
                }
            }
        }
    }
}

// ==============================================================================
// 6. 前向传播测试：C2f 算子 setup 和 forward
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_c2f) {
    std::mt19937 rng(42);

    // 创建 C2f(32 -> 64, n=1, shortcut=true)
    auto c2f_result = OperatorRegistry::create("c2f");
    DEBUG_EXPECT_TRUE(c2f_result.ok());
    auto* c2f = static_cast<C2fOperator*>(c2f_result.value().get());

    OperatorConfig c2f_cfg;
    c2f_cfg.type = "c2f";
    c2f_cfg.name = "stage2";
    c2f_cfg.params["in_channels"] = 32;
    c2f_cfg.params["out_channels"] = 64;
    c2f_cfg.params["n"] = 1;
    c2f_cfg.params["shortcut"] = true;

    auto setup_ok = c2f->setup(c2f_cfg);
    DEBUG_EXPECT_TRUE(setup_ok.ok());

    auto init_ok = c2f->init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 输入: [1, 32, 4, 4] (N, C, H, W) — C2f 要求 4D 输入
    Tensor input({1, 32, 4, 4});
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = dist(rng);
    }

    auto out = c2f->forward(input);
    DEBUG_EXPECT_TRUE(out.ok());
    // 输出形状: [1, 64, 4, 4]
    if (out.ok()) {
        DEBUG_EXPECT_EQ(out.value().dim(0), static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(out.value().dim(1), static_cast<size_t>(64));
        DEBUG_EXPECT_EQ(out.value().dim(2), static_cast<size_t>(4));
        DEBUG_EXPECT_EQ(out.value().dim(3), static_cast<size_t>(4));
    }
}

// ==============================================================================
// 7. 前向传播测试：SPPF 算子 setup 和 forward
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_sppf) {
    std::mt19937 rng(42);

    // 创建 SPPF(512 -> 256, kernel=5)
    auto sppf_result = OperatorRegistry::create("sppf");
    DEBUG_EXPECT_TRUE(sppf_result.ok());
    auto* sppf = static_cast<SPPFOperator*>(sppf_result.value().get());

    OperatorConfig sppf_cfg;
    sppf_cfg.type = "sppf";
    sppf_cfg.name = "sppf";
    sppf_cfg.params["in_channels"] = 512;
    sppf_cfg.params["out_channels"] = 256;
    sppf_cfg.params["kernel_size"] = 5;

    auto setup_ok = sppf->setup(sppf_cfg);
    DEBUG_EXPECT_TRUE(setup_ok.ok());

    auto init_ok = sppf->init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 输入: [1, 512, 2, 2]（4D，小尺寸，避免过大内存）
    Tensor input({1, 512, 2, 2});
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (size_t i = 0; i < input.size(); ++i) {
        input.data()[i] = dist(rng);
    }

    auto out = sppf->forward(input);
    DEBUG_EXPECT_TRUE(out.ok());
    // 输出形状: [1, 256, 2, 2]
    if (out.ok()) {
        DEBUG_EXPECT_EQ(out.value().dim(0), static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(out.value().dim(1), static_cast<size_t>(256));
        DEBUG_EXPECT_EQ(out.value().dim(2), static_cast<size_t>(2));
        DEBUG_EXPECT_EQ(out.value().dim(3), static_cast<size_t>(2));
    }
}

// ==============================================================================
// 8. 前向传播测试：DetectHead setup 和 forward_multi
// ==============================================================================

DEBUG_TEST_F(yolov8_config_fixture, forward_propagation_detect_head) {
    std::mt19937 rng(42);

    // 创建 DetectHead(in_channels=[64,128,256], num_classes=80, reg_max=16)
    auto detect_result = OperatorRegistry::create("detect_head");
    DEBUG_EXPECT_TRUE(detect_result.ok());
    auto* detect = static_cast<DetectHeadOperator*>(detect_result.value().get());

    OperatorConfig detect_cfg;
    detect_cfg.type = "detect_head";
    detect_cfg.name = "detect";
    detect_cfg.params["in_channels_list"] = std::vector<int>{64, 128, 256};
    detect_cfg.params["num_classes"] = 80;
    detect_cfg.params["reg_max"] = 16;

    auto setup_ok = detect->setup(detect_cfg);
    DEBUG_EXPECT_TRUE(setup_ok.ok());

    auto init_ok = detect->init_params(rng);
    DEBUG_EXPECT_TRUE(init_ok.ok());

    // 构造 3 个尺度输入
    std::vector<Tensor> inputs;
    inputs.emplace_back(Tensor({1, 64, 8, 8}));
    inputs.emplace_back(Tensor({1, 128, 4, 4}));
    inputs.emplace_back(Tensor({1, 256, 2, 2}));

    // 填充随机数据
    std::uniform_real_distribution<float> dist(-0.5f, 0.5f);
    for (auto& t : inputs) {
        for (size_t i = 0; i < t.size(); ++i) {
            t.data()[i] = dist(rng);
        }
    }

    auto out = detect->forward_multi(inputs);
    DEBUG_EXPECT_TRUE(out.ok());
}

// ==============================================================================
// behavior_rev 配置面（T2/T3/T5；loss 层）——office 夹具 / 序列化回环 /
// task_aligned 静默忽略（E7）/ 预设钉 V1 守护
// 依据：手册 cqglw_taa_assigner.md §5.9；E2 缺省 V1、E3 V1≡V2、E6 显式键永远赢。
// ==============================================================================

namespace {

using AI::neural_network::loss::Yolov8Loss;
using AI::neural_network::training::CqglwTaaAssigner;
using AI::neural_network::training::Target;

// 一轮 assign 的位级比对（两分配器各自全新、调用序列相同 ⇒ 结果必须逐位一致）
void expect_assign_bitwise_identical(AI::neural_network::training::AssignerBase& a,
                                     AI::neural_network::training::AssignerBase& b) {
    std::vector<std::pair<float, float>> centers = {{0.45f, 0.45f}, {0.55f, 0.55f}};
    std::vector<std::array<float, 4>> boxes = {
        {0.42f, 0.42f, 0.48f, 0.48f}, {0.405f, 0.405f, 0.595f, 0.595f}};
    std::vector<std::vector<float>> scores = {{2.1f}, {-1.0f}};
    std::vector<Target> gts = {Target{0, 0.4f, 0.4f, 0.6f, 0.6f}};
    auto ra = a.assign(centers, boxes, scores, gts);
    auto rb = b.assign(centers, boxes, scores, gts);
    DEBUG_EXPECT_TRUE(ra.ok() && rb.ok());
    const auto& A = ra.value();
    const auto& B = rb.value();
    DEBUG_EXPECT_TRUE(A.num_pos == B.num_pos);
    for (size_t i = 0; i < A.target_classes.size(); ++i) {
        DEBUG_EXPECT_TRUE(A.target_classes[i] == B.target_classes[i]);
        DEBUG_EXPECT_TRUE(A.target_gt_inds[i] == B.target_gt_inds[i]);
        DEBUG_EXPECT_TRUE(A.target_scores[i] == B.target_scores[i]);    // 精确 ==（位级）
        DEBUG_EXPECT_TRUE(A.target_weights[i] == B.target_weights[i]);
    }
}

// 核对 cqglw_taa 分配器全部键落在 V1 缺省（与全新实例逐值精确相等）
void expect_cqglw_assigner_is_v1_defaults(CqglwTaaAssigner& a) {
    CqglwTaaAssigner fresh;
    DEBUG_EXPECT_TRUE(a.topk() == fresh.topk());
    DEBUG_EXPECT_TRUE(a.alpha() == fresh.alpha());
    DEBUG_EXPECT_TRUE(a.beta() == fresh.beta());
    DEBUG_EXPECT_TRUE(a.eps() == fresh.eps());
    DEBUG_EXPECT_TRUE(a.negmax_threshold() == fresh.negmax_threshold());
    DEBUG_EXPECT_TRUE(a.ema_alpha() == fresh.ema_alpha());
    DEBUG_EXPECT_TRUE(a.gtmin() == fresh.gtmin());
    DEBUG_EXPECT_TRUE(a.boost_ema() == fresh.boost_ema());
    DEBUG_EXPECT_TRUE(a.soft_gamma() == fresh.soft_gamma());
    DEBUG_EXPECT_TRUE(a.soft_floor() == fresh.soft_floor());
    DEBUG_EXPECT_TRUE(a.align_ema() == fresh.align_ema());
    DEBUG_EXPECT_TRUE(a.stage_a_score_ema() == fresh.stage_a_score_ema());
    DEBUG_EXPECT_TRUE(a.conflict_rule() == fresh.conflict_rule());
    DEBUG_EXPECT_TRUE(a.falloff_boost() == fresh.falloff_boost());
    DEBUG_EXPECT_TRUE(a.greedy_fallback() == fresh.greedy_fallback());
    DEBUG_EXPECT_TRUE(a.falloff_skip_starved_gt() == fresh.falloff_skip_starved_gt());
    DEBUG_EXPECT_TRUE(a.monitor_interval() == fresh.monitor_interval());
    DEBUG_EXPECT_TRUE(a.min_pos_iou() == fresh.min_pos_iou());
    DEBUG_EXPECT_TRUE(a.size_select_gamma() == fresh.size_select_gamma());
    DEBUG_EXPECT_TRUE(a.select_w_geo_gamma() == fresh.select_w_geo_gamma());
    DEBUG_EXPECT_TRUE(a.w_geo_boost_enable() == fresh.w_geo_boost_enable());
    DEBUG_EXPECT_TRUE(a.w_geo_boost_min() == fresh.w_geo_boost_min());
    DEBUG_EXPECT_TRUE(a.w_geo_boost_qmin() == fresh.w_geo_boost_qmin());
    DEBUG_EXPECT_TRUE(a.boost_no_align_dilute() == fresh.boost_no_align_dilute());
    DEBUG_EXPECT_STREQ(a.behavior_rev().c_str(), "V1");
}

} // namespace

// 9. office 夹具（外部官方模型，真实文件）：yolov8n-office-old_config.json 的 loss.params
//    是空的（assigner_type 与 25 键一个都没写）⇒ 一切落默认 = behavior_rev V1。
//    断言：setup 后分配器参数面 ≡ V1 缺省臂 + 一轮 assign 结果与 V1 臂逐位一致。
//    （这正是 rev 要保护的对象：稀疏 config + 变化默认 = 静默漂移，见 §5.9）
//
//    资产语义（与 test_onnx_standard_export / test_ultralytics_recognizer 同一口径）：
//    该 config 位于 `.gitignore` 的 `res/` 规则下、不入库（clean clone 必然缺失）。
//    缺失时本用例打印 [SKIP] 后 return（不执行断言），main 统一返回资产缺失跳过码 77；
//    MYLIB_REQUIRE_ASSETS 置位时改为失败码 1。资产就位时照旧跑完全部断言。
namespace {
const std::string& office_config_path_ref() {
    static const std::string p = std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old_config.json";
    return p;
}
} // namespace

DEBUG_TEST_F(yolov8_config_fixture, loss_office_config_defaults_to_v1) {
    const std::string& office = office_config_path_ref();
    if (!test_assets::exists(office)) {
        std::cout << "[SKIP] 真实模型配置不存在：" << office
                  << "（该文件未入库，需要时从备份/训练产物放入）" << std::endl;
        return;
    }
    auto parsed = ConfigParser::parse_network(office);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (!parsed.ok()) return;
    auto& cfg = parsed.value();
    DEBUG_EXPECT_STREQ(cfg.loss.type.c_str(), "yolov8");
    DEBUG_EXPECT_TRUE(cfg.loss.params.empty());   // 外部官方模型：空 params 通例（事实 3）

    Yolov8Loss office_loss;
    DEBUG_EXPECT_TRUE(office_loss.setup(cfg.loss.params).ok());
    auto* oa = dynamic_cast<CqglwTaaAssigner*>(office_loss.assigner().get());
    DEBUG_EXPECT_TRUE(oa != nullptr);
    if (!oa) return;
    DEBUG_EXPECT_STREQ(office_loss.assigner_type().c_str(), "cqglw_taa");
    expect_cqglw_assigner_is_v1_defaults(*oa);

    // 一轮 assign 与 V1 缺省臂逐位一致
    CqglwTaaAssigner v1_arm;
    expect_assign_bitwise_identical(*oa, v1_arm);
}

// 10. 序列化回环（最隐蔽倒退的守护）：rev="V2" 存 serialize_config → parse → 新实例
//     setup → 二次 serialize 逐字节一致 + 读回仍 "V2"。缺省实例反向钉子：未注入
//     behavior_rev 时 serialize 不含该键（缺省 V1 无需写出，回环后仍缺省 V1）。
DEBUG_TEST_F(yolov8_config_fixture, loss_behavior_rev_serialize_roundtrip) {
    AI::neural_network::ensure_built_in_registered();
    std::map<std::string, std::any> p;
    p["assigner_type"] = std::string("cqglw_taa");
    p["behavior_rev"] = std::string("V2");
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(p).ok());
    auto s1 = l.serialize_config();
    DEBUG_EXPECT_TRUE(s1.ok());
    DEBUG_EXPECT_TRUE(s1.value().find("\"behavior_rev\":\"V2\"") != std::string::npos);
    auto* cq = dynamic_cast<CqglwTaaAssigner*>(l.assigner().get());
    DEBUG_EXPECT_TRUE(cq != nullptr);
    if (cq) DEBUG_EXPECT_STREQ(cq->behavior_rev().c_str(), "V2");

    // parse（nlohmann 真 JSON 解析，模拟 checkpoint 恢复路径）→ 重建 → 逐字节一致
    auto j = nlohmann::json::parse(s1.value(), nullptr, false);
    DEBUG_EXPECT_TRUE(j.is_object());
    std::map<std::string, std::any> rp;
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (it.value().is_string())       rp[it.key()] = it.value().get<std::string>();
        else if (it.value().is_boolean()) rp[it.key()] = it.value().get<bool>();
        else if (it.value().is_number_integer()) rp[it.key()] = it.value().get<int>();
        else if (it.value().is_number_float())   rp[it.key()] = it.value().get<double>();
    }
    DEBUG_EXPECT_EQ(rp.count("behavior_rev"), size_t(1));
    Yolov8Loss l2;
    DEBUG_EXPECT_TRUE(l2.setup(rp).ok());
    auto s2 = l2.serialize_config();
    DEBUG_EXPECT_TRUE(s2.ok());
    DEBUG_EXPECT_TRUE(s2.value() == s1.value());   // 逐字节一致（V2 不丢版本）
    auto* cq2 = dynamic_cast<CqglwTaaAssigner*>(l2.assigner().get());
    DEBUG_EXPECT_TRUE(cq2 != nullptr);
    if (cq2) DEBUG_EXPECT_STREQ(cq2->behavior_rev().c_str(), "V2");

    // 缺省反向钉子：不带 rev 的实例 serialize 不含 behavior_rev（map-only 有才写）
    Yolov8Loss ldef;
    std::map<std::string, std::any> pd;
    pd["assigner_type"] = std::string("cqglw_taa");
    DEBUG_EXPECT_TRUE(ldef.setup(pd).ok());
    auto sd = ldef.serialize_config();
    DEBUG_EXPECT_TRUE(sd.ok());
    DEBUG_EXPECT_TRUE(sd.value().find("\"behavior_rev\"") == std::string::npos);
}

// 11. E7：assigner_type=task_aligned 时 behavior_rev 静默忽略——不报错、不半生效
//     （键表过滤：task_aligned 的 config_keys() 无此键 ⇒ 不透传、不序列化）。
DEBUG_TEST_F(yolov8_config_fixture, loss_task_aligned_ignores_behavior_rev) {
    AI::neural_network::ensure_built_in_registered();
    std::map<std::string, std::any> p;
    p["assigner_type"] = std::string("task_aligned");
    p["behavior_rev"] = std::string("V2");
    p["topk"] = 7;
    Yolov8Loss l;
    DEBUG_EXPECT_TRUE(l.setup(p).ok());   // 不报错
    DEBUG_EXPECT_STREQ(l.assigner_type().c_str(), "task_aligned");
    auto* ta = dynamic_cast<AI::neural_network::training::TaskAlignedAssigner*>(
        l.assigner().get());
    DEBUG_EXPECT_TRUE(ta != nullptr);
    if (ta) DEBUG_EXPECT_EQ(ta->topk(), 7);   // 显式键照常生效（rev 不干扰其它键）

    // 不半生效：序列化里不得出现 behavior_rev（未被任何键表认领 ⇒ 不进累积 map）
    auto s = l.serialize_config();
    DEBUG_EXPECT_TRUE(s.ok());
    DEBUG_EXPECT_TRUE(s.value().find("\"behavior_rev\"") == std::string::npos);
}

// 12. T3 预设钉 V1 守护：YOLOV8N_JSON 预设的 loss.params 必须显式带
//     behavior_rev="V1"（语义锚点，防有人误删）；经 ConfigParser 解析后 setup
//     读回 behavior_rev()=="V1"（预设 → 白名单透传 → configure 全链路通）。
DEBUG_TEST_F(yolov8_config_fixture, loss_preset_pins_behavior_rev_v1) {
    auto j = nlohmann::json::parse(AI::neural_network::yolov8::presets::YOLOV8N_JSON,
                                   nullptr, false);
    DEBUG_EXPECT_TRUE(j.is_object());
    if (!j.is_object()) return;
    DEBUG_EXPECT_TRUE(j.contains("loss"));
    DEBUG_EXPECT_TRUE(j["loss"].contains("params"));
    DEBUG_EXPECT_TRUE(j["loss"]["params"].contains("behavior_rev"));
    if (j["loss"]["params"].contains("behavior_rev")) {
        DEBUG_EXPECT_STREQ(j["loss"]["params"]["behavior_rev"].get<std::string>().c_str(),
                           "V1");
    }

    // 全链路：预设 JSON → 临时文件 → ConfigParser → loss.params → setup → 读回 V1
    const std::string path = write_temp_config();
    DEBUG_EXPECT_FALSE(path.empty());
    auto parsed = ConfigParser::parse_network(path);
    DEBUG_EXPECT_TRUE(parsed.ok());
    if (parsed.ok()) {
        AI::neural_network::ensure_built_in_registered();
        Yolov8Loss loss;
        DEBUG_EXPECT_TRUE(loss.setup(parsed.value().loss.params).ok());
        auto* cq = dynamic_cast<CqglwTaaAssigner*>(loss.assigner().get());
        DEBUG_EXPECT_TRUE(cq != nullptr);
        if (cq) DEBUG_EXPECT_STREQ(cq->behavior_rev().c_str(), "V1");
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);

    // 一次性注册全部内置算子/损失/优化器/分配器（幂等）
    ensure_built_in_registered();

    print(MES::_inf, "============================================");
    print(MES::_inf, "  YOLOv8n 配置驱动端到端测试");
    print(MES::_inf, "============================================");

    const int rc = debug::test::run_all_tests();
    if (rc != 0) return rc;   // 真实断言失败优先，绝不被资产跳过码掩盖

    // 资产缺失：默认 → 77（CTest 依据 SKIP_RETURN_CODE 记 Skipped）；
    // MYLIB_REQUIRE_ASSETS 置位 → 1（记 Failed，并打印 [REQUIRE-ASSETS] 原因）
    const std::vector<std::string> needed{office_config_path_ref()};
    return test_assets::missing_assets_exit_code(
        test_assets::missing_assets(needed, /*verbose=*/false));
}

// test_pose_config.cpp - YOLOv8 pose 预设配置测试（T1）
// 覆盖：
//   1) 两条 pose 预设 JSON 均过 ConfigParser::parse_json 与 validate；
//   2) 标准 yolov8n-pose 与上游 yolov8-pose.yaml（scale n）层结构逐层一致；
//   3) 魔改变体与 python 真源结构键一致（kpt_shape=[3,3]、flip_idx=[0,1,2]、
//      pose_head 通道 [16,16,9] x 3 等）；
//   4) MODEL_PRESETS 注册两条 pose 预设（训练界面可见）。
// 只读真源（测试不依赖外部路径，逐键核对后固化为下面的期望表）：
//   E:\文档\work_space\python\除草机-框选-关键点模型\configs\dataset.yaml
//   E:\文档\work_space\python\除草机-框选-关键点模型\src\keypoint_schema.py
//   E:\文档\work_space\python\除草机-框选-关键点模型\third_party\ultralytics\cfg\models\v8\yolov8-pose.yaml
//   examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/yolov8n-pose-关键点-框选.onnx
//   （cv4 权重形状 [16,64,3,3]/[16,16,3,3]/[9,16,1,1]，三尺度同构；首层输入通道 64/128/256 不同）

#include "debug/test.hpp"
#include "AI/neural_network/config/config_parser.h"
#include "AI/neural_network/config/yolov8_pose_presets.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "train/train_presets.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using json = nlohmann::json;

const char* const kPoseStdName = "yolov8n-pose";
const char* const kPoseKptName = "yolov8n-pose-kpt";

const json* find_op(const json& root, const std::string& name) {
    for (const auto& op : root.at("operators")) {
        if (op.at("name").get<std::string>() == name) return &op;
    }
    return nullptr;
}

void expect_int_param(const json& op, const char* key, int want) {
    DEBUG_EXPECT_TRUE(op.contains("params"));
    if (!op.contains("params")) return;
    const auto& params = op.at("params");
    DEBUG_EXPECT_TRUE(params.contains(key));
    if (params.contains(key)) {
        DEBUG_EXPECT_EQ(params.at(key).get<int>(), want);
    }
}

void expect_int_list_param(const json& op, const char* key, const std::vector<int>& want) {
    DEBUG_EXPECT_TRUE(op.contains("params"));
    if (!op.contains("params")) return;
    const auto& params = op.at("params");
    DEBUG_EXPECT_TRUE(params.contains(key));
    if (params.contains(key)) {
        DEBUG_EXPECT_TRUE(params.at(key).get<std::vector<int>>() == want);
    }
}

void expect_conv_layer(const json& root, const char* conv_name, const char* bn_name,
                      int in_channels, int out_channels) {
    const json* conv = find_op(root, conv_name);
    DEBUG_EXPECT_TRUE(conv != nullptr);
    if (conv) {
        DEBUG_EXPECT_STREQ(conv->at("type").get<std::string>().c_str(), "conv2d");
        expect_int_param(*conv, "in_channels", in_channels);
        expect_int_param(*conv, "out_channels", out_channels);
        expect_int_param(*conv, "kernel_size", 3);
        expect_int_param(*conv, "stride", 2);
        expect_int_param(*conv, "padding", 1);
    }
    const json* bn = find_op(root, bn_name);
    DEBUG_EXPECT_TRUE(bn != nullptr);
    if (bn) {
        DEBUG_EXPECT_STREQ(bn->at("type").get<std::string>().c_str(), "batch_norm");
        expect_int_param(*bn, "num_features", out_channels);
    }
}

void expect_c2f(const json& root, const char* name, int in_channels, int out_channels,
                int n, bool shortcut) {
    const json* op = find_op(root, name);
    DEBUG_EXPECT_TRUE(op != nullptr);
    if (!op) return;
    DEBUG_EXPECT_STREQ(op->at("type").get<std::string>().c_str(), "c2f");
    expect_int_param(*op, "in_channels", in_channels);
    expect_int_param(*op, "out_channels", out_channels);
    expect_int_param(*op, "n", n);
    if (op->at("params").contains("shortcut")) {
        DEBUG_EXPECT_TRUE(op->at("params").at("shortcut").get<bool>() == shortcut);
    } else {
        DEBUG_EXPECT_TRUE(false);
    }
}

// 层表核对：yaml 层号 0..22 展开（Conv -> conv2d+batch_norm+silu，Pose -> detect+pose_head）
// 期望表逐键对照 yolov8-pose.yaml（scale n: depth 0.33 / width 0.25）与 python 真源。
void expect_layer_table(const json& root, int kpt_points, const std::vector<int>& cbs_channels) {
    const auto& ops = root.at("operators");
    DEBUG_EXPECT_EQ(ops.size(), static_cast<size_t>(38));

    const std::vector<std::pair<const char*, const char*>> expected_order = {
        {"conv_1", "conv2d"}, {"bn_1", "batch_norm"}, {"silu_1", "silu"},
        {"conv_2", "conv2d"}, {"bn_2", "batch_norm"}, {"silu_2", "silu"},
        {"c2f_1", "c2f"},
        {"conv_3", "conv2d"}, {"bn_3", "batch_norm"}, {"silu_3", "silu"},
        {"c2f_2", "c2f"},
        {"conv_4", "conv2d"}, {"bn_4", "batch_norm"}, {"silu_4", "silu"},
        {"c2f_3", "c2f"},
        {"conv_5", "conv2d"}, {"bn_5", "batch_norm"}, {"silu_5", "silu"},
        {"c2f_4", "c2f"},
        {"sppf", "sppf"},
        {"up_1", "upsample"}, {"concat_1", "concat"}, {"c2f_5", "c2f"},
        {"up_2", "upsample"}, {"concat_2", "concat"}, {"c2f_6", "c2f"},
        {"conv_6", "conv2d"}, {"bn_6", "batch_norm"}, {"silu_6", "silu"},
        {"concat_3", "concat"}, {"c2f_7", "c2f"},
        {"conv_7", "conv2d"}, {"bn_7", "batch_norm"}, {"silu_7", "silu"},
        {"concat_4", "concat"}, {"c2f_8", "c2f"},
        {"detect", "detect_head"}, {"pose_head", "pose_head"}};
    if (ops.size() == expected_order.size()) {
        for (size_t i = 0; i < expected_order.size(); ++i) {
            DEBUG_EXPECT_STREQ(ops[i].at("name").get<std::string>().c_str(), expected_order[i].first);
            DEBUG_EXPECT_STREQ(ops[i].at("type").get<std::string>().c_str(), expected_order[i].second);
        }
    }

    // backbone: yaml 层 0 Conv 64 -> 16, 1 Conv 128 -> 32, 2 C2f 128 -> 32 n1,
    // 3 Conv 256 -> 64, 4 C2f 256 -> 64 n2, 5 Conv 512 -> 128, 6 C2f 512 -> 128 n2,
    // 7 Conv 1024 -> 256, 8 C2f 1024 -> 256 n1, 9 SPPF
    expect_conv_layer(root, "conv_1", "bn_1", 3, 16);
    expect_conv_layer(root, "conv_2", "bn_2", 16, 32);
    expect_c2f(root, "c2f_1", 32, 32, 1, true);
    expect_conv_layer(root, "conv_3", "bn_3", 32, 64);
    expect_c2f(root, "c2f_2", 64, 64, 2, true);
    expect_conv_layer(root, "conv_4", "bn_4", 64, 128);
    expect_c2f(root, "c2f_3", 128, 128, 2, true);
    expect_conv_layer(root, "conv_5", "bn_5", 128, 256);
    expect_c2f(root, "c2f_4", 256, 256, 1, true);

    const json* sppf = find_op(root, "sppf");
    DEBUG_EXPECT_TRUE(sppf != nullptr);
    if (sppf) {
        expect_int_param(*sppf, "in_channels", 256);
        expect_int_param(*sppf, "out_channels", 256);
        expect_int_param(*sppf, "kernel_size", 5);
        expect_int_param(*sppf, "mid_channels", 128);
    }

    // head: yaml 层 10..21
    const json* up1 = find_op(root, "up_1");
    const json* up2 = find_op(root, "up_2");
    DEBUG_EXPECT_TRUE(up1 != nullptr && up2 != nullptr);
    if (up1) {
        expect_int_param(*up1, "scale_factor", 2);
        if (up1->at("params").contains("mode")) {
            DEBUG_EXPECT_STREQ(up1->at("params").at("mode").get<std::string>().c_str(), "nearest");
        } else {
            DEBUG_EXPECT_TRUE(false);
        }
    }
    if (up2) {
        expect_int_param(*up2, "scale_factor", 2);
        if (up2->at("params").contains("mode")) {
            DEBUG_EXPECT_STREQ(up2->at("params").at("mode").get<std::string>().c_str(), "nearest");
        } else {
            DEBUG_EXPECT_TRUE(false);
        }
    }
    const char* concat_names[] = {"concat_1", "concat_2", "concat_3", "concat_4"};
    for (const char* n : concat_names) {
        const json* c = find_op(root, n);
        DEBUG_EXPECT_TRUE(c != nullptr);
        if (c) expect_int_param(*c, "dim", 1);
    }
    expect_c2f(root, "c2f_5", 384, 128, 1, false);
    expect_c2f(root, "c2f_6", 192, 64, 1, false);
    expect_conv_layer(root, "conv_6", "bn_6", 64, 64);
    expect_c2f(root, "c2f_7", 192, 128, 1, false);
    expect_conv_layer(root, "conv_7", "bn_7", 128, 128);
    expect_c2f(root, "c2f_8", 384, 256, 1, false);

    // detect 分支：python 训练 nc=4 与标准 nc=1 的 cls 中间通道同为 64
    const json* detect = find_op(root, "detect");
    DEBUG_EXPECT_TRUE(detect != nullptr);
    if (detect) {
        expect_int_list_param(*detect, "in_channels_list", std::vector<int>{64, 128, 256});
        DEBUG_EXPECT_TRUE(detect->at("params").contains("num_classes"));
        if (detect->at("params").contains("num_classes")) {
            DEBUG_EXPECT_STREQ(
                detect->at("params").at("num_classes").get<std::string>().c_str(), "auto");
        }
        expect_int_param(*detect, "reg_max", 16);
        expect_int_param(*detect, "branch_depth", 3);
        expect_int_list_param(*detect, "reg_branch_channels", std::vector<int>{64, 64, 64});
        expect_int_list_param(*detect, "cls_branch_channels", std::vector<int>{64, 64, 64});
    }

    // pose 分支：cv4 = Conv(x,c4,3) + Conv(c4,c4,3) + Conv2d(c4,3K,1)，c4=max(ch[0]/4,3K)
    const json* pose = find_op(root, "pose_head");
    DEBUG_EXPECT_TRUE(pose != nullptr);
    if (pose) {
        expect_int_param(*pose, "kpt_channels", kpt_points * 3);
        expect_int_list_param(*pose, "kpt_shape", std::vector<int>{kpt_points, 3});
        expect_int_list_param(*pose, "strides", std::vector<int>{8, 16, 32});
        expect_int_list_param(*pose, "in_channels_list", std::vector<int>{64, 128, 256});
        DEBUG_EXPECT_TRUE(pose->at("params").contains("decode_folded"));
        if (pose->at("params").contains("decode_folded")) {
            DEBUG_EXPECT_TRUE(pose->at("params").at("decode_folded").get<bool>() == true);
        }
        expect_int_param(*pose, "branch_depth", 3);
        expect_int_list_param(*pose, "cbs_channels", cbs_channels);
    }
}

// 连接表：逐条对齐上游 yolov8-pose.yaml 的 from 字段；
// concat_3 第二入 = c2f_5（层 12），concat_4 第二入 = sppf（层 9）；
// Pose 层 feeding 三尺度 c2f_6/7/8 同时进 detect 与 pose_head。
void expect_connections(const json& root) {
    const std::vector<std::pair<const char*, const char*>> expected = {
        {"conv_1", "bn_1"}, {"bn_1", "silu_1"}, {"silu_1", "conv_2"},
        {"conv_2", "bn_2"}, {"bn_2", "silu_2"}, {"silu_2", "c2f_1"},
        {"c2f_1", "conv_3"}, {"conv_3", "bn_3"}, {"bn_3", "silu_3"}, {"silu_3", "c2f_2"},
        {"c2f_2", "conv_4"}, {"conv_4", "bn_4"}, {"bn_4", "silu_4"}, {"silu_4", "c2f_3"},
        {"c2f_3", "conv_5"}, {"conv_5", "bn_5"}, {"bn_5", "silu_5"}, {"silu_5", "c2f_4"},
        {"c2f_4", "sppf"},
        {"sppf", "up_1"}, {"up_1", "concat_1"}, {"c2f_3", "concat_1"}, {"concat_1", "c2f_5"},
        {"c2f_5", "up_2"}, {"up_2", "concat_2"}, {"c2f_2", "concat_2"}, {"concat_2", "c2f_6"},
        {"c2f_6", "conv_6"}, {"conv_6", "bn_6"}, {"bn_6", "silu_6"},
        {"silu_6", "concat_3"}, {"c2f_5", "concat_3"}, {"concat_3", "c2f_7"},
        {"c2f_7", "conv_7"}, {"conv_7", "bn_7"}, {"bn_7", "silu_7"},
        {"silu_7", "concat_4"}, {"sppf", "concat_4"}, {"concat_4", "c2f_8"},
        {"c2f_6", "detect"}, {"c2f_7", "detect"}, {"c2f_8", "detect"},
        {"c2f_6", "pose_head"}, {"c2f_7", "pose_head"}, {"c2f_8", "pose_head"}};
    const auto& conns = root.at("connections");
    DEBUG_EXPECT_EQ(conns.size(), expected.size());
    if (conns.size() != expected.size()) return;
    for (size_t i = 0; i < expected.size(); ++i) {
        DEBUG_EXPECT_STREQ(conns[i].at("from").get<std::string>().c_str(), expected[i].first);
        DEBUG_EXPECT_STREQ(conns[i].at("to").get<std::string>().c_str(), expected[i].second);
    }
}

void expect_loss_keys(const json& root) {
    const auto& loss = root.at("loss");
    DEBUG_EXPECT_STREQ(loss.at("type").get<std::string>().c_str(), "yolov8");
    const auto& params = loss.at("params");
    DEBUG_EXPECT_TRUE(params.contains("assigner_type"));
    DEBUG_EXPECT_TRUE(params.contains("behavior_rev"));
    DEBUG_EXPECT_TRUE(params.contains("loss_pose"));
    DEBUG_EXPECT_TRUE(params.contains("loss_vis"));
    if (params.contains("loss_pose")) {
        DEBUG_EXPECT_TRUE(params.at("loss_pose").get<double>() == 12.0);
    }
    if (params.contains("loss_vis")) {
        DEBUG_EXPECT_TRUE(params.at("loss_vis").get<double>() == 1.0);
    }
}

} // namespace

// 1. 两条 JSON 过 parse_json 与 validate；v1 算子工厂仍不注册 pose_head
DEBUG_TEST(pose_config, parse_and_validate_both_presets) {
    struct Case {
        const char* label;
        const char* text;
        const char* name;
    };
    const Case cases[] = {
        {"standard", AI::neural_network::yolov8::presets::YOLOV8N_POSE_JSON, kPoseStdName},
        {"keypoint", AI::neural_network::yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON, kPoseKptName},
    };
    for (const auto& c : cases) {
        std::printf("[pose_config] parse case=%s\n", c.label);
        auto parsed = AI::neural_network::ConfigParser::parse_json(c.text);
        DEBUG_EXPECT_TRUE(parsed.ok());
        if (!parsed.ok()) {
            std::printf("[pose_config] parse failed: %s\n", parsed.message().c_str());
            continue;
        }
        const auto& cfg = parsed.value();
        DEBUG_EXPECT_STREQ(cfg.name.c_str(), c.name);
        DEBUG_EXPECT_STREQ(cfg.version.c_str(), "1.0");
        DEBUG_EXPECT_EQ(cfg.operators.size(), static_cast<size_t>(38));
        DEBUG_EXPECT_EQ(cfg.connections.size(), static_cast<size_t>(45));
        DEBUG_EXPECT_STREQ(cfg.loss.type.c_str(), "yolov8");
        DEBUG_EXPECT_TRUE(cfg.loss.params.count("loss_pose") == 1);
        DEBUG_EXPECT_TRUE(cfg.loss.params.count("loss_vis") == 1);

        auto valid = AI::neural_network::ConfigParser::validate(cfg);
        DEBUG_EXPECT_TRUE(valid.ok());
        if (!valid.ok()) {
            std::printf("[pose_config] validate failed: %s\n", valid.message().c_str());
        }
    }

    // validate 只放行 pose_head 这个配置类型；v1 算子工厂仍确定性不创建它
    auto created = AI::neural_network::registry::OperatorRegistry::create("pose_head");
    DEBUG_EXPECT_FALSE(created.ok());
}

// 2. 标准条与上游 yolov8-pose.yaml（scale n）层结构逐层一致
DEBUG_TEST(pose_config, standard_matches_upstream_yaml) {
    const json root = json::parse(AI::neural_network::yolov8::presets::YOLOV8N_POSE_JSON);
    DEBUG_EXPECT_STREQ(root.at("name").get<std::string>().c_str(), kPoseStdName);
    DEBUG_EXPECT_TRUE(root.contains("kpt_shape"));
    if (root.contains("kpt_shape")) {
        DEBUG_EXPECT_TRUE((root.at("kpt_shape").get<std::vector<int>>() ==
                           std::vector<int>{17, 3}));
    }
    DEBUG_EXPECT_FALSE(root.contains("flip_idx"));
    expect_layer_table(root, 17, std::vector<int>(9, 51));
    expect_connections(root);
    expect_loss_keys(root);
}

// 3. 魔改条与 python 真源结构键一致（dataset.yaml / keypoint_schema.py / yolov8-pose.yaml）
DEBUG_TEST(pose_config, keypoint_variant_matches_python_source) {
    const json root =
        json::parse(AI::neural_network::yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
    DEBUG_EXPECT_STREQ(root.at("name").get<std::string>().c_str(), kPoseKptName);
    DEBUG_EXPECT_TRUE(root.contains("kpt_shape"));
    if (root.contains("kpt_shape")) {
        DEBUG_EXPECT_TRUE((root.at("kpt_shape").get<std::vector<int>>() ==
                           std::vector<int>{3, 3}));
    }
    DEBUG_EXPECT_TRUE(root.contains("flip_idx"));
    if (root.contains("flip_idx")) {
        DEBUG_EXPECT_TRUE((root.at("flip_idx").get<std::vector<int>>() ==
                           std::vector<int>{0, 1, 2}));
    }
    expect_layer_table(root, 3, std::vector<int>{16, 16, 9, 16, 16, 9, 16, 16, 9});
    expect_connections(root);
    expect_loss_keys(root);

    // 两版层结构逐点一致：除 pose_head 外全部算子逐键相等；尾段 loss/connections 共用同一宏
    const json std_root = json::parse(AI::neural_network::yolov8::presets::YOLOV8N_POSE_JSON);
    const auto& a = root.at("operators");
    const auto& b = std_root.at("operators");
    DEBUG_EXPECT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i].at("type").get<std::string>() == "pose_head") continue;
        DEBUG_EXPECT_TRUE(a[i] == b[i]);
    }
    DEBUG_EXPECT_TRUE(root.at("loss") == std_root.at("loss"));
    DEBUG_EXPECT_TRUE(root.at("connections") == std_root.at("connections"));
    DEBUG_EXPECT_TRUE(root.at("version") == std_root.at("version"));
}

// 4. MODEL_PRESETS 注册两条 pose 预设，det 预设保持原样
DEBUG_TEST(pose_config, model_presets_register_pose) {
    bool found_std = false;
    bool found_kpt = false;
    bool found_det = false;
    for (const auto& preset : app::MODEL_PRESETS) {
        if (preset.name == "yolov8n-pose") {
            found_std = true;
            DEBUG_EXPECT_STREQ(preset.json_config,
                               AI::neural_network::yolov8::presets::YOLOV8N_POSE_JSON);
        } else if (preset.name == "yolov8n-pose-kpt") {
            found_kpt = true;
            DEBUG_EXPECT_STREQ(
                preset.json_config,
                AI::neural_network::yolov8::presets::YOLOV8N_POSE_KEYPOINT_JSON);
        } else if (preset.name == "yolov8n") {
            found_det = true;
        }
    }
    DEBUG_EXPECT_TRUE(found_std);
    DEBUG_EXPECT_TRUE(found_kpt);
    DEBUG_EXPECT_TRUE(found_det);
    DEBUG_EXPECT_GE(app::MODEL_PRESETS.size(), static_cast<size_t>(4));
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

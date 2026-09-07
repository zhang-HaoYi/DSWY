// test_model_manager_integration.cpp - ModelManager 与 ModelJsonParser 集成测试
//
// 覆盖：S5 (验证)
// 验证 ModelManager 与 ModelJsonParser 的协同工作：
// - ModelManager 可以保存/加载 ONNX 模型
// - ModelManager 可以保存/加载 JSON 模型（含伴生 .bin）
// - ModelJsonParser 与 ModelManager 协同工作（通过共享文件路径读写）
// - 验证目录创建正确
// - 模型列表和删除功能正确

#include "debug/test.hpp"
#include "AI/neural_network/models/model_manager.h"
#include "parser/json/model_json_parser.h"

#include <nlohmann/json.hpp>

#include <vector>
#include <string>
#include <filesystem>
#include <algorithm>
#include <cstdint>

using namespace AI::neural_network;
using namespace parser::json;

class model_manager_integration_fixture : public debug::test::test_fixture {
protected:
    std::filesystem::path test_dir_;

    void set_up() override {
        test_dir_ = std::filesystem::temp_directory_path() / "nn_model_manager_integration_test";
        std::error_code ec;
        std::filesystem::remove_all(test_dir_, ec);
    }

    void tear_down() override {
        std::error_code ec;
        std::filesystem::remove_all(test_dir_, ec);
    }
};

// ==============================================================================
// 1. ModelManager ONNX 保存/加载
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, onnx_save_load_roundtrip) {
    ModelManager mgr(test_dir_.string());

    // 构造一段模拟 ONNX 二进制数据（ONNX magic: "ON" "004"）
    std::vector<uint8_t> onnx_data = {0x08, 0x07, 0x12, 0x05, 0x74, 0x65, 0x73, 0x74};

    auto save_r = mgr.save_onnx("resnet18", onnx_data.data(), onnx_data.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    // 验证目录存在
    DEBUG_EXPECT_TRUE(std::filesystem::exists(mgr.get_model_dir("resnet18")));
    DEBUG_EXPECT_TRUE(mgr.exists("resnet18"));

    // 加载并验证内容一致
    auto load_r = mgr.load_onnx("resnet18");
    DEBUG_EXPECT_TRUE(load_r.ok());
    DEBUG_EXPECT_EQ(load_r.value().size(), onnx_data.size());
    DEBUG_EXPECT_TRUE(load_r.value() == onnx_data);
}

DEBUG_TEST_F(model_manager_integration_fixture, onnx_load_nonexistent_fails) {
    ModelManager mgr(test_dir_.string());
    auto r = mgr.load_onnx("no_such_model");
    DEBUG_EXPECT_FALSE(r.ok());
}

// ==============================================================================
// 2. ModelManager JSON + .bin 保存/加载
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, json_with_binary_save_load) {
    ModelManager mgr(test_dir_.string());
    std::string json_str = R"({"arch":"yolov8s","num_classes":80})";
    std::vector<uint8_t> weights = {0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE};

    auto save_r = mgr.save_json("yolov8s", json_str, weights.data(), weights.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    // 加载 JSON
    auto json_r = mgr.load_json("yolov8s");
    DEBUG_EXPECT_TRUE(json_r.ok());
    DEBUG_EXPECT_EQ(json_r.value(), json_str);

    // 加载伴生 .bin
    auto bin_r = mgr.load_binary("yolov8s");
    DEBUG_EXPECT_TRUE(bin_r.ok());
    DEBUG_EXPECT_TRUE(bin_r.value() == weights);
}

DEBUG_TEST_F(model_manager_integration_fixture, json_without_binary) {
    ModelManager mgr(test_dir_.string());
    std::string json_str = R"({"type":"metadata_only"})";

    auto save_r = mgr.save_json("meta_only", json_str);
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto json_r = mgr.load_json("meta_only");
    DEBUG_EXPECT_TRUE(json_r.ok());
    DEBUG_EXPECT_EQ(json_r.value(), json_str);

    // 伴生 .bin 不存在时 load_binary 应返回失败
    auto bin_r = mgr.load_binary("meta_only");
    DEBUG_EXPECT_FALSE(bin_r.ok());
}

// ==============================================================================
// 3. ModelJsonParser 与 ModelManager 协同工作
//    ModelManager 管理目录结构，ModelJsonParser 通过共享路径读写 JSON + .bin
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, parser_write_manager_read) {
    ModelManager mgr(test_dir_.string());

    // 通过 ModelJsonParser 写入（使用 Manager 提供的路径）
    auto json_path = mgr.get_model_path("via_parser", "json");
    nlohmann::json metadata = {{"name", "via_parser"}, {"version", "2.0"}, {"layers", {128, 64, 32}}};
    std::vector<float> weights = {1.1f, 2.2f, 3.3f, 4.4f};

    auto save_r = ModelJsonParser::save(
        json_path.string(), metadata,
        weights.data(), weights.size() * sizeof(float));
    DEBUG_EXPECT_TRUE(save_r.ok());

    // 通过 Manager 加载 JSON 字符串并验证
    auto mgr_json_r = mgr.load_json("via_parser");
    DEBUG_EXPECT_TRUE(mgr_json_r.ok());

    // 通过 ModelJsonParser 解析验证结构化内容
    auto parsed_r = ModelJsonParser::load(json_path.string());
    DEBUG_EXPECT_TRUE(parsed_r.ok());
    DEBUG_EXPECT_EQ(parsed_r.value().first["name"].get<std::string>(), "via_parser");
    DEBUG_EXPECT_EQ(parsed_r.value().first["version"].get<std::string>(), "2.0");
    DEBUG_EXPECT_TRUE(parsed_r.value().first["layers"].is_array());

    // 二进制数据大小匹配
    DEBUG_EXPECT_EQ(parsed_r.value().second.size(), weights.size() * sizeof(float));

    // 通过 Manager 也加载二进制并验证
    auto mgr_bin_r = mgr.load_binary("via_parser");
    DEBUG_EXPECT_TRUE(mgr_bin_r.ok());
    DEBUG_EXPECT_EQ(mgr_bin_r.value().size(), weights.size() * sizeof(float));
}

DEBUG_TEST_F(model_manager_integration_fixture, manager_write_parser_read) {
    ModelManager mgr(test_dir_.string());

    // 通过 Manager 写入 JSON + .bin
    std::string json_str = R"({"model":"efficientnet","batch_norm":true})";
    std::vector<uint8_t> bin_data = {0x01, 0x02, 0x03};

    auto save_r = mgr.save_json("efficientnet", json_str, bin_data.data(), bin_data.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    // 通过 ModelJsonParser 读取并验证
    auto json_path = mgr.get_model_path("efficientnet", "json");
    auto parsed_r = ModelJsonParser::load(json_path.string());
    DEBUG_EXPECT_TRUE(parsed_r.ok());
    DEBUG_EXPECT_EQ(parsed_r.value().first["model"].get<std::string>(), "efficientnet");
    DEBUG_EXPECT_EQ(parsed_r.value().first["batch_norm"].get<bool>(), true);
    DEBUG_EXPECT_TRUE(parsed_r.value().second == bin_data);
}

DEBUG_TEST_F(model_manager_integration_fixture, parser_load_metadata_only_via_manager_path) {
    ModelManager mgr(test_dir_.string());

    std::string json_str = R"({"task":"classification","classes":1000})";
    auto save_r = mgr.save_json("mobilenet", json_str);
    DEBUG_EXPECT_TRUE(save_r.ok());

    // 使用 ModelJsonParser::load_metadata（仅解析 JSON）
    auto json_path = mgr.get_model_path("mobilenet", "json");
    auto meta_r = ModelJsonParser::load_metadata(json_path.string());
    DEBUG_EXPECT_TRUE(meta_r.ok());
    DEBUG_EXPECT_EQ(meta_r.value()["task"].get<std::string>(), "classification");
    DEBUG_EXPECT_EQ(meta_r.value()["classes"].get<int>(), 1000);
}

DEBUG_TEST_F(model_manager_integration_fixture, parser_nonexistent_file_fails) {
    auto r = ModelJsonParser::load("/no/such/file.json");
    DEBUG_EXPECT_FALSE(r.ok());

    auto meta_r = ModelJsonParser::load_metadata("/no/such/file.json");
    DEBUG_EXPECT_FALSE(meta_r.ok());
}

DEBUG_TEST_F(model_manager_integration_fixture, parser_invalid_json_fails) {
    ModelManager mgr(test_dir_.string());

    // 手动写入一个损坏的 JSON 文件
    auto json_path = mgr.get_model_path("corrupt", "json");
    std::error_code ec;
    std::filesystem::create_directories(json_path.parent_path(), ec);
    {
        std::ofstream f(json_path);
        f << "{invalid json content!!!";
    }

    auto r = ModelJsonParser::load(json_path.string());
    DEBUG_EXPECT_FALSE(r.ok());
}

// ==============================================================================
// 4. 验证目录创建
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, validation_dir_created_correctly) {
    ModelManager mgr(test_dir_.string());

    auto r = mgr.create_validation_dir("yolov8s", 0);
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(mgr.get_validation_dir("yolov8s", 0)));

    // 创建多个 epoch 的验证目录
    mgr.create_validation_dir("yolov8s", 5);
    mgr.create_validation_dir("yolov8s", 10);
    DEBUG_EXPECT_TRUE(std::filesystem::exists(mgr.get_validation_dir("yolov8s", 5)));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(mgr.get_validation_dir("yolov8s", 10)));

    // 不同模型的验证目录应互相独立
    mgr.create_validation_dir("resnet50", 5);
    DEBUG_EXPECT_TRUE(std::filesystem::exists(mgr.get_validation_dir("resnet50", 5)));
    DEBUG_EXPECT_NE(mgr.get_validation_dir("yolov8s", 5), mgr.get_validation_dir("resnet50", 5));
}

// ==============================================================================
// 5. 模型列表和删除
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, list_models_after_saving) {
    ModelManager mgr(test_dir_.string());

    // 保存不同格式的模型
    mgr.save_json("model_a", R"({"name":"a"})");
    mgr.save_json("model_b", R"({"name":"b"})");
    std::vector<uint8_t> onnx_data = {0x01};
    mgr.save_onnx("model_c", onnx_data.data(), onnx_data.size());

    auto models = mgr.list_models();
    DEBUG_EXPECT_GE(models.size(), static_cast<size_t>(3));

    std::vector<std::string> names;
    for (const auto& m : models) {
        names.push_back(m.name);
    }
    DEBUG_EXPECT_TRUE(std::find(names.begin(), names.end(), "model_a") != names.end());
    DEBUG_EXPECT_TRUE(std::find(names.begin(), names.end(), "model_b") != names.end());
    DEBUG_EXPECT_TRUE(std::find(names.begin(), names.end(), "model_c") != names.end());
}

DEBUG_TEST_F(model_manager_integration_fixture, remove_model_cleans_all_files) {
    ModelManager mgr(test_dir_.string());

    // 保存 JSON + .bin
    std::string json_str = R"({"to":"delete"})";
    std::vector<uint8_t> bin_data = {0xFF, 0xFE};
    mgr.save_json("victim", json_str, bin_data.data(), bin_data.size());

    // 添加验证目录
    mgr.create_validation_dir("victim", 1);

    DEBUG_EXPECT_TRUE(mgr.exists("victim"));

    auto r = mgr.remove("victim");
    DEBUG_EXPECT_TRUE(r.ok());
    DEBUG_EXPECT_FALSE(mgr.exists("victim"));

    // 确认 JSON、.bin、验证目录全部清除
    DEBUG_EXPECT_FALSE(std::filesystem::exists(mgr.get_model_path("victim", "json")));
    DEBUG_EXPECT_FALSE(std::filesystem::exists(mgr.get_model_dir("victim") / "victim.bin"));
    DEBUG_EXPECT_FALSE(std::filesystem::exists(mgr.get_validation_dir("victim", 1)));
}

DEBUG_TEST_F(model_manager_integration_fixture, remove_nonexistent_fails) {
    ModelManager mgr(test_dir_.string());
    auto r = mgr.remove("ghost");
    DEBUG_EXPECT_FALSE(r.ok());
}

// ==============================================================================
// 6. 端到端流程：保存 → 列表 → 读取 → 验证 → 删除
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, full_lifecycle) {
    ModelManager mgr(test_dir_.string());

    // 阶段 1：保存 ONNX 模型
    std::vector<uint8_t> onnx_data = {0x01, 0x02, 0x03};
    auto save_onnx = mgr.save_onnx("lifecycle_model", onnx_data.data(), onnx_data.size());
    DEBUG_EXPECT_TRUE(save_onnx.ok());

    // 阶段 2：保存 JSON + .bin 模型（通过 ModelJsonParser）
    nlohmann::json meta = {{"name", "lifecycle_model_v2"}, {"format", "custom"}};
    std::vector<uint8_t> bin_payload = {0xAA, 0xBB, 0xCC, 0xDD};
    auto save_json_r = ModelJsonParser::save(
        mgr.get_model_path("lifecycle_model_v2", "json").string(),
        meta, bin_payload.data(), bin_payload.size());
    DEBUG_EXPECT_TRUE(save_json_r.ok());

    // 阶段 3：列表应包含两个模型
    auto models = mgr.list_models();
    std::vector<std::string> model_names;
    for (const auto& m : models) {
        model_names.push_back(m.name);
    }
    DEBUG_EXPECT_TRUE(std::find(model_names.begin(), model_names.end(), "lifecycle_model") != model_names.end());
    DEBUG_EXPECT_TRUE(std::find(model_names.begin(), model_names.end(), "lifecycle_model_v2") != model_names.end());

    // 阶段 4：读取并验证 ONNX
    auto load_onnx = mgr.load_onnx("lifecycle_model");
    DEBUG_EXPECT_TRUE(load_onnx.ok());
    DEBUG_EXPECT_TRUE(load_onnx.value() == onnx_data);

    // 阶段 5：读取并验证 JSON（通过 ModelJsonParser）
    auto load_json = ModelJsonParser::load(mgr.get_model_path("lifecycle_model_v2", "json").string());
    DEBUG_EXPECT_TRUE(load_json.ok());
    DEBUG_EXPECT_EQ(load_json.value().first["name"].get<std::string>(), "lifecycle_model_v2");
    DEBUG_EXPECT_TRUE(load_json.value().second == bin_payload);

    // 阶段 6：创建验证目录
    auto vr = mgr.create_validation_dir("lifecycle_model", 10);
    DEBUG_EXPECT_TRUE(vr.ok());

    // 阶段 7：删除所有模型
    DEBUG_EXPECT_TRUE(mgr.remove("lifecycle_model").ok());
    DEBUG_EXPECT_TRUE(mgr.remove("lifecycle_model_v2").ok());

    DEBUG_EXPECT_FALSE(mgr.exists("lifecycle_model"));
    DEBUG_EXPECT_FALSE(mgr.exists("lifecycle_model_v2"));
}

// ==============================================================================
// 7. 大数据量保存/加载一致性
// ==============================================================================

DEBUG_TEST_F(model_manager_integration_fixture, large_data_roundtrip) {
    ModelManager mgr(test_dir_.string());

    // 构造 64KB 的测试数据
    std::vector<uint8_t> large_data(65536);
    for (size_t i = 0; i < large_data.size(); ++i) {
        large_data[i] = static_cast<uint8_t>(i & 0xFF);
    }

    auto save_r = mgr.save_onnx("big_model", large_data.data(), large_data.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto load_r = mgr.load_onnx("big_model");
    DEBUG_EXPECT_TRUE(load_r.ok());
    DEBUG_EXPECT_EQ(load_r.value().size(), large_data.size());
    DEBUG_EXPECT_TRUE(load_r.value() == large_data);
}

// ==============================================================================
// main
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

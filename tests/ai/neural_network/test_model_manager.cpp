// test_model_manager.cpp - ModelManager 单元测试
// 覆盖：构造函数、ONNX 保存/加载、JSON 保存/加载、列表、存在性检查、删除、验证目录

#include "debug/test.hpp"
#include "AI/neural_network/models/model_manager.h"

#include <vector>
#include <string>
#include <filesystem>
#include <fstream>

using namespace AI::neural_network;

class model_manager_fixture : public debug::test::test_fixture {
protected:
    std::filesystem::path test_dir_;

    void set_up() override {
        test_dir_ = std::filesystem::temp_directory_path() / "nn_model_manager_test";
        std::filesystem::remove_all(test_dir_);
    }

    void tear_down() override {
        std::error_code ec;
        std::filesystem::remove_all(test_dir_, ec);
    }
};

// ── 构造函数测试 ──

DEBUG_TEST_F(model_manager_fixture, constructor_creates_base_dir) {
    auto dir = test_dir_ / "base";
    ModelManager mgr(dir.string());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(dir));
    DEBUG_EXPECT_EQ(mgr.base_dir(), dir);
}

DEBUG_TEST_F(model_manager_fixture, constructor_default_uses_cwd) {
    ModelManager mgr;
    auto expected = ModelManager::get_default_base_dir();
    DEBUG_EXPECT_EQ(mgr.base_dir(), expected);
}

// ── 路径生成测试 ──

DEBUG_TEST_F(model_manager_fixture, get_model_dir) {
    ModelManager mgr(test_dir_.string());
    auto dir = mgr.get_model_dir("my_model");
    DEBUG_EXPECT_EQ(dir, test_dir_ / "my_model");
}

DEBUG_TEST_F(model_manager_fixture, get_model_path_onnx) {
    ModelManager mgr(test_dir_.string());
    auto path = mgr.get_model_path("my_model", "onnx");
    DEBUG_EXPECT_EQ(path, test_dir_ / "my_model" / "my_model.onnx");
}

DEBUG_TEST_F(model_manager_fixture, get_model_path_json) {
    ModelManager mgr(test_dir_.string());
    auto path = mgr.get_model_path("my_model", "json");
    DEBUG_EXPECT_EQ(path, test_dir_ / "my_model" / "my_model.json");
}

DEBUG_TEST_F(model_manager_fixture, get_model_path_binary) {
    ModelManager mgr(test_dir_.string());
    auto path = mgr.get_model_path("my_model", "binary");
    DEBUG_EXPECT_EQ(path, test_dir_ / "my_model" / "my_model.bin");
}

DEBUG_TEST_F(model_manager_fixture, get_validation_dir) {
    ModelManager mgr(test_dir_.string());
    auto dir = mgr.get_validation_dir("my_model", 5);
    DEBUG_EXPECT_EQ(dir, test_dir_ / "my_model" / "validation" / "epoch_5");
}

// ── ONNX 保存/加载测试 ──

DEBUG_TEST_F(model_manager_fixture, save_onnx_and_load) {
    ModelManager mgr(test_dir_.string());
    std::vector<uint8_t> test_data = {0x01, 0x02, 0x03, 0x04, 0x05};

    auto save_result = mgr.save_onnx("test_model", test_data.data(), test_data.size());
    DEBUG_EXPECT_TRUE(save_result.ok());

    // 模型目录应存在
    DEBUG_EXPECT_TRUE(mgr.exists("test_model"));

    // 加载并验证数据一致性
    auto load_result = mgr.load_onnx("test_model");
    DEBUG_EXPECT_TRUE(load_result.ok());
    DEBUG_EXPECT_EQ(load_result.value().size(), test_data.size());
    DEBUG_EXPECT_TRUE(load_result.value() == test_data);
}

// ── JSON 保存/加载测试 ──

DEBUG_TEST_F(model_manager_fixture, save_json_and_load) {
    ModelManager mgr(test_dir_.string());
    std::string json_data = R"({"name":"test","version":"1.0"})";
    std::vector<uint8_t> bin_data = {0xAA, 0xBB, 0xCC};

    auto save_result = mgr.save_json("test_json", json_data, bin_data.data(), bin_data.size());
    DEBUG_EXPECT_TRUE(save_result.ok());

    // 加载 JSON
    auto json_result = mgr.load_json("test_json");
    DEBUG_EXPECT_TRUE(json_result.ok());
    DEBUG_EXPECT_EQ(json_result.value(), json_data);

    // 加载伴生 .bin
    auto bin_result = mgr.load_binary("test_json");
    DEBUG_EXPECT_TRUE(bin_result.ok());
    DEBUG_EXPECT_EQ(bin_result.value().size(), bin_data.size());
    DEBUG_EXPECT_TRUE(bin_result.value() == bin_data);
}

DEBUG_TEST_F(model_manager_fixture, save_json_without_binary) {
    ModelManager mgr(test_dir_.string());
    std::string json_data = R"({"name":"no_bin"})";

    auto save_result = mgr.save_json("json_only", json_data);
    DEBUG_EXPECT_TRUE(save_result.ok());

    // JSON 加载应成功
    auto json_result = mgr.load_json("json_only");
    DEBUG_EXPECT_TRUE(json_result.ok());
    DEBUG_EXPECT_EQ(json_result.value(), json_data);

    // 伴生 .bin 不应存在
    auto bin_path = mgr.get_model_dir("json_only") / "json_only.bin";
    DEBUG_EXPECT_FALSE(std::filesystem::exists(bin_path));
}

// ── 列表测试 ──

DEBUG_TEST_F(model_manager_fixture, list_models) {
    ModelManager mgr(test_dir_.string());

    // 创建多个模型
    std::string json1 = R"({"name":"m1"})";
    std::string json2 = R"({"name":"m2"})";
    mgr.save_json("model_a", json1);
    mgr.save_json("model_b", json2);

    uint8_t data = 0x01;
    mgr.save_onnx("model_c", &data, 1);

    auto models = mgr.list_models();
    DEBUG_EXPECT_GE(models.size(), static_cast<size_t>(3));

    // 验证包含预期模型名
    std::vector<std::string> names;
    for (const auto& m : models) {
        names.push_back(m.name);
    }
    DEBUG_EXPECT_TRUE(std::find(names.begin(), names.end(), "model_a") != names.end());
    DEBUG_EXPECT_TRUE(std::find(names.begin(), names.end(), "model_b") != names.end());
    DEBUG_EXPECT_TRUE(std::find(names.begin(), names.end(), "model_c") != names.end());
}

// ── 存在性检查测试 ──

DEBUG_TEST_F(model_manager_fixture, exists) {
    ModelManager mgr(test_dir_.string());
    DEBUG_EXPECT_FALSE(mgr.exists("nonexistent"));

    std::string json = R"({})";
    mgr.save_json("existing", json);
    DEBUG_EXPECT_TRUE(mgr.exists("existing"));
}

// ── 删除测试 ──

DEBUG_TEST_F(model_manager_fixture, remove) {
    ModelManager mgr(test_dir_.string());

    std::string json = R"({})";
    mgr.save_json("to_delete", json);
    DEBUG_EXPECT_TRUE(mgr.exists("to_delete"));

    auto result = mgr.remove("to_delete");
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_FALSE(mgr.exists("to_delete"));
}

DEBUG_TEST_F(model_manager_fixture, remove_nonexistent) {
    ModelManager mgr(test_dir_.string());
    auto result = mgr.remove("does_not_exist");
    DEBUG_EXPECT_FALSE(result.ok());
}

// ── 验证目录测试 ──

DEBUG_TEST_F(model_manager_fixture, create_validation_dir) {
    ModelManager mgr(test_dir_.string());

    auto result = mgr.create_validation_dir("my_model", 10);
    DEBUG_EXPECT_TRUE(result.ok());

    auto dir = mgr.get_validation_dir("my_model", 10);
    DEBUG_EXPECT_TRUE(std::filesystem::exists(dir));
}

// ── 加载不存在的文件 ──

DEBUG_TEST_F(model_manager_fixture, load_onnx_nonexistent) {
    ModelManager mgr(test_dir_.string());
    auto result = mgr.load_onnx("ghost");
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(model_manager_fixture, load_json_nonexistent) {
    ModelManager mgr(test_dir_.string());
    auto result = mgr.load_json("ghost");
    DEBUG_EXPECT_FALSE(result.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

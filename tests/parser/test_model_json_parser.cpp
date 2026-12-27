/// @file test_model_json_parser.cpp
/// @brief ModelJsonParser 单元测试
///
/// 覆盖：保存/加载 JSON + 伴生 .bin、仅加载元数据、
///       文件不存在处理、JSON 解析错误处理、derive_bin_path

#include <debug/test.hpp>
#include "parser/json/model_json_parser.h"

#include <filesystem>
#include <fstream>
#include <vector>
#include <string>

using namespace parser::json;

class model_json_parser_fixture : public debug::test::test_fixture {
protected:
    std::filesystem::path test_dir_;

    void set_up() override {
        test_dir_ = std::filesystem::temp_directory_path() / "dswy_model_json_parser_test";
        std::error_code ec;
        std::filesystem::create_directories(test_dir_, ec);
    }

    void tear_down() override {
        std::error_code ec;
        std::filesystem::remove_all(test_dir_, ec);
    }

    std::string json_path(const std::string& name) const {
        return (test_dir_ / (name + ".json")).string();
    }
};

// ═══════════════════════════════════════════════════
// derive_bin_path 测试
// ═══════════════════════════════════════════════════

DEBUG_TEST(model_json_parser, derive_bin_path_basic) {
    auto result = ModelJsonParser::derive_bin_path("/path/to/model.json");
    auto result_str = result.string();
    // On Windows path separators are backslash, so just check the filename
    DEBUG_EXPECT_TRUE(result_str.find("model.bin") != std::string::npos);
    DEBUG_EXPECT_TRUE(result_str.find("model.json") == std::string::npos);
}

DEBUG_TEST(model_json_parser, derive_bin_path_no_ext) {
    auto result = ModelJsonParser::derive_bin_path("/path/to/model");
    auto result_str = result.string();
    DEBUG_EXPECT_TRUE(result_str.find("model.bin") != std::string::npos);
}

DEBUG_TEST(model_json_parser, derive_bin_path_windows_style) {
    auto result = ModelJsonParser::derive_bin_path("C:\\models\\my_model.json");
    // Normalize separators based on platform
    std::string expected = result.string();
    DEBUG_EXPECT_TRUE(expected.find(".bin") != std::string::npos);
    DEBUG_EXPECT_TRUE(expected.find(".json") == std::string::npos);
}

// ═══════════════════════════════════════════════════
// save 测试
// ═══════════════════════════════════════════════════

DEBUG_TEST_F(model_json_parser_fixture, save_json_only) {
    nlohmann::json metadata = {{"name", "test"}, {"version", "1.0"}};
    auto path = json_path("json_only");

    auto result = ModelJsonParser::save(path, metadata);
    DEBUG_EXPECT_TRUE(result.ok());

    // JSON 文件应存在
    DEBUG_EXPECT_TRUE(std::filesystem::exists(path));

    // .bin 文件不应存在
    auto bin = ModelJsonParser::derive_bin_path(std::filesystem::path(path));
    DEBUG_EXPECT_FALSE(std::filesystem::exists(bin));
}

DEBUG_TEST_F(model_json_parser_fixture, save_json_with_binary) {
    nlohmann::json metadata = {{"name", "with_bin"}, {"version", "2.0"}};
    std::vector<uint8_t> bin_data = {0xAA, 0xBB, 0xCC, 0xDD};
    auto path = json_path("with_bin");

    auto result = ModelJsonParser::save(path, metadata, bin_data.data(), bin_data.size());
    DEBUG_EXPECT_TRUE(result.ok());

    // JSON 文件应存在
    DEBUG_EXPECT_TRUE(std::filesystem::exists(path));

    // .bin 文件应存在
    auto bin = ModelJsonParser::derive_bin_path(std::filesystem::path(path));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(bin));
}

DEBUG_TEST_F(model_json_parser_fixture, save_creates_parent_dirs) {
    nlohmann::json metadata = {{"name", "nested"}};
    auto nested_path = (test_dir_ / "subdir" / "deep" / "model.json").string();

    auto result = ModelJsonParser::save(nested_path, metadata);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(nested_path));
}

// ═══════════════════════════════════════════════════
// load 测试
// ═══════════════════════════════════════════════════

DEBUG_TEST_F(model_json_parser_fixture, load_json_only) {
    nlohmann::json metadata = {{"name", "load_test"}, {"value", 42}};
    auto path = json_path("load_only");

    auto save_r = ModelJsonParser::save(path, metadata);
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto load_r = ModelJsonParser::load(path);
    DEBUG_EXPECT_TRUE(load_r.ok());

    auto& [loaded_meta, loaded_bin] = load_r.value();
    DEBUG_EXPECT_STREQ(loaded_meta["name"].get<std::string>().c_str(), "load_test");
    DEBUG_EXPECT_EQ(loaded_meta["value"].get<int>(), 42);
    DEBUG_EXPECT_TRUE(loaded_bin.empty());  // No .bin file was saved
}

DEBUG_TEST_F(model_json_parser_fixture, load_json_with_binary) {
    nlohmann::json metadata = {{"name", "full_load"}};
    std::vector<uint8_t> bin_data = {0x01, 0x02, 0x03, 0x04, 0x05};
    auto path = json_path("full_load");

    auto save_r = ModelJsonParser::save(path, metadata, bin_data.data(), bin_data.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto load_r = ModelJsonParser::load(path);
    DEBUG_EXPECT_TRUE(load_r.ok());

    auto& [loaded_meta, loaded_bin] = load_r.value();
    DEBUG_EXPECT_STREQ(loaded_meta["name"].get<std::string>().c_str(), "full_load");
    DEBUG_EXPECT_EQ(loaded_bin.size(), bin_data.size());
    DEBUG_EXPECT_TRUE(loaded_bin == bin_data);
}

DEBUG_TEST_F(model_json_parser_fixture, load_binary_with_floats) {
    // Simulate model weights
    std::vector<float> weights = {1.0f, 2.5f, -3.14f, 0.0f, 100.0f};
    nlohmann::json metadata = {{"format", "json+bin"}, {"layers", 1}};
    auto path = json_path("float_model");

    auto save_r = ModelJsonParser::save(
        path, metadata, weights.data(), weights.size() * sizeof(float));
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto load_r = ModelJsonParser::load(path);
    DEBUG_EXPECT_TRUE(load_r.ok());

    auto& [loaded_meta, loaded_bin] = load_r.value();
    // Reinterpret binary data as floats
    std::vector<float> loaded_weights(loaded_bin.size() / sizeof(float));
    std::memcpy(loaded_weights.data(), loaded_bin.data(), loaded_bin.size());
    DEBUG_EXPECT_EQ(loaded_weights.size(), weights.size());
    for (size_t i = 0; i < weights.size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(loaded_weights[i], weights[i], 1e-6f);
    }
}

// ═══════════════════════════════════════════════════
// load_metadata 测试
// ═══════════════════════════════════════════════════

DEBUG_TEST_F(model_json_parser_fixture, load_metadata_basic) {
    nlohmann::json metadata = {{"name", "meta_only"}, {"epochs", 100}};
    auto path = json_path("meta_test");

    auto save_r = ModelJsonParser::save(path, metadata);
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto meta_r = ModelJsonParser::load_metadata(path);
    DEBUG_EXPECT_TRUE(meta_r.ok());
    DEBUG_EXPECT_STREQ(meta_r.value()["name"].get<std::string>().c_str(), "meta_only");
    DEBUG_EXPECT_EQ(meta_r.value()["epochs"].get<int>(), 100);
}

DEBUG_TEST_F(model_json_parser_fixture, load_metadata_ignores_bin) {
    nlohmann::json metadata = {{"key", "value"}};
    std::vector<uint8_t> bin_data = {0xFF};
    auto path = json_path("meta_ignore_bin");

    auto save_r = ModelJsonParser::save(path, metadata, bin_data.data(), bin_data.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    // load_metadata should succeed without reading .bin
    auto meta_r = ModelJsonParser::load_metadata(path);
    DEBUG_EXPECT_TRUE(meta_r.ok());
    DEBUG_EXPECT_STREQ(meta_r.value()["key"].get<std::string>().c_str(), "value");
}

// ═══════════════════════════════════════════════════
// 错误处理测试
// ═══════════════════════════════════════════════════

DEBUG_TEST_F(model_json_parser_fixture, load_nonexistent_file) {
    auto result = ModelJsonParser::load((test_dir_ / "does_not_exist.json").string());
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(model_json_parser_fixture, load_metadata_nonexistent_file) {
    auto result = ModelJsonParser::load_metadata((test_dir_ / "ghost.json").string());
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(model_json_parser_fixture, load_invalid_json) {
    auto path = json_path("bad_json");
    {
        std::ofstream f(path);
        f << "{ this is not valid json !!!";
    }

    auto result = ModelJsonParser::load(path);
    DEBUG_EXPECT_FALSE(result.ok());
}

DEBUG_TEST_F(model_json_parser_fixture, load_metadata_invalid_json) {
    auto path = json_path("bad_json_meta");
    {
        std::ofstream f(path);
        f << "[[[ broken";
    }

    auto result = ModelJsonParser::load_metadata(path);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ═══════════════════════════════════════════════════
// 文件往返一致性测试
// ═══════════════════════════════════════════════════

DEBUG_TEST_F(model_json_parser_fixture, save_load_roundtrip_json) {
    nlohmann::json metadata = {
        {"name", "roundtrip"},
        {"version", "1.0"},
        {"layers", nlohmann::json::array({64, 128, 256})},
        {"config", {{"learning_rate", 0.001}, {"batch_size", 32}}}
    };
    auto path = json_path("roundtrip");

    auto save_r = ModelJsonParser::save(path, metadata);
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto load_r = ModelJsonParser::load(path);
    DEBUG_EXPECT_TRUE(load_r.ok());
    DEBUG_EXPECT_TRUE(load_r.value().first == metadata);
}

DEBUG_TEST_F(model_json_parser_fixture, save_load_roundtrip_with_binary) {
    nlohmann::json metadata = {{"model", "cnn"}, {"params", 12345}};
    std::vector<uint8_t> bin_data(1024);
    for (size_t i = 0; i < bin_data.size(); ++i) {
        bin_data[i] = static_cast<uint8_t>(i % 256);
    }
    auto path = json_path("roundtrip_bin");

    auto save_r = ModelJsonParser::save(path, metadata, bin_data.data(), bin_data.size());
    DEBUG_EXPECT_TRUE(save_r.ok());

    auto load_r = ModelJsonParser::load(path);
    DEBUG_EXPECT_TRUE(load_r.ok());
    DEBUG_EXPECT_TRUE(load_r.value().first == metadata);
    DEBUG_EXPECT_TRUE(load_r.value().second == bin_data);
}

// ═══════════════════════════════════════════════════
// 入口
// ═══════════════════════════════════════════════════

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

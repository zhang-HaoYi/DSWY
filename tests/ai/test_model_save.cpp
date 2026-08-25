// test_model_save.cpp - 模型保存格式独立测试
//
// 功能：
//   加载YOLOv8 yaml配置，构建网络后立即保存，验证.onnx格式保存功能
//
// 用法：
//   test_model_save
//   test_model_save --debug_list_tests

#include <debug/test.hpp>
#include "AI/network/Compatible/yolov8/yolov8_network.h"
#include "message/print.hpp"
#include <filesystem>
#include <fstream>
#include <vector>

using namespace AI::network::compatible::yolov8;
// 避免 debug 符号歧义（yolov8::debug 与 ::debug 冲突）
using ::debug::test::init;
using ::debug::test::run_all_tests;

static const std::string DEFAULT_YAML = "E:\\文档\\work_space\\C++\\My_lib\\res\\yolov8.yaml";

// 辅助函数：加载YAML配置
static parser::model_config load_yaml_config(const std::string& yaml_path) {
    parser::model_config config;
    parser::yaml_parser yaml_parser;
    parser::yaml_node root;

    if (!yaml_parser.parse(yaml_path, root)) {
        print(MES::_err, "YAML解析失败: {}", yaml_parser.get_error());
        return config;
    }

    if (root.has("nc")) config.nc = root["nc"].as_int();
    if (root.has("depth_multiple")) config.depth_multiple = root["depth_multiple"].as_float();
    if (root.has("width_multiple")) config.width_multiple = root["width_multiple"].as_float();

    // 解析backbone
    if (root.has("backbone")) {
        const auto& backbone = root["backbone"];
        for (size_t i = 0; i < backbone.size(); ++i) {
            const auto& item = backbone[i];
            parser::layer_config lc;
            lc.index = static_cast<int>(i);

            if (item.is_sequence() && item.size() >= 3) {
                if (item[0].is_scalar()) {
                    lc.from.push_back(std::to_string(item[0].as_int()));
                } else if (item[0].is_sequence()) {
                    for (size_t j = 0; j < item[0].size(); ++j) {
                        lc.from.push_back(std::to_string(item[0][j].as_int()));
                    }
                }
                if (item[1].is_scalar()) lc.repeats = item[1].as_int();
                if (item[2].is_scalar()) lc.type = item[2].as_string();
                if (item.size() >= 4 && item[3].is_sequence()) {
                    for (size_t j = 0; j < item[3].size(); ++j) {
                        try { lc.args.push_back(item[3][j].as_int()); }
                        catch (...) { lc.args.push_back(0); }
                    }
                }
            }
            config.backbone.push_back(lc);
        }
    }

    // 解析head
    if (root.has("head")) {
        const auto& head = root["head"];
        for (size_t i = 0; i < head.size(); ++i) {
            const auto& item = head[i];
            parser::layer_config lc;
            lc.index = static_cast<int>(i);

            if (item.is_sequence() && item.size() >= 3) {
                if (item[0].is_scalar()) {
                    lc.from.push_back(std::to_string(item[0].as_int()));
                } else if (item[0].is_sequence()) {
                    for (size_t j = 0; j < item[0].size(); ++j) {
                        lc.from.push_back(std::to_string(item[0][j].as_int()));
                    }
                }
                if (item[1].is_scalar()) lc.repeats = item[1].as_int();
                if (item[2].is_scalar()) lc.type = item[2].as_string();
                if (item.size() >= 4 && item[3].is_sequence()) {
                    for (size_t j = 0; j < item[3].size(); ++j) {
                        try { lc.args.push_back(item[3][j].as_int()); }
                        catch (...) { lc.args.push_back(0); }
                    }
                }
            }
            config.head.push_back(lc);
        }
    }

    return config;
}

// ── 测试：加载yaml后保存为.onnx格式 ──
DEBUG_TEST(model_save, yaml_load_and_save_onnx) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] YAML加载 + .onnx保存");
    print(MES::_inf, "========================================");

    // 1. 加载YAML配置
    auto model_cfg = load_yaml_config(DEFAULT_YAML);
    print(MES::_inf, "  YAML加载成功: nc={}, backbone={}层, head={}层",
          model_cfg.nc, model_cfg.backbone.size(), model_cfg.head.size());

    // 2. 构建YOLOv8网络
    auto build_result = yolov8_network::build_from_config(model_cfg, 640, 640);
    if (!build_result.ok()) {
        print(MES::_err, "  网络构建失败: error={}", static_cast<int>(build_result.error()));
        DEBUG_EXPECT_TRUE(false);
        return;
    }

    auto net = std::move(build_result.value());
    print(MES::_inf, "  网络构建成功, 参数数量: {}", net.get_parameter_count());

    // 3. 保存为.onnx格式
    auto output_dir = std::filesystem::temp_directory_path() / "model_save_test";
    std::filesystem::create_directories(output_dir);

    auto onnx_path = output_dir / "test_model.onnx";
    auto save_result = net.save(onnx_path.string());
    DEBUG_EXPECT_TRUE(save_result.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(onnx_path));

    auto file_size = std::filesystem::file_size(onnx_path);
    print(MES::_inf, "  .onnx保存成功: {}, 大小: {} bytes", onnx_path.string(), file_size);

    // 4. 验证.onnx文件内容
    std::ifstream ifs(onnx_path, std::ios::binary);
    char magic[4];
    ifs.read(magic, 4);
    bool magic_ok = (std::string(magic, 4) == "ONNX");
    DEBUG_EXPECT_TRUE(magic_ok);
    print(MES::_inf, "  魔数验证通过: ONNX");

    // 读取版本
    uint32_t version;
    ifs.read(reinterpret_cast<char*>(&version), sizeof(version));
    print(MES::_inf, "  版本: {}", version);

    // 读取元数据长度
    uint64_t meta_len = 0;
    ifs.read(reinterpret_cast<char*>(&meta_len), sizeof(meta_len));
    print(MES::_inf, "  元数据长度: {} bytes", meta_len);

    // 读取元数据
    std::string meta_str(meta_len, '\0');
    ifs.read(&meta_str[0], meta_len);
    nlohmann::json metadata = nlohmann::json::parse(meta_str);
    print(MES::_inf, "  元数据: model_type={}, num_classes={}, layers={}",
          metadata["model_type"].get<std::string>(),
          metadata["num_classes"].get<int>(),
          metadata["num_layers"].get<int>());

    // 读取参数数量
    uint64_t param_count = 0;
    ifs.read(reinterpret_cast<char*>(&param_count), sizeof(param_count));
    print(MES::_inf, "  参数数量: {}", param_count);
    DEBUG_EXPECT_EQ(param_count, net.get_parameter_count());
    print(MES::_inf, "  参数数量验证通过");
    ifs.close();

    // 5. 保存为.json格式（验证路由功能）
    auto json_path = output_dir / "test_model.json";
    auto json_save_result = net.save(json_path.string());
    DEBUG_EXPECT_TRUE(json_save_result.ok());
    DEBUG_EXPECT_TRUE(std::filesystem::exists(json_path));
    print(MES::_inf, "  .json保存成功: {}", json_path.string());

    // 验证JSON内容
    {
        std::ifstream jfs(json_path);
        nlohmann::json j;
        jfs >> j;
        jfs.close();
        DEBUG_EXPECT_EQ(j["type"].get<std::string>(), std::string("yolov8"));
        print(MES::_inf, "  JSON验证通过: type={}", j["type"].get<std::string>());
    }

    // 6. 清理
    std::filesystem::remove_all(output_dir);

    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 全部通过");
    print(MES::_inf, "========================================");
}

// ── 测试：保存后加载验证（完整权重回环） ──
DEBUG_TEST(model_save, save_and_load_roundtrip) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 保存→加载 回环验证（完整权重）");
    print(MES::_inf, "========================================");

    // 1. 加载YAML并构建网络
    auto model_cfg = load_yaml_config(DEFAULT_YAML);
    auto build_result = yolov8_network::build_from_config(model_cfg, 640, 640);
    if (!build_result.ok()) {
        print(MES::_err, "  网络构建失败");
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    auto net = std::move(build_result.value());
    print(MES::_inf, "  原始网络参数数量: {}", net.get_parameter_count());

    // 2. 保存
    auto output_dir = std::filesystem::temp_directory_path() / "model_roundtrip_test";
    std::filesystem::create_directories(output_dir);

    auto onnx_path = output_dir / "roundtrip.onnx";
    auto save_result = net.save(onnx_path.string());
    DEBUG_EXPECT_TRUE(save_result.ok());

    // 3. 构建新的空网络，然后加载权重
    auto build_result2 = yolov8_network::build_from_config(model_cfg, 640, 640);
    if (!build_result2.ok()) {
        print(MES::_err, "  第二个网络构建失败");
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    auto loaded_net = std::move(build_result2.value());
    print(MES::_inf, "  加载前网络参数数量: {}", loaded_net.get_parameter_count());

    // 4. 加载权重
    auto load_result = loaded_net.load(onnx_path.string());
    DEBUG_EXPECT_TRUE(load_result.ok());

    // 5. 验证参数数量一致
    DEBUG_EXPECT_EQ(net.get_parameter_count(), loaded_net.get_parameter_count());
    print(MES::_inf, "  加载后网络参数数量: {}", loaded_net.get_parameter_count());

    // 6. 验证权重值一致
    auto orig_params = net.get_parameters();
    auto loaded_params = loaded_net.get_parameters();
    bool weights_match = (orig_params == loaded_params);
    DEBUG_EXPECT_TRUE(weights_match);
    print(MES::_inf, "  权重验证: {}", weights_match ? "一致" : "不一致");

    // 7. 清理
    std::filesystem::remove_all(output_dir);

    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 全部通过");
    print(MES::_inf, "========================================");
}

// ── 测试：.onnx 自包含回环（空网络直接加载，无需外部 YAML） ──
DEBUG_TEST(model_save, onnx_self_contained_roundtrip) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] .onnx 自包含回环（空网络直接加载）");
    print(MES::_inf, "========================================");

    // 1. 加载YAML并构建网络
    auto model_cfg = load_yaml_config(DEFAULT_YAML);
    auto build_result = yolov8_network::build_from_config(model_cfg, 640, 640);
    if (!build_result.ok()) {
        print(MES::_err, "  网络构建失败");
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    auto net = std::move(build_result.value());
    print(MES::_inf, "  原始网络参数数量: {}", net.get_parameter_count());

    // 2. 保存为 .onnx
    auto output_dir = std::filesystem::temp_directory_path() / "model_onnx_self_test";
    std::filesystem::create_directories(output_dir);
    auto onnx_path = output_dir / "self.onnx";
    DEBUG_EXPECT_TRUE(net.save(onnx_path.string()).ok());

    // 3. 使用默认构造的【空网络】直接加载（不先构建结构，验证内嵌 config 重建）
    yolov8_network empty_net;
    auto load_result = empty_net.load(onnx_path.string());
    DEBUG_EXPECT_TRUE(load_result.ok());
    print(MES::_inf, "  空网络加载后层数: {}, 参数数量: {}",
          empty_net.get_layers().size(), empty_net.get_parameter_count());
    DEBUG_EXPECT_GT(empty_net.get_layers().size(), 0u);
    DEBUG_EXPECT_EQ(empty_net.get_parameter_count(), net.get_parameter_count());

    // 4. 权重一致
    auto orig_params = net.get_parameters();
    auto loaded_params = empty_net.get_parameters();
    bool weights_match = (orig_params == loaded_params);
    DEBUG_EXPECT_TRUE(weights_match);
    print(MES::_inf, "  权重验证: {}", weights_match ? "一致" : "不一致");

    // 5. 清理
    std::filesystem::remove_all(output_dir);

    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 全部通过");
    print(MES::_inf, "========================================");
}

// ── 测试：.json 完整权重回环（含 config + weights 自包含） ──
DEBUG_TEST(model_save, json_full_roundtrip) {
    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] .json 完整权重回环（空网络直接加载）");
    print(MES::_inf, "========================================");

    // 1. 加载YAML并构建网络
    auto model_cfg = load_yaml_config(DEFAULT_YAML);
    auto build_result = yolov8_network::build_from_config(model_cfg, 640, 640);
    if (!build_result.ok()) {
        print(MES::_err, "  网络构建失败");
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    auto net = std::move(build_result.value());

    // 2. 保存为 .json
    auto output_dir = std::filesystem::temp_directory_path() / "model_json_full_test";
    std::filesystem::create_directories(output_dir);
    auto json_path = output_dir / "full.json";
    DEBUG_EXPECT_TRUE(net.save(json_path.string()).ok());

    // 3. 检查 JSON 含 config 与 weights_file 引用，且伴生二进制权重文件存在
    {
        std::ifstream jfs(json_path);
        nlohmann::json j;
        jfs >> j;
        jfs.close();
        DEBUG_EXPECT_TRUE(j.contains("config"));
        DEBUG_EXPECT_TRUE(j.contains("weights_file"));
        auto weights_file = j["weights_file"].get<std::string>();
        auto weights_path = json_path.parent_path() / weights_file;
        DEBUG_EXPECT_TRUE(std::filesystem::exists(weights_path));
        DEBUG_EXPECT_EQ(j["parameter_count"].get<size_t>(), net.get_parameter_count());
        print(MES::_inf, "  JSON 自包含验证通过: config + weights_file({}) + 伴生文件{}",
              j["weights_file"].get<std::string>(),
              std::filesystem::exists(weights_path) ? "存在" : "缺失");
    }

    // 4. 使用默认构造的【空网络】直接加载（验证从 config 重建 + 权重恢复）
    yolov8_network empty_net;
    auto load_result = empty_net.load(json_path.string());
    DEBUG_EXPECT_TRUE(load_result.ok());
    print(MES::_inf, "  空网络加载后层数: {}, 参数数量: {}",
          empty_net.get_layers().size(), empty_net.get_parameter_count());
    DEBUG_EXPECT_GT(empty_net.get_layers().size(), 0u);
    DEBUG_EXPECT_EQ(empty_net.get_parameter_count(), net.get_parameter_count());

    // 5. 权重一致
    auto orig_params = net.get_parameters();
    auto loaded_params = empty_net.get_parameters();
    bool weights_match = (orig_params == loaded_params);
    DEBUG_EXPECT_TRUE(weights_match);
    print(MES::_inf, "  权重验证: {}", weights_match ? "一致" : "不一致");

    // 6. 清理
    std::filesystem::remove_all(output_dir);

    print(MES::_inf, "========================================");
    print(MES::_inf, "  [TEST] 全部通过");
    print(MES::_inf, "========================================");
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  模型保存格式独立测试");
    print(MES::_inf, "================================================");

    return run_all_tests(config);
}
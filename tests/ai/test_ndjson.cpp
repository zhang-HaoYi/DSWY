// test_ndjson.cpp - NDJSON 训练集兼容功能测试
//
// 验证内容：
// 1. NDJSON 解析（puss-anime.ndjson）
// 2. YOLO 归一化坐标 -> COCO 像素坐标转换
// 3. COCO JSON 生成（instances.json）
// 4. 智能缓存（首次转换 + 二次直接加载）
// 5. dataset_loader::load(NDJSON) 集成
//
// 崩溃捕获：使用 debug::test 框架，SEH 异常自动输出调用栈
//
// 使用方式：
//   test_ndjson [ndjson_path] [--download]
//   默认 ndjson_path = e:\下载\puss-anime.ndjson
//   默认不下载图像（避免网络依赖），加 --download 启用下载

#include "AI/network/api/data_loader.h"
#include "AI/network/api/dataset_paths.h"
#include "AI/network/api/ndjson_converter.h"
#include "network/network.hpp"
#include "message/api/message_api.h"
#include "debug/test.hpp"

#include <iostream>
#include <string>
#include <filesystem>

namespace api = AI::network::api;

// 全局测试配置（在 main 中解析命令行参数）
struct test_config {
    std::string ndjson_path = "e:\\下载\\puss-anime.ndjson";
    bool download = false;
};

static test_config g_config;

// ══════════════════════════════════════════════════════════════════════════
// 测试夹具：初始化网络子系统 + 清理缓存
// ══════════════════════════════════════════════════════════════════════════

class ndjson_test_fixture : public debug::test::test_fixture {
public:
    std::unique_ptr<network::network_init> net_init;
    std::string dataset_name;
    std::filesystem::path coco_path;

    void set_up() override {
        // 初始化网络子系统（HTTP 下载需要）
        net_init = std::make_unique<network::network_init>();

        // 校验输入文件存在
        DEBUG_ASSERT_TRUE(std::filesystem::exists(g_config.ndjson_path));

        // 提取数据集名
        dataset_name = api::dataset_paths::extract_dataset_name(g_config.ndjson_path);
        DEBUG_ASSERT_FALSE(dataset_name.empty());

        // 预计算缓存路径
        coco_path = api::dataset_paths::get_coco_annotations_path(dataset_name);

        LOG_INFO("数据集名称: {}", dataset_name);
        LOG_INFO("默认数据集目录: {}",
            api::dataset_paths::get_dataset_dir(dataset_name).string());
    }

    void tear_down() override {
        // 清理网络子系统
        net_init.reset();
    }
};

// ══════════════════════════════════════════════════════════════════════════
// 测试用例 1：第一次加载触发转换
// ══════════════════════════════════════════════════════════════════════════

DEBUG_TEST_F(ndjson_test_fixture, first_load_triggers_conversion) {
    LOG_INFO("----- 第一次加载（触发转换） -----");

    // 清理已有缓存（确保触发转换）
    if (api::dataset_paths::has_coco_dataset(dataset_name)) {
        std::error_code ec;
        std::filesystem::remove_all(api::dataset_paths::get_dataset_dir(dataset_name), ec);
    }

    api::dataset_config config;
    config.download_images = g_config.download;

    auto ds = api::dataset_loader::load(g_config.ndjson_path, api::dataset_format::NDJSON, config);

    DEBUG_ASSERT_TRUE(ds != nullptr);
    DEBUG_ASSERT_TRUE(ds->size() > 0);

    LOG_INFO("第一次加载完成: {} 个样本", ds->size());
}

// ══════════════════════════════════════════════════════════════════════════
// 测试用例 2：COCO 标注文件生成验证
// ══════════════════════════════════════════════════════════════════════════

DEBUG_TEST_F(ndjson_test_fixture, coco_file_generated) {
    // 确保 COCO 文件已生成（依赖 first_load_triggers_conversion 先运行）
    DEBUG_ASSERT_TRUE(std::filesystem::exists(coco_path));

    auto file_size = std::filesystem::file_size(coco_path);
    DEBUG_ASSERT_TRUE(file_size > 0);

    LOG_INFO("COCO 标注文件已生成: {} 字节", file_size);
}

// ══════════════════════════════════════════════════════════════════════════
// 测试用例 3：缓存命中验证
// ══════════════════════════════════════════════════════════════════════════

DEBUG_TEST_F(ndjson_test_fixture, cache_hit_on_second_load) {
    LOG_INFO("----- 第二次加载（验证缓存命中） -----");

    api::dataset_config config;
    config.download_images = g_config.download;

    auto ds2 = api::dataset_loader::load(g_config.ndjson_path, api::dataset_format::NDJSON, config);

    DEBUG_ASSERT_TRUE(ds2 != nullptr);
    DEBUG_ASSERT_TRUE(ds2->size() > 0);

    LOG_INFO("第二次加载完成: {} 个样本", ds2->size());
}

// ══════════════════════════════════════════════════════════════════════════
// 测试用例 4：样本数据格式验证
// ══════════════════════════════════════════════════════════════════════════

DEBUG_TEST_F(ndjson_test_fixture, sample_data_format) {
    api::dataset_config config;
    config.download_images = g_config.download;

    auto ds = api::dataset_loader::load(g_config.ndjson_path, api::dataset_format::NDJSON, config);
    DEBUG_ASSERT_TRUE(ds != nullptr);

    if (ds->size() == 0) {
        return; // 跳过空数据集
    }

    // 打印前 3 个样本（验证坐标转换）
    LOG_INFO("----- 前 3 个样本（验证坐标转换） -----");
    size_t show = std::min<size_t>(3, ds->size());

    for (size_t i = 0; i < show; ++i) {
        auto s = ds->get(i);

        // 验证样本格式：input = [image_id, width, height]（3 个元素）
        DEBUG_ASSERT_EQ(s.input.size(), static_cast<size_t>(3));

        // 验证样本格式：target = [category_id, x_min, y_min, width, height]（5 个元素）
        DEBUG_ASSERT_EQ(s.target.size(), static_cast<size_t>(5));

        // 打印样本内容
        LOG_INFO("样本 {}: input=[{},{},{}] target=[{},{},{},{},{}]",
            i,
            s.input[0], s.input[1], s.input[2],
            s.target[0], s.target[1], s.target[2], s.target[3], s.target[4]);
    }
}

// ══════════════════════════════════════════════════════════════════════════
// 测试用例 5：COCO 数据解析验证
// ══════════════════════════════════════════════════════════════════════════

DEBUG_TEST_F(ndjson_test_fixture, coco_direct_parse) {
    LOG_INFO("----- 直接加载 COCO 数据集验证 -----");

    // 确认 COCO 文件存在
    DEBUG_ASSERT_TRUE(std::filesystem::exists(coco_path));

    // 通过 load() 接口加载 COCO 格式数据集
    api::dataset_config config;
    config.download_images = g_config.download;

    auto ds = api::dataset_loader::load(coco_path.string(), api::dataset_format::COCO, config);
    DEBUG_ASSERT_TRUE(ds != nullptr);
    DEBUG_ASSERT_TRUE(ds->size() > 0);

    LOG_INFO("COCO 直接加载成功: {} 个样本", ds->size());

    // 验证样本数据格式
    for (size_t i = 0; i < std::min<size_t>(5, ds->size()); ++i) {
        auto s = ds->get(i);

        // input: [image_id, width, height]
        DEBUG_ASSERT_EQ(s.input.size(), static_cast<size_t>(3));

        // target: [category_id, x_min, y_min, width, height]
        DEBUG_ASSERT_EQ(s.target.size(), static_cast<size_t>(5));

        // 验证坐标非负
        DEBUG_ASSERT_TRUE(s.target[1] >= 0);
        DEBUG_ASSERT_TRUE(s.target[2] >= 0);
        DEBUG_ASSERT_TRUE(s.target[3] > 0);
        DEBUG_ASSERT_TRUE(s.target[4] > 0);

        LOG_INFO("样本 {}: image_id={}, category={}, bbox=[{},{},{},{}]",
            i, static_cast<int>(s.input[0]), static_cast<int>(s.target[0]),
            s.target[1], s.target[2], s.target[3], s.target[4]);
    }

    // 统计类别分布
    std::map<int, int> category_counts;
    for (size_t i = 0; i < ds->size(); ++i) {
        int cat_id = static_cast<int>(ds->get(i).target[0]);
        category_counts[cat_id]++;
    }

    LOG_INFO("类别分布:");
    for (const auto& [cat_id, count] : category_counts) {
        LOG_INFO("  类别 {}: {} 个样本", cat_id, count);
    }
}

// ══════════════════════════════════════════════════════════════════════════
// main：解析参数 + 运行测试
// ══════════════════════════════════════════════════════════════════════════

int main(int argc, char* argv[]) {
    // 解析自定义参数
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--download") {
            g_config.download = true;
        } else if (a.rfind("--", 0) != 0) {
            // 非框架参数视为 ndjson_path
            g_config.ndjson_path = a;
        }
    }

    LOG_INFO("===== NDJSON 训练集兼容功能测试 =====");
    LOG_INFO("NDJSON 路径: {}", g_config.ndjson_path);
    LOG_INFO("下载图像: {}", g_config.download ? "是" : "否");

    // 初始化 debug::test 框架（解析 --debug_* 参数）
    auto config = debug::test::init(&argc, argv);

    // 运行所有测试（崩溃时自动捕获并输出调用栈）
    return debug::test::run_all_tests(config);
}
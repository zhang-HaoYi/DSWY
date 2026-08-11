// test_streaming_dataset.cpp - 流式数据集测试
//
// 功能：
//   测试 streaming_dataset 的按需加载、LRU 缓存、批量加载
//
// 用法：
//   test_streaming_dataset [ndjson_path]
//   test_streaming_dataset --debug_filter=streaming_suite.basic_loading
//   test_streaming_dataset --debug_list_tests
//
// 编译：在 tests/CMakeLists.txt 中已配置

// stb_image 实现（仅在此 TU 中实例化）
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#include "stb_image.h"

#include <debug/test.hpp>
#include "AI/network/api/streaming_dataset.h"
#include "AI/network/api/dataset_paths.h"
#include "message/print.hpp"

#include <iostream>
#include <vector>
#include <string>
#include <cmath>

// 默认测试用 NDJSON 路径
static const std::string DEFAULT_NDJSON = "E:\\下载\\123.ndjson";

// ── 测试夹具：流式数据集 ──
class streaming_fixture : public debug::test::test_fixture {
protected:
    std::shared_ptr<AI::network::api::streaming_dataset> ds;
    std::string ndjson_path;

    void set_up() override {
        ndjson_path = DEFAULT_NDJSON;

        // 检查 NDJSON 文件是否存在
        if (!std::filesystem::exists(ndjson_path)) {
            print(MES::_war, "测试 NDJSON 不存在: " + ndjson_path);
            return;
        }

        // 从 NDJSON 加载 COCO 元数据
        auto images = AI::network::api::streaming_dataset::load_from_ndjson(
            ndjson_path, 100, true);

        if (images.empty()) {
            print(MES::_war, "未加载到 COCO 图像信息");
            return;
        }

        // 获取图像目录
        std::string dataset_name = AI::network::api::dataset_paths::extract_dataset_name(ndjson_path);
        auto images_dir = AI::network::api::dataset_paths::get_images_dir(dataset_name);

        // 创建流式数据集
        ds = std::make_shared<AI::network::api::streaming_dataset>(
            images, images_dir, 640, 16);
    }

    void tear_down() override {
        ds.reset();
    }
};

// 测试1：基本加载
// 验证 get(0) 返回正确维度的输入，像素值范围 [0,1]
DEBUG_TEST_F(streaming_fixture, basic_loading) {
    if (!ds) {
        print(MES::_war, "跳过测试：未加载到数据集");
        return;
    }

    DEBUG_ASSERT_GT(ds->size(), 0u);

    auto s = ds->get(0);

    // 输入维度：3 * 640 * 640 = 1228800
    DEBUG_ASSERT_EQ(s.input.size(), static_cast<size_t>(3 * 640 * 640));

    // 像素值范围 [0, 1]
    for (size_t i = 0; i < s.input.size(); ++i) {
        DEBUG_ASSERT_TRUE(s.input[i] >= 0.0f && s.input[i] <= 1.0f);
    }

    // 索引正确
    DEBUG_ASSERT_EQ(s.index, 0);

    print(MES::_inf, "basic_loading 通过: input.size()={}", s.input.size());
}

// 测试2：缓存命中
// 同一索引加载两次，验证内容完全相同
DEBUG_TEST_F(streaming_fixture, cache_hit) {
    if (!ds) {
        print(MES::_war, "跳过测试：未加载到数据集");
        return;
    }

    DEBUG_ASSERT_GT(ds->size(), 0u);

    auto s1 = ds->get(0);
    auto s2 = ds->get(0);

    // 内容完全相同
    DEBUG_ASSERT_EQ(s1.input.size(), s2.input.size());
    for (size_t i = 0; i < s1.input.size(); ++i) {
        DEBUG_ASSERT_FLOAT_EQ(s1.input[i], s2.input[i], 1e-6f);
    }

    // 缓存中应有 1 条记录
    DEBUG_ASSERT_EQ(ds->cache_size(), static_cast<size_t>(1));

    print(MES::_inf, "cache_hit 通过: 缓存大小={}", ds->cache_size());
}

// 测试3：批量加载
// get_range 加载 3 个样本，验证维度和非空
DEBUG_TEST_F(streaming_fixture, range_loading) {
    if (!ds) {
        print(MES::_war, "跳过测试：未加载到数据集");
        return;
    }

    size_t count = std::min(ds->size(), static_cast<size_t>(3));
    auto samples = ds->get_range(0, count);

    DEBUG_ASSERT_EQ(samples.size(), count);

    for (size_t i = 0; i < count; ++i) {
        DEBUG_ASSERT_EQ(samples[i].input.size(), static_cast<size_t>(3 * 640 * 640));
        DEBUG_ASSERT_EQ(samples[i].index, static_cast<int>(i));
    }

    // 缓存中应有 count 条记录
    DEBUG_ASSERT_EQ(ds->cache_size(), count);

    print(MES::_inf, "range_loading 通过: 加载 {} 个样本", count);
}

// ── 主函数 ──
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    print(MES::_inf, "================================================");
    print(MES::_inf, "  流式数据集测试（debug::test 框架）");
    print(MES::_inf, "================================================");

    return debug::test::run_all_tests(config);
}

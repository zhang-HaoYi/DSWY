// test_dswy_chili_dataset.cpp - 辣椒苗 DSWY 数据集（用户入库）协议校验回归
//
// 覆盖 C3 验收：V5-V8 对全部 130 标注判绿；辣椒苗=保护框（categories[].protected）；
// 保护类不得占用 keypoint slot；kpt_shape/v 口径与 DSWY 协议一致（v=0 => x=y=0；
// v=1 遮挡 / v=2 准确，不做 1<->2 机械翻转）。数据集缺失时按 asset_skip 口径返回 77。

#include "debug/test.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>

#include "parser/dswy/dswy_codec.h"
#include "parser/dswy/dswy_data.h"
#include "parser/dswy/dswy_validator.h"

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

namespace {

std::filesystem::path chili_json_path() {
    const std::string rel =
        std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(
            u8"/examples/model/res/datasets/辣椒苗/annotations/instances.json");
    return std::filesystem::u8path(rel);
}

bool asset_missing() {
    std::error_code ec;
    return !std::filesystem::exists(chili_json_path(), ec);
}

} // namespace

DEBUG_TEST(dswy_chili_dataset, v5_v8_all_green) {
    if (asset_missing()) return;
    auto r = parser::dswy::load_file(chili_json_path(), parser::dswy::read_mode::auto_detect);
    DEBUG_ASSERT_TRUE(r.ok());
    const auto& data = r.value();
    DEBUG_EXPECT_EQ(data.annotations.size(), static_cast<std::size_t>(130));
    for (parser::dswy::rule_id rule : {parser::dswy::rule_id::v5, parser::dswy::rule_id::v6,
                                       parser::dswy::rule_id::v7, parser::dswy::rule_id::v8}) {
        auto rep = parser::dswy::validate_rule(data, rule);
        DEBUG_EXPECT_FALSE(rep.has_error());
        if (rep.has_error()) {
            std::cout << "[v5-v8] " << parser::dswy::rule_name(rule) << ": " << rep.to_string()
                      << std::endl;
        }
    }
    auto full = parser::dswy::validate(data);
    DEBUG_EXPECT_FALSE(full.has_error());
    if (full.has_error()) {
        std::cout << "[v-all] " << full.to_string() << std::endl;
    }
}

DEBUG_TEST(dswy_chili_dataset, protected_category_and_slots) {
    if (asset_missing()) return;
    auto r = parser::dswy::load_file(chili_json_path(), parser::dswy::read_mode::auto_detect);
    DEBUG_ASSERT_TRUE(r.ok());
    const auto& data = r.value();
    bool chili_protected = false;
    int protected_n = 0;
    for (const auto& c : data.categories) {
        if (c.protected_flag) ++protected_n;
        if (c.id == 1) chili_protected = c.protected_flag;
        if (c.protected_flag) {
            // 保护类结构上无关键点通道：不得声明所属关键点槽位
            DEBUG_EXPECT_TRUE(c.keypoints.empty());
        }
    }
    DEBUG_EXPECT_TRUE(chili_protected);
    DEBUG_EXPECT_EQ(protected_n, 1);
    // info.keypoint_slot_by_category：保护类必须为 null，非空槽位不得被保护类占用
    const auto& info = data.info_data.extra;
    DEBUG_ASSERT_TRUE(info.is_object());
    const auto& slots = info["keypoint_slot_by_category"];
    DEBUG_ASSERT_TRUE(slots.is_object());
    DEBUG_EXPECT_TRUE(slots["1"].is_null());
    DEBUG_EXPECT_EQ(static_cast<int>(slots["2"].as_number()), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(slots["3"].as_number()), 2);
    DEBUG_EXPECT_TRUE(slots["4"].is_null());
    DEBUG_EXPECT_TRUE(slots["5"].is_null());
    // kpt_shape 元数据 [3,3]
    const auto& shape = info["kpt_shape"];
    DEBUG_ASSERT_TRUE(shape.is_array());
    DEBUG_EXPECT_EQ(shape.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(static_cast<int>(shape[0].as_number()), 3);
    DEBUG_EXPECT_EQ(static_cast<int>(shape[1].as_number()), 3);
}

// V5/V6 严格化回归：类别声明了 keypoints 但注解缺省/空 keypoints 必须报错（不得靠空
// 数组跳过判绿）。用辣椒苗数据的内存副本把一条 cat2（细长叶，声明 keypoints）的
// keypoints 清空，V5 与 V6 都应报错。
DEBUG_TEST(dswy_chili_dataset, declared_category_missing_keypoints_is_error) {
    if (asset_missing()) return;
    auto r = parser::dswy::load_file(chili_json_path(), parser::dswy::read_mode::auto_detect);
    DEBUG_ASSERT_TRUE(r.ok());
    auto data = r.value();
    bool mutated = false;
    for (auto& a : data.annotations) {
        if (a.category_id == 2) {
            a.keypoints.clear();
            mutated = true;
            break;
        }
    }
    DEBUG_ASSERT_TRUE(mutated);
    auto v5 = parser::dswy::validate_rule(data, parser::dswy::rule_id::v5);
    auto v6 = parser::dswy::validate_rule(data, parser::dswy::rule_id::v6);
    DEBUG_EXPECT_TRUE(v5.has_error());
    DEBUG_EXPECT_TRUE(v6.has_error());
}

DEBUG_TEST(dswy_chili_dataset, keypoint_counts_and_v_rule) {
    if (asset_missing()) return;
    auto r = parser::dswy::load_file(chili_json_path(), parser::dswy::read_mode::auto_detect);
    DEBUG_ASSERT_TRUE(r.ok());
    const auto& data = r.value();
    std::size_t positive_annotations = 0;
    std::size_t protected_zero_annotations = 0;
    for (const auto& a : data.annotations) {
        std::size_t pos = 0;
        for (std::size_t i = 2; i < a.keypoints.size(); i += 3) {
            const int v = static_cast<int>(a.keypoints[i]);
            DEBUG_EXPECT_TRUE(v >= 0 && v <= 2);
            if (v > 0) ++pos;
            else {
                DEBUG_EXPECT_TRUE(a.keypoints[i - 2] == 0.0 && a.keypoints[i - 1] == 0.0);
            }
        }
        if (pos > 0) ++positive_annotations;
        if (a.category_id == 1) {
            DEBUG_EXPECT_EQ(pos, static_cast<std::size_t>(0));
            ++protected_zero_annotations;
        }
    }
    DEBUG_EXPECT_EQ(positive_annotations, static_cast<std::size_t>(13));
    DEBUG_EXPECT_EQ(protected_zero_annotations, static_cast<std::size_t>(101));
}

int main(int argc, char** argv) {
    if (asset_missing()) {
        std::cout << "[SKIP] 辣椒苗 DSWY 数据集缺失（examples/model/res/datasets/辣椒苗）"
                  << std::endl;
        return 77;
    }
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

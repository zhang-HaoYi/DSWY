/// @file test_dswy.cpp
/// @brief DSWY_data_json 协议核心单元测试
///
/// 覆盖协议 §10 最小完整示例读写往返、legacy 读入语义（A2）、
/// V1 至 V12 正反用例（A6）、A4 flag 翻转逐值还原。

#include <debug/test.hpp>

#include <string>
#include <vector>

#include "parser/dswy/dswy_codec.h"
#include "parser/dswy/dswy_flags.h"
#include "parser/dswy/dswy_validator.h"
#include "parser/json/json_value.h"

namespace {

using namespace parser::dswy;

const char* kMinimalExample = R"({
  "info": {
    "protocol": "DSWY_data_json",
    "protocol_version": "1.0",
    "description": "示例：图片 + 视频帧 + 保护框 + 所属点 + 通识点 + 分割",
    "task": "detect+pose+segment",
    "date_created": "2026-12-16"
  },
  "categories": [
    { "id": 1, "name": "crop",  "supercategory": "object", "protected": true },
    { "id": 2, "name": "weed",  "supercategory": "object",
      "keypoints": ["stem_base"], "skeleton": [] }
  ],
  "keypoint_types": [
    { "id": 1, "name": "growth_point" },
    { "id": 2, "name": "leaf_tip" }
  ],
  "videos": [
    { "id": 1, "file_name": "clips/weed_01.mp4", "width": 1920, "height": 1080,
      "fps": 30.0, "frame_count": 900, "split": "train" }
  ],
  "images": [
    { "id": 1, "file_name": "img_001.jpg", "width": 1920, "height": 1080, "split": "train" },
    { "id": 2, "file_name": "clips/weed_01.mp4", "width": 1920, "height": 1080,
      "split": "train", "video_id": 1, "frame_index": 125 }
  ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [100, 120, 300, 260],
      "area": 78000, "iscrowd": 0,
      "segmentation": [[100, 120, 400, 120, 400, 380, 100, 380]] },
    { "id": 2, "image_id": 2, "category_id": 2, "bbox": [500, 300, 200, 400],
      "area": 80000, "iscrowd": 0,
      "segmentation": { "size": [1080, 1920], "counts": "g2X0" },
      "keypoints": [560.5, 640.2, 2], "num_keypoints": 1,
      "protect": false }
  ],
  "generic_keypoints": [
    { "id": 1, "image_id": 1, "type_id": 1, "x": 150.0, "y": 200.0, "v": 2 },
    { "id": 2, "image_id": 2, "annotation_id": 2, "type_id": 2,
      "instance_id": 0, "x": 610.0, "y": 500.0, "v": 1 }
  ]
})";

dataset load_minimal() {
    auto result = load_string(kMinimalExample);
    return result.value();
}

void expect_no_error(const validation_report& report) {
    DEBUG_EXPECT_FALSE(report.has_error());
}

void expect_has_error(const validation_report& report) {
    DEBUG_EXPECT_TRUE(report.has_error());
}

} // namespace

// ── §10 最小完整示例读写往返 ────────────────────────────────────────────

DEBUG_TEST(dswy_roundtrip, minimal_example_load) {
    auto result = load_string(kMinimalExample);
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;
    const dataset& data = result.value();
    DEBUG_EXPECT_FALSE(data.is_legacy);
    DEBUG_EXPECT_STREQ(data.info_data.protocol.c_str(), kProtocolName);
    DEBUG_EXPECT_EQ(data.categories.size(), 2u);
    DEBUG_EXPECT_EQ(data.images.size(), 2u);
    DEBUG_EXPECT_EQ(data.annotations.size(), 2u);
    DEBUG_EXPECT_EQ(data.videos.size(), 1u);
    DEBUG_EXPECT_EQ(data.keypoint_types.size(), 2u);
    DEBUG_EXPECT_EQ(data.generic_keypoints.size(), 2u);
}

DEBUG_TEST(dswy_roundtrip, minimal_example_validation) {
    dataset data = load_minimal();
    expect_no_error(validate(data));
}

DEBUG_TEST(dswy_roundtrip, minimal_example_serialize_reload) {
    dataset data = load_minimal();
    std::string text = to_string(data);
    auto again = load_string(text);
    DEBUG_EXPECT_TRUE(again.ok());
    if (!again.ok()) return;
    DEBUG_EXPECT_FALSE(again.value().is_legacy);
    DEBUG_EXPECT_STREQ(again.value().info_data.protocol.c_str(), kProtocolName);
    DEBUG_EXPECT_EQ(again.value().annotations.size(), 2u);
    DEBUG_EXPECT_EQ(again.value().annotations[1].keypoints.size(), 3u);
    DEBUG_EXPECT_FLOAT_EQ(again.value().annotations[1].keypoints[0], 560.5, 1e-9);
    DEBUG_EXPECT_EQ(static_cast<int>(again.value().generic_keypoints[1].v), 1);
    expect_no_error(validate(again.value()));
}

DEBUG_TEST(dswy_roundtrip, segmentation_polygon_preserved) {
    dataset data = load_minimal();
    DEBUG_EXPECT_EQ(static_cast<int>(data.annotations[0].segment.kind),
                    static_cast<int>(segmentation_kind::polygon));
    DEBUG_EXPECT_EQ(data.annotations[0].segment.polygons.size(), 1u);
    DEBUG_EXPECT_EQ(data.annotations[0].segment.polygons[0].size(), 8u);
}

DEBUG_TEST(dswy_roundtrip, segmentation_rle_preserved) {
    dataset data = load_minimal();
    DEBUG_EXPECT_EQ(static_cast<int>(data.annotations[1].segment.kind),
                    static_cast<int>(segmentation_kind::rle));
    DEBUG_EXPECT_TRUE(data.annotations[1].segment.rle_counts_is_string);
    DEBUG_EXPECT_STREQ(data.annotations[1].segment.rle_counts_string.c_str(), "g2X0");
    DEBUG_EXPECT_EQ(data.annotations[1].segment.rle_size.size(), 2u);
    DEBUG_EXPECT_EQ(data.annotations[1].segment.rle_size[0], 1080);
}

DEBUG_TEST(dswy_roundtrip, unknown_fields_pass_through) {
    const char* json = R"({
      "info": { "protocol": "DSWY_data_json", "protocol_version": "1.0",
                "kpt_shape": [3, 3], "custom_note": "keep-me" },
      "categories": [ { "id": 1, "name": "x", "magic": 42 } ],
      "images": [ { "id": 1, "file_name": "a.jpg", "width": 10, "height": 10 } ],
      "annotations": []
    })";
    auto result = load_string(json);
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;
    dataset data = result.value();
    DEBUG_EXPECT_TRUE(data.info_data.extra["kpt_shape"].is_array());
    DEBUG_EXPECT_STREQ(data.info_data.extra["custom_note"].as_string().c_str(), "keep-me");
    DEBUG_EXPECT_EQ(data.categories[0].extra["magic"].as_int(), 42);

    std::string out = to_string(data);
    auto again = load_string(out);
    DEBUG_EXPECT_TRUE(again.ok());
    if (!again.ok()) return;
    DEBUG_EXPECT_STREQ(again.value().info_data.extra["custom_note"].as_string().c_str(), "keep-me");
    DEBUG_EXPECT_EQ(again.value().categories[0].extra["magic"].as_int(), 42);
}

DEBUG_TEST(dswy_roundtrip, write_protocol_when_marked) {
    dataset data = load_minimal();
    mark_dswy(data);
    std::string text = to_string(data);
    DEBUG_EXPECT_TRUE(text.find("DSWY_data_json") != std::string::npos);
    DEBUG_EXPECT_TRUE(text.find("protocol_version") != std::string::npos);
}

// ── A2 legacy 读入语义 ──────────────────────────────────────────────────

DEBUG_TEST(dswy_legacy, no_protocol_detected_as_legacy) {
    const char* json = R"({
      "info": { "description": "legacy file", "task": "pose", "kpt_shape": [3,3] },
      "categories": [ { "id": 1, "name": "weed", "keypoints": ["b"] } ],
      "images": [ { "id": 1, "file_name": "a.jpg", "width": 640, "height": 480 } ],
      "annotations": [ { "id": 1, "image_id": 1, "category_id": 1,
                         "bbox": [0,0,10,10], "area": 100, "iscrowd": 0,
                         "keypoints": [5,5,1] } ]
    })";
    auto result = load_string(json);
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;
    DEBUG_EXPECT_TRUE(result.value().is_legacy);
    DEBUG_EXPECT_FALSE(result.value().info_data.has_protocol);
    DEBUG_EXPECT_EQ(static_cast<int>(result.value().annotations[0].keypoints[2]), 1);
    DEBUG_EXPECT_STREQ(result.value().info_data.description.c_str(), "legacy file");
    DEBUG_EXPECT_TRUE(result.value().info_data.extra["kpt_shape"].is_array());
}

DEBUG_TEST(dswy_legacy, write_back_preserves_legacy_no_protocol) {
    const char* json = R"({
      "info": { "description": "legacy" },
      "categories": [],
      "images": [],
      "annotations": []
    })";
    auto result = load_string(json);
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;
    std::string out = to_string(result.value());
    DEBUG_EXPECT_TRUE(out.find("protocol") == std::string::npos);
}

DEBUG_TEST(dswy_protocol, wrong_protocol_rejected) {
    const char* json = R"({
      "info": { "protocol": "WRONG", "protocol_version": "1.0" },
      "categories": [], "images": [], "annotations": []
    })";
    auto result = load_string(json);
    DEBUG_EXPECT_FALSE(result.ok());
    if (result.ok()) return;
    DEBUG_EXPECT_EQ(static_cast<int>(result.error()),
                    static_cast<int>(dswy_error::invalid_protocol));
}

DEBUG_TEST(dswy_protocol, unknown_version_rejected) {
    const char* json = R"({
      "info": { "protocol": "DSWY_data_json", "protocol_version": "9.9" },
      "categories": [], "images": [], "annotations": []
    })";
    auto result = load_string(json);
    DEBUG_EXPECT_FALSE(result.ok());
}

// ── V1 至 V12 正反用例 ──────────────────────────────────────────────────

DEBUG_TEST(dswy_validation, v1_missing_table) {
    auto result = load_string(R"({"info":{},"categories":[],"images":[]})");
    DEBUG_EXPECT_TRUE(result.ok());
    if (!result.ok()) return;
    auto report = validate_rule(result.value(), rule_id::v1);
    expect_has_error(report);
    DEBUG_EXPECT_TRUE(report.to_string().find("V1") != std::string::npos);
}

DEBUG_TEST(dswy_validation, v1_all_tables_present) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v1));
}

DEBUG_TEST(dswy_validation, v2_dswy_protocol_ok) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v2));
}

DEBUG_TEST(dswy_validation, v2_bad_protocol) {
    dataset data = load_minimal();
    data.info_data.protocol = "WRONG";
    expect_has_error(validate_rule(data, rule_id::v2));
}

DEBUG_TEST(dswy_validation, v3_duplicate_ids) {
    dataset data = load_minimal();
    data.images[0].id = data.images[1].id;
    expect_has_error(validate_rule(data, rule_id::v3));
}

DEBUG_TEST(dswy_validation, v3_unique_ids_ok) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v3));
}

DEBUG_TEST(dswy_validation, v4_broken_reference) {
    dataset data = load_minimal();
    data.annotations[0].image_id = 9999;
    expect_has_error(validate_rule(data, rule_id::v4));
}

DEBUG_TEST(dswy_validation, v4_valid_references) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v4));
}

DEBUG_TEST(dswy_validation, v5_wrong_keypoint_length) {
    dataset data = load_minimal();
    data.annotations[1].keypoints = {1, 2, 2, 3, 4};
    expect_has_error(validate_rule(data, rule_id::v5));
}

DEBUG_TEST(dswy_validation, v5_valid_keypoint_length) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v5));
}

DEBUG_TEST(dswy_validation, v5_declared_category_missing_keypoints) {
    dataset data = load_minimal();
    data.annotations[1].keypoints.clear();
    expect_has_error(validate_rule(data, rule_id::v5));
}

DEBUG_TEST(dswy_validation, v5_undeclared_category_positive_keypoints) {
    dataset data = load_minimal();
    data.annotations[0].keypoints = {10, 10, 2};
    expect_has_error(validate_rule(data, rule_id::v5));
}

DEBUG_TEST(dswy_validation, v6_two_positive_points) {
    dataset data = load_minimal();
    data.annotations[1].keypoints = {560.5, 640.2, 2, 100, 100, 2};
    data.categories[1].keypoints = {"stem_base", "extra"};
    expect_has_error(validate_rule(data, rule_id::v6));
}

DEBUG_TEST(dswy_validation, v6_valid_one_point) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v6));
}

DEBUG_TEST(dswy_validation, v6_declared_category_missing_keypoints) {
    dataset data = load_minimal();
    data.annotations[1].keypoints.clear();
    expect_has_error(validate_rule(data, rule_id::v6));
}

DEBUG_TEST(dswy_validation, v7_protect_with_positive_point) {
    dataset data = load_minimal();
    data.annotations[0].keypoints = {10, 10, 2};
    expect_has_error(validate_rule(data, rule_id::v7));
}

DEBUG_TEST(dswy_validation, v7_protect_all_zero_ok) {
    dataset data = load_minimal();
    data.annotations[0].keypoints = {0, 0, 0};
    expect_no_error(validate_rule(data, rule_id::v7));
}

DEBUG_TEST(dswy_validation, v8_invalid_v_value) {
    dataset data = load_minimal();
    data.annotations[1].keypoints[2] = 3;
    expect_has_error(validate_rule(data, rule_id::v8));
}

DEBUG_TEST(dswy_validation, v8_v0_nonzero_coord) {
    dataset data = load_minimal();
    data.generic_keypoints[0].v = visibility::absent;
    data.generic_keypoints[0].x = 10;
    expect_has_error(validate_rule(data, rule_id::v8));
}

DEBUG_TEST(dswy_validation, v8_valid) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v8));
}

DEBUG_TEST(dswy_validation, v9_frame_index_out_of_range) {
    dataset data = load_minimal();
    data.images[1].frame_index = 9999;
    expect_has_error(validate_rule(data, rule_id::v9));
}

DEBUG_TEST(dswy_validation, v9_frame_filename_mismatch) {
    dataset data = load_minimal();
    data.images[1].file_name = "wrong.mp4";
    expect_has_error(validate_rule(data, rule_id::v9));
}

DEBUG_TEST(dswy_validation, v9_valid_frames) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v9));
}

DEBUG_TEST(dswy_validation, v10_missing_keypoint_types) {
    dataset data = load_minimal();
    data.keypoint_types.clear();
    data.has_keypoint_types = true;
    expect_has_error(validate_rule(data, rule_id::v10));
}

DEBUG_TEST(dswy_validation, v10_annotation_image_mismatch) {
    dataset data = load_minimal();
    data.generic_keypoints[1].image_id = 1;
    expect_has_error(validate_rule(data, rule_id::v10));
}

DEBUG_TEST(dswy_validation, v10_valid) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v10));
}

DEBUG_TEST(dswy_validation, v11_polygon_too_few_vertices) {
    dataset data = load_minimal();
    data.annotations[0].segment.polygons[0] = {1, 2, 3, 4};
    expect_has_error(validate_rule(data, rule_id::v11));
}

DEBUG_TEST(dswy_validation, v11_rle_size_mismatch) {
    dataset data = load_minimal();
    data.annotations[1].segment.rle_size = {100, 100};
    expect_has_error(validate_rule(data, rule_id::v11));
}

DEBUG_TEST(dswy_validation, v11_valid) {
    dataset data = load_minimal();
    expect_no_error(validate_rule(data, rule_id::v11));
}

DEBUG_TEST(dswy_validation, v12_warning_not_error) {
    dataset data = load_minimal();
    data.annotations[0].area = 1;
    auto report = validate_rule(data, rule_id::v12);
    DEBUG_EXPECT_FALSE(report.has_error());
    DEBUG_EXPECT_TRUE(report.has_warning());
}

// ── A4 flag 翻转逐值还原 ────────────────────────────────────────────────

DEBUG_TEST(dswy_flags, flip_single_value) {
    DEBUG_EXPECT_EQ(flip_visibility_value(0), 0);
    DEBUG_EXPECT_EQ(flip_visibility_value(1), 2);
    DEBUG_EXPECT_EQ(flip_visibility_value(2), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(flip_visibility(visibility::occluded)),
                    static_cast<int>(visibility::visible));
}

DEBUG_TEST(dswy_flags, dataset_double_flip_restores_all_values) {
    dataset data = load_minimal();
    const std::vector<double> original_kps = data.annotations[1].keypoints;
    const visibility original_gk1 = data.generic_keypoints[0].v;
    const visibility original_gk2 = data.generic_keypoints[1].v;

    flip_dataset_flags(data);
    DEBUG_EXPECT_EQ(static_cast<int>(data.annotations[1].keypoints[2]), 1);
    DEBUG_EXPECT_EQ(static_cast<int>(data.generic_keypoints[0].v),
                    static_cast<int>(visibility::occluded));
    DEBUG_EXPECT_EQ(static_cast<int>(data.generic_keypoints[1].v),
                    static_cast<int>(visibility::visible));

    flip_dataset_flags(data);
    for (std::size_t i = 0; i < original_kps.size(); ++i) {
        DEBUG_EXPECT_FLOAT_EQ(data.annotations[1].keypoints[i], original_kps[i], 1e-9);
    }
    DEBUG_EXPECT_EQ(static_cast<int>(data.generic_keypoints[0].v),
                    static_cast<int>(original_gk1));
    DEBUG_EXPECT_EQ(static_cast<int>(data.generic_keypoints[1].v),
                    static_cast<int>(original_gk2));
}

DEBUG_TEST(dswy_flags, file2_style_batch_double_flip) {
    const char* json = R"({
      "info": { "description": "file2 style" },
      "categories": [ { "id": 1, "name": "weed", "keypoints": ["a", "b", "c"] } ],
      "images": [ { "id": 1, "file_name": "a.jpg", "width": 640, "height": 480 } ],
      "annotations": [
        { "id": 1, "image_id": 1, "category_id": 1, "bbox": [0,0,10,10],
          "area": 100, "iscrowd": 0,
          "keypoints": [1,2,1, 3,4,0, 5,6,2] },
        { "id": 2, "image_id": 1, "category_id": 1, "bbox": [0,0,10,10],
          "area": 100, "iscrowd": 0,
          "keypoints": [0,0,0, 0,0,0, 0,0,0] }
      ]
    })";
    auto root = parser::json::json_value::parse(json);
    const std::string before = root.serialize();
    parser::dswy::flip_json_flags(root);
    parser::dswy::flip_json_flags(root);
    DEBUG_EXPECT_STREQ(root.serialize().c_str(), before.c_str());
}

DEBUG_TEST(dswy_flags, json_flip_1_2_0) {
    auto root = parser::json::json_value::parse(R"({
      "annotations": [ { "keypoints": [1,2,1, 3,4,2, 0,0,0] } ],
      "generic_keypoints": [ { "v": 1 }, { "v": 2 }, { "v": 0 } ]
    })");
    parser::dswy::flip_json_flags(root);
    DEBUG_EXPECT_EQ(root["annotations"][0]["keypoints"][2].as_int(), 2);
    DEBUG_EXPECT_EQ(root["annotations"][0]["keypoints"][5].as_int(), 1);
    DEBUG_EXPECT_EQ(root["annotations"][0]["keypoints"][8].as_int(), 0);
    DEBUG_EXPECT_EQ(root["generic_keypoints"][0]["v"].as_int(), 2);
    DEBUG_EXPECT_EQ(root["generic_keypoints"][1]["v"].as_int(), 1);
    DEBUG_EXPECT_EQ(root["generic_keypoints"][2]["v"].as_int(), 0);
}

// ── 入口 ────────────────────────────────────────────────────────────────

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

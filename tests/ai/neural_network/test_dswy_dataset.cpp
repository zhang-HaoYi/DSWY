// test_dswy_dataset.cpp - DSWY 直读与同名缓存推导测试
//
// 覆盖：type=dswy 直读产出 [N,5] 与关键点；同名 dswy 命中直读且未转换/下载；
// instances.json 与 dswy 共存走 instances.json；v 口径两侧不串（§9.3）。

#include "debug/test.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "AI/neural_network/data/dswy_dataset.h"
#include "AI/neural_network/data/ndjson_converter.h"
#include "AI/neural_network/registry/dataset_registry.h"
#include "parser/dswy/dswy_codec.h"

namespace {

namespace fs = std::filesystem;
using namespace AI::neural_network;

// §10 最小示例：图片1（保护框 + 所属点 v=2 + 通识点 v=2）、
// 视频帧2（所属点 v=2 + annotation 级通识点 v=1）。
const char* kDswyExample = R"({
  "info": {
    "protocol": "DSWY_data_json",
    "protocol_version": "1.0",
    "description": "T3 DSWY 直读用例",
    "task": "detect+pose",
    "date_created": "2026-12-17"
  },
  "categories": [
    { "id": 1, "name": "crop", "supercategory": "object", "protected": true },
    { "id": 2, "name": "weed", "supercategory": "object",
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
      "area": 78000, "iscrowd": 0 },
    { "id": 2, "image_id": 2, "category_id": 2, "bbox": [500, 300, 200, 400],
      "area": 80000, "iscrowd": 0,
      "keypoints": [560.5, 640.2, 2], "num_keypoints": 1, "protect": false }
  ],
  "generic_keypoints": [
    { "id": 1, "image_id": 1, "type_id": 1, "x": 150.0, "y": 200.0, "v": 2 },
    { "id": 2, "image_id": 2, "annotation_id": 2, "type_id": 2,
      "instance_id": 0, "x": 610.0, "y": 500.0, "v": 1 }
  ]
})";

const char* kLegacyExample = R"({
  "info": { "task": "pose", "description": "legacy 文件2口径" },
  "categories": [ { "id": 1, "name": "weed", "keypoints": ["stem_base"] } ],
  "images": [ { "id": 1, "file_name": "legacy.jpg", "width": 100, "height": 100, "split": "train" } ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [10, 20, 30, 40],
      "area": 1200, "iscrowd": 0, "keypoints": [25, 40, 2], "num_keypoints": 1 }
  ]
})";

const char* kCocoExample = R"({
  "info": { "description": "instances.json 旧路径" },
  "categories": [ { "id": 1, "name": "from_instances" } ],
  "images": [ { "id": 1, "file_name": "from_instances.jpg", "width": 100, "height": 100, "split": "train" } ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [50, 50, 20, 20],
      "area": 400, "iscrowd": 0 }
  ]
})";

std::string json_string(const char* text) {
    return std::string(text);
}

void write_text(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

fs::path datasets_root() {
    return data::ndjson_converter::get_datasets_dir();
}

void remove_file(const fs::path& path) {
    std::error_code ec;
    fs::remove(path, ec);
}

// 每次测试清理同 stem 的缓存目录，避免 CTest 间相互干扰
void clean_cache(const std::string& name) {
    std::error_code ec;
    fs::remove_all(datasets_root() / name, ec);
}

} // namespace

// type=dswy 直读 §10 最小示例：[N,5] + 关键点（含视频帧条目）
DEBUG_TEST(dswy_dataset, direct_read_target_and_keypoints) {
    fs::path tmp = fs::temp_directory_path() / "t3_direct_read.dswy.json";
    write_text(tmp, json_string(kDswyExample));

    data::DatasetConfig cfg;
    cfg.type = "dswy";
    cfg.path = tmp.string();
    cfg.img_size = 640;
    auto ds_res = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) return;
    auto ds = std::move(ds_res.value());

    DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(registry::DatasetRegistry::is_registered("dswy"));

    auto s0 = ds->get(0);
    DEBUG_EXPECT_TRUE(s0.ok());
    if (s0.ok()) {
        const auto& target = s0.value().target;
        DEBUG_EXPECT_EQ(target.ndim(), static_cast<size_t>(2));
        DEBUG_EXPECT_EQ(target.dim(1), static_cast<size_t>(5));
        DEBUG_EXPECT_EQ(target.size(), static_cast<size_t>(5));
        DEBUG_EXPECT_EQ(target.data()[0], 0.0f); // category 1 稠密化为 0
    }
    auto s1 = ds->get(1);
    DEBUG_EXPECT_TRUE(s1.ok());
    if (s1.ok()) {
        DEBUG_EXPECT_EQ(s1.value().target.dim(0), static_cast<size_t>(1));
        DEBUG_EXPECT_EQ(s1.value().target.data()[0], 1.0f); // category 2 稠密化为 1
    }

    auto* dswy = dynamic_cast<data::DswyDataset*>(ds.get());
    DEBUG_EXPECT_TRUE(dswy != nullptr);
    if (!dswy) return;
    DEBUG_EXPECT_TRUE(dswy->has_video_frames());
    auto kp0 = dswy->keypoints_for_image(0);
    DEBUG_EXPECT_EQ(kp0.size(), static_cast<size_t>(1)); // image 级通识点
    auto kp1 = dswy->keypoints_for_image(1);
    DEBUG_EXPECT_EQ(kp1.size(), static_cast<size_t>(2)); // 所属点 + annotation 级通识点
    bool saw_visible = false, saw_occluded = false;
    for (const auto& kp : kp0) {
        if (kp.v == data::dswy_visibility::visible) saw_visible = true;
    }
    for (const auto& kp : kp1) {
        if (kp.v == data::dswy_visibility::visible) saw_visible = true;
        if (kp.v == data::dswy_visibility::occluded) saw_occluded = true;
    }
    DEBUG_EXPECT_TRUE(saw_visible);
    DEBUG_EXPECT_TRUE(saw_occluded);
    // 视频帧上的通识点挂 annotation 级
    bool saw_annotation_level = false;
    for (const auto& kp : kp1) {
        if (kp.from_generic && kp.annotation_index >= 0) saw_annotation_level = true;
    }
    DEBUG_EXPECT_TRUE(saw_annotation_level);
    remove_file(tmp);
}

// 同名 dswy 命中直读：跳过 ndjson 转换与下载（下载/转换若发生会写 instances.json 或耗时），
// 断言直读的是 dswy 类别名而非 ndjson 默认类别。
DEBUG_TEST(dswy_dataset, same_stem_cache_hit_direct_read) {
    const std::string stem = "t3_same_stem_hit";
    clean_cache(stem);
    fs::path ndjson = fs::temp_directory_path() / (stem + ".ndjson");
    write_text(ndjson, json_string("{\"type\":\"dataset\",\"name\":\"t3\",\"task\":\"detect\","
                                   "\"class_names\":{\"0\":\"ndjson_fallback\"}}\n"));

    auto ann_dir = datasets_root() / stem / "annotations";
    write_text(ann_dir / "dataset.dswy.json", json_string(kDswyExample));

    data::DatasetConfig cfg;
    cfg.type = "ndjson";
    cfg.path = ndjson.string();
    cfg.download_images = true;
    auto ds_res = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (!ds_res.ok()) {
        clean_cache(stem);
        remove_file(ndjson);
        return;
    }
    auto ds = std::move(ds_res.value());
    DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(2));
    auto* dswy = dynamic_cast<data::DswyDataset*>(ds.get());
    DEBUG_EXPECT_TRUE(dswy != nullptr);
    // instances.json 不应被生成：命中 dswy 时从不调用 load_or_convert 的转换分支
    DEBUG_EXPECT_FALSE(fs::exists(ann_dir / "instances.json"));
    if (dswy) {
        auto kp = dswy->keypoints_for_image(0);
        DEBUG_EXPECT_EQ(kp.size(), static_cast<size_t>(1));
    }
    clean_cache(stem);
    remove_file(ndjson);
}

// instances.json 与 dswy 共存时走原 instances.json 路径（不破坏旧行为）
DEBUG_TEST(dswy_dataset, instances_json_takes_precedence) {
    const std::string stem = "t3_coexist";
    clean_cache(stem);
    fs::path ndjson = fs::temp_directory_path() / (stem + ".ndjson");
    write_text(ndjson, json_string("{\"type\":\"dataset\",\"name\":\"t3\",\"task\":\"detect\"}\n"));

    auto ann_dir = datasets_root() / stem / "annotations";
    write_text(ann_dir / "instances.json", json_string(kCocoExample));
    write_text(ann_dir / "dataset.dswy.json", json_string(kDswyExample));

    data::DatasetConfig cfg;
    cfg.type = "ndjson";
    cfg.path = ndjson.string();
    cfg.download_images = false;
    auto ds_res = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (ds_res.ok()) {
        auto ds = std::move(ds_res.value());
        // instances.json 只有 1 张图；dswy 有 2 张图 —— size 区分两条路径
        DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(1));
        DEBUG_EXPECT_TRUE(dynamic_cast<data::DswyDataset*>(ds.get()) == nullptr);
    }
    clean_cache(stem);
    remove_file(ndjson);
}

// v 口径两侧不串：legacy（无 protocol）文件 v 不翻转且不被认作 dswy 缓存；
// DSWY 文件 v 逐值透传（visible=2 不降级）。
DEBUG_TEST(dswy_dataset, visibility_channels_do_not_leak) {
    fs::path legacy_path = fs::temp_directory_path() / "t3_legacy.dswy.json";
    write_text(legacy_path, json_string(kLegacyExample));

    auto legacy_res = parser::dswy::load_file(legacy_path,
                                              parser::dswy::read_mode::auto_detect);
    DEBUG_EXPECT_TRUE(legacy_res.ok());
    if (legacy_res.ok()) {
        DEBUG_EXPECT_TRUE(legacy_res.value().is_legacy);
        const auto& ann = legacy_res.value().annotations[0];
        DEBUG_EXPECT_EQ(static_cast<int>(ann.keypoints[2]), 2); // legacy 不翻转
    }

    // legacy 文件放在同名缓存位置：不得被当作 DSWY 缓存命中（无 info.protocol）
    const std::string stem = "t3_legacy_cache_reject";
    clean_cache(stem);
    fs::path ndjson = fs::temp_directory_path() / (stem + ".ndjson");
    write_text(ndjson, json_string("{\"type\":\"dataset\",\"name\":\"t3\",\"task\":\"detect\"}\n"));
    write_text(datasets_root() / stem / "annotations" / "dataset.dswy.json",
               json_string(kLegacyExample));

    data::DatasetConfig cfg;
    cfg.type = "ndjson";
    cfg.path = ndjson.string();
    cfg.download_images = false;
    auto ds_res = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_FALSE(ds_res.ok()); // 无 instances.json 且 legacy 不算缓存 → 转换失败
    clean_cache(stem);
    remove_file(ndjson);
    remove_file(legacy_path);
}

// DSWY 分支 v=2 不降级（与 V3 parse_coco_pose 的文件2 口径相反）
DEBUG_TEST(dswy_dataset, dswy_v2_not_downgraded) {
    fs::path tmp = fs::temp_directory_path() / "t3_v2.dswy.json";
    write_text(tmp, json_string(kDswyExample));
    auto load_res = data::DswyDataset::load_file(tmp, tmp.parent_path() / "images", 640, 8);
    DEBUG_EXPECT_TRUE(load_res.ok());
    if (!load_res.ok()) {
        remove_file(tmp);
        return;
    }
    auto ds = std::move(load_res.value());
    bool found_visible = false;
    for (const auto& kp : ds.keypoints_for_image(1)) {
        if (kp.v == data::dswy_visibility::visible) found_visible = true;
    }
    DEBUG_EXPECT_TRUE(found_visible);
    remove_file(tmp);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

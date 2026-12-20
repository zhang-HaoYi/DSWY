// test_dswy_dataset.cpp - DSWY 直读与同名缓存推导测试
//
// 覆盖：type=dswy 直读产出 [N,5] 与关键点；同名 dswy 命中直读且未转换/下载；
// instances.json 与 dswy 共存走 instances.json；v 口径两侧不串（§9.3）。

#include "debug/test.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef USE_OPENCV
#include <opencv2/imgcodecs.hpp>
#include <opencv2/videoio.hpp>
#endif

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

// T5：写 1x1 纯色 BMP（3 字节像素 + 1 字节对齐），供真图断言区分占位噪声。
void write_minimal_bmp(const fs::path& path) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    const uint32_t w = 1, h = 1;
    const uint32_t pixel_offset = 54;
    const uint32_t row_size = 4;
    const uint32_t img_size = row_size * h;
    const uint32_t file_size = pixel_offset + img_size;
    auto put_u32 = [&f](uint32_t v) {
        f.write(reinterpret_cast<const char*>(&v), 4);
    };
    f.put('B'); f.put('M');
    put_u32(file_size); put_u32(0); put_u32(pixel_offset);
    put_u32(40); put_u32(w); put_u32(h);
    uint16_t planes = 1, bpp = 24;
    f.write(reinterpret_cast<const char*>(&planes), 2);
    f.write(reinterpret_cast<const char*>(&bpp), 2);
    put_u32(0); put_u32(img_size);
    put_u32(0); put_u32(0); put_u32(0); put_u32(0);
    const uint8_t pixel[4] = {128, 64, 32, 0};
    f.write(reinterpret_cast<const char*>(pixel), 4);
}

// 占位噪声逐位公式：((index*31 + c*17 + th*7 + tw*3) % 256) / 255。
// 真图（BMP 纯色经 letterbox）含大量 114/255 灰底，逐位一致概率极低。
bool contains_non_placeholder(const AI::neural_network::Tensor& input, size_t index) {
    const auto& data = input.data();
    const size_t hw = static_cast<size_t>(input.dim(1)) * input.dim(2);
    for (size_t c = 0; c < 3; ++c) {
        for (size_t th = 0; th < static_cast<size_t>(input.dim(1)); ++th) {
            for (size_t tw = 0; tw < static_cast<size_t>(input.dim(2)); ++tw) {
                const size_t idx = c * hw + th * static_cast<size_t>(input.dim(2)) + tw;
                const float ph = static_cast<float>(
                    ((index * 31 + c * 17 + th * 7 + tw * 3) % 256)) / 255.0f;
                if (std::fabs(data[idx] - ph) > 1e-4f) return true;
            }
        }
    }
    return false;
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
        // T5 新口径：instances.json 一律走 DswyDataset 语义（含无 protocol 的 ndjson 转出文件）
        DEBUG_EXPECT_TRUE(dynamic_cast<data::DswyDataset*>(ds.get()) != nullptr);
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

// T5：无空白 ndjson 占位，仅凭完整目录（annotations/instances.json + images/）加载成功，
// 且普通 jpg/png 图片不占位（image_path 从 dataset path 定位正确）。
DEBUG_TEST(dswy_dataset, full_dir_without_ndjson_loads_real_image) {
    const fs::path dir = fs::temp_directory_path() / "t5_full_dir_no_ndjson";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const fs::path images_dir = dir / "images";
    fs::create_directories(images_dir, ec);
    const fs::path ann_dir = dir / "annotations";
    fs::create_directories(ann_dir, ec);

    const std::string img_name = "real_photo.jpg";
    write_minimal_bmp(images_dir / img_name);
    const std::string instances = R"({
      "categories": [ {"id": 1, "name": "obj"} ],
      "images": [ {"id": 1, "file_name": "real_photo.jpg", "width": 100, "height": 100, "split": "train"} ],
      "annotations": [ {"id": 1, "image_id": 1, "category_id": 1,
                        "bbox": [10, 10, 30, 40], "area": 1200, "iscrowd": 0} ]
    })";
    write_text(ann_dir / "instances.json", instances);
    DEBUG_EXPECT_FALSE(fs::exists(dir / "placeholder.ndjson"));

    // 入口形态一：config.path 指向完整目录
    {
        data::DatasetConfig cfg;
        cfg.type = "dswy";
        cfg.path = dir.string();
        cfg.img_size = 64;
        auto ds_res = registry::DatasetRegistry::create(cfg);
        DEBUG_EXPECT_TRUE(ds_res.ok());
        if (ds_res.ok()) {
            auto ds = std::move(ds_res.value());
            DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(1));
            DEBUG_EXPECT_TRUE(dynamic_cast<data::DswyDataset*>(ds.get()) != nullptr);
            auto* ds_base = static_cast<data::DetectDataset*>(ds.get());
            DEBUG_EXPECT_EQ(ds_base->images_dir(), images_dir);
            auto s = ds->get(0);
            DEBUG_EXPECT_TRUE(s.ok());
            if (s.ok()) {
                DEBUG_EXPECT_TRUE(contains_non_placeholder(s.value().input, 0));
            }
        }
    }
    // 入口形态二：config.path 直接指向 instances.json
    {
        data::DatasetConfig cfg;
        cfg.type = "dswy";
        cfg.path = (ann_dir / "instances.json").string();
        cfg.img_size = 64;
        auto ds_res = registry::DatasetRegistry::create(cfg);
        DEBUG_EXPECT_TRUE(ds_res.ok());
        if (ds_res.ok()) {
            auto ds = std::move(ds_res.value());
            DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(1));
            auto* ds_base = static_cast<data::DetectDataset*>(ds.get());
            DEBUG_EXPECT_EQ(ds_base->images_dir(), images_dir);
            auto s = ds->get(0);
            DEBUG_EXPECT_TRUE(s.ok());
            if (s.ok()) {
                DEBUG_EXPECT_TRUE(contains_non_placeholder(s.value().input, 0));
            }
        }
    }
    fs::remove_all(dir, ec);
}

// T5：ndjson 工厂在"无 ndjson 文件、仅完整目录"时也能加载，
// 无 protocol 的 instances.json 走 DswyDataset 语义（向下兼容普通 COCO 框）。
DEBUG_TEST(dswy_dataset, ndjson_factory_no_ndjson_full_dir_dswy_semantics) {
    const fs::path dir = fs::temp_directory_path() / "t5_ndjson_factory_full_dir";
    std::error_code ec;
    fs::remove_all(dir, ec);
    const fs::path images_dir = dir / "images";
    fs::create_directories(images_dir, ec);
    const fs::path ann_dir = dir / "annotations";
    fs::create_directories(ann_dir, ec);

    const std::string img_name = "plain.png";
    write_minimal_bmp(images_dir / img_name);
    const std::string instances = R"({
      "categories": [ {"id": 1, "name": "obj"} ],
      "images": [ {"id": 1, "file_name": "plain.png", "width": 100, "height": 100, "split": "train"} ],
      "annotations": [ {"id": 1, "image_id": 1, "category_id": 1,
                        "bbox": [10, 10, 30, 40], "area": 1200, "iscrowd": 0} ]
    })";
    write_text(ann_dir / "instances.json", instances);

    data::DatasetConfig cfg;
    cfg.type = "ndjson";
    cfg.path = dir.string();
    cfg.img_size = 64;
    cfg.download_images = false;
    auto ds_res = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (ds_res.ok()) {
        auto ds = std::move(ds_res.value());
        DEBUG_EXPECT_EQ(ds->size(), static_cast<size_t>(1));
        DEBUG_EXPECT_TRUE(dynamic_cast<data::DswyDataset*>(ds.get()) != nullptr);
        auto* ds_base = static_cast<data::DetectDataset*>(ds.get());
        DEBUG_EXPECT_EQ(ds_base->images_dir(), images_dir);
        auto s = ds->get(0);
        DEBUG_EXPECT_TRUE(s.ok());
        if (s.ok()) {
            DEBUG_EXPECT_TRUE(contains_non_placeholder(s.value().input, 0));
        }
    }
    fs::remove_all(dir, ec);
}

// T5：图片放在任意位置的完整目录（exe 目录无同名 stem 缓存）时，
// images_dir 必须从 dataset path 正确定位，而不是锚 exe 目录走噪声图。
DEBUG_TEST(dswy_dataset, images_dir_located_from_dataset_path_not_exe) {
    const fs::path dir = fs::temp_directory_path() / "t5_images_dir_arbitrary_location";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "images", ec);
    fs::create_directories(dir / "annotations", ec);
    write_minimal_bmp(dir / "images" / "arbitrary.jpg");
    write_text(dir / "annotations" / "instances.json", R"({
      "categories": [ {"id": 1, "name": "obj"} ],
      "images": [ {"id": 1, "file_name": "arbitrary.jpg", "width": 100, "height": 100, "split": "train"} ],
      "annotations": [ {"id": 1, "image_id": 1, "category_id": 1,
                        "bbox": [10, 10, 30, 40], "area": 1200, "iscrowd": 0} ]
    })");

    data::DatasetConfig cfg;
    cfg.type = "dswy";
    cfg.path = (dir / "annotations" / "instances.json").string();
    cfg.img_size = 64;
    auto ds_res = registry::DatasetRegistry::create(cfg);
    DEBUG_EXPECT_TRUE(ds_res.ok());
    if (ds_res.ok()) {
        auto ds = std::move(ds_res.value());
        auto* ds_base = static_cast<data::DetectDataset*>(ds.get());
        DEBUG_EXPECT_EQ(ds_base->images_dir(), dir / "images");
        auto s = ds->get(0);
        DEBUG_EXPECT_TRUE(s.ok());
        if (s.ok()) {
            DEBUG_EXPECT_TRUE(contains_non_placeholder(s.value().input, 0));
        }
    }
    fs::remove_all(dir, ec);
}

// T2：训练侧按 video_id + frame_index 解码真实帧。
// 用 cv::VideoWriter 合成一个 3 帧小视频（每帧纯色，彼此不同），构造含 videos[] 与
// 多条帧条目的最小 DSWY，断言帧条目像素不等于占位噪声，且不同 frame_index 产出不同画面。
DEBUG_TEST(dswy_dataset, video_frame_decodes_real_pixels) {
#ifdef USE_OPENCV
    const fs::path dir = fs::temp_directory_path() / "t2_video_frame_decode";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path video = dir / "clip.avi";

    // 合成 3 帧纯色视频：BGR 分别为 (30,60,90)、(120,150,180)、(210,240,10)
    const int colors[3][3] = {
        {30, 60, 90}, {120, 150, 180}, {210, 240, 10}
    };
    cv::VideoWriter writer(video.string(), cv::VideoWriter::fourcc('M', 'J', 'P', 'G'),
                           10.0, cv::Size(64, 48), true);
    DEBUG_EXPECT_TRUE(writer.isOpened());
    if (writer.isOpened()) {
        for (int i = 0; i < 3; ++i) {
            cv::Mat frame(48, 64, CV_8UC3, cv::Scalar(colors[i][0], colors[i][1], colors[i][2]));
            writer.write(frame);
        }
        writer.release();
    }
    DEBUG_EXPECT_TRUE(fs::exists(video));

    const std::string dswy = R"({
      "info": { "protocol": "DSWY_data_json", "protocol_version": "1.0", "task": "detect" },
      "categories": [ { "id": 1, "name": "obj" } ],
      "videos": [ { "id": 7, "file_name": "clip.avi", "width": 64, "height": 48,
                    "fps": 10.0, "frame_count": 3, "split": "train" } ],
      "images": [
        { "id": 1, "file_name": "clip.avi", "width": 64, "height": 48,
          "split": "train", "video_id": 7, "frame_index": 0 },
        { "id": 2, "file_name": "clip.avi", "width": 64, "height": 48,
          "split": "train", "video_id": 7, "frame_index": 1 },
        { "id": 3, "file_name": "clip.avi", "width": 64, "height": 48,
          "split": "train", "video_id": 7, "frame_index": 2 }
      ],
      "annotations": [
        { "id": 1, "image_id": 1, "category_id": 1, "bbox": [10, 10, 20, 20], "iscrowd": 0 },
        { "id": 2, "image_id": 2, "category_id": 1, "bbox": [10, 10, 20, 20], "iscrowd": 0 },
        { "id": 3, "image_id": 3, "category_id": 1, "bbox": [10, 10, 20, 20], "iscrowd": 0 }
      ]
    })";
    const fs::path json_path = dir / "video.dswy.json";
    write_text(json_path, dswy);

    auto res = data::DswyDataset::load_file(json_path, dir, 32, 8);
    DEBUG_EXPECT_TRUE(res.ok());
    if (!res.ok()) {
        fs::remove_all(dir, ec);
        return;
    }
    auto ds = std::move(res.value());
    DEBUG_EXPECT_EQ(ds.size(), static_cast<size_t>(3));

    auto s0 = ds.get(0);
    auto s1 = ds.get(1);
    auto s2 = ds.get(2);
    DEBUG_EXPECT_TRUE(s0.ok());
    DEBUG_EXPECT_TRUE(s1.ok());
    DEBUG_EXPECT_TRUE(s2.ok());
    if (!s0.ok() || !s1.ok() || !s2.ok()) {
        fs::remove_all(dir, ec);
        return;
    }
    const auto& p0 = s0.value().input.data();
    const auto& p1 = s1.value().input.data();
    const auto& p2 = s2.value().input.data();

    // 取三行内部像素（R 通道，NCHW 布局 c=0；画布 32x32，pad_y=4，
    // 行 10/16/22 均落在真实图像区内，避开灰色 padding）。
    const size_t row10 = 10u * 32u + 16u;
    const size_t row16 = 16u * 32u + 16u;
    const size_t row22 = 22u * 32u + 16u;
    const size_t center = row16;

    // C5：多帧不同 frame_index 产出不同画面
    DEBUG_EXPECT_TRUE(p0[center] != p1[center]);
    DEBUG_EXPECT_TRUE(p1[center] != p2[center]);
    DEBUG_EXPECT_TRUE(p0[center] != p2[center]);

    // 帧条目不得等于占位噪声：合成帧为纯色，同一图像区内三行像素应近似一致；
    // 占位噪声沿 th 方向每行递增 7 级（跨度约 0.16），纯色帧即使经有损压缩
    // 也远小于该跨度。用三行极差区分真实帧与占位噪声。
    const float* frames[3] = {p0, p1, p2};
    for (int i = 0; i < 3; ++i) {
        const float a = frames[i][row10];
        const float b = frames[i][row16];
        const float c = frames[i][row22];
        const float spread = std::max({a, b, c}) - std::min({a, b, c});
        DEBUG_EXPECT_LT(spread, 0.12f);
    }

    fs::remove_all(dir, ec);
#else
    // 无 OpenCV 时解码分支不可用，本用例不适用（数据集走占位噪声，不构成失败）
#endif
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

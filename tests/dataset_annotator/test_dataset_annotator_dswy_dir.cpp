/// @file test_dataset_annotator_dswy_dir.cpp
/// @brief 数据集标注工具：DSWY 完整目录导出 / 从头标注首次保存 / 原地保存结构保真
///
/// 覆盖：DSWY 导出器产出 annotations/instances.json（info.protocol=DSWY_data_json、文件名固定）
/// + images/（复制图片）；从头标注首次保存产出完整目录；打开已有数据集原地保存结构保真
/// （legacy 写 legacy、DSWY 写 DSWY、不新建文件、不翻转 v）。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include "annotation.h"
#include "dataset_io.h"
#include "export.h"
#include "paths.h"

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

namespace {

namespace fs = std::filesystem;

std::string u8(const fs::path& p) {
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path to_path(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

fs::path unique_dir(const std::string& tag) {
    static int counter = 0;
    fs::path base = fs::temp_directory_path() / "mylib_dswy_dir_test";
    fs::path dir = base / (tag + "_" + std::to_string(++counter));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

void write_text(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out.write(text.data(), (std::streamsize)text.size());
}

std::string read_text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// 构造带一张图片与一个框的项目；图片落 image_dir 下，供导出复制。
anno::project make_project(const fs::path& image_dir) {
    anno::project p;
    p.name = "目录测试集";
    p.image_dir = u8(image_dir);
    p.add_label("face");
    fs::path img = image_dir / "a.jpg";
    write_text(img, "dummy_jpeg_bytes");
    anno::image_record rec;
    rec.file = "a.jpg";
    rec.width = 100;
    rec.height = 80;
    anno::bbox b;
    b.label_id = 0;
    b.x = 10;
    b.y = 20;
    b.w = 30;
    b.h = 40;
    rec.boxes.push_back(b);
    p.images.push_back(rec);
    return p;
}

const char* kLegacyCoco = R"({
  "info": { "task": "detect", "description": "face legacy" },
  "categories": [ { "id": 1, "name": "face" } ],
  "images": [ { "id": 1, "file_name": "a.jpg", "width": 100, "height": 80 } ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [10,20,30,40],
      "area": 1200, "iscrowd": 0 }
  ]
})";

const char* kDswyCoco = R"({
  "info": { "protocol": "DSWY_data_json", "protocol_version": "1.0",
            "task": "detect+pose", "description": "dswy dataset" },
  "categories": [ { "id": 1, "name": "face", "keypoints": ["stem_base"] } ],
  "images": [ { "id": 1, "file_name": "a.jpg", "width": 100, "height": 80 } ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [10,20,30,40],
      "area": 1200, "iscrowd": 0, "keypoints": [50,60,2], "num_keypoints": 1 }
  ]
})";

} // namespace

// DSWY 导出器产出完整目录：images/ 复制图片、annotations/instances.json 带 protocol，
// 文件名固定 instances.json（不出现 名称.dswy.json）。
DEBUG_TEST(dataset_annotator_dswy_dir, exporter_produces_full_directory) {
    fs::path dir = unique_dir("export");
    fs::path image_dir = dir / "src_images";
    fs::create_directories(image_dir);
    anno::project p = make_project(image_dir);
    p.source_v_accurate = 2;

    anno::exp::register_builtin_exporters();
    auto* e = anno::exp::registry::get().find("dswy");
    DEBUG_EXPECT_TRUE(e != nullptr);
    if (!e) return;
    DEBUG_EXPECT_TRUE(e->target_is_directory());
    DEBUG_EXPECT_TRUE(contains(e->name(), "DSWY"));

    fs::path out = dir / "exported";
    std::string err;
    bool ok = e->export_to(p, u8(out), &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;

    // 完整目录结构
    DEBUG_EXPECT_TRUE(fs::is_directory(out / "images"));
    DEBUG_EXPECT_TRUE(fs::exists(out / "images" / "a.jpg"));
    DEBUG_EXPECT_TRUE(fs::exists(out / "annotations" / "instances.json"));
    // 文件名固定 instances.json，未产出单文件形态
    DEBUG_EXPECT_FALSE(fs::exists(out / "annotations" / "dataset.dswy.json"));
    DEBUG_EXPECT_FALSE(fs::exists(out / to_path("目录测试集.dswy.json")));

    std::string text = read_text(out / "annotations" / "instances.json");
    DEBUG_EXPECT_TRUE(contains(text, "\"protocol\":\"DSWY_data_json\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"protocol_version\":\"1.0\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"a.jpg\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"split\":\"train\""));
}

// 从头标注首次保存产出完整目录：复用 save_full_directory（app 的目录选择后走同一实现），
// 回填 source_path 指向目录内 instances.json；该文件带 protocol 且图片已复制。
DEBUG_TEST(dataset_annotator_dswy_dir, from_scratch_save_full_directory) {
    fs::path dir = unique_dir("from_scratch");
    fs::path image_dir = dir / "src_images";
    fs::create_directories(image_dir);
    anno::project p = make_project(image_dir);
    p.source_is_legacy = false;
    p.source_v_accurate = 2;
    p.kpt_v_invert = true;

    fs::path root = dir / "saved";
    std::string err;
    bool ok = anno::dsio::save_full_directory(p, u8(root), &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;

    fs::path instances = root / "annotations" / "instances.json";
    DEBUG_EXPECT_TRUE(fs::exists(instances));
    DEBUG_EXPECT_TRUE(fs::exists(root / "images" / "a.jpg"));
    std::string text = read_text(instances);
    DEBUG_EXPECT_TRUE(contains(text, "\"protocol\":\"DSWY_data_json\""));

    // 回填的 source_path 指向目录内 instances.json（后续原地写回同一文件）
    anno::project p2 = p;
    p2.source_path = u8(instances);
    DEBUG_EXPECT_STREQ(p2.save_target().c_str(), u8(instances).c_str());
    p2.images[0].boxes[0].x = 55;
    DEBUG_EXPECT_TRUE(anno::dsio::save_in_place(p2, &err));
    DEBUG_EXPECT_TRUE(contains(read_text(instances), "55"));
    DEBUG_EXPECT_FALSE(fs::exists(root / "annotations" / "saved.dswy.json"));
}

// 打开已有数据集原地保存结构保真不回归：legacy 写 legacy，DSWY 写 DSWY，
// 不新建文件、不翻转 v、不改名。
DEBUG_TEST(dataset_annotator_dswy_dir, inplace_preserves_structure) {
    // legacy：写回原 instances.json，无 protocol，v 按源口径 1/2
    {
        fs::path dir = unique_dir("inplace_legacy");
        fs::path src = dir / "instances.json";
        write_text(src, kLegacyCoco);
        anno::project p;
        p.name = "L";
        p.add_label("face");
        p.source_path = u8(src);
        p.source_is_legacy = true;
        p.source_v_accurate = 1;
        anno::image_record rec;
        rec.file = "a.jpg";
        rec.width = 100;
        rec.height = 80;
        anno::bbox b;
        b.label_id = 0;
        b.x = 11;
        b.y = 22;
        b.w = 30;
        b.h = 40;
        rec.boxes.push_back(b);
        p.images.push_back(rec);

        std::string err;
        DEBUG_EXPECT_TRUE(anno::dsio::save_in_place(p, &err));
        std::string text = read_text(src);
        DEBUG_EXPECT_FALSE(contains(text, "\"protocol\""));
        DEBUG_EXPECT_TRUE(contains(text, "\"accurate\":1"));
        DEBUG_EXPECT_TRUE(contains(text, "\"occluded\":2"));
        DEBUG_EXPECT_TRUE(contains(text, "11"));
        DEBUG_EXPECT_FALSE(fs::exists(dir / "instances.dswy.json"));
    }
    // DSWY：写回原文件，带 protocol，v=2 按源口径
    {
        fs::path dir = unique_dir("inplace_dswy");
        fs::path src = dir / "dataset.dswy.json";
        write_text(src, kDswyCoco);
        anno::project p;
        p.name = "D";
        p.add_label("face");
        p.source_path = u8(src);
        p.source_is_legacy = false;
        p.source_v_accurate = 2;
        anno::image_record rec;
        rec.file = "a.jpg";
        rec.width = 100;
        rec.height = 80;
        anno::bbox b;
        b.label_id = 0;
        b.x = 33;
        b.y = 44;
        b.w = 30;
        b.h = 40;
        rec.boxes.push_back(b);
        p.images.push_back(rec);

        std::string err;
        DEBUG_EXPECT_TRUE(anno::dsio::save_in_place(p, &err));
        std::string text = read_text(src);
        DEBUG_EXPECT_TRUE(contains(text, "\"protocol\":\"DSWY_data_json\""));
        DEBUG_EXPECT_TRUE(contains(text, "\"accurate\":2"));
        DEBUG_EXPECT_TRUE(contains(text, "\"occluded\":1"));
        DEBUG_EXPECT_TRUE(contains(text, "33"));
        DEBUG_EXPECT_FALSE(fs::exists(dir / "instances.json"));
    }
}

// 源码不变量：app 的从头保存分支必须走 save_full_directory，且旧单文件默认名不再出现。
DEBUG_TEST(dataset_annotator_dswy_dir, app_uses_full_directory_for_first_save) {
    std::string source = std::string(SOURCE_DIR) + "/examples/数据集标注/src/app.cpp";
    std::string app_src = read_text(to_path(source));
    DEBUG_EXPECT_TRUE(contains(app_src, "save_full_directory"));
    DEBUG_EXPECT_TRUE(contains(app_src, "select_folder"));
    DEBUG_EXPECT_FALSE(contains(app_src, "\".dswy.json\""));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

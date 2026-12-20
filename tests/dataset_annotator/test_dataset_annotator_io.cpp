/// @file test_dataset_annotator_io.cpp
/// @brief 数据集标注工具原地保存与 DSWY 写盘单元测试
///
/// 覆盖：打开 A 保存写回 A（不再写 res/temp）、legacy 结构保真、
/// DSWY 结构保真、新建首次定路径后原地、face-dataset2 detect 集可打开、
/// 视频 videos[] 与帧即图片字段落地。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#include "annotation.h"
#include "dataset_io.h"
#include "import.h"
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
    fs::path base = fs::temp_directory_path() / "mylib_dataset_annotator_test";
    fs::path dir = base / (tag + "_" + std::to_string(++counter));
    std::error_code ec;
    // 每个进程从 counter=0 起算，目录名跨运行会复用；先清空避免上一轮遗留文件干扰断言。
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

anno::project make_project() {
    anno::project p;
    p.name = "测试集";
    p.add_label("face");
    anno::image_record img;
    img.file = "a.jpg";
    img.width = 100;
    img.height = 80;
    anno::bbox b;
    b.label_id = 0;
    b.x = 10;
    b.y = 20;
    b.w = 30;
    b.h = 40;
    img.boxes.push_back(b);
    p.images.push_back(img);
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

// 打开 A 保存写回 A：写回同一个 instances.json，文件名/扩展名不变，
// 不新建 .dswy.json 文件，也不产生 res/temp 工作文件。
DEBUG_TEST(dataset_annotator_io, open_a_save_back_to_a) {
    fs::path dir = unique_dir("open_a");
    fs::path src = dir / "instances.json";
    write_text(src, kLegacyCoco);

    anno::project p = make_project();
    // 模拟 open_dataset_file / import_from：源路径就是被打开的 instances.json 本身。
    p.source_path = u8(src);
    p.source_is_legacy = true;
    p.source_v_accurate = 1;
    p.images[0].boxes[0].x = 99;

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;

    // 写回的是被打开的那一个 instances.json，文件名与扩展名不变。
    DEBUG_EXPECT_TRUE(fs::exists(src));
    std::string text = read_text(src);
    DEBUG_EXPECT_TRUE(contains(text, "99"));
    // legacy 结构保真：无 protocol、v 按源口径写回。
    DEBUG_EXPECT_FALSE(contains(text, "\"protocol\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"accurate\":1"));
    DEBUG_EXPECT_TRUE(contains(text, "\"occluded\":2"));

    // 无新增 .dswy.json / .dswy 文件，目录内只有原 instances.json。
    DEBUG_EXPECT_FALSE(fs::exists(dir / "instances.dswy.json"));
    DEBUG_EXPECT_FALSE(fs::exists(dir / "instances.dswy"));
    int file_count = 0;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file()) ++file_count;
    }
    DEBUG_EXPECT_TRUE(file_count == 1);
    DEBUG_EXPECT_FALSE(fs::exists(dir / "res"));
    DEBUG_EXPECT_FALSE(fs::exists(dir / "temp"));
}

// legacy 结构保真：写出无 protocol、v 不翻转（魔改文件2 准确=2/遮挡=1 原样写回）。
DEBUG_TEST(dataset_annotator_io, legacy_structure_fidelity) {
    fs::path dir = unique_dir("legacy");
    fs::path target = dir / "instances.dswy.json";

    anno::project p = make_project();
    anno::keypoint kp;
    kp.id = 1;
    kp.x = 55.5;
    kp.y = 66.5;
    kp.kind = anno::point_kind::accurate;
    kp.role = anno::point_role::attached;
    p.images[0].boxes[0].points.push_back(kp);
    p.source_path = u8(target);
    p.source_is_legacy = true;
    p.source_v_accurate = 2;   // 魔改文件2 口径：准确=2

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(target);
    DEBUG_EXPECT_FALSE(contains(text, "\"protocol\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"accurate\":2"));
    DEBUG_EXPECT_TRUE(contains(text, "\"occluded\":1"));
    // 写回键点槽 v=2（准确），未被强制翻转为 1
    DEBUG_EXPECT_TRUE(contains(text, "55.5"));
    DEBUG_EXPECT_TRUE(contains(text, "66.5"));
}

// DSWY 结构保真：写出 info.protocol/protocol_version。
DEBUG_TEST(dataset_annotator_io, dswy_structure_fidelity) {
    fs::path dir = unique_dir("dswy");
    fs::path target = dir / "dataset.dswy.json";

    anno::project p = make_project();
    p.source_path = u8(target);
    p.source_is_legacy = false;
    p.source_v_accurate = 2;
    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(target);
    DEBUG_EXPECT_TRUE(contains(text, "\"protocol\":\"DSWY_data_json\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"protocol_version\":\"1.0\""));
}

// 新建数据集：无源路径时 save_target 为空（UI 首次弹窗定目录）。
// 新口径（用户增补裁定）：首次保存产出完整目录 annotations/instances.json + images/，
// 不再写单文件 名称.dswy.json；完整目录构造由 dsio::save_full_directory 承担，
// 本用例仍钉住」定路径后 source_path 指向 instances.json、save_target 非空、原地写回同一路径」。
DEBUG_TEST(dataset_annotator_io, new_dataset_first_path_then_inplace) {
    anno::project p = make_project();
    DEBUG_EXPECT_TRUE(p.source_path.empty());
    DEBUG_EXPECT_TRUE(p.save_target().empty());

    fs::path dir = unique_dir("new_dataset");
    fs::path target = dir / "annotations" / "instances.json";
    p.source_path = u8(target);
    p.source_is_legacy = false;
    p.source_v_accurate = 2;
    DEBUG_EXPECT_STREQ(p.save_target().c_str(), u8(target).c_str());

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    DEBUG_EXPECT_TRUE(fs::exists(target));
    std::string text = read_text(target);
    DEBUG_EXPECT_TRUE(contains(text, "\"protocol\":\"DSWY_data_json\""));
    DEBUG_EXPECT_FALSE(fs::exists(anno::paths::to_fs(p.working_file())));
    // 旧口径单文件不再产生
    DEBUG_EXPECT_FALSE(fs::exists(dir / "new.dswy.json"));
}

// face-dataset2 detect 集按现状 can_import 失败，现可打开（A2 legacy）。
DEBUG_TEST(dataset_annotator_io, face_dataset2_detect_can_open) {
    fs::path src = to_path(std::string(SOURCE_DIR)) /
        "examples/model/res/datasets/face-dataset2/annotations/instances.json";
    bool exists = fs::exists(src);
    DEBUG_EXPECT_TRUE(exists);
    if (!exists) return;

    anno::imp::register_builtin_importers();
    auto* imp = anno::imp::registry::get().sniff(u8(src));
    DEBUG_EXPECT_TRUE(imp != nullptr);
    if (!imp) return;
    anno::project p;
    std::string err;
    bool ok = imp->import_from(u8(src), p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    DEBUG_EXPECT_TRUE(p.source_is_legacy);
    DEBUG_EXPECT_STREQ(p.source_path.c_str(), u8(src).c_str());
    DEBUG_EXPECT_TRUE(p.images.size() > 0u);
}

// 视频 videos[] 登记与帧即图片字段落地（DSWY 写回含 videos 与 video_id/frame_index）。
DEBUG_TEST(dataset_annotator_io, videos_and_frame_fields) {
    fs::path dir = unique_dir("videos");
    fs::path target = dir / "video.dswy.json";

    anno::project p = make_project();
    p.source_path = u8(target);
    p.source_is_legacy = false;
    p.source_v_accurate = 2;
    anno::video_record v;
    v.id = 1;
    v.file = "clips/a.mp4";
    v.width = 1920;
    v.height = 1080;
    v.fps = 30.0;
    v.frame_count = 100;
    p.videos.push_back(v);
    p.images[0].is_frame = true;
    p.images[0].video_id = 1;
    p.images[0].frame_index = 5;
    p.images[0].file = "clips/a.mp4";

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(target);
    DEBUG_EXPECT_TRUE(contains(text, "\"videos\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"clips/a.mp4\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"frame_index\":5"));
    DEBUG_EXPECT_TRUE(contains(text, "\"video_id\":1"));
}

// 裁定 A：改名仅指协议/称呼命名，落盘文件名不变；对外名与源路径恒等。
DEBUG_TEST(dataset_annotator_io, external_name_rule) {
    std::string legacy = anno::dsio::external_name_for("D:/x/instances.json", true);
    DEBUG_EXPECT_STREQ(legacy.c_str(), "D:/x/instances.json");
    std::string dswy = anno::dsio::external_name_for("D:/x/data.dswy.json", false);
    DEBUG_EXPECT_STREQ(dswy.c_str(), "D:/x/data.dswy.json");
    std::string dswy2 = anno::dsio::external_name_for("D:/x/data.dswy", false);
    DEBUG_EXPECT_STREQ(dswy2.c_str(), "D:/x/data.dswy");
    // 空源路径仍为空，恒等规则对新增数据集的首次定路径无副作用。
    std::string empty = anno::dsio::external_name_for("", true);
    DEBUG_EXPECT_STREQ(empty.c_str(), "");
}

// 平铺口径写回：file_name 不再注入 train/ 前缀（历史 ndjson 转义遗留 bug），
// 写回 im.file 本身，与磁盘 images/ 平铺文件一致。
DEBUG_TEST(dataset_annotator_io, file_name_flat_no_prefix) {
    fs::path dir = unique_dir("flat");
    fs::path target = dir / "instances.json";

    anno::project p = make_project();
    p.images[0].file = "img (220).jpg";
    p.source_path = u8(target);
    p.source_is_legacy = true;
    p.source_v_accurate = 1;

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(target);
    // file_name 为平铺 basename 本身，不带任何子目录前缀
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"img (220).jpg\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"train/") == false);
    DEBUG_EXPECT_TRUE(contains(text, "train/img") == false);
}

// split 写真实值：源 images[].split 保留并原样写回；缺失时回退 train 缺省口径。
DEBUG_TEST(dataset_annotator_io, split_real_value) {
    fs::path dir = unique_dir("split_real");
    fs::path src = dir / "instances.json";
    // 源文件带 val split（含子目录前缀 file_name，验证导入期 basename 定位与 split 保留）
    write_text(src, R"({
      "info": { "task": "detect" },
      "categories": [ { "id": 1, "name": "face" } ],
      "images": [ { "id": 1, "file_name": "val/b.jpg", "width": 100, "height": 80,
                    "split": "val" } ],
      "annotations": []
    })");

    anno::imp::register_builtin_importers();
    auto* imp = anno::imp::registry::get().sniff(u8(src));
    DEBUG_EXPECT_TRUE(imp != nullptr);
    if (!imp) return;
    anno::project p;
    std::string err;
    bool ok = imp->import_from(u8(src), p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    // 导入侧：split 真实保留，file 定位为 basename（磁盘上并无 images/val/ 子目录）
    DEBUG_EXPECT_STREQ(p.images[0].split.c_str(), "val");
    DEBUG_EXPECT_STREQ(p.images[0].file.c_str(), "b.jpg");

    // 原地写回：split 写真实值 val，file_name 平铺
    ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(src);
    DEBUG_EXPECT_TRUE(contains(text, "\"split\":\"val\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"split\":\"train\"") == false);
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"b.jpg\""));
}

// 帧条目语义保持：帧条目 file_name = 所属视频 file_name（协议 §5.4），
// video_id/frame_index 成对写出，不受平铺口径改动影响。
DEBUG_TEST(dataset_annotator_io, frame_entry_file_name_semantics_kept) {
    fs::path dir = unique_dir("frame_semantics");
    fs::path target = dir / "video.dswy.json";

    anno::project p = make_project();
    p.source_path = u8(target);
    p.source_is_legacy = false;
    p.source_v_accurate = 2;
    anno::video_record v;
    v.id = 1;
    v.file = "clips/weed_01.mp4";
    v.width = 1920;
    v.height = 1080;
    v.fps = 30.0;
    v.frame_count = 900;
    v.split = "train";
    p.videos.push_back(v);
    p.images[0].is_frame = true;
    p.images[0].video_id = 1;
    p.images[0].frame_index = 125;
    p.images[0].file = "clips/weed_01.mp4";

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(target);
    // 帧条目 file_name 仍为视频 file_name（协议语义），images 与 videos 双处一致
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"clips/weed_01.mp4\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"frame_index\":125"));
    DEBUG_EXPECT_TRUE(contains(text, "\"video_id\":1"));
    DEBUG_EXPECT_TRUE(contains(text, "\"split\":\"train\""));
}


int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

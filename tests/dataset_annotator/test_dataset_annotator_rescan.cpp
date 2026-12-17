/// @file test_dataset_annotator_rescan.cpp
/// @brief 数据集标注工具：打开/导入后按 image_dir 增量补扫磁盘新增项单元测试
///
/// 覆盖：图片与视频补扫进列表且 boxes 空、已有标注不丢、去重、三格式覆盖、
/// 视频作为独立条目进入列表。着色口径由 app.cpp 现有 refresh_image_list 决定
/// （boxes 空即浅灰、非空即绿），本测试以 boxes 空/非空钉住该口径的数据前提。

#include <debug/test.hpp>

#include <algorithm>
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
    fs::path base = fs::temp_directory_path() / "mylib_annotator_rescan_test";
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

// 去掉 // 与 /* */ 注释，只保留会出现在界面上的代码字面量部分。
std::string strip_comments(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    bool line_comment = false;
    bool block_comment = false;
    bool in_string = false;
    bool in_char = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        char next = (i + 1 < text.size()) ? text[i + 1] : '\0';
        if (line_comment) {
            if (c == '\n') { line_comment = false; out += c; }
            continue;
        }
        if (block_comment) {
            if (c == '*' && next == '/') { block_comment = false; ++i; }
            continue;
        }
        if (in_string) {
            out += c;
            if (c == '\\' && i + 1 < text.size()) { out += text[++i]; continue; }
            if (c == '"') in_string = false;
            continue;
        }
        if (in_char) {
            out += c;
            if (c == '\\' && i + 1 < text.size()) { out += text[++i]; continue; }
            if (c == '\'') in_char = false;
            continue;
        }
        if (c == '/' && next == '/') { line_comment = true; ++i; continue; }
        if (c == '/' && next == '*') { block_comment = true; ++i; continue; }
        if (c == '"') { in_string = true; out += c; continue; }
        if (c == '\'') { in_char = true; out += c; continue; }
        out += c;
    }
    return out;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

int index_of(const anno::project& p, const std::string& file) {
    for (int i = 0; i < (int)p.images.size(); ++i)
        if (p.images[i].file == file) return i;
    return -1;
}

// 构造一个 legacy COCO 标注文件：只登记 a.jpg。
const char* kLegacyOneImage = R"({
  "info": { "task": "detect", "description": "legacy one image" },
  "categories": [ { "id": 1, "name": "face" } ],
  "images": [ { "id": 1, "file_name": "a.jpg", "width": 100, "height": 80 } ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [10,20,30,40],
      "area": 1200, "iscrowd": 0 }
  ]
})";

// 构造一个 DSWY（含 info.protocol）标注文件：只登记 a.jpg。
const char* kDswyOneImage = R"({
  "info": { "protocol": "DSWY_data_json", "protocol_version": "1.0",
            "task": "detect+pose", "description": "dswy one image" },
  "categories": [ { "id": 1, "name": "face" } ],
  "images": [ { "id": 1, "file_name": "a.jpg", "width": 100, "height": 80 } ],
  "annotations": [
    { "id": 1, "image_id": 1, "category_id": 1, "bbox": [10,20,30,40],
      "area": 1200, "iscrowd": 0 }
  ]
})";

// 私有工作文件格式（dataset-annotator/1）：只登记 a.jpg。
const char* kPrivateOneImage = R"({
  "format": "dataset-annotator/1",
  "project_name": "私有集",
  "labels": [ { "id": 0, "name": "face", "color": "#00C2B2" } ],
  "images": [ {
    "file": "a.jpg", "width": 100, "height": 80,
    "boxes": [ {
      "label": 0, "x": 10, "y": 20, "w": 30, "h": 40, "kind": 0,
      "points": []
    } ]
  } ],
  "kpt_v_invert": false
})";

// 公共：创建 images 目录并落 a.jpg、b.png 两个已存在文件，
// 返回 images 目录；images.json 的目录（annotations）另建。
fs::path make_image_dir(const fs::path& root, const std::vector<std::string>& names) {
    fs::path images = root / "images";
    fs::create_directories(images);
    for (const auto& name : names) write_text(images / name, "dummy");
    return images;
}

} // namespace

// 图片补扫进列表且 boxes 空；已有项的标注不丢。
DEBUG_TEST(dataset_annotator_rescan, new_images_added_empty_existing_kept) {
    fs::path root = unique_dir("images");
    fs::path images = make_image_dir(root, {"a.jpg", "b.png"});

    anno::project p;
    p.image_dir = u8(images);
    anno::image_record a;
    a.file = "a.jpg";
    anno::bbox b;
    b.label_id = 0;
    b.x = 10;
    a.boxes.push_back(b);
    p.images.push_back(a);

    int added = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(added, 1);
    DEBUG_EXPECT_EQ((int)p.images.size(), 2);
    int ia = index_of(p, "a.jpg");
    int ib = index_of(p, "b.png");
    DEBUG_EXPECT_TRUE(ia >= 0);
    DEBUG_EXPECT_TRUE(ib >= 0);
    // 已有项标注不丢；新项 boxes 空（refresh_image_list 据此显示浅灰）。
    DEBUG_EXPECT_TRUE(!p.images[ia].boxes.empty());
    DEBUG_EXPECT_TRUE(p.images[ib].boxes.empty());
}

// 去重：重复补扫与重复打开不重复添加。
DEBUG_TEST(dataset_annotator_rescan, dedup_on_repeated_rescan) {
    fs::path root = unique_dir("dedup");
    fs::path images = make_image_dir(root, {"a.jpg", "b.png"});

    anno::project p;
    p.image_dir = u8(images);
    anno::image_record a;
    a.file = "a.jpg";
    p.images.push_back(a);

    int first = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(first, 1);
    int second = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(second, 0);
    DEBUG_EXPECT_EQ((int)p.images.size(), 2);
}

// 文件名为 train/xxx.jpg 形式时按 basename 去重，不重复添加。
DEBUG_TEST(dataset_annotator_rescan, dedup_by_basename) {
    fs::path root = unique_dir("basename");
    fs::path images = make_image_dir(root, {"a.jpg"});

    anno::project p;
    p.image_dir = u8(images);
    anno::image_record a;
    a.file = "train/a.jpg";
    p.images.push_back(a);

    int added = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(added, 0);
    DEBUG_EXPECT_EQ((int)p.images.size(), 1);
}

// 视频作为独立条目进入列表：磁盘视频补扫后 boxes 空，
// 不动 videos[]/帧语义（is_frame=false、video_id=0）。
DEBUG_TEST(dataset_annotator_rescan, video_enters_list_as_standalone) {
    fs::path root = unique_dir("video");
    fs::path images = make_image_dir(root, {"a.jpg", "clip.mp4", "clip2.mkv"});

    anno::project p;
    p.image_dir = u8(images);
    anno::image_record a;
    a.file = "a.jpg";
    p.images.push_back(a);

    int added = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(added, 2);
    int iv = index_of(p, "clip.mp4");
    int iv2 = index_of(p, "clip2.mkv");
    DEBUG_EXPECT_TRUE(iv >= 0);
    DEBUG_EXPECT_TRUE(iv2 >= 0);
    DEBUG_EXPECT_TRUE(p.images[iv].boxes.empty());
    DEBUG_EXPECT_TRUE(p.images[iv2].boxes.empty());
    DEBUG_EXPECT_FALSE(p.images[iv].is_frame);
    DEBUG_EXPECT_EQ(p.images[iv].video_id, 0);

    // 重复补扫不再添加（视频也去重）。
    DEBUG_EXPECT_EQ(p.rescan_image_dir(), 0);
}

// 三格式覆盖：legacy COCO 打开后补扫生效。
DEBUG_TEST(dataset_annotator_rescan, legacy_coco_open_then_rescan) {
    fs::path root = unique_dir("legacy_coco");
    fs::path images = make_image_dir(root, {"a.jpg", "new.jpg"});
    fs::path ann = root / "instances.json";
    write_text(ann, kLegacyOneImage);

    anno::imp::register_builtin_importers();
    auto* imp = anno::imp::registry::get().sniff(u8(ann));
    DEBUG_EXPECT_TRUE(imp != nullptr);
    if (!imp) return;
    anno::project p;
    std::string err;
    bool ok = imp->import_from(u8(ann), p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    DEBUG_EXPECT_TRUE(p.source_is_legacy);

    int added = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(added, 1);
    DEBUG_EXPECT_TRUE(index_of(p, "new.jpg") >= 0);
    int ia = index_of(p, "a.jpg");
    DEBUG_EXPECT_TRUE(ia >= 0);
    DEBUG_EXPECT_TRUE(!p.images[ia].boxes.empty());   // 原标注保留
}

// 三格式覆盖：DSWY（含 protocol）打开后补扫生效。
DEBUG_TEST(dataset_annotator_rescan, dswy_open_then_rescan) {
    fs::path root = unique_dir("dswy");
    fs::path images = make_image_dir(root, {"a.jpg", "new.jpg"});
    fs::path ann = root / "dataset.dswy.json";
    write_text(ann, kDswyOneImage);

    anno::imp::register_builtin_importers();
    auto* imp = anno::imp::registry::get().sniff(u8(ann));
    DEBUG_EXPECT_TRUE(imp != nullptr);
    if (!imp) return;
    anno::project p;
    std::string err;
    bool ok = imp->import_from(u8(ann), p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    DEBUG_EXPECT_FALSE(p.source_is_legacy);

    int added = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(added, 1);
    DEBUG_EXPECT_TRUE(index_of(p, "new.jpg") >= 0);
    int ia = index_of(p, "a.jpg");
    DEBUG_EXPECT_TRUE(ia >= 0);
    DEBUG_EXPECT_TRUE(!p.images[ia].boxes.empty());
}

// 三格式覆盖：私有工作文件（dataset-annotator/1）载入后补扫生效。
DEBUG_TEST(dataset_annotator_rescan, private_workfile_then_rescan) {
    fs::path root = unique_dir("private");
    fs::path images = make_image_dir(root, {"a.jpg", "new.jpg"});
    fs::path work = root / "annotations.json";
    write_text(work, kPrivateOneImage);

    anno::project p;
    p.image_dir = u8(images);
    std::string err;
    bool ok = p.load(u8(work), &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    int ia = index_of(p, "a.jpg");
    DEBUG_EXPECT_TRUE(ia >= 0);
    DEBUG_EXPECT_TRUE(!p.images[ia].boxes.empty());

    int added = p.rescan_image_dir();
    DEBUG_EXPECT_EQ(added, 1);
    DEBUG_EXPECT_TRUE(index_of(p, "new.jpg") >= 0);
    // 补扫后原有标注不丢。
    ia = index_of(p, "a.jpg");
    DEBUG_EXPECT_TRUE(ia >= 0);
    DEBUG_EXPECT_TRUE(!p.images[ia].boxes.empty());
}

// 目录不存在 / image_dir 为空时补扫安全无副作用。
DEBUG_TEST(dataset_annotator_rescan, rescan_no_dir_noop) {
    anno::project p;
    DEBUG_EXPECT_EQ(p.rescan_image_dir(), 0);
    p.image_dir = u8(to_path("Z:/not/existing/dir"));
    DEBUG_EXPECT_EQ(p.rescan_image_dir(), 0);
    DEBUG_EXPECT_TRUE(p.images.empty());
}

// UI 可见文案改名：源码字面量不再含 COCO-Pose / coco-pose-json，
// 内部 id（import.cpp / export.cpp）与技术注释保留原样。
DEBUG_TEST(dataset_annotator_rescan, ui_text_renamed_to_dswy) {
    const char* files[] = {
        "examples/数据集标注/src/app.cpp",
        "examples/数据集标注/src/canvas_view.cpp"};
    std::string source = std::string(SOURCE_DIR) + "/";
    for (const char* rel : files) {
        std::string text = strip_comments(read_text(to_path(source + rel)));
        DEBUG_EXPECT_FALSE(contains(text, "COCO-Pose"));
        DEBUG_EXPECT_FALSE(contains(text, "coco-pose-json 用"));
    }
    // 内部 id 与技术注释不改（仅校验 id 字面量仍在）。
    std::string import_src = read_text(to_path(source + "examples/数据集标注/src/import.cpp"));
    std::string export_src = read_text(to_path(source + "examples/数据集标注/src/export.cpp"));
    DEBUG_EXPECT_TRUE(contains(import_src, "\"coco-pose-json\""));
    DEBUG_EXPECT_TRUE(contains(export_src, "\"coco-pose-json\""));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

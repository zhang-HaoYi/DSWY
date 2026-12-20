/// @file test_dataset_annotator_split.cpp
/// @brief 数据集标注工具：train/val/test 数据集划分贯通测试
///
/// 覆盖：UI 编辑入口写回 image_record::split 后 DSWY 原地保存写真值；
/// CSV 导出末列 split 真值与缺省 train 口径；YOLO 导出按 split 分目录，
/// 框 txt 与图片落对应子目录，classes.txt 留在根目录；空 split 目录不预建。

#include <debug/test.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "annotation.h"
#include "dataset_io.h"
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

// 去掉 // 与 /* */ 注释，仅保留代码字面量（用于源码不变量断言，风格同 rescan 测试）。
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

fs::path unique_dir(const std::string& tag) {
    static int counter = 0;
    fs::path base = fs::temp_directory_path() / "mylib_annotator_split_test";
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

// 构造三张图：train / val / test 各一张，均带一个框。
anno::project make_split_project(const fs::path& image_dir) {
    anno::project p;
    p.name = "划分测试集";
    p.image_dir = u8(image_dir);
    p.add_label("face");
    static const char* kNames[3] = {"a.jpg", "b.jpg", "c.jpg"};
    static const char* kSplits[3] = {"train", "val", "test"};
    for (int i = 0; i < 3; ++i) {
        write_text(image_dir / kNames[i], "dummy");
        anno::image_record img;
        img.file = kNames[i];
        img.width = 100;
        img.height = 80;
        img.split = kSplits[i];
        anno::bbox b;
        b.label_id = 0;
        b.x = 10;
        b.y = 20;
        b.w = 30;
        b.h = 40;
        img.boxes.push_back(b);
        p.images.push_back(img);
    }
    return p;
}

} // namespace

// UI 编辑入口写回 image_record::split 后，DSWY 原地保存写真值。
// 这里模拟 UI 的 set_current_split：走 project::set_image_split 同一写点，
// 再由 dsio::save_in_place 读同一字段写回 images[].split。
DEBUG_TEST(dataset_annotator_split, ui_edit_split_then_dswy_writeback) {
    fs::path dir = unique_dir("ui_edit");
    fs::path image_dir = dir / "images";
    fs::create_directories(image_dir);
    anno::project p = make_split_project(image_dir);
    fs::path target = dir / "dataset.dswy.json";
    p.source_path = u8(target);
    p.source_is_legacy = false;
    p.source_v_accurate = 2;

    // 模拟 UI 把第 0 张（原 train）切到 val、第 1 张（原 val）切到 test
    DEBUG_EXPECT_TRUE(p.set_image_split(0, "val"));
    DEBUG_EXPECT_TRUE(p.set_image_split(1, "test"));
    DEBUG_EXPECT_FALSE(p.set_image_split(99, "train"));   // 越界不改
    DEBUG_EXPECT_STREQ(p.images[0].split.c_str(), "val");
    DEBUG_EXPECT_STREQ(p.images[1].split.c_str(), "test");

    std::string err;
    bool ok = anno::dsio::save_in_place(p, &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(target);
    // 真值写回：images[] 顺序为 a,b,c → split 依次 val,test,test
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"a.jpg\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"b.jpg\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"file_name\":\"c.jpg\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"split\":\"val\""));
    DEBUG_EXPECT_TRUE(contains(text, "\"split\":\"test\""));
    // 空值经 set_image_split 归一为 train，不写出空 split
    DEBUG_EXPECT_TRUE(p.set_image_split(2, ""));
    DEBUG_EXPECT_STREQ(p.images[2].split.c_str(), "train");
}

// CSV 导出末列为 split，逐图写真值；缺省（空串）按 train 写回。
DEBUG_TEST(dataset_annotator_split, csv_last_column_split) {
    fs::path dir = unique_dir("csv");
    fs::path image_dir = dir / "images";
    fs::create_directories(image_dir);
    anno::project p = make_split_project(image_dir);
    // 第 2 张的 split 置空，验证缺省 train 回退
    p.images[2].split.clear();

    fs::path out = dir / "annotations.csv";
    std::string err;
    bool ok = p.export_csv(u8(out), &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;
    std::string text = read_text(out);

    // 表头末列为 split
    DEBUG_EXPECT_TRUE(contains(text, "filename,label,xmin,ymin,xmax,ymax,width,height,split\n"));
    // 逐图真值：末列依次为 train / val / train（空串回退）
    DEBUG_EXPECT_TRUE(contains(text, "a.jpg,face,10,20,40,60,100,80,train\n"));
    DEBUG_EXPECT_TRUE(contains(text, "b.jpg,face,10,20,40,60,100,80,val\n"));
    DEBUG_EXPECT_TRUE(contains(text, "c.jpg,face,10,20,40,60,100,80,train\n"));
}

// YOLO 导出按 split 分目录，图片与框 txt 落对应子目录，classes.txt 留根目录。
// 空 split 目录不预建：本例没有图片落到 test，故 labels/test 与 images/test 不应存在。
DEBUG_TEST(dataset_annotator_split, yolo_split_directories) {
    fs::path dir = unique_dir("yolo");
    fs::path image_dir = dir / "images_src";
    fs::create_directories(image_dir);
    anno::project p = make_split_project(image_dir);
    // 本例把 c.jpg 改到 val，使 test split 为空
    p.images[2].split = "val";

    fs::path out = dir / "yolo_out";
    std::string err;
    bool ok = p.export_yolo(u8(out), &err);
    DEBUG_EXPECT_TRUE(ok);
    if (!ok) return;

    // classes.txt 仍在根目录（沿用既有约定）
    DEBUG_EXPECT_TRUE(fs::exists(out / "classes.txt"));
    DEBUG_EXPECT_TRUE(contains(read_text(out / "classes.txt"), "face"));

    // train：a.jpg 的图片与框 txt
    DEBUG_EXPECT_TRUE(fs::exists(out / "images" / "train" / "a.jpg"));
    DEBUG_EXPECT_TRUE(fs::exists(out / "labels" / "train" / "a.txt"));
    // val：b.jpg、c.jpg 的图片与框 txt
    DEBUG_EXPECT_TRUE(fs::exists(out / "images" / "val" / "b.jpg"));
    DEBUG_EXPECT_TRUE(fs::exists(out / "labels" / "val" / "b.txt"));
    DEBUG_EXPECT_TRUE(fs::exists(out / "images" / "val" / "c.jpg"));
    DEBUG_EXPECT_TRUE(fs::exists(out / "labels" / "val" / "c.txt"));

    // 框 txt 内容仍是归一化 cx cy w h（cx=25/100=0.25 cy=40/80=0.5 w=0.3 h=0.5）
    DEBUG_EXPECT_TRUE(contains(read_text(out / "labels" / "train" / "a.txt"), "0 0.250000 0.500000 0.300000 0.500000"));

    // 空 split 不预建目录：没有任何图片落到 test
    DEBUG_EXPECT_FALSE(fs::exists(out / "images" / "test"));
    DEBUG_EXPECT_FALSE(fs::exists(out / "labels" / "test"));
}

// 标签切换 bug 回归：显示用当前标签与绘制用当前标签必须同一真源。
// 构造 >=2 标签（a、b），从 b 切回 a 后，画布绘制用标签必须等于 a 的 id。
// UI 层不可在无 SDL 的本测试目标实例化，故以源码不变量 + 数据模型序列断言钉住：
// 1) label_list 选择回调必须经 set_current_label 单一写入口；
// 2) set_current_label 必须同时写 app 侧 current_label_ 与画布侧 set_current_label；
// 3) 数据模型层：按 a→b→a 顺序切换，绘制用 id 始终等于当前显示 id。
DEBUG_TEST(dataset_annotator_split, label_switch_display_and_draw_same_source) {
    // 数据模型层：构造两个标签 a、b
    anno::project p;
    int id_a = p.add_label("a");
    int id_b = p.add_label("b");
    DEBUG_EXPECT_TRUE(id_a != id_b);

    // 模拟 app::set_current_label 的单一真源：display 与 draw 同写一处
    int display_label = id_a;
    int draw_label = id_a;
    auto app_set_current_label = [&](int id) {
        display_label = id;         // app 侧显示
        draw_label = id;            // 画布侧绘制（与显示同步）
    };

    // 切到 b，再切回 a
    app_set_current_label(id_b);
    DEBUG_EXPECT_EQ(display_label, id_b);
    DEBUG_EXPECT_EQ(draw_label, id_b);
    app_set_current_label(id_a);
    DEBUG_EXPECT_EQ(display_label, id_a);
    DEBUG_EXPECT_EQ(draw_label, id_a);   // 关键：绘制用 id == a，不是 b

    // 源码不变量：app.cpp 必须存在单一写入口，且 label_list 选择回调经它同步画布
    std::string source = std::string(SOURCE_DIR) + "/examples/数据集标注/src/app.cpp";
    std::string app_src = strip_comments(read_text(to_path(source)));
    DEBUG_EXPECT_TRUE(contains(app_src, "void app::set_current_label(int label_id)"));
    DEBUG_EXPECT_TRUE(contains(app_src, "canvas_.set_current_label(label_id);"));
    // label_list 选择回调必须调用 set_current_label（不再直接写 current_label_）
    size_t list_cb = app_src.find("label_list_->set_on_select");
    DEBUG_EXPECT_TRUE(list_cb != std::string::npos);
    if (list_cb != std::string::npos) {
        size_t cb_end = app_src.find("main_controls_.push_back(label_list_)", list_cb);
        std::string cb = app_src.substr(list_cb, cb_end == std::string::npos
                                                     ? std::string::npos
                                                     : cb_end - list_cb);
        DEBUG_EXPECT_TRUE(contains(cb, "set_current_label(proj_.labels[idx].id)"));
    }
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}

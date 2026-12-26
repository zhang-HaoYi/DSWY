// test_class_entries.cpp - class_name.txt 类别条目格式与调色板单元测试
//
// 覆盖：旧纯类名文件读取回归（顺序/空格/空行/CRLF/BOM/缺失/打不开、类名以 # 开头）、
// 扩展格式解析（保护类/无槽位类/未占用 slot/kpt_shape/头行/转义/异常行/错误行号）、
// 魔改模型条目含 3 槽位、序列化往返与写出样例、调色板确定性/去重/10 色基表/颜色不入文件、
// 数据集元数据 -> 条目构造（非 DSWY 纯类名、合成 DSWY、真实辣椒苗 DSWY 资产存在时）。
// 退出码：0 = 全部通过；77 = 真实辣椒苗资产缺失且其余断言全过（CTest SKIP_RETURN_CODE 77）。

#include "debug/test.hpp"

#include "AI/neural_network/data/dswy_dataset.h"
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_entries_dataset.h"
#include "AI/neural_network/models/class_palette.h"
#include "AI/neural_network/models/model_manager.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace AI::neural_network;

// 辣椒苗魔改模型条目样例：5 类、kpt_shape=[3,3]、slot {class1:1, class2:2, 其余无}，
// class 0（辣椒苗）为保护类；slot 0 未被占用（padding）。
const char* kChiliEntriesText =
    "#mylib-class-entries v1\n"
    "#kpt_shape=3,3\n"
    "辣椒苗\tprotected\n"
    "细长叶杂草\tslot=1\n"
    "针状叶杂草\tslot=2\n"
    "长圆叶\n"
    "三角页\n";

ClassEntries make_chili_entries() {
    ClassEntries e = class_entries_from_names(
        {"辣椒苗", "细长叶杂草", "针状叶杂草", "长圆叶", "三角页"});
    e.kpt_shape = {3, 3};
    e.entries[0].protected_flag = true;
    e.entries[1].keypoint_slot = 1;
    e.entries[2].keypoint_slot = 2;
    return e;
}

class fake_dataset : public data::Dataset {
public:
    explicit fake_dataset(std::vector<std::string> names) : names_(std::move(names)) {}
    size_t size() const override { return 0; }
    mylib::result<data::Sample> get(size_t) const override {
        return mylib::result<data::Sample>::failure(
            mylib::error_code::not_found, "fake dataset");
    }
    const std::vector<std::string>& class_names() const override { return names_; }

private:
    std::vector<std::string> names_;
};

class class_entries_fixture : public debug::test::test_fixture {
protected:
    fs::path root_;

    void set_up() override {
        root_ = fs::temp_directory_path() / "nn_class_entries_test";
        std::error_code ec;
        fs::remove_all(root_, ec);
        fs::create_directories(root_, ec);
    }

    void tear_down() override {
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    void write_text(const fs::path& path, const std::string& content) {
        fs::create_directories(path.parent_path());
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

    void write_model_file(const std::string& model, const std::string& content) {
        write_text(root_ / model / "class_name.txt", content);
    }
};

const char* kSyntheticDswy = R"({
  "info": {
    "protocol": "DSWY_data_json",
    "protocol_version": "1.0",
    "task": "pose",
    "kpt_shape": [3, 3],
    "keypoint_slot_by_category": {"1": null, "2": 1, "3": 2, "4": null, "5": null}
  },
  "categories": [
    {"id": 1, "name": "crop", "protected": true},
    {"id": 2, "name": "weed a", "keypoints": ["stem"]},
    {"id": 3, "name": "weed b", "keypoints": ["stem"]},
    {"id": 4, "name": "leaf c"},
    {"id": 5, "name": "leaf d"}
  ],
  "images": [
    {"id": 1, "file_name": "img.jpg", "width": 100, "height": 100, "split": "train"}
  ],
  "annotations": [
    {"id": 1, "image_id": 1, "category_id": 1, "bbox": [0, 0, 10, 10]},
    {"id": 2, "image_id": 1, "category_id": 2, "bbox": [10, 10, 10, 10]},
    {"id": 3, "image_id": 1, "category_id": 3, "bbox": [20, 20, 10, 10]},
    {"id": 4, "image_id": 1, "category_id": 4, "bbox": [30, 30, 10, 10]},
    {"id": 5, "image_id": 1, "category_id": 5, "bbox": [40, 40, 10, 10]}
  ]
})";

std::size_t count_unique(const std::vector<ClassColor>& palette) {
    std::vector<ClassColor> seen;
    for (const auto& c : palette) {
        bool dup = false;
        for (const auto& s : seen) {
            if (s == c) {
                dup = true;
                break;
            }
        }
        if (!dup) seen.push_back(c);
    }
    return seen.size();
}

#ifdef SOURCE_DIR
// 真实辣椒苗 DSWY 标注路径（仓库内资产，未入库时允许跳过）
fs::path chili_instances_path() {
    const std::string rel = std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(
            u8"/examples/model/res/datasets/辣椒苗/annotations/instances.json");
    return fs::u8path(rel);
}

bool chili_asset_available() {
    std::error_code ec;
    return fs::exists(chili_instances_path(), ec);
}
#endif

}  // namespace

// ── 旧纯类名文件读取回归 ──

DEBUG_TEST_F(class_entries_fixture, legacy_plain_file_regression) {
    write_model_file("legacy", "crop\nweed\n  padded name  \nfoo bar\n");
    ModelManager mgr(root_.string());

    auto names_r = mgr.load_class_names("legacy");
    DEBUG_ASSERT_TRUE(names_r.ok());
    const auto& names = names_r.value();
    DEBUG_EXPECT_EQ(names.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_TRUE(names[0] == "crop");
    DEBUG_EXPECT_TRUE(names[1] == "weed");
    DEBUG_EXPECT_TRUE(names[2] == "  padded name  ");
    DEBUG_EXPECT_TRUE(names[3] == "foo bar");

    // 旧格式读成完整条目：无保护、无槽位、无关键点元数据
    auto entries_r = mgr.load_class_entries("legacy");
    DEBUG_ASSERT_TRUE(entries_r.ok());
    const auto& ce = entries_r.value();
    DEBUG_EXPECT_EQ(ce.entries.size(), static_cast<size_t>(4));
    DEBUG_EXPECT_TRUE(ce.kpt_shape.empty());
    DEBUG_EXPECT_EQ(ce.keypoint_count(), 0);
    for (const auto& e : ce.entries) {
        DEBUG_EXPECT_FALSE(e.protected_flag);
        DEBUG_EXPECT_EQ(e.keypoint_slot, -1);
    }
    DEBUG_EXPECT_TRUE(ce.entries[2].name == "  padded name  ");
}

DEBUG_TEST_F(class_entries_fixture, legacy_keeps_blank_lines_and_crlf) {
    write_model_file("legacy_crlf", "crop\r\n\r\nweed \r\n");
    ModelManager mgr(root_.string());
    auto names_r = mgr.load_class_names("legacy_crlf");
    DEBUG_ASSERT_TRUE(names_r.ok());
    const auto& names = names_r.value();
    // 旧语义：空行保留为一个空类名；仅去行尾 CR，行尾空格保留
    DEBUG_EXPECT_EQ(names.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_TRUE(names[0] == "crop");
    DEBUG_EXPECT_TRUE(names[1] == "");
    DEBUG_EXPECT_TRUE(names[2] == "weed ");
}

DEBUG_TEST_F(class_entries_fixture, legacy_missing_and_unreadable) {
    ModelManager mgr(root_.string());
    auto missing_names = mgr.load_class_names("ghost");
    DEBUG_EXPECT_TRUE(missing_names.ok());
    DEBUG_EXPECT_TRUE(missing_names.value().empty());
    auto missing_entries = mgr.load_class_entries("ghost");
    DEBUG_EXPECT_TRUE(missing_entries.ok());
    DEBUG_EXPECT_TRUE(missing_entries.value().entries.empty());

#ifdef _WIN32
    // class_name.txt 是目录 -> exists 为真但打不开 -> io_error（Windows 语义）
    fs::create_directories(root_ / "bad_io" / "class_name.txt");
    auto bad = mgr.load_class_names("bad_io");
    DEBUG_EXPECT_FALSE(bad.ok());
    DEBUG_EXPECT_TRUE(bad.error() == mylib::error_code::io_error);
    DEBUG_EXPECT_TRUE(bad.message().find("Failed to open class_name.txt:") != std::string::npos);
    auto bad_entries = mgr.load_class_entries("bad_io");
    DEBUG_EXPECT_FALSE(bad_entries.ok());
    DEBUG_EXPECT_TRUE(bad_entries.error() == mylib::error_code::io_error);
#endif
}

// ── 扩展格式解析 ──

DEBUG_TEST_F(class_entries_fixture, extended_chili_sample_parse) {
    auto parsed = parse_class_entries(kChiliEntriesText);
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& ce = parsed.value();
    DEBUG_EXPECT_EQ(ce.entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(ce.entries[0].name == "辣椒苗");
    DEBUG_EXPECT_TRUE(ce.entries[1].name == "细长叶杂草");
    DEBUG_EXPECT_TRUE(ce.entries[2].name == "针状叶杂草");
    DEBUG_EXPECT_TRUE(ce.entries[3].name == "长圆叶");
    DEBUG_EXPECT_TRUE(ce.entries[4].name == "三角页");

    // 保护类与槽位：class1(辣椒苗) protected；class2 -> slot1；class3 -> slot2；其余无
    DEBUG_EXPECT_TRUE(ce.entries[0].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[0].keypoint_slot, -1);
    DEBUG_EXPECT_FALSE(ce.entries[1].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[1].keypoint_slot, 1);
    DEBUG_EXPECT_FALSE(ce.entries[2].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[2].keypoint_slot, 2);
    DEBUG_EXPECT_FALSE(ce.entries[3].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[3].keypoint_slot, -1);
    DEBUG_EXPECT_FALSE(ce.entries[4].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[4].keypoint_slot, -1);

    // 关键点元数据：kpt_shape=[3,3] -> K=3，slot0 未被占用（padding）
    DEBUG_EXPECT_EQ(ce.kpt_shape.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(ce.kpt_shape[0], 3);
    DEBUG_EXPECT_EQ(ce.kpt_shape[1], 3);
    DEBUG_EXPECT_EQ(ce.keypoint_count(), 3);
    DEBUG_EXPECT_TRUE(ce.has_keypoint_metadata());
    const auto unused = unused_keypoint_slots(ce);
    DEBUG_EXPECT_EQ(unused.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(unused[0], 0);
    DEBUG_EXPECT_EQ(ce.names().size(), static_cast<size_t>(5));

    // CRLF 与空行：与 LF 解析结果一致
    std::string crlf = kChiliEntriesText;
    std::string replaced;
    for (char c : crlf) {
        if (c == '\n') replaced += "\r\n";
        else replaced += c;
    }
    replaced = "#mylib-class-entries v1\r\n\r\n" + replaced.substr(replaced.find("\r\n") + 2);
    auto parsed_crlf = parse_class_entries(replaced);
    DEBUG_ASSERT_TRUE(parsed_crlf.ok());
    DEBUG_EXPECT_EQ(parsed_crlf.value().entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_EQ(parsed_crlf.value().kpt_shape.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(parsed_crlf.value().entries[1].keypoint_slot == 1);
    DEBUG_EXPECT_TRUE(parsed_crlf.value().entries[0].protected_flag);
}

DEBUG_TEST_F(class_entries_fixture, extended_load_via_model_manager) {
    write_model_file("chili_model", kChiliEntriesText);
    ModelManager mgr(root_.string());

    // 旧 API：新旧格式都只返回纯类名（元数据行被剥离）
    auto names_r = mgr.load_class_names("chili_model");
    DEBUG_ASSERT_TRUE(names_r.ok());
    const auto& names = names_r.value();
    DEBUG_EXPECT_EQ(names.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(names[0] == "辣椒苗");
    DEBUG_EXPECT_TRUE(names[1] == "细长叶杂草");
    DEBUG_EXPECT_TRUE(names[4] == "三角页");

    // 新 API：完整条目
    auto entries_r = mgr.load_class_entries("chili_model");
    DEBUG_ASSERT_TRUE(entries_r.ok());
    const auto& ce = entries_r.value();
    DEBUG_EXPECT_EQ(ce.entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(ce.entries[0].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[1].keypoint_slot, 1);
    DEBUG_EXPECT_EQ(ce.entries[2].keypoint_slot, 2);
    DEBUG_EXPECT_EQ(ce.entries[3].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.entries[4].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.keypoint_count(), 3);
}

DEBUG_TEST(class_entries_parse, extended_escapes_roundtrip) {
    ClassEntries e;
    e.kpt_shape = {3, 3};
    e.entries.push_back(ClassEntry{"name with space", false, 0});
    e.entries.push_back(ClassEntry{"tab\tinside", false, 1});
    e.entries.push_back(ClassEntry{"line\nbreak", true, -1});
    e.entries.push_back(ClassEntry{"#hash-start", false, -1});
    e.entries.push_back(ClassEntry{"back\\slash", false, -1});

    auto text = serialize_class_entries(e);
    DEBUG_ASSERT_TRUE(text.ok());
    // 行首 # 转义、名字内换行/TAB/反斜杠转义
    DEBUG_EXPECT_TRUE(text.value().find("\\#hash-start") != std::string::npos);
    auto parsed = parse_class_entries(text.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& pe = parsed.value();
    DEBUG_EXPECT_EQ(pe.entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(pe.entries[0].name == "name with space");
    DEBUG_EXPECT_EQ(pe.entries[0].keypoint_slot, 0);
    DEBUG_EXPECT_TRUE(pe.entries[1].name == "tab\tinside");
    DEBUG_EXPECT_EQ(pe.entries[1].keypoint_slot, 1);
    DEBUG_EXPECT_TRUE(pe.entries[2].name == "line\nbreak");
    DEBUG_EXPECT_TRUE(pe.entries[2].protected_flag);
    DEBUG_EXPECT_TRUE(pe.entries[3].name == "#hash-start");
    DEBUG_EXPECT_TRUE(pe.entries[4].name == "back\\slash");
    DEBUG_EXPECT_EQ(pe.keypoint_count(), 3);
    DEBUG_EXPECT_EQ(unused_keypoint_slots(pe).size(), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(unused_keypoint_slots(pe)[0], 2);
}

// ── 魔改模型条目含 3 槽位：序列化写出样例 + 往返 ──

DEBUG_TEST(class_entries_serialize, chili_sample_exact_text) {
    const ClassEntries e = make_chili_entries();
    auto text = serialize_class_entries(e);
    DEBUG_ASSERT_TRUE(text.ok());
    DEBUG_EXPECT_TRUE(text.value() == kChiliEntriesText);

    auto parsed = parse_class_entries(text.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    const auto& pe = parsed.value();
    DEBUG_EXPECT_EQ(pe.entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(pe.entries[0].protected_flag);
    DEBUG_EXPECT_EQ(pe.entries[1].keypoint_slot, 1);
    DEBUG_EXPECT_EQ(pe.entries[2].keypoint_slot, 2);
    DEBUG_EXPECT_EQ(pe.kpt_shape[0], 3);
    const auto unused = unused_keypoint_slots(pe);
    DEBUG_EXPECT_EQ(unused.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(unused[0], 0);

    // 颜色不入文件：文本中无 color/rgb 字段，也无调色板信息
    DEBUG_EXPECT_TRUE(text.value().find("color") == std::string::npos);
    DEBUG_EXPECT_TRUE(text.value().find("rgb") == std::string::npos);
}

DEBUG_TEST(class_entries_serialize, plain_names_keep_legacy_bytes) {
    const ClassEntries e = class_entries_from_names({"crop", "foo bar", "  pad  "});
    auto text = serialize_class_entries(e);
    DEBUG_ASSERT_TRUE(text.ok());
    // 无关键点元数据 -> 旧纯类名逐行格式，逐字节兼容旧写出
    DEBUG_EXPECT_TRUE(text.value() == "crop\nfoo bar\n  pad  \n");
    DEBUG_EXPECT_TRUE(text.value().find("#mylib-class-entries") == std::string::npos);

    auto parsed = parse_class_entries(text.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(parsed.value().entries.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_TRUE(parsed.value().entries[1].name == "foo bar");
    DEBUG_EXPECT_TRUE(!parsed.value().has_keypoint_metadata());
    for (const auto& en : parsed.value().entries) {
        DEBUG_EXPECT_FALSE(en.protected_flag);
        DEBUG_EXPECT_EQ(en.keypoint_slot, -1);
    }

    // 空类名在纯类名格式下保持旧语义（空行）
    const ClassEntries with_empty = class_entries_from_names({"a", "", "b"});
    auto empty_text = serialize_class_entries(with_empty);
    DEBUG_ASSERT_TRUE(empty_text.ok());
    DEBUG_EXPECT_TRUE(empty_text.value() == "a\n\nb\n");
    auto empty_parsed = parse_class_entries(empty_text.value());
    DEBUG_ASSERT_TRUE(empty_parsed.ok());
    DEBUG_EXPECT_EQ(empty_parsed.value().entries.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_TRUE(empty_parsed.value().entries[1].name.empty());
}

// ── 异常行：确定性 parse_error ──

DEBUG_TEST(class_entries_parse, invalid_extended_lines_are_parse_errors) {
    const std::vector<std::string> bad = {
        "#mylib-class-entries v1\n#kpt_shape=3\n",
        "#mylib-class-entries v1\n#kpt_shape=3,2\n",
        "#mylib-class-entries v1\n#kpt_shape=0,3\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3x\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\n#kpt_shape=3,3\n",
        "#mylib-class-entries v1\n#foo=1\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=3\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=1\nb\tslot=1\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tprotected;slot=1\n",
        "#mylib-class-entries v1\na\tslot=1\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tcolor=red\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\n\tprotected\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\\x\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=01x\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tprotected;protected\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=1;slot=2\n",
        "#mylib-class-entries v1\n#kpt_shape=3,3\na\tprotected;\n",
    };
    for (const auto& text : bad) {
        auto parsed = parse_class_entries(text);
        DEBUG_EXPECT_FALSE(parsed.ok());
        DEBUG_EXPECT_TRUE(parsed.error() == mylib::error_code::parse_error);
    }

    // 槽位语义错误带 1-based 行号（与手册 class_entries.md §6.1 的 line N 一致）
    {
        // 第 3 行 slot=3 越界（K=3）
        auto out = parse_class_entries(
            "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=3\n");
        DEBUG_EXPECT_FALSE(out.ok());
        DEBUG_EXPECT_TRUE(out.error() == mylib::error_code::parse_error);
        DEBUG_EXPECT_TRUE(out.message().find("line 3:") != std::string::npos);
        DEBUG_EXPECT_TRUE(out.message().find("out of range K=3") != std::string::npos);
    }
    {
        // 第 4 行 slot=1 重复占用（第 3 行 a 已占用）
        auto dup = parse_class_entries(
            "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=1\nb\tslot=1\n");
        DEBUG_EXPECT_FALSE(dup.ok());
        DEBUG_EXPECT_TRUE(dup.error() == mylib::error_code::parse_error);
        DEBUG_EXPECT_TRUE(dup.message().find("line 4:") != std::string::npos);
        DEBUG_EXPECT_TRUE(dup.message().find("already claimed by another class") !=
                          std::string::npos);
    }
    {
        // 第 2 行携带 slot 但全文件无 #kpt_shape
        auto no_shape = parse_class_entries(
            "#mylib-class-entries v1\na\tslot=1\n");
        DEBUG_EXPECT_FALSE(no_shape.ok());
        DEBUG_EXPECT_TRUE(no_shape.error() == mylib::error_code::parse_error);
        DEBUG_EXPECT_TRUE(no_shape.message().find("line 2:") != std::string::npos);
        DEBUG_EXPECT_TRUE(no_shape.message().find("without #kpt_shape metadata") !=
                          std::string::npos);
    }

    // 合法的最小扩展文件（头 + 元数据，无条目）与无属性条目应可解析
    auto minimal = parse_class_entries("#mylib-class-entries v1\n#kpt_shape=3,3\n");
    DEBUG_EXPECT_TRUE(minimal.ok());
    DEBUG_EXPECT_TRUE(minimal.value().entries.empty());
    DEBUG_EXPECT_EQ(minimal.value().keypoint_count(), 3);
    auto attrs_free = parse_class_entries(
        "#mylib-class-entries v1\n#kpt_shape=3,3\nplain name\t\nother\n");
    DEBUG_EXPECT_TRUE(attrs_free.ok());
    DEBUG_EXPECT_EQ(attrs_free.value().entries.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(attrs_free.value().entries[0].name == "plain name");
    DEBUG_EXPECT_TRUE(attrs_free.value().entries[1].name == "other");
}

// ── 精确头行判定：只有逐字匹配扩展头行才走扩展格式 ──

DEBUG_TEST(class_entries_parse, legacy_names_starting_with_hash_are_preserved) {
    // 旧的纯类名文件首行以公有前缀开头但不是精确头行：按旧格式逐行原样保留
    auto v2 = parse_class_entries("#mylib-class-entries v2\n#kpt_shape=3,3\n");
    DEBUG_ASSERT_TRUE(v2.ok());
    DEBUG_EXPECT_EQ(v2.value().entries.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(v2.value().entries[0].name == "#mylib-class-entries v2");
    DEBUG_EXPECT_TRUE(v2.value().entries[1].name == "#kpt_shape=3,3");
    DEBUG_EXPECT_FALSE(v2.value().has_keypoint_metadata());

    auto bare = parse_class_entries("#mylib-class-entries\n");
    DEBUG_ASSERT_TRUE(bare.ok());
    DEBUG_EXPECT_EQ(bare.value().entries.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_TRUE(bare.value().entries[0].name == "#mylib-class-entries");
}

DEBUG_TEST(class_entries_parse, header_only_and_duplicate_names) {
    // 仅头行（无元数据无条目）合法：空条目、无关键点元数据
    auto header_only = parse_class_entries("#mylib-class-entries v1\n");
    DEBUG_ASSERT_TRUE(header_only.ok());
    DEBUG_EXPECT_TRUE(header_only.value().entries.empty());
    DEBUG_EXPECT_FALSE(header_only.value().has_keypoint_metadata());

    // 重复类名不被拒绝（类 id 由位置决定），解析器原样保留
    auto dup = parse_class_entries(
        "#mylib-class-entries v1\n#kpt_shape=3,3\nsame\nsame\tslot=1\n");
    DEBUG_ASSERT_TRUE(dup.ok());
    DEBUG_EXPECT_EQ(dup.value().entries.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(dup.value().entries[0].name == "same");
    DEBUG_EXPECT_TRUE(dup.value().entries[1].name == "same");
    DEBUG_EXPECT_EQ(dup.value().entries[0].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(dup.value().entries[1].keypoint_slot, 1);
}

DEBUG_TEST(class_entries_parse, utf8_bom_is_stripped) {
    const std::string bom = "\xEF\xBB\xBF";
    auto legacy = parse_class_entries(bom + "crop\nweed\n");
    DEBUG_ASSERT_TRUE(legacy.ok());
    DEBUG_EXPECT_EQ(legacy.value().entries.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(legacy.value().entries[0].name == "crop");
    DEBUG_EXPECT_TRUE(legacy.value().entries[1].name == "weed");

    auto extended = parse_class_entries(bom + kChiliEntriesText);
    DEBUG_ASSERT_TRUE(extended.ok());
    DEBUG_EXPECT_EQ(extended.value().entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_EQ(extended.value().keypoint_count(), 3);
    DEBUG_EXPECT_TRUE(extended.value().entries[0].protected_flag);
}

DEBUG_TEST(class_entries_serialize, first_name_equal_to_header_forces_extended) {
    ClassEntries e;
    e.entries.push_back(ClassEntry{kClassEntriesHeader, false, -1});
    auto text = serialize_class_entries(e);
    DEBUG_ASSERT_TRUE(text.ok());
    // 首条类名恰为头行时不能写纯类名格式（否则解析成扩展头行），必须转义写扩展格式
    DEBUG_EXPECT_TRUE(text.value() ==
        std::string(kClassEntriesHeader) + "\n\\#mylib-class-entries v1\n");
    auto parsed = parse_class_entries(text.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    DEBUG_EXPECT_EQ(parsed.value().entries.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_TRUE(parsed.value().entries[0].name == kClassEntriesHeader);
}

DEBUG_TEST_F(class_entries_fixture, invalid_extended_file_via_model_manager) {
    write_model_file("bad_ext", "#mylib-class-entries v1\n#kpt_shape=3,3\na\tslot=9\n");
    ModelManager mgr(root_.string());

    auto names_r = mgr.load_class_names("bad_ext");
    DEBUG_EXPECT_FALSE(names_r.ok());
    DEBUG_EXPECT_TRUE(names_r.error() == mylib::error_code::parse_error);
    DEBUG_EXPECT_TRUE(names_r.message().find("Invalid class_name.txt:") != std::string::npos);

    auto entries_r = mgr.load_class_entries("bad_ext");
    DEBUG_EXPECT_FALSE(entries_r.ok());
    DEBUG_EXPECT_TRUE(entries_r.error() == mylib::error_code::parse_error);
}

DEBUG_TEST(class_entries_serialize, invalid_entries_are_serialization_errors) {
    // slot 无 kpt_shape
    ClassEntries no_shape;
    no_shape.entries.push_back(ClassEntry{"a", false, 1});
    auto r1 = serialize_class_entries(no_shape);
    DEBUG_EXPECT_FALSE(r1.ok());
    DEBUG_EXPECT_TRUE(r1.error() == mylib::error_code::serialization_error);

    // kpt_shape 非法
    ClassEntries bad_shape;
    bad_shape.kpt_shape = {3, 2};
    auto r2 = serialize_class_entries(bad_shape);
    DEBUG_EXPECT_FALSE(r2.ok());
    DEBUG_EXPECT_TRUE(r2.error() == mylib::error_code::serialization_error);

    // slot 越界
    ClassEntries out_of_range;
    out_of_range.kpt_shape = {3, 3};
    out_of_range.entries.push_back(ClassEntry{"a", false, 3});
    auto r3 = serialize_class_entries(out_of_range);
    DEBUG_EXPECT_FALSE(r3.ok());
    DEBUG_EXPECT_TRUE(r3.error() == mylib::error_code::serialization_error);

    // slot 重复
    ClassEntries dup_slot;
    dup_slot.kpt_shape = {3, 3};
    dup_slot.entries.push_back(ClassEntry{"a", false, 1});
    dup_slot.entries.push_back(ClassEntry{"b", false, 1});
    auto r4 = serialize_class_entries(dup_slot);
    DEBUG_EXPECT_FALSE(r4.ok());
    DEBUG_EXPECT_TRUE(r4.error() == mylib::error_code::serialization_error);

    // protected + slot 冲突
    ClassEntries conflict;
    conflict.kpt_shape = {3, 3};
    conflict.entries.push_back(ClassEntry{"a", true, 1});
    auto r5 = serialize_class_entries(conflict);
    DEBUG_EXPECT_FALSE(r5.ok());
    DEBUG_EXPECT_TRUE(r5.error() == mylib::error_code::serialization_error);

    // 扩展格式下空类名不可表示
    ClassEntries empty_ext;
    empty_ext.kpt_shape = {3, 3};
    empty_ext.entries.push_back(ClassEntry{"", false, -1});
    auto r6 = serialize_class_entries(empty_ext);
    DEBUG_EXPECT_FALSE(r6.ok());
    DEBUG_EXPECT_TRUE(r6.error() == mylib::error_code::serialization_error);
}

// ── 调色板：确定性、去重、不落文件 ──

DEBUG_TEST(class_palette, deterministic_and_unique) {
    DEBUG_EXPECT_TRUE(make_class_palette(0).empty());

    const auto p5a = make_class_palette(5);
    const auto p5b = make_class_palette(5);
    DEBUG_EXPECT_EQ(p5a.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(p5a == p5b);
    DEBUG_EXPECT_EQ(count_unique(p5a), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(p5a[0] != p5a[1]);

    // 10 色基表逐项断言（RGB 序，与 CV/plot 10 色基表同色值）
    const std::vector<ClassColor> expected_base = {
        {60, 80, 220}, {220, 60, 60}, {60, 180, 80}, {255, 150, 0}, {180, 60, 160},
        {60, 200, 200}, {120, 90, 60}, {220, 100, 140}, {0, 220, 220}, {110, 130, 150}};
    DEBUG_EXPECT_EQ(kClassPaletteBaseCount, expected_base.size());
    const auto p10 = make_class_palette(10);
    DEBUG_EXPECT_EQ(p10.size(), expected_base.size());
    for (std::size_t i = 0; i < expected_base.size(); ++i) {
        DEBUG_EXPECT_TRUE(p10[i] == expected_base[i]);
        DEBUG_EXPECT_TRUE(kClassPaletteBase[i] == expected_base[i]);
    }
    DEBUG_EXPECT_EQ(count_unique(p10), static_cast<size_t>(10));

    for (const std::size_t n : {12u, 20u, 40u, 64u}) {
        auto p = make_class_palette(n);
        DEBUG_EXPECT_EQ(p.size(), n);
        DEBUG_EXPECT_EQ(count_unique(p), n);
    }
    DEBUG_EXPECT_TRUE(make_class_palette(40) == make_class_palette(40));
    // 不同 count 的长度随 count 变化；同索引前缀稳定
    const auto p12 = make_class_palette(12);
    const auto p40 = make_class_palette(40);
    DEBUG_EXPECT_EQ(p12.size(), static_cast<size_t>(12));
    DEBUG_EXPECT_EQ(p40.size(), static_cast<size_t>(40));
    for (std::size_t i = 0; i < p12.size(); ++i) {
        DEBUG_EXPECT_TRUE(p12[i] == p40[i]);
    }

    // 单类取色与整表一致；越界类 id 确定性兜底
    DEBUG_EXPECT_TRUE(class_color_at(2, 5) == p5a[2]);
    DEBUG_EXPECT_TRUE(class_color_at(11, 12) == p12[11]);
    DEBUG_EXPECT_TRUE(class_color_at(11, 12) == class_color_at(11, 12));

    // 颜色不写入 class_name.txt
    auto text = serialize_class_entries(make_chili_entries());
    DEBUG_ASSERT_TRUE(text.ok());
    DEBUG_EXPECT_TRUE(text.value().find("color") == std::string::npos);
    DEBUG_EXPECT_TRUE(text.value().find("rgb") == std::string::npos);
    // 调色板与文件内容无关：同一文件反复解析再序列化得到同一文本
    auto parsed = parse_class_entries(text.value());
    DEBUG_ASSERT_TRUE(parsed.ok());
    auto again = serialize_class_entries(parsed.value());
    DEBUG_ASSERT_TRUE(again.ok());
    DEBUG_EXPECT_TRUE(again.value() == text.value());
}

// ── 数据集元数据 -> 条目构造（训练写出口径） ──

DEBUG_TEST(class_entries_dataset, non_dswy_keeps_plain_names) {
    fake_dataset ds({"a b", "c"});
    const ClassEntries ce = class_entries_from_dataset(ds);
    DEBUG_EXPECT_EQ(ce.entries.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_TRUE(ce.entries[0].name == "a b");
    DEBUG_EXPECT_TRUE(ce.entries[1].name == "c");
    DEBUG_EXPECT_FALSE(ce.entries[0].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[0].keypoint_slot, -1);
    DEBUG_EXPECT_TRUE(ce.kpt_shape.empty());

    auto text = serialize_class_entries(ce);
    DEBUG_ASSERT_TRUE(text.ok());
    DEBUG_EXPECT_TRUE(text.value() == "a b\nc\n");
}

DEBUG_TEST_F(class_entries_fixture, dswy_mapping_and_write_file) {
    const fs::path dswy_path = root_ / "synth" / "annotations" / "instances.json";
    write_text(dswy_path, kSyntheticDswy);
    auto loaded = data::DswyDataset::load_file(dswy_path, dswy_path.parent_path(), 64, 2);
    DEBUG_ASSERT_TRUE(loaded.ok());

    const ClassEntries ce = class_entries_from_dataset(loaded.value());
    DEBUG_EXPECT_EQ(ce.entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(ce.entries[0].name == "crop");
    DEBUG_EXPECT_TRUE(ce.entries[1].name == "weed a");
    DEBUG_EXPECT_TRUE(ce.entries[2].name == "weed b");
    DEBUG_EXPECT_TRUE(ce.entries[3].name == "leaf c");
    DEBUG_EXPECT_TRUE(ce.entries[4].name == "leaf d");
    DEBUG_EXPECT_TRUE(ce.entries[0].protected_flag);
    DEBUG_EXPECT_FALSE(ce.entries[1].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[0].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.entries[1].keypoint_slot, 1);
    DEBUG_EXPECT_EQ(ce.entries[2].keypoint_slot, 2);
    DEBUG_EXPECT_EQ(ce.entries[3].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.entries[4].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.kpt_shape.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(ce.kpt_shape[0], 3);
    DEBUG_EXPECT_EQ(ce.kpt_shape[1], 3);

    const std::string expected =
        "#mylib-class-entries v1\n"
        "#kpt_shape=3,3\n"
        "crop\tprotected\n"
        "weed a\tslot=1\n"
        "weed b\tslot=2\n"
        "leaf c\n"
        "leaf d\n";
    auto text = serialize_class_entries(ce);
    DEBUG_ASSERT_TRUE(text.ok());
    DEBUG_EXPECT_TRUE(text.value() == expected);

    // 写出路径：save_class_entries_file -> ModelManager 读回
    const fs::path model_dir = root_ / "trained";
    fs::create_directories(model_dir);
    auto saved = save_class_entries_file(model_dir / "class_name.txt", ce);
    DEBUG_ASSERT_TRUE(saved.ok());
    ModelManager mgr(root_.string());
    auto names_r = mgr.load_class_names("trained");
    DEBUG_ASSERT_TRUE(names_r.ok());
    DEBUG_EXPECT_EQ(names_r.value().size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(names_r.value()[1] == "weed a");
    auto entries_r = mgr.load_class_entries("trained");
    DEBUG_ASSERT_TRUE(entries_r.ok());
    DEBUG_EXPECT_TRUE(entries_r.value().entries[1].keypoint_slot == 1);
    DEBUG_EXPECT_TRUE(entries_r.value().entries[2].keypoint_slot == 2);
    DEBUG_EXPECT_TRUE(entries_r.value().entries[0].protected_flag);
}

#ifdef SOURCE_DIR
// 真实辣椒苗数据集（gitignore 的本地资产）存在时核对训练写出口径；
// 资产缺失时本用例打印跳过，main 在其余断言全过时返回 77（CTest SKIP，STANDARDS §4.8）。
DEBUG_TEST_F(class_entries_fixture, real_chili_dataset_mapping) {
    if (!chili_asset_available()) {
        const std::u8string path_u8 = chili_instances_path().u8string();
        std::printf("[SKIP] 辣椒苗 DSWY 资产缺失: %s\n",
                    reinterpret_cast<const char*>(path_u8.c_str()));
        return;
    }
    const fs::path dswy_path = chili_instances_path();
    auto loaded = data::DswyDataset::load_file(dswy_path, dswy_path.parent_path(), 640, 4);
    DEBUG_ASSERT_TRUE(loaded.ok());
    const ClassEntries ce = class_entries_from_dataset(loaded.value());
    DEBUG_EXPECT_EQ(ce.entries.size(), static_cast<size_t>(5));
    DEBUG_EXPECT_TRUE(ce.entries[0].name == "辣椒苗");
    DEBUG_EXPECT_TRUE(ce.entries[1].name == "细长叶杂草");
    DEBUG_EXPECT_TRUE(ce.entries[2].name == "针状叶杂草");
    DEBUG_EXPECT_TRUE(ce.entries[3].name == "长圆叶");
    DEBUG_EXPECT_TRUE(ce.entries[4].name == "三角页");
    DEBUG_EXPECT_TRUE(ce.entries[0].protected_flag);
    DEBUG_EXPECT_FALSE(ce.entries[1].protected_flag);
    DEBUG_EXPECT_FALSE(ce.entries[2].protected_flag);
    DEBUG_EXPECT_EQ(ce.entries[0].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.entries[1].keypoint_slot, 1);
    DEBUG_EXPECT_EQ(ce.entries[2].keypoint_slot, 2);
    DEBUG_EXPECT_EQ(ce.entries[3].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.entries[4].keypoint_slot, -1);
    DEBUG_EXPECT_EQ(ce.kpt_shape.size(), static_cast<size_t>(2));
    DEBUG_EXPECT_EQ(ce.kpt_shape[0], 3);
    DEBUG_EXPECT_EQ(ce.kpt_shape[1], 3);
    auto text = serialize_class_entries(ce);
    DEBUG_ASSERT_TRUE(text.ok());
    DEBUG_EXPECT_TRUE(text.value() == kChiliEntriesText);
}
#endif

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests(config);
#ifdef SOURCE_DIR
    // 真实辣椒苗资产缺失：非资产用例照跑（失败仍返回 1），全部通过时按 CTest SKIP 口径
    // 返回 77（CMake 设 SKIP_RETURN_CODE 77），不把缺资产误报成失败或静默通过。
    if (rc == 0 && !chili_asset_available()) return 77;
#endif
    return rc;
}

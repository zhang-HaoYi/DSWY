// test_model_linkage.cpp - T4 examples/model 联动纯逻辑单元测试
//
// 覆盖：v1 pose 拒绝判定（预设/配置 JSON 的 pose_head 结构事实、模型目录 _config.json
// 与 ONNX 元数据事实、不读取 class_name.txt）、按类条目数派生调色板与取色、关键点
// 绘制资格（模型有 kp 输出 + 非保护 + 槽位匹配）、V3FrameOutcome 关键点对齐/搬运、
// class 条目槽位 -> kpt head spec 构造（显式 slot 物种、保护类 crop、无槽位类 -1）、
// 仓库真实 pose 资产（asparagus protected、grass_a/b/c slot=0/1/2、kpt_shape=[3,3]）
// 的槽位解析/绘制门禁/head spec 与缺槽位元数据 WARN 判定。
// 新测试走 debug::test 并注册 CTest（tests/ai/neural_network/CMakeLists.txt）。

#include "debug/test.hpp"

#include "AI/neural_network/config/yolov8_pose_presets.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/models/class_entries.h"
#include "AI/neural_network/models/class_palette.h"
#include "AI/neural_network/models/model_manager.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "parser/onnx/onnx_proto.h"
#include "parser/onnx/onnx_writer.h"
#include "pose_model_detect.h"
#include "run/outcome_data.h"
#include "run/pose_spec_from_entries.h"
#include "run/visual_style.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace AI::neural_network;
namespace presets = AI::neural_network::yolov8::presets;

ClassEntries make_chili_entries() {
    ClassEntries e = class_entries_from_names(
        {"辣椒苗", "细长叶杂草", "针状叶杂草", "长圆叶", "三角页"});
    e.kpt_shape = {3, 3};
    e.entries[0].protected_flag = true;
    e.entries[1].keypoint_slot = 1;
    e.entries[2].keypoint_slot = 2;
    return e;
}

fs::path make_temp_root(const std::string& tag) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path root = fs::temp_directory_path() /
                    ("mylib_model_linkage_" + tag + "_" + std::to_string(stamp));
    std::error_code ec;
    fs::create_directories(root, ec);
    return root;
}

bool write_text_file(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    out << text;
    return out.good();
}

bool write_minimal_onnx(const fs::path& path,
                        const std::vector<std::pair<std::string, std::string>>& meta) {
    parser::onnx::model m;
    m.metadata_props = meta;
    // 解析器要求 GraphProto 存在（最小空图即可，本用例只读 metadata）
    m.graph = std::make_shared<parser::onnx::graph>();
    m.graph->name = "g";
    const auto r = parser::onnx::to_file(m, path.string());
    return r.ok();
}

#ifdef SOURCE_DIR
// 仓库真实 pose 资产（class_name.txt；res/ 下，本地资产缺失时按 §4.8 SKIP）
fs::path pose_entries_path() {
    const std::string rel = std::string(SOURCE_DIR) +
        reinterpret_cast<const char*>(
            u8"/examples/model/res/models/yolov8n-pose-关键点-框选/class_name.txt");
    return fs::u8path(rel);
}

bool pose_entries_asset_available() {
    std::error_code ec;
    return fs::exists(pose_entries_path(), ec);
}
#endif

}  // namespace

DEBUG_TEST(model_linkage, pose_fact_from_structure) {
    // 预设 JSON 的结构事实：det 两条无 pose_head；pose 两条有
    DEBUG_EXPECT_FALSE(app::config_json_has_pose_head(presets::YOLOV8N_JSON));
    DEBUG_EXPECT_FALSE(app::config_json_has_pose_head(presets::YOLOV8_SMALL_JSON));
    DEBUG_EXPECT_TRUE(app::config_json_has_pose_head(presets::YOLOV8N_POSE_JSON));
    DEBUG_EXPECT_TRUE(app::config_json_has_pose_head(presets::YOLOV8N_POSE_KEYPOINT_JSON));
    DEBUG_EXPECT_FALSE(app::config_json_has_pose_head("not-json"));

    // NetworkConfig 结构事实（经 ConfigParser 解析后）
    auto pose_cfg = ConfigParser::parse_json(presets::YOLOV8N_POSE_JSON);
    DEBUG_ASSERT_TRUE(pose_cfg.ok());
    DEBUG_EXPECT_TRUE(app::network_config_has_pose_head(pose_cfg.value()));
    auto det_cfg = ConfigParser::parse_json(presets::YOLOV8N_JSON);
    DEBUG_ASSERT_TRUE(det_cfg.ok());
    DEBUG_EXPECT_FALSE(app::network_config_has_pose_head(det_cfg.value()));

    // 训练入口解析顺序：显式预设 > model_name 匹配 > 默认预设
    app::PoseFact f = app::training_selection_pose("", "yolov8n", "whatever");
    DEBUG_EXPECT_FALSE(f.is_pose);
    f = app::training_selection_pose("", "yolov8n-pose", "whatever");
    DEBUG_EXPECT_TRUE(f.is_pose);
    DEBUG_EXPECT_TRUE(f.basis.find("pose_head") != std::string::npos);
    f = app::training_selection_pose("", "yolov8n-pose-kpt", "");
    DEBUG_EXPECT_TRUE(f.is_pose);
    f = app::training_selection_pose("", "", "yolov8n-pose");
    DEBUG_EXPECT_TRUE(f.is_pose);
    // 未知名称回退默认预设（det）⇒ 不是 pose
    f = app::training_selection_pose("", "", "no-such-model-name");
    DEBUG_EXPECT_FALSE(f.is_pose);
}

DEBUG_TEST(model_linkage, model_pose_fact_from_files) {
    const fs::path root = make_temp_root("files");
    ModelManager mgr(root.string());

    // ① _config.json 含 pose_head
    DEBUG_EXPECT_TRUE(write_text_file(root / "m-pose" / "m-pose_config.json",
                                      presets::YOLOV8N_POSE_JSON));
    app::PoseFact f = app::detect_model_pose(mgr, "m-pose");
    DEBUG_EXPECT_TRUE(f.is_pose);
    DEBUG_EXPECT_TRUE(f.basis.find("pose_head") != std::string::npos);

    // ① det 配置不是 pose
    DEBUG_EXPECT_TRUE(write_text_file(root / "m-det" / "m-det_config.json",
                                      presets::YOLOV8N_JSON));
    f = app::detect_model_pose(mgr, "m-det");
    DEBUG_EXPECT_FALSE(f.is_pose);

    // ② ONNX 元数据事实（无 _config.json，模型目录只有 ONNX）
    const auto make_onnx_model = [&](const std::string& name,
                                     std::vector<std::pair<std::string, std::string>> meta) {
        std::error_code ec;
        fs::create_directories(root / name, ec);
        return write_minimal_onnx(root / name / (name + ".onnx"), meta);
    };
    // Ultralytics 官方 pose：kpt_shape=[3,3]
    DEBUG_EXPECT_TRUE(make_onnx_model("m-kptshape", {{"kpt_shape", "[3, 3]"}}));
    f = app::detect_model_pose(mgr, "m-kptshape");
    DEBUG_EXPECT_TRUE(f.is_pose);
    DEBUG_EXPECT_TRUE(f.basis.find("kpt_shape") != std::string::npos);
    // 非法 kpt_shape 不算 pose
    DEBUG_EXPECT_TRUE(make_onnx_model("m-badshape", {{"kpt_shape", "[0, 3]"}}));
    DEBUG_EXPECT_FALSE(app::detect_model_pose(mgr, "m-badshape").is_pose);
    // task=pose
    DEBUG_EXPECT_TRUE(make_onnx_model("m-task", {{"task", "pose"}}));
    DEBUG_EXPECT_TRUE(app::detect_model_pose(mgr, "m-task").is_pose);
    // mylib_config 含 pose_head（v1 导出件）
    DEBUG_EXPECT_TRUE(make_onnx_model("m-mylibcfg", {{"mylib_config", presets::YOLOV8N_POSE_JSON}}));
    f = app::detect_model_pose(mgr, "m-mylibcfg");
    DEBUG_EXPECT_TRUE(f.is_pose);
    DEBUG_EXPECT_TRUE(f.basis.find("mylib_config") != std::string::npos);
    // v3 训练导出：mylib_tasks_json 声明 kpt 任务
    DEBUG_EXPECT_TRUE(make_onnx_model(
        "m-tasks",
        {{"mylib_tasks_json",
          R"([{"name":"kpt","kind":"kpt","head_spec":{"kind":"kpt","kpt_channels":9}}])"}}));
    f = app::detect_model_pose(mgr, "m-tasks");
    DEBUG_EXPECT_TRUE(f.is_pose);
    DEBUG_EXPECT_TRUE(f.basis.find("mylib_tasks_json") != std::string::npos);
    // v3 训练导出的 det-only：任务里无 kpt ⇒ 不是 pose
    DEBUG_EXPECT_TRUE(make_onnx_model(
        "m-dettasks",
        {{"mylib_tasks_json",
          R"([{"name":"det","kind":"det","head_spec":{"kind":"det","kpt_channels":0}}])"}}));
    DEBUG_EXPECT_FALSE(app::detect_model_pose(mgr, "m-dettasks").is_pose);
    // 无 pose 元数据 ⇒ 不是 pose
    DEBUG_EXPECT_TRUE(make_onnx_model("m-plain", {{"foo", "bar"}}));
    DEBUG_EXPECT_FALSE(app::detect_model_pose(mgr, "m-plain").is_pose);

    // 训练入口网络配置文件路径（JSON 结构事实）
    app::PoseFact f2 = app::training_selection_pose(
        (root / "m-pose" / "m-pose_config.json").string(), "", "");
    DEBUG_EXPECT_TRUE(f2.is_pose);
    app::PoseFact f3 = app::training_selection_pose(
        (root / "m-det" / "m-det_config.json").string(), "", "");
    DEBUG_EXPECT_FALSE(f3.is_pose);

    std::error_code ec;
    fs::remove_all(root, ec);
}

DEBUG_TEST(model_linkage, display_palette_and_color) {
    const ClassEntries entries = make_chili_entries();
    const app::DisplayPalette pal = app::make_display_palette(entries.entries.size(), 80);
    DEBUG_EXPECT_EQ(pal.count, static_cast<std::size_t>(5));
    DEBUG_EXPECT_EQ(pal.colors.size(), static_cast<std::size_t>(5));
    // 与 T3 调色板逐项一致（按条目数派生）
    const std::vector<ClassColor> base = make_class_palette(5);
    for (std::size_t i = 0; i < base.size(); ++i) {
        DEBUG_EXPECT_TRUE(pal.colors[i] == base[i]);
    }
    // 前两类颜色不同（≥2 类不同色的前提）
    DEBUG_EXPECT_TRUE(pal.colors[0] != pal.colors[1]);
    DEBUG_EXPECT_TRUE(pal.colors[1] != pal.colors[2]);
    DEBUG_EXPECT_TRUE(app::display_color_for(pal, 0) == pal.colors[0]);
    DEBUG_EXPECT_TRUE(app::display_color_for(pal, 1) == pal.colors[1]);
    DEBUG_EXPECT_TRUE(app::display_color_for(pal, 2) == pal.colors[2]);
    // 越界类 id 用 class_color_at 兜底；负 id 按 0 处理
    DEBUG_EXPECT_TRUE(app::display_color_for(pal, 9) == class_color_at(9, 5));
    DEBUG_EXPECT_TRUE(app::display_color_for(pal, -1) == pal.colors[0]);

    // 空条目 ⇒ 用兜底类别数（模型 nc / 运行时类别数）
    const app::DisplayPalette fallback = app::make_display_palette(0, 80);
    DEBUG_EXPECT_EQ(fallback.count, static_cast<std::size_t>(80));
    DEBUG_EXPECT_EQ(fallback.colors.size(), static_cast<std::size_t>(80));
    DEBUG_EXPECT_TRUE(fallback.colors[0] == class_color_at(0, 80));
    DEBUG_EXPECT_TRUE(fallback.colors[10] == class_color_at(10, 80));
    // 两者皆 0 ⇒ 空表；取色仍由 class_color_at 给出确定性颜色
    const app::DisplayPalette empty = app::make_display_palette(0, 0);
    DEBUG_EXPECT_EQ(empty.count, static_cast<std::size_t>(0));
    DEBUG_EXPECT_TRUE(empty.colors.empty());
    DEBUG_EXPECT_TRUE(app::display_color_for(empty, 3) == class_color_at(3, 0));
}

DEBUG_TEST(model_linkage, keypoint_draw_gate) {
    const ClassEntries entries = make_chili_entries();
    // 模型无 kp 输出：一律不画
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 1, false, 1));
    // 模型有 kp 输出：非保护 + 槽位 >=0 + 槽位与模型输出一致 ⇒ 才画
    DEBUG_EXPECT_TRUE(app::keypoint_draw_allowed(entries, 1, true, 1));
    DEBUG_EXPECT_TRUE(app::keypoint_draw_allowed(entries, 2, true, 2));
    // 槽位与条目声明不一致（模型输出 slot0/其它槽）⇒ 不画
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 1, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 1, true, 2));
    // 保护类（辣椒苗）不画
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 0, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 0, true, -1));
    // 无槽位类不画
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 3, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 3, true, 1));
    // 类 id 越界 / 负值 / 槽位负值不画
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 9, true, 1));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, -1, true, 1));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 1, true, -1));
    // 旧纯类名条目（无 kpt_shape/无槽位）即使有模型输出也不画
    ClassEntries legacy = class_entries_from_names({"a", "b", "c"});
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(legacy, 0, true, 0));
    // 有槽位但无 kpt_shape（非法组合不应出现）⇒ 不画
    ClassEntries no_shape = entries;
    no_shape.kpt_shape.clear();
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(no_shape, 1, true, 1));
    // vis 阈值（与库默认 keypoint_gate.min_kp_conf=0.55 同值）
    DEBUG_EXPECT_FALSE(app::keypoint_visible(0.0));
    DEBUG_EXPECT_FALSE(app::keypoint_visible(0.549));
    DEBUG_EXPECT_TRUE(app::keypoint_visible(0.55));
    DEBUG_EXPECT_TRUE(app::keypoint_visible(1.0));
}

DEBUG_TEST(model_linkage, outcome_pose_alignment) {
    app::V3FrameOutcome out;
    out.has_keypoint_output = true;

    AI::neural_network::v3::run::processors::Record target;
    target.class_id = 1;
    target.class_conf = 0.9;
    target.bbox = {1.0, 2.0, 3.0, 4.0};
    target.kp = std::array<double, 2>{10.5, 20.5};
    target.kp_conf = 0.9;
    target.kp_slot = 1;
    target.is_target = true;
    app::outcome_push_pose_record(out, target, "细长叶杂草 0.90");

    // 非目标记录（保护区作物/证据）即使被塞入 kp 也不搬运
    AI::neural_network::v3::run::processors::Record crop;
    crop.class_id = 0;
    crop.class_conf = 0.8;
    crop.bbox = {5.0, 6.0, 7.0, 8.0};
    crop.kp = std::array<double, 2>{30.0, 40.0};
    crop.kp_conf = 0.8;
    crop.kp_slot = 0;
    crop.is_target = false;
    app::outcome_push_pose_record(out, crop, "辣椒苗 0.80");

    // det-only 框：无效关键点占位，仍保持四表对齐
    app::V3KeypointData none;
    app::outcome_push_box(out, {9.0, 10.0, 11.0, 12.0}, "cls3 0.30", 3, none);

    DEBUG_EXPECT_EQ(out.boxes.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(out.labels.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(out.class_ids.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(out.keypoints.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(out.class_ids[0], static_cast<std::int64_t>(1));
    DEBUG_EXPECT_EQ(out.class_ids[1], static_cast<std::int64_t>(0));
    DEBUG_EXPECT_EQ(out.class_ids[2], static_cast<std::int64_t>(3));
    DEBUG_EXPECT_TRUE(out.labels[0] == "细长叶杂草 0.90");

    const app::V3KeypointData& k0 = out.keypoints[0];
    DEBUG_EXPECT_TRUE(k0.valid);
    DEBUG_EXPECT_EQ(k0.slot, 1);
    DEBUG_EXPECT_TRUE(k0.x == 10.5);
    DEBUG_EXPECT_TRUE(k0.y == 20.5);
    DEBUG_EXPECT_TRUE(k0.vis == 0.9);
    DEBUG_EXPECT_FALSE(out.keypoints[1].valid);
    DEBUG_EXPECT_FALSE(out.keypoints[2].valid);

    // 目标记录缺 kp / 缺 kp_slot ⇒ 无效
    AI::neural_network::v3::run::processors::Record no_kp = target;
    no_kp.kp.reset();
    no_kp.kp_conf.reset();
    no_kp.kp_slot.reset();
    const app::V3KeypointData k_none = app::keypoint_from_pose_record(no_kp);
    DEBUG_EXPECT_FALSE(k_none.valid);
    DEBUG_EXPECT_EQ(k_none.slot, -1);
}

DEBUG_TEST(model_linkage, pose_spec_from_entries) {
    const ClassEntries entries = make_chili_entries();
    AI::neural_network::v3::PoseFacts facts;
    facts.present = true;
    facts.kpt_channels = 9;
    facts.kpt_shape = {3, 3};
    facts.head_node = "n37";

    auto spec_r = app::pose_head_spec_from_entries(5, facts, entries);
    DEBUG_ASSERT_TRUE(spec_r.ok());
    const auto& spec = spec_r.value();
    DEBUG_EXPECT_TRUE(spec.kind == "kpt");
    DEBUG_EXPECT_TRUE(spec.branch_node == "n37");
    DEBUG_EXPECT_EQ(spec.num_classes, static_cast<std::int64_t>(5));
    DEBUG_EXPECT_EQ(spec.class_species.size(), static_cast<std::size_t>(5));
    // 物种 = crop（保护类）+ 全部 K=3 个显式槽位物种（slot0 未占用作 padding）
    DEBUG_EXPECT_EQ(spec.species.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_TRUE(spec.species[0].crop);
    DEBUG_EXPECT_EQ(spec.species[0].keypoints, static_cast<std::int64_t>(0));
    for (int s = 0; s < 3; ++s) {
        const auto& sp = spec.species[static_cast<std::size_t>(1 + s)];
        DEBUG_EXPECT_FALSE(sp.crop);
        DEBUG_EXPECT_EQ(sp.keypoints, static_cast<std::int64_t>(1));
        DEBUG_EXPECT_EQ(sp.slot, static_cast<std::int64_t>(s));
    }
    // 保护类 -> crop 物种；slot1/slot2 各类独占（slot0 物种无类别引用）；无槽位类 -> -1
    DEBUG_EXPECT_EQ(spec.class_species[0], static_cast<std::int64_t>(0));
    DEBUG_EXPECT_EQ(spec.class_species[1], static_cast<std::int64_t>(2));
    DEBUG_EXPECT_EQ(spec.class_species[2], static_cast<std::int64_t>(3));
    DEBUG_EXPECT_EQ(spec.class_species[3], static_cast<std::int64_t>(-1));
    DEBUG_EXPECT_EQ(spec.class_species[4], static_cast<std::int64_t>(-1));
    for (std::int64_t cs : spec.class_species) {
        DEBUG_EXPECT_TRUE(cs != 1);  // 未占用 slot0 的物种不被任何类别引用
    }
    auto lay_r = AI::neural_network::v3::derive_head_layout(spec);
    DEBUG_ASSERT_TRUE(lay_r.ok());
    const auto& lay = lay_r.value();
    DEBUG_EXPECT_EQ(lay.kpt_channels, static_cast<std::int64_t>(9));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset.size(), static_cast<std::size_t>(5));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[0], static_cast<std::int64_t>(-1));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[1], static_cast<std::int64_t>(3));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[2], static_cast<std::int64_t>(6));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[3], static_cast<std::int64_t>(-1));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[4], static_cast<std::int64_t>(-1));
    DEBUG_EXPECT_EQ(lay.class_kpt_channels[1], static_cast<std::int64_t>(3));
    DEBUG_EXPECT_EQ(lay.class_kpt_channels[2], static_cast<std::int64_t>(3));

    // 失败路径：类别数不符 / 通道事实不符 / 无 kpt_shape / 无 pose 事实
    auto bad = app::pose_head_spec_from_entries(4, facts, entries);
    DEBUG_EXPECT_FALSE(bad.ok());
    AI::neural_network::v3::PoseFacts facts_bad = facts;
    facts_bad.kpt_channels = 6;
    facts_bad.kpt_shape = {2, 3};
    bad = app::pose_head_spec_from_entries(5, facts_bad, entries);
    DEBUG_EXPECT_FALSE(bad.ok());
    ClassEntries legacy = class_entries_from_names({"a", "b", "c", "d", "e"});
    bad = app::pose_head_spec_from_entries(5, facts, legacy);
    DEBUG_EXPECT_FALSE(bad.ok());
    // 有 kpt_shape 但没有任何类别槽位映射 ⇒ 不绑定通道（回退通用 spec）
    ClassEntries no_slots = class_entries_from_names({"a", "b", "c", "d", "e"});
    no_slots.kpt_shape = {3, 3};
    bad = app::pose_head_spec_from_entries(5, facts, no_slots);
    DEBUG_EXPECT_FALSE(bad.ok());
    AI::neural_network::v3::PoseFacts no_facts;
    bad = app::pose_head_spec_from_entries(5, no_facts, entries);
    DEBUG_EXPECT_FALSE(bad.ok());
}

// 仓库真实 pose 资产（来源 python 真源 src/keypoint_schema.py，默认 4 类 schema）：
// PROTECTED_CROPS=(asparagus)、GRASS_SPECIES=(grass_a, grass_b, grass_c)、
// KPT_SHAPE=(3,3)、slot 映射 asparagus=None、grass_a=0、grass_b=1、grass_c=2。
DEBUG_TEST(model_linkage, real_pose_asset_slot_metadata) {
    const std::string expected_text =
        "#mylib-class-entries v1\n"
        "#kpt_shape=3,3\n"
        "asparagus\tprotected\n"
        "grass_a\tslot=0\n"
        "grass_b\tslot=1\n"
        "grass_c\tslot=2\n";
    auto parsed = parse_class_entries(expected_text);
    DEBUG_ASSERT_TRUE(parsed.ok());
    const ClassEntries& entries = parsed.value();
    DEBUG_EXPECT_EQ(entries.entries.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_TRUE(entries.entries[0].name == "asparagus");
    DEBUG_EXPECT_TRUE(entries.entries[0].protected_flag);
    DEBUG_EXPECT_EQ(entries.entries[0].keypoint_slot, -1);
    DEBUG_EXPECT_TRUE(entries.entries[1].name == "grass_a");
    DEBUG_EXPECT_FALSE(entries.entries[1].protected_flag);
    DEBUG_EXPECT_EQ(entries.entries[1].keypoint_slot, 0);
    DEBUG_EXPECT_TRUE(entries.entries[2].name == "grass_b");
    DEBUG_EXPECT_FALSE(entries.entries[2].protected_flag);
    DEBUG_EXPECT_EQ(entries.entries[2].keypoint_slot, 1);
    DEBUG_EXPECT_TRUE(entries.entries[3].name == "grass_c");
    DEBUG_EXPECT_FALSE(entries.entries[3].protected_flag);
    DEBUG_EXPECT_EQ(entries.entries[3].keypoint_slot, 2);
    DEBUG_EXPECT_EQ(entries.kpt_shape.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(entries.kpt_shape[0], 3);
    DEBUG_EXPECT_EQ(entries.kpt_shape[1], 3);
    DEBUG_EXPECT_EQ(entries.keypoint_count(), 3);
    // 序列化往返逐字一致（资产文本走库侧扩展格式）
    auto roundtrip = serialize_class_entries(entries);
    DEBUG_ASSERT_TRUE(roundtrip.ok());
    DEBUG_EXPECT_TRUE(roundtrip.value() == expected_text);

    // 绘制门禁：草种各自匹配槽位才画；保护类/不匹配槽位/模型无 kp 不画
    DEBUG_EXPECT_TRUE(app::keypoint_draw_allowed(entries, 1, true, 0));
    DEBUG_EXPECT_TRUE(app::keypoint_draw_allowed(entries, 2, true, 1));
    DEBUG_EXPECT_TRUE(app::keypoint_draw_allowed(entries, 3, true, 2));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 1, true, 1));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 2, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 3, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 0, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 0, true, -1));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(entries, 1, false, 0));

    // head spec：kpt_channels=9、slot 0/1/2 各一物种、保护类 crop、无槽位类 -1
    AI::neural_network::v3::PoseFacts facts;
    facts.present = true;
    facts.kpt_channels = 9;
    facts.kpt_shape = {3, 3};
    facts.head_node = "n37";
    auto spec_r = app::pose_head_spec_from_entries(4, facts, entries);
    DEBUG_ASSERT_TRUE(spec_r.ok());
    const auto& spec = spec_r.value();
    DEBUG_EXPECT_EQ(spec.num_classes, static_cast<std::int64_t>(4));
    DEBUG_EXPECT_EQ(spec.class_species.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(spec.species.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_TRUE(spec.species[0].crop);
    DEBUG_EXPECT_EQ(spec.species[0].keypoints, static_cast<std::int64_t>(0));
    for (int s = 0; s < 3; ++s) {
        const auto& sp = spec.species[static_cast<std::size_t>(1 + s)];
        DEBUG_EXPECT_FALSE(sp.crop);
        DEBUG_EXPECT_EQ(sp.keypoints, static_cast<std::int64_t>(1));
        DEBUG_EXPECT_EQ(sp.slot, static_cast<std::int64_t>(s));
    }
    DEBUG_EXPECT_EQ(spec.class_species[0], static_cast<std::int64_t>(0));
    DEBUG_EXPECT_EQ(spec.class_species[1], static_cast<std::int64_t>(1));
    DEBUG_EXPECT_EQ(spec.class_species[2], static_cast<std::int64_t>(2));
    DEBUG_EXPECT_EQ(spec.class_species[3], static_cast<std::int64_t>(3));
    auto lay_r = AI::neural_network::v3::derive_head_layout(spec);
    DEBUG_ASSERT_TRUE(lay_r.ok());
    const auto& lay = lay_r.value();
    DEBUG_EXPECT_EQ(lay.kpt_channels, static_cast<std::int64_t>(9));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[0], static_cast<std::int64_t>(-1));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[1], static_cast<std::int64_t>(0));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[2], static_cast<std::int64_t>(3));
    DEBUG_EXPECT_EQ(lay.class_kpt_offset[3], static_cast<std::int64_t>(6));

    // 旧纯类名仍解析但不画关键点；也不能按槽位构造 head spec
    auto legacy_r = parse_class_entries("asparagus\ngrass_a\ngrass_b\ngrass_c\n");
    DEBUG_ASSERT_TRUE(legacy_r.ok());
    const ClassEntries& legacy = legacy_r.value();
    DEBUG_EXPECT_EQ(legacy.entries.size(), static_cast<std::size_t>(4));
    DEBUG_EXPECT_TRUE(legacy.entries[0].name == "asparagus");
    DEBUG_EXPECT_FALSE(legacy.has_keypoint_metadata());
    DEBUG_EXPECT_EQ(legacy.keypoint_count(), 0);
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(legacy, 1, true, 0));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(legacy, 2, true, 1));
    DEBUG_EXPECT_FALSE(app::keypoint_draw_allowed(legacy, 3, true, 2));
    DEBUG_EXPECT_FALSE(app::pose_head_spec_from_entries(4, facts, legacy).ok());

    // WARN 判定：槽位元数据是否可信 + 一次性提示门（同一运行只发一次）
    DEBUG_EXPECT_TRUE(app::pose_entries_have_slot_metadata(entries));
    DEBUG_EXPECT_FALSE(app::pose_entries_have_slot_metadata(legacy));
    ClassEntries shape_only = legacy;
    shape_only.kpt_shape = {3, 3};
    DEBUG_EXPECT_FALSE(app::pose_entries_have_slot_metadata(shape_only));
    AI::neural_network::v3::run::processors::OnceNotice notice;
    DEBUG_EXPECT_TRUE(notice.first());
    DEBUG_EXPECT_FALSE(notice.first());

#ifdef SOURCE_DIR
    // 仓库资产应与上面嵌入的扩展文本一致（CRLF 归一后逐字比较；缺失按 §4.8 SKIP）
    if (!pose_entries_asset_available()) {
        const std::u8string path_u8 = pose_entries_path().u8string();
        std::printf("[SKIP] pose 资产 class_name.txt 缺失: %s\n",
                    reinterpret_cast<const char*>(path_u8.c_str()));
    } else {
        std::ifstream in(pose_entries_path(), std::ios::binary);
        DEBUG_ASSERT_TRUE(in.is_open());
        std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
        std::string normalized;
        normalized.reserve(text.size());
        for (char ch : text) {
            if (ch == '\r') continue;
            normalized.push_back(ch);
        }
        DEBUG_EXPECT_TRUE(normalized == expected_text);
        auto asset_parsed = parse_class_entries(text);
        DEBUG_ASSERT_TRUE(asset_parsed.ok());
        DEBUG_EXPECT_EQ(asset_parsed.value().entries.size(), static_cast<std::size_t>(4));
        DEBUG_EXPECT_TRUE(asset_parsed.value().has_keypoint_metadata());
        DEBUG_EXPECT_EQ(asset_parsed.value().keypoint_count(), 3);
    }
#endif
}

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests(config);
#ifdef SOURCE_DIR
    // 真实 pose 资产缺失：非资产用例照跑（失败仍返回 1），全部通过时按 CTest SKIP 口径
    // 返回 77（CMake 设 SKIP_RETURN_CODE 77），不把缺资产误报成失败或静默通过。
    if (rc == 0 && !pose_entries_asset_available()) return 77;
#endif
    return rc;
}

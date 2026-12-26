// test_data_parse.cpp - V3 T8 数据层（P1/P3/P5）：schema / 三种格式解析 / 确定性错误码 / 类条件 mask
//
// 覆盖方案 §6 T8（数据层）：
//   ① 声明式 schema：真源 nc=4（0 asparagus 作物无槽 / 1..3 grass_a/b/c 各独占 1 槽）、
//      KPT_SHAPE=(3,3)、vis 只用 0/1；与 T5 HeadLayout 派生同值（kpt_channels=9 /
//      class_kpt_offset / loss_mask_shape=[4,9]）；
//   ② 改表零代码：nc=3、kpt_shape=[2,3]、槽位 [-1,0,1] 的配置同样可解析（无硬编码类别/草种数）；
//   ③ YOLO-Pose 14 字段正例 + 十类反例逐个断言错误码 + 行号/实例/类别；
//      跨种串通道（草种点写进别的 slot）必报 V3D3003；
//   ④ NDJSON 往返（写入→读回网格相等，误差 0）+ 反例；
//   ⑤ COCO-Pose 像素→归一化、category 映射、v=2 降级为 1 后再过结构校验；
//   ⑥ 类条件 mask：作物整行 0 / 非本类 slot 0 / 无标注实例整行 0 / 本类 slot 1；
//      与 T7 LossSpec::kpt_class_mask 逐元素相等（类内点序号口径），与 HeadLayout 同形。
//
// 说明：指标层（mAP/OKS/PCK/混淆矩阵/时序稳定率/漏打率/否决率）不在本文件范围（T8 后半）。

#include "debug/test.hpp"

#include "AI/neural_network/v3/data/dataset.h"
#include "AI/neural_network/v3/data/schema.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/loss/loss.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace AI::neural_network::v3::data;
namespace v3 = AI::neural_network::v3;
namespace v3loss = AI::neural_network::v3::loss;

namespace {

struct data_fixture : debug::test::test_fixture {};

// 真源 schema 的声明式配置（仅配置里出现 0/1/2/3；C++ 代码里不出现类别索引常量）
const char* kTrueSchemaJson = R"({
  "nc": 4,
  "kpt_shape": [3, 3],
  "class_names": ["asparagus", "grass_a", "grass_b", "grass_c"],
  "class_kpt_slot": [-1, 0, 1, 2],
  "coco_category_ids": [10, 11, 12, 13]
})";

KptSchemaConfig true_schema() {
    auto r = kpt_schema_from_json(kTrueSchemaJson);
    DEBUG_ASSERT_TRUE(r.ok());
    return r.value();
}

const char* kYoloPos =
    "0 0.512000 0.480000 0.200000 0.300000 0.000000 0.000000 0 0.000000 0.000000 0 0.000000 0.000000 0\n"
    "2 0.512000 0.480000 0.200000 0.300000 0.000000 0.000000 0 0.515000 0.610000 1 0.000000 0.000000 0\n"
    "1 0.300000 0.300000 0.100000 0.100000 0.310000 0.305000 1 0.000000 0.000000 0 0.000000 0.000000 0\n"
    "3 0.700000 0.700000 0.100000 0.100000 0 0 0 0 0 0 0.705000 0.690000 1\n";

std::string codes(const Dataset& ds) {
    std::string s;
    for (const auto& d : ds.diagnostics) {
        if (!s.empty()) s += ",";
        s += data_error_code(d.code);
    }
    return s;
}

void dump(const Dataset& ds) {
    for (const auto& d : ds.diagnostics) std::cout << "    diag " << d.to_string() << std::endl;
}

bool has_diag(const Dataset& ds, DataError code, int line, int instance, int cls) {
    for (const auto& d : ds.diagnostics) {
        if (d.code != code) continue;
        if (line >= 0 && d.line != line) continue;
        if (instance >= 0 && d.instance != instance) continue;
        if (cls >= 0 && d.class_id != cls) continue;
        return true;
    }
    return false;
}

bool near(double a, double b, double tol = 1e-12) { return std::fabs(a - b) <= tol; }

}  // namespace

// ── ① 声明式 schema + T5 HeadLayout 同值 ───────────────────────────────────
DEBUG_TEST_F(data_fixture, schema_true_source_and_head_layout) {
    const auto cfg = true_schema();
    DEBUG_EXPECT_TRUE(cfg.nc == 4);
    DEBUG_EXPECT_TRUE(cfg.num_keypoints == 3);
    DEBUG_EXPECT_TRUE(cfg.keypoint_dim == 3);
    DEBUG_EXPECT_TRUE(cfg.slot_of(0) == -1);  // asparagus：结构上无槽
    DEBUG_EXPECT_TRUE(cfg.slot_of(1) == 0);
    DEBUG_EXPECT_TRUE(cfg.slot_of(2) == 1);
    DEBUG_EXPECT_TRUE(cfg.slot_of(3) == 2);
    DEBUG_EXPECT_TRUE(cfg.class_for_slot(1) == 2);
    DEBUG_EXPECT_TRUE(cfg.class_for_coco_category(12) == 2);  // grass_b
    DEBUG_EXPECT_TRUE(!cfg.has_keypoints(0));
    DEBUG_EXPECT_TRUE(cfg.has_keypoints(3));
    const std::vector<std::int64_t> want_ch{0, 3, 3, 3};
    const std::vector<std::int64_t> want_off{-1, 0, 3, 6};
    const std::vector<std::int64_t> want_shape{4, 9};
    DEBUG_EXPECT_TRUE(cfg.class_kpt_channels() == want_ch);
    DEBUG_EXPECT_TRUE(cfg.class_kpt_offset() == want_off);
    DEBUG_EXPECT_TRUE(cfg.loss_mask_shape() == want_shape);
    DEBUG_EXPECT_TRUE(cfg.kpt_channels() == 9);  // 3 草种 × 1 点 × (x,y,vis)

    // T5 HeadLayout：同一张草种表（真源口径：每草种 1 个关键点）⇒ 通道表逐项相等。
    // mask 宽度口径不同（T11 复核项）：T5 的 loss_mask_shape 按「每物种最大关键点数」
    // = 1 ⇒ [4,3]；数据层按 KPT_SHAPE 槽位数 ⇒ [4,9]。两者都在本例钉住，不弱化断言。
    v3::HeadSpec spec;
    spec.kind = "kpt";
    spec.num_classes = 4;
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", 1, false},
                    {"grass_b", 1, false},
                    {"grass_c", 1, false}};
    spec.class_species = {0, 1, 2, 3};
    auto lay = v3::derive_head_layout(spec);
    DEBUG_ASSERT_TRUE(lay.ok());
    const std::vector<std::int64_t> t5_true_shape{4, 3};
    DEBUG_EXPECT_TRUE(lay.value().loss_mask_shape == t5_true_shape);
    DEBUG_EXPECT_TRUE(lay.value().kpt_channels == 9);
    auto consistent = assert_layout_consistent(cfg, lay.value());
    DEBUG_EXPECT_TRUE(consistent.ok());
    if (!consistent.ok()) std::cout << "[schema] " << consistent.message() << std::endl;

    // T7 夹具口径（每草种 K=3）⇒ HeadLayout.loss_mask_shape == [4,9] == 数据层 mask 形状
    v3::HeadSpec fixture;
    fixture.kind = "kpt";
    fixture.num_classes = 4;
    fixture.species = {{"asparagus", 0, true},
                       {"grass_a", 3, false},
                       {"grass_b", 3, false},
                       {"grass_c", 3, false}};
    fixture.class_species = {0, 1, 2, 3};
    auto flay = v3::derive_head_layout(fixture);
    DEBUG_ASSERT_TRUE(flay.ok());
    DEBUG_EXPECT_TRUE(flay.value().loss_mask_shape == want_shape);  // [4,9]
    DEBUG_EXPECT_TRUE(flay.value().kpt_channels == 27);            // 3 类 × 3 点 × 3
    std::cout << "[schema] 真 schema HeadLayout.loss_mask_shape=["
              << lay.value().loss_mask_shape[0] << "," << lay.value().loss_mask_shape[1]
              << "] 数据层=[4,9]；T7 夹具口径（K=3）=["
              << flay.value().loss_mask_shape[0] << "," << flay.value().loss_mask_shape[1]
              << "]（见 data.md §4，T11 复核）" << std::endl;

    // 从 HeadSpec 反向派生同一 schema（复用同一张草种表）
    auto from_head = kpt_schema_from_head_spec(spec);
    DEBUG_ASSERT_TRUE(from_head.ok());
    DEBUG_EXPECT_TRUE(from_head.value().class_slot == cfg.class_slot);
    DEBUG_EXPECT_TRUE(from_head.value().num_keypoints == cfg.num_keypoints);
    std::cout << "[schema] nc=" << cfg.nc << " kpt_shape=(" << cfg.num_keypoints << ","
              << cfg.keypoint_dim << ") slots={";
    for (auto s : cfg.class_slot) std::cout << s << ",";
    std::cout << "} HeadLayout.loss_mask_shape=[" << lay.value().loss_mask_shape[0] << ","
              << lay.value().loss_mask_shape[1] << "] kpt_channels=" << lay.value().kpt_channels
              << std::endl;
}

// ── ①b 稀疏槽位：显式 slot 物种、未占用 slot padding、每类独占 slot 与多关键点拒绝 ──
DEBUG_TEST_F(data_fixture, schema_sparse_slots_and_head_layout) {
    v3::HeadSpec spec;
    spec.kind = "kpt";
    spec.num_classes = 5;
    spec.reg_max = 16;
    for (int s = 0; s < 3; ++s) {
        v3::SpeciesKpt sp;
        sp.name = "slot_" + std::to_string(s);
        sp.keypoints = 1;
        sp.crop = false;
        sp.slot = s;
        spec.species.push_back(std::move(sp));
    }
    spec.class_species = {-1, 1, 2, -1, -1};
    auto lay = v3::derive_head_layout(spec);
    DEBUG_ASSERT_TRUE(lay.ok());
    const std::vector<std::int64_t> want_off{-1, 3, 6, -1, -1};
    const std::vector<std::int64_t> want_ch{0, 3, 3, 0, 0};
    DEBUG_EXPECT_TRUE(lay.value().kpt_channels == 9);  // 保留 3K，未占用 slot0 是 padding
    DEBUG_EXPECT_TRUE(lay.value().class_kpt_offset == want_off);
    DEBUG_EXPECT_TRUE(lay.value().class_kpt_channels == want_ch);
    DEBUG_EXPECT_TRUE((lay.value().loss_mask_shape == std::vector<std::int64_t>{5, 3}));

    auto cfg = kpt_schema_from_head_spec(spec);
    DEBUG_ASSERT_TRUE(cfg.ok());
    if (cfg.ok()) {
        const std::vector<std::int64_t> want_slot{-1, 1, 2, -1, -1};
        DEBUG_EXPECT_TRUE(cfg.value().num_keypoints == 3);
        DEBUG_EXPECT_TRUE(cfg.value().class_slot == want_slot);
        DEBUG_EXPECT_TRUE(cfg.value().class_kpt_offset() == want_off);
        DEBUG_EXPECT_TRUE(cfg.value().class_kpt_channels() == want_ch);
        DEBUG_EXPECT_TRUE(cfg.value().kpt_channels() == 9);
        DEBUG_EXPECT_TRUE(cfg.value().loss_mask_shape() ==
                          std::vector<std::int64_t>({5, 9}));
        auto consistent = assert_layout_consistent(cfg.value(), lay.value());
        DEBUG_EXPECT_TRUE(consistent.ok());
        if (!consistent.ok()) std::cout << "[schema-sparse] " << consistent.message() << std::endl;
    }

    // 显式 slot 物种多关键点：拒绝（不得绕过每类恰好 1 点约束）
    {
        v3::HeadSpec bad = spec;
        bad.species[0].keypoints = 2;
        DEBUG_EXPECT_FALSE(v3::derive_head_layout(bad).ok());
        DEBUG_EXPECT_FALSE(kpt_schema_from_head_spec(bad).ok());
    }
    // 两类共享同一 slot：derive 可派生通道，但 schema 保留每类独占 slot ⇒ V3D3011 拒绝
    {
        v3::HeadSpec shared = spec;
        shared.class_species = {-1, 0, 0, -1, -1};
        auto bad = kpt_schema_from_head_spec(shared);
        DEBUG_EXPECT_FALSE(bad.ok());
        if (!bad.ok()) {
            std::cout << "[schema-sparse] shared slot => " << bad.message() << std::endl;
        }
    }
}

// ── ② 改表零代码 + 配置级反例 ───────────────────────────────────────────────
DEBUG_TEST_F(data_fixture, schema_is_declarative_no_hardcoding) {
    const char* json = R"({
      "nc": 3,
      "kpt_shape": [2, 3],
      "names": {"0": "crop", "1": "weed_a", "2": "weed_b"},
      "class_kpt_slot": [-1, 0, 1]
    })";
    auto r = kpt_schema_from_json(json);
    DEBUG_ASSERT_TRUE(r.ok());
    const auto cfg = r.value();
    DEBUG_EXPECT_TRUE(cfg.nc == 3);
    DEBUG_EXPECT_TRUE(cfg.num_keypoints == 2);
    const std::vector<std::int64_t> want_shape{3, 6};
    DEBUG_EXPECT_TRUE(cfg.loss_mask_shape() == want_shape);
    DEBUG_EXPECT_TRUE(cfg.kpt_channels() == 6);

    // 3 类配置下：class 2 占 slot 1 合法；class 1 的点写进 slot 1 ⇒ 跨种串通道 V3D3003
    const std::string good =
        R"({"image":"c3_0001","width":640,"height":480,"instances":[{"class_id":2,"box":[0.5,0.5,0.2,0.3],"kpts":[[0,0,0],[0.51,0.52,1]]}]})";
    auto ok = parse_ndjson(good, cfg);
    DEBUG_EXPECT_TRUE(ok.ok());
    DEBUG_EXPECT_TRUE(ok.samples.size() == 1);
    DEBUG_EXPECT_TRUE(ok.samples[0].instances.size() == 1);

    const std::string bad =
        R"({"image":"c3_0002","width":640,"height":480,"instances":[{"class_id":1,"box":[0.5,0.5,0.2,0.3],"kpts":[[0,0,0],[0.51,0.52,1]]}]})";
    auto bs = parse_ndjson(bad, cfg);
    DEBUG_EXPECT_TRUE(!bs.ok());
    DEBUG_EXPECT_TRUE(has_diag(bs, DataError::cross_species_channel, 1, 0, 1));
    dump(bs);

    // 配置级跨种串通道：两个类别声明同一 slot ⇒ V3D3011
    const char* dup = R"({
      "nc": 2, "kpt_shape": [1, 3], "class_names": ["w1","w2"], "class_kpt_slot": [0, 0]
    })";
    auto d = kpt_schema_from_json(dup);
    DEBUG_EXPECT_TRUE(!d.ok());
    DEBUG_EXPECT_TRUE(d.message().find("V3D3011") != std::string::npos);
    std::cout << "[schema] 配置级重复 slot: " << d.message() << std::endl;
}

// ── ③ YOLO-Pose 14 字段正例 ────────────────────────────────────────────────
DEBUG_TEST_F(data_fixture, yolo_pose_positive) {
    const auto cfg = true_schema();
    auto ds = parse_yolo_pose_txt(kYoloPos, cfg, "img_0001", 1000, 800);
    DEBUG_EXPECT_TRUE(ds.ok());
    if (!ds.ok()) dump(ds);
    DEBUG_EXPECT_TRUE(ds.samples.size() == 1);
    const auto& s = ds.samples[0];
    DEBUG_EXPECT_TRUE(s.width == 1000 && s.height == 800);
    DEBUG_EXPECT_TRUE(s.instances.size() == 4);
    DEBUG_EXPECT_TRUE(s.instances[0].class_id == 0);
    DEBUG_EXPECT_TRUE(s.instances[1].class_id == 2);
    DEBUG_EXPECT_TRUE(s.instances[1].kpts.size() == 3);
    DEBUG_EXPECT_TRUE(s.instances[1].kpts[1].vis == 1);
    DEBUG_EXPECT_TRUE(near(s.instances[1].kpts[1].x, 0.515));
    DEBUG_EXPECT_TRUE(near(s.instances[1].kpts[1].y, 0.610));
    DEBUG_EXPECT_TRUE(s.instances[1].kpts[0].vis == 0 && s.instances[1].kpts[0].x == 0.0);
    DEBUG_EXPECT_TRUE(s.instances[3].class_id == 3);
    DEBUG_EXPECT_TRUE(s.instances[3].kpts[2].vis == 1);
    DEBUG_EXPECT_TRUE(near(s.instances[3].kpts[2].x, 0.705));
    std::cout << "[yolo] 4 实例正例通过；grass_b slot1 vis=" << s.instances[1].kpts[1].vis
              << " 坐标=(" << s.instances[1].kpts[1].x << "," << s.instances[1].kpts[1].y << ")"
              << std::endl;
}

// ── ④ YOLO-Pose 反例：确定性错误码 + 定位 ─────────────────────────────────
DEBUG_TEST_F(data_fixture, yolo_pose_error_codes) {
    const auto cfg = true_schema();
    struct Case {
        const char* name;
        std::string text;
        DataError code;
    };
    const std::vector<Case> cases = {
        {"字段数 13", "2 0.5 0.5 0.2 0.3 0 0 0 0 0 0 0 0\n", DataError::line_field_count},
        {"class_id 越界",
         "4 0.5 0.5 0.2 0.3 0 0 0 0 0 0 0 0 0\n", DataError::class_id_out_of_range},
        {"跨种串通道 grass_a→slot1",
         "1 0.5 0.5 0.2 0.3 0 0 0 0.5 0.5 1 0 0 0\n", DataError::cross_species_channel},
        {"跨种串通道 grass_b→slot0",
         "2 0.5 0.5 0.2 0.3 0.5 0.5 1 0 0 0 0 0 0\n", DataError::cross_species_channel},
        {"草种漏点", "2 0.5 0.5 0.2 0.3 0 0 0 0 0 0 0 0 0\n",
         DataError::cross_species_channel},
        {"作物带关键点",
         "0 0.5 0.5 0.2 0.3 0.5 0.5 1 0 0 0 0 0 0\n", DataError::crop_with_keypoints},
        {"vis=2", "1 0.5 0.5 0.2 0.3 0.5 0.5 2 0 0 0 0 0 0\n", DataError::vis_invalid},
        {"w=0", "1 0.5 0.5 0 0.3 0.5 0.5 1 0 0 0 0 0 0\n", DataError::box_invalid},
        {"坐标越界", "1 0.5 0.5 0.2 0.3 1.5 0.5 1 0 0 0 0 0 0\n",
         DataError::coord_invalid},
        {"vis=0 坐标非 0", "1 0.5 0.5 0.2 0.3 0.5 0.5 1 0.2 0.2 0 0 0 0\n",
         DataError::coord_invalid},
    };
    int checked = 0;
    for (const auto& c : cases) {
        auto ds = parse_yolo_pose_txt(c.text, cfg, "img_bad", 640, 480);
        const bool hit = has_diag(ds, c.code, 1, 0, -1);
        if (!hit) {
            std::cout << "[yolo] 反例未命中期望错误码: " << c.name << " 期望="
                      << data_error_code(c.code) << " 实际=[" << codes(ds) << "]" << std::endl;
            dump(ds);
        }
        DEBUG_EXPECT_TRUE(hit);
        ++checked;
    }
    // 多行：第一行合法、第二行违规 ⇒ 诊断行号 == 2（确定性定位，不是笼统行号）
    const std::string mixed =
        "1 0.3 0.3 0.1 0.1 0.31 0.305 1 0 0 0 0 0 0\n"
        "2 0.5 0.5 0.2 0.3 0.5 0.5 1 0 0 0 0 0 0\n";
    auto m = parse_yolo_pose_txt(mixed, cfg, "img_mix", 640, 480);
    DEBUG_EXPECT_TRUE(!m.ok());
    DEBUG_EXPECT_TRUE(has_diag(m, DataError::cross_species_channel, 2, 1, 2));
    // 违规实例仍进入内存样本（诊断已标记该样本不可用；三个解析器口径一致：不静默丢弃）
    DEBUG_EXPECT_TRUE(m.samples[0].instances.size() == 2);
    std::cout << "[yolo] 反例 " << checked << "/" << cases.size()
              << " 全命中；多行定位 diag.line=2 inst=1 class=2 codes=[" << codes(m) << "]"
              << std::endl;
}

// ── ⑤ NDJSON 往返 + 反例 ───────────────────────────────────────────────────
DEBUG_TEST_F(data_fixture, ndjson_roundtrip_and_errors) {
    const auto cfg = true_schema();
    Sample s;
    s.image = "nd_0001";
    s.width = 1280;
    s.height = 720;
    Instance a;
    a.class_id = 2;
    a.box = Box{0.512, 0.48, 0.2, 0.3};
    a.kpts = {Point{0, 0, 0}, Point{0.515, 0.61, 1}, Point{0, 0, 0}};
    Instance b;
    b.class_id = 0;
    b.box = Box{0.25, 0.25, 0.1, 0.1};
    b.kpts = {Point{0, 0, 0}, Point{0, 0, 0}, Point{0, 0, 0}};
    s.instances = {a, b};
    const std::string line = to_ndjson_line(s);
    auto back = parse_ndjson(line, cfg);
    DEBUG_EXPECT_TRUE(back.ok());
    if (!back.ok()) dump(back);
    DEBUG_EXPECT_TRUE(back.samples.size() == 1);
    DEBUG_EXPECT_TRUE(same_on_grid(back.samples[0], s));  // 6 位小数网格相等（误差 0）
    std::cout << "[ndjson] 往返网格相等；line=" << line << std::endl;

    const std::string bad_count =
        R"({"image":"nd_bad","width":640,"height":480,"instances":[{"class_id":1,"box":[0.5,0.5,0.2,0.3],"kpts":[[0,0,0],[0.5,0.5,1]]}]})";
    auto bc = parse_ndjson(bad_count, cfg);
    DEBUG_EXPECT_TRUE(has_diag(bc, DataError::kpt_count_mismatch, 1, 0, 1));

    const std::string bad_cls =
        R"({"image":"nd_bad2","width":640,"height":480,"instances":[{"class_id":9,"box":[0.5,0.5,0.2,0.3],"kpts":[[0,0,0],[0,0,0],[0,0,0]]}]})";
    auto bl = parse_ndjson(bad_cls, cfg);
    DEBUG_EXPECT_TRUE(has_diag(bl, DataError::class_id_out_of_range, 1, 0, 9));

    const std::string bad_json = "{\"image\":\"x\", not json}";
    auto bj = parse_ndjson(bad_json, cfg);
    DEBUG_EXPECT_TRUE(has_diag(bj, DataError::parse_error, 1, -1, -1));
    std::cout << "[ndjson] 反例 codes=[" << codes(bc) << "] [" << codes(bl) << "] ["
              << codes(bj) << "]" << std::endl;
}

// ── ⑥ COCO-Pose：像素→归一化 / category 映射 / v=2 降级 ─────────────────────
DEBUG_TEST_F(data_fixture, coco_pose_parse) {
    const auto cfg = true_schema();
    const char* coco = R"({
      "images": [{"id": 7, "file_name": "coco_0001.jpg", "width": 640, "height": 480}],
      "annotations": [
        {"image_id": 7, "category_id": 12, "bbox": [100, 100, 80, 60],
         "keypoints": [0, 0, 0, 140, 130, 1, 0, 0, 0]},
        {"image_id": 7, "category_id": 10, "bbox": [10, 10, 50, 40],
         "keypoints": [0, 0, 2, 0, 0, 0, 0, 0, 0]},
        {"image_id": 7, "category_id": 11, "bbox": [200, 200, 40, 40],
         "keypoints": [220, 220, 2, 0, 0, 0, 0, 0, 0]},
        {"image_id": 7, "category_id": 10, "bbox": [300, 300, 40, 40],
         "keypoints": [0, 0, 0, 0, 0, 0, 0, 0, 0]}
      ]
    })";
    auto ds = parse_coco_pose(coco, cfg);
    DEBUG_EXPECT_TRUE(ds.samples.size() == 1);
    const auto& s = ds.samples[0];
    DEBUG_EXPECT_TRUE(s.image == "coco_0001.jpg");
    DEBUG_EXPECT_TRUE(s.instances.size() == 4);
    // 第 1 条：grass_b → class 2，bbox 像素 → 归一化（cx=(100+40)/640）
    DEBUG_EXPECT_TRUE(s.instances[0].class_id == 2);
    DEBUG_EXPECT_TRUE(near(s.instances[0].box.cx, 140.0 / 640.0));
    DEBUG_EXPECT_TRUE(near(s.instances[0].box.cy, 130.0 / 480.0));
    DEBUG_EXPECT_TRUE(near(s.instances[0].box.w, 80.0 / 640.0));
    DEBUG_EXPECT_TRUE(s.instances[0].kpts[1].vis == 1);
    DEBUG_EXPECT_TRUE(near(s.instances[0].kpts[1].x, 140.0 / 640.0));
    // 第 2 条：作物 slot0 v=2 → 降级 1 后触发「作物带关键点」V3D3005（红线）
    DEBUG_EXPECT_TRUE(has_diag(ds, DataError::crop_with_keypoints, -1, 1, 0));
    DEBUG_EXPECT_TRUE(s.instances[1].kpts[0].vis == 1);  // 降级为 1（不是 0）
    // 第 3 条：grass_a 本 slot v=2 → 降级 1 后结构合法
    DEBUG_EXPECT_TRUE(s.instances[2].kpts[0].vis == 1);
    DEBUG_EXPECT_TRUE(has_diag(ds, DataError::crop_with_keypoints, -1, 1, 0));
    int crop_diags = 0;
    for (const auto& d : ds.diagnostics) {
        if (d.code == DataError::crop_with_keypoints) ++crop_diags;
    }
    DEBUG_EXPECT_TRUE(crop_diags == 1);  // 只有第 2 条违规
    std::cout << "[coco] 4 标注解析；crop 出点诊断数=" << crop_diags << " codes=[" << codes(ds)
              << "]" << std::endl;
}

// ── ⑦ 类条件 mask：数据层口径 + T7 LossSpec 口径等价 ───────────────────────
DEBUG_TEST_F(data_fixture, masks_match_head_layout_and_t7) {
    const auto cfg = true_schema();
    const int width = static_cast<int>(cfg.keypoint_dim * cfg.num_keypoints);  // 9
    const std::vector<float> global = class_kpt_mask(cfg, MaskIndex::global_slot);
    const std::vector<float> relative = class_kpt_mask(cfg, MaskIndex::class_relative);
    DEBUG_EXPECT_TRUE(global.size() == 36);
    DEBUG_EXPECT_TRUE(relative.size() == 36);
    for (int j = 0; j < width; ++j) {
        DEBUG_EXPECT_TRUE(global[0 * width + j] == 0.0f);  // 作物整行 0
        DEBUG_EXPECT_TRUE(global[1 * width + j] == (j < 3 ? 1.0f : 0.0f));   // slot 0
        DEBUG_EXPECT_TRUE(global[2 * width + j] == ((j >= 3 && j < 6) ? 1.0f : 0.0f));  // slot 1
        DEBUG_EXPECT_TRUE(global[3 * width + j] == (j >= 6 ? 1.0f : 0.0f));  // slot 2
        DEBUG_EXPECT_TRUE(relative[0 * width + j] == 0.0f);
        DEBUG_EXPECT_TRUE(relative[1 * width + j] == (j < 3 ? 1.0f : 0.0f));  // 类内点序号 0
        DEBUG_EXPECT_TRUE(relative[2 * width + j] == (j < 3 ? 1.0f : 0.0f));
        DEBUG_EXPECT_TRUE(relative[3 * width + j] == (j < 3 ? 1.0f : 0.0f));
    }

    // T7 loss 消费端：LossSpec 由同一 schema 的通道表派生 ⇒ kpt_class_mask 与类内点序号口径逐元素相等
    v3loss::LossSpec spec;
    spec.name = "kpt";
    spec.nc = static_cast<int>(cfg.nc);
    spec.max_k = static_cast<int>(cfg.num_keypoints);
    spec.class_kpt_offset = cfg.class_kpt_offset();
    spec.class_kpt_channels = cfg.class_kpt_channels();
    DEBUG_EXPECT_TRUE(spec.kpt_mask_shape() == cfg.loss_mask_shape());  // [4,9] 同形
    const auto t7 = spec.kpt_class_mask();
    DEBUG_EXPECT_TRUE(t7.size() == relative.size());
    int diff = 0;
    for (std::size_t i = 0; i < t7.size() && i < relative.size(); ++i) {
        if (t7[i] != relative[i]) ++diff;
    }
    DEBUG_EXPECT_TRUE(diff == 0);
    std::cout << "[mask] class_kpt_mask(global_slot) 非零="
              << std::count(global.begin(), global.end(), 1.0f) << "/" << global.size()
              << "；与 T7 LossSpec::kpt_class_mask 差异元素=" << diff << "（class-relative 口径）"
              << std::endl;

    // 实例级 mask：本类 slot 1 / 非本类 slot 0 / 作物整行 0 / 无标注（vis=0）整行 0
    const auto row = [&](std::int64_t cls, std::int64_t slot, std::int64_t vis) {
        Instance inst;
        inst.class_id = cls;
        inst.box = Box{0.5, 0.5, 0.2, 0.2};
        inst.kpts.assign(static_cast<std::size_t>(cfg.num_keypoints), Point{0, 0, 0});
        if (slot >= 0) inst.kpts[static_cast<std::size_t>(slot)] = Point{0.5, 0.5, vis};
        return instance_kpt_mask(cfg, inst);
    };
    const auto grass_b = row(2, 1, 1);
    const auto crop = row(0, -1, 0);
    const auto unasg = row(3, 2, 0);  // 本类 slot 但 vis=0（无标注实例）
    DEBUG_EXPECT_TRUE(grass_b.size() == static_cast<std::size_t>(width));
    for (int j = 0; j < width; ++j) {
        DEBUG_EXPECT_TRUE(grass_b[j] == ((j >= 3 && j < 6) ? 1.0f : 0.0f));
        DEBUG_EXPECT_TRUE(crop[j] == 0.0f);
        DEBUG_EXPECT_TRUE(unasg[j] == 0.0f);
    }
    // 与类条件 mask 对齐：
    //   ① 数据层口径（全局 slot）：实例 mask == class_kpt_mask(global_slot) 第 2 行逐元素相等；
    //   ② T7 口径（类内点序号）：本类 slot 三元组 == class-relative 第 2 行 j=0 三元组
    //      ⇒ 训练适配器把该三元组压缩到 j=0 后，T7 loss 消费的正是同一组点（见 data.md §4）。
    for (int j = 0; j < width; ++j) {
        DEBUG_EXPECT_TRUE(grass_b[j] == global[2 * width + j]);
    }
    for (int k = 0; k < static_cast<int>(cfg.keypoint_dim); ++k) {
        DEBUG_EXPECT_TRUE(grass_b[3 + k] == 1.0f);
        DEBUG_EXPECT_TRUE(grass_b[3 + k] == relative[2 * width + k]);
    }
    std::cout << "[mask] 实例级：grass_b slot1 三元组=1（全局 slot 口径），压缩到 j=0 后与 T7 类内口径同值"
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

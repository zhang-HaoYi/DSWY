// test_data_geometry.cpp - V3 T8 数据层（P2/P4/P5）：几何变换可逆性 + 翻转语义 + 合成生成器
//
// 覆盖：
//   ① letterbox：1280x720 → 640x640 的 ratio/pad 数值（ratio=0.5 / pad_y=140）；
//   ② 点与框走同一变换函数族；像素域整数坐标正逆变换误差断言（0.5 ratio 下实测 0；
//      一般 ratio 下 ≤1e-9，double 乘除各一次 ⇒ ≤1 ulp，用例打印实测 max|err|）；
//   ③ 水平翻转 x'=(W-1)-x：像素域翻转两次**位级相等**；样本级翻转两次网格相等；
//      翻转后槽位索引不变（真源 FLIP_IDX=(0,1,2) 恒等，不交换 slot）；
//   ④ 归一化域往返：误差 ≤1e-12 并打印实测（含除以 W 的两次 double 舍入，无法位级相等，
//      理由见 geometry.h 头注释）；
//   ⑤ 合成生成器：同种子同字节、不同种子不同字节；落盘 metadata（seed/参数/schema 版本/
//      类别表）；写盘→读回 P1 解析器往返网格相等（误差 0）；遮挡/重叠参数语义。
//
// 指标层（mAP/OKS/PCK/混淆矩阵/时序稳定率/漏打率/否决率）不在本文件范围（T8 后半）。

#include "debug/test.hpp"

#include "AI/neural_network/v3/data/dataset.h"
#include "AI/neural_network/v3/data/geometry.h"
#include "AI/neural_network/v3/data/schema.h"
#include "AI/neural_network/v3/data/synthetic.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace AI::neural_network::v3::data;

namespace {

struct geo_fixture : debug::test::test_fixture {};

const char* kTrueSchemaJson = R"({
  "nc": 4,
  "kpt_shape": [3, 3],
  "class_names": ["asparagus", "grass_a", "grass_b", "grass_c"],
  "class_kpt_slot": [-1, 0, 1, 2]
})";

KptSchemaConfig true_schema() {
    auto r = kpt_schema_from_json(kTrueSchemaJson);
    DEBUG_ASSERT_TRUE(r.ok());
    return r.value();
}

Sample make_sample() {
    Sample s;
    s.image = "geo_0001";
    s.width = 1280;
    s.height = 720;
    Instance g;
    g.class_id = 2;  // grass_b：本类 slot 1
    g.box = Box{0.5, 0.5, 0.2, 0.3};
    g.kpts = {Point{0.0, 0.0, 0}, Point{0.6, 0.7, 1}, Point{0.0, 0.0, 0}};
    Instance c;
    c.class_id = 0;  // 作物：全零
    c.box = Box{0.2, 0.2, 0.1, 0.1};
    c.kpts = {Point{0, 0, 0}, Point{0, 0, 0}, Point{0, 0, 0}};
    s.instances = {g, c};
    return s;
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

double max_box_err(const Sample& a, const Sample& b) {
    double m = 0.0;
    for (std::size_t i = 0; i < a.instances.size() && i < b.instances.size(); ++i) {
        const auto& x = a.instances[i].box;
        const auto& y = b.instances[i].box;
        m = std::max({m, std::fabs(x.cx - y.cx), std::fabs(x.cy - y.cy),
                      std::fabs(x.w - y.w), std::fabs(x.h - y.h)});
    }
    return m;
}

double max_kpt_err(const Sample& a, const Sample& b) {
    double m = 0.0;
    for (std::size_t i = 0; i < a.instances.size() && i < b.instances.size(); ++i) {
        for (std::size_t k = 0; k < a.instances[i].kpts.size() && k < b.instances[i].kpts.size();
             ++k) {
            m = std::max({m, std::fabs(a.instances[i].kpts[k].x - b.instances[i].kpts[k].x),
                          std::fabs(a.instances[i].kpts[k].y - b.instances[i].kpts[k].y)});
        }
    }
    return m;
}

bool boxes_overlap(const Box& a, const Box& b) {
    const double ax1 = a.cx - a.w / 2.0, ax2 = a.cx + a.w / 2.0;
    const double bx1 = b.cx - b.w / 2.0, bx2 = b.cx + b.w / 2.0;
    const double ay1 = a.cy - a.h / 2.0, ay2 = a.cy + a.h / 2.0;
    const double by1 = b.cy - b.h / 2.0, by2 = b.cy + b.h / 2.0;
    return std::min(ax2, bx2) > std::max(ax1, bx1) && std::min(ay2, by2) > std::max(ay1, by1);
}

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

}  // namespace

// ── ① letterbox 参数（等比缩放 + padding，返回 ratio/pad）───────────────────
DEBUG_TEST_F(geo_fixture, letterbox_params) {
    auto lb = make_letterbox(1280, 720, 640, 640);
    DEBUG_ASSERT_TRUE(lb.ok());
    const auto& v = lb.value();
    DEBUG_EXPECT_TRUE(near(v.ratio, 0.5, 1e-15));
    DEBUG_EXPECT_TRUE(v.new_w == 640);
    DEBUG_EXPECT_TRUE(v.new_h == 360);
    DEBUG_EXPECT_TRUE(near(v.pad_x, 0.0, 1e-15));
    DEBUG_EXPECT_TRUE(near(v.pad_y, 140.0, 1e-15));
    // ratio 供反算：x_src = (x_dst - pad_x) / ratio
    DEBUG_EXPECT_TRUE(near(v.inverse.sx, 2.0, 1e-15));
    DEBUG_EXPECT_TRUE(near(v.inverse.ty, -280.0, 1e-15));

    auto bad = make_letterbox(0, 720, 640, 640);
    DEBUG_EXPECT_TRUE(!bad.ok());
    DEBUG_EXPECT_TRUE(bad.message().find("V3D3012") != std::string::npos);
    std::cout << "[letterbox] ratio=" << v.ratio << " new=" << v.new_w << "x" << v.new_h
              << " pad=(" << v.pad_x << "," << v.pad_y << ") 非法尺寸错误码=V3D3012" << std::endl;
}

// ── ② 像素域正逆变换（点与框同源）───────────────────────────────────────────
DEBUG_TEST_F(geo_fixture, letterbox_roundtrip_pixel_and_sample) {
    auto lb = make_letterbox(1280, 720, 640, 640);
    DEBUG_ASSERT_TRUE(lb.ok());
    const auto& v = lb.value();
    const std::vector<PointD> pts = {{0.0, 0.0},   {1.0, 1.0},   {1279.0, 719.0},
                                     {768.0, 504.0}, {12.5, 33.25}, {640.0, 360.0}};
    double max_err = 0.0;
    for (const auto& p : pts) {
        const PointD f = map_point(v.forward, p);
        const PointD b = map_point_inverse(v.forward, f);
        max_err = std::max({max_err, std::fabs(b.x - p.x), std::fabs(b.y - p.y)});
        const PointD f2 = map_point(v.inverse, f);
        DEBUG_EXPECT_TRUE(near(f2.x, p.x, 1e-9) && near(f2.y, p.y, 1e-9));
    }
    // 0.5 是二进制精确的 ratio ⇒ 像素域往返误差 0（用例实测）
    DEBUG_EXPECT_TRUE(max_err == 0.0);
    // 框四角走同一个 map_point ⇒ 与四角各自映射的结果一致
    const BoxD box{100.0, 50.0, 300.0, 250.0};
    const BoxD mb = map_box(v.forward, box);
    const PointD c1 = map_point(v.forward, PointD{box.x1, box.y1});
    const PointD c2 = map_point(v.forward, PointD{box.x2, box.y2});
    DEBUG_EXPECT_TRUE(mb.x1 == c1.x && mb.y1 == c1.y && mb.x2 == c2.x && mb.y2 == c2.y);

    // 一般 ratio（640/1000=0.64）下 ≤1 ulp ⇒ 断言 ≤1e-9（double 乘除各一次）
    auto lb2 = make_letterbox(1000, 750, 640, 640);
    DEBUG_ASSERT_TRUE(lb2.ok());
    double max_err2 = 0.0;
    for (const auto& p : pts) {
        const PointD f = map_point(lb2.value().forward, p);
        const PointD b = map_point_inverse(lb2.value().forward, f);
        max_err2 = std::max({max_err2, std::fabs(b.x - p.x), std::fabs(b.y - p.y)});
    }
    DEBUG_EXPECT_TRUE(max_err2 <= 1e-9);
    std::cout << "[letterbox] 像素域往返 max|err| ratio=0.5: " << max_err
              << "（==0）；ratio=0.64: " << max_err2 << "（<=1e-9）" << std::endl;

    // 样本级：letterbox → unletterbox 回到原图（归一化域容差 1e-12，打印实测）
    const Sample s = make_sample();
    auto lbx = apply_letterbox(s, v);
    DEBUG_ASSERT_TRUE(lbx.ok());
    const Sample& t = lbx.value();
    DEBUG_EXPECT_TRUE(t.width == 640 && t.height == 640);
    DEBUG_EXPECT_TRUE(near(t.instances[0].kpts[1].x, 0.6, 1e-12));    // 768*0.5/640
    DEBUG_EXPECT_TRUE(near(t.instances[0].kpts[1].y, 392.0 / 640.0, 1e-12));  // 504*0.5+140
    DEBUG_EXPECT_TRUE(t.instances[0].kpts[0].vis == 0 && t.instances[0].kpts[0].x == 0.0);
    auto back = unletterbox(t, v);
    DEBUG_ASSERT_TRUE(back.ok());
    const Sample& b = back.value();
    DEBUG_EXPECT_TRUE(b.width == 1280 && b.height == 720);
    const double kerr = max_kpt_err(s, b);
    const double berr = max_box_err(s, b);
    DEBUG_EXPECT_TRUE(kerr <= 1e-12);
    DEBUG_EXPECT_TRUE(berr <= 1e-12);
    DEBUG_EXPECT_TRUE(same_on_grid(s, b));  // 微网格（1e-6）意义下完全相等
    std::cout << "[letterbox] 样本级往返 max|kpt err|=" << kerr << " max|box err|=" << berr
              << " same_on_grid=" << (same_on_grid(s, b) ? "true" : "false") << std::endl;

    // scale 显式仿射（不带 padding）
    auto sc = make_scale_affine(0.25, 0.25);
    DEBUG_ASSERT_TRUE(sc.ok());
    const PointD p{100.0, 200.0};
    const PointD sp = map_point(sc.value(), p);
    const PointD bp = map_point_inverse(sc.value(), sp);
    DEBUG_EXPECT_TRUE(bp.x == p.x && bp.y == p.y);
    auto bad_scale = make_scale_affine(0.0, 1.0);
    DEBUG_EXPECT_TRUE(!bad_scale.ok());
}

// ── ③ 水平翻转语义：x'=(W-1)-x / 两次位级相等 / 槽位不变 ────────────────────
DEBUG_TEST_F(geo_fixture, flip_semantics) {
    const double W = 1280.0;
    const std::vector<PointD> pts = {{0.0, 10.0}, {1279.0, 719.0}, {768.0, 504.0}, {1.0, 2.0}};
    int exact = 0;
    for (const auto& p : pts) {
        const PointD f = flip_point_h(p, W);
        DEBUG_EXPECT_TRUE(near(f.x, (W - 1.0) - p.x, 0.0));  // 公式字面口径
        DEBUG_EXPECT_TRUE(f.y == p.y);                         // y 不变
        const PointD twice = flip_point_h(f, W);
        if (twice.x == p.x && twice.y == p.y) ++exact;  // 位级相等
    }
    DEBUG_EXPECT_TRUE(exact == static_cast<int>(pts.size()));
    const BoxD bx{100.0, 50.0, 300.0, 250.0};
    const BoxD fb = flip_box_h(bx, W);
    DEBUG_EXPECT_TRUE(fb.x1 == (W - 1.0) - bx.x2 && fb.x2 == (W - 1.0) - bx.x1);
    const BoxD fb2 = flip_box_h(fb, W);
    DEBUG_EXPECT_TRUE(fb2.x1 == bx.x1 && fb2.x2 == bx.x2 && fb2.y1 == bx.y1 && fb2.y2 == bx.y2);

    // 样本级：翻转两次回到原值（微网格相等），且槽位索引/vis 不变（不交换 slot）
    const Sample s = make_sample();
    auto f1 = apply_flip_h(s);
    DEBUG_ASSERT_TRUE(f1.ok());
    DEBUG_EXPECT_TRUE(f1.value().width == s.width && f1.value().height == s.height);
    DEBUG_EXPECT_TRUE(near(f1.value().instances[0].kpts[1].x, 511.0 / 1280.0, 1e-12));  // 1279-768
    DEBUG_EXPECT_TRUE(near(f1.value().instances[0].kpts[1].y, 0.7, 1e-12));
    DEBUG_EXPECT_TRUE(f1.value().instances[0].kpts[0].vis == 0 &&
                      f1.value().instances[0].kpts[0].x == 0.0);
    auto f2 = apply_flip_h(f1.value());
    DEBUG_ASSERT_TRUE(f2.ok());
    const double kerr = max_kpt_err(s, f2.value());
    const double berr = max_box_err(s, f2.value());
    DEBUG_EXPECT_TRUE(kerr <= 1e-12);
    DEBUG_EXPECT_TRUE(berr <= 1e-12);
    DEBUG_EXPECT_TRUE(same_on_grid(s, f2.value()));
    for (std::size_t k = 0; k < s.instances[0].kpts.size(); ++k) {
        DEBUG_EXPECT_TRUE(f2.value().instances[0].kpts[k].vis == s.instances[0].kpts[k].vis);
    }
    DEBUG_EXPECT_TRUE(s.instances[0].class_id == f2.value().instances[0].class_id);
    std::cout << "[flip] 像素域翻转两次位级相等 " << exact << "/" << pts.size()
              << "；样本级 kpt/box max|err|=" << kerr << "/" << berr
              << "；槽位与 vis 未变（FLIP_IDX 恒等口径）" << std::endl;
}

// ── ④ 合成生成器：同种子同字节 + 元数据 + 落盘往返 ──────────────────────────
DEBUG_TEST_F(geo_fixture, synthetic_determinism_and_roundtrip) {
    const auto cfg = true_schema();
    NoiseParams p;
    p.num_samples = 6;
    p.min_instances = 1;
    p.max_instances = 3;
    p.occlusion_ratio = 0.2;
    p.overlap_ratio = 0.3;
    p.seed = 123;
    auto a = generate_noise_samples(cfg, p);
    auto b = generate_noise_samples(cfg, p);
    DEBUG_ASSERT_TRUE(a.ok() && b.ok());
    const std::string ta = to_ndjson(a.value().samples);
    const std::string tb = to_ndjson(b.value().samples);
    DEBUG_EXPECT_TRUE(ta == tb);  // 同种子同字节
    NoiseParams p2 = p;
    p2.seed = 124;
    auto c = generate_noise_samples(cfg, p2);
    DEBUG_ASSERT_TRUE(c.ok());
    DEBUG_EXPECT_TRUE(to_ndjson(c.value().samples) != ta);  // 不同种子不同字节
    std::size_t inst = 0;
    for (const auto& s : a.value().samples) inst += s.instances.size();
    DEBUG_EXPECT_TRUE(a.value().samples.size() == 6);

    // metadata：seed / 参数 / schema 版本 / 类别表
    const std::string meta = noise_metadata_json(cfg, p, a.value().samples.size());
    DEBUG_EXPECT_TRUE(meta.find("\"schema_version\": \"V3D1\"") != std::string::npos);
    DEBUG_EXPECT_TRUE(meta.find("\"seed\": 123") != std::string::npos);
    DEBUG_EXPECT_TRUE(meta.find("grass_b") != std::string::npos);
    DEBUG_EXPECT_TRUE(meta.find("\"samples\": 6") != std::string::npos);

    // 落盘（两处）→ 字节相同；读回 P1 解析器 → 往返网格相等（误差 0）
    const auto dir = std::filesystem::temp_directory_path() / "mylib_v3_t8_qa";
    const auto dir2 = std::filesystem::temp_directory_path() / "mylib_v3_t8_qa_b";
    auto w1 = write_noise_dataset(dir.string(), cfg, p);
    auto w2 = write_noise_dataset(dir2.string(), cfg, p);
    DEBUG_ASSERT_TRUE(w1.ok() && w2.ok());
    const std::string b1 = read_file(w1.value().ndjson_path);
    const std::string b2 = read_file(w2.value().ndjson_path);
    DEBUG_EXPECT_TRUE(b1 == b2);  // 落盘确定性
    DEBUG_EXPECT_TRUE(b1 == ta);
    auto rd = parse_ndjson_file(w1.value().ndjson_path, cfg);
    DEBUG_EXPECT_TRUE(rd.ok());
    if (!rd.ok()) {
        for (const auto& d : rd.diagnostics) std::cout << "    diag " << d.to_string() << std::endl;
    }
    DEBUG_EXPECT_TRUE(rd.samples.size() == a.value().samples.size());
    bool all_same = true;
    for (std::size_t i = 0; i < rd.samples.size() && i < a.value().samples.size(); ++i) {
        if (!same_on_grid(rd.samples[i], a.value().samples[i])) all_same = false;
    }
    DEBUG_EXPECT_TRUE(all_same);  // 生成器 → 落盘 → 解析 往返一致（误差 0）
    DEBUG_EXPECT_TRUE(w1.value().samples == 6);
    std::cout << "[synthetic] 同种子同字节 len=" << ta.size() << " bytes; instances=" << inst
              << "; 落盘往返 same_on_grid=" << (all_same ? "true" : "false")
              << " bytes=" << w1.value().ndjson_bytes << " dir=" << dir.string() << std::endl;
}

// ── ⑤ 遮挡 / 重叠参数语义 ──────────────────────────────────────────────────
DEBUG_TEST_F(geo_fixture, synthetic_occlusion_and_overlap) {
    const auto cfg = true_schema();
    NoiseParams occ;
    occ.num_samples = 6;
    occ.min_instances = 1;
    occ.max_instances = 2;
    occ.occlusion_ratio = 1.0;  // 所有草种实例被“遮挡到看不清主茎” ⇒ 整株不标
    occ.overlap_ratio = 0.0;
    occ.seed = 7;
    auto o = generate_noise_samples(cfg, occ);
    DEBUG_ASSERT_TRUE(o.ok());
    int marked = 0;
    int total = 0;
    for (const auto& s : o.value().samples) {
        for (const auto& i : s.instances) {
            ++total;
            for (const auto& k : i.kpts) {
                if (k.vis != 0) ++marked;
            }
            DEBUG_EXPECT_TRUE(cfg.slot_of(i.class_id) < 0);  // 只剩作物实例
        }
    }
    DEBUG_EXPECT_TRUE(total > 0);
    DEBUG_EXPECT_TRUE(marked == 0);
    DEBUG_EXPECT_TRUE(o.ok());

    NoiseParams ov = occ;
    ov.occlusion_ratio = 0.0;
    ov.min_instances = 3;
    ov.max_instances = 3;
    ov.overlap_ratio = 1.0;  // 每个后续实例都与前一个重叠
    ov.seed = 11;
    auto v = generate_noise_samples(cfg, ov);
    DEBUG_ASSERT_TRUE(v.ok());
    int overlap_pairs = 0;
    int pairs = 0;
    for (const auto& s : v.value().samples) {
        for (std::size_t i = 1; i < s.instances.size(); ++i) {
            ++pairs;
            if (boxes_overlap(s.instances[i - 1].box, s.instances[i].box)) ++overlap_pairs;
        }
    }
    DEBUG_EXPECT_TRUE(pairs > 0);
    DEBUG_EXPECT_TRUE(overlap_pairs == pairs);  // overlap_ratio=1 ⇒ 相邻框必重叠
    std::cout << "[synthetic] occlusion=1.0：实例 " << total << " 个、有点=" << marked
              << "（整株不标口径）；overlap=1.0：相邻框重叠 " << overlap_pairs << "/" << pairs
              << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}

// dataset.cpp - V3 T8 数据层：NDJSON / YOLO-Pose txt / COCO-Pose 解析与校验（P1）

#include "AI/neural_network/v3/data/dataset.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>

#include <nlohmann/json.hpp>

namespace AI::neural_network::v3::data {

namespace {

constexpr double kCoordTol = 1e-6;  // 与真源 validate_instance(coord_tol=1e-6) 同口径

bool is_finite(double v) { return std::isfinite(v); }

std::vector<std::string> split_ws(const std::string& line) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
        if (i >= line.size()) break;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
        out.emplace_back(line.substr(start, i - start));
    }
    return out;
}

bool parse_double(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !is_finite(v)) return false;
    out = v;
    return true;
}

void add(std::vector<DataDiagnostic>& out, DataError code, std::string detail, int line,
         int instance, int class_id) {
    DataDiagnostic d;
    d.code = code;
    d.detail = std::move(detail);
    d.line = line;
    d.instance = instance;
    d.class_id = class_id;
    out.push_back(std::move(d));
}

std::string class_name(const KptSchemaConfig& cfg, std::int64_t c) {
    if (c >= 0 && static_cast<std::size_t>(c) < cfg.class_names.size()) {
        return cfg.class_names[static_cast<std::size_t>(c)];
    }
    return "?";
}

}  // namespace

std::int64_t to_micro(double v) {
    return static_cast<std::int64_t>(std::llround(v * 1e6));
}

bool same_on_grid(const Instance& a, const Instance& b) {
    if (a.class_id != b.class_id) return false;
    if (to_micro(a.box.cx) != to_micro(b.box.cx) || to_micro(a.box.cy) != to_micro(b.box.cy) ||
        to_micro(a.box.w) != to_micro(b.box.w) || to_micro(a.box.h) != to_micro(b.box.h)) {
        return false;
    }
    if (a.kpts.size() != b.kpts.size()) return false;
    for (std::size_t i = 0; i < a.kpts.size(); ++i) {
        if (a.kpts[i].vis != b.kpts[i].vis) return false;
        if (to_micro(a.kpts[i].x) != to_micro(b.kpts[i].x) ||
            to_micro(a.kpts[i].y) != to_micro(b.kpts[i].y)) {
            return false;
        }
    }
    return true;
}

bool same_on_grid(const Sample& a, const Sample& b) {
    if (a.image != b.image || a.width != b.width || a.height != b.height) return false;
    if (a.instances.size() != b.instances.size()) return false;
    for (std::size_t i = 0; i < a.instances.size(); ++i) {
        if (!same_on_grid(a.instances[i], b.instances[i])) return false;
    }
    return true;
}

// ── 校验（不 fail-fast；每条带 class/line/instance）──────────────────────────

void validate_instance(const KptSchemaConfig& cfg, const Instance& inst, int line, int instance,
                       std::vector<DataDiagnostic>& out) {
    const int cid = static_cast<int>(inst.class_id);
    // 1) class_id 越界
    if (inst.class_id < 0 || inst.class_id >= cfg.nc) {
        add(out, DataError::class_id_out_of_range,
            "class_id 越界: " + std::to_string(inst.class_id) + "，合法范围 [0, " +
                std::to_string(cfg.nc) + ")",
            line, instance, cid);
        return;  // 类别未知时后续结构判定没有意义（避免误报跨种）
    }
    // 2) 关键点数量
    if (static_cast<std::int64_t>(inst.kpts.size()) != cfg.num_keypoints) {
        add(out, DataError::kpt_count_mismatch,
            "关键点数量 " + std::to_string(inst.kpts.size()) + " != " +
                std::to_string(cfg.num_keypoints) + "（KPT_SHAPE=(" +
                std::to_string(cfg.num_keypoints) + "," + std::to_string(cfg.keypoint_dim) + ")）",
            line, instance, cid);
        return;
    }
    // 3) 框合法：w/h ∈ (0,1]，cx/cy ∈ [0,1]
    const auto& b = inst.box;
    if (!is_finite(b.cx) || !is_finite(b.cy) || !is_finite(b.w) || !is_finite(b.h) ||
        b.w <= 0.0 || b.h <= 0.0 || b.w > 1.0 + kCoordTol || b.h > 1.0 + kCoordTol ||
        b.cx < -kCoordTol || b.cx > 1.0 + kCoordTol || b.cy < -kCoordTol ||
        b.cy > 1.0 + kCoordTol) {
        add(out, DataError::box_invalid,
            "框非法: cx=" + std::to_string(b.cx) + " cy=" + std::to_string(b.cy) +
                " w=" + std::to_string(b.w) + " h=" + std::to_string(b.h) +
                "（w/h 必须 > 0，框参数必须在 [0,1]）",
            line, instance, cid);
    }
    // 4) vis 取值（只接受 0/1）
    bool vis_ok = true;
    for (std::size_t i = 0; i < inst.kpts.size(); ++i) {
        const auto v = inst.kpts[i].vis;
        if (v != cfg.vis_absent && v != cfg.vis_present) {
            add(out, DataError::vis_invalid,
                "slot " + std::to_string(i) + " 的 vis=" + std::to_string(v) +
                    " 非法：本项目只接受 " + std::to_string(cfg.vis_absent) + "/" +
                    std::to_string(cfg.vis_present) + "（COCO 的 v=2 须先降为 1）",
                line, instance, cid);
            vis_ok = false;
        }
    }
    // 5) 坐标范围 + vis=0 必须写字面量 0（真源 strict_zero_padding）
    for (std::size_t i = 0; i < inst.kpts.size(); ++i) {
        const auto& p = inst.kpts[i];
        if (!is_finite(p.x) || !is_finite(p.y) || p.x < -kCoordTol ||
            p.x > 1.0 + kCoordTol || p.y < -kCoordTol || p.y > 1.0 + kCoordTol) {
            add(out, DataError::coord_invalid,
                "slot " + std::to_string(i) + " 坐标 (" + std::to_string(p.x) + ", " +
                    std::to_string(p.y) + ") 超出 [0,1]",
                line, instance, cid);
        }
        if (p.vis == cfg.vis_absent && (p.x != 0.0 || p.y != 0.0)) {
            add(out, DataError::coord_invalid,
                "slot " + std::to_string(i) + " vis=0 但坐标未写 0: (" + std::to_string(p.x) +
                    ", " + std::to_string(p.y) + ")",
                line, instance, cid);
        }
    }
    if (!vis_ok) return;

    // 6) 结构性规则：作物类无关键点；草种本类 slot 必须有点；其余 slot 必须全 0
    const std::int64_t slot = cfg.slot_of(inst.class_id);
    if (slot < 0) {
        for (std::size_t i = 0; i < inst.kpts.size(); ++i) {
            if (inst.kpts[i].vis != cfg.vis_absent) {
                add(out, DataError::crop_with_keypoints,
                    "类别 " + std::to_string(cid) + "（" + class_name(cfg, cid) +
                        "）不回归关键点（作物），vis 必须全为 " +
                        std::to_string(cfg.vis_absent) + "，但 slot " + std::to_string(i) +
                        " vis=" + std::to_string(inst.kpts[i].vis) +
                        "（芦笋出点 = 落入可打击范围，红线）",
                    line, instance, cid);
                break;
            }
        }
        return;
    }
    if (inst.kpts[static_cast<std::size_t>(slot)].vis == cfg.vis_absent) {
        add(out, DataError::cross_species_channel,
            "类别 " + std::to_string(cid) + "（" + class_name(cfg, cid) + "）必须在本类 slot " +
                std::to_string(slot) + " 上给出主茎点，vis 全为 " +
                std::to_string(cfg.vis_absent) + "（草种漏点）",
            line, instance, cid);
    }
    for (std::size_t i = 0; i < inst.kpts.size(); ++i) {
        if (static_cast<std::int64_t>(i) == slot) continue;
        if (inst.kpts[i].vis != cfg.vis_absent) {
            add(out, DataError::cross_species_channel,
                "类别 " + std::to_string(cid) + "（" + class_name(cfg, cid) +
                    "）只允许 slot " + std::to_string(slot) + " 非 0，但 slot " +
                    std::to_string(i) + " vis=" + std::to_string(inst.kpts[i].vis) +
                    "（跨种串通道：该 slot 属 class " +
                    std::to_string(cfg.class_for_slot(static_cast<std::int64_t>(i))) + "）",
                line, instance, cid);
        }
    }
}

void validate_sample(const KptSchemaConfig& cfg, const Sample& sample, int line,
                     std::vector<DataDiagnostic>& out) {
    if (sample.image.empty()) {
        add(out, DataError::parse_error, "样本缺少 image 名", line, -1, -1);
    }
    if (sample.width <= 0 || sample.height <= 0) {
        add(out, DataError::parse_error,
            "图像尺寸非法: width=" + std::to_string(sample.width) +
                " height=" + std::to_string(sample.height),
            line, -1, -1);
    }
    for (std::size_t i = 0; i < sample.instances.size(); ++i) {
        validate_instance(cfg, sample.instances[i], line, static_cast<int>(i), out);
    }
}

// ── ② YOLO-Pose txt（一行一目标，14 字段）──────────────────────────────────

Dataset parse_yolo_pose_txt(const std::string& text, const KptSchemaConfig& cfg,
                            const std::string& image, std::int64_t width,
                            std::int64_t height) {
    Dataset ds;
    Sample sample;
    sample.image = image;
    sample.width = width;
    sample.height = height;
    const std::size_t expected =
        static_cast<std::size_t>(5 + cfg.num_keypoints * cfg.keypoint_dim);

    std::istringstream in(text);
    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto fields = split_ws(line);
        if (fields.empty()) continue;  // 空行跳过（真源 read_label_file 口径）
        const int inst_idx = static_cast<int>(sample.instances.size());
        if (fields.size() != expected) {
            add(ds.diagnostics, DataError::line_field_count,
                "字段数 " + std::to_string(fields.size()) + " != " + std::to_string(expected) +
                    "（class + 4 框参数 + " + std::to_string(cfg.num_keypoints) + "×(x,y,vis)）",
                line_no, inst_idx, -1);
            continue;
        }
        double raw_cls = 0.0;
        if (!parse_double(fields[0], raw_cls)) {
            add(ds.diagnostics, DataError::parse_error,
                "class 字段无法解析: " + fields[0], line_no, inst_idx, -1);
            continue;
        }
        Instance inst;
        inst.class_id = static_cast<std::int64_t>(std::trunc(raw_cls));  // int(float(...)) 口径
        double vals[4] = {0.0, 0.0, 0.0, 0.0};
        bool ok = true;
        for (int k = 0; k < 4; ++k) {
            if (!parse_double(fields[1 + static_cast<std::size_t>(k)], vals[k])) {
                add(ds.diagnostics, DataError::parse_error,
                    "框参数无法解析: " + fields[1 + static_cast<std::size_t>(k)], line_no,
                    inst_idx, static_cast<int>(inst.class_id));
                ok = false;
                break;
            }
        }
        if (!ok) continue;
        inst.box = Box{vals[0], vals[1], vals[2], vals[3]};
        inst.kpts.resize(static_cast<std::size_t>(cfg.num_keypoints));
        for (std::int64_t k = 0; k < cfg.num_keypoints && ok; ++k) {
            const std::size_t base = 5 + static_cast<std::size_t>(k * cfg.keypoint_dim);
            double x = 0.0, y = 0.0, v = 0.0;
            if (!parse_double(fields[base + 0], x) || !parse_double(fields[base + 1], y) ||
                !parse_double(fields[base + 2], v)) {
                add(ds.diagnostics, DataError::parse_error,
                    "slot " + std::to_string(k) + " 的关键点字段无法解析", line_no, inst_idx,
                    static_cast<int>(inst.class_id));
                ok = false;
                break;
            }
            if (v != std::trunc(v)) {
                add(ds.diagnostics, DataError::vis_invalid,
                    "slot " + std::to_string(k) + " 的 vis 非整数: " + std::to_string(v),
                    line_no, inst_idx, static_cast<int>(inst.class_id));
                ok = false;
                break;
            }
            inst.kpts[static_cast<std::size_t>(k)] =
                Point{x, y, static_cast<std::int64_t>(v)};
        }
        if (!ok) continue;
        // 逐实例结构校验：行号 = 该实例所在 txt 行（确定性定位）
        validate_instance(cfg, inst, line_no, inst_idx, ds.diagnostics);
        sample.instances.push_back(std::move(inst));
    }
    validate_sample(cfg, sample, -1, ds.diagnostics);
    ds.samples.push_back(std::move(sample));
    return ds;
}

// ── ① NDJSON ───────────────────────────────────────────────────────────────

Dataset parse_ndjson(const std::string& text, const KptSchemaConfig& cfg) {
    Dataset ds;
    std::istringstream in(text);
    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        nlohmann::json j;
        try {
            j = nlohmann::json::parse(line);
        } catch (const std::exception& e) {
            add(ds.diagnostics, DataError::parse_error,
                std::string("JSON 解析失败: ") + e.what(), line_no, -1, -1);
            continue;
        }
        if (!j.is_object()) {
            add(ds.diagnostics, DataError::parse_error, "NDJSON 行必须是 JSON 对象", line_no, -1,
                -1);
            continue;
        }
        Sample s;
        s.image = j.value("image", std::string());
        s.width = j.value("width", static_cast<std::int64_t>(0));
        s.height = j.value("height", static_cast<std::int64_t>(0));
        auto it = j.find("instances");
        if (it != j.end() && it->is_array()) {
            for (const auto& ji : *it) {
                Instance inst;
                inst.class_id = ji.value("class_id", static_cast<std::int64_t>(-1));
                auto bx = ji.find("box");
                if (bx != ji.end()) {
                    if (bx->is_array() && bx->size() == 4) {
                        inst.box.cx = (*bx)[0].get<double>();
                        inst.box.cy = (*bx)[1].get<double>();
                        inst.box.w = (*bx)[2].get<double>();
                        inst.box.h = (*bx)[3].get<double>();
                    } else if (bx->is_object()) {
                        inst.box.cx = bx->value("cx", 0.0);
                        inst.box.cy = bx->value("cy", 0.0);
                        inst.box.w = bx->value("w", 0.0);
                        inst.box.h = bx->value("h", 0.0);
                    }
                }
                auto kp = ji.find("kpts");
                if (kp != ji.end() && kp->is_array()) {
                    for (const auto& pk : *kp) {
                        if (pk.is_array() && pk.size() >= 3) {
                            inst.kpts.push_back(Point{pk[0].get<double>(),
                                                      pk[1].get<double>(),
                                                      pk[2].get<std::int64_t>()});
                        } else {
                            add(ds.diagnostics, DataError::kpt_count_mismatch,
                                "kpts 元素必须是 [x,y,vis]", line_no,
                                static_cast<int>(s.instances.size()),
                                static_cast<int>(inst.class_id));
                            break;
                        }
                    }
                }
                s.instances.push_back(std::move(inst));
            }
        }
        validate_sample(cfg, s, line_no, ds.diagnostics);
        ds.samples.push_back(std::move(s));
    }
    return ds;
}

Dataset parse_ndjson_file(const std::string& path, const KptSchemaConfig& cfg) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        Dataset ds;
        add(ds.diagnostics, DataError::parse_error, "无法打开文件: " + path, -1, -1, -1);
        return ds;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse_ndjson(ss.str(), cfg);
}

// ── ③ COCO-Pose ────────────────────────────────────────────────────────────

Dataset parse_coco_pose(const std::string& text, const KptSchemaConfig& cfg) {
    Dataset ds;
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(text);
    } catch (const std::exception& e) {
        add(ds.diagnostics, DataError::parse_error,
            std::string("COCO JSON 解析失败: ") + e.what(), -1, -1, -1);
        return ds;
    }
    auto images_it = j.find("images");
    auto anns_it = j.find("annotations");
    if (!j.is_object() || images_it == j.end() || !images_it->is_array()) {
        add(ds.diagnostics, DataError::parse_error, "COCO 缺少 images[]", -1, -1, -1);
        return ds;
    }
    std::map<std::int64_t, std::size_t> by_id;
    for (const auto& im : *images_it) {
        Sample s;
        s.image = im.value("file_name", std::string());
        s.width = im.value("width", static_cast<std::int64_t>(0));
        s.height = im.value("height", static_cast<std::int64_t>(0));
        const std::int64_t id = im.value("id", static_cast<std::int64_t>(-1));
        by_id[id] = ds.samples.size();
        ds.samples.push_back(std::move(s));
    }
    if (anns_it == j.end() || !anns_it->is_array()) {
        add(ds.diagnostics, DataError::parse_error, "COCO 缺少 annotations[]", -1, -1, -1);
        return ds;
    }
    int ann_idx = 0;
    for (const auto& a : *anns_it) {
        const std::int64_t img_id = a.value("image_id", static_cast<std::int64_t>(-1));
        auto hit = by_id.find(img_id);
        if (hit == by_id.end()) {
            add(ds.diagnostics, DataError::parse_error,
                "annotation 的 image_id " + std::to_string(img_id) + " 不在 images[] 中", -1,
                ann_idx, -1);
            ++ann_idx;
            continue;
        }
        Sample& s = ds.samples[hit->second];
        const int inst_idx = static_cast<int>(s.instances.size());
        Instance inst;
        const std::int64_t cat = a.value("category_id", static_cast<std::int64_t>(-1));
        inst.class_id = cfg.class_for_coco_category(cat);
        if (inst.class_id < 0) {
            add(ds.diagnostics, DataError::class_id_out_of_range,
                "COCO category_id " + std::to_string(cat) + " 未映射到任何类别（配置 coco_category_ids）",
                -1, inst_idx, -1);
            ++ann_idx;
            continue;
        }
        auto bb = a.find("bbox");
        if (bb != a.end() && bb->is_array() && bb->size() == 4 && s.width > 0 && s.height > 0) {
            const double x = (*bb)[0].get<double>();
            const double y = (*bb)[1].get<double>();
            const double w = (*bb)[2].get<double>();
            const double h = (*bb)[3].get<double>();
            inst.box.cx = (x + w / 2.0) / static_cast<double>(s.width);
            inst.box.cy = (y + h / 2.0) / static_cast<double>(s.height);
            inst.box.w = w / static_cast<double>(s.width);
            inst.box.h = h / static_cast<double>(s.height);
        }
        auto kp = a.find("keypoints");
        if (kp != a.end() && kp->is_array()) {
            const std::size_t need =
                static_cast<std::size_t>(cfg.num_keypoints * cfg.keypoint_dim);
            if (kp->size() != need) {
                add(ds.diagnostics, DataError::kpt_count_mismatch,
                    "COCO keypoints 扁平长度 " + std::to_string(kp->size()) + " != " +
                        std::to_string(need) + "（num_keypoints=" +
                        std::to_string(cfg.num_keypoints) + "，每组 3）",
                    -1, inst_idx, static_cast<int>(inst.class_id));
                ++ann_idx;
                continue;
            }
            for (std::int64_t k = 0; k < cfg.num_keypoints; ++k) {
                const double px = (*kp)[static_cast<std::size_t>(3 * k + 0)].get<double>();
                const double py = (*kp)[static_cast<std::size_t>(3 * k + 1)].get<double>();
                const double pv = (*kp)[static_cast<std::size_t>(3 * k + 2)].get<double>();
                std::int64_t vis = static_cast<std::int64_t>(std::trunc(pv));
                if (pv != std::trunc(pv) || vis < 0 || vis > 2) {
                    add(ds.diagnostics, DataError::vis_invalid,
                        "COCO slot " + std::to_string(k) + " 的 vis=" + std::to_string(pv) +
                            " 非法（只接受 0/1/2）",
                        -1, inst_idx, static_cast<int>(inst.class_id));
                    vis = 0;
                } else if (vis == 2) {
                    vis = cfg.vis_present;  // 真源 §7.3：v=2 降级为 1（不是降为 0）
                }
                inst.kpts.push_back(Point{
                    s.width > 0 ? px / static_cast<double>(s.width) : px,
                    s.height > 0 ? py / static_cast<double>(s.height) : py, vis});
            }
        }
        validate_instance(cfg, inst, -1, inst_idx, ds.diagnostics);
        s.instances.push_back(std::move(inst));
        ++ann_idx;
    }
    return ds;
}

// ── NDJSON 序列化（6 位小数、确定性字节）──────────────────────────────────

namespace {

std::string fmt6(double v) {
    const std::int64_t m = to_micro(v);
    const std::string sign = m < 0 ? "-" : "";
    const auto a = static_cast<std::uint64_t>(m < 0 ? -m : m);
    std::string frac = std::to_string(a % 1000000u);
    frac = std::string(6 - std::min<std::size_t>(6, frac.size()), '0') + frac;
    return sign + std::to_string(a / 1000000u) + "." + frac;
}

std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c;
        }
    }
    return out;
}

}  // namespace

std::string to_ndjson_line(const Sample& s) {
    std::string out = "{\"image\":\"" + json_escape(s.image) + "\",\"width\":" +
                      std::to_string(s.width) + ",\"height\":" + std::to_string(s.height) +
                      ",\"instances\":[";
    for (std::size_t i = 0; i < s.instances.size(); ++i) {
        const auto& inst = s.instances[i];
        if (i) out += ",";
        out += "{\"class_id\":" + std::to_string(inst.class_id) + ",\"box\":[" +
               fmt6(inst.box.cx) + "," + fmt6(inst.box.cy) + "," + fmt6(inst.box.w) + "," +
               fmt6(inst.box.h) + "],\"kpts\":[";
        for (std::size_t k = 0; k < inst.kpts.size(); ++k) {
            if (k) out += ",";
            out += "[" + fmt6(inst.kpts[k].x) + "," + fmt6(inst.kpts[k].y) + "," +
                   std::to_string(inst.kpts[k].vis) + "]";
        }
        out += "]}";
    }
    out += "]}";
    return out;
}

std::string to_ndjson(const std::vector<Sample>& samples) {
    std::string out;
    for (const auto& s : samples) {
        out += to_ndjson_line(s);
        out += "\n";
    }
    return out;
}

std::vector<float> instance_kpt_mask(const KptSchemaConfig& cfg, const Instance& inst) {
    std::vector<float> mask(
        static_cast<std::size_t>(std::max<std::int64_t>(cfg.keypoint_dim * cfg.num_keypoints, 0)),
        0.0f);
    const std::int64_t slot = cfg.slot_of(inst.class_id);
    if (slot < 0) return mask;  // 作物类：结构上无关键点 ⇒ 整行 0
    if (static_cast<std::int64_t>(inst.kpts.size()) != cfg.num_keypoints) return mask;
    if (inst.kpts[static_cast<std::size_t>(slot)].vis != cfg.vis_present) return mask;  // 无标注
    const std::size_t base = static_cast<std::size_t>(slot * cfg.keypoint_dim);
    for (std::int64_t k = 0; k < cfg.keypoint_dim && base + static_cast<std::size_t>(k) < mask.size();
         ++k) {
        mask[base + static_cast<std::size_t>(k)] = 1.0f;
    }
    return mask;
}

}  // namespace AI::neural_network::v3::data

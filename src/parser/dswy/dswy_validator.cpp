/// @file dswy_validator.cpp
/// @brief DSWY_data_json 校验器实现（协议 §8 的 V1 至 V12）

#include "parser/dswy/dswy_validator.h"

#include <map>
#include <set>
#include <string>

namespace parser::dswy {
namespace {

void add_issue(validation_report& report, rule_id rule, const std::string& message,
               bool warning = false) {
    validation_issue issue;
    issue.rule = rule;
    issue.is_warning = warning;
    issue.message = message;
    report.issues.push_back(std::move(issue));
}

const std::map<int, const category*>& category_index(const dataset& data) {
    static thread_local std::map<int, const category*> index;
    index.clear();
    for (const auto& cat : data.categories) {
        index.emplace(cat.id, &cat);
    }
    return index;
}

const std::map<int, const image*>& image_index(const dataset& data) {
    static thread_local std::map<int, const image*> index;
    index.clear();
    for (const auto& img : data.images) {
        index.emplace(img.id, &img);
    }
    return index;
}

const std::map<int, const annotation*>& annotation_index(const dataset& data) {
    static thread_local std::map<int, const annotation*> index;
    index.clear();
    for (const auto& ann : data.annotations) {
        index.emplace(ann.id, &ann);
    }
    return index;
}

const std::map<int, const video*>& video_index(const dataset& data) {
    static thread_local std::map<int, const video*> index;
    index.clear();
    for (const auto& vid : data.videos) {
        index.emplace(vid.id, &vid);
    }
    return index;
}

const std::map<int, const keypoint_type*>& keypoint_type_index(const dataset& data) {
    static thread_local std::map<int, const keypoint_type*> index;
    index.clear();
    for (const auto& type : data.keypoint_types) {
        index.emplace(type.id, &type);
    }
    return index;
}

bool is_unique_ids(const std::vector<int>& ids) {
    std::set<int> seen;
    for (int id : ids) {
        if (!seen.insert(id).second) {
            return false;
        }
    }
    return true;
}

std::size_t count_positive(const std::vector<double>& keypoints) {
    std::size_t count = 0;
    for (std::size_t i = 2; i < keypoints.size(); i += 3) {
        if (static_cast<int>(keypoints[i]) > 0) {
            ++count;
        }
    }
    return count;
}

double polygon_area(const std::vector<double>& poly) {
    double area = 0.0;
    for (std::size_t i = 0; i + 1 < poly.size(); i += 2) {
        std::size_t next = (i + 2) % poly.size();
        area += poly[i] * poly[next + 1] - poly[next] * poly[i + 1];
    }
    return area / 2.0;
}

void validate_v1(const dataset& data, validation_report& report) {
    if (!data.has_info) {
        add_issue(report, rule_id::v1, "缺少 info 表");
    }
    if (!data.has_categories) {
        add_issue(report, rule_id::v1, "缺少 categories 表");
    }
    if (!data.has_images) {
        add_issue(report, rule_id::v1, "缺少 images 表");
    }
    if (!data.has_annotations) {
        add_issue(report, rule_id::v1, "缺少 annotations 表");
    }
}

void validate_v2(const dataset& data, validation_report& report) {
    if (data.is_legacy) {
        return;
    }
    if (!data.info_data.has_protocol) {
        add_issue(report, rule_id::v2, "DSWY 文件缺少 info.protocol");
        return;
    }
    if (data.info_data.protocol != kProtocolName) {
        add_issue(report, rule_id::v2, "info.protocol 不是 DSWY_data_json");
    }
    if (!is_supported_version(data.info_data.protocol_version)) {
        add_issue(report, rule_id::v2, "info.protocol_version 不可识别");
    }
}

void validate_v3(const dataset& data, validation_report& report) {
    auto check = [&](const char* name, const std::vector<int>& ids) {
        if (!is_unique_ids(ids)) {
            add_issue(report, rule_id::v3, std::string(name) + " id 不唯一");
        }
    };
    std::vector<int> ids;
    ids.reserve(data.categories.size());
    for (const auto& c : data.categories) ids.push_back(c.id);
    check("categories", ids);
    ids.clear();
    for (const auto& v : data.videos) ids.push_back(v.id);
    check("videos", ids);
    ids.clear();
    for (const auto& i : data.images) ids.push_back(i.id);
    check("images", ids);
    ids.clear();
    for (const auto& a : data.annotations) ids.push_back(a.id);
    check("annotations", ids);
    ids.clear();
    for (const auto& k : data.keypoint_types) ids.push_back(k.id);
    check("keypoint_types", ids);
    ids.clear();
    for (const auto& g : data.generic_keypoints) ids.push_back(g.id);
    check("generic_keypoints", ids);
}

void validate_v4(const dataset& data, validation_report& report) {
    const auto& imgs = image_index(data);
    const auto& cats = category_index(data);
    const auto& vids = video_index(data);
    const auto& anns = annotation_index(data);
    const auto& types = keypoint_type_index(data);

    for (const auto& ann : data.annotations) {
        if (imgs.find(ann.image_id) == imgs.end()) {
            add_issue(report, rule_id::v4, "annotation.image_id 无法解析");
        }
        if (cats.find(ann.category_id) == cats.end()) {
            add_issue(report, rule_id::v4, "annotation.category_id 无法解析");
        }
    }
    for (const auto& img : data.images) {
        if (img.has_video_id && vids.find(img.video_id) == vids.end()) {
            add_issue(report, rule_id::v4, "image.video_id 无法解析");
        }
    }
    for (const auto& point : data.generic_keypoints) {
        if (imgs.find(point.image_id) == imgs.end()) {
            add_issue(report, rule_id::v4, "generic.image_id 无法解析");
        }
        if (point.has_annotation_id && anns.find(point.annotation_id) == anns.end()) {
            add_issue(report, rule_id::v4, "generic.annotation_id 无法解析");
        }
        if (types.find(point.type_id) == types.end()) {
            add_issue(report, rule_id::v4, "generic.type_id 无法解析");
        }
    }
}

void validate_v5(const dataset& data, validation_report& report) {
    const auto& cats = category_index(data);
    for (const auto& ann : data.annotations) {
        const auto& kps = ann.keypoints;
        if (!kps.empty() && kps.size() % 3 != 0) {
            add_issue(report, rule_id::v5, "keypoints 长度不是 3 的倍数");
            continue;
        }
        auto it = cats.find(ann.category_id);
        const bool declared =
            it != cats.end() && !it->second->keypoints.empty();
        if (declared) {
            // 类别声明了 keypoints：长度必须精确 == 3*槽位数（空数组/缺省也报，
            // 不能靠空数组跳过判绿）。
            const std::size_t expected = 3 * it->second->keypoints.size();
            if (kps.size() != expected) {
                add_issue(report, rule_id::v5, "keypoints 长度与类别槽位数不符");
            }
        } else if (!kps.empty() && count_positive(kps) > 0) {
            // 类别未声明 keypoints：keypoints 缺省或全零占位（文件2 式占位容忍）。
            add_issue(report, rule_id::v5,
                      "类别未声明 keypoints 但存在 v>0 的所属关键点（keypoints 必须缺省或全零）");
        }
    }
}

void validate_v6(const dataset& data, validation_report& report) {
    const auto& cats = category_index(data);
    for (const auto& ann : data.annotations) {
        if (effective_protect(ann, data)) {
            continue;
        }
        auto it = cats.find(ann.category_id);
        if (it == cats.end() || it->second->keypoints.empty()) {
            continue;
        }
        // V6 文本：effective_protect=false 且类别声明了 keypoints 的 annotation，
        // v>0 恰为 1。缺省/空 keypoints 的 v>0 数为 0 ⇒ 同样报 V6（不得用空数组
        // 跳过判绿）。
        const std::size_t positive = count_positive(ann.keypoints);
        if (positive > 1) {
            add_issue(report, rule_id::v6, "所属关键点 v>0 数量超过 1");
        } else if (positive == 0) {
            add_issue(report, rule_id::v6, "非保护框必须恰有一个所属关键点");
        }
    }
}

void validate_v7(const dataset& data, validation_report& report) {
    for (const auto& ann : data.annotations) {
        if (!effective_protect(ann, data) || ann.keypoints.empty()) {
            continue;
        }
        if (count_positive(ann.keypoints) > 0) {
            add_issue(report, rule_id::v7, "保护框内不允许存在 v>0 的所属关键点");
        }
    }
}

void validate_v8(const dataset& data, validation_report& report) {
    for (const auto& ann : data.annotations) {
        for (std::size_t i = 2; i < ann.keypoints.size(); i += 3) {
            const int v = static_cast<int>(ann.keypoints[i]);
            if (v < 0 || v > 2) {
                add_issue(report, rule_id::v8, "所属关键点 v 不在 0 至 2");
                continue;
            }
            if (v == 0 && (ann.keypoints[i - 2] != 0.0 || ann.keypoints[i - 1] != 0.0)) {
                add_issue(report, rule_id::v8, "所属关键点 v=0 但坐标非 0");
            }
        }
    }
    for (const auto& point : data.generic_keypoints) {
        const int v = static_cast<int>(point.v);
        if (v < 0 || v > 2) {
            add_issue(report, rule_id::v8, "通识关键点 v 不在 0 至 2");
            continue;
        }
        if (point.v == visibility::absent && (point.x != 0.0 || point.y != 0.0)) {
            add_issue(report, rule_id::v8, "通识关键点 v=0 但坐标非 0");
        }
    }
}

void validate_v9(const dataset& data, validation_report& report) {
    const auto& vids = video_index(data);
    if (data.videos.empty()) {
        for (const auto& img : data.images) {
            if (img.has_video_id || img.has_frame_index) {
                add_issue(report, rule_id::v9, "videos 为空但存在帧条目");
            }
        }
        return;
    }
    for (const auto& img : data.images) {
        if (!img.has_video_id && !img.has_frame_index) {
            continue;
        }
        if (!img.has_video_id || !img.has_frame_index) {
            add_issue(report, rule_id::v9, "video_id 与 frame_index 未成对出现");
            continue;
        }
        auto it = vids.find(img.video_id);
        if (it == vids.end()) {
            add_issue(report, rule_id::v9, "帧条目的 video_id 无法解析");
            continue;
        }
        const video& vid = *it->second;
        if (img.frame_index < 0 || (vid.frame_count >= 0 &&
                                    img.frame_index >= vid.frame_count)) {
            add_issue(report, rule_id::v9, "frame_index 越界");
        }
        if (img.file_name != vid.file_name) {
            add_issue(report, rule_id::v9, "帧条目 file_name 与视频不一致");
        }
        if (img.width != vid.width || img.height != vid.height) {
            add_issue(report, rule_id::v9, "帧条目尺寸与视频不一致");
        }
    }
}

void validate_v10(const dataset& data, validation_report& report) {
    if (data.generic_keypoints.empty()) {
        return;
    }
    if (!data.has_keypoint_types || data.keypoint_types.empty()) {
        add_issue(report, rule_id::v10, "存在通识关键点但缺少 keypoint_types 表");
    }
    const auto& anns = annotation_index(data);
    const auto& types = keypoint_type_index(data);
    for (const auto& point : data.generic_keypoints) {
        if (types.find(point.type_id) == types.end()) {
            add_issue(report, rule_id::v10, "通识关键点 type_id 无法解析");
        }
        if (point.has_annotation_id) {
            auto it = anns.find(point.annotation_id);
            if (it == anns.end()) {
                add_issue(report, rule_id::v10, "通识关键点 annotation_id 无法解析");
            } else if (it->second->image_id != point.image_id) {
                add_issue(report, rule_id::v10,
                          "annotation 级通识点的 image_id 与 annotation 不一致");
            }
        }
    }
}

void validate_v11(const dataset& data, validation_report& report) {
    const auto& imgs = image_index(data);
    for (const auto& ann : data.annotations) {
        const segmentation& seg = ann.segment;
        if (seg.kind == segmentation_kind::polygon) {
            for (const auto& poly : seg.polygons) {
                if (poly.size() < 6 || poly.size() % 2 != 0) {
                    add_issue(report, rule_id::v11, "polygon 顶点数必须至少 3 且坐标为偶数个");
                }
            }
        } else if (seg.kind == segmentation_kind::rle) {
            auto it = imgs.find(ann.image_id);
            if (it == imgs.end()) {
                add_issue(report, rule_id::v11, "RLE 所属 image 无法解析");
                continue;
            }
            const std::vector<int> expected = {it->second->height, it->second->width};
            if (seg.rle_size != expected) {
                add_issue(report, rule_id::v11, "RLE size 与图像尺寸不一致");
            }
        }
    }
}

void validate_v12(const dataset& data, validation_report& report) {
    const auto& imgs = image_index(data);
    for (const auto& ann : data.annotations) {
        if (ann.segment.kind == segmentation_kind::none) {
            continue;
        }
        double computed = 0.0;
        if (ann.segment.kind == segmentation_kind::polygon) {
            for (const auto& poly : ann.segment.polygons) {
                computed += polygon_area(poly);
            }
            if (computed < 0) {
                computed = -computed;
            }
        } else {
            continue;
        }
        const double diff = computed - ann.area;
        if (diff < 0 ? -diff > 1.0 : diff > 1.0) {
            add_issue(report, rule_id::v12, "area 与分割面积不一致（提示级）", true);
        }
    }
}

} // namespace

bool validation_report::has_error() const {
    for (const auto& issue : issues) {
        if (!issue.is_warning) {
            return true;
        }
    }
    return false;
}

bool validation_report::has_warning() const {
    for (const auto& issue : issues) {
        if (issue.is_warning) {
            return true;
        }
    }
    return false;
}

std::string validation_report::to_string() const {
    std::string out;
    for (const auto& issue : issues) {
        if (!out.empty()) {
            out += "\n";
        }
        out += rule_name(issue.rule) + ": " + issue.message;
    }
    return out;
}

std::string rule_name(rule_id rule) {
    switch (rule) {
        case rule_id::v1: return "V1";
        case rule_id::v2: return "V2";
        case rule_id::v3: return "V3";
        case rule_id::v4: return "V4";
        case rule_id::v5: return "V5";
        case rule_id::v6: return "V6";
        case rule_id::v7: return "V7";
        case rule_id::v8: return "V8";
        case rule_id::v9: return "V9";
        case rule_id::v10: return "V10";
        case rule_id::v11: return "V11";
        case rule_id::v12: return "V12";
        default: return "未知规则";
    }
}

bool is_supported_version(std::string_view version) {
    return version == kProtocolVersion;
}

validation_report validate(const dataset& data) {
    validation_report report;
    validate_v1(data, report);
    validate_v2(data, report);
    validate_v3(data, report);
    validate_v4(data, report);
    validate_v5(data, report);
    validate_v6(data, report);
    validate_v7(data, report);
    validate_v8(data, report);
    validate_v9(data, report);
    validate_v10(data, report);
    validate_v11(data, report);
    validate_v12(data, report);
    return report;
}

validation_report validate_rule(const dataset& data, rule_id rule) {
    validation_report report;
    switch (rule) {
        case rule_id::v1: validate_v1(data, report); break;
        case rule_id::v2: validate_v2(data, report); break;
        case rule_id::v3: validate_v3(data, report); break;
        case rule_id::v4: validate_v4(data, report); break;
        case rule_id::v5: validate_v5(data, report); break;
        case rule_id::v6: validate_v6(data, report); break;
        case rule_id::v7: validate_v7(data, report); break;
        case rule_id::v8: validate_v8(data, report); break;
        case rule_id::v9: validate_v9(data, report); break;
        case rule_id::v10: validate_v10(data, report); break;
        case rule_id::v11: validate_v11(data, report); break;
        case rule_id::v12: validate_v12(data, report); break;
        default: break;
    }
    return report;
}

} // namespace parser::dswy

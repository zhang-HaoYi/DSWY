/// @file dswy_flags.cpp
/// @brief DSWY 与文件2 口径的可见性 flag 翻转实现

#include "parser/dswy/dswy_flags.h"

namespace parser::dswy {

int flip_visibility_value(int value) {
    if (value == 1) {
        return 2;
    }
    if (value == 2) {
        return 1;
    }
    return value;
}

visibility flip_visibility(visibility v) {
    return static_cast<visibility>(flip_visibility_value(static_cast<int>(v)));
}

void flip_dataset_flags(dataset& data) {
    for (auto& ann : data.annotations) {
        for (std::size_t i = 2; i < ann.keypoints.size(); i += 3) {
            ann.keypoints[i] = static_cast<double>(
                flip_visibility_value(static_cast<int>(ann.keypoints[i])));
        }
    }
    for (auto& point : data.generic_keypoints) {
        point.v = flip_visibility(point.v);
    }
}

void flip_json_flags(json::json_value& root) {
    if (!root.is_object()) {
        return;
    }
    const json::json_value& cref = root;

    if (cref["annotations"].is_array()) {
        json::json_value& anns = root["annotations"];
        for (std::size_t i = 0; i < anns.size(); ++i) {
            json::json_value& ann = anns[i];
            if (!ann.is_object()) {
                continue;
            }
            const json::json_value& ann_cref = ann;
            if (!ann_cref["keypoints"].is_array()) {
                continue;
            }
            json::json_value& kps = ann["keypoints"];
            const json::json_value& kps_cref = kps;
            for (std::size_t k = 2; k < kps_cref.size(); k += 3) {
                if (kps_cref[k].is_number()) {
                    kps[k] = json::json_value(
                        flip_visibility_value(kps_cref[k].as_int()));
                }
            }
        }
    }

    if (cref["generic_keypoints"].is_array()) {
        json::json_value& points = root["generic_keypoints"];
        for (std::size_t i = 0; i < points.size(); ++i) {
            json::json_value& point = points[i];
            if (!point.is_object()) {
                continue;
            }
            const json::json_value& point_cref = point;
            if (!point_cref["v"].is_number()) {
                continue;
            }
            point["v"] = json::json_value(flip_visibility_value(point_cref["v"].as_int()));
        }
    }
}

} // namespace parser::dswy

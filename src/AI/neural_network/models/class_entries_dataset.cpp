// class_entries_dataset.cpp - 数据集元数据 -> 类别条目实现
//
// 对接口见 include/AI/neural_network/models/class_entries_dataset.h。

#include "AI/neural_network/models/class_entries_dataset.h"

#include "AI/neural_network/data/dswy_dataset.h"

#include <utility>

namespace AI::neural_network {

ClassEntries class_entries_from_dataset(const data::Dataset& dataset) {
    ClassEntries out;
    if (const auto* dswy = dynamic_cast<const data::DswyDataset*>(&dataset)) {
        const data::DswyMeta& meta = dswy->meta();
        const bool shape_valid = meta.kpt_shape.size() == 2 && meta.kpt_shape[0] >= 1 &&
            meta.kpt_shape[1] == 3;
        if (shape_valid) out.kpt_shape = meta.kpt_shape;
        if (!meta.categories.empty()) {
            out.entries.reserve(meta.categories.size());
            for (const auto& cat : meta.categories) {
                ClassEntry e;
                e.name = cat.name;
                e.protected_flag = cat.protected_flag;
                e.keypoint_slot = (!cat.protected_flag && shape_valid) ? cat.keypoint_slot : -1;
                out.entries.push_back(std::move(e));
            }
            return out;
        }
    }
    for (const auto& name : dataset.class_names()) {
        ClassEntry e;
        e.name = name;
        out.entries.push_back(std::move(e));
    }
    return out;
}

}  // namespace AI::neural_network

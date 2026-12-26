// examples/model/run/pose_spec_from_entries.cpp
// pose 事实 + class 条目槽位 -> head spec 实现（对接口见 pose_spec_from_entries.h）。

#include "run/pose_spec_from_entries.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace app {

mylib::result<AI::neural_network::v3::HeadSpec> pose_head_spec_from_entries(
    std::int64_t nc, const AI::neural_network::v3::PoseFacts& facts,
    const AI::neural_network::ClassEntries& entries) {
    namespace v3 = AI::neural_network::v3;
    if (!facts.present) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument, "IR 无 pose 事实");
    }
    if (nc <= 0) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument, "运行时类别数 nc 必须 > 0");
    }
    if (entries.entries.size() != static_cast<std::size_t>(nc)) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "类条目数 " + std::to_string(entries.entries.size()) + " 与运行时类别数 " +
                std::to_string(nc) + " 不一致");
    }
    if (!entries.has_keypoint_metadata()) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument, "类条目无 kpt_shape 元数据");
    }
    if (facts.kpt_shape.empty() || facts.kpt_shape.size() < 1) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument, "IR pose 事实 kpt_shape 为空");
    }
    const int k = entries.keypoint_count();
    if (k <= 0) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument, "类条目 kpt_shape[0] 必须 > 0");
    }
    if (static_cast<std::int64_t>(k) != facts.kpt_shape[0]) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "类条目 kpt_shape[0]=" + std::to_string(k) + " 与模型 pose 事实 kpt_shape[0]=" +
                std::to_string(facts.kpt_shape[0]) + " 不一致");
    }
    if (facts.kpt_channels != 3 * static_cast<std::int64_t>(k)) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "IR pose 事实 kpt_channels=" + std::to_string(facts.kpt_channels) +
                " 与 3*kpt_shape[0]=" + std::to_string(3 * k) + " 不一致");
    }

    v3::HeadSpec spec;
    spec.kind = "kpt";
    spec.branch_node = facts.head_node;
    spec.num_classes = nc;
    spec.reg_max = 16;
    spec.branch_depth = 1;
    spec.strides = {8, 16, 32};
    spec.embed_dim = 0;
    spec.class_species.assign(static_cast<std::size_t>(nc), -1);

    std::int64_t crop_species = -1;
    std::map<int, std::int64_t> slot_species;
    for (std::int64_t c = 0; c < nc; ++c) {
        const AI::neural_network::ClassEntry& entry =
            entries.entries[static_cast<std::size_t>(c)];
        if (entry.protected_flag) {
            if (crop_species < 0) {
                v3::SpeciesKpt crop;
                crop.name = "protected";
                crop.keypoints = 0;
                crop.crop = true;
                crop.slot = -1;
                spec.species.push_back(crop);
                crop_species = static_cast<std::int64_t>(spec.species.size() - 1);
            }
            spec.class_species[static_cast<std::size_t>(c)] = crop_species;
            continue;
        }
        if (entry.keypoint_slot < 0) continue;
        if (entry.keypoint_slot >= k) {
            return mylib::result<v3::HeadSpec>::failure(
                mylib::error_code::invalid_argument,
                "类别 " + std::to_string(c) + " 的槽位 " +
                    std::to_string(entry.keypoint_slot) + " 超出 kpt_shape[0]=" +
                    std::to_string(k));
        }
        auto it = slot_species.find(entry.keypoint_slot);
        if (it == slot_species.end()) {
            v3::SpeciesKpt sp;
            sp.name = "slot_" + std::to_string(entry.keypoint_slot);
            sp.keypoints = 1;
            sp.crop = false;
            sp.slot = entry.keypoint_slot;
            spec.species.push_back(sp);
            const auto idx = static_cast<std::int64_t>(spec.species.size() - 1);
            it = slot_species.emplace(entry.keypoint_slot, idx).first;
        }
        spec.class_species[static_cast<std::size_t>(c)] = it->second;
    }

    const auto lay = v3::derive_head_layout(spec);
    if (!lay.ok()) {
        return mylib::result<v3::HeadSpec>::failure(lay.error(), lay.message());
    }
    if (lay.value().kpt_channels != facts.kpt_channels) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "类条目槽位派生 kpt_channels=" + std::to_string(lay.value().kpt_channels) +
                " 与模型 pose 事实 kpt_channels=" + std::to_string(facts.kpt_channels) +
                " 不一致（空槽位无法覆盖模型输出通道）");
    }
    return mylib::result<v3::HeadSpec>::success(std::move(spec));
}

}  // namespace app

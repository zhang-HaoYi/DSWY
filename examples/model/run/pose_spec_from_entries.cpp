// examples/model/run/pose_spec_from_entries.cpp
// pose 事实 + class 条目槽位 -> head spec 实现（对接口见 pose_spec_from_entries.h）。

#include "run/pose_spec_from_entries.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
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

    // 物种：有保护类则建一个 crop 物种；全部 K 个槽位各建一个显式 slot 物种
    // （未占用槽位作为 padding 计入 kpt_channels，与训练侧 DSWY 槽位口径一致）。
    std::int64_t crop_species = -1;
    const bool has_protected = std::any_of(
        entries.entries.begin(), entries.entries.end(),
        [](const AI::neural_network::ClassEntry& e) { return e.protected_flag; });
    if (has_protected) {
        v3::SpeciesKpt crop;
        crop.name = "protected";
        crop.keypoints = 0;
        crop.crop = true;
        crop.slot = -1;
        spec.species.push_back(crop);
        crop_species = static_cast<std::int64_t>(spec.species.size() - 1);
    }
    std::vector<std::int64_t> slot_species(static_cast<std::size_t>(k), -1);
    for (int s = 0; s < k; ++s) {
        v3::SpeciesKpt sp;
        sp.name = "slot_" + std::to_string(s);
        sp.keypoints = 1;
        sp.crop = false;
        sp.slot = s;
        spec.species.push_back(sp);
        slot_species[static_cast<std::size_t>(s)] =
            static_cast<std::int64_t>(spec.species.size() - 1);
    }

    bool any_slot_class = false;
    for (std::int64_t c = 0; c < nc; ++c) {
        const AI::neural_network::ClassEntry& entry =
            entries.entries[static_cast<std::size_t>(c)];
        if (entry.protected_flag) {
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
        spec.class_species[static_cast<std::size_t>(c)] =
            slot_species[static_cast<std::size_t>(entry.keypoint_slot)];
        any_slot_class = true;
    }
    if (!any_slot_class) {
        return mylib::result<v3::HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "类条目没有任何非保护类的有效槽位映射（无法绑定关键点通道）");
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

bool pose_entries_have_slot_metadata(
    const AI::neural_network::ClassEntries& entries) {
    if (!entries.has_keypoint_metadata()) return false;
    for (const auto& e : entries.entries) {
        if (!e.protected_flag && e.keypoint_slot >= 0) return true;
    }
    return false;
}

}  // namespace app

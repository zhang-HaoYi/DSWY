// target_adapter.cpp - V3 T9 前置：全局 slot → 本类 j=0 压缩适配器实现
//
// 单一公式：j = slot - class_slot_base[c]；写入第 c 行 3*j 起的 (x,y,vis) 三元组。
// 真 schema（K_s=1，slot_base = 0/1/2）⇒ grass_a/b/c 全部落在各自行 j=0；
// T7 夹具（K_s=3，slot_base = 0/3/6）⇒ 落在 j=0/1/2，与既有 [4,9] 口径逐元素一致。
// 没有 K=1 / K>1 分支，也没有把类别索引硬编码成常量的分支。

#include "AI/neural_network/v3/data/target_adapter.h"

#include <algorithm>
#include <string>
#include <utility>

namespace AI::neural_network::v3::data {

mylib::result<SlotLayout> slot_layout_from_head_spec(const HeadSpec& spec) {
    if (spec.num_classes <= 0) {
        return mylib::result<SlotLayout>::failure(mylib::error_code::invalid_argument,
                                                  "V3T1006 num_classes 必须 > 0");
    }
    if (spec.class_species.size() != static_cast<std::size_t>(spec.num_classes)) {
        return mylib::result<SlotLayout>::failure(
            mylib::error_code::invalid_argument,
            "V3T1002 class_species 长度 " + std::to_string(spec.class_species.size()) +
                " != num_classes " + std::to_string(spec.num_classes));
    }

    SlotLayout out;
    out.nc = spec.num_classes;
    out.class_slot_base.assign(static_cast<std::size_t>(spec.num_classes), -1);
    out.class_slot_count.assign(static_cast<std::size_t>(spec.num_classes), 0);
    out.class_kpt_channels.assign(static_cast<std::size_t>(spec.num_classes), 0);
    out.class_kpt_offset.assign(static_cast<std::size_t>(spec.num_classes), -1);

    // 物种自洽（与 T5 同口径）：作物不得有关键点，关键点数不得为负；显式槽位物种
    // 每个 slot 恰好 1 个关键点（稀疏槽位口径，与 derive_head_layout 一致）。
    for (const SpeciesKpt& sp : spec.species) {
        if (sp.crop && sp.keypoints != 0) {
            return mylib::result<SlotLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 一级作物物种 \"" + sp.name + "\" 声明了 " +
                    std::to_string(sp.keypoints) + " 个关键点");
        }
        if (sp.keypoints < 0) {
            return mylib::result<SlotLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 物种 \"" + sp.name + "\" 关键点数非法");
        }
        if (sp.slot < -1) {
            return mylib::result<SlotLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 物种 \"" + sp.name + "\" 显式 slot 非法");
        }
        if (sp.slot >= 0 && sp.keypoints != 1) {
            return mylib::result<SlotLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 物种 \"" + sp.name + "\" 声明了显式 slot 但关键点数 != 1");
        }
    }

    std::vector<std::int64_t> species_base(spec.species.size(), -1);
    std::int64_t next = 0;
    std::int64_t max_k = 0;
    // ① 显式 slot 物种：base = slot（未占用 slot 保留 padding），计入总槽位跨度。
    for (std::size_t s = 0; s < spec.species.size(); ++s) {
        const SpeciesKpt& sp = spec.species[s];
        if (sp.crop || sp.keypoints == 0 || sp.slot < 0) continue;
        for (std::size_t t = 0; t < s; ++t) {
            if (spec.species[t].slot == sp.slot && !spec.species[t].crop &&
                spec.species[t].keypoints > 0) {
                return mylib::result<SlotLayout>::failure(
                    mylib::error_code::invalid_argument,
                    "V3T1003 slot " + std::to_string(sp.slot) + " 被多个物种占用");
            }
        }
        species_base[s] = sp.slot;
        next = std::max(next, sp.slot + sp.keypoints);
        max_k = std::max(max_k, sp.keypoints);
    }
    // ② 历史顺序物种（slot<0）：按类别引用顺序累加 base（既有口径）。
    for (std::int64_t c = 0; c < spec.num_classes; ++c) {
        const std::size_t ci = static_cast<std::size_t>(c);
        const std::int64_t sidx = spec.class_species[ci];
        if (sidx < 0) continue;  // 作物/背景：结构上无关键点
        if (sidx >= static_cast<std::int64_t>(spec.species.size())) {
            return mylib::result<SlotLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1002 类别 " + std::to_string(c) + " 的物种下标 " +
                    std::to_string(sidx) + " 越界（物种数 " +
                    std::to_string(spec.species.size()) + "）");
        }
        const SpeciesKpt& sp = spec.species[static_cast<std::size_t>(sidx)];
        if (sp.crop || sp.keypoints == 0 || sp.slot >= 0) continue;
        const std::size_t si = static_cast<std::size_t>(sidx);
        if (species_base[si] < 0) {
            species_base[si] = next;
            next += sp.keypoints;
            max_k = std::max(max_k, sp.keypoints);
        }
    }
    for (std::int64_t c = 0; c < spec.num_classes; ++c) {
        const std::size_t ci = static_cast<std::size_t>(c);
        const std::int64_t sidx = spec.class_species[ci];
        if (sidx < 0 || static_cast<std::size_t>(sidx) >= spec.species.size()) continue;
        const SpeciesKpt& sp = spec.species[static_cast<std::size_t>(sidx)];
        if (sp.crop || sp.keypoints == 0) continue;
        const std::size_t si = static_cast<std::size_t>(sidx);
        if (species_base[si] < 0) continue;
        out.class_slot_base[ci] = species_base[si];
        out.class_slot_count[ci] = sp.keypoints;
        out.class_kpt_channels[ci] = 3 * sp.keypoints;
        out.class_kpt_offset[ci] = 3 * species_base[si];
    }
    out.num_slots = next;
    out.loss_mask_shape = {spec.num_classes, 3 * max_k};
    return mylib::result<SlotLayout>::success(std::move(out));
}

mylib::result<void> check_layout_against_head_layout(const SlotLayout& layout,
                                                     const HeadLayout& head_layout) {
    const auto fail = [](const std::string& what) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument,
                                            "V3T1002 适配器布局与 HeadLayout 不一致：" + what);
    };
    if (layout.nc != head_layout.num_classes) return fail("num_classes");
    if (layout.class_kpt_offset != head_layout.class_kpt_offset) return fail("class_kpt_offset");
    if (layout.class_kpt_channels != head_layout.class_kpt_channels) {
        return fail("class_kpt_channels");
    }
    if (layout.loss_mask_shape != head_layout.loss_mask_shape) return fail("loss_mask_shape");
    if (3 * layout.num_slots != head_layout.kpt_channels) return fail("kpt_channels");
    return mylib::result<void>::success();
}

bool TargetBatch::shape_matches(const std::vector<std::int64_t>& shape) const noexcept {
    return shape.size() == 2 && shape[0] == nc && shape[1] == width;
}

mylib::result<TargetBatch> build_class_targets(const SlotLayout& layout, const Sample& sample) {
    if (layout.loss_mask_shape.size() != 2 || layout.width() <= 0 ||
        layout.width() % 3 != 0) {
        return mylib::result<TargetBatch>::failure(
            mylib::error_code::invalid_argument,
            "V3L2001 适配器布局非法：loss_mask_shape 宽度必须为 3*maxK");
    }
    if (static_cast<std::int64_t>(layout.class_slot_base.size()) != layout.nc ||
        static_cast<std::int64_t>(layout.class_slot_count.size()) != layout.nc) {
        return mylib::result<TargetBatch>::failure(
            mylib::error_code::invalid_argument, "V3L2001 适配器布局非法：类别表长度 != nc");
    }

    TargetBatch out;
    out.nc = layout.nc;
    out.width = layout.width();
    out.rows.resize(static_cast<std::size_t>(out.nc));
    for (std::size_t c = 0; c < out.rows.size(); ++c) {
        out.rows[c].class_id = static_cast<std::int64_t>(c);
        out.rows[c].xy_vis.assign(static_cast<std::size_t>(out.width), 0.0f);
        out.rows[c].mask.assign(static_cast<std::size_t>(out.width), 0.0f);
    }

    for (const Instance& inst : sample.instances) {
        if (inst.class_id < 0 || inst.class_id >= out.nc) {
            return mylib::result<TargetBatch>::failure(
                mylib::error_code::invalid_argument,
                "V3D3002 实例类别 " + std::to_string(inst.class_id) + " 越界（nc=" +
                    std::to_string(out.nc) + "）");
        }
        const std::size_t c = static_cast<std::size_t>(inst.class_id);
        const std::int64_t base = layout.class_slot_base[c];
        const std::int64_t count = layout.class_slot_count[c];
        if (count <= 0 || base < 0) continue;  // 作物类：结构上无关键点，整行保持 0

        if (static_cast<std::int64_t>(inst.kpts.size()) < base + count) {
            return mylib::result<TargetBatch>::failure(
                mylib::error_code::invalid_argument,
                "V3D3006 实例类别 " + std::to_string(inst.class_id) + " 的关键点数 " +
                    std::to_string(inst.kpts.size()) + " 少于本类 slot 区间 [" +
                    std::to_string(base) + "," + std::to_string(base + count) + ")");
        }

        // 实例级：本类 slot 全 vis=0 ⇒ 无标注，整行保持 0（沿用 T8/T7 语义）
        bool annotated = false;
        for (std::int64_t j = 0; j < count; ++j) {
            if (inst.kpts[static_cast<std::size_t>(base + j)].vis != 0) {
                annotated = true;
                break;
            }
        }
        if (!annotated) continue;

        for (std::int64_t j = 0; j < count; ++j) {
            // 压缩：全局 slot (base+j) → 本类类内点序号 j（真 schema 下恒为 j=0）
            const Point& p = inst.kpts[static_cast<std::size_t>(base + j)];
            if (p.vis == 0) continue;  // 该点无标注：三元组与 mask 保持 0
            const std::size_t at = static_cast<std::size_t>(3 * j);
            out.rows[c].xy_vis[at + 0] = static_cast<float>(p.x);
            out.rows[c].xy_vis[at + 1] = static_cast<float>(p.y);
            out.rows[c].xy_vis[at + 2] = static_cast<float>(p.vis);
            out.rows[c].mask[at + 0] = 1.0f;
            out.rows[c].mask[at + 1] = 1.0f;
            out.rows[c].mask[at + 2] = 1.0f;
        }
    }

    out.xy_vis.assign(static_cast<std::size_t>(out.nc * out.width), 0.0f);
    out.mask.assign(static_cast<std::size_t>(out.nc * out.width), 0.0f);
    for (std::int64_t c = 0; c < out.nc; ++c) {
        const std::size_t off = static_cast<std::size_t>(c * out.width);
        std::copy(out.rows[static_cast<std::size_t>(c)].xy_vis.begin(),
                  out.rows[static_cast<std::size_t>(c)].xy_vis.end(),
                  out.xy_vis.begin() + static_cast<std::ptrdiff_t>(off));
        std::copy(out.rows[static_cast<std::size_t>(c)].mask.begin(),
                  out.rows[static_cast<std::size_t>(c)].mask.end(),
                  out.mask.begin() + static_cast<std::ptrdiff_t>(off));
    }
    return mylib::result<TargetBatch>::success(std::move(out));
}

}  // namespace AI::neural_network::v3::data

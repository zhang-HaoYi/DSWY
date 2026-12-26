// multitask.cpp - 多任务 head spec：通道布局派生、参数编解码、应用与校验（T5）
//
// 设计要点（见 multitask.h 与 docs/开发手册/ai/neural_network/v3/multitask.md）：
// - 草种表来自 task 配置（JSON），本模块只消费内存结构；改表零代码；
// - 关键点通道按草种独立分配（作物物种 keypoints==0 ⇒ 0 通道，结构上没有）；
// - 类别 embedding 只声明维度与形状（{nc, embed_dim}），学习量在训练任务（T7）；
// - 布局以类型化参数写回 IR 节点（int64 / int64_list），plan_hash 因此可区分不同草种表。

#include "AI/neural_network/v3/ir/multitask.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace AI::neural_network::v3 {

namespace {

const char kDelim = ';';

std::string join_strings(const std::vector<std::string>& v) {
    std::string out;
    for (const auto& s : v) {
        if (!out.empty()) out += kDelim;
        out += s;
    }
    return out;
}

std::vector<std::string> split_strings(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == kDelim) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

mylib::result<std::int64_t> get_int(const Params& p, const char* key, std::int64_t def,
                                    bool required) {
    auto it = p.find(key);
    if (it == p.end()) {
        if (required) {
            return mylib::result<std::int64_t>::failure(
                mylib::error_code::invalid_argument,
                std::string("V3T1001 head spec 缺参数 ") + key);
        }
        return mylib::result<std::int64_t>::success(def);
    }
    if (const auto* v = std::get_if<std::int64_t>(&it->second)) {
        return mylib::result<std::int64_t>::success(*v);
    }
    return mylib::result<std::int64_t>::failure(
        mylib::error_code::invalid_argument,
        std::string("V3T1001 head spec 参数 ") + key + " 类型不是 int64");
}

mylib::result<std::string> get_str(const Params& p, const char* key, const std::string& def,
                                   bool required) {
    auto it = p.find(key);
    if (it == p.end()) {
        if (required) {
            return mylib::result<std::string>::failure(
                mylib::error_code::invalid_argument,
                std::string("V3T1001 head spec 缺参数 ") + key);
        }
        return mylib::result<std::string>::success(def);
    }
    if (const auto* v = std::get_if<std::string>(&it->second)) {
        return mylib::result<std::string>::success(*v);
    }
    return mylib::result<std::string>::failure(
        mylib::error_code::invalid_argument,
        std::string("V3T1001 head spec 参数 ") + key + " 类型不是 string");
}

bool get_int_list(const Params& p, const char* key, std::vector<std::int64_t>& out) {
    auto it = p.find(key);
    if (it == p.end()) return false;
    if (const auto* v = std::get_if<std::vector<std::int64_t>>(&it->second)) {
        out = *v;
        return true;
    }
    return false;
}

void set_int(Params& p, const char* k, std::int64_t v) { p[k] = v; }
void set_list(Params& p, const char* k, std::vector<std::int64_t> v) {
    p[k] = std::move(v);
}
void set_str(Params& p, const char* k, std::string v) { p[k] = std::move(v); }

const Node* find_node_named(const Ir& ir, const std::string& name) {
    for (const auto& n : ir.nodes) {
        if (n.name == name) return &n;
    }
    return nullptr;
}

// ── kpt 任务分支可接受的算子种类（**集合**，不是单一 key）──────────────────
//   - conv2d    ：既有 1×1 关键点分支（数据层/训练侧既有形态，缺省口径）；
//   - pose_head ：复合关键点头（cv4 三尺度 CBS + 图内已解码的 kpt 段，见 T3 契约）。
// 判据是「IR 里的事实」——前端按图结构上报 op_key，这里按集合比对；不存在
// 「若模型是 X 则用 Y」的形态枚举（C11）。
bool is_kpt_branch_op(const std::string& op_key) {
    return op_key == "conv2d" || op_key == "pose_head";
}

// 报文里列出的期望种类（V3T1005 同步用同一份文本，避免两处漂移）。
std::string kpt_branch_expected_ops() {
    return "conv2d（1×1 关键点分支）或 pose_head（复合关键点头）";
}

// pose_head 的 kpt_shape=[K,3] 是**图事实**（前端读图写入 IR params），草种表派生的
// kpt_channels 必须等于 3K；两者不一致 ⇒ 配置声明与图结构冲突（V3T1007 确定性拒绝），
// 不得静默用配置值覆盖图声明。形态非法（缺键/长度 != 2/D != 3）⇒ 返回 false，由
// validate 的 pose_head shape_fn 按它自己的契约报错，这里不重复判。
bool pose_head_declared_kpt_channels(const Params& params, std::int64_t& out) {
    auto it = params.find("kpt_shape");
    if (it == params.end()) return false;
    const auto* v = std::get_if<std::vector<std::int64_t>>(&it->second);
    if (!v || v->size() != 2 || (*v)[0] < 1 || (*v)[1] != 3) return false;
    out = (*v)[0] * 3;
    return true;
}

}  // namespace

mylib::result<HeadLayout> derive_head_layout(const HeadSpec& spec) {
    HeadLayout out;
    if (spec.num_classes <= 0) {
        return mylib::result<HeadLayout>::failure(
            mylib::error_code::invalid_argument, "V3T1006 num_classes 必须 > 0");
    }
    if (spec.reg_max <= 0) {
        return mylib::result<HeadLayout>::failure(
            mylib::error_code::invalid_argument, "V3T1006 reg_max 必须 > 0");
    }
    if (spec.embed_dim < 0) {
        return mylib::result<HeadLayout>::failure(
            mylib::error_code::invalid_argument, "V3T1006 embed_dim 必须 >= 0");
    }
    out.num_classes = spec.num_classes;
    out.det_channels = 4 + spec.num_classes;
    out.reg_channels = 4 * spec.reg_max;
    out.cls_channels = spec.num_classes;
    out.species_kpt_channels.assign(spec.species.size(), 0);
    out.loss_mask_shape = {spec.num_classes, 0};

    // 物种自洽：一级作物 keypoints 必须为 0（结构上无关键点通道）；显式槽位物种
    // 每类恰好 1 个关键点（稀疏槽位口径，一个全局 slot 只承载 1 点）。
    for (std::size_t s = 0; s < spec.species.size(); ++s) {
        const SpeciesKpt& sp = spec.species[s];
        if (sp.crop && sp.keypoints != 0) {
            return mylib::result<HeadLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 一级作物物种 \"" + sp.name + "\" 声明了 " +
                    std::to_string(sp.keypoints) +
                    " 个关键点（作物类结构上不得有关键点通道）");
        }
        if (sp.keypoints < 0) {
            return mylib::result<HeadLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 物种 \"" + sp.name + "\" 关键点数非法");
        }
        if (sp.slot < -1) {
            return mylib::result<HeadLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 物种 \"" + sp.name + "\" 显式 slot 非法");
        }
        if (sp.slot >= 0 && sp.keypoints != 1) {
            return mylib::result<HeadLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 物种 \"" + sp.name + "\" 声明了显式 slot 但关键点数 " +
                    std::to_string(sp.keypoints) +
                    " != 1（稀疏槽位口径每个 slot 恰好 1 个关键点；多关键点物种必须走"
                    "历史顺序物种）");
        }
        out.species_kpt_channels[s] = sp.crop ? 0 : 3 * sp.keypoints;
    }

    // 类别 → 物种映射
    if (spec.class_species.size() != static_cast<std::size_t>(spec.num_classes)) {
        return mylib::result<HeadLayout>::failure(
            mylib::error_code::invalid_argument,
            "V3T1002 class_species 长度 " +
                std::to_string(spec.class_species.size()) + " != num_classes " +
                std::to_string(spec.num_classes));
    }
    out.class_kpt_offset.assign(static_cast<std::size_t>(spec.num_classes), -1);
    out.class_kpt_channels.assign(static_cast<std::size_t>(spec.num_classes), 0);
    // 被类别引用的历史顺序物种（显式 slot 物种无论是否被引用都计入通道跨度：
    // 稀疏槽位未占用 slot 是保留 padding）。
    std::vector<bool> referenced(spec.species.size(), false);
    for (std::int64_t c = 0; c < spec.num_classes; ++c) {
        const std::int64_t sidx = spec.class_species[static_cast<std::size_t>(c)];
        if (sidx >= 0 && static_cast<std::size_t>(sidx) < spec.species.size()) {
            referenced[static_cast<std::size_t>(sidx)] = true;
        }
    }
    std::vector<std::int64_t> species_offset(spec.species.size(), -1);
    std::map<std::int64_t, std::int64_t> slot_owner;
    std::int64_t next = 0;
    std::int64_t max_kpt = 0;
    // ① 显式 slot 物种：offset = 3*slot（未占用 slot 保留 padding），计入通道跨度。
    for (std::size_t s = 0; s < spec.species.size(); ++s) {
        const SpeciesKpt& sp = spec.species[s];
        if (sp.crop || sp.keypoints == 0 || sp.slot < 0) continue;
        auto it = slot_owner.find(sp.slot);
        if (it != slot_owner.end()) {
            return mylib::result<HeadLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1003 slot " + std::to_string(sp.slot) + " 同时被物种 \"" +
                    spec.species[static_cast<std::size_t>(it->second)].name +
                    "\" 与 \"" + sp.name + "\" 占用（一个 slot 只能属一个类别）");
        }
        slot_owner.emplace(sp.slot, static_cast<std::int64_t>(s));
        const std::int64_t off = 3 * sp.slot;
        species_offset[s] = off;
        next = std::max(next, off + 3 * sp.keypoints);
        max_kpt = std::max(max_kpt, sp.keypoints);
    }
    // ② 历史顺序物种（slot<0）：沿用「按类别引用顺序累加 offset」的既有口径，只计被
    // 类别引用的非作物物种（保证既有 head spec 的通道布局与测试不变）。
    for (std::int64_t c = 0; c < spec.num_classes; ++c) {
        const std::int64_t sidx = spec.class_species[static_cast<std::size_t>(c)];
        if (sidx < 0 || static_cast<std::size_t>(sidx) >= spec.species.size()) continue;
        if (!referenced[static_cast<std::size_t>(sidx)]) continue;
        const SpeciesKpt& sp = spec.species[static_cast<std::size_t>(sidx)];
        if (sp.crop || sp.keypoints == 0 || sp.slot >= 0) continue;
        if (species_offset[static_cast<std::size_t>(sidx)] < 0) {
            species_offset[static_cast<std::size_t>(sidx)] = next;
            next += 3 * sp.keypoints;
            max_kpt = std::max(max_kpt, sp.keypoints);
        }
    }
    for (std::int64_t c = 0; c < spec.num_classes; ++c) {
        const std::int64_t sidx = spec.class_species[static_cast<std::size_t>(c)];
        if (sidx < 0) continue;  // 该类无关键点（作物/背景）
        if (sidx >= static_cast<std::int64_t>(spec.species.size())) {
            return mylib::result<HeadLayout>::failure(
                mylib::error_code::invalid_argument,
                "V3T1002 类别 " + std::to_string(c) + " 的物种下标 " +
                    std::to_string(sidx) + " 越界（物种数 " +
                    std::to_string(spec.species.size()) + "）");
        }
        const SpeciesKpt& sp = spec.species[static_cast<std::size_t>(sidx)];
        if (sp.crop || sp.keypoints == 0) continue;  // 结构上 0 通道（不是运行时过滤）
        out.class_kpt_offset[static_cast<std::size_t>(c)] =
            species_offset[static_cast<std::size_t>(sidx)];
        out.class_kpt_channels[static_cast<std::size_t>(c)] = 3 * sp.keypoints;
    }
    out.kpt_channels = next;
    out.loss_mask_shape = {spec.num_classes, 3 * max_kpt};
    if (spec.embed_dim > 0) {
        out.embedding_shape = {spec.num_classes, spec.embed_dim};
    }
    return mylib::result<HeadLayout>::success(std::move(out));
}

mylib::result<Params> head_spec_to_params(const HeadSpec& spec) {
    Params p;
    set_str(p, "kind", spec.kind);
    set_str(p, "branch_node", spec.branch_node);
    set_int(p, "num_classes", spec.num_classes);
    set_int(p, "reg_max", spec.reg_max);
    set_int(p, "branch_depth", spec.branch_depth);
    set_int(p, "embed_dim", spec.embed_dim);
    set_list(p, "strides", spec.strides);
    set_list(p, "class_species", spec.class_species);
    std::vector<std::string> names;
    std::vector<std::int64_t> kpts;
    std::vector<std::int64_t> crop;
    std::vector<std::int64_t> slots;
    for (const auto& sp : spec.species) {
        names.push_back(sp.name);
        kpts.push_back(sp.keypoints);
        crop.push_back(sp.crop ? 1 : 0);
        slots.push_back(sp.slot);
    }
    set_str(p, "species_names", join_strings(names));
    set_list(p, "species_keypoints", kpts);
    set_list(p, "species_crop", crop);
    // 稀疏槽位下标（可选键；历史 spec 不写 = 全部 -1 顺序分配）。
    bool any_slot = false;
    for (auto s : slots) {
        if (s >= 0) any_slot = true;
    }
    if (any_slot) set_list(p, "species_slots", slots);
    set_str(p, "task_outputs", join_strings(spec.outputs));
    return mylib::result<Params>::success(std::move(p));
}

mylib::result<HeadSpec> head_spec_from_params(const Params& params) {
    HeadSpec s;
    auto kind = get_str(params, "kind", "", true);
    if (!kind.ok()) return mylib::result<HeadSpec>::failure(kind.error(), kind.message());
    s.kind = kind.value();
    auto bn = get_str(params, "branch_node", "", true);
    if (!bn.ok()) return mylib::result<HeadSpec>::failure(bn.error(), bn.message());
    s.branch_node = bn.value();
    auto nc = get_int(params, "num_classes", 0, true);
    if (!nc.ok()) return mylib::result<HeadSpec>::failure(nc.error(), nc.message());
    s.num_classes = nc.value();
    auto rm = get_int(params, "reg_max", 16, false);
    if (!rm.ok()) return mylib::result<HeadSpec>::failure(rm.error(), rm.message());
    s.reg_max = rm.value();
    auto bd = get_int(params, "branch_depth", 1, false);
    if (!bd.ok()) return mylib::result<HeadSpec>::failure(bd.error(), bd.message());
    s.branch_depth = bd.value();
    auto ed = get_int(params, "embed_dim", 0, false);
    if (!ed.ok()) return mylib::result<HeadSpec>::failure(ed.error(), ed.message());
    s.embed_dim = ed.value();
    std::vector<std::int64_t> strides;
    if (get_int_list(params, "strides", strides)) s.strides = strides;
    std::vector<std::int64_t> class_species;
    if (!get_int_list(params, "class_species", class_species)) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument, "V3T1002 head spec 缺 class_species");
    }
    s.class_species = class_species;
    auto names = get_str(params, "species_names", "", false);
    if (!names.ok()) return mylib::result<HeadSpec>::failure(names.error(), names.message());
    std::vector<std::int64_t> kpts, crop, slots;
    get_int_list(params, "species_keypoints", kpts);
    get_int_list(params, "species_crop", crop);
    get_int_list(params, "species_slots", slots);
    const auto name_list = split_strings(names.value());
    for (std::size_t i = 0; i < name_list.size(); ++i) {
        SpeciesKpt sp;
        sp.name = name_list[i];
        sp.keypoints = i < kpts.size() ? kpts[i] : 0;
        sp.crop = i < crop.size() ? (crop[i] != 0) : false;
        sp.slot = i < slots.size() ? slots[i] : -1;
        s.species.push_back(std::move(sp));
    }
    auto outs = get_str(params, "task_outputs", "", false);
    if (!outs.ok()) return mylib::result<HeadSpec>::failure(outs.error(), outs.message());
    s.outputs = split_strings(outs.value());
    return mylib::result<HeadSpec>::success(std::move(s));
}

// T13-B：无 --task 时的通用 kpt head spec —— 只把 IR pose 事实翻译成结构声明，
// 不派生草种表、不改任何既有数值逻辑（decode/算子一行不动）。
mylib::result<HeadSpec> head_spec_from_pose(std::int64_t num_classes,
                                            std::int64_t kpt_channels,
                                            const std::vector<std::int64_t>& kpt_shape,
                                            const std::string& head_node) {
    if (num_classes <= 0) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3T1001 pose 事实构造 head spec: num_classes 必须 > 0（实际 " +
                std::to_string(num_classes) + "）");
    }
    if (kpt_channels <= 0) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3T1001 pose 事实构造 head spec: kpt_channels 必须 > 0（实际 " +
                std::to_string(kpt_channels) + "）");
    }
    if (kpt_shape.empty()) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3T1001 pose 事实构造 head spec: pose 事实 kpt_shape 为空");
    }
    if (kpt_shape[0] <= 0) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3T1001 pose 事实构造 head spec: kpt_shape[0] 必须 > 0（实际 " +
                std::to_string(kpt_shape[0]) + "）");
    }
    if (kpt_channels != 3 * kpt_shape[0]) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3T1001 pose 事实构造 head spec: kpt_channels=" +
                std::to_string(kpt_channels) + " 与 3*kpt_shape[0]=" +
                std::to_string(3 * kpt_shape[0]) + " 不一致");
    }
    if (head_node.empty()) {
        return mylib::result<HeadSpec>::failure(
            mylib::error_code::invalid_argument,
            "V3T1001 pose 事实构造 head spec: head_node 为空");
    }
    HeadSpec spec;
    spec.kind = "kpt";
    spec.branch_node = head_node;
    spec.num_classes = num_classes;
    spec.reg_max = 16;              // 与 HeadSpec 缺省一致；DFL 口径仍来自 det 任务
    spec.branch_depth = 1;          // 缺省；branch_depth/strides 只在 conv2d 分支写结构键
    spec.strides = {8, 16, 32};     // 缺省；pose_head 分支不写 strides
    // 结构占位物种：不是草种表条目（不会出现在 JSON/草种表里），只是为了复用
    // derive_head_layout 的「一个物种 + 全部类别引用它」通道派生口径。
    SpeciesKpt placeholder;
    placeholder.name = "pose_facts_all_classes";
    placeholder.keypoints = kpt_shape[0];
    placeholder.crop = false;       // 通用口径：无作物概念，全部类别共享全部关键点通道
    spec.species.push_back(std::move(placeholder));
    spec.class_species.assign(static_cast<std::size_t>(num_classes), 0);
    spec.embed_dim = 0;
    return mylib::result<HeadSpec>::success(std::move(spec));
}

mylib::result<void> apply_task_head_specs(Ir& ir) {
    for (auto& task : ir.tasks) {
        // 只校验 T5 编码的 head spec（含 branch_node）；T1 的自由 metadata 原样放过
        if (task.head_spec.empty() ||
            task.head_spec.find("branch_node") == task.head_spec.end()) {
            continue;
        }
        auto spec_r = head_spec_from_params(task.head_spec);
        if (!spec_r.ok()) {
            return mylib::result<void>::failure(spec_r.error(),
                                                "task \"" + task.name + "\": " +
                                                    spec_r.message());
        }
        HeadSpec spec = std::move(spec_r).value();
        auto lay_r = derive_head_layout(spec);
        if (!lay_r.ok()) {
            return mylib::result<void>::failure(lay_r.error(),
                                                "task \"" + task.name + "\": " +
                                                    lay_r.message());
        }
        const HeadLayout lay = lay_r.value();
        if (spec.outputs.empty()) spec.outputs = task.outputs;

        Node* branch = nullptr;
        for (auto& n : ir.nodes) {
            if (n.name == spec.branch_node) {
                branch = &n;
                break;
            }
        }
        if (!branch) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3T1005 task \"" + task.name + "\" 的分支节点缺失: " + spec.branch_node);
        }
        if (spec.kind == "det") {
            if (branch->op_key != "detect_head") {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3T1005 det 任务分支节点 " + spec.branch_node +
                        " 的算子应为 detect_head，实际 " + branch->op_key);
            }
            set_int(branch->params, "num_classes", spec.num_classes);
            set_int(branch->params, "reg_max", spec.reg_max);
            set_int(branch->params, "branch_depth", spec.branch_depth);
            set_list(branch->params, "strides", spec.strides);
            set_str(branch->params, "task_kind", "det");
            set_int(branch->params, "det_channels", lay.det_channels);
        } else if (spec.kind == "kpt") {
            // 分支算子种类：conv2d（1×1 关键点分支）或 pose_head（复合关键点头）——
            // 集合判据，不认死某一种（C11：能力由 IR 结构事实驱动）。
            if (!is_kpt_branch_op(branch->op_key)) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3T1005 kpt 任务分支节点 " + spec.branch_node + " 的算子应为 " +
                        kpt_branch_expected_ops() + "，实际 " + branch->op_key);
            }
            if (lay.kpt_channels <= 0) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3T1004 task \"" + task.name +
                        "\" 没有任何关键点通道（草种表里没有非作物且 keypoints>0 的物种）");
            }
            // 按算子种类分别注入：conv2d 的结构键（out_channels/kernel_size/padding）
            // 只对 conv2d 写；pose_head 的 schema 没有这些键，写进去只会污染 ir_hash
            // 且与其契约无关（C11-② 的「无无用键」口径）。
            if (branch->op_key == "conv2d") {
                set_int(branch->params, "out_channels", lay.kpt_channels);
                set_int(branch->params, "kernel_size", 1);
                set_int(branch->params, "padding", 0);
            } else {
                std::int64_t declared = 0;
                if (pose_head_declared_kpt_channels(branch->params, declared) &&
                    declared != lay.kpt_channels) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3T1007 task \"" + task.name + "\" 的草种表派生 kpt_channels=" +
                            std::to_string(lay.kpt_channels) +
                            " 与分支节点 " + spec.branch_node + " 的 kpt_shape 图声明"
                            "（3K=" + std::to_string(declared) +
                            "）不一致：配置不得改写图结构事实");
                }
                // vis 输出已折叠 sigmoid（decode_folded=true）⇒ 训练损失在 logit 空间
                // 求导（p-v），pose_head 反向对 vis 通道直通梯度（不再乘 v(1-v)）。两者
                // 成对写入：compile_train 依据同一 decode_folded 事实给损失节点写
                // kpt_vis_is_probability=1。只在训练任务 head spec 注入时落盘。
                bool folded = false;
                if (auto fit = branch->params.find("decode_folded");
                    fit != branch->params.end()) {
                    if (const auto* bv = std::get_if<bool>(&fit->second)) {
                        folded = *bv;
                    } else if (const auto* iv = std::get_if<std::int64_t>(&fit->second)) {
                        folded = (*iv != 0);
                    }
                }
                if (!folded) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument,
                        "V3T1005 task \"" + task.name + "\" 的 pose_head 分支 decode_folded"
                        " 必须为 true（vis 概率口径与训练损失成对）");
                }
                set_int(branch->params, "kpt_vis_grad_logit_space", 1);
            }
            // 布局事实（两种分支共用）：kpt_channels 是**契约键**（pose_head 的
            // params_schema 也登记了它），其余四项是任务级通道布局，postprocess/loss
            // 侧按 IR params 消费。
            set_int(branch->params, "kpt_channels", lay.kpt_channels);
            set_list(branch->params, "species_kpt_channels", lay.species_kpt_channels);
            set_list(branch->params, "class_kpt_offset", lay.class_kpt_offset);
            set_list(branch->params, "class_kpt_channels", lay.class_kpt_channels);
            set_list(branch->params, "loss_mask_shape", lay.loss_mask_shape);
            if (branch->op_key == "conv2d") {
                // 既有 conv2d 分支的键集合逐项保持不变（缺省模型零回归）。
                set_str(branch->params, "task_kind", "kpt");
                set_int(branch->params, "num_classes", spec.num_classes);
                set_int(branch->params, "embed_dim", spec.embed_dim);
                if (!lay.embedding_shape.empty()) {
                    set_list(branch->params, "embedding_shape", lay.embedding_shape);
                }
            }
            // pose_head 分支：不写 out_channels/kernel_size/padding/num_classes/
            // embed_dim/task_kind —— 那些键不在 pose_head 的契约里，写进去只会
            // 污染 ir_hash 并误导执行器（C11-②：键必须对应真实结构能力）。
        } else {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument,
                "V3T1005 task \"" + task.name + "\" 的 kind \"" + spec.kind +
                    "\" 不在 T5 支持面（det / kpt）");
        }
    }
    ir.rebuild_connectivity();
    return mylib::result<void>::success();
}

bool validate_task_head_specs(const Ir& ir, std::vector<std::string>* diagnostics) {
    bool ok = true;
    std::set<std::string> outputs(ir.outputs.begin(), ir.outputs.end());
    auto diag = [&](const std::string& msg) {
        ok = false;
        if (diagnostics) diagnostics->push_back(msg);
    };
    for (const auto& task : ir.tasks) {
        // 只校验 T5 编码的 head spec（含 branch_node）；T1 的自由 metadata 原样放过
        if (task.head_spec.empty() ||
            task.head_spec.find("branch_node") == task.head_spec.end()) {
            continue;
        }
        auto spec_r = head_spec_from_params(task.head_spec);
        if (!spec_r.ok()) {
            diag("bad_head_spec: task \"" + task.name + "\": " + spec_r.message());
            continue;
        }
        const HeadSpec& spec = spec_r.value();
        auto lay_r = derive_head_layout(spec);
        if (!lay_r.ok()) {
            diag("bad_head_spec: task \"" + task.name + "\": " + lay_r.message());
            continue;
        }
        const HeadLayout& lay = lay_r.value();
        const Node* branch = find_node_named(ir, spec.branch_node);
        if (!branch) {
            diag("bad_head_spec: task \"" + task.name + "\" 分支节点缺失: " +
                 spec.branch_node);
            continue;
        }
        // 期望算子种类：det ⇒ detect_head；kpt ⇒ 集合 {conv2d, pose_head}（与
        // apply_task_head_specs 同一集合判据，报文同源）；其余 kind 沿用既有口径。
        std::string want_op;
        bool op_ok = false;
        if (spec.kind == "det") {
            want_op = "detect_head";
            op_ok = (branch->op_key == want_op);
        } else if (spec.kind == "kpt") {
            want_op = kpt_branch_expected_ops();
            op_ok = is_kpt_branch_op(branch->op_key);
        } else {
            want_op = "conv2d";
            op_ok = (branch->op_key == want_op);
        }
        if (!op_ok) {
            diag("bad_head_spec: task \"" + task.name + "\" V3T1005 分支节点 " +
                 spec.branch_node + " 算子应为 " + want_op + "，实际 " + branch->op_key);
        }
        // pose_head 的图声明（kpt_shape=[K,3]）与草种表派生通道必须互洽（V3T1007）。
        if (spec.kind == "kpt" && branch->op_key == "pose_head") {
            std::int64_t declared = 0;
            if (pose_head_declared_kpt_channels(branch->params, declared) &&
                declared != lay.kpt_channels) {
                diag("bad_head_spec: task \"" + task.name + "\" V3T1007 草种表派生 "
                     "kpt_channels=" + std::to_string(lay.kpt_channels) +
                     " 与分支节点 " + spec.branch_node + " 的 kpt_shape 图声明（3K=" +
                     std::to_string(declared) + "）不一致");
            }
        }
        if (spec.kind == "kpt" && lay.kpt_channels <= 0) {
            diag("bad_head_spec: task \"" + task.name + "\" 没有任何关键点通道");
        }
        for (const auto& o : task.outputs) {
            if (!outputs.count(o)) {
                diag("bad_head_spec: task \"" + task.name + "\" 输出 " + o +
                     " 未在 outputs[] 声明");
            }
        }
        // 作物类无关键点通道（结构断言）：类别映射到作物物种 ⇒ class_kpt_channels == 0
        for (std::int64_t c = 0; c < spec.num_classes; ++c) {
            const std::int64_t sidx = spec.class_species[static_cast<std::size_t>(c)];
            if (sidx < 0) continue;
            if (sidx >= static_cast<std::int64_t>(spec.species.size())) {
                diag("bad_head_spec: task \"" + task.name + "\" 类别 " +
                     std::to_string(c) + " 物种下标越界");
                continue;
            }
            if (spec.species[static_cast<std::size_t>(sidx)].crop &&
                lay.class_kpt_channels[static_cast<std::size_t>(c)] != 0) {
                diag("bad_head_spec: task \"" + task.name + "\" 作物类 " +
                     std::to_string(c) + " 有非零关键点通道（结构冲突）");
            }
        }
    }
    return ok;
}

std::vector<std::string> task_upstream_nodes(const Ir& ir, const Task& task) {
    std::vector<std::string> out;
    std::map<std::string, const Node*> by_name;
    for (const auto& n : ir.nodes) by_name[n.name] = &n;
    std::set<std::string> visited;
    std::vector<std::string> stack;
    // 任务输出 → 生产节点作为起点
    for (const auto& o : task.outputs) {
        for (const auto& v : ir.values) {
            if (v.name == o && !v.producer.empty()) stack.push_back(v.producer);
        }
    }
    while (!stack.empty()) {
        std::string cur = stack.back();
        stack.pop_back();
        if (cur.empty() || !visited.insert(cur).second) continue;
        auto it = by_name.find(cur);
        if (it == by_name.end()) continue;
        out.push_back(cur);
        for (const auto& [port, v] : it->second->inputs) {
            (void)port;
            for (const auto& vv : ir.values) {
                if (vv.name == v && !vv.producer.empty() && !visited.count(vv.producer)) {
                    stack.push_back(vv.producer);
                }
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace AI::neural_network::v3

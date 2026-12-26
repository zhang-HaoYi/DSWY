// train_plan.cpp - T7 train 变体派生 pass 实现
//
// 派生顺序（全部在编译期，执行期零分支）：
//   1) 按 infer 变体编译前向计划（前向节点与推理计划逐字一致）
//   1b) 把前向算子置训练态（set_training(true)）：变体语义与 compile 的「infer ⇒ eval」
//       对称地编进计划；否则 BN 会用 running 统计且永不更新、dropout 关闭
//   2) 由 IR tasks（loss 非空）派生损失节点规格（head spec 表驱动）
//   3) 追加损失节点 + 标量 loss value
//   4) 由 plan 依赖图生成反向序（只含有梯度贡献的节点）
//   5) 按 value 形状登记梯度缓冲，追加进内存计划（arena/峰值重新核算）
//   6) 绑定优化器/调度器参数
//
// 训练口径：v3 训练是逐样本前向（不做批量栈化），故 batch_norm 的 batch 统计来自
// 单样本——与 v1 整批前向的批维统计是设计差异，不是缺陷；门看训练效果（loss 下降 +
// running 统计确实更新），不比 BN 统计数值。
//
// 注意：本 pass 不修改 compile/ 下任何既有文件；infer 变体的 plan_hash 行为不变。

#include "AI/neural_network/v3/train/train_plan.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

#include "AI/neural_network/v3/ir/multitask.h"

namespace AI::neural_network::v3::train {

namespace {

ParamValue I64(std::int64_t v) { return v; }
ParamValue F64(double v) { return v; }
ParamValue S(std::string v) { return std::move(v); }

ParamValue I64List(const std::vector<std::int64_t>& v) { return v; }

// LossSpec 的布局与权重编码成节点 params（进 plan_hash；与 loss::apply_loss_params
// 的键同名，保证「配置 ⇄ 计划」同一张表）
Params loss_spec_to_params(const LossNodeSpec& n, const loss::LossSpec& s) {
    Params p;
    p["task"] = S(n.task);
    p["det_output"] = S(s.det_output);
    p["kpt_output"] = S(s.kpt_output);
    p["nc"] = I64(s.nc);
    p["reg_max"] = I64(s.reg_max);
    p["max_k"] = I64(s.max_k);
    p["class_kpt_offset"] = I64List(s.class_kpt_offset);
    p["class_kpt_channels"] = I64List(s.class_kpt_channels);
    p["loss_cls"] = F64(s.weights.cls);
    p["loss_box"] = F64(s.weights.box);
    p["loss_dfl"] = F64(s.weights.dfl);
    p["loss_pose"] = F64(s.weights.pose);
    p["loss_vis"] = F64(s.weights.vis);
    // 仅 true 时写入：无 kpt / 非概率 vis 的计划参数集与 hash 逐字不变（条件参数）。
    if (s.kpt_vis_is_probability) p["kpt_vis_is_probability"] = I64(1);
    return p;
}

std::int64_t value_bytes(const Value& v) {
    if (v.shape.empty()) return 0;
    std::int64_t n = 1;
    for (auto d : v.shape) {
        if (d <= 0) return 0;  // 符号维 = 动态轴（T2 内存计划同口径）
        n *= d;
    }
    return n * 4;  // f32
}

}  // namespace

mylib::result<TrainPlan> compile_train(const Ir& ir,
                                       const registry::Registry& reg,
                                       const compile::CompileOptions& opts,
                                       const TrainOptions& train_opts) {
    // ── 1) 前向计划：显式 infer 变体（前向节点 = 推理计划，逐字复用）─────────
    compile::CompileOptions fwd_opts = opts;
    fwd_opts.variant = PlanVariant::infer;
    auto fwd = compile::compile(ir, reg, fwd_opts);
    if (!fwd.ok()) {
        return mylib::result<TrainPlan>::failure(fwd.error(), fwd.message());
    }

    TrainPlan tp;
    tp.plan = std::move(fwd).value();
    tp.plan.variant = PlanVariant::train;
    tp.forward_node_count = tp.plan.nodes.size();

    // ── 1b) 前向算子的训练态（F1：变体语义编进计划）───────────────────────────
    // 上一步按 infer 变体编译 ⇒ compile.cpp:941-943 已对全部算子 set_training(false)。
    // train 计划的语义必须相反：训练态用 batch 统计归一化并更新 running 统计、dropout
    // 生效。这里在计划的归属处（派生完 plan、尚未追加损失节点时）反置回训练态，与
    // compile 的「infer plan ⇒ eval」对称——执行体只消费 plan，不再依赖调用方切模式。
    //
    // 为什么放在此处而不是 TrainSession 构造期：变体语义属于编译产物（与 P8 的
    // variant/backward_order 同一层），构造期置位会让「同一 plan 建两个 session」的
    // 先后顺序影响算子的训练态；此处只执行一次、幂等（重复置 true 无副作用）。
    // 为什么不会污染 infer 计划：compile 每次调用都 instantiate 新算子实例
    // （compile.cpp:921-932），本计划的算子实例不与任何其它计划共享。
    //
    // 口径声明（设计差异，不是缺陷）：v3 训练是逐样本前向，故 batch_norm 的 batch
    // 统计只有 1 个样本（v1 训练是整批一次前向、批维统计）。v3 不做批量栈化
    // （用户裁定：允许贴合自身结构完成训练变体），故 BN 统计口径与 v1 不同，门看
    // 训练效果（loss 下降 + running 统计确实更新），不比 BN 统计数值。验证期由
    // Trainer::evaluate_val 临时切 eval 并复原（trainer.cpp 的 EvalModeGuard）。
    for (auto& op : tp.plan.operators) {
        if (op) op->set_training(true);
    }


    // 值名 → Value（用于生产者/形状查询）与节点名 → 下标
    std::map<std::string, const Value*> value_of;
    for (const auto& v : tp.plan.values) value_of[v.name] = &v;
    std::map<std::string, std::size_t> node_idx;
    for (std::size_t i = 0; i < tp.plan.nodes.size(); ++i) {
        node_idx[tp.plan.nodes[i].name] = i;
    }

    // ── 2) 由 IR tasks 派生损失规格（每任务一个损失节点）─────────────────────
    for (const auto& task : ir.tasks) {
        if (task.loss.empty()) continue;
        if (task.outputs.empty()) {
            return mylib::result<TrainPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1003 任务 \"" + task.name + "\" 声明了损失但没有输出 value");
        }
        if (task.head_spec.find("branch_node") == task.head_spec.end()) {
            return mylib::result<TrainPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1002 任务 \"" + task.name + "\" 的 head spec 缺 branch_node");
        }
        auto hs = head_spec_from_params(task.head_spec);
        if (!hs.ok()) {
            return mylib::result<TrainPlan>::failure(
                hs.error(), "V3TR1002 task \"" + task.name + "\": " + hs.message());
        }
        auto layout = derive_head_layout(hs.value());
        if (!layout.ok()) {
            return mylib::result<TrainPlan>::failure(
                layout.error(), "V3TR1004 task \"" + task.name + "\": " + layout.message());
        }
        const HeadLayout& lay = layout.value();
        const HeadSpec& spec = hs.value();

        LossNodeSpec ln;
        ln.task = task.name;
        ln.node = "loss/" + task.name;
        ln.output = "loss/" + task.name + "/scalar";
        ln.spec.name = task.name;
        ln.spec.nc = static_cast<int>(spec.num_classes);
        ln.spec.reg_max = static_cast<int>(spec.reg_max);
        ln.spec.max_k = lay.loss_mask_shape.size() > 1
                            ? static_cast<int>(lay.loss_mask_shape[1] / 3)
                            : 0;
        ln.spec.class_kpt_offset = lay.class_kpt_offset;
        ln.spec.class_kpt_channels = lay.class_kpt_channels;
        ln.spec.det_output.clear();
        ln.spec.kpt_output.clear();
        const bool is_det = spec.kind.find("det") != std::string::npos;
        const bool is_kpt = spec.kind.find("kpt") != std::string::npos;
        if (!is_det && !is_kpt) {
            return mylib::result<TrainPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1004 任务 \"" + task.name + "\" 的 kind \"" + spec.kind +
                    "\" 无法派生损失项");
        }
        if (is_det && is_kpt) {
            // 单值预测不能同时解释成 det 与 kpt 张量：本轮要求分任务/分张量声明
            return mylib::result<TrainPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1004 任务 \"" + task.name +
                    "\" 的 kind 同时含 det 与 kpt：请拆成两个任务（各自独立输出张量）");
        }
        ln.pred_value = task.outputs.front();
        if (!value_of.count(ln.pred_value)) {
            return mylib::result<TrainPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1003 任务 \"" + task.name + "\" 的输出 value \"" + ln.pred_value +
                    "\" 不在计划中");
        }
        if (is_det) ln.spec.det_output = ln.pred_value;
        if (is_kpt) ln.spec.kpt_output = ln.pred_value;

        // 表驱动：全局配置 + head spec 内的 loss_* 键（任务级覆盖）
        Params merged = train_opts.loss_params;
        merged["nc"] = I64(ln.spec.nc);
        merged["reg_max"] = I64(ln.spec.reg_max);
        merged["max_k"] = I64(ln.spec.max_k);
        merged["class_kpt_offset"] = I64List(ln.spec.class_kpt_offset);
        merged["class_kpt_channels"] = I64List(ln.spec.class_kpt_channels);
        for (const auto& [k, v] : task.head_spec) {
            if (k.rfind("loss_", 0) == 0) merged[k] = v;  // 任务级覆盖（只认 loss_*）
        }
        if (!loss::apply_loss_params(merged, ln.spec)) {
            return mylib::result<TrainPlan>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1004 任务 \"" + task.name +
                    "\" 的损失布局非法（class_kpt_offset/class_kpt_channels 长度 != nc）");
        }
        // vis 概率口径由 pose_head 的图事实派生（decode_folded=true ⇒ 输出已是 sigmoid
        // 概率，损失按 logit 空间 p-v 求导）。写入 plan 节点参数 ⇒ Trainer、TrainRunner
        // 与直接消费 plan 的路径共用同一口径，不再有 Trainer 本地分叉。
        if (is_kpt) {
            const Node* branch = nullptr;
            for (const auto& n : ir.nodes) {
                if (n.name == spec.branch_node) {
                    branch = &n;
                    break;
                }
            }
            if (branch != nullptr && branch->op_key == "pose_head") {
                bool folded = false;
                if (auto it = branch->params.find("decode_folded");
                    it != branch->params.end()) {
                    if (const auto* bv = std::get_if<bool>(&it->second)) {
                        folded = *bv;
                    } else if (const auto* iv = std::get_if<std::int64_t>(&it->second)) {
                        folded = (*iv != 0);
                    }
                }
                ln.spec.kpt_vis_is_probability = folded;
            }
        }
        tp.losses.push_back(std::move(ln));
    }
    if (tp.losses.empty()) {
        return mylib::result<TrainPlan>::failure(
            mylib::error_code::invalid_argument,
            "V3TR1001 train 变体要求 IR 至少一个任务声明 loss（IR 无损失声明）");
    }

    // ── 3) 追加损失节点 + 标量 value ─────────────────────────────────────────
    for (const auto& ln : tp.losses) {
        PlanNode n;
        n.name = ln.node;
        n.op_key = ln.spec.has_det() && ln.spec.has_kpt() ? "loss_det_kpt"
                                    : ln.spec.has_det()        ? "loss_det"
                                                               : "loss_kpt";
        n.version = 1;
        n.inputs["pred"] = ln.pred_value;
        n.outputs["loss"] = ln.output;
        n.params = loss_spec_to_params(ln, ln.spec);
        tp.plan.nodes.push_back(std::move(n));

        Value sv;
        sv.name = ln.output;
        sv.kind = ValueKind::activation;
        sv.dtype = DType::f32;
        sv.shape = {};  // 标量
        sv.layout = Layout::scalar;
        sv.bitmap_space = BitmapSpace::none;
        sv.producer = ln.node;
        tp.plan.values.push_back(std::move(sv));
    }

    // 追加损失 value 后重建成值表（values 扩容会令旧指针失效）
    value_of.clear();
    for (const auto& v : tp.plan.values) value_of[v.name] = &v;

    // ── 4) 反向序：由依赖图生成（贡献子图 = 损失输入的上游闭包）──────────────
    std::set<std::size_t> contributing;
    for (const auto& ln : tp.losses) {
        std::vector<std::size_t> stack;
        auto it = value_of.find(ln.pred_value);
        if (it == value_of.end() || it->second->producer.empty()) continue;
        auto ni = node_idx.find(it->second->producer);
        if (ni == node_idx.end()) continue;
        stack.push_back(ni->second);
        while (!stack.empty()) {
            const std::size_t idx = stack.back();
            stack.pop_back();
            if (!contributing.insert(idx).second) continue;
            for (const auto& [port, vname] : tp.plan.nodes[idx].inputs) {
                (void)port;
                auto vit = value_of.find(vname);
                if (vit == value_of.end() || vit->second->producer.empty()) continue;
                auto pit = node_idx.find(vit->second->producer);
                if (pit == node_idx.end()) continue;
                stack.push_back(pit->second);
            }
        }
    }
    if (contributing.empty()) {
        return mylib::result<TrainPlan>::failure(
            mylib::error_code::invalid_argument,
            "V3TR1005 反向序为空：损失输入没有生产者节点");
    }
    std::vector<std::string> rev;
    for (std::size_t i = tp.forward_node_count; i-- > 0;) {
        if (contributing.count(i)) rev.push_back(tp.plan.nodes[i].name);
    }
    tp.plan.backward_order = std::move(rev);

    // ── 5) 梯度缓冲（来自内存计划）：逐 value 追加 "grad/<value>" 槽 ─────────
    std::set<std::string> grad_values;
    for (const auto& ln : tp.losses) grad_values.insert(ln.pred_value);
    for (const auto& idx : contributing) {
        const PlanNode& n = tp.plan.nodes[idx];
        for (const auto& [port, vname] : n.inputs) {
            (void)port;
            grad_values.insert(vname);
        }
        for (const auto& [port, vname] : n.outputs) {
            (void)port;
            grad_values.insert(vname);
        }
    }
    int next_slot = 0;
    for (const auto& s : tp.plan.memory.slots) next_slot = std::max(next_slot, s.slot + 1);
    std::int64_t grad_total = 0;
    for (const auto& vn : grad_values) {
        auto vit = value_of.find(vn);
        if (vit == value_of.end()) continue;
        GradBuffer gb;
        gb.value = "grad/" + vn;
        gb.bytes = value_bytes(*vit->second);
        gb.slot = next_slot++;
        tp.grad_buffers.push_back(gb);

        MemorySlot ms;
        ms.slot = gb.slot;
        ms.value = gb.value;
        ms.size_bytes = gb.bytes;
        ms.dynamic = (gb.bytes == 0);
        ms.first_step = -1;
        ms.last_step = -1;
        tp.plan.memory.slots.push_back(std::move(ms));
        grad_total += gb.bytes;
    }
    std::sort(tp.plan.memory.slots.begin(), tp.plan.memory.slots.end(),
              [](const MemorySlot& a, const MemorySlot& b) { return a.value < b.value; });
    tp.plan.memory.arena_bytes += grad_total;
    // 峰值取可核算上界：前向激活全部存活 + 梯度缓冲总和（保守，不宣称精确最优）
    tp.plan.memory.peak_bytes += grad_total;

    // ── 6) 优化器/调度器绑定：配置随计划保存 ──────────────────────────────────
    // 同一份 TrainOptions 直接进计划（不再抄字段到第二个结构），只补派生位 stateful
    tp.options = train_opts;
    tp.options.stateful = (train_opts.optimizer != "sgd") || (train_opts.momentum != 0.0);

    tp.hash_cache_ = tp.plan.plan_hash();
    return mylib::result<TrainPlan>::success(std::move(tp));
}

}  // namespace AI::neural_network::v3::train

// weight_bind.cpp - 前端权重包按 canonical 节点名回填 ExecPlan（T3）
//
// 口径：
// - 参数槽：bundle.params[i] ↔ 计划算子 parameters()[i]（识别器与算子契约同序）；
//   逐张量校验元素数，应用 plan.nodes[i].weight_axis_perm（rank 匹配时），
//   恒等路径逐字节/逐元素拷贝（C5 位级）。
// - BN running 统计：不在 parameters() 槽内，按递归树 BN 出现序回填
//   （BN 自身命中即停；复合算子按 sub_operators() DFS —— 与
//   CheckpointIO::collect_bn_in_tree 同一契约）。
// - 优先级：本函数在 compile 的 IR 参数槽注入（V3C1018）之后执行，**覆盖**
//   统计值；IR 未声明统计时这里补真实统计（推理态 BN 不会退回缺省 0/1）。

#include "AI/neural_network/v3/frontend/weight_bind.h"

#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/v3/compile/weight_layout.h"
#include "AI/neural_network/v3/registry/registry.h"

#include <string>
#include <vector>

namespace AI::neural_network::v3::frontend {

namespace {

using operators::BatchNormOperator;
using operators::CompositeOperator;

void collect_bns(OperatorBase* op, std::vector<BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<BatchNormOperator*>(op)) {
        out.push_back(bn);  // BN 自身命中即停（不再递归其子算子）
        return;
    }
    if (auto* comp = dynamic_cast<CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

Tensor make_tensor(const WeightTensor& t) {
    return Tensor(t.shape, t.values);
}

WeightTensor from_fold(const registry::FoldTensor& t) {
    WeightTensor w;
    w.shape.assign(t.shape.begin(), t.shape.end());
    w.values = t.values;
    return w;
}

const PlanFusion* fusion_of(const ExecPlan& plan, const std::string& node) {
    for (const auto& f : plan.fusions) {
        if (f.node == node) return &f;
    }
    return nullptr;
}

}  // namespace

mylib::result<FrontendBindReport> bind_frontend_weights(
    ExecPlan& plan, const WeightBundle& bundle, const registry::Registry* reg) {
    FrontendBindReport rep;
    if (plan.operators.size() != plan.nodes.size()) {
        return mylib::result<FrontendBindReport>::failure(
            mylib::error_code::internal_error,
            "V3W1001 计划算子数 " + std::to_string(plan.operators.size()) +
                " 与节点数 " + std::to_string(plan.nodes.size()) + " 不等");
    }
    // T9 前置 D：有融合溯源时节点数天然不等（源节点数 ≥ 融合节点数），
    // 改按「每个节点要么有同名权重、要么有融合溯源」逐节点判定。
    if (plan.fusions.empty() && bundle.nodes.size() != plan.nodes.size()) {
        return mylib::result<FrontendBindReport>::failure(
            mylib::error_code::invalid_argument,
            "V3W1001 前端权重包节点数 " + std::to_string(bundle.nodes.size()) +
                " 与计划节点数 " + std::to_string(plan.nodes.size()) + " 不等");
    }

    // 先全量检查融合源节点是否齐备（确定性给出完整节点清单，不逐个失败）
    if (!plan.fusions.empty()) {
        if (!reg) {
            return mylib::result<FrontendBindReport>::failure(
                mylib::error_code::invalid_argument,
                "V3W1005 计划含 " + std::to_string(plan.fusions.size()) +
                    " 个融合节点，但未提供注册表 ⇒ 无法取 FusionRule::weight_fold "
                    "做三源权重合成");
        }
        std::string missing;
        for (const auto& f : plan.fusions) {
            for (const auto& s : f.sources) {
                if (!bundle.find(s)) {
                    missing += (missing.empty() ? "" : ", ") + s;
                }
            }
        }
        if (!missing.empty()) {
            return mylib::result<FrontendBindReport>::failure(
                mylib::error_code::not_found,
                "V3W1001 融合权重包缺少源节点: " + missing +
                    "（融合节点 " + std::to_string(plan.fusions.size()) +
                    " 个，权重包 " + std::to_string(bundle.nodes.size()) + " 个）");
        }
    }

    for (std::size_t ni = 0; ni < plan.nodes.size(); ++ni) {
        const PlanNode& pn = plan.nodes[ni];
        const NodeWeights* nw = bundle.find(pn.name);
        const PlanFusion* pf = fusion_of(plan, pn.name);
        if (!nw && !pf) {
            return mylib::result<FrontendBindReport>::failure(
                mylib::error_code::not_found,
                "V3W1001 前端权重包缺少同名节点: " + pn.name);
        }
        auto& dst_op = plan.operators[ni];
        if (!dst_op) {
            return mylib::result<FrontendBindReport>::failure(
                mylib::error_code::null_pointer,
                "V3W1001 计划算子为空: " + pn.name);
        }

        // ── 权重来源：直接回填 或 融合三源合成（T9 前置 D） ──
        std::vector<WeightTensor> src_params;
        std::vector<WeightTensor> src_mean;
        std::vector<WeightTensor> src_var;
        if (pf) {
            const registry::FusionRule* rule = reg->find_fusion(pf->rule);
            if (!rule) {
                return mylib::result<FrontendBindReport>::failure(
                    mylib::error_code::not_found,
                    "V3W1005 融合节点 " + pn.name + " 的规则 " + pf->rule +
                        " 未在注册表中登记");
            }
            if (!rule->weight_fold) {
                return mylib::result<FrontendBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1005 融合规则 " + pf->rule +
                        " 未声明 weight_fold ⇒ 无法把多源权重合成到节点 " + pn.name +
                        "（该规则只能用于结构与权重同形的折叠）");
            }
            std::vector<registry::FoldSourceNode> sources;
            sources.reserve(pf->sources.size());
            for (std::size_t si = 0; si < pf->sources.size(); ++si) {
                const NodeWeights* sw = bundle.find(pf->sources[si]);
                if (!sw) {  // 上文全量检查已覆盖，此处为防御
                    return mylib::result<FrontendBindReport>::failure(
                        mylib::error_code::not_found,
                        "V3W1001 融合节点 " + pn.name + " 缺少源节点权重: " +
                            pf->sources[si]);
                }
                registry::FoldSourceNode fsn;
                if (si < pf->source_params.size()) fsn.params = pf->source_params[si];
                for (const auto& t : sw->params) {
                    registry::FoldTensor ft;
                    ft.shape.assign(t.shape.begin(), t.shape.end());
                    ft.values = t.values;
                    fsn.param_tensors.push_back(std::move(ft));
                }
                for (const auto& t : sw->running_mean) {
                    registry::FoldTensor ft;
                    ft.shape.assign(t.shape.begin(), t.shape.end());
                    ft.values = t.values;
                    fsn.running_mean.push_back(std::move(ft));
                }
                for (const auto& t : sw->running_var) {
                    registry::FoldTensor ft;
                    ft.shape.assign(t.shape.begin(), t.shape.end());
                    ft.values = t.values;
                    fsn.running_var.push_back(std::move(ft));
                }
                sources.push_back(std::move(fsn));
            }
            // 源 op_key 由规则的 pattern 声明（链序），不依赖权重包
            for (std::size_t si = 0; si < sources.size() && si < rule->pattern.size();
                 ++si) {
                sources[si].op_key = rule->pattern[si];
            }
            auto folded = rule->weight_fold(sources);
            if (!folded.ok()) {
                return mylib::result<FrontendBindReport>::failure(
                    folded.error(), "V3W1005 融合节点 " + pn.name + " 规则 " +
                                        pf->rule + " 权重合成失败: " + folded.message());
            }
            const registry::FoldResult& fr = folded.value();
            for (const auto& t : fr.param_tensors) src_params.push_back(from_fold(t));
            for (const auto& t : fr.running_mean) src_mean.push_back(from_fold(t));
            for (const auto& t : fr.running_var) src_var.push_back(from_fold(t));
            ++rep.folded_nodes;
            rep.fold_source_nodes += pf->sources.size();
        } else {
            src_params = nw->params;
            src_mean = nw->running_mean;
            src_var = nw->running_var;
        }

        auto dst_params = dst_op->parameters();
        if (dst_params.size() != src_params.size()) {
            return mylib::result<FrontendBindReport>::failure(
                mylib::error_code::invalid_argument,
                "V3W1002 节点 " + pn.name + " 参数个数不等: 前端/合成 " +
                    std::to_string(src_params.size()) + " vs 计划 " +
                    std::to_string(dst_params.size()));
        }
        for (std::size_t pi = 0; pi < dst_params.size(); ++pi) {
            Parameter* dp = dst_params[pi];
            if (!dp) {
                return mylib::result<FrontendBindReport>::failure(
                    mylib::error_code::null_pointer,
                    "V3W1001 节点 " + pn.name + " 参数槽为空");
            }
            const WeightTensor& wt = src_params[pi];
            if (wt.shape.size() != dp->value().shape().size() &&
                !pn.weight_axis_perm.empty()) {
                // 轴置换需要 rank 一致才能确定映射；不一致直接拒绝（不静默）
                return mylib::result<FrontendBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1003 节点 " + pn.name + " 参数 " + std::to_string(pi) +
                        " 前端形状 rank 与计划槽 rank 不符");
            }
            Tensor t = make_tensor(wt);
            const bool apply_perm =
                !pn.weight_axis_perm.empty() &&
                t.shape().size() == pn.weight_axis_perm.size();
            if (apply_perm) {
                auto moved = compile::transpose_axes(t, pn.weight_axis_perm);
                if (!moved.ok()) {
                    return mylib::result<FrontendBindReport>::failure(
                        moved.error(), "V3W1004 节点 " + pn.name + " 参数 " +
                                           std::to_string(pi) + ": " + moved.message());
                }
                t = std::move(moved).value();
                ++rep.tensors_permuted;
            }
            if (t.size() != dp->value().size()) {
                return mylib::result<FrontendBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1003 节点 " + pn.name + " 参数 " + std::to_string(pi) +
                        " 元素数不等: 前端 " + std::to_string(t.size()) + " vs 计划 " +
                        std::to_string(dp->value().size()));
            }
            dp->value() = std::move(t);
            dp->touch();
            ++rep.tensors_copied;
            rep.elements_copied += dp->value().size();
        }

        // BN running 统计（parameters() 之外）
        std::vector<BatchNormOperator*> bns;
        collect_bns(dst_op.get(), bns);
        if (bns.size() != src_mean.size() || bns.size() != src_var.size()) {
            return mylib::result<FrontendBindReport>::failure(
                mylib::error_code::invalid_argument,
                "V3W1003 节点 " + pn.name + " 的 BN running 统计个数不符: 计划 " +
                    std::to_string(bns.size()) + " vs 前端/合成 " +
                    std::to_string(src_mean.size()) + "/" +
                    std::to_string(src_var.size()));
        }
        for (std::size_t bi = 0; bi < bns.size(); ++bi) {
            const WeightTensor& mean = src_mean[bi];
            const WeightTensor& var = src_var[bi];
            if (mean.values.size() != var.values.size()) {
                return mylib::result<FrontendBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1003 节点 " + pn.name + " 的 BN running 统计长度不一致");
            }
            core::aligned_vector<float> m(mean.values.begin(), mean.values.end());
            core::aligned_vector<float> v(var.values.begin(), var.values.end());
            auto seeded = bns[bi]->set_running(m, v);
            if (!seeded.ok()) {
                return mylib::result<FrontendBindReport>::failure(
                    seeded.error(), "V3W1003 节点 " + pn.name +
                                        " 的 BN running 统计回填失败: " +
                                        seeded.message());
            }
            ++rep.bn_running_sets;
        }
        ++rep.nodes_bound;
    }
    return mylib::result<FrontendBindReport>::success(std::move(rep));
}

}  // namespace AI::neural_network::v3::frontend

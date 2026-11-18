// weight_layout.cpp - 权重重排（轴置换）与按名回填 ExecPlan
//
// 语义（方案 §6 T2 pass 2 / C5 逐位对拍）：
// - 恒等置换（v1 原生布局）：逐字节拷贝 ⇒ 与源算子 memcmp 全等（默认路径）
// - 非恒等置换：只允许来自 CompileOptions::weight_axis_perm 的声明（编译期写进
//   plan.nodes[i].weight_axis_perm），此处按张量 rank 校验后执行 N 维转置
// - 按算子名配对（决策 14）：不依赖计划拓扑序与保存序一致，规避 ONNX 按索引
//   匹配的错位风险
//
// 错误码：V3W1001 源缺同名算子 / V3W1002 参数个数不等 /
//         V3W1003 张量形状与源不一致 / V3W1004 轴置换与 rank 不符

#include "AI/neural_network/v3/compile/weight_layout.h"

// BN 的 running 统计不是 parameters() 槽（parameters() 仅 gamma/beta），但推理态
// 归一化必须用它；来源侧由 CheckpointIO 载入（checkpoint_io.cpp:786-817）。
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"

#include <algorithm>
#include <numeric>

namespace AI::neural_network::v3::compile {

namespace {

using operators::BatchNormOperator;
using operators::CompositeOperator;

// 融合溯源（T9 主轮）：融合节点 ← 源节点名 + 规则名
const PlanFusion* fusion_of(const ExecPlan& plan, const std::string& node) {
    for (const auto& f : plan.fusions) {
        if (f.node == node) return &f;
    }
    return nullptr;
}

// 复合算子递归树内的 BN（自身命中即停；与 frontend/weight_bind.cpp 同一契约）
void collect_bns(OperatorBase* op, std::vector<BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

// 参数张量 → 注册表合成契约的张量（T9 主轮：v1 算子表 → FusionRule::weight_fold）
registry::FoldTensor to_fold_tensor(const Tensor& t) {
    registry::FoldTensor ft;
    ft.shape.assign(t.shape().begin(), t.shape().end());
    if (t.size() > 0) ft.values.assign(t.data(), t.data() + t.size());
    return ft;
}

registry::FoldTensor to_fold_vec(const core::aligned_vector<float>& v) {
    registry::FoldTensor ft;
    ft.shape = {v.size()};
    ft.values.assign(v.begin(), v.end());
    return ft;
}

// dst 轴 d 取 src 轴 perm[d]；返回与 src 同元素数的新张量
Tensor transpose_impl(const Tensor& src, const std::vector<int>& perm) {
    const std::vector<size_t>& ss = src.shape();
    const size_t rank = ss.size();
    // dst 形状
    std::vector<size_t> ds(rank);
    for (size_t d = 0; d < rank; ++d) ds[d] = ss[static_cast<size_t>(perm[d])];

    Tensor dst(ds);
    auto& dv = dst.values();
    const auto& sv = src.values();
    dv.resize(sv.size());
    if (sv.empty()) return dst;

    // src 各维步长
    std::vector<size_t> sstride(rank, 1);
    for (size_t k = rank; k-- > 1;) {
        sstride[k - 1] = sstride[k] * ss[k];
    }
    // 逐 dst 线性下标 → 坐标 → src 下标
    std::vector<size_t> coord(rank, 0);
    for (size_t idx = 0; idx < dv.size(); ++idx) {
        size_t sidx = 0;
        for (size_t d = 0; d < rank; ++d) {
            sidx += coord[d] * sstride[static_cast<size_t>(perm[d])];
        }
        dv[idx] = sv[sidx];
        // 进位（按 dst 形状）
        for (size_t d = rank; d-- > 0;) {
            if (++coord[d] < ds[d]) break;
            coord[d] = 0;
        }
    }
    return dst;
}

}  // namespace

mylib::result<Tensor> transpose_axes(const Tensor& src,
                                     const std::vector<int>& perm) {
    if (perm.empty()) {
        return mylib::result<Tensor>::success(src);  // 恒等
    }
    const size_t rank = src.shape().size();
    if (perm.size() != rank) {
        return mylib::result<Tensor>::failure(
            mylib::error_code::invalid_argument,
            "V3W1004 轴置换长度 " + std::to_string(perm.size()) +
                " 与张量 rank " + std::to_string(rank) + " 不符");
    }
    std::vector<int> sorted = perm;
    std::sort(sorted.begin(), sorted.end());
    for (size_t i = 0; i < sorted.size(); ++i) {
        if (sorted[i] != static_cast<int>(i)) {
            return mylib::result<Tensor>::failure(
                mylib::error_code::invalid_argument,
                "V3W1004 轴置换不是 0..n-1 排列");
        }
    }
    bool identity = true;
    for (size_t i = 0; i < perm.size(); ++i) {
        if (perm[i] != static_cast<int>(i)) { identity = false; break; }
    }
    if (identity) return mylib::result<Tensor>::success(src);
    return mylib::result<Tensor>::success(transpose_impl(src, perm));
}

mylib::result<WeightBindReport> bind_weights(
    ExecPlan& plan,
    const std::vector<std::string>& src_names,
    const std::vector<std::shared_ptr<OperatorBase>>& src_ops,
    const registry::Registry* reg) {
    WeightBindReport rep;
    if (plan.operators.size() != plan.nodes.size()) {
        return mylib::result<WeightBindReport>::failure(
            mylib::error_code::internal_error,
            "V3W1001 计划算子数 " + std::to_string(plan.operators.size()) +
                " 与节点数 " + std::to_string(plan.nodes.size()) + " 不等");
    }
    if (src_names.size() != src_ops.size()) {
        return mylib::result<WeightBindReport>::failure(
            mylib::error_code::invalid_argument,
            "V3W1001 源名字表 " + std::to_string(src_names.size()) +
                " 与算子表 " + std::to_string(src_ops.size()) + " 不等长");
    }
    if (!plan.fusions.empty() && !reg) {
        return mylib::result<WeightBindReport>::failure(
            mylib::error_code::invalid_argument,
            "V3W1005 计划含 " + std::to_string(plan.fusions.size()) +
                " 个融合节点，但未提供注册表 ⇒ 无法取 FusionRule::weight_fold "
                "做三源权重合成");
    }
    std::map<std::string, size_t> idx_of;
    for (size_t i = 0; i < src_names.size(); ++i) idx_of[src_names[i]] = i;

    for (size_t ni = 0; ni < plan.nodes.size(); ++ni) {
        const PlanNode& pn = plan.nodes[ni];

        // ── T9 主轮：融合节点按溯源做三源权重合成（v1 算子表 / checkpoint 路线）──
        // 与 frontend/weight_bind.cpp 的 bind_frontend_weights 同口径：合成公式只在
        // 注册表 FusionRule::weight_fold；本函数只搬运「源算子的权重张量与 running
        // 统计」并写回合成结果。
        if (const PlanFusion* pf = fusion_of(plan, pn.name)) {
            const registry::FusionRule* rule = reg->find_fusion(pf->rule);
            if (!rule) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::not_found,
                    "V3W1005 融合节点 " + pn.name + " 的规则 " + pf->rule +
                        " 未在注册表中登记");
            }
            if (!rule->weight_fold) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1005 融合规则 " + pf->rule +
                        " 未声明 weight_fold ⇒ 无法把多源权重合成到节点 " + pn.name);
            }
            std::vector<registry::FoldSourceNode> sources;
            sources.reserve(pf->sources.size());
            std::string missing;
            for (size_t si = 0; si < pf->sources.size(); ++si) {
                const std::string& sname = pf->sources[si];
                auto sit = idx_of.find(sname);
                if (sit == idx_of.end() || !src_ops[sit->second]) {
                    missing += (missing.empty() ? "" : ", ") + sname;
                    continue;
                }
                const auto& src_op = src_ops[sit->second];
                registry::FoldSourceNode fsn;
                fsn.op_key = (si < rule->pattern.size()) ? rule->pattern[si]
                                                         : src_op->type();
                if (si < pf->source_params.size()) fsn.params = pf->source_params[si];
                for (const Parameter* sp : src_op->parameters()) {
                    if (!sp) {
                        return mylib::result<WeightBindReport>::failure(
                            mylib::error_code::null_pointer,
                            "V3W1001 融合源算子 " + sname + " 的参数槽为空");
                    }
                    fsn.param_tensors.push_back(to_fold_tensor(sp->value()));
                }
                std::vector<BatchNormOperator*> src_bns;
                collect_bns(src_op.get(), src_bns);
                for (auto* bn : src_bns) {
                    fsn.running_mean.push_back(to_fold_vec(bn->running_mean()));
                    fsn.running_var.push_back(to_fold_vec(bn->running_var()));
                }
                sources.push_back(std::move(fsn));
            }
            if (!missing.empty()) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::not_found,
                    "V3W1001 融合节点 " + pn.name + " 缺少源算子（v1 算子表）: " +
                        missing);
            }
            auto folded = rule->weight_fold(sources);
            if (!folded.ok()) {
                return mylib::result<WeightBindReport>::failure(
                    folded.error(), "V3W1005 融合节点 " + pn.name + " 规则 " +
                                        pf->rule + " 权重合成失败: " + folded.message());
            }
            const registry::FoldResult& fr = folded.value();
            auto& dst_op = plan.operators[ni];
            if (!dst_op) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::null_pointer,
                    "V3W1001 计划算子为空: " + pn.name);
            }
            auto dst_params = dst_op->parameters();
            if (dst_params.size() != fr.param_tensors.size()) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1002 融合节点 " + pn.name + " 参数个数不等: 合成 " +
                        std::to_string(fr.param_tensors.size()) + " vs 计划 " +
                        std::to_string(dst_params.size()));
            }
            for (size_t pi = 0; pi < dst_params.size(); ++pi) {
                Parameter* dp = dst_params[pi];
                if (!dp) {
                    return mylib::result<WeightBindReport>::failure(
                        mylib::error_code::null_pointer,
                        "V3W1001 融合节点 " + pn.name + " 参数槽为空");
                }
                const registry::FoldTensor& ft = fr.param_tensors[pi];
                std::vector<std::size_t> shape(ft.shape.begin(), ft.shape.end());
                Tensor t(shape, ft.values);
                if (t.size() != dp->value().size()) {
                    return mylib::result<WeightBindReport>::failure(
                        mylib::error_code::invalid_argument,
                        "V3W1003 融合节点 " + pn.name + " 参数 " +
                            std::to_string(pi) + " 元素数不等: 合成 " +
                            std::to_string(t.size()) + " vs 计划 " +
                            std::to_string(dp->value().size()));
                }
                const bool apply_perm = !pn.weight_axis_perm.empty() &&
                                        t.shape().size() == pn.weight_axis_perm.size();
                if (apply_perm) {
                    auto moved = transpose_axes(t, pn.weight_axis_perm);
                    if (!moved.ok()) {
                        return mylib::result<WeightBindReport>::failure(
                            moved.error(), "V3W1004 融合节点 " + pn.name + " 参数 " +
                                               std::to_string(pi) + ": " +
                                               moved.message());
                    }
                    dp->value() = std::move(moved).value();
                    ++rep.tensors_permuted;
                } else {
                    dp->value() = std::move(t);
                }
                dp->touch();
                ++rep.tensors_copied;
                rep.elements_copied += dp->value().size();
            }
            // 融合节点内 BN running 统计（残差恒等 BN：γ=1 / β=0 / μ=0 / σ²=1-eps）
            std::vector<BatchNormOperator*> dst_bns;
            collect_bns(dst_op.get(), dst_bns);
            if (dst_bns.size() != fr.running_mean.size() ||
                dst_bns.size() != fr.running_var.size()) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1003 融合节点 " + pn.name + " 的 BN running 统计个数不符: 计划 " +
                        std::to_string(dst_bns.size()) + " vs 合成 " +
                        std::to_string(fr.running_mean.size()) + "/" +
                        std::to_string(fr.running_var.size()));
            }
            for (size_t bi = 0; bi < dst_bns.size(); ++bi) {
                const auto& m = fr.running_mean[bi].values;
                const auto& v = fr.running_var[bi].values;
                if (m.size() != v.size() ||
                    m.size() != dst_bns[bi]->running_mean().size()) {
                    return mylib::result<WeightBindReport>::failure(
                        mylib::error_code::invalid_argument,
                        "V3W1003 融合节点 " + pn.name + " 的 BN running 统计长度不符");
                }
                core::aligned_vector<float> am(m.begin(), m.end());
                core::aligned_vector<float> av(v.begin(), v.end());
                auto seeded = dst_bns[bi]->set_running(am, av);
                if (!seeded.ok()) {
                    return mylib::result<WeightBindReport>::failure(
                        seeded.error(), "V3W1003 融合节点 " + pn.name +
                                            " 的 BN running 统计回填失败: " +
                                            seeded.message());
                }
            }
            ++rep.folded_nodes;
            rep.fold_source_nodes += pf->sources.size();
            ++rep.nodes_bound;
            continue;
        }

        auto it = idx_of.find(pn.name);
        if (it == idx_of.end()) {
            return mylib::result<WeightBindReport>::failure(
                mylib::error_code::not_found,
                "V3W1001 源算子表缺少同名节点: " + pn.name);
        }
        const auto& src_op = src_ops[it->second];
        auto& dst_op = plan.operators[ni];
        if (!src_op || !dst_op) {
            return mylib::result<WeightBindReport>::failure(
                mylib::error_code::null_pointer,
                "V3W1001 算子为空: " + pn.name);
        }
        auto src_params = src_op->parameters();
        auto dst_params = dst_op->parameters();
        if (src_params.size() != dst_params.size()) {
            return mylib::result<WeightBindReport>::failure(
                mylib::error_code::invalid_argument,
                "V3W1002 节点 " + pn.name + " 参数个数不等: 源 " +
                    std::to_string(src_params.size()) + " vs 计划 " +
                    std::to_string(dst_params.size()));
        }
        bool bound = false;
        for (size_t pi = 0; pi < src_params.size(); ++pi) {
            const Parameter* sp = src_params[pi];
            Parameter* dp = dst_params[pi];
            if (!sp || !dp) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::null_pointer,
                    "V3W1001 节点 " + pn.name + " 参数槽为空");
            }
            const Tensor& st = sp->value();
            if (st.size() != dp->value().size()) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1003 节点 " + pn.name + " 参数 " + std::to_string(pi) +
                        " 元素数不等: 源 " + std::to_string(st.size()) +
                        " vs 计划 " + std::to_string(dp->value().size()));
            }
            // 轴置换按 rank 匹配应用：rank 与置换长度不等的张量（如 conv 偏置）
            // 视为恒等（布局声明只作用于同 rank 的权重张量，如 4D 卷积核）
            const bool apply_perm =
                !pn.weight_axis_perm.empty() &&
                st.shape().size() == pn.weight_axis_perm.size();
            auto moved = apply_perm ? transpose_axes(st, pn.weight_axis_perm)
                                    : mylib::result<Tensor>::success(st);
            if (!moved.ok()) {
                return mylib::result<WeightBindReport>::failure(
                    moved.error(), "V3W1004 节点 " + pn.name + " 参数 " +
                                       std::to_string(pi) + ": " + moved.message());
            }
            if (apply_perm) {
                const Tensor& t = moved.value();
                if (t.shape().size() != dp->value().shape().size()) {
                    return mylib::result<WeightBindReport>::failure(
                        mylib::error_code::invalid_argument,
                        "V3W1003 节点 " + pn.name + " 参数 " + std::to_string(pi) +
                            " 轴置换后 rank 不符");
                }
                dp->value() = t;
                ++rep.tensors_permuted;
            } else {
                dp->value() = st;  // 恒等：逐字节拷贝（位级门）
            }
            dp->touch();  // 权重版本置脏（外部加载语义，同 Parameter::touch 注释）
            ++rep.tensors_copied;
            rep.elements_copied += st.size();
            bound = true;
        }

        // BN 推理统计随参数一起回填：running_mean/running_var 不是 parameters() 槽，
        // 只按参数列表拷贝会漏掉它们；eval 计划（infer 变体）用 running 统计归一化，
        // 漏回填会退回算子缺省 0/1 ⇒ 与 V1 推理输出位级不等（本用例的真因）。
        //
        // 与 compile.cpp 的「IR 参数槽注入」优先级（T2 前置裁定）：编译期注入先发生，
        // 本函数后执行并**覆盖**统计 —— 权重是 running 统计的事实来源，IR 只承载
        // 结构参数；T3 ONNX 前端即此口径（统计在 WeightBundle，不在 IR params）。
        if (pn.op_key == "batch_norm") {
            auto& src_bn = static_cast<operators::BatchNormOperator&>(*src_op);
            auto& dst_bn = static_cast<operators::BatchNormOperator&>(*dst_op);
            if (src_bn.running_mean().size() != dst_bn.running_mean().size() ||
                src_bn.running_var().size() != dst_bn.running_var().size()) {
                return mylib::result<WeightBindReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3W1003 节点 " + pn.name +
                        " 的 BN running 统计长度与计划算子不一致");
            }
            auto seeded = dst_bn.set_running(src_bn.running_mean(),
                                             src_bn.running_var());
            if (!seeded.ok()) {
                return mylib::result<WeightBindReport>::failure(
                    seeded.error(), "V3W1003 节点 " + pn.name +
                                        " 的 BN running 统计回填失败: " +
                                        seeded.message());
            }
        }
        if (bound || src_params.empty()) ++rep.nodes_bound;
    }
    return mylib::result<WeightBindReport>::success(std::move(rep));
}

}  // namespace AI::neural_network::v3::compile

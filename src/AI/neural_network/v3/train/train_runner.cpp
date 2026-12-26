// train_runner.cpp - T7 训练执行器（plan 驱动前向 / 损失 / 反向 / 优化器）
//
// 实现要点：
// - 值槽 slots_ 按 plan.values 下标分配（并行派发时各节点只写自己的输出下标 ⇒ 无竞争）
// - 反向严格按 plan.backward_order；每个节点的输出梯度累积后一次性喂给 backward(_multi)，
//   输入梯度按节点端口序（= 前向取入序，map 字典序）加回对应 value 的梯度
// - 检查点：参数按 uint32 位模式十六进制落盘（往返位精确），无状态 SGD 可续训

#include "AI/neural_network/v3/train/train_runner.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>

namespace AI::neural_network::v3::train {

namespace {

constexpr std::size_t kNoGradView = static_cast<std::size_t>(-1);

training::OptimizerKind optimizer_kind(const std::string& name) {
    if (name == "adam") return training::OptimizerKind::Adam;
    if (name == "adamw") return training::OptimizerKind::AdamW;
    return training::OptimizerKind::SGD;
}

std::string hex_u32(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%08x", bits);
    return std::string(buf);
}

bool parse_hex_u32(const std::string& s, float& out) {
    if (s.size() != 8) return false;
    std::uint32_t bits = 0;
    for (char c : s) {
        bits <<= 4;
        if (c >= '0' && c <= '9') bits |= static_cast<std::uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') bits |= static_cast<std::uint32_t>(c - 'a' + 10);
        else return false;
    }
    std::memcpy(&out, &bits, sizeof(out));
    return true;
}

}  // namespace

const char* forward_mode_name(ForwardMode m) noexcept {
    switch (m) {
        case ForwardMode::sequential: return "sequential";
        case ForwardMode::parallel: return "parallel";
    }
    return "sequential";
}

TrainRunner::TrainRunner(const TrainPlan& plan, ForwardMode mode)
    : plan_(plan), mode_(mode) {
    if (plan_.plan.variant != PlanVariant::train) {
        error_ = "V3TR1006 计划不是 train 变体";
        return;
    }
    if (plan_.forward_node_count == 0 ||
        plan_.plan.operators.size() < plan_.forward_node_count) {
        error_ = "V3TR1006 前向节点数超过算子实例数（算子数与节点数不符）";
        return;
    }
    if (plan_.losses.empty()) {
        error_ = "V3TR1006 train 计划没有损失节点";
        return;
    }
    for (std::size_t i = 0; i < plan_.plan.values.size(); ++i) {
        value_idx_[plan_.plan.values[i].name] = i;
    }
    for (std::size_t i = 0; i < plan_.plan.nodes.size(); ++i) {
        node_idx_[plan_.plan.nodes[i].name] = i;
    }
    slots_.resize(plan_.plan.values.size());

    // ── 梯度缓冲：唯一来源 = plan.grad_buffers + plan.memory 的 grad/<value> 槽 ──
    // 静态槽按 MemorySlot::size_bytes 分进 arena（偏移即槽内位置）；动态槽首次写入分配。
    grad_view_of_value_.assign(plan_.plan.values.size(), kNoGradView);
    std::map<std::string, const MemorySlot*> mem_slot_of;
    for (const auto& s : plan_.plan.memory.slots) mem_slot_of[s.value] = &s;
    if (plan_.grad_buffers.empty()) {
        error_ = "V3TR1006 train 计划没有梯度缓冲（plan.memory 无 grad 槽）";
        return;
    }
    std::size_t arena_floats = 0;
    for (const auto& gb : plan_.grad_buffers) {
        auto mit = mem_slot_of.find(gb.value);
        if (mit == mem_slot_of.end() || mit->second->slot != gb.slot ||
            mit->second->size_bytes != gb.bytes) {
            error_ = "V3TR1006 梯度缓冲 " + gb.value + " 不在内存计划槽中（槽号/字节不符）";
            return;
        }
        GradBufferView v;
        v.value = gb.value;
        v.slot = gb.slot;
        v.bytes = gb.bytes;
        if (gb.bytes > 0) {
            v.offset = arena_floats;
            v.count = static_cast<std::size_t>(gb.bytes) / sizeof(float);
            arena_floats += v.count;
        } else {
            v.dynamic = true;
        }
        grad_buffers_.push_back(std::move(v));
    }
    grad_arena_.assign(arena_floats, 0.0f);
    dyn_grads_.resize(grad_buffers_.size());
    for (std::size_t i = 0; i < grad_buffers_.size(); ++i) {
        grad_view_of_name_[grad_buffers_[i].value] = i;
        const std::string& gname = grad_buffers_[i].value;
        if (gname.rfind("grad/", 0) == 0) {
            auto vit = value_idx_.find(gname.substr(5));
            if (vit != value_idx_.end()) grad_view_of_value_[vit->second] = i;
        }
    }

    training::OptimizerConfig cfg;
    cfg.kind = optimizer_kind(plan_.options.optimizer);
    cfg.learning_rate = static_cast<float>(plan_.options.lr);
    cfg.momentum = static_cast<float>(plan_.options.momentum);
    cfg.weight_decay = static_cast<float>(plan_.options.weight_decay);
    opt_ = std::make_unique<training::Optimizer>(cfg);

    // 参数登记（去重：同一 Parameter* 只登一次；跨算子共享实例只出现一次）
    std::vector<Parameter*> uniq;
    for (std::size_t i = 0; i < plan_.forward_node_count; ++i) {
        auto& op = plan_.plan.operators[i];
        if (!op) continue;
        for (auto* p : op->parameters()) {
            if (std::find(uniq.begin(), uniq.end(), p) != uniq.end()) continue;
            uniq.push_back(p);
            params_.push_back(p);
            param_names_.push_back(plan_.plan.nodes[i].name + "/param" +
                                   std::to_string(params_.size()));
        }
    }
    if (params_.empty()) {
        error_ = "V3TR1006 train 计划没有可训练参数";
        return;
    }
    auto reg = opt_->add_parameters(params_);
    if (!reg.ok()) {
        error_ = "V3TR1006 优化器登记参数失败: " + reg.message();
    }
}

const GradBufferView* TrainRunner::grad_buffer(const std::string& value) const {
    auto it = grad_view_of_name_.find(value);
    if (it == grad_view_of_name_.end()) return nullptr;
    return &grad_buffers_[it->second];
}

const float* TrainRunner::grad_buffer_data(const std::string& value) const {
    auto it = grad_view_of_name_.find(value);
    if (it == grad_view_of_name_.end()) return nullptr;
    const GradBufferView& v = grad_buffers_[it->second];
    if (v.dynamic) {
        const auto& d = dyn_grads_[it->second];
        return d.empty() ? nullptr : d.data();
    }
    return grad_arena_.empty() ? nullptr : grad_arena_.data() + v.offset;
}

mylib::result<void> TrainRunner::forward_slots(const std::vector<Tensor>& inputs) {
    if (inputs.size() != plan_.plan.input_values.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3TR1009 输入数 " + std::to_string(inputs.size()) + " 与计划输入数 " +
                std::to_string(plan_.plan.input_values.size()) + " 不匹配");
    }
    // 清空值槽（保留容量；并行派发各节点只写自己的输出下标）
    for (std::size_t i = 0; i < slots_.size(); ++i) slots_[i] = Tensor();
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        slots_[value_idx_[plan_.plan.input_values[i]]] = inputs[i];
    }

    const std::size_t fwd = plan_.forward_node_count;
    auto run_node = [&](std::size_t ni) -> mylib::result<void> {
        const PlanNode& n = plan_.plan.nodes[ni];
        auto& op = plan_.plan.operators[ni];
        std::vector<Tensor> in;
        in.reserve(n.inputs.size());
        for (const auto& [port, vname] : n.inputs) {  // map 字典序 = 取入序
            (void)port;
            auto it = value_idx_.find(vname);
            if (it == value_idx_.end()) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3TR1007 节点 " + n.name + " 的输入值未知: " + vname);
            }
            in.push_back(slots_[it->second]);
        }
        mylib::result<Tensor> f = mylib::result<Tensor>::failure(
            mylib::error_code::internal_error, "V3TR1007 未执行");
        if (in.empty()) {
            return mylib::result<void>::failure(
                mylib::error_code::invalid_argument, "V3TR1007 节点无输入: " + n.name);
        }
        f = (in.size() == 1) ? op->forward(in[0]) : op->forward_multi(in);
        if (!f.ok()) {
            return mylib::result<void>::failure(
                f.error(), "V3TR1007 节点 [" + n.name + "] forward 失败: " + f.message());
        }
        slots_[value_idx_[n.outputs.begin()->second]] = std::move(f).value();
        return mylib::result<void>::success();
    };

    if (mode_ == ForwardMode::sequential) {
        for (std::size_t ni = 0; ni < fwd; ++ni) {
            auto r = run_node(ni);
            if (!r.ok()) return r;
        }
        return mylib::result<void>::success();
    }

    // 节点级并行：按 plan 依赖构建就绪集（整节点 forward；批内并发上限 4）
    std::vector<int> indeg(fwd, 0);
    std::vector<std::vector<std::size_t>> succ(fwd);
    for (std::size_t ni = 0; ni < fwd; ++ni) {
        for (const auto& [port, vname] : plan_.plan.nodes[ni].inputs) {
            (void)port;
            for (std::size_t pj = 0; pj < fwd; ++pj) {
                bool hit = false;
                for (const auto& [p2, v2] : plan_.plan.nodes[pj].outputs) {
                    (void)p2;
                    if (v2 == vname) hit = true;
                }
                if (hit) {
                    ++indeg[ni];
                    succ[pj].push_back(ni);
                    break;
                }
            }
        }
    }
    std::vector<std::size_t> ready;
    for (std::size_t i = 0; i < fwd; ++i) if (indeg[i] == 0) ready.push_back(i);
    std::size_t done = 0;
    while (!ready.empty()) {
        std::sort(ready.begin(), ready.end());
        std::vector<std::size_t> batch(ready.begin(), ready.end());
        ready.clear();
        constexpr std::size_t kMaxThreads = 4;
        std::vector<std::string> errs(batch.size());
        for (std::size_t b0 = 0; b0 < batch.size(); b0 += kMaxThreads) {
            const std::size_t b1 = std::min(batch.size(), b0 + kMaxThreads);
            std::vector<std::thread> threads;
            for (std::size_t b = b0; b < b1; ++b) {
                threads.emplace_back([&, b]() {
                    auto r = run_node(batch[b]);
                    if (!r.ok()) errs[b] = r.message();
                });
            }
            for (auto& t : threads) t.join();
        }
        for (std::size_t b = 0; b < batch.size(); ++b) {
            if (!errs[b].empty()) {
                return mylib::result<void>::failure(
                    mylib::error_code::internal_error, errs[b]);
            }
            ++done;
            for (std::size_t s : succ[batch[b]]) {
                if (--indeg[s] == 0) ready.push_back(s);
            }
        }
    }
    if (done != fwd) {
        return mylib::result<void>::failure(
            mylib::error_code::internal_error, "V3TR1007 前向依赖图未跑完（存在环或缺失生产）");
    }
    return mylib::result<void>::success();
}

mylib::result<loss::LossResult> TrainRunner::run_loss(const TrainInputs& in) {
    loss::LossResult total;
    for (const auto& ln : plan_.losses) {
        auto pit = value_idx_.find(ln.pred_value);
        if (pit == value_idx_.end()) {
            return mylib::result<loss::LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1009 损失节点 " + ln.node + " 的预测值未知: " + ln.pred_value);
        }
        const Tensor& pred = slots_[pit->second];
        std::vector<float> det_pred, kpt_pred;
        if (!ln.spec.det_output.empty() && !ln.spec.kpt_output.empty()) {
            return mylib::result<loss::LossResult>::failure(
                mylib::error_code::invalid_argument,
                "V3TR1009 单值预测不能同时作 det 与 kpt 项（需分任务/分张量）");
        }
        bool kpt_channel_major = false;
        int kpt_kc = 0;
        int kpt_a = 0;
        if (ln.spec.has_det()) {
            det_pred.assign(pred.values().begin(), pred.values().end());
        } else {
            const int kc = ln.spec.kpt_channels();
            // pose_head 输出布局 [1,kc,A]（通道主序）；loss 的 kpt 预测口径是 [A,kc]
            // （anchor 主序，与 T7 合成链路 dense 输出 {A,kc} 一致）。按运行期张量形状
            // 判定并转置，梯度再转回通道主序与 value 形状对齐（否则静默按错布局算损）。
            if (kc > 0 && pred.ndim() == 3 && pred.dim(0) == 1 &&
                static_cast<int>(pred.dim(1)) == kc) {
                kpt_channel_major = true;
                kpt_kc = kc;
                kpt_a = static_cast<int>(pred.dim(2));
                kpt_pred.assign(static_cast<std::size_t>(kpt_a) * static_cast<std::size_t>(kc),
                                0.0f);
                const float* pdata = pred.data();
                for (int c = 0; c < kc; ++c) {
                    for (int a = 0; a < kpt_a; ++a) {
                        kpt_pred[static_cast<std::size_t>(a) * kc + c] =
                            pdata[static_cast<std::size_t>(c) * kpt_a + a];
                    }
                }
            } else {
                kpt_pred.assign(pred.values().begin(), pred.values().end());
            }
        }
        auto lr = loss::compute_loss(ln.spec, det_pred, kpt_pred, in.det, in.kpt);
        if (!lr.ok()) {
            return mylib::result<loss::LossResult>::failure(
                lr.error(), "V3TR1007 任务 [" + ln.task + "] 损失计算失败: " + lr.message());
        }
        const auto& one = lr.value();
        total.total += one.total;
        for (const auto& [k, v] : one.parts) total.parts[k] += v;
        for (const auto& [k, v] : one.weighted) total.weighted[k] += v;
        total.positives = std::max(total.positives, one.positives);
        for (const auto& [name, g] : one.d_outputs) {
            if (kpt_channel_major && name == ln.spec.kpt_output &&
                g.size() == static_cast<std::size_t>(kpt_a) * static_cast<std::size_t>(kpt_kc)) {
                std::vector<float> cm(static_cast<std::size_t>(kpt_kc) *
                                          static_cast<std::size_t>(kpt_a),
                                      0.0f);
                for (int c = 0; c < kpt_kc; ++c) {
                    for (int a = 0; a < kpt_a; ++a) {
                        cm[static_cast<std::size_t>(c) * kpt_a + a] =
                            g[static_cast<std::size_t>(a) * kpt_kc + c];
                    }
                }
                total.d_outputs[name] = std::move(cm);
            } else {
                total.d_outputs[name] = g;
            }
        }
        for (const auto& [k, v] : one.parts) (void)v;
    }
    return mylib::result<loss::LossResult>::success(std::move(total));
}

mylib::result<loss::LossResult> TrainRunner::step(const TrainInputs& in) {
    if (!valid()) {
        return mylib::result<loss::LossResult>::failure(
            mylib::error_code::invalid_argument, error_);
    }
    last_value_grads_.clear();
    auto fw = forward_slots(in.inputs);
    if (!fw.ok()) {
        return mylib::result<loss::LossResult>::failure(fw.error(), fw.message());
    }
    auto lr = run_loss(in);
    if (!lr.ok()) {
        return mylib::result<loss::LossResult>::failure(lr.error(), lr.message());
    }

    // 参数梯度清零（保留长度）；值梯度不另分配：直接写 plan.memory 的 grad/<value> 槽
    // （vgrad_size[value 下标] == 0 表示本步无梯度贡献，语义等价于旧实现的「空 vgrad」）
    for (auto* p : params_) p->zero_grad();
    std::vector<std::size_t> vgrad_size(slots_.size(), 0);

    auto slot_buffer = [&](std::size_t view) -> float* {
        const GradBufferView& v = grad_buffers_[view];
        if (v.dynamic) return dyn_grads_[view].empty() ? nullptr : dyn_grads_[view].data();
        return grad_arena_.empty() ? nullptr : grad_arena_.data() + v.offset;
    };
    auto slot_capacity = [&](std::size_t view) -> std::size_t {
        const GradBufferView& v = grad_buffers_[view];
        return v.dynamic ? dyn_grads_[view].size() : v.count;
    };
    // 把 g 累加到该 value 的内存计划梯度槽；容量按槽字节数（静态）或按需（动态轴）
    // （g 可能是 core::aligned_allocator 的值梯度，也可能是 loss 的 std::vector<float>）
    auto add_value_grad = [&](std::size_t value_index, const auto& g) -> bool {
        const std::size_t view = grad_view_of_value_[value_index];
        if (view == kNoGradView) return false;
        const std::size_t old = vgrad_size[value_index];
        if (g.size() > slot_capacity(view)) {
            if (!grad_buffers_[view].dynamic) return false;  // 超过内存计划槽字节数
            dyn_grads_[view].assign(std::max(old, g.size()), 0.0f);
        }
        float* dst = slot_buffer(view);
        if (dst == nullptr && !g.empty()) return false;
        if (g.size() > old) std::memset(dst + old, 0, (g.size() - old) * sizeof(float));
        for (std::size_t i = 0; i < g.size(); ++i) dst[i] += g[i];
        vgrad_size[value_index] = std::max(old, g.size());
        return true;
    };

    // dPerOutput 分路回写：输出 value 的梯度直接来自损失模块（写进内存计划梯度槽）
    for (const auto& [name, g] : lr.value().d_outputs) {
        auto it = value_idx_.find(name);
        if (it == value_idx_.end()) continue;
        if (!add_value_grad(it->second, g)) {
            return mylib::result<loss::LossResult>::failure(
                mylib::error_code::internal_error,
                "V3TR1007 输出值 " + name + " 无 plan.memory 梯度槽（或超过槽字节数）");
        }
    }

    // 反向：按 plan.backward_order 逐节点（plan 驱动，不是手写逆序循环）
    for (const auto& node_name : plan_.plan.backward_order) {
        auto nit = node_idx_.find(node_name);
        if (nit == node_idx_.end()) {
            return mylib::result<loss::LossResult>::failure(
                mylib::error_code::internal_error,
                "V3TR1007 反向序节点不在计划中: " + node_name);
        }
        const std::size_t ni = nit->second;
        const PlanNode& n = plan_.plan.nodes[ni];
        const std::size_t oidx = value_idx_[n.outputs.begin()->second];
        if (vgrad_size[oidx] == 0) continue;  // 无梯度贡献 ⇒ 跳过（计划梯度槽为空）

        // grad_output 张量：形状取前向产物的实际形状（执行期权威）；数据来自计划梯度槽
        const Tensor& out = slots_[oidx];
        std::vector<size_t> shape = out.shape();
        if (shape.empty()) shape = {vgrad_size[oidx]};
        const std::size_t ov = grad_view_of_value_[oidx];
        if (ov == kNoGradView) {
            return mylib::result<loss::LossResult>::failure(
                mylib::error_code::internal_error,
                "V3TR1007 值 " + n.outputs.begin()->second + " 无 plan.memory 梯度槽");
        }
        const float* obuf = slot_buffer(ov);
        Tensor gout(shape, std::vector<float>(obuf, obuf + vgrad_size[oidx]));
        auto& op = plan_.plan.operators[ni];

        std::vector<Tensor> gin;
        if (n.inputs.size() == 1) {
            auto r = op->backward(gout);
            if (!r.ok()) {
                return mylib::result<loss::LossResult>::failure(
                    r.error(), "V3TR1007 节点 [" + n.name + "] backward 失败: " + r.message());
            }
            gin.push_back(std::move(r).value());
        } else {
            auto r = op->backward_multi(gout);
            if (!r.ok()) {
                return mylib::result<loss::LossResult>::failure(
                    r.error(), "V3TR1007 节点 [" + n.name + "] backward_multi 失败: " +
                                   r.message());
            }
            gin = std::move(r).value();
            if (gin.size() != n.inputs.size()) {
                return mylib::result<loss::LossResult>::failure(
                    mylib::error_code::internal_error,
                    "V3TR1007 节点 [" + n.name + "] 输入梯度数 " +
                        std::to_string(gin.size()) + " != 输入端口数 " +
                        std::to_string(n.inputs.size()));
            }
        }
        // 输入梯度按端口序加回（map 字典序 = 前向取入序），同样写回计划梯度槽
        std::size_t k = 0;
        for (const auto& [port, vname] : n.inputs) {
            (void)port;
            auto iit = value_idx_.find(vname);
            if (iit == value_idx_.end()) {
                ++k;
                continue;
            }
            if (!add_value_grad(iit->second, gin[k].values())) {
                return mylib::result<loss::LossResult>::failure(
                    mylib::error_code::internal_error,
                    "V3TR1007 值 " + vname + " 无 plan.memory 梯度槽（或超过槽字节数）");
            }
            ++k;
        }
    }

    for (const auto& [name, g] : lr.value().d_outputs) last_value_grads_[name] = g;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (vgrad_size[i] == 0) continue;
        const std::size_t view = grad_view_of_value_[i];
        if (view == kNoGradView) continue;
        const float* p = slot_buffer(view);
        last_value_grads_["grad/" + plan_.plan.values[i].name] =
            std::vector<float>(p, p + vgrad_size[i]);
    }

    auto st = opt_->step();
    if (!st.ok()) {
        return mylib::result<loss::LossResult>::failure(
            st.error(), "V3TR1007 优化器 step 失败: " + st.message());
    }
    ++steps_;
    return mylib::result<loss::LossResult>::success(std::move(lr).value());
}

mylib::result<std::vector<Tensor>> TrainRunner::forward(const std::vector<Tensor>& inputs) {
    if (!valid()) {
        return mylib::result<std::vector<Tensor>>::failure(
            mylib::error_code::invalid_argument, error_);
    }
    auto fw = forward_slots(inputs);
    if (!fw.ok()) {
        return mylib::result<std::vector<Tensor>>::failure(fw.error(), fw.message());
    }
    std::vector<Tensor> out;
    for (const auto& o : plan_.plan.outputs) {
        auto it = value_idx_.find(o);
        if (it == value_idx_.end()) continue;
        out.push_back(slots_[it->second]);
    }
    return mylib::result<std::vector<Tensor>>::success(std::move(out));
}

std::vector<std::pair<std::string, std::vector<float>>>
TrainRunner::param_grad_snapshot() const {
    std::vector<std::pair<std::string, std::vector<float>>> out;
    out.reserve(params_.size());
    for (std::size_t i = 0; i < params_.size(); ++i) {
        const auto& g = params_[i]->grad();
        if (params_[i]->has_grad() && g.size() == params_[i]->value().size()) {
            out.emplace_back(param_names_[i], std::vector<float>(g.begin(), g.end()));
        } else {
            out.emplace_back(param_names_[i],
                             std::vector<float>(params_[i]->value().size(), 0.0f));
        }
    }
    return out;
}

mylib::result<std::string> TrainRunner::save_checkpoint() const {
    std::ostringstream oss;
    oss << "v3-train-ckpt/1\n";
    oss << "plan_hash " << plan_.plan_hash() << "\n";
    oss << "steps " << steps_ << "\n";
    oss << "stateful " << (plan_.options.stateful ? 1 : 0) << "\n";
    oss << "params " << params_.size() << "\n";
    for (std::size_t i = 0; i < params_.size(); ++i) {
        const auto& vals = params_[i]->value().values();
        oss << "p " << i << " " << vals.size() << " ";
        for (float v : vals) oss << hex_u32(v);
        oss << "\n";
    }
    oss << "end\n";
    return mylib::result<std::string>::success(oss.str());
}

mylib::result<void> TrainRunner::load_checkpoint(const std::string& text) {
    if (!valid()) {
        return mylib::result<void>::failure(mylib::error_code::invalid_argument, error_);
    }
    std::istringstream iss(text);
    std::string line;
    if (!std::getline(iss, line) || line != "v3-train-ckpt/1") {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "V3TR1008 检查点头部不符");
    }
    std::string expect_hash;
    std::uint64_t steps = 0;
    int stateful = 0;
    std::size_t nparams = 0;
    bool have_hash = false, have_steps = false;
    while (std::getline(iss, line)) {
        std::istringstream ls(line);
        std::string tag;
        ls >> tag;
        if (tag == "plan_hash") {
            ls >> expect_hash;
            have_hash = true;
        } else if (tag == "steps") {
            ls >> steps;
            have_steps = true;
        } else if (tag == "stateful") {
            ls >> stateful;
        } else if (tag == "params") {
            ls >> nparams;
        } else if (tag == "p") {
            std::size_t idx = 0, len = 0;
            ls >> idx >> len;
            std::string hex;
            ls >> hex;
            if (idx >= params_.size() || len != params_[idx]->value().size() ||
                hex.size() != len * 8) {
                return mylib::result<void>::failure(
                    mylib::error_code::invalid_argument,
                    "V3TR1008 检查点参数段长度/下标不符");
            }
            auto& vals = params_[idx]->value().values();
            std::vector<float> buf(len);
            for (std::size_t i = 0; i < len; ++i) {
                if (!parse_hex_u32(hex.substr(i * 8, 8), buf[i])) {
                    return mylib::result<void>::failure(
                        mylib::error_code::invalid_argument, "V3TR1008 检查点十六进制非法");
                }
            }
            std::copy(buf.begin(), buf.end(), vals.begin());
            params_[idx]->touch();
        } else if (tag == "end") {
            break;
        }
    }
    if (!have_hash || !have_steps || nparams != params_.size()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument, "V3TR1008 检查点缺字段或参数数不符");
    }
    if (expect_hash != plan_.plan_hash()) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3TR1008 检查点 plan_hash " + expect_hash + " 与当前计划 " +
                plan_.plan_hash() + " 不符");
    }
    if (stateful != 0 || plan_.options.stateful) {
        return mylib::result<void>::failure(
            mylib::error_code::invalid_argument,
            "V3TR1008 有状态优化器（动量/Adam 矩）不在检查点内，拒绝非精确续训");
    }
    steps_ = steps;
    return mylib::result<void>::success();
}

}  // namespace AI::neural_network::v3::train

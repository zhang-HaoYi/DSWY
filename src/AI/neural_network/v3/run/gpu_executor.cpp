// gpu_executor.cpp - V3 单帧 GPU 执行器实现（T10.3）
//
// 见头文件与 gpu_backend.md 的承诺；本文件只做「按 plan 路由 + 单一帧内的槽流转」。
//
// 关键实现决策（可证）：
// 1. **帧数据源 = ComputeOutput 返回值 / 显式 GPU 槽**：GPU 节点成功后把
//    `out.gpu.share_buffer()` 写进该输出槽的 `GpuTensor`，并向 CPU 镜像槽下载一份
//    （逐节点对拍 + 回退消费者 + 最终输出都需要 CPU 值）。全程不读
//    `GpuOperator::gpu_output_cache_`（`git grep gpu_output_cache src/.../v3/` 为空）。
// 2. **GPU 槽 = plan.memory 槽号**：`slot_of_value_` 由 `plan.memory.slots` 建；一个
//    槽一份 `Tensor`（CPU）+ 一份 `GpuTensor`（GPU），别名复用沿用计划。
// 3. **按输入数分流**：`arity == 1` ⇒ `forward_device`；`arity > 1` ⇒
//    `forward_multi_device`（concat/detect_head 只有 multi 入口）。计数在
//    `GpuFrameStats::single_device_calls / multi_device_calls`。
// 4. **异常/失败降级**：GPU 分支的 try/catch 覆盖「抛异常」；`failure` 与「结果既无
//    GPU 也无 CPU」也降级；三者都落到同一 CPU 回退（同一 `Tensor&` 语义）并分别计数。
//    回退路径自身再抛异常才是帧失败（V3R1003）——回退没有下一档。
// 5. **逐节点 CPU 参考**：`compare_per_node` 时先跑一遍纯 CPU（与解释器同一
//    forward/forward_multi 路径），按 value 名存快照（槽可能别名复用，不能按槽存），
//    GPU 节点跑完立刻对比并填报告行。

#include "AI/neural_network/v3/run/gpu_executor.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <sstream>
#include <utility>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/layout.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "rhi/fp16_env.h"

namespace AI::neural_network::v3::run {

namespace {

using compute::compute_device;
namespace gpu_ns = AI::neural_network::gpu;

// ── 数值度量（与 tests/ai/neural_network/v3/test_op_parity_common.h 同口径） ──
// 朴素 ULP：fp32 位型到单调整型的映射（跨 0/负数正确）。
std::uint32_t ulp_diff(float a, float b) {
    std::uint32_t ia = 0;
    std::uint32_t ib = 0;
    std::memcpy(&ia, &a, sizeof(ia));
    std::memcpy(&ib, &b, sizeof(ib));
    const auto map = [](std::uint32_t x) -> std::uint32_t {
        return (x & 0x80000000u) ? (0x80000000u - (x & 0x7fffffffu)) : (x | 0x80000000u);
    };
    const std::uint32_t ma = map(ia);
    const std::uint32_t mb = map(ib);
    return ma > mb ? (ma - mb) : (mb - ma);
}

struct Measured {
    bool bit_equal = false;
    bool shape_mismatch = false;
    std::size_t elems = 0;
    std::size_t diff_elems = 0;
    double max_abs = 0.0;
    double max_rel = 0.0;
    std::uint32_t max_ulp = 0;
    std::uint32_t ulp_good = 0;  // |ref| ≥ 5e-2（良态主口径）
};

Measured measure(const Tensor& got, const Tensor& ref) {
    Measured m;
    m.elems = ref.size();
    if (got.size() != ref.size()) {
        m.shape_mismatch = true;
        return m;
    }
    m.bit_equal = ref.size() > 0 &&
                  std::memcmp(got.data(), ref.data(), ref.size() * sizeof(float)) == 0;
    const float* g = got.data();
    const float* r = ref.data();
    for (std::size_t i = 0; i < ref.size(); ++i) {
        const double rr = static_cast<double>(r[i]);
        const double gg = static_cast<double>(g[i]);
        const double d = std::fabs(gg - rr);
        if (d != 0.0) ++m.diff_elems;
        if (d > m.max_abs) m.max_abs = d;
        const std::uint32_t u = ulp_diff(g[i], r[i]);
        if (u > m.max_ulp) m.max_ulp = u;
        const double ar = std::fabs(rr);
        if (ar >= 5e-2 && u > m.ulp_good) m.ulp_good = u;
        if (ar >= 1e-3) {
            const double rel = d / ar;
            if (rel > m.max_rel) m.max_rel = rel;
        }
    }
    return m;
}

mylib::result<Tensor> failure(const std::string& msg) {
    return mylib::result<Tensor>::failure(mylib::error_code::internal_error, msg);
}

// fp16 两轨的显式钉住（RAII 复原：异常/提前返回都不遗留全局状态）
class fp16_pin_scope {
public:
    fp16_pin_scope(bool fp16, const std::string& track)
        : saved_legacy_(rhi::fp16_legacy_fp32),
          saved_override_(rhi::g_dx12_native_fp16_avail_override.load(
              std::memory_order_relaxed)) {
        if (!fp16) return;
        if (track == "B") {
            // 路线 B：强制 DXC native（cs_6_2）
            rhi::fp16_legacy_fp32 = false;
            rhi::g_dx12_native_fp16_avail_override.store(1, std::memory_order_relaxed);
        } else {
            // 路线 A：fp32 算 + fp16 存（不钉则 DXC 可用时会自动选 native）
            rhi::fp16_legacy_fp32 = true;
        }
        active_ = true;
    }
    ~fp16_pin_scope() {
        if (!active_) return;
        rhi::fp16_legacy_fp32 = saved_legacy_;
        rhi::g_dx12_native_fp16_avail_override.store(saved_override_,
                                                     std::memory_order_relaxed);
    }
    fp16_pin_scope(const fp16_pin_scope&) = delete;
    fp16_pin_scope& operator=(const fp16_pin_scope&) = delete;

private:
    bool saved_legacy_ = false;
    int saved_override_ = -1;
    bool active_ = false;
};

}  // namespace

// ── 会话实现 ────────────────────────────────────────────────────────────────
class GpuExecSession::Impl {
public:
    Impl(const ExecPlan& plan, const GpuExecOptions& opts) : plan_(plan), opts_(opts) {
        auto& ctx = compute::compute_context::instance();
        // G4：AI compute 恒 preferred=directx12（候选链 {dx12, gl}，vk 由
        // compute_context 内部 excluded）；GL 入选 ⇒ 后端计划整体 CPU。
        if (!ctx.initialize(rhi::backend_type::directx12)) {
            error_ = "compute_context 初始化失败: " + ctx.last_error();
        }
        dev_plan_ = compile::build_gpu_device_plan(plan_);
        for (const auto& s : plan_.memory.slots) slot_of_value_[s.value] = s.slot;
        slots_ = plan_.memory.slots.size();

        // 权重驻留前置：路由为 dx12 的算子设 RHI；其余显式置 CPU（防御上一会话遗留）
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            auto& op = plan_.operators[i];
            if (!op) continue;
            auto* gop = dynamic_cast<gpu_ns::GpuOperator*>(op.get());
            if (!gop) continue;
            const bool gpu_route =
                i < dev_plan_.routes.size() &&
                dev_plan_.routes[i].exec_backend == "dx12";
            gop->set_compute_device(gpu_route ? compute_device::RHI : compute_device::CPU);
        }
    }

    bool available() const noexcept { return dev_plan_.available; }
    const std::string& error() const noexcept { return error_; }
    const std::string& device_summary() const noexcept {
        return dev_plan_.device_summary;
    }
    const compile::GpuDevicePlan& device_plan() const noexcept { return dev_plan_; }

    // 权重驻留：bind_weights 之后逐节点上传（等价 v1 warm_prologue_params），
    // 帧内不再上传、跨帧共享。失败不改变帧语义（算子内 ensure 仍会再试）。
    mylib::result<void> upload_weights() {
        auto& ctx = compute::compute_context::instance();
        if (!dev_plan_.available || !ctx.available()) {
            return mylib::result<void>::success();
        }
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            if (i >= dev_plan_.routes.size()) break;
            if (dev_plan_.routes[i].exec_backend != "dx12") continue;
            auto& op = plan_.operators[i];
            if (!op) continue;
            auto* gop = dynamic_cast<gpu_ns::GpuOperator*>(op.get());
            if (!gop) continue;
            // 权重驻留失败不在这里判死：算子 forward 内 ensure 会再试一次，
            // 仍失败则由 GPU 分支的 failure 降级为「该节点回退 CPU + 计数」。
            gop->warm_prologue_params(LayoutKind::image);
            ++weight_resident_nodes_;
        }
        weights_uploaded_ = true;
        return mylib::result<void>::success();
    }

    mylib::result<GpuFrameReport> run_frame(const std::vector<Tensor>& inputs) {
        if (plan_.variant != PlanVariant::infer) {
            return mylib::result<GpuFrameReport>::failure(
                mylib::error_code::invalid_argument,
                "V3R1006 GPU 执行器只服务 infer 变体（train 走 T7 训练路径）");
        }
        if (inputs.size() != plan_.input_values.size()) {
            return mylib::result<GpuFrameReport>::failure(
                mylib::error_code::invalid_argument,
                "V3R1001 输入数 " + std::to_string(inputs.size()) + " ≠ 计划输入数 " +
                    std::to_string(plan_.input_values.size()));
        }
        auto& ctx = compute::compute_context::instance();
        GpuFrameReport report;
        report.stats.node_count = static_cast<int>(plan_.nodes.size());
        report.stats.weight_resident_nodes = weight_resident_nodes_;
        if (!dev_plan_.available) ++report.stats.gpu_plan_fallback;

        // 槽表（GPU 槽 = plan.memory 槽号，不引入第二套编号）
        std::vector<Tensor> cpu_slots(slots_);
        std::vector<gpu_ns::GpuTensor> gpu_slots(slots_);
        std::vector<char> ready(slots_, 0);
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const int slot = slot_of(plan_.input_values[i]);
            if (slot < 0) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 图输入不在内存计划: " + plan_.input_values[i]);
            }
            cpu_slots[static_cast<std::size_t>(slot)] = inputs[i];
            ready[static_cast<std::size_t>(slot)] = 1;
        }

        // ① 纯 CPU 参考档（诊断门）：先跑，GPU 状态不参与
        std::map<std::string, Tensor> ref_by_value;
        mylib::result<std::vector<Tensor>> ref_out =
            mylib::result<std::vector<Tensor>>::success(std::vector<Tensor>{});
        if (opts_.compare_per_node) {
            ref_out = run_cpu_pass(inputs, &ref_by_value);
            if (!ref_out.ok()) {
                return mylib::result<GpuFrameReport>::failure(ref_out.error(),
                                                             ref_out.message());
            }
        }

        // ② fp16 轨道钉住（RAII；异常/提前返回都复原）
        const fp16_pin_scope pin(opts_.fp16, opts_.fp16_track);

        // ③ GPU 帧（逐节点顺序；回退在节点内就地发生）
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            const PlanNode& pn = plan_.nodes[i];
            const compile::GpuRoute& route = dev_plan_.routes[i];
            GpuNodeReport row;
            row.node = static_cast<int>(i);
            row.name = pn.name;
            row.op_key = pn.op_key;
            row.arity = route.arity;
            row.backend = "cpu";
            row.fell_back = true;

            // 取入（端口字典序 = 执行取入序）
            std::vector<int> in_slots;
            in_slots.reserve(pn.inputs.size());
            std::string in_err;
            for (const auto& [port, vname] : pn.inputs) {
                (void)port;
                const int slot = slot_of(vname);
                if (slot < 0) {
                    in_err = "V3R1002 节点 " + pn.name + " 的输入值不在内存计划: " + vname;
                    break;
                }
                if (!ready[static_cast<std::size_t>(slot)]) {
                    in_err = "V3R1002 节点 " + pn.name + " 的输入值未就绪: " + vname;
                    break;
                }
                in_slots.push_back(slot);
            }
            if (!in_err.empty()) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::invalid_argument, in_err);
            }
            const int out_slot = out_slot_of(pn);
            if (out_slot < 0) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 节点 " + pn.name + " 的输出值不在内存计划");
            }

            bool gpu_done = false;
            auto op = plan_.operators[i];
            if (!op) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::internal_error,
                    "V3R1005 节点 " + pn.name + " 无算子实例");
            }

            if (route.exec_backend == "dx12") {
                // 多输入必须走 multi 入口（concat/detect_head 只有它）
                std::vector<gpu_ns::ComputeInput> cis;
                cis.reserve(in_slots.size());
                for (int slot : in_slots) {
                    const auto s = static_cast<std::size_t>(slot);
                    if (gpu_slots[s].has_gpu_buffer()) {
                        // 前层 GPU 输出：共享缓冲（零传输），同时带 CPU 镜像供算子内部回退
                        gpu_ns::ComputeInput ci =
                            gpu_ns::ComputeInput::from_gpu(gpu_slots[s], LayoutKind::image);
                        ci.cpu = cpu_slots[s];
                        cis.push_back(std::move(ci));
                    } else {
                        cis.push_back(
                            gpu_ns::ComputeInput::from_cpu(cpu_slots[s], LayoutKind::image));
                    }
                }

                // fp16 覆盖矩阵：conv_bn_silu 显式拒绝 fp16（无 native/存储变体），
                // 该节点按 fp32 执行并计数；其余键按当前精度状态走。
                const bool fp16_here = opts_.fp16 && pn.op_key != "conv_bn_silu";
                if (opts_.fp16) {
                    if (pn.op_key == "conv_bn_silu") {
                        ++report.stats.fp16_unsupported_nodes;
                    } else {
                        ++report.stats.fp16_nodes;
                        if (pn.op_key == "conv2d" || pn.op_key == "dense") {
                            ++report.stats.fp16_native_nodes;
                        }
                    }
                }

                mylib::result<gpu_ns::ComputeOutput> out =
                    mylib::result<gpu_ns::ComputeOutput>::failure(
                        mylib::error_code::internal_error, "V3R1003 未执行");
                bool threw = false;
                std::string why;
                {
                    const compute::precision_scope precision(fp16_here);
                    try {
                        if (route.multi_entry) {
                            ++report.stats.multi_device_calls;
                            out = op->forward_multi_device(cis);
                        } else {
                            ++report.stats.single_device_calls;
                            out = op->forward_device(cis[0]);
                        }
                    } catch (const std::exception& e) {
                        threw = true;
                        why = std::string("gpu_exception: ") + e.what();
                    } catch (...) {
                        threw = true;
                        why = "gpu_exception: 未知异常";
                    }
                }

                if (threw) {
                    // R5：GPU 抛异常 ⇒ 该节点回退 CPU + 计数，绝不崩
                    ++report.stats.gpu_exception_fallback_nodes;
                    row.fallback_reason = why;
                } else if (!out.ok()) {
                    ++report.stats.gpu_fail_fallback_nodes;
                    row.fallback_reason = "gpu_failure: " + out.message();
                } else if (out.value().has_gpu()) {
                    // **帧数据 = 返回值**（不读 gpu_output_cache_）
                    gpu_slots[static_cast<std::size_t>(out_slot)] =
                        out.value().gpu.share_buffer();
                    std::string derr;
                    if (download_to_slot(out_slot, gpu_slots[static_cast<std::size_t>(out_slot)],
                                         cpu_slots, ready, derr)) {
                        ++report.stats.downloads;
                        gpu_done = true;
                        row.backend = "dx12";
                        row.gpu = true;
                        row.fell_back = false;
                        ++report.stats.gpu_nodes;
                    } else {
                        ++report.stats.gpu_fail_fallback_nodes;
                        row.fallback_reason = "download_failure: " + derr;
                        gpu_slots[static_cast<std::size_t>(out_slot)] = gpu_ns::GpuTensor();
                    }
                } else if (out.value().has_cpu()) {
                    // 算子内部回退（例如 cbs 拒绝 fp16 / 设备条件不满足）
                    ++report.stats.gpu_internal_cpu_nodes;
                    row.fallback_reason = "operator_internal_cpu";
                } else {
                    ++report.stats.gpu_fail_fallback_nodes;
                    row.fallback_reason = "empty_output";
                }
            } else {
                // 计划级 CPU 节点：如实计数（no_gpu_entry / plan_backend=cpu /
                // gpu_plan_fallback）
                if (route.reason == "no_gpu_entry" ||
                    route.reason.rfind("plan_backend=", 0) == 0) {
                    ++report.stats.no_gpu_entry_nodes;
                }
                row.fallback_reason = route.reason.empty() ? "plan_cpu" : route.reason;
            }

            if (!gpu_done) {
                // 回退路径 = 现 CPU 路径（同一 Tensor& 调 op->forward / forward_multi）
                std::vector<Tensor> cinputs;
                cinputs.reserve(in_slots.size());
                for (int slot : in_slots) {
                    cinputs.push_back(cpu_slots[static_cast<std::size_t>(slot)]);
                }
                mylib::result<Tensor> r = failure("V3R1003 未执行");
                try {
                    r = route.multi_entry ? op->forward_multi(cinputs)
                                          : op->forward(cinputs[0]);
                } catch (const std::exception& e) {
                    // 回退没有下一档 ⇒ 帧失败（与执行器 V3R1003 同语义）
                    return mylib::result<GpuFrameReport>::failure(
                        mylib::error_code::internal_error,
                        "V3R1003 节点 " + pn.name + " CPU 回退前向异常: " + e.what());
                } catch (...) {
                    return mylib::result<GpuFrameReport>::failure(
                        mylib::error_code::internal_error,
                        "V3R1003 节点 " + pn.name + " CPU 回退前向未知异常");
                }
                if (!r.ok()) {
                    return mylib::result<GpuFrameReport>::failure(
                        r.error(), "V3R1003 节点 " + pn.name + " CPU 回退前向失败: " +
                                       r.message());
                }
                cpu_slots[static_cast<std::size_t>(out_slot)] = std::move(r).value();
                ready[static_cast<std::size_t>(out_slot)] = 1;
                ++report.stats.cpu_nodes;
            }

            // 逐节点对拍（诊断门；回退档必须 bit_equal）
            if (opts_.compare_per_node && !pn.outputs.empty()) {
                auto it = ref_by_value.find(pn.outputs.begin()->second);
                if (it != ref_by_value.end()) {
                    const Measured m =
                        measure(cpu_slots[static_cast<std::size_t>(out_slot)], it->second);
                    row.compared = true;
                    row.bit_equal = m.bit_equal;
                    row.shape_mismatch = m.shape_mismatch;
                    row.elems = m.elems;
                    row.diff_elems = m.diff_elems;
                    row.max_abs = m.max_abs;
                    row.max_rel = m.max_rel;
                    row.max_ulp = m.max_ulp;
                    row.ulp_good = m.ulp_good;
                }
            }
            report.rows.push_back(std::move(row));
        }

        // ④ 收输出（按 plan.outputs 收集；GPU 结果已下载为 CPU 镜像）
        report.outputs.reserve(plan_.outputs.size());
        for (const auto& name : plan_.outputs) {
            const int slot = slot_of(name);
            if (slot < 0 || !ready[static_cast<std::size_t>(slot)]) {
                return mylib::result<GpuFrameReport>::failure(
                    mylib::error_code::internal_error,
                    "V3R1002 输出值不在内存计划或未就绪: " + name);
            }
            report.outputs.push_back(cpu_slots[static_cast<std::size_t>(slot)]);
        }
        (void)ctx;
        return mylib::result<GpuFrameReport>::success(std::move(report));
    }

private:
    // 纯 CPU 参考档：与 V3 解释器同一条 forward/forward_multi 路径（同一算子实例）。
    // 逐值快照（槽可能别名复用，不能按槽存）。
    mylib::result<std::vector<Tensor>> run_cpu_pass(
        const std::vector<Tensor>& inputs, std::map<std::string, Tensor>* by_value) {
        std::vector<Tensor> slots(slots_);
        std::vector<char> ready(slots_, 0);
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const int slot = slot_of(plan_.input_values[i]);
            if (slot < 0) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 图输入不在内存计划: " + plan_.input_values[i]);
            }
            slots[static_cast<std::size_t>(slot)] = inputs[i];
            ready[static_cast<std::size_t>(slot)] = 1;
        }
        for (std::size_t i = 0; i < plan_.nodes.size(); ++i) {
            const PlanNode& pn = plan_.nodes[i];
            auto op = plan_.operators[i];
            if (!op) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1005 节点 " + pn.name + " 无算子实例");
            }
            std::vector<Tensor> cinputs;
            cinputs.reserve(pn.inputs.size());
            for (const auto& [port, vname] : pn.inputs) {
                (void)port;
                const int slot = slot_of(vname);
                if (slot < 0 || !ready[static_cast<std::size_t>(slot)]) {
                    return mylib::result<std::vector<Tensor>>::failure(
                        mylib::error_code::invalid_argument,
                        "V3R1002 节点 " + pn.name + " 的输入值不在内存计划/未就绪: " +
                            vname);
                }
                cinputs.push_back(slots[static_cast<std::size_t>(slot)]);
            }
            const int out_slot = out_slot_of(pn);
            if (out_slot < 0) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::invalid_argument,
                    "V3R1002 节点 " + pn.name + " 的输出值不在内存计划");
            }
            mylib::result<Tensor> r = failure("V3R1003 未执行");
            try {
                r = cinputs.size() > 1 ? op->forward_multi(cinputs) : op->forward(cinputs[0]);
            } catch (const std::exception& e) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1003 节点 " + pn.name + " CPU 参考前向异常: " + e.what());
            } catch (...) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1003 节点 " + pn.name + " CPU 参考前向未知异常");
            }
            if (!r.ok()) {
                return mylib::result<std::vector<Tensor>>::failure(
                    r.error(),
                    "V3R1003 节点 " + pn.name + " CPU 参考前向失败: " + r.message());
            }
            slots[static_cast<std::size_t>(out_slot)] = r.value();
            ready[static_cast<std::size_t>(out_slot)] = 1;
            if (by_value && !pn.outputs.empty()) {
                (*by_value)[pn.outputs.begin()->second] =
                    std::move(r).value();  // 快照（值拷贝）
            }
        }
        std::vector<Tensor> outs;
        outs.reserve(plan_.outputs.size());
        for (const auto& name : plan_.outputs) {
            const int slot = slot_of(name);
            if (slot < 0 || !ready[static_cast<std::size_t>(slot)]) {
                return mylib::result<std::vector<Tensor>>::failure(
                    mylib::error_code::internal_error,
                    "V3R1002 输出值不在内存计划或未就绪: " + name);
            }
            outs.push_back(slots[static_cast<std::size_t>(slot)]);
        }
        return mylib::result<std::vector<Tensor>>::success(std::move(outs));
    }

    // 下载到 CPU 镜像槽：shape 优先取 GpuTensor 自带；缺失时退化为 1 维
    // （office 两前端不传 shape，GPU 链上的产生方都会 set_shape，故正常路径有 shape）。
    bool download_to_slot(int slot, gpu_ns::GpuTensor& g, std::vector<Tensor>& cpu_slots,
                          std::vector<char>& ready, std::string& err) {
        auto& ctx = compute::compute_context::instance();
        if (!ctx.download_from_gpu(g)) {
            err = ctx.last_error();
            return false;
        }
        const std::vector<float>& host = g.host_data();
        std::vector<size_t> shape;
        if (g.has_shape()) shape = g.shape();
        std::size_t expected = 1;
        for (size_t d : shape) expected *= d;
        if (shape.empty() || expected != host.size()) shape = {host.size()};
        cpu_slots[static_cast<std::size_t>(slot)] = Tensor(shape, host);
        ready[static_cast<std::size_t>(slot)] = 1;
        return true;
    }

    int slot_of(const std::string& value) const {
        auto it = slot_of_value_.find(value);
        return it == slot_of_value_.end() ? -1 : it->second;
    }
    int out_slot_of(const PlanNode& pn) const {
        if (pn.outputs.empty()) return -1;
        return slot_of(pn.outputs.begin()->second);
    }

    const ExecPlan& plan_;
    GpuExecOptions opts_;
    compile::GpuDevicePlan dev_plan_;
    std::map<std::string, int> slot_of_value_;
    std::size_t slots_ = 0;
    std::string error_;
    int weight_resident_nodes_ = 0;
    bool weights_uploaded_ = false;
};

// ── 门面 ────────────────────────────────────────────────────────────────────
GpuExecSession::GpuExecSession(const ExecPlan& plan, const GpuExecOptions& opts)
    : impl_(std::make_unique<Impl>(plan, opts)) {}

GpuExecSession::~GpuExecSession() = default;

bool GpuExecSession::available() const noexcept { return impl_->available(); }
const std::string& GpuExecSession::error() const noexcept { return impl_->error(); }
const std::string& GpuExecSession::device_summary() const noexcept {
    return impl_->device_summary();
}
const compile::GpuDevicePlan& GpuExecSession::device_plan() const noexcept {
    return impl_->device_plan();
}
mylib::result<void> GpuExecSession::upload_weights() { return impl_->upload_weights(); }
mylib::result<GpuFrameReport> GpuExecSession::run_frame(
    const std::vector<Tensor>& inputs) {
    return impl_->run_frame(inputs);
}

}  // namespace AI::neural_network::v3::run

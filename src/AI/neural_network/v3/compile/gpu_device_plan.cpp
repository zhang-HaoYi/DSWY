// gpu_device_plan.cpp - V3 后端计划实现（编译期后端字段 + 运行期 GPU 路由）
//
// 口径（方案 T10 §4 / §6 T10.3）：
// - **只认 DX12**：`compute_context::backend() != directx12` ⇒ 整计划 CPU
//   （`available=false`，逐节点 reason="gpu_plan_fallback(backend=…)"）。
//   不引入「DX12 失败再试 GL」的二级回退（GL 能力不足，gpu_backend.md §8.2）。
// - **按输入数分流**：`arity > 1` ⇒ 该节点只能走 `forward_multi_device`
//   （`concat`/`detect_head` 只有 multi 入口，漏分流会直接漏两键）；
//   `arity == 1` ⇒ `forward_device`。
// - **无 GPU 入口的节点不降级计划本身**：节点级 reason 记录原因，执行器按
//   CPU 路径执行并计数（回退位级承诺见 gpu_backend.md §5）。
// - 输入数取自 plan 节点的输入端口表（执行取入序），不重新推导图。

#include "AI/neural_network/v3/compile/gpu_device_plan.h"

#include <sstream>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "rhi/device.h"

namespace AI::neural_network::v3::compile {

namespace {

std::string backend_label(rhi::backend_type b) {
    switch (b) {
        case rhi::backend_type::directx12: return "directx12";
        case rhi::backend_type::opengl: return "opengl";
        case rhi::backend_type::vulkan: return "vulkan";
        default: return "none";
    }
}

}  // namespace

bool node_has_gpu_entry(const OperatorBase& op) noexcept {
    if (!op.supports_gpu()) return false;
    return dynamic_cast<const gpu::GpuOperator*>(&op) != nullptr;
}

std::string GpuDevicePlan::describe() const {
    std::ostringstream oss;
    oss << "gpu_device_plan{available=" << (available ? 1 : 0)
        << " backend=" << backend << " nodes=" << routes.size()
        << " gpu=" << gpu_nodes << " cpu=" << cpu_nodes
        << " multi=" << multi_nodes << "}\n"
        << "  device: " << device_summary << '\n';
    for (const auto& r : routes) {
        oss << "  node[" << r.node << "] " << r.name << " op=" << r.op_key
            << " plan=" << r.plan_backend << " exec=" << r.exec_backend
            << " arity=" << r.arity << (r.multi_entry ? " multi_entry" : " single_entry");
        if (!r.reason.empty()) oss << " reason=" << r.reason;
        oss << '\n';
    }
    return oss.str();
}

GpuDevicePlan build_gpu_device_plan(const ExecPlan& plan) {
    GpuDevicePlan gp;
    auto& ctx = compute::compute_context::instance();

    // 设备事实：只有 DX12 才是 T10 的 GPU 后端（GL 记能力不足、VK 排除）
    const bool ctx_ok = ctx.available();
    const rhi::backend_type bt = ctx_ok ? ctx.backend() : rhi::backend_type::none;
    gp.backend = ctx_ok ? backend_label(bt) : "none";

    std::string summary;
    if (ctx_ok && ctx.device()) {
        rhi::device_info info{};
        try {
            info = ctx.device()->get_device_info();
        } catch (...) {
            // 能力查询失败不改变路由（只在自证串里标注），不把异常穿出计划构造
            summary = "device_info=unavailable";
        }
        if (summary.empty()) {
            std::ostringstream oss;
            oss << "backend=" << backend_label(info.backend == rhi::backend_type::none
                                                   ? bt
                                                   : info.backend)
                << " adapter=\"" << info.device_name << "\""
                << " feature_level=" << info.feature_level
                << " (" << (info.feature_level_name.empty() ? "?" : info.feature_level_name)
                << ") fp16_native=" << (info.fp16_native_available ? 1 : 0)
                << "(dev=" << (info.fp16_device_support ? 1 : 0)
                << ",compiler=" << (info.fp16_shader_compiler_available ? 1 : 0) << ")"
                << " compute_queue=" << info.compute_queue_count
                << " ssbo=" << info.max_storage_buffer_size
                << " vram=" << info.dedicated_video_memory;
            summary = oss.str();
        }
    } else {
        summary = "compute_context.available=false last_error=\"" + ctx.last_error() + "\"";
    }
    gp.device_summary = summary;

    const bool plan_ok = ctx_ok && bt == rhi::backend_type::directx12;
    gp.available = plan_ok;
    if (!ctx_ok) {
        // 整计划 CPU：gpu_plan_fallback=1（执行器统计），逐节点原因一致
    }

    gp.routes.reserve(plan.nodes.size());
    for (std::size_t i = 0; i < plan.nodes.size(); ++i) {
        const PlanNode& pn = plan.nodes[i];
        GpuRoute r;
        r.node = static_cast<int>(i);
        r.name = pn.name;
        r.op_key = pn.op_key;
        r.plan_backend = pn.backend.empty() ? std::string("cpu") : pn.backend;
        r.arity = static_cast<int>(pn.inputs.size());
        r.multi_entry = r.arity > 1;

        const OperatorBase* op =
            (i < plan.operators.size() && plan.operators[i]) ? plan.operators[i].get()
                                                             : nullptr;
        r.gpu_entry = op != nullptr && node_has_gpu_entry(*op);

        // 逐节点判定（顺序即优先级，原因串可判定）：
        //   ① 整计划不可用（非 DX12）      ⇒ cpu（gpu_plan_fallback）
        //   ② 编译期 backend 未声明 dx12   ⇒ cpu（能力/成本模型未选）
        //   ③ 算子无 GPU 入口              ⇒ cpu（no_gpu_entry）
        //   ④ 否则                         ⇒ dx12
        if (!plan_ok) {
            r.exec_backend = "cpu";
            r.reason = ctx_ok ? ("gpu_plan_fallback(backend=" + gp.backend + ")")
                              : std::string("gpu_plan_fallback(no_context)");
        } else if (r.plan_backend != "dx12") {
            r.exec_backend = "cpu";
            r.reason = "plan_backend=" + r.plan_backend;
        } else if (!r.gpu_entry) {
            r.exec_backend = "cpu";
            r.reason = "no_gpu_entry";
        } else {
            r.exec_backend = "dx12";
        }

        if (r.exec_backend == "dx12") {
            ++gp.gpu_nodes;
        } else {
            ++gp.cpu_nodes;
        }
        if (r.multi_entry) ++gp.multi_nodes;
        gp.routes.push_back(std::move(r));
    }
    return gp;
}

}  // namespace AI::neural_network::v3::compile

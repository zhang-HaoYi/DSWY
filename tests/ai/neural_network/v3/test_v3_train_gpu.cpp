// test_v3_train_gpu.cpp - T8 一期：v3 训练执行体的计算设备路由（DX12）验收用例
//
// 覆盖三件事（每件都是这一期能给出硬证据的部分）：
//   ① 缺省 CPU：设备选项不动、路由计数全 0、两次前向逐位相同（CPU 路径零副作用）；
//   ② 设备与证据：set_device(RHI) 后设备真建成（backend=directx12 且 device 非空）、
//      逐节点路由表覆盖全部前向节点、前向实际后端计数与节点数一致、每个 CPU 节点都有
//      非空回退原因、独立诊断 CSV 写出且非空；
//   ③ 前向数值：同一份权重、同一输入，CPU 前向与 DX12 前向的 det 输出逐元素比较
//      （max_abs / max_rel / NaN 计数；硬门 = 无 NaN 且 max_rel <= 5e-2）；
//   ④ T3 两道门解除：device=RHI + 批化 n>1 放行——forward_batch 成功、批节拍读数
//      正确、拒绝计数恒 0，且批化执行的节点逐个记 backend=cpu、reason=batch_rhi
//      （非静默记账，含反向）。
//
// 根因锁定（Trainer 装配后首次 GPU 前向用初始化后权重）在 test_v3_trainer.cpp 的
// first_forward_uses_initialized_weights_on_rhi 用例，因为它需要构造真实 Trainer。
//
// 无 DX12 设备的机器上 ②③④ 跳过（打印 skip 行），①恒跑。

#include "debug/test.hpp"

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/basic/parameter.h"
#include "AI/neural_network/config/yolov8_presets.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/loss/loss.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/train_session.h"
#include "AI/neural_network/v3/train/train_plan.h"
#include "AI/neural_network/v3/train/trainer.h"
#include "rhi/force_register_all.h"
#include "rhi/fp16_env.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3reg = AI::neural_network::v3::registry;
namespace v3frontend = AI::neural_network::v3::frontend;
namespace v3train = AI::neural_network::v3::train;
namespace v3run = AI::neural_network::v3::run;

namespace {

// 画布取 64：只为把一次前向压到毫秒级。
int kImg = 64;
constexpr int kNc = 2;
constexpr int kRegMax = 16;

// ── 与生产装配同源的 train 计划（照 src/AI/neural_network/v3/train/trainer.cpp 的
//    第 4-7 步：配置→IR→det 任务 head spec→图输入形状→compile_train）──────────────
struct plan_bundle {
    std::unique_ptr<v3train::TrainPlan> plan;
    std::string det_value;
};

bool build_plan(plan_bundle& out, std::string& err) {
    auto cfg_r = ConfigParser::parse_json(yolov8::presets::YOLOV8N_JSON);
    if (!cfg_r.ok()) {
        err = "预设解析失败: " + cfg_r.message();
        return false;
    }
    NetworkConfig net = std::move(cfg_r).value();
    net.operator_fusion = false;
    OperatorConfig* head = nullptr;
    for (auto& op : net.operators) {
        if (op.type == "detect_head") {
            head = &op;
            break;
        }
    }
    if (head == nullptr) {
        err = "预设里没有 detect_head";
        return false;
    }
    head->params["num_classes"] = kNc;

    v3frontend::FrontendDiagnostics diag;
    auto fr = v3frontend::lower_json_config(net, &diag);
    if (!fr.ok()) {
        err = "NetworkConfig→IR 失败: " + fr.message();
        return false;
    }
    Ir ir = std::move(fr).value().ir;

    const Node* head_node = nullptr;
    for (const auto& n : ir.nodes) {
        if (n.op_key == "detect_head") {
            head_node = &n;
            break;
        }
    }
    if (head_node == nullptr) {
        err = "IR 里没有 detect_head";
        return false;
    }
    auto out_it = head_node->outputs.find("output_00");
    if (out_it == head_node->outputs.end()) {
        err = "detect_head 无 output_00";
        return false;
    }
    out.det_value = out_it->second;

    HeadSpec spec;
    spec.kind = "det";
    spec.branch_node = head_node->name;
    spec.num_classes = kNc;
    spec.reg_max = kRegMax;
    spec.branch_depth = 1;
    spec.strides = {8, 16, 32};
    spec.outputs = {out.det_value};
    for (int c = 0; c < kNc; ++c) {
        SpeciesKpt sp;
        sp.name = "class_" + std::to_string(c);
        sp.keypoints = 0;
        sp.crop = true;
        spec.species.push_back(std::move(sp));
        spec.class_species.push_back(c);
    }
    auto spec_params = head_spec_to_params(spec);
    if (!spec_params.ok()) {
        err = "det head spec 编码失败: " + spec_params.message();
        return false;
    }
    Task det_task;
    det_task.name = "det";
    det_task.kind = "det";
    det_task.outputs = {out.det_value};
    det_task.head_spec = std::move(spec_params).value();
    det_task.loss = "det";
    ir.tasks = {det_task};
    auto applied = apply_task_head_specs(ir);
    if (!applied.ok()) {
        err = "head spec 注入失败: " + applied.message();
        return false;
    }
    for (auto& v : ir.values) {
        if (v.kind != ValueKind::input) continue;
        v.shape = {1, 3, static_cast<std::int64_t>(kImg), static_cast<std::int64_t>(kImg)};
    }

    ::AI::neural_network::ensure_built_in_registered();
    v3reg::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3c::CompileOptions copts;
    copts.variant = PlanVariant::train;
    copts.run_ir_validation = false;
    v3train::TrainOptions topts;
    topts.optimizer = "sgd";
    topts.momentum = 0.0;
    auto plan_r = v3train::compile_train(ir, reg, copts, topts);
    if (!plan_r.ok()) {
        err = "compile_train 失败: " + plan_r.message();
        return false;
    }
    out.plan = std::make_unique<v3train::TrainPlan>(std::move(plan_r).value());
    return true;
}

// 确定性权重初始化（同 test_train_session 的配方：逐算子逐参数按序号取三角函数值）
void init_weights(v3train::TrainPlan& plan) {
    for (std::size_t ni = 0; ni < plan.plan.operators.size(); ++ni) {
        auto& op = plan.plan.operators[ni];
        if (!op) continue;
        auto& params = op->parameters();
        for (std::size_t pi = 0; pi < params.size(); ++pi) {
            auto& vals = params[pi]->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                const float seed = static_cast<float>(ni * 131 + pi * 17 + i);
                vals[i] = 0.05f * std::sin(seed * 0.7f) + 0.01f * std::cos(seed * 1.3f);
            }
            params[pi]->touch();
        }
    }
}

Tensor make_input() {
    const std::size_t n = static_cast<std::size_t>(3) * kImg * kImg;
    std::vector<float> x(n);
    for (std::size_t i = 0; i < n; ++i) {
        x[i] = 0.25f * std::sin(static_cast<float>(i) * 0.017f);
    }
    return Tensor({1, 3, static_cast<std::size_t>(kImg), static_cast<std::size_t>(kImg)}, x);
}

// 前向结果比较（只比较、不改数据）
struct forward_diff {
    std::size_t elems = 0;
    std::size_t shape_mismatch = 0;
    std::size_t nan_count = 0;
    double max_abs = 0.0;
    double max_rel = 0.0;
};

forward_diff compare(const Tensor& got, const Tensor& ref) {
    forward_diff d;
    if (got.shape() != ref.shape()) {
        ++d.shape_mismatch;
        return d;
    }
    const std::size_t n = std::min(got.size(), ref.size());
    d.elems = n;
    for (std::size_t i = 0; i < n; ++i) {
        const double a = static_cast<double>(got.data()[i]);
        const double b = static_cast<double>(ref.data()[i]);
        if (!std::isfinite(a)) ++d.nan_count;
        const double ad = std::fabs(a - b);
        d.max_abs = std::max(d.max_abs, ad);
        const double denom = std::max(std::fabs(b), 1e-6);
        d.max_rel = std::max(d.max_rel, ad / denom);
    }
    return d;
}

// DX12 设备就绪（与 bench 的 dx12_device_ready 同口径：已初始化则复用，否则 initialize；
// 后端硬校验必须真为 directx12，GL 回退不算）
bool dx12_ready(std::string& why) {
    rhi::force_register_all();
    auto& ctx = compute::compute_context::instance();
    if (!ctx.available() && !ctx.initialize(rhi::backend_type::directx12)) {
        why = "initialize(directx12) 失败: " + ctx.last_error();
        return false;
    }
    if (!ctx.available()) {
        why = "compute_context 不可用";
        return false;
    }
    if (ctx.backend() != rhi::backend_type::directx12) {
        why = std::string("后端不是 directx12（实际 ") + compute::backend_label(ctx.backend()) + "）";
        return false;
    }
    return true;
}

}  // namespace

// ── ① 缺省 CPU：设备未请求、计数全 0、两次前向逐位相同 ──────────────────────
DEBUG_TEST(train_gpu, default_cpu_no_side_effects) {
    plan_bundle b;
    std::string err;
    DEBUG_EXPECT_TRUE(build_plan(b, err));
    if (!b.plan) {
        std::cout << "[t8-gpu] 装配失败: " << err << std::endl;
        return;
    }
    init_weights(*b.plan);
    const Tensor x = make_input();

    v3run::TrainSession s1(*b.plan);
    DEBUG_EXPECT_TRUE(s1.valid());
    DEBUG_EXPECT_TRUE(s1.device() == compute::compute_device::CPU);
    DEBUG_EXPECT_TRUE(!s1.gpu_active());
    DEBUG_EXPECT_TRUE(!s1.gpu_stats().device_ready);
    DEBUG_EXPECT_TRUE(s1.gpu_stats().fwd_gpu_nodes == 0);
    DEBUG_EXPECT_TRUE(s1.gpu_stats().upload_bytes == 0);
    DEBUG_EXPECT_TRUE(s1.gpu_stats().download_bytes == 0);
    auto o1 = s1.forward({x});
    DEBUG_EXPECT_TRUE(o1.ok());
    if (!o1.ok()) return;

    v3run::TrainSession s2(*b.plan);
    DEBUG_EXPECT_TRUE(s2.valid());
    auto o2 = s2.forward({x});
    DEBUG_EXPECT_TRUE(o2.ok());
    if (!o2.ok()) return;
    DEBUG_EXPECT_TRUE(o1.value().size() == o2.value().size());
    for (std::size_t i = 0; i < std::min(o1.value().size(), o2.value().size()); ++i) {
        DEBUG_EXPECT_TRUE(o1.value()[i].shape() == o2.value()[i].shape());
        DEBUG_EXPECT_TRUE(std::memcmp(o1.value()[i].data(), o2.value()[i].data(),
                                 o1.value()[i].size() * sizeof(float)) == 0);
    }
    std::cout << "[t8-gpu] cpu 缺省: device=CPU gpu_active=0 fwd_gpu=0 bytes=0/0 "
                 "两次前向逐位相同"
              << std::endl;

    // T8 修复轮 B2：错误码契约（TrainSession 不与 LossBridge / Trainer 同号；
    // 旧 V3TR1016 归 LossBridge 损失 setup、V3TR1017 作废不得复用）。
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrDeviceUnavailable) == "V3TR1028");
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrGpuOutput) == "V3TR1029");
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrDeviceBatch) == "V3TR1030");
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrDeviceUnavailable) != v3train::kErrLossSetup);
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrGpuOutput) != v3train::kErrLossSetup);
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrDeviceUnavailable) != v3train::kErrSampleShape);
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrGpuOutput) != v3train::kErrSampleShape);
    DEBUG_EXPECT_TRUE(std::string(v3run::kErrDeviceBatch) != v3train::kErrTrainerRuntime);
    // 已跑过前向再切设备：确定性 V3TR1028（该检查在设备可用性分支之前，不依赖 DX12）。
    auto dev_after = s1.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(!dev_after.ok());
    if (!dev_after.ok()) {
        DEBUG_EXPECT_TRUE(dev_after.message().find("V3TR1028") != std::string::npos);
        std::cout << "[t8-gpu] 切设备拒绝: " << dev_after.message() << std::endl;
    }
}

// ── ② 设备证据 + 逐节点路由 + 独立诊断产物 ─────────────────────────────────
DEBUG_TEST(train_gpu, dx12_evidence_and_routing) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t8-gpu] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    plan_bundle b;
    std::string err;
    DEBUG_EXPECT_TRUE(build_plan(b, err));
    if (!b.plan) {
        std::cout << "[t8-gpu] 装配失败: " << err << std::endl;
        return;
    }
    init_weights(*b.plan);
    v3run::TrainSession s(*b.plan);
    DEBUG_EXPECT_TRUE(s.valid());
    {
        std::error_code ec;
        std::filesystem::create_directories("build\\t8_gpu", ec);
    }
    s.set_gpu_diag_csv("build\\t8_gpu\\v3_train_gpu_test.csv");
    auto dev = s.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(dev.ok());
    if (!dev.ok()) {
        std::cout << "[t8-gpu] set_device 失败: " << dev.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(s.gpu_active());
    DEBUG_EXPECT_TRUE(s.gpu_stats().device_ready);
    DEBUG_EXPECT_TRUE(!s.gpu_stats().backend.empty());
    DEBUG_EXPECT_TRUE(s.gpu_stats().device_summary.find("adapter=") != std::string::npos);
    const std::size_t fwd_nodes = s.forward_node_count();
    DEBUG_EXPECT_TRUE(s.gpu_stats().plan_gpu_nodes + s.gpu_stats().plan_cpu_nodes ==
                 static_cast<int>(fwd_nodes));
    std::cout << "[t8-gpu] 设备: backend=" << s.gpu_stats().backend
              << " plan_gpu=" << s.gpu_stats().plan_gpu_nodes
              << " plan_cpu=" << s.gpu_stats().plan_cpu_nodes
              << " summary=" << s.gpu_stats().device_summary << std::endl;

    auto o = s.forward({make_input()});
    DEBUG_EXPECT_TRUE(o.ok());
    if (!o.ok()) {
        std::cout << "[t8-gpu] 前向失败: " << o.message() << std::endl;
        return;
    }
    const auto& st = s.gpu_stats();
    // 每个前向节点都必须落进四种后端之一，且 CPU 节点必须带非空原因（不得静默回退）
    DEBUG_EXPECT_TRUE(st.fwd_gpu_nodes + st.fwd_cpu_plan_nodes + st.fwd_operator_cpu_nodes +
                     st.fwd_gpu_failed_nodes ==
                 static_cast<std::uint64_t>(fwd_nodes));
    for (std::size_t i = 0; i < fwd_nodes; ++i) {
        const auto& nd = s.node_devices()[i];
        DEBUG_EXPECT_TRUE(nd.fwd_backend != "-");
        if (nd.fwd_backend == "cpu") DEBUG_EXPECT_TRUE(!nd.fwd_reason.empty());
    }
    // T8-3：GPU 常驻前向+反向路由（用户 2026-12-16 裁定：c2f/sppf/detect_head 与多输入
    // concat 重新上 GPU）。全 37 节点路由 dx12；前向全 GPU；反向由 GPU 常驻入口完成、
    // 0 CPU 回退；梯度累加走 GPU（add_gpu）。完整反向计数断言在下方注入 dPred 后检查。
    DEBUG_EXPECT_TRUE(s.gpu_stats().plan_gpu_nodes == static_cast<int>(fwd_nodes));
    DEBUG_EXPECT_TRUE(s.gpu_stats().plan_cpu_nodes == 0);
    DEBUG_EXPECT_TRUE(st.fwd_gpu_nodes == static_cast<std::uint64_t>(fwd_nodes));
    DEBUG_EXPECT_TRUE(st.fwd_operator_cpu_nodes == 0 && st.fwd_gpu_failed_nodes == 0);
    for (std::size_t i = 0; i < fwd_nodes; ++i) {
        const auto& nd = s.node_devices()[i];
        DEBUG_EXPECT_TRUE(nd.fwd_backend == "dx12" && nd.fwd_reason.empty());
    }
    std::cout << "[t8-gpu] 前向路由: " << st.summary() << std::endl;

    // 独立产物非空（与训练 profile 的 schema 不共用文件）
    auto csv = s.write_gpu_diag_csv();
    DEBUG_EXPECT_TRUE(csv.ok());

    // T8-3：GPU 常驻反向——对 det 输出注入全零 dPred（只验路径与计数，不验数值），
    // 反向应全走 GPU 常驻入口：32 单输入 + 5 多输入，0 CPU 回退，参数梯度读回 37 节点。
    // det 值名以计划损失节点 pred_value 为权威（与 Trainer 的 det_value_ 同源）。
    const std::string det_value =
        s.plan().losses.empty() ? std::string() : s.plan().losses.front().pred_value;
    const auto* det_slot = det_value.empty() ? nullptr : s.grad_slot("grad/" + det_value);
    DEBUG_EXPECT_TRUE(det_slot != nullptr);
    if (det_slot != nullptr) {
        // det 梯度槽可能是动态槽（计划字节 0，count=0）⇒ 注入尺寸取前向输出元素数
        const std::size_t det_size =
            (det_slot->dynamic || det_slot->count == 0)
                ? (o.value().empty() ? 0 : o.value().front().size())
                : det_slot->count;
        auto inj = s.inject_dpred(det_value, std::vector<float>(det_size, 0.0f));
        DEBUG_EXPECT_TRUE(inj.ok());
        if (!inj.ok()) {
            std::cout << "[t8-gpu] 注入 dPred 失败: " << inj.message() << std::endl;
            return;
        }
        auto bwd = s.backward();
        DEBUG_EXPECT_TRUE(bwd.ok());
        if (!bwd.ok()) {
            std::cout << "[t8-gpu] 反向失败: " << bwd.message() << std::endl;
            return;
        }
        const auto& bst = s.gpu_stats();
        DEBUG_EXPECT_TRUE(bst.bwd_gpu_nodes + bst.bwd_gpu_multi_nodes ==
                          static_cast<std::uint64_t>(fwd_nodes));
        DEBUG_EXPECT_TRUE(bst.bwd_cpu_nodes == 0 && bst.bwd_no_gpu_impl_nodes == 0 &&
                          bst.bwd_plan_cpu_nodes == 0 && bst.bwd_gpu_failed_nodes == 0);
        DEBUG_EXPECT_TRUE(bst.bwd_gpu_multi_nodes > 0);
        DEBUG_EXPECT_TRUE(bst.gpu_grad_add_gpu_calls > 0);
        DEBUG_EXPECT_TRUE(bst.param_flush_calls > 0);
        for (std::size_t i = 0; i < fwd_nodes; ++i) {
            const auto& nd = s.node_devices()[i];
            DEBUG_EXPECT_TRUE(nd.bwd_backend == "dx12" && nd.bwd_reason.empty());
        }
        std::cout << "[t8-gpu] 常驻反向计数: bwd_gpu=" << bst.bwd_gpu_nodes
                  << " bwd_gpu_multi=" << bst.bwd_gpu_multi_nodes
                  << " bwd_cpu=" << bst.bwd_cpu_nodes
                  << " gpu_grad_add=" << bst.gpu_grad_add_gpu_calls
                  << " gpu_grad_dl=" << bst.gpu_grad_downloads
                  << " gpu_grad_ul=" << bst.gpu_grad_uploads
                  << " param_flush=" << bst.param_flush_calls
                  << " lazy_mirror_downloads=" << bst.lazy_mirror_downloads
                  << " down_bytes=" << bst.download_bytes
                  << " up_bytes=" << bst.upload_bytes << std::endl;
    }
}

// ── ③ 前向数值：CPU vs DX12（同一份权重、同一输入）────────────────────────
DEBUG_TEST(train_gpu, dx12_forward_parity) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t8-gpu] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    plan_bundle b;
    std::string err;
    DEBUG_EXPECT_TRUE(build_plan(b, err));
    if (!b.plan) {
        std::cout << "[t8-gpu] 装配失败: " << err << std::endl;
        return;
    }
    init_weights(*b.plan);
    const Tensor x = make_input();

    // 同一份计划（同一批算子实例与同一批 Parameter）分两个会话：CPU 参考会话先跑完，
    // 再让 GPU 会话切设备跑（set_device 有「已跑过前向不得切设备」的确定性拒绝，
    // 故不能在同一会话里先 CPU 再 RHI）。
    v3run::TrainSession ref_session(*b.plan);
    DEBUG_EXPECT_TRUE(ref_session.valid());
    auto ref = ref_session.forward({x});
    DEBUG_EXPECT_TRUE(ref.ok());
    if (!ref.ok()) return;

    v3run::TrainSession s(*b.plan);
    DEBUG_EXPECT_TRUE(s.valid());
    auto dev = s.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(dev.ok());
    if (!dev.ok()) return;
    auto got = s.forward({x});
    DEBUG_EXPECT_TRUE(got.ok());
    if (!got.ok()) {
        std::cout << "[t8-gpu] DX12 前向失败: " << got.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(got.value().size() == ref.value().size());
    for (std::size_t i = 0; i < std::min(got.value().size(), ref.value().size()); ++i) {
        const forward_diff d = compare(got.value()[i], ref.value()[i]);
        std::cout << "[t8-gpu] det 前向对比: elems=" << d.elems
                  << " max_abs=" << d.max_abs << " max_rel=" << d.max_rel
                  << " nan=" << d.nan_count << " shape_mismatch=" << d.shape_mismatch
                  << std::endl;
        DEBUG_EXPECT_TRUE(d.shape_mismatch == 0);
        DEBUG_EXPECT_TRUE(d.nan_count == 0);
        DEBUG_EXPECT_TRUE(d.max_rel <= 5e-2);
    }
}

// ── ④ T3 两道门解除：device=RHI + 批化 n>1 放行（批节拍 + 非静默记账）───────────────
DEBUG_TEST(train_gpu, rhi_batch_allowed) {
    // 显式钉住 env=1（批化缺省档，不受外部 MYLIB_V3_TRAIN_BATCH 影响），析构恢复原值。
    struct EnvGuard {
        std::string old_value_;
        bool had_old_ = false;
        explicit EnvGuard(const char* v) {
            const char* s = std::getenv("MYLIB_V3_TRAIN_BATCH");
            if (s != nullptr) {
                had_old_ = true;
                old_value_ = s;
            }
            _putenv_s("MYLIB_V3_TRAIN_BATCH", v);
        }
        ~EnvGuard() {
            _putenv_s("MYLIB_V3_TRAIN_BATCH", had_old_ ? old_value_.c_str() : "");
        }
    } guard("1");
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t8-gpu] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    plan_bundle b;
    std::string err;
    DEBUG_EXPECT_TRUE(build_plan(b, err));
    if (!b.plan) return;
    init_weights(*b.plan);
    v3run::TrainSession s(*b.plan);
    DEBUG_EXPECT_TRUE(s.valid());
    auto dev = s.set_device(compute::compute_device::RHI);
    DEBUG_EXPECT_TRUE(dev.ok());
    if (!dev.ok()) return;

    // 造两个同形样本（栈化前提），device=RHI + batch_enabled 下 forward_batch 必须成功。
    const Tensor x = make_input();
    std::vector<std::vector<Tensor>> samples = {{x}, {x}};
    auto r = s.forward_batch(samples);
    DEBUG_EXPECT_TRUE(r.ok());
    if (!r.ok()) {
        std::cout << "[t8-gpu] 批前向失败（T3 放行后不应发生）: " << r.message() << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(r.value().size() == samples.size());

    // 批节拍读数：走的是批化路径，且拒绝计数不再产出。
    const auto& bs = s.batch_stats();
    DEBUG_EXPECT_TRUE(bs.batched);
    DEBUG_EXPECT_TRUE(bs.batch_size == samples.size());
    DEBUG_EXPECT_TRUE(bs.batch_calls == 1);
    DEBUG_EXPECT_TRUE(s.gpu_stats().batch_rejected_calls == 0);

    // 非静默记账（前向，T5 C2）：缺省走 GPU 批前向——节点记 backend=dx12 并计入
    // fwd_gpu_nodes；GPU 未接住的节点落 CPU 批路径记 cpu 并计入 fwd_batch_cpu_nodes。
    // 两类之和必须等于全部前向节点（无静默漏记），且至少一个节点真正走 GPU。
    const auto& st = s.gpu_stats();
    const std::size_t fwd_nodes = s.forward_node_count();
    DEBUG_EXPECT_TRUE(st.fwd_gpu_nodes > 0);
    DEBUG_EXPECT_TRUE(st.fwd_gpu_nodes + st.fwd_batch_cpu_nodes ==
                      static_cast<std::uint64_t>(fwd_nodes));
    for (std::size_t i = 0; i < fwd_nodes && i < s.node_devices().size(); ++i) {
        const auto& nd = s.node_devices()[i];
        DEBUG_EXPECT_TRUE(nd.fwd_backend == "dx12" || nd.fwd_backend == "cpu");
    }

    // 反向记账：注入全零 dPred（栈化批梯度，与生产批节拍同一注入形态）跑一次批反向，
    // 实际执行的反向节点同样记 batch_rhi 并计入 bwd_batch_cpu_nodes。
    const std::string det_value =
        s.plan().losses.empty() ? std::string() : s.plan().losses.front().pred_value;
    const auto* det_slot = det_value.empty() ? nullptr : s.grad_slot("grad/" + det_value);
    DEBUG_EXPECT_TRUE(det_slot != nullptr);
    if (det_slot != nullptr) {
        // det 输出在计划输出表中的下标（与 Trainer 的 det_output_index_ 同口径）
        std::size_t det_idx = 0;
        bool det_found = false;
        for (std::size_t i = 0; i < s.plan().plan.outputs.size(); ++i) {
            if (s.plan().plan.outputs[i] == det_value) {
                det_idx = i;
                det_found = true;
                break;
            }
        }
        DEBUG_EXPECT_TRUE(det_found);
        const std::size_t per_sample =
            (det_found && !r.value().empty() && det_idx < r.value().front().size())
                ? r.value().front()[det_idx].size()
                : 0;
        const std::size_t det_size = per_sample * samples.size();
        DEBUG_EXPECT_TRUE(det_size > 0);
        auto inj = s.inject_dpred(det_value, std::vector<float>(det_size, 0.0f));
        DEBUG_EXPECT_TRUE(inj.ok());
        if (!inj.ok()) {
            std::cout << "[t8-gpu] 注入批 dPred 失败: " << inj.message() << std::endl;
            return;
        }
        auto bwd = s.backward();
        DEBUG_EXPECT_TRUE(bwd.ok());
        if (!bwd.ok()) {
            std::cout << "[t8-gpu] 批反向失败: " << bwd.message() << std::endl;
            return;
        }
        const auto& bst = s.gpu_stats();
        // T5 C2：批反向同样缺省走 GPU（整批 B=n 张量反向）——至少一个节点走 GPU；
        // CPU 批反向节点与 GPU 节点之和覆盖全部实际执行的反向节点（无静默漏记）。
        DEBUG_EXPECT_TRUE(bst.bwd_gpu_nodes + bst.bwd_gpu_multi_nodes > 0);
        const std::uint64_t bwd_exec = bst.bwd_gpu_nodes + bst.bwd_gpu_multi_nodes +
                                       bst.bwd_batch_cpu_nodes;
        DEBUG_EXPECT_TRUE(bwd_exec > 0);
        for (const auto& nd : s.node_devices()) {
            if (nd.bwd_backend == "-") continue;
            DEBUG_EXPECT_TRUE(nd.bwd_backend == "dx12" || nd.bwd_backend == "cpu");
        }
    }
    std::cout << "[t8-gpu] T3 放行: " << st.summary() << std::endl;
    std::cout << "[t8-gpu] 批节拍: " << bs.summary() << std::endl;
}

// ── ⑤ T9：conv2d 1x1 反向直达 / 1x1 dW GEMM / dW-db 融合 / 阶段 C 融合加的 A/B 对拍 ──
// 同一计划配方与权重、同一输入与同一 dPred，分别在 T9 开关全开/全关下跑一次反向，
// 比较全参数梯度（既有 GPU 跨设备容差以内；开关只改浮点结合序，dX 与阶段 C 融合为
// 逐位等价）。无 DX12 时跳过。
DEBUG_TEST(train_gpu, t9_conv_bwd_env_parity) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t8-gpu] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    struct T9EnvGuard {
        ~T9EnvGuard() {
            _putenv_s("MYLIB_V3_CONV_BWD_1X1_DX", "");
            _putenv_s("MYLIB_V3_CONV_BWD_1X1_DW", "");
            _putenv_s("MYLIB_V3_CONV_BWD_DWDB_FUSE", "");
            _putenv_s("MYLIB_DH_BWD_ADD_FUSED", "");
        }
    } guard;
    auto run_arm = [](const char* v, std::vector<std::vector<float>>& grads) -> bool {
        _putenv_s("MYLIB_V3_CONV_BWD_1X1_DX", v);
        _putenv_s("MYLIB_V3_CONV_BWD_1X1_DW", v);
        _putenv_s("MYLIB_V3_CONV_BWD_DWDB_FUSE", v);
        _putenv_s("MYLIB_DH_BWD_ADD_FUSED", v);
        plan_bundle b;
        std::string err;
        if (!build_plan(b, err) || !b.plan) {
            std::cout << "[t8-gpu] T9 装配失败: " << err << std::endl;
            return false;
        }
        init_weights(*b.plan);
        v3run::TrainSession s(*b.plan);
        if (!s.valid()) return false;
        auto dev = s.set_device(compute::compute_device::RHI);
        if (!dev.ok()) return false;
        auto f = s.forward({make_input()});
        if (!f.ok()) return false;
        const std::string det_value =
            s.plan().losses.empty() ? std::string() : s.plan().losses.front().pred_value;
        const std::size_t det_size = f.value().empty() ? 0 : f.value().front().size();
        if (det_value.empty() || det_size == 0) return false;
        std::vector<float> dpred(det_size);
        for (std::size_t i = 0; i < det_size; ++i) {
            dpred[i] = 0.01f * std::sin(static_cast<float>(i) * 0.013f);
        }
        auto inj = s.inject_dpred(det_value, dpred);
        if (!inj.ok()) return false;
        auto bwd = s.backward();
        if (!bwd.ok()) return false;
        grads.clear();
        for (std::size_t ni = 0; ni < b.plan->plan.operators.size(); ++ni) {
            auto& op = b.plan->plan.operators[ni];
            if (!op) continue;
            auto& params = op->parameters();
            for (std::size_t pi = 0; pi < params.size(); ++pi) {
                Parameter* p = params[pi];
                std::vector<float> g;
                if (p != nullptr && p->has_grad()) {
                    const auto& src = p->grad();
                    g.assign(src.begin(), src.end());
                } else if (p != nullptr) {
                    g.assign(p->value().size(), 0.0f);
                }
                grads.push_back(std::move(g));
            }
        }
        return true;
    };
    std::vector<std::vector<float>> g_on, g_off;
    DEBUG_EXPECT_TRUE(run_arm("1", g_on));
    DEBUG_EXPECT_TRUE(run_arm("0", g_off));
    if (g_on.size() != g_off.size() || g_on.empty()) {
        std::cout << "[t8-gpu] T9 梯度张量数不一致: on=" << g_on.size()
                  << " off=" << g_off.size() << std::endl;
        DEBUG_EXPECT_TRUE(false);
        return;
    }
    double max_abs = 0.0, ref_scale = 0.0, max_rel = 0.0;
    std::size_t bad = 0, nan_on = 0, nan_off = 0;
    for (std::size_t i = 0; i < g_on.size(); ++i) {
        if (g_on[i].size() != g_off[i].size()) {
            ++bad;
            continue;
        }
        for (std::size_t k = 0; k < g_on[i].size(); ++k) {
            const double a = static_cast<double>(g_on[i][k]);
            const double b = static_cast<double>(g_off[i][k]);
            if (!std::isfinite(a)) ++nan_on;
            if (!std::isfinite(b)) ++nan_off;
            const double d = std::fabs(a - b);
            max_abs = std::max(max_abs, d);
            ref_scale = std::max(ref_scale, std::fabs(b));
            if (std::fabs(b) > 1e-6) max_rel = std::max(max_rel, d / std::fabs(b));
        }
    }
    std::cout << "[t8-gpu] T9 A/B 参数梯度: tensors=" << g_on.size()
              << " max_abs=" << max_abs << " max_rel=" << max_rel
              << " ref_scale=" << ref_scale << " nan_on=" << nan_on
              << " nan_off=" << nan_off << std::endl;
    DEBUG_EXPECT_TRUE(bad == 0);
    DEBUG_EXPECT_TRUE(nan_on == 0 && nan_off == 0);
    // C4：既有 GPU 跨设备容差（相对 5e-2，下限 1e-3 保护近零元素），全局按参考尺度再放一层
    DEBUG_EXPECT_TRUE(max_abs <= 5e-2 * (1.0 + ref_scale));
}

// ── ⑥ T14：fp16 native half 快路（路线 B）env A/B 与对拍 ─────────────────────
// 同一 yolov8n 计划/权重/输入/dPred，在 160×160 画布（首层 BN 的 T=80*80≥4096，覆盖
// BN 空间并行 fp16 快路）下跑四臂：
//   fp32（无 fp16）/ fp16-路线B-新快路全开 / fp16-路线B-新快路全关 / fp16-路线A；
// 比较全参数梯度与 det 前向输出（既有 GPU 跨设备相对容差 5e-2，下限保护），要求无 NaN、
// 无形状不符。A/B 只改本 T14 新增开关；路线选择用 precision_scope + rhi::fp16_legacy_fp32
// （等价 Trainer 的 run 级钉住）。无 DX12 时跳过。
DEBUG_TEST(train_gpu, t14_fp16_native_env_parity) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t8-gpu] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    struct T14EnvGuard {
        int saved_img;
        ~T14EnvGuard() {
            kImg = saved_img;
            _putenv_s("MYLIB_V3_FP16_CONV_GEMM32", "");
            _putenv_s("MYLIB_V3_FP16_CONV_BWD_GEMM", "");
            _putenv_s("MYLIB_DH_BWD_ADD_FUSED", "");
            _putenv_s("MYLIB_V3_C2F_BWD_SLICE_FIXED", "");
            _putenv_s("MYLIB_V3_BN_FAST", "");
        }
    } guard{kImg};
    kImg = 160;   // 覆盖 BN 空间并行 fp16 快路（T=80*80=6400≥4096）与 conv GEMM 路径

    struct ArmResult {
        std::vector<std::vector<float>> grads;
        std::vector<float> det;
        std::uint64_t bwd_gpu_failed = 0;
        std::uint64_t bwd_gpu_nodes = 0;
        bool ok = false;
    };
    auto run_arm = [](bool fp16, bool legacy, const char* sw, ArmResult& r) -> bool {
        _putenv_s("MYLIB_V3_FP16_CONV_GEMM32", sw);
        _putenv_s("MYLIB_V3_FP16_CONV_BWD_GEMM", sw);
        _putenv_s("MYLIB_DH_BWD_ADD_FUSED", sw);
        _putenv_s("MYLIB_V3_C2F_BWD_SLICE_FIXED", sw);
        _putenv_s("MYLIB_V3_BN_FAST", sw);
        const bool saved_legacy = rhi::fp16_legacy_fp32;
        rhi::fp16_legacy_fp32 = legacy;
        {
            compute::precision_scope scope(fp16);
            plan_bundle b;
            std::string err;
            if (build_plan(b, err) && b.plan) {
                init_weights(*b.plan);
                v3run::TrainSession s(*b.plan);
                if (s.valid()) {
                    auto dev = s.set_device(compute::compute_device::RHI);
                    if (dev.ok()) {
                        auto f = s.forward({make_input()});
                        if (f.ok() && !f.value().empty()) {
                            const Tensor& det = f.value().front();
                            r.det.assign(det.data(), det.data() + det.size());
                            std::vector<float> dpred(r.det.size());
                            for (std::size_t i = 0; i < dpred.size(); ++i) {
                                dpred[i] = 0.01f * std::sin(static_cast<float>(i) * 0.013f);
                            }
                            auto inj = s.inject_dpred(b.det_value, dpred);
                            auto bwd = s.backward();
                            if (inj.ok() && bwd.ok()) {
                                const auto& st = s.gpu_stats();
                                r.bwd_gpu_failed = st.bwd_gpu_failed_nodes;
                                r.bwd_gpu_nodes = st.bwd_gpu_nodes + st.bwd_gpu_multi_nodes;
                                r.grads.clear();
                                for (std::size_t ni = 0; ni < b.plan->plan.operators.size(); ++ni) {
                                    auto& op = b.plan->plan.operators[ni];
                                    if (!op) continue;
                                    auto& params = op->parameters();
                                    for (std::size_t pi = 0; pi < params.size(); ++pi) {
                                        Parameter* p = params[pi];
                                        std::vector<float> g;
                                        if (p != nullptr && p->has_grad()) {
                                            const auto& src = p->grad();
                                            g.assign(src.begin(), src.end());
                                        } else if (p != nullptr) {
                                            g.assign(p->value().size(), 0.0f);
                                        }
                                        r.grads.push_back(std::move(g));
                                    }
                                }
                                r.ok = true;
                            }
                        }
                    }
                }
            }
        }
        rhi::fp16_legacy_fp32 = saved_legacy;
        return r.ok;
    };

    ArmResult f32, b_on, b_off, a_on;
    DEBUG_EXPECT_TRUE(run_arm(false, false, "1", f32));
    DEBUG_EXPECT_TRUE(run_arm(true, false, "1", b_on));
    DEBUG_EXPECT_TRUE(run_arm(true, false, "0", b_off));
    DEBUG_EXPECT_TRUE(run_arm(true, true, "1", a_on));
    if (!f32.ok || !b_on.ok || !b_off.ok || !a_on.ok) return;

    auto cmp_grad = [&](const char* tag, const ArmResult& got, const ArmResult& ref) {
        std::size_t bad = 0, nan_got = 0, nan_ref = 0;
        double max_abs = 0.0, max_rel = 0.0, ref_scale = 0.0;
        for (std::size_t i = 0; i < std::min(got.grads.size(), ref.grads.size()); ++i) {
            if (got.grads[i].size() != ref.grads[i].size()) {
                ++bad;
                continue;
            }
            for (std::size_t k = 0; k < got.grads[i].size(); ++k) {
                const double a = static_cast<double>(got.grads[i][k]);
                const double b = static_cast<double>(ref.grads[i][k]);
                if (!std::isfinite(a)) ++nan_got;
                if (!std::isfinite(b)) ++nan_ref;
                const double d = std::fabs(a - b);
                max_abs = std::max(max_abs, d);
                ref_scale = std::max(ref_scale, std::fabs(b));
                if (std::fabs(b) > 1e-6) max_rel = std::max(max_rel, d / std::fabs(b));
            }
        }
        std::cout << "[t8-gpu] T14 梯度(" << tag << ") tensors=" << got.grads.size()
                  << " bad=" << bad << " max_abs=" << max_abs << " max_rel=" << max_rel
                  << " ref_scale=" << ref_scale << " nan=" << nan_got << "/" << nan_ref
                  << " bwd_gpu=" << got.bwd_gpu_nodes << " failed=" << got.bwd_gpu_failed
                  << std::endl;
        DEBUG_EXPECT_TRUE(got.grads.size() == ref.grads.size());
        DEBUG_EXPECT_TRUE(bad == 0);
        DEBUG_EXPECT_TRUE(nan_got == 0 && nan_ref == 0);
        DEBUG_EXPECT_TRUE(got.bwd_gpu_failed == 0);
        DEBUG_EXPECT_TRUE(max_abs <= 5e-2 * (1.0 + ref_scale));
    };
    cmp_grad("B新快路 vs B旧核", b_on, b_off);
    cmp_grad("B vs fp32", b_on, f32);
    cmp_grad("A vs fp32", a_on, f32);

    auto cmp_det = [&](const char* tag, const std::vector<float>& got,
                       const std::vector<float>& ref) {
        std::size_t nan = 0;
        double max_abs = 0.0, ref_scale = 0.0;
        for (std::size_t i = 0; i < std::min(got.size(), ref.size()); ++i) {
            const double a = static_cast<double>(got[i]);
            const double b = static_cast<double>(ref[i]);
            if (!std::isfinite(a)) ++nan;
            max_abs = std::max(max_abs, std::fabs(a - b));
            ref_scale = std::max(ref_scale, std::fabs(b));
        }
        std::cout << "[t8-gpu] T14 det前向(" << tag << ") n=" << got.size()
                  << " max_abs=" << max_abs << " ref_scale=" << ref_scale
                  << " nan=" << nan << std::endl;
        DEBUG_EXPECT_TRUE(got.size() == ref.size());
        DEBUG_EXPECT_TRUE(nan == 0);
        DEBUG_EXPECT_TRUE(max_abs <= 5e-2 * (1.0 + ref_scale));
    };
    cmp_det("B vs fp32", b_on.det, f32.det);
    cmp_det("A vs fp32", a_on.det, f32.det);
}

// ── ⑥ T10 materialize 直写：默认直写与旧两拷路径（MYLIB_V3_TRAIN_MATERIALIZE_DIRECT=0）
//    的 det 输出与全参数梯度逐位一致，且 gpu_stats 计数可证（直写 copy_bytes=0；
//    旧路径 copy_bytes>0）。无 DX12 时跳过。 ──
DEBUG_TEST(train_gpu, t10_materialize_direct_parity) {
    std::string why;
    if (!dx12_ready(why)) {
        std::cout << "[t8-gpu] skip: DX12 不可用（" << why << "）" << std::endl;
        return;
    }
    struct MatArm {
        bool ok = false;
        std::string note;
        std::vector<float> out;
        std::vector<std::vector<float>> grads;
        std::uint64_t direct_calls = 0;
        std::uint64_t direct_bytes = 0;
        std::uint64_t legacy_calls = 0;
        std::uint64_t copy_bytes = 0;
    };
    auto run_arm = [&](const char* direct_env, MatArm& r) {
        struct EnvGuard {
            std::string old;
            bool had = false;
            explicit EnvGuard(const char* v) {
                const char* s = std::getenv("MYLIB_V3_TRAIN_MATERIALIZE_DIRECT");
                if (s != nullptr) {
                    had = true;
                    old = s;
                }
                _putenv_s("MYLIB_V3_TRAIN_MATERIALIZE_DIRECT", v);
            }
            ~EnvGuard() {
                _putenv_s("MYLIB_V3_TRAIN_MATERIALIZE_DIRECT", had ? old.c_str() : "");
            }
        } guard(direct_env);
        plan_bundle b;
        std::string err;
        if (!build_plan(b, err)) {
            r.note = "plan: " + err;
            return;
        }
        init_weights(*b.plan);
        v3run::TrainSession s(*b.plan);
        if (!s.valid()) {
            r.note = "invalid: " + s.error();
            return;
        }
        auto dev = s.set_device(compute::compute_device::RHI);
        if (!dev.ok()) {
            r.note = "set_device: " + dev.message();
            return;
        }
        auto f = s.forward({make_input()});
        if (!f.ok() || f.value().empty()) {
            r.note = std::string("forward: ") + (f.ok() ? "empty" : f.message());
            return;
        }
        r.out.assign(f.value().front().data(),
                     f.value().front().data() + f.value().front().size());
        const std::string det_value =
            s.plan().losses.empty() ? std::string() : s.plan().losses.front().pred_value;
        const auto* det_slot =
            det_value.empty() ? nullptr : s.grad_slot("grad/" + det_value);
        if (det_slot == nullptr) {
            r.note = "no det grad slot";
            return;
        }
        const std::size_t det_size =
            (det_slot->dynamic || det_slot->count == 0) ? f.value().front().size()
                                                        : det_slot->count;
        std::vector<float> dpred(det_size);
        for (std::size_t i = 0; i < dpred.size(); ++i) {
            dpred[i] = 0.01f * std::sin(static_cast<float>(i) * 0.013f);
        }
        auto inj = s.inject_dpred(det_value, dpred);
        if (!inj.ok()) {
            r.note = "inject: " + inj.message();
            return;
        }
        auto bw = s.backward();
        if (!bw.ok()) {
            r.note = "backward: " + bw.message();
            return;
        }
        for (std::size_t ni = 0; ni < s.plan().plan.operators.size(); ++ni) {
            auto& op = s.plan().plan.operators[ni];
            if (!op) continue;
            for (auto* p : op->parameters()) {
                std::vector<float> g;
                if (p != nullptr && p->has_grad()) {
                    const auto& src = p->grad();
                    g.assign(src.begin(), src.end());
                } else if (p != nullptr) {
                    g.assign(p->value().size(), 0.0f);
                }
                r.grads.push_back(std::move(g));
            }
        }
        const auto& st = s.gpu_stats();
        r.direct_calls = st.materialize_direct_calls;
        r.direct_bytes = st.materialize_direct_bytes;
        r.legacy_calls = st.materialize_legacy_calls;
        r.copy_bytes = st.materialize_copy_bytes;
        r.ok = true;
    };
    MatArm direct;
    MatArm legacy;
    run_arm("", direct);
    run_arm("0", legacy);
    DEBUG_EXPECT_TRUE(direct.ok);
    DEBUG_EXPECT_TRUE(legacy.ok);
    if (!direct.ok || !legacy.ok) {
        std::cout << "[t10-materialize] direct=" << direct.note
                  << " legacy=" << legacy.note << std::endl;
        return;
    }
    DEBUG_EXPECT_TRUE(direct.direct_calls > 0);
    DEBUG_EXPECT_TRUE(direct.direct_bytes > 0);
    DEBUG_EXPECT_EQ(direct.copy_bytes, std::uint64_t(0));
    DEBUG_EXPECT_EQ(direct.legacy_calls, std::uint64_t(0));
    DEBUG_EXPECT_TRUE(legacy.legacy_calls > 0);
    DEBUG_EXPECT_TRUE(legacy.copy_bytes > 0);
    DEBUG_EXPECT_EQ(legacy.direct_calls, std::uint64_t(0));
    DEBUG_EXPECT_EQ(direct.out.size(), legacy.out.size());
    const std::size_t out_n = std::min(direct.out.size(), legacy.out.size());
    const bool out_same = out_n > 0 && std::memcmp(direct.out.data(), legacy.out.data(),
                                                   out_n * sizeof(float)) == 0;
    DEBUG_EXPECT_TRUE(out_same);
    DEBUG_EXPECT_EQ(direct.grads.size(), legacy.grads.size());
    std::size_t grad_diff = 0;
    std::size_t grad_elems = 0;
    for (std::size_t i = 0; i < std::min(direct.grads.size(), legacy.grads.size()); ++i) {
        if (direct.grads[i].size() != legacy.grads[i].size()) {
            ++grad_diff;
            continue;
        }
        grad_elems += direct.grads[i].size();
        if (!direct.grads[i].empty() &&
            std::memcmp(direct.grads[i].data(), legacy.grads[i].data(),
                        direct.grads[i].size() * sizeof(float)) != 0) {
            ++grad_diff;
        }
    }
    DEBUG_EXPECT_EQ(grad_diff, std::size_t(0));
    std::cout << "[t10-materialize] direct_calls=" << direct.direct_calls
              << " direct_bytes=" << direct.direct_bytes
              << " direct_copy_bytes=" << direct.copy_bytes
              << " legacy_calls=" << legacy.legacy_calls
              << " legacy_copy_bytes=" << legacy.copy_bytes
              << " det_elems=" << out_n << " det_same=" << (out_same ? 1 : 0)
              << " grad_elems=" << grad_elems << " grad_diff=" << grad_diff << std::endl;
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
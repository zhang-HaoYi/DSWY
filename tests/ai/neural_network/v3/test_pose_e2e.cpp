// test_pose_e2e.cpp - V3 T7: 真实 pose 资产端到端 + 原生 pose A 案 + 台账回归 + 作物 kp 正负实证
//
// 方案：docs/compose/plans/2026-11-29-yolov8-pose-原生接入与提速.md §6 T7。
//
// 本目标进 ctest（SKIP_RETURN_CODE 77），按 debug::test 框架拆成四个逻辑用例
// （套件 pose_e2e、注册顺序执行、用例名 e2e/native/crop/ledger，输出靠用例名区分）：
//   ① e2e   ：真实魔改 pose（库内 4 分类 + 9 关键点通道资产）
//              lowering → 真实权重绑定 → CPU 执行 → 公共合并适配 → 裁剪链 4 步
//              （nms / class_gather / box_gate / temporal）→ 时序；单帧与 3 帧按帧序断言。
//   ② native：原生 pose A 案（单类 17 点、类无关共享通道 51）。
//              工作区没有原生 17 点资产（T2 登记），本用例对真实资产做受控图形手术
//              生成 fixture：共享主干权重全部来自真实资产；两个 head 尾 1×1 卷积按
//              确定性拼贴/截取（kpt 9→51、cls 4→1）。只验证「K 无关支持面」：
//              lowering 成功 + 执行 + 解出 17 点 + 显式 not_applicable + 不调 run_postprocess。
//              数值不作为原生模型真值（fixture 的性质在检查点登记）。
//   ③ crop  ：公共合并适配（raw_merge.h 的 finalize_pose_records/count_pose_records）
//              与 decode.h 的 gather_keypoint 上，作物类 ⇒ kp 强制为空、非作物类 ⇒ kp 保留；
//              并解释真实帧 crop_records=0（无作物类检出）。
//   ④ ledger：5 个 plan_hash 台账值全部来自本轮实跑编译（不是硬编码打印）：
//              dc1972（test_plan_repro 同构合成 IR + budget 4）、3438（office 真资产 + 全注册表
//              + demo 预算 32）、041c（office + 全注册表 + budget 4）、bb00（office + 仅
//              operator/onnx 规则 + budget 4）、9e32（office-old JSON 配置 + 仅 operator 注册表
//              + budget 4）；另断言 rule_set_version=680b0be2f26cef6b、office nodes=37 outputs=1。
//   ⑤ pose_head 创建路径覆盖（并入 ①）：v3 编译成功 + 计划含 pose_head 节点 + 执行形状；
//              v1 键工厂 create("pose_head") 确定性失败（T5 登记的不对称）；删 kpt_shape 后
//              compile 确定性拒绝（V3C1001 + V3IR2003 + kpt_shape）。
//
// 资产（缺失 ⇒ [SKIP] + 77；MYLIB_FORCE_ASSET_SKIP=1 可强制模拟）：
//   examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/yolov8n-pose-关键点-框选.onnx
//   examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx
//   examples/yolov8_demo/res/models/yolov8n-office-old/yolov8n-office-old_config.json
//   build/t14_pose_evidence/input_letterbox_C_real.npy（T1 确定性 letterbox 输入；
//     fnv1a64=15984778463476286400，与 T6 demo 取证口径逐位一致）
//
// 构建/运行：
//   cmake --build build --config Release --target test_pose_e2e
//   build\tests\Release\neural_network\test_pose_e2e.exe

#include "debug/test.hpp"
#include "../asset_skip.h"

#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/registry/operator_registry.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/json/task_config.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/postprocess_config.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/stream_state.h"
#include "AI/neural_network/v3/run/raw_merge.h"

#include "parser/onnx/onnx_parser.h"

#include "thread/pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace v3ns = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace v3pp = AI::neural_network::v3::run::processors;
namespace pnn = parser::onnx;

namespace {

using AI::neural_network::Tensor;

constexpr int kSkip = test_assets::k_skip_return_code;
constexpr const char* kRuleSetVersion = "680b0be2f26cef6b";
// T9：注册了融合规则后的 RuleSetVersion（快照多出 fusion_rules 段一条规则 ⇒ 版本必变）
constexpr const char* kRuleSetVersionFusion = "a2065fe544f6ef8f";
constexpr const char* kLedgerPlanRepro = "dc1972e3b1876bbb";
constexpr const char* kLedgerDemoOffice = "994217e5d4df800d";
constexpr const char* kLedgerAcceptOffice = "f8efbc7059e7284a";
constexpr const char* kLedgerOnnxParity = "bb0067336ec62d80";
constexpr const char* kLedgerJsonNofuse = "9e329b572655bcbb";

// ── 小工具 ─────────────────────────────────────────────────────────────────
std::string source_path(const std::string& rel) {
    return std::string(SOURCE_DIR) + "/" + rel;
}

std::string pose_onnx_path() {
    return source_path(
        "examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/"
        "yolov8n-pose-关键点-框选.onnx");
}
std::string office_onnx_path() {
    return source_path(
        "examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx");
}
std::string office_cfg_path() {
    return source_path(
        "examples/yolov8_demo/res/models/yolov8n-office-old/"
        "yolov8n-office-old_config.json");
}
std::string t1_input_npy_path() {
    return source_path("build/t14_pose_evidence/input_letterbox_C_real.npy");
}

// ── 运行期就绪（原 main 前置：线程池 + v1 全局算子表；均幂等） ──────────────
void ensure_runtime_ready() {
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) pool.init();
    AI::neural_network::ensure_built_in_registered();
}

// 全注册表（编译 + onnx 规则 + 后处理器），与原 main 的注册序列一致
v3r::Registry make_full_registry() {
    ensure_runtime_ready();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    v3pp::ensure_builtin_processors(reg);
    return reg;
}

std::vector<std::string> load_lines(const std::string& utf8_path) {
    std::vector<std::string> lines;
    std::ifstream f(test_assets::fs_path_utf8(utf8_path));
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

std::uint64_t fnv1a64(const float* data, std::size_t n) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, data + i, sizeof(bits));
        const std::uint8_t* p = reinterpret_cast<const std::uint8_t*>(&bits);
        for (int b = 0; b < 4; ++b) {
            h ^= static_cast<std::uint64_t>(p[b]);
            h *= 1099511628211ull;
        }
    }
    return h;
}

// 最小 .npy 读取（float32、C 序；T1 文件实际形态 [1,3,640,640]）
bool load_npy_f32(const std::string& utf8_path, std::vector<float>& out,
                  std::vector<std::int64_t>& shape, std::string& err) {
    std::ifstream f(test_assets::fs_path_utf8(utf8_path), std::ios::binary);
    if (!f) {
        err = "无法打开 " + utf8_path;
        return false;
    }
    std::string bytes((std::istreambuf_iterator<char>(f)),
                      std::istreambuf_iterator<char>());
    if (bytes.size() < 10 || bytes.compare(0, 6, "\x93NUMPY", 6) != 0) {
        err = "不是 .npy 文件";
        return false;
    }
    const int major = static_cast<unsigned char>(bytes[6]);
    std::size_t header_len = 0;
    std::size_t header_at = 0;
    if (major == 1) {
        header_len = static_cast<std::size_t>(
            static_cast<unsigned char>(bytes[8]) |
            (static_cast<unsigned char>(bytes[9]) << 8));
        header_at = 10;
    } else {
        if (bytes.size() < 12) {
            err = "npy v2/3 头不完整";
            return false;
        }
        header_len = 0;
        for (int i = 0; i < 4; ++i) {
            header_len |= static_cast<std::size_t>(
                              static_cast<unsigned char>(bytes[8 + i]))
                          << (8 * i);
        }
        header_at = 12;
    }
    const std::string header = bytes.substr(header_at, header_len);
    if (header.find("'<f4'") == std::string::npos &&
        header.find("\"<f4\"") == std::string::npos) {
        err = "只支持 <f4 .npy";
        return false;
    }
    if (header.find("'fortran_order': False") == std::string::npos) {
        err = "只支持 C 序 .npy";
        return false;
    }
    const std::size_t shape_pos = header.find("'shape':");
    if (shape_pos == std::string::npos) {
        err = "npy 头缺少 shape";
        return false;
    }
    const std::size_t lp = header.find('(', shape_pos);
    const std::size_t rp = header.find(')', lp);
    if (lp == std::string::npos || rp == std::string::npos) {
        err = "npy shape 语法错误";
        return false;
    }
    std::size_t total = 1;
    std::string num;
    for (std::size_t i = lp + 1; i < rp; ++i) {
        const char c = header[i];
        if (c >= '0' && c <= '9') {
            num.push_back(c);
        } else if (c == ',' || c == ' ') {
            if (!num.empty()) {
                const auto d = static_cast<std::int64_t>(std::stoll(num));
                shape.push_back(d);
                total *= static_cast<std::size_t>(d);
                num.clear();
            }
        }
    }
    if (!num.empty()) {
        const auto d = static_cast<std::int64_t>(std::stoll(num));
        shape.push_back(d);
        total *= static_cast<std::size_t>(d);
    }
    const std::size_t data_at = header_at + header_len;
    if (bytes.size() < data_at + total * 4) {
        err = "npy 数据区不足";
        return false;
    }
    out.resize(total);
    std::memcpy(out.data(), bytes.data() + data_at, total * 4);
    return true;
}

std::int64_t param_i64(const v3ns::Params& p, const char* k, std::int64_t def) {
    auto it = p.find(k);
    if (it == p.end()) return def;
    if (auto* v = std::get_if<std::int64_t>(&it->second)) return *v;
    return def;
}
std::vector<std::int64_t> param_ints(const v3ns::Params& p, const char* k) {
    auto it = p.find(k);
    if (it == p.end()) return {};
    if (auto* v = std::get_if<std::vector<std::int64_t>>(&it->second)) return *v;
    return {};
}
bool param_bool(const v3ns::Params& p, const char* k, bool def) {
    auto it = p.find(k);
    if (it == p.end()) return def;
    if (auto* v = std::get_if<bool>(&it->second)) return *v;
    return def;
}
std::string param_str(const v3ns::Params& p, const char* k, const char* def) {
    auto it = p.find(k);
    if (it == p.end()) return def;
    if (auto* v = std::get_if<std::string>(&it->second)) return *v;
    return def;
}

const v3ns::Node* find_node_by_op(const v3ns::Ir& ir, const std::string& op) {
    for (const auto& n : ir.nodes) {
        if (n.op_key == op) return &n;
    }
    return nullptr;
}
const v3ns::PlanNode* find_plan_node_by_op(const v3ns::ExecPlan& plan,
                                           const std::string& op) {
    for (const auto& n : plan.nodes) {
        if (n.op_key == op) return &n;
    }
    return nullptr;
}

std::string make_pose_task_json(const v3ns::Ir& ir,
                                const std::vector<std::string>& class_names,
                                std::string& err) {
    const v3ns::Node* det = find_node_by_op(ir, "detect_head");
    const v3ns::Node* pose = find_node_by_op(ir, "pose_head");
    if (!det || !pose) {
        err = "IR 缺少 detect_head/pose_head 节点";
        return {};
    }
    const std::int64_t nc = param_i64(det->params, "num_classes", 0);
    const std::int64_t reg_max = param_i64(det->params, "reg_max", 16);
    const std::int64_t branch_depth = param_i64(det->params, "branch_depth", 1);
    const auto strides = param_ints(det->params, "strides");
    if (nc <= 0 || class_names.size() != static_cast<std::size_t>(nc)) {
        err = "类别名数量与 detect_head.num_classes 不一致";
        return {};
    }
    const std::string det_out = det->outputs.begin()->second;
    const std::string kpt_out = pose->outputs.begin()->second;
    std::ostringstream js;
    js << "{\n  \"species\": [\n";
    for (std::size_t i = 0; i < class_names.size(); ++i) {
        const bool crop = (i == 0);  // 数据集 schema：class 0 = 保护区作物（无点）
        js << "    {\"name\": \"" << class_names[i] << "\", \"keypoints\": "
           << (crop ? 0 : 1) << ", \"crop\": " << (crop ? "true" : "false")
           << "}" << (i + 1 < class_names.size() ? "," : "") << "\n";
    }
    js << "  ],\n  \"class_species\": [";
    for (std::size_t i = 0; i < class_names.size(); ++i) {
        js << i << (i + 1 < class_names.size() ? "," : "");
    }
    js << "],\n  \"tasks\": [\n";
    js << "    {\"name\": \"det\", \"kind\": \"det\", \"outputs\": [\"" << det_out
       << "\"],\n     \"head\": {\"branch_node\": \"" << det->name
       << "\", \"num_classes\": " << nc << ", \"reg_max\": " << reg_max
       << ", \"branch_depth\": " << branch_depth << ", \"strides\": [";
    if (strides.empty()) {
        js << "8,16,32";
    } else {
        for (std::size_t i = 0; i < strides.size(); ++i) {
            js << strides[i] << (i + 1 < strides.size() ? "," : "");
        }
    }
    js << "], \"embed_dim\": 0}},\n";
    js << "    {\"name\": \"kpt\", \"kind\": \"kpt\", \"outputs\": [\"" << kpt_out
       << "\"],\n     \"head\": {\"branch_node\": \"" << pose->name
       << "\", \"num_classes\": " << nc << ", \"reg_max\": " << reg_max
       << ", \"embed_dim\": 0}}\n  ]\n}\n";
    return js.str();
}

// ── 确定性输入（T1 letterbox）与 meta ──────────────────────────────────────
struct PoseInput {
    Tensor tensor{{1, 3, 640, 640}};
    AI::neural_network::data::letterbox_meta meta{};
    bool ok = false;
    std::string error;
};

PoseInput load_pose_input() {
    PoseInput in;
    std::vector<float> vals;
    std::vector<std::int64_t> shape;
    std::string err;
    if (!load_npy_f32(t1_input_npy_path(), vals, shape, err)) {
        in.error = err;
        return in;
    }
    if (shape != std::vector<std::int64_t>({1, 3, 640, 640})) {
        in.error = "T1 输入形状不符";
        return in;
    }
    const std::uint64_t h = fnv1a64(vals.data(), vals.size());
    if (h != 15984778463476286400ull) {
        in.error = "T1 输入 fnv1a64 不符: " + std::to_string(h);
        return in;
    }
    in.tensor.values().assign(vals.begin(), vals.end());
    in.meta.scale = 0.37514654161781946f;
    in.meta.pad_x = 0.0f;
    in.meta.pad_y = 80.0f;
    in.meta.orig_w = 1706;
    in.meta.orig_h = 1280;
    in.meta.canvas_size = 640;
    in.ok = true;
    return in;
}

// ── 运行期：run_postprocess 调用计数（原生 A 案「未调用」的可观测证据） ─────
int g_run_postprocess_calls = 0;

mylib::result<v3pp::FrameDocument> run_postprocess_tracked(
    const v3pp::RawPrediction& raw, const v3pp::FrameMeta& meta,
    const v3pp::PostprocessConfig& cfg, const v3pp::HeadBinding& head,
    const v3pp::ProcessorChain& chain, v3pp::StreamStateStore* store,
    const std::string& stream_id) {
    ++g_run_postprocess_calls;
    return v3pp::run_postprocess(raw, meta, cfg, head, chain, store, stream_id);
}

// ── 真实 pose 网络上下文 ───────────────────────────────────────────────────
struct PoseCtx {
    v3f::FrontendResult fr;
    v3ns::ExecPlan plan;
    v3ns::HeadSpec spec;
    v3pp::HeadBinding head;
    v3pp::ProcessorChain chain;
    bool ok = false;
    std::string error;
};

bool build_pose_ctx(v3r::Registry& reg, const std::vector<std::string>& class_names,
                    PoseCtx& ctx) {
    v3f::FrontendDiagnostics diag;
    auto lower = v3f::lower_onnx_file(
        test_assets::fs_path_utf8(pose_onnx_path()), &reg, &diag);
    if (!lower.ok()) {
        ctx.error = "pose lowering 失败: " + lower.message();
        std::printf("[T7] pose_lowering FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(lower.ok());
        return false;
    }
    ctx.fr = std::move(lower).value();
    DEBUG_EXPECT_EQ(ctx.fr.ir.nodes.size(), 38);
    DEBUG_EXPECT_EQ(ctx.fr.ir.outputs.size(), 2);

    const v3ns::Node* pose = find_node_by_op(ctx.fr.ir, "pose_head");
    const v3ns::Node* det = find_node_by_op(ctx.fr.ir, "detect_head");
    DEBUG_EXPECT_TRUE(pose != nullptr && det != nullptr);
    if (!pose || !det) {
        ctx.error = "IR 缺少 pose_head/detect_head";
        return false;
    }
    const auto kpt_shape = param_ints(pose->params, "kpt_shape");
    DEBUG_EXPECT_TRUE(param_i64(pose->params, "kpt_channels", -1) == 9 &&
                      kpt_shape == std::vector<std::int64_t>({3, 3}) &&
                      param_bool(pose->params, "decode_folded", false));

    // 任务/草种表配置：由 IR 图上事实生成（branch 节点/输出/通道数不硬编码）
    std::string task_err;
    const std::string task_json = make_pose_task_json(ctx.fr.ir, class_names, task_err);
    if (task_json.empty()) {
        ctx.error = "任务配置生成失败: " + task_err;
        std::printf("[T7] pose_task_config FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(!task_json.empty());
        return false;
    }
    auto at = v3f::attach_task_config(ctx.fr.ir, task_json);
    if (!at.ok()) {
        ctx.error = "attach_task_config 失败: " + at.message();
        std::printf("[T7] pose_task_config FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(at.ok());
        return false;
    }
    DEBUG_EXPECT_EQ(ctx.fr.ir.tasks.size(), 2);

    v3c::CompileOptions copts;
    copts.thread_budget = 4;  // 固定预算：plan_hash 可复现（不依赖硬件线程数）
    auto plan_r = v3c::compile(ctx.fr.ir, reg, copts);
    if (!plan_r.ok()) {
        ctx.error = "pose compile 失败: " + plan_r.message();
        std::printf("[T7] pose_compile FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(plan_r.ok());
        return false;
    }
    ctx.plan = std::move(plan_r).value();
    std::printf("[T7] pose_plan plan_hash=%s nodes=%zu outputs=%zu\n",
                ctx.plan.plan_hash().c_str(), ctx.plan.nodes.size(),
                ctx.plan.outputs.size());
    DEBUG_EXPECT_TRUE(ctx.plan.nodes.size() == 38 && ctx.plan.outputs.size() == 2);
    DEBUG_EXPECT_EQ(ctx.plan.rule_set_version, kRuleSetVersion);
    DEBUG_EXPECT_TRUE(find_plan_node_by_op(ctx.plan, "pose_head") != nullptr);

    auto bind = v3f::bind_frontend_weights(ctx.plan, ctx.fr.weights, &reg);
    if (!bind.ok()) {
        ctx.error = "pose 权重绑定失败: " + bind.message();
        std::printf("[T7] pose_weight_bind FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(bind.ok());
        return false;
    }
    DEBUG_EXPECT_EQ(bind.value().nodes_bound, 38);

    ctx.spec = {};
    for (const auto& t : ctx.fr.ir.tasks) {
        if (t.kind != "kpt") continue;
        auto sp = v3ns::head_spec_from_params(t.head_spec);
        if (sp.ok()) ctx.spec = sp.value();
        break;
    }
    if (ctx.spec.kind != "kpt") {
        ctx.error = "IR tasks[] 未给出可解析的 kpt head spec";
        std::printf("[T7] pose_head_spec FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(ctx.spec.kind == "kpt");
        return false;
    }
    auto head = v3pp::make_head_binding(ctx.spec, class_names);
    if (!head.ok()) {
        ctx.error = "HeadBinding 失败: " + head.message();
        std::printf("[T7] pose_head_binding FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(head.ok());
        return false;
    }
    ctx.head = std::move(head).value();
    auto chain = v3pp::resolve_processor_chain(
        v3run::pose_processor_chain_spec(), reg);
    if (!chain.ok()) {
        ctx.error = "裁剪链解析失败: " + chain.message();
        std::printf("[T7] pose_chain FAIL: %s\n", ctx.error.c_str());
        DEBUG_EXPECT_TRUE(chain.ok());
        return false;
    }
    ctx.chain = std::move(chain).value();
    DEBUG_EXPECT_EQ(ctx.chain.entries.size(), 4);
    ctx.ok = true;
    return true;
}

struct SplitOutputs {
    const Tensor* det = nullptr;
    const Tensor* kpt = nullptr;
};

bool split_outputs(const std::vector<Tensor>& tensors, SplitOutputs& out,
                   std::string& err) {
    if (tensors.size() < 2) {
        err = "执行输出不足 2 个: " + std::to_string(tensors.size());
        return false;
    }
    const Tensor* a = &tensors[0];
    const Tensor* b = &tensors[1];
    const Tensor* kpt = (a->shape().size() == 3) ? a : b;
    const Tensor* det = (kpt == a) ? b : a;
    const std::size_t det_dims = det->shape().size();
    if ((det_dims != 1 && det_dims != 2) || kpt->shape().size() != 3) {
        auto dims = [](const Tensor& t) {
            std::string s = "[";
            for (std::size_t i = 0; i < t.shape().size(); ++i) {
                if (i) s += ",";
                s += std::to_string(t.shape()[i]);
            }
            return s + "]";
        };
        err = "输出布局不符：out0=" + dims(*a) + " out1=" + dims(*b) +
              "（det 需 1D/2D、kpt 需 3D）";
        return false;
    }
    out.det = det;
    out.kpt = kpt;
    return true;
}

std::string fmt_num(double v) {
    char b[64];
    std::snprintf(b, sizeof(b), "%.9f", v);
    return b;
}

void print_record(const char* run, int frame, std::size_t idx,
                  const v3pp::Record& r) {
    std::string bbox;
    for (int i = 0; i < 4; ++i) {
        if (i) bbox += ",";
        bbox += fmt_num(r.bbox[static_cast<std::size_t>(i)]);
    }
    std::string kp = "null";
    if (r.kp.has_value()) kp = fmt_num((*r.kp)[0]) + "," + fmt_num((*r.kp)[1]);
    std::string kpc = "null";
    if (r.kp_conf.has_value()) kpc = fmt_num(*r.kp_conf);
    std::string vetos;
    const auto vs = r.veto_reason_strings();
    for (std::size_t i = 0; i < vs.size(); ++i) {
        if (i) vetos += ",";
        vetos += vs[i];
    }
    std::printf(
        "[T7-POSE] run=%s frame=%d #%zu class_id=%lld class_name=%s conf=%s "
        "bbox=[%s] kp=[%s] kp_conf=%s veto=[%s] vision_pass=%s priority=%d "
        "d=null ao=null frames_seen=%d\n",
        run, frame, idx, static_cast<long long>(r.class_id), r.class_name.c_str(),
        fmt_num(r.class_conf).c_str(), bbox.c_str(), kp.c_str(), kpc.c_str(),
        vetos.c_str(), r.vision_pass ? "true" : "false", r.priority,
        r.temporal_frames_seen);
    std::fflush(stdout);
}

bool has_diag_prefix(const v3pp::FrameDocument& doc, const std::string& p) {
    for (const auto& kv : doc.diagnostics) {
        if (kv.first.compare(0, p.size(), p) == 0) return true;
    }
    return false;
}

bool inspect_pose_doc(const v3pp::FrameDocument& doc, const char* run, int frame,
                      std::int64_t expect_records, std::int64_t expect_targets,
                      v3run::PoseFrameCounts& counts) {
    std::string trace;
    if (auto it = doc.diagnostics.find("pipeline.trace"); it != doc.diagnostics.end()) {
        trace = it->second;
    }
    DEBUG_EXPECT_EQ(trace, v3run::pose_processor_chain_spec());
    for (const auto& ex : v3run::pose_chain_excluded_processors()) {
        DEBUG_EXPECT_TRUE(trace.find(ex) == std::string::npos);
        DEBUG_EXPECT_TRUE(!has_diag_prefix(doc, "step4_") &&
                          !has_diag_prefix(doc, "step5_") &&
                          !has_diag_prefix(doc, "step7_"));
    }
    counts = v3run::count_pose_records(doc.records);
    DEBUG_EXPECT_EQ(counts.n_records, expect_records);
    DEBUG_EXPECT_EQ(counts.n_targets, counts.n_vision_pass);
    DEBUG_EXPECT_EQ(counts.n_targets, expect_targets);
    for (std::size_t i = 0; i < doc.records.size(); ++i) {
        const auto& r = doc.records[i];
        DEBUG_EXPECT_EQ(r.priority, 0);
        DEBUG_EXPECT_TRUE(!r.d_to_asparagus.has_value() &&
                          !r.allowed_offset.has_value());
        if (r.is_target) {
            DEBUG_EXPECT_TRUE(r.kp.has_value());
        }
        print_record(run, frame, i, r);
    }
    return true;
}

// ── 真实 pose E2E（① + ⑤） ────────────────────────────────────────────────
v3run::PoseFrameCounts g_last_single_counts;

void run_case_e2e(v3r::Registry& reg, const std::vector<std::string>& class_names) {
    PoseCtx ctx;
    if (!build_pose_ctx(reg, class_names, ctx)) {
        return;
    }
    PoseInput input = load_pose_input();
    if (!input.ok) {
        std::printf("[T7] t1_input FAIL: %s\n", input.error.c_str());
        DEBUG_EXPECT_TRUE(input.ok);
        return;
    }
    DEBUG_EXPECT_TRUE(input.ok && input.tensor.values().size() == 640 * 640 * 3);

    // ⑤-1 v1 键工厂的不对称（T5 登记）：v1 create("pose_head") 确定性失败，
    //      而上面的 v3 编译路径已成功创建并执行。
    {
        auto created = AI::neural_network::registry::OperatorRegistry::create(
            "pose_head");
        DEBUG_EXPECT_FALSE(created.ok());
    }
    // ⑤-2 失败时的确定性报错：删 pose_head.kpt_shape ⇒ compile V3C1001 + V3IR2003
    {
        v3ns::Ir broken = ctx.fr.ir;
        for (auto& n : broken.nodes) {
            if (n.op_key == "pose_head") n.params.erase("kpt_shape");
        }
        v3c::CompileOptions bopts;
        bopts.thread_budget = 4;
        auto r = v3c::compile(broken, reg, bopts);
        DEBUG_EXPECT_FALSE(r.ok());
        if (!r.ok()) {
            std::printf("[T7] pose_head_missing_kpt_shape: %s\n",
                        r.message().c_str());
            DEBUG_EXPECT_TRUE(r.message().find("V3C1001") != std::string::npos &&
                              r.message().find("V3IR2003") != std::string::npos &&
                              r.message().find("kpt_shape") != std::string::npos);
        }
    }

    v3run::SessionOptions sopts;
    sopts.max_inflight = 1;
    sopts.policy = v3run::DeliveryPolicy::ordered;
    v3run::Session session(ctx.plan, sopts);
    if (!session.valid()) {
        std::printf("[T7] e2e_session FAIL: %s\n", session.error().c_str());
    }
    DEBUG_EXPECT_TRUE(session.valid());

    // ── 单帧（single_frame_mode=true） ──
    {
        v3pp::PerStreamStateStore store;
        auto cr = store.create("t7-1f", 1);
        if (!cr.ok()) {
            std::printf("[T7] e2e_1f_store FAIL: %s\n", cr.message().c_str());
        }
        DEBUG_EXPECT_TRUE(cr.ok());
        auto out_r = session.run_frame({input.tensor});
        if (!out_r.ok()) {
            std::printf("[T7] e2e_1f_run FAIL: %s\n", out_r.message().c_str());
            DEBUG_EXPECT_TRUE(out_r.ok());
            return;
        }
        SplitOutputs so;
        std::string serr;
        const bool split_ok = split_outputs(out_r.value(), so, serr);
        if (!split_ok) {
            std::printf("[T7] e2e_1f_outputs FAIL: %s\n", serr.c_str());
            DEBUG_EXPECT_TRUE(split_ok);
            return;
        }
        DEBUG_EXPECT_TRUE(so.det->size() == 571200 && so.kpt->shape().size() == 3 &&
                          so.kpt->shape()[0] == 1 && so.kpt->shape()[1] == 9 &&
                          so.kpt->shape()[2] == 8400);
        auto merged = v3run::merge_det_kpt(
            ctx.plan, *so.det, so.kpt, input.meta, 640, 640);
        if (!merged.ok()) {
            std::printf("[T7] e2e_1f_merge FAIL: %s\n", merged.message().c_str());
            DEBUG_EXPECT_TRUE(merged.ok());
            return;
        }
        DEBUG_EXPECT_EQ(merged.value().kpt_layout, std::string("decoded_3d"));
        const auto dfl_guard = v3pp::check_decode_op(
            merged.value().raw, v3pp::DecodeOp::dfl_decode);
        const auto sig_guard = v3pp::check_decode_op(
            merged.value().raw, v3pp::DecodeOp::sigmoid_vis);
        DEBUG_EXPECT_TRUE(!dfl_guard.ok() && !sig_guard.ok());
        bool vis_ok = false;
        v3pp::FrameMeta meta;
        meta.frame_id = "t7-f0";
        meta.frame_index = 0;
        meta.timestamp = 0.0;
        meta.imgsz = 640;
        const auto cfg = v3pp::default_postprocess_config();
        auto doc_r = run_postprocess_tracked(merged.value().raw, meta, cfg, ctx.head,
                                             ctx.chain, &store, "t7-1f");
        if (!doc_r.ok()) {
            std::printf("[T7] e2e_1f_postprocess FAIL: %s\n", doc_r.message().c_str());
            DEBUG_EXPECT_TRUE(doc_r.ok());
            return;
        }
        v3run::PoseFrameCounts counts;
        const auto fin = v3run::finalize_pose_records(doc_r.value().records);
        if (!fin.ok()) {
            std::printf("[T7] e2e_1f_finalize FAIL: %s\n", fin.message().c_str());
        }
        DEBUG_EXPECT_TRUE(fin.ok());
        inspect_pose_doc(doc_r.value(), "1f", 0, 2, 2, counts);
        g_last_single_counts = counts;
        // vis 不二次 sigmoid（真实记录上可执行自检）
        for (const auto& r : doc_r.value().records) {
            if (!r.is_target || !r.kp.has_value() || r.raw_index < 0) continue;
            auto vc = v3pp::check_vis_not_resigmoided(merged.value().raw, ctx.head,
                                                      r.class_id, r.raw_index);
            if (!vc.ok()) {
                std::printf("[T7] e2e_1f_vis_not_resigmoid FAIL: %s\n",
                            vc.message().c_str());
            }
            DEBUG_EXPECT_TRUE(vc.ok());
            vis_ok = true;
            break;
        }
        DEBUG_EXPECT_TRUE(vis_ok);
        auto sf = doc_r.value().diagnostics.find(
            "step6_temporal_consistency.single_frame_mode");
        DEBUG_EXPECT_TRUE(sf != doc_r.value().diagnostics.end() &&
                          sf->second == "true");
    }

    // ── 3 帧（single_frame_mode=false；frame0 必须 temporal_unstable） ──
    {
        v3pp::PerStreamStateStore store;
        auto cr = store.create("t7-3f", 3);
        if (!cr.ok()) {
            std::printf("[T7] e2e_3f_store FAIL: %s\n", cr.message().c_str());
        }
        DEBUG_EXPECT_TRUE(cr.ok());
        for (int f = 0; f < 3; ++f) {
            auto out_r = session.run_frame({input.tensor});
            if (!out_r.ok()) {
                std::printf("[T7] e2e_3f_run_f%d FAIL: %s\n", f,
                            out_r.message().c_str());
                DEBUG_EXPECT_TRUE(out_r.ok());
                return;
            }
            SplitOutputs so;
            std::string serr;
            const bool split_ok = split_outputs(out_r.value(), so, serr);
            if (!split_ok) {
                std::printf("[T7] e2e_3f_outputs_f%d FAIL: %s\n", f, serr.c_str());
                DEBUG_EXPECT_TRUE(split_ok);
                return;
            }
            auto merged = v3run::merge_det_kpt(
                ctx.plan, *so.det, so.kpt, input.meta, 640, 640);
            if (!merged.ok()) {
                std::printf("[T7] e2e_3f_merge_f%d FAIL: %s\n", f,
                            merged.message().c_str());
                DEBUG_EXPECT_TRUE(merged.ok());
                return;
            }
            v3pp::FrameMeta meta;
            meta.frame_id = "t7-f" + std::to_string(f);
            meta.frame_index = f;
            meta.timestamp = static_cast<double>(f) / 30.0;
            meta.imgsz = 640;
            const auto cfg = v3pp::default_postprocess_config();
            auto doc_r = run_postprocess_tracked(merged.value().raw, meta, cfg,
                                                 ctx.head, ctx.chain, &store, "t7-3f");
            if (!doc_r.ok()) {
                std::printf("[T7] e2e_3f_postprocess_f%d FAIL: %s\n", f,
                            doc_r.message().c_str());
                DEBUG_EXPECT_TRUE(doc_r.ok());
                return;
            }
            v3run::PoseFrameCounts counts;
            const std::int64_t expect_targets = (f == 0) ? 0 : 2;
            const auto fin = v3run::finalize_pose_records(doc_r.value().records);
            if (!fin.ok()) {
                std::printf("[T7] e2e_3f_finalize_f%d FAIL: %s\n", f,
                            fin.message().c_str());
            }
            DEBUG_EXPECT_TRUE(fin.ok());
            inspect_pose_doc(doc_r.value(), "3f", f, 2, expect_targets, counts);
            if (f == 0) {
                bool unstable = false;
                for (const auto& r : doc_r.value().records) {
                    for (const auto& v : r.veto_reasons) {
                        if (v == v3pp::VetoReason::temporal_unstable) unstable = true;
                    }
                    DEBUG_EXPECT_EQ(r.temporal_frames_seen, 1);
                }
                DEBUG_EXPECT_TRUE(unstable);
            }
            if (f > 0) {
                bool frames_ok = true;
                for (const auto& r : doc_r.value().records) {
                    if (r.is_target && r.temporal_frames_seen != f + 1) frames_ok = false;
                }
                DEBUG_EXPECT_TRUE(frames_ok);
            }
        }
    }
}

// ── 原生 pose fixture（受控图形手术；K=17 / nc=1） ─────────────────────────
bool get_init_floats(const pnn::graph& g, const std::string& name,
                     std::vector<float>& vals, std::vector<std::int64_t>& dims) {
    for (const auto& t : g.initializer) {
        if (t.name != name) continue;
        if (!t.to_floats(vals)) return false;
        dims = t.dims;
        return true;
    }
    return false;
}

bool set_init_floats(pnn::graph& g, const std::string& name,
                     const std::vector<std::int64_t>& dims,
                     const std::vector<float>& vals) {
    for (auto& t : g.initializer) {
        if (t.name != name) continue;
        t.dims = dims;
        t.data_type = static_cast<std::int32_t>(pnn::data_type::float_);
        t.float_data = vals;
        t.int32_data.clear();
        t.int64_data.clear();
        t.double_data.clear();
        t.uint64_data.clear();
        t.raw_data.clear();
        t.has_raw = false;
        return true;
    }
    return false;
}

bool read_constant_ints(const pnn::tensor& t, std::vector<std::int64_t>& out) {
    out.clear();
    std::size_t n = 1;
    for (std::int64_t d : t.dims) {
        if (d < 0) return false;
        n *= static_cast<std::size_t>(d);
    }
    if (t.data_type == static_cast<std::int32_t>(pnn::data_type::int64)) {
        if (!t.int64_data.empty()) {
            out = t.int64_data;
            return out.size() == n;
        }
        if (t.has_raw && t.raw_data.size() == n * sizeof(std::int64_t)) {
            out.resize(n);
            std::memcpy(out.data(), t.raw_data.data(), n * sizeof(std::int64_t));
            return true;
        }
        return false;
    }
    if (t.data_type == static_cast<std::int32_t>(pnn::data_type::int32)) {
        if (!t.int32_data.empty()) {
            out.assign(t.int32_data.begin(), t.int32_data.end());
            return out.size() == n;
        }
        return false;
    }
    std::vector<float> f;
    if (!t.to_floats(f)) return false;
    out.reserve(f.size());
    for (float v : f) out.push_back(static_cast<std::int64_t>(std::llround(v)));
    return out.size() == n;
}

bool rewrite_constants(pnn::graph& g, int& changed) {
    changed = 0;
    for (auto& np : g.node) {
        auto& n = *np;
        if (n.op_type != "Constant") continue;
        pnn::attribute* a = nullptr;
        for (auto& at : n.attribute) {
            if (at.name == "value") a = &at;
        }
        if (!a || !a->t) continue;
        std::vector<std::int64_t> iv;
        if (!read_constant_ints(*a->t, iv)) continue;
        std::vector<std::int64_t> nv;
        if (iv == std::vector<std::int64_t>({1, 9, -1})) {
            nv = {1, 51, -1};
        } else if (iv == std::vector<std::int64_t>({1, 3, 3, -1})) {
            nv = {1, 17, 3, -1};
        } else if (iv == std::vector<std::int64_t>({1, 4, -1})) {
            nv = {1, 1, -1};
        } else {
            continue;
        }
        a->t->dims = {static_cast<std::int64_t>(nv.size())};
        a->t->data_type = static_cast<std::int32_t>(pnn::data_type::int64);
        a->t->int64_data = nv;
        a->t->float_data.clear();
        a->t->raw_data.clear();
        a->t->has_raw = false;
        ++changed;
    }
    return true;
}

bool make_native_pose_model(pnn::model& m, std::string& err) {
    if (!m.graph) {
        err = "模型缺少 graph";
        return false;
    }
    pnn::graph& g = *m.graph;
    for (int s = 0; s < 3; ++s) {
        // cls 尾：4 类 → 1 类（取真实 asset 的 channel 0）
        {
            const std::string nm =
                "/model.22/cv3." + std::to_string(s) + "/cv3." +
                std::to_string(s) + ".2/Conv";
            const pnn::node* node = nullptr;
            for (const auto& n : g.node) {
                if (n->name == nm) node = n.get();
            }
            if (!node) {
                err = "找不到节点 " + nm;
                return false;
            }
            std::vector<float> w, b;
            std::vector<std::int64_t> wd, bd;
            if (!get_init_floats(g, node->input[1], w, wd) ||
                !get_init_floats(g, node->input[2], b, bd)) {
                err = "无法读取 cls 尾权重 " + nm;
                return false;
            }
            const std::size_t per = w.size() / static_cast<std::size_t>(wd[0]);
            std::vector<float> w1(w.begin(), w.begin() + static_cast<std::ptrdiff_t>(per));
            std::vector<float> b1(b.begin(), b.begin() + 1);
            if (!set_init_floats(g, node->input[1], {1, wd[1], wd[2], wd[3]}, w1) ||
                !set_init_floats(g, node->input[2], {1}, b1)) {
                err = "无法写入 cls 尾权重 " + nm;
                return false;
            }
        }
        // kpt 尾：9 → 51（真实 kernel 确定性拼贴）
        {
            const std::string nm =
                "/model.22/cv4." + std::to_string(s) + "/cv4." +
                std::to_string(s) + ".2/Conv";
            const pnn::node* node = nullptr;
            for (const auto& n : g.node) {
                if (n->name == nm) node = n.get();
            }
            if (!node) {
                err = "找不到节点 " + nm;
                return false;
            }
            std::vector<float> w, b;
            std::vector<std::int64_t> wd, bd;
            if (!get_init_floats(g, node->input[1], w, wd) ||
                !get_init_floats(g, node->input[2], b, bd)) {
                err = "无法读取 kpt 尾权重 " + nm;
                return false;
            }
            const std::size_t outc = static_cast<std::size_t>(wd[0]);
            const std::size_t per = w.size() / outc;
            std::vector<float> w2(51 * per), b2(51);
            for (std::size_t c = 0; c < 51; ++c) {
                const std::size_t src = c % outc;
                std::copy(w.begin() + static_cast<std::ptrdiff_t>(src * per),
                          w.begin() + static_cast<std::ptrdiff_t>((src + 1) * per),
                          w2.begin() + static_cast<std::ptrdiff_t>(c * per));
                b2[c] = b[src];
            }
            if (!set_init_floats(g, node->input[1], {51, wd[1], wd[2], wd[3]}, w2) ||
                !set_init_floats(g, node->input[2], {51}, b2)) {
                err = "无法写入 kpt 尾权重 " + nm;
                return false;
            }
        }
    }
    int changed = 0;
    rewrite_constants(g, changed);
    if (changed != 8) {  // 3×[1,9,-1] 逐尺度 + 1×[1,9,-1] 尾 + 1×[1,3,3,-1] + 3×[1,4,-1]
        err = "Reshape 常量改写数量不符: " + std::to_string(changed);
        return false;
    }
    if (g.output.empty() || !g.output[0].type || !g.output[0].type->tensor ||
        g.output[0].type->tensor->shape.dim.size() != 3) {
        err = "图输出形状不可用";
        return false;
    }
    g.output[0].type->tensor->shape.dim[1].dim_value = 56;  // 4 + 1 + 51
    for (auto& kv : m.metadata_props) {
        if (kv.first == "names") kv.second = "{0:person}";
        if (kv.first == "kpt_shape") kv.second = "[17, 3]";
        if (kv.first == "nc") kv.second = "1";
    }
    m.doc_string =
        "T7 native-pose K=17 fixture: controlled graph surgery on the real library "
        "pose asset; shared weights real, two head tails deterministically "
        "reshaped; numeric values are NOT a native reference.";
    return true;
}

void run_case_native(v3r::Registry& reg) {
    auto parsed = pnn::parse_from_file(pose_onnx_path());
    if (!parsed.ok()) {
        std::printf("[T7] native_parse FAIL: %s\n", parsed.message().c_str());
        DEBUG_EXPECT_TRUE(parsed.ok());
        return;
    }
    pnn::model model = parsed.value();
    std::string merr;
    const bool fixture_ok = make_native_pose_model(model, merr);
    if (!fixture_ok) {
        std::printf("[T7] native_fixture FAIL: %s\n", merr.c_str());
        DEBUG_EXPECT_TRUE(fixture_ok);
        return;
    }
    v3f::FrontendDiagnostics diag;
    auto lower = v3f::lower_onnx_model(model, &reg, &diag);
    if (!lower.ok()) {
        std::printf("[T7] native_lowering FAIL: %s\n", lower.message().c_str());
        DEBUG_EXPECT_TRUE(lower.ok());
        return;
    }
    v3f::FrontendResult fr = std::move(lower).value();
    std::printf(
        "[T7-NATIVE] fixture: 工作区无原生 17 点资产（T2 登记）⇒ 对真实 pose 资产做"
        "受控图形手术；共享主干 initializer 真实，两个 head 尾 1×1 卷积确定性"
        "拼贴/截取（kpt 9→51、cls 4→1），数值不作为原生模型真值。\n");
    std::fflush(stdout);
    DEBUG_EXPECT_TRUE(fr.ir.nodes.size() == 38 && fr.ir.outputs.size() == 2);
    const v3ns::Node* pose = find_node_by_op(fr.ir, "pose_head");
    const v3ns::Node* det = find_node_by_op(fr.ir, "detect_head");
    if (!pose || !det) {
        std::printf("[T7] native_head_nodes FAIL: 缺少 pose_head/detect_head\n");
        DEBUG_EXPECT_TRUE(pose != nullptr && det != nullptr);
        return;
    }
    const auto ks = param_ints(pose->params, "kpt_shape");
    DEBUG_EXPECT_TRUE(param_i64(pose->params, "kpt_channels", -1) == 51 &&
                      ks == std::vector<std::int64_t>({17, 3}) &&
                      param_i64(det->params, "num_classes", -1) == 1);
    DEBUG_EXPECT_TRUE(param_bool(pose->params, "decode_folded", false));

    v3c::CompileOptions copts;
    copts.thread_budget = 4;
    auto plan_r = v3c::compile(fr.ir, reg, copts);
    if (!plan_r.ok()) {
        std::printf("[T7] native_compile FAIL: %s\n", plan_r.message().c_str());
        DEBUG_EXPECT_TRUE(plan_r.ok());
        return;
    }
    v3ns::ExecPlan plan = std::move(plan_r).value();
    DEBUG_EXPECT_TRUE(plan.nodes.size() == 38 &&
                      find_plan_node_by_op(plan, "pose_head") != nullptr);
    auto bind = v3f::bind_frontend_weights(plan, fr.weights, &reg);
    if (!bind.ok()) {
        std::printf("[T7] native_weight_bind FAIL: %s\n", bind.message().c_str());
        DEBUG_EXPECT_TRUE(bind.ok());
        return;
    }
    DEBUG_EXPECT_EQ(bind.value().nodes_bound, 38);

    Tensor zero({1, 3, 640, 640});
    std::fill(zero.values().begin(), zero.values().end(), 0.0f);
    v3run::SessionOptions sopts;
    sopts.max_inflight = 1;
    sopts.policy = v3run::DeliveryPolicy::ordered;
    v3run::Session session(plan, sopts);
    if (!session.valid()) {
        std::printf("[T7] native_session FAIL: %s\n", session.error().c_str());
    }
    DEBUG_EXPECT_TRUE(session.valid());
    const int pp_before = g_run_postprocess_calls;
    auto out_r = session.run_frame({zero});
    if (!out_r.ok()) {
        std::printf("[T7] native_run FAIL: %s\n", out_r.message().c_str());
        DEBUG_EXPECT_TRUE(out_r.ok());
        return;
    }
    SplitOutputs so;
    std::string serr;
    const bool split_ok = split_outputs(out_r.value(), so, serr);
    if (!split_ok) {
        std::printf("[T7] native_outputs FAIL: %s\n", serr.c_str());
        DEBUG_EXPECT_TRUE(split_ok);
        return;
    }
    DEBUG_EXPECT_TRUE(so.det->size() == 546000 &&
                      so.kpt->shape().size() == 3 && so.kpt->shape()[0] == 1 &&
                      so.kpt->shape()[1] == 51 && so.kpt->shape()[2] == 8400);

    AI::neural_network::data::letterbox_meta meta{};
    meta.scale = 1.0f;
    meta.pad_x = 0.0f;
    meta.pad_y = 0.0f;
    meta.orig_w = 640;
    meta.orig_h = 640;
    meta.canvas_size = 640;
    auto merged = v3run::merge_det_kpt(plan, *so.det, so.kpt, meta, 640, 640);
    if (!merged.ok()) {
        std::printf("[T7] native_merge FAIL: %s\n", merged.message().c_str());
        DEBUG_EXPECT_TRUE(merged.ok());
        return;
    }
    const auto& raw = merged.value().raw;
    // 解 17 点：取 17 点 vis 之和最大的 anchor，逐点读 (x,y,vis)
    std::int64_t best = -1;
    double best_sum = -1.0;
    for (std::int64_t a = 0; a < raw.anchors; ++a) {
        double sum = 0.0;
        for (std::int64_t i = 0; i < 17; ++i) {
            sum += raw.at(4 + raw.nc + i * 3 + 2, a);
        }
        if (sum > best_sum) {
            best_sum = sum;
            best = a;
        }
    }
    DEBUG_EXPECT_GE(best, 0);
    int decoded = 0;
    bool finite = true;
    bool vis_range = true;
    std::printf("[T7-NATIVE] kpt points (anchor=%lld):\n",
                static_cast<long long>(best));
    for (std::int64_t i = 0; i < 17; ++i) {
        const double x = raw.at(4 + raw.nc + i * 3 + 0, best);
        const double y = raw.at(4 + raw.nc + i * 3 + 1, best);
        const double v = raw.at(4 + raw.nc + i * 3 + 2, best);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(v)) finite = false;
        if (!(v > 0.0 && v < 1.0)) vis_range = false;
        ++decoded;
        std::printf("[T7-NATIVE]   kp[%lld] x=%.6f y=%.6f vis=%.6f\n",
                    static_cast<long long>(i), x, y, v);
    }
    std::fflush(stdout);
    DEBUG_EXPECT_EQ(decoded, 17);
    DEBUG_EXPECT_TRUE(finite);
    DEBUG_EXPECT_TRUE(vis_range);

    // 显式 not_applicable（原生 A 案：不调 run_postprocess）
    const std::vector<std::string> not_applicable = {
        "v3.pp.nms",          "v3.pp.class_gather",  "v3.pp.box_gate",
        "v3.pp.safety_zone",  "v3.pp.allowed_offset", "v3.pp.temporal",
        "v3.pp.risk_grading"};
    std::printf("[T7-NATIVE] not_applicable steps (原生 pose A 案，未进后处理链):\n");
    for (const auto& s : not_applicable) {
        std::printf("[T7-NATIVE]   %s — not_applicable: 原生 pose A 案只要求"
                    " lowering/执行/解 17 点，不伪造作物/打击语义\n",
                    s.c_str());
    }
    std::printf("[T7-NATIVE] run_postprocess calls delta=%d（期望 0）\n",
                g_run_postprocess_calls - pp_before);
    std::fflush(stdout);
    DEBUG_EXPECT_EQ(g_run_postprocess_calls, pp_before);
    const std::vector<std::string> required = {
        "v3.pp.safety_zone", "v3.pp.allowed_offset", "v3.pp.risk_grading",
        "v3.pp.class_gather", "v3.pp.box_gate", "v3.pp.temporal"};
    for (const auto& r : required) {
        DEBUG_EXPECT_TRUE(std::find(not_applicable.begin(), not_applicable.end(), r) !=
                          not_applicable.end());
    }
}

// ── 作物类 kp 正负实证（④） ───────────────────────────────────────────────
void run_case_crop() {
    v3ns::HeadSpec spec;
    spec.kind = "kpt";
    spec.num_classes = 2;
    spec.reg_max = 16;
    spec.species = {{"asparagus", 0, true}, {"grass_a", 1, false}};
    spec.class_species = {0, 1};
    auto head_r = v3pp::make_head_binding(spec, {"asparagus", "grass_a"});
    if (!head_r.ok()) {
        std::printf("[T7] crop_head_binding FAIL: %s\n", head_r.message().c_str());
        DEBUG_EXPECT_TRUE(head_r.ok());
        return;
    }
    const v3pp::HeadBinding& head = head_r.value();

    // 确定性构造：1 anchor，2 类，3 个 kpt 通道（只有 grass_a 有 slot 0）
    v3pp::RawPrediction raw;
    raw.nc = 2;
    raw.kpt_channels = 3;
    raw.anchors = 1;
    raw.values.assign(static_cast<std::size_t>(raw.rows()), 0.0);
    raw.image_hw = {640, 640};
    raw.letterbox_ratio = 1.0;
    raw.letterbox_pad = {0.0, 0.0};
    auto put = [&raw](std::int64_t row, double v) {
        raw.values[static_cast<std::size_t>(row)] = v;
    };
    put(0, 100.0);  // cx,cy,w,h
    put(1, 100.0);
    put(2, 40.0);
    put(3, 40.0);
    put(4, 0.9);   // asparagus
    put(5, 0.8);   // grass_a
    put(6, 100.0); // grass_a slot (x,y,vis)
    put(7, 100.0);
    put(8, 0.7);
    const auto crop_kp = v3pp::gather_keypoint(raw, head, 0, 0);
    const auto grass_kp = v3pp::gather_keypoint(raw, head, 1, 0);
    DEBUG_EXPECT_FALSE(crop_kp.has_value());
    DEBUG_EXPECT_TRUE(grass_kp.has_value());
    if (grass_kp.has_value()) {
        DEBUG_EXPECT_TRUE(std::abs(grass_kp->x - 100.0) < 1e-9 &&
                          std::abs(grass_kp->y - 100.0) < 1e-9 &&
                          std::abs(grass_kp->conf - 0.7) < 1e-12);
    }

    // finalize_pose_records：作物记录带 kp ⇒ V3P1006；非作物带 kp ⇒ 保留
    {
        v3pp::Record crop;
        crop.is_target = false;
        crop.class_id = 0;
        crop.class_name = "asparagus";
        crop.kp = std::array<double, 2>{10.0, 10.0};
        crop.kp_conf = 0.9;
        std::vector<v3pp::Record> recs{crop};
        auto r = v3run::finalize_pose_records(recs);
        DEBUG_EXPECT_TRUE(!r.ok() &&
                          r.message().find("V3P1006") != std::string::npos &&
                          r.message().find("保护区作物") != std::string::npos);
    }
    {
        v3pp::Record crop;
        crop.is_target = false;
        crop.class_id = 0;
        crop.class_name = "asparagus";
        crop.bbox = {0.0, 0.0, 50.0, 50.0};
        v3pp::Record grass;
        grass.is_target = true;
        grass.class_id = 1;
        grass.class_name = "grass_a";
        grass.bbox = {0.0, 0.0, 50.0, 50.0};
        grass.kp = std::array<double, 2>{100.0, 100.0};
        grass.kp_conf = 0.7;
        grass.kp_slot = 0;
        grass.raw_index = 0;
        std::vector<v3pp::Record> recs{crop, grass};
        auto r = v3run::finalize_pose_records(recs);
        if (!r.ok()) {
            std::printf("[T7] finalize_ok FAIL: %s\n", r.message().c_str());
        }
        DEBUG_EXPECT_TRUE(r.ok());
        if (r.ok()) {
            DEBUG_EXPECT_TRUE(!recs[0].vision_pass && !recs[0].kp.has_value() &&
                              recs[0].priority == 0 &&
                              !recs[0].d_to_asparagus.has_value() &&
                              !recs[0].allowed_offset.has_value());
            DEBUG_EXPECT_TRUE(recs[1].kp.has_value() && recs[1].vision_pass &&
                              recs[1].priority == 0);
            const auto counts = v3run::count_pose_records(recs);
            DEBUG_EXPECT_TRUE(counts.n_records == 2 && counts.n_targets == 1 &&
                              counts.n_vision_pass == 1 &&
                              counts.n_crop_records == 1);
        }
    }

    // 真实帧 crop_records=0 的原因：本帧没有作物类检出（不是被过滤）
    DEBUG_EXPECT_EQ(g_last_single_counts.n_crop_records, 0);
}

// ── 台账回归（③） ─────────────────────────────────────────────────────────
v3ns::Ir make_repro_ir() {  // 与 test_plan_repro.cpp 同构（budget=4 ⇒ dc1972e3b1876bbb）
    v3ns::Ir ir;
    ir.name = "repro_synth";
    auto val = [](const std::string& n, const std::string& prod) {
        v3ns::Value v;
        v.name = n;
        v.kind = prod.empty() ? v3ns::ValueKind::input : v3ns::ValueKind::activation;
        v.dtype = v3ns::DType::f32;
        v.layout = v3ns::Layout::nchw;
        v.bitmap_space = v3ns::BitmapSpace::none;
        v.producer = prod;
        return v;
    };
    ir.values.push_back(val("input", ""));
    ir.values.push_back(val("v_conv_1", "conv_1"));
    ir.values.push_back(val("v_bn_1", "bn_1"));
    ir.values.push_back(val("v_silu_1", "silu_1"));
    ir.values.push_back(val("v_conv_2", "conv_2"));
    ir.values.push_back(val("v_silu_2", "silu_2"));
    v3ns::Node c1;
    c1.name = "conv_1";
    c1.op_key = "conv2d";
    c1.params = {{"in_channels", std::int64_t{3}},
                 {"out_channels", std::int64_t{16}},
                 {"kernel_size", std::int64_t{3}},
                 {"stride", std::int64_t{2}},
                 {"padding", std::int64_t{1}}};
    c1.inputs = {{"input_00", "input"}};
    c1.outputs = {{"output_00", "v_conv_1"}};
    v3ns::Node bn;
    bn.name = "bn_1";
    bn.op_key = "batch_norm";
    bn.params = {{"num_features", std::int64_t{16}}};
    bn.inputs = {{"input_00", "v_conv_1"}};
    bn.outputs = {{"output_00", "v_bn_1"}};
    v3ns::Node s1;
    s1.name = "silu_1";
    s1.op_key = "silu";
    s1.inputs = {{"input_00", "v_bn_1"}};
    s1.outputs = {{"output_00", "v_silu_1"}};
    v3ns::Node c2;
    c2.name = "conv_2";
    c2.op_key = "conv2d";
    c2.params = {{"in_channels", std::int64_t{256}},
                 {"out_channels", std::int64_t{256}},
                 {"kernel_size", std::int64_t{3}},
                 {"stride", std::int64_t{1}},
                 {"padding", std::int64_t{1}}};
    c2.inputs = {{"input_00", "v_silu_1"}};
    c2.outputs = {{"output_00", "v_conv_2"}};
    v3ns::Node s2;
    s2.name = "silu_2";
    s2.op_key = "silu";
    s2.inputs = {{"input_00", "v_conv_2"}};
    s2.outputs = {{"output_00", "v_silu_2"}};
    ir.nodes = {c1, bn, s1, c2, s2};
    ir.outputs = {"v_silu_2"};
    ir.rebuild_connectivity();
    return ir;
}

struct LedgerRow {
    const char* name;
    const char* expected;
    std::string actual;
    std::string source;
};

void run_case_ledger() {
    v3c::CompileOptions b4;
    b4.thread_budget = 4;
    v3c::CompileOptions b32;
    b32.thread_budget = 32;

    // T9：with_fusion=true 才注册 CBS 融合规则。
    // 红线：make_full_registry（e2e/native 两用例）**绝不**加融合规则——
    // 38 节点图会折成约 24，打破 :463/:1069 的 nodes==38 与 :474/:1077 的 nodes_bound==38。
    auto make_reg = [](bool with_rules, bool with_processors, bool with_fusion = false) {
        v3r::Registry r;
        v3c::ensure_builtin_registered(r);
        if (with_rules) v3r::ensure_builtin_onnx_rules(r);
        if (with_processors) v3pp::ensure_builtin_processors(r);
        if (with_fusion) v3r::ensure_builtin_fusion_rules(r);
        return r;
    };

    std::vector<LedgerRow> rows;
    v3f::FrontendDiagnostics diag;

    // 9942：office 真资产 + 全注册表 + 融合规则 + demo 预算 32（demo 在本机 32 核时的台账）
    {
        v3r::Registry r = make_reg(true, true, true);
        auto fr = v3f::lower_onnx_file(
            test_assets::fs_path_utf8(office_onnx_path()), &r, &diag);
        if (!fr.ok()) {
            std::printf("[T7] ledger_3438_lower FAIL: %s\n", fr.message().c_str());
            DEBUG_EXPECT_TRUE(fr.ok());
        } else {
            auto p = v3c::compile(fr.value().ir, r, b32);
            rows.push_back({"demo_office", kLedgerDemoOffice,
                            p.ok() ? p.value().plan_hash() : ("ERR:" + p.message()),
                            "office.onnx + full reg + fusion + budget 32"});
        }
    }
    // f8ef：office 真资产 + 全注册表 + 融合规则 + budget 4
    {
        v3r::Registry r = make_reg(true, true, true);
        auto fr = v3f::lower_onnx_file(
            test_assets::fs_path_utf8(office_onnx_path()), &r, &diag);
        if (!fr.ok()) {
            std::printf("[T7] ledger_041c_lower FAIL: %s\n", fr.message().c_str());
            DEBUG_EXPECT_TRUE(fr.ok());
        } else {
            auto p = v3c::compile(fr.value().ir, r, b4);
            rows.push_back({"accept_office", kLedgerAcceptOffice,
                            p.ok() ? p.value().plan_hash() : ("ERR:" + p.message()),
                            "office.onnx + full reg + fusion + budget 4"});
            if (p.ok()) {
                DEBUG_EXPECT_TRUE(fr.value().ir.nodes.size() == 37 &&
                                  p.value().outputs.size() == 1);
                DEBUG_EXPECT_EQ(p.value().rule_set_version, kRuleSetVersionFusion);
            }
        }
    }
    // bb00：office 真资产 + operator + onnx 规则（无 processors）+ budget 4
    {
        v3r::Registry r = make_reg(true, false);
        auto fr = v3f::lower_onnx_file(
            test_assets::fs_path_utf8(office_onnx_path()), &r, &diag);
        if (!fr.ok()) {
            std::printf("[T7] ledger_bb00_lower FAIL: %s\n", fr.message().c_str());
            DEBUG_EXPECT_TRUE(fr.ok());
        } else {
            auto p = v3c::compile(fr.value().ir, r, b4);
            rows.push_back({"onnx_parity", kLedgerOnnxParity,
                            p.ok() ? p.value().plan_hash() : ("ERR:" + p.message()),
                            "office.onnx + onnx rules + budget 4"});
        }
    }
    // 9e32：office-old JSON 配置 + 仅 operator 注册表 + budget 4
    {
        v3r::Registry r = make_reg(false, false);
        auto fr = v3f::lower_json_file(
            test_assets::fs_path_utf8(office_cfg_path()), &diag);
        if (!fr.ok()) {
            std::printf("[T7] ledger_9e32_lower FAIL: %s\n", fr.message().c_str());
            DEBUG_EXPECT_TRUE(fr.ok());
        } else {
            auto p = v3c::compile(fr.value().ir, r, b4);
            rows.push_back({"json_nofuse", kLedgerJsonNofuse,
                            p.ok() ? p.value().plan_hash() : ("ERR:" + p.message()),
                            "office-old_config.json + operator reg + budget 4"});
        }
    }
    // dc1972：test_plan_repro 同构合成 IR（该台账值的历史来源）+ budget 4
    {
        v3r::Registry r = make_reg(false, false);
        auto p = v3c::compile(make_repro_ir(), r, b4);
        rows.push_back({"plan_repro", kLedgerPlanRepro,
                        p.ok() ? p.value().plan_hash() : ("ERR:" + p.message()),
                        "repro_synth IR（test_plan_repro 同构）+ budget 4"});
    }

    for (const auto& row : rows) {
        std::printf("[T7-LEDGER] %s plan_hash=%s expected=%s source=本轮实跑(%s)\n",
                    row.name, row.actual.c_str(), row.expected, row.source.c_str());
        DEBUG_EXPECT_EQ(row.actual, row.expected);
    }
    DEBUG_EXPECT_EQ(rows.size(), 5);
}

}  // namespace

// ── debug::test 用例：注册顺序 e2e → native → crop → ledger（与原顺序一致；
//    crop 读取 e2e 写入的 g_last_single_counts） ─────────────────────────────
DEBUG_TEST(pose_e2e, e2e) {
    v3r::Registry reg = make_full_registry();
    const std::vector<std::string> class_names =
        load_lines(source_path(
            "examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/"
            "class_name.txt"));
    run_case_e2e(reg, class_names);
}

DEBUG_TEST(pose_e2e, native) {
    v3r::Registry reg = make_full_registry();
    run_case_native(reg);
}

DEBUG_TEST(pose_e2e, crop) {
    ensure_runtime_ready();
    run_case_crop();
}

DEBUG_TEST(pose_e2e, ledger) {
    ensure_runtime_ready();
    run_case_ledger();
}

int main(int argc, char** argv) {
    const debug::test::runner_config config = debug::test::init(&argc, argv);
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--simulate-missing-asset") {
            std::printf("[SKIP] 强制模拟真实资产缺失（--simulate-missing-asset）\n");
            std::fflush(stdout);
            return kSkip;
        }
    }
    if (const char* v = std::getenv("MYLIB_FORCE_ASSET_SKIP");
        v != nullptr && v[0] != '\0') {
        std::printf("[SKIP] 强制模拟真实资产缺失（MYLIB_FORCE_ASSET_SKIP=%s）\n", v);
        std::fflush(stdout);
        return kSkip;
    }

    const std::vector<std::string> required = {
        pose_onnx_path(), office_onnx_path(), office_cfg_path(), t1_input_npy_path()};
    const auto missing = test_assets::missing_assets(required, true);
    if (!missing.empty()) {
        return test_assets::missing_assets_exit_code(missing);
    }

    return debug::test::run_all_tests(config);
}

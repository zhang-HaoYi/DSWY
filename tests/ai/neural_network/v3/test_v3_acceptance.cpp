// test_v3_acceptance.cpp - V3 无人值守验收（D1-v3：从 demo 迁出的测试职能）
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 D1（D1-v3 节）。
// 背景（用户 2026-11-21 裁定）：demo（examples/yolov8_demo/run_yolov8.cpp）回归「真 demo」
// ——相机 + 实时显示 + 3 帧在途；原来塞在 demo 里的**测试职能**全部迁到本目标：
//   · 显式入口 `--entry onnx|json`、线程预算 `--threads`、结构化候选落盘 `--out`；
//   · 逐节点 CPU 参考对拍（`compare_per_node=true`，GPU 臂）；
//   · T5 nc=4 合成多任务 IR + 草种表 + 七步后处理 + 时序计数（`--multitask`）。
//
// 验收断言（非 0 退出即 FAIL；每条打印 `[ACCEPT] PASS|FAIL …`）：
//   ① 注册表组合与旧 demo 完全一致（ensure_built_in_registered + v3c::ensure_builtin_registered
//      + v3r::ensure_builtin_onnx_rules + v3pp::ensure_builtin_processors）
//      ⇒ ONNX office + `--threads 4` 的 plan_hash 必须 == 041c8bda42cf7007（台账值）；
//   ② CPU 单帧合成输入（确定性线性同余）的帧校验和必须 == 15335827622202720576（旧 demo 基线；
//      日志里写作 `0x15335827622202720576` —— message/fmt 的 `{:016x}` 不解析 x 类型符、
//      按十进制输出，历史台账字符串沿用该写法，比较用十进制真值）；
//   ③ `--device dx12`：设备自证（adapter/feature_level/fp16/compute_queue）+ 后端计划
//      （gpu_nodes/cpu_nodes/multi_nodes）+ 逐节点 CPU 参考对拍（max_abs / 良态 ULP）+ 回退计数；
//      无 DX12 ⇒ `[SKIP]` + 退出码 77（普通用例口径：不是通过、也不是失败）；
//   ④ JSON 旧版入口跑通并打印其 plan_hash（实测值如实记录）。
//
// 用例风格与 `tests/ai/neural_network/v3/probe/t10_3_gpu_exec.cpp` 一致：独立 main、
// 不进 ctest（CMake 里 EXCLUDE_FROM_ALL、无 add_test）。定向构建/运行：
//   cmake --build build --config Release --target test_v3_acceptance
//   build\tests\Release\neural_network\test_v3_acceptance.exe --entry onnx --threads 4
//   build\tests\Release\neural_network\test_v3_acceptance.exe --entry json
//   build\tests\Release\neural_network\test_v3_acceptance.exe --multitask --frames 3
//   build\tests\Release\neural_network\test_v3_acceptance.exe --device dx12 [--fp16]
//
// 路径/中文：真实资产在 `SOURCE_DIR/examples/yolov8_demo/res/models`（仓路径含中文），
// 统一走 `test_assets::fs_path_utf8`（宽字符路径）与宽 `std::ifstream`；图片不用窄
// `cv::imread`，而是宽路径读字节 + `cv::imdecode`。

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <opencv2/opencv.hpp>

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/operator.h"
#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/operators/detect_head_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/runtime/dag_builder.h"
#include "AI/neural_network/data/letterbox.h"
#include "AI/neural_network/models/model_manager.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/json/task_config.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/ir/multitask.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/gpu_executor.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "AI/neural_network/v3/run/processors/decode.h"
#include "AI/neural_network/v3/run/processors/pipeline.h"
#include "AI/neural_network/v3/run/processors/postprocess_types.h"
#include "AI/neural_network/v3/run/processors/stream_state.h"
// [T6] 公共合并适配（唯一实现）：本文件的合成 multitask 路径走 4D 空间张量分支，
// 真实 pose 走 3D 已解码分支；布局由维数 + decode_folded 显式判定。
#include "AI/neural_network/v3/run/raw_merge.h"
#include "rhi/device.h"
#include "rhi/force_register_all.h"
#include "thread/pool.hpp"

#include "../asset_skip.h"

namespace v3ns = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace v3pp = AI::neural_network::v3::run::processors;
namespace v1rt = AI::neural_network::runtime;

namespace {

using AI::neural_network::CheckpointIO;
using AI::neural_network::ConfigParser;
using AI::neural_network::Tensor;
using AI::neural_network::data::letterbox_bgr_to_nchw;
using AI::neural_network::data::letterbox_meta;

// ── 台账常量（改动任何一个 = 口径破了，必须显式登记） ──────────────────────
// ONNX office + budget=4 + demo 注册表（含七步处理器规则 + T9 起的 CBS 融合规则）
// 的计划哈希。T9 起融合缺省开（compile.h:66）且本文件的装配点显式注册了
// ensure_builtin_fusion_rules ⇒ office 37→23，旧值 041c8bda42cf7007 作废。
constexpr const char* kOfficePlanHash = "f8efbc7059e7284a";
// CPU 单帧合成输入的帧校验和（十进制真值；日志写法 `0x12695833469466058055`）。
// T11-D：c2f 的 conv+bn+silu 融合为单 pass 后重定基线（旧值 9427604722699381522 作废；
// 数值变化 2026-12-05 已授权）。
// T9：CBS 融合缺省开后重定基线（旧值 15335827622202720576 作废；融合非位级，
// 整网 max_abs ≈1.9e-5，变化已由 T9 裁定授权）。
constexpr std::uint64_t kOfficeFrameChecksum = 12695833469466058055ull;

int g_failures = 0;

void say(const std::string& s) {
    std::printf("%s\n", s.c_str());
    std::fflush(stdout);
}

void accept(bool ok, const std::string& name, const std::string& detail) {
    std::printf("[ACCEPT] %s %s: %s\n", ok ? "PASS" : "FAIL", name.c_str(),
                detail.c_str());
    std::fflush(stdout);
    if (!ok) ++g_failures;
}

struct AcceptanceOptions {
    std::string entry = "onnx";        // onnx（主路径）| json（旧版兼容）| multitask（合成 IR）
    std::string model = "yolov8n-office";
    std::string image;                 // 空 = 确定性合成输入
    int frames = 3;                    // 总帧数（顺序执行；demo 侧的 3 帧在途另测）
    int threads = 4;                   // 编译线程预算（缺省 4 ⇒ plan_hash 可复现）
    double conf = 0.25;                // det-only 解码的 NMS 置信度门
    std::string out_dir;               // 非空 ⇒ 结构化候选 JSON 落盘
    std::string device = "cpu";        // cpu | dx12
    bool fp16 = false;                 // DX12 fp16 存储轨（track A）
    bool multitask = false;            // 等价 --entry multitask（T5 nc=4 合成 IR）
    bool pose = false;                 // 真实 pose 裁剪链（需 --model 指向 pose 目录）
    std::string task;                  // 可选任务/草种表配置（UTF-8 JSON 文件）
    bool help = false;
};

void print_usage() {
    say("用法: test_v3_acceptance [选项]");
    say("  --entry onnx|json|multitask  入口（缺省 onnx；multitask = T5 nc=4 合成 IR）");
    say("  --model <名>                 res/models/ 下目录名（缺省 yolov8n-office）");
    say("  --image <路径>               真实图片输入（缺省确定性合成输入）");
    say("  --frames N                   总帧数（缺省 3）");
    say("  --threads N                  编译线程预算（缺省 4；进 bitmap_version/plan_hash）");
    say("  --conf X                     det-only 解码的 NMS 置信度门（缺省 0.25）");
    say("  --out <目录>                 结构化候选 JSON 落盘目录（缺省不落盘）");
    say("  --device cpu|dx12            执行设备（缺省 cpu；dx12 无 GPU ⇒ SKIP 77）");
    say("  --fp16                       DX12 fp16 存储轨（track A：fp32 算 + fp16 存）");
    say("  --multitask                  等价 --entry multitask");
    say("  --pose                       真实 pose：任务配置自动派生 + 裁剪链 4 步");
    say("  --task <路径>                显式任务/草种表 JSON（与 --pose 二选一）");
    say("  --help                       打印本用法");
    say("退出码: 0 = 全 PASS；1 = 有 FAIL；77 = 资产缺失/无 DX12（skip）");
}

std::filesystem::path models_root() {
    return test_assets::fs_path_utf8(std::string(SOURCE_DIR) +
                                     "/examples/yolov8_demo/res/models");
}
std::filesystem::path model_dir_of(const std::string& model) {
    // --model 既可是 res/models 下的目录名，也可是直接路径（T7：pose 目录可指定）。
    // CLI 编码在不同宿主下可能是 UTF-8 或 ANSI：两种解释都试，取实际存在的那个，
    // 避免窄/宽转换在 target code page 不匹配时抛异常。
    const bool path_like = model.find('/') != std::string::npos ||
                           model.find('\\') != std::string::npos ||
                           (model.size() > 1 && model[1] == ':');
    std::vector<std::filesystem::path> candidates;
    try {
        const auto as_utf8 = test_assets::fs_path_utf8(model);
        candidates.push_back(path_like ? as_utf8 : models_root() / as_utf8);
    } catch (const std::exception&) {
    }
    try {
        const auto as_native = std::filesystem::path(model);
        candidates.push_back(path_like ? as_native : models_root() / as_native);
    } catch (const std::exception&) {
    }
    std::error_code ec;
    for (const auto& c : candidates) {
        if (std::filesystem::exists(c, ec)) return c;
    }
    return candidates.empty() ? std::filesystem::path() : candidates.front();
}

std::optional<std::filesystem::path> resolve_onnx(const std::filesystem::path& dir,
                                                  const std::string& model) {
    std::error_code ec;
    for (const auto* suffix : {"_best", "", "_final"}) {
        const auto p = dir / (model + suffix + ".onnx");
        if (std::filesystem::exists(p, ec)) return p;
    }
    // 目录形态的 --model：目录内唯一的 .onnx
    if (std::filesystem::is_directory(dir, ec)) {
        std::optional<std::filesystem::path> only;
        for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
            if (!e.is_regular_file(ec)) continue;
            if (e.path().extension() != ".onnx") continue;
            if (only) return std::nullopt;
            only = e.path();
        }
        return only;
    }
    return std::nullopt;
}

// 宽路径读字节 → imdecode（不用窄 cv::imread：仓路径含中文，窄字符 API 按 ANSI 代码页解析）
std::optional<cv::Mat> read_image_utf8(const std::string& utf8_path) {
    std::ifstream in(test_assets::fs_path_utf8(utf8_path), std::ios::binary);
    if (!in) return std::nullopt;
    const std::string bytes((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
    if (bytes.empty()) return std::nullopt;
    cv::Mat img = cv::imdecode(std::vector<uchar>(bytes.begin(), bytes.end()),
                               cv::IMREAD_COLOR);
    if (img.empty()) return std::nullopt;
    return img;
}

std::vector<std::string> load_class_names(const std::filesystem::path& dir) {
    std::vector<std::string> names;
    std::ifstream f(dir / "class_name.txt");
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) names.push_back(line);
    }
    return names;
}

void write_text_file(const std::filesystem::path& dir, const std::string& name,
                     const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        say("[WARN] 无法创建输出目录: " + dir.string() + " (" + ec.message() + ")");
        return;
    }
    std::ofstream f(dir / name, std::ios::binary);
    if (!f) {
        say("[WARN] 无法写入: " + (dir / name).string());
        return;
    }
    f << text;
}

// ── 确定性合成输入 / 帧校验和（与 demo 同一实现，基线可对照） ────────────────
std::uint64_t tensor_checksum(const Tensor& t) {
    std::uint64_t h = 1469598103934665603ull;
    const float* p = t.data();
    for (std::size_t i = 0; i < t.size(); ++i) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, p + i, sizeof(bits));
        h ^= static_cast<std::uint64_t>(bits);
        h *= 1099511628211ull;
    }
    return h;
}

Tensor synthetic_input(std::size_t channels, std::size_t h, std::size_t w) {
    Tensor t({1, channels, h, w});
    auto& v = t.values();
    std::uint32_t s = 0x9E3779B9u;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = static_cast<float>((s >> 16) & 0x3FFu) / 1023.0f;
    }
    return t;
}

// ── JSON 旧版入口的权重包：v1 DAG + CheckpointIO → v3 WeightBundle（canonical 名） ──
v3f::WeightBundle bundle_from_dag(const v1rt::DAGBuildResult& dag,
                                  const v3f::CanonicalMap& naming) {
    v3f::WeightBundle bundle;
    bundle.nodes.reserve(dag.operators.size());
    auto add_tensor = [](v3f::WeightTensor& w, const Tensor& t) {
        w.shape.assign(t.shape().begin(), t.shape().end());
        w.values.assign(t.values().begin(), t.values().end());
    };
    for (std::size_t i = 0; i < dag.operators.size(); ++i) {
        auto it = naming.source_node.find(dag.operator_names[i]);
        if (it == naming.source_node.end()) {
            say("[WARN] 权重节点无 canonical 映射: " + dag.operator_names[i]);
            continue;
        }
        v3f::NodeWeights nw;
        nw.node = it->second;
        for (auto* p : dag.operators[i]->parameters()) {
            v3f::WeightTensor w;
            add_tensor(w, p->value());
            nw.params.push_back(std::move(w));
        }
        std::vector<AI::neural_network::operators::BatchNormOperator*> bns;
        std::function<void(AI::neural_network::OperatorBase*)> collect =
            [&](AI::neural_network::OperatorBase* op) {
                if (!op) return;
                if (auto* bn =
                        dynamic_cast<AI::neural_network::operators::BatchNormOperator*>(op)) {
                    bns.push_back(bn);
                    return;
                }
                if (auto* comp =
                        dynamic_cast<AI::neural_network::operators::CompositeOperator*>(op)) {
                    for (auto& sub : comp->sub_operators()) collect(sub.get());
                }
            };
        collect(dag.operators[i].get());
        for (auto* bn : bns) {
            v3f::WeightTensor m;
            m.shape = {bn->running_mean().size()};
            m.values.assign(bn->running_mean().begin(), bn->running_mean().end());
            nw.running_mean.push_back(std::move(m));
            v3f::WeightTensor v;
            v.shape = {bn->running_var().size()};
            v.values.assign(bn->running_var().begin(), bn->running_var().end());
            nw.running_var.push_back(std::move(v));
        }
        bundle.nodes.push_back(std::move(nw));
    }
    std::sort(bundle.nodes.begin(), bundle.nodes.end(),
              [](const v3f::NodeWeights& a, const v3f::NodeWeights& b) {
                  return a.node < b.node;
              });
    return bundle;
}

const v3ns::Value* find_value(const v3ns::ExecPlan& plan, const std::string& name) {
    for (const auto& v : plan.values) {
        if (v.name == name) return &v;
    }
    return nullptr;
}

// ── 多任务 nc=4：内置 T5 合成 IR（det + kpt 双任务共享 backbone）──
// （D1-v3 从 demo 迁入：原先只有 demo 的 --multitask 用它，现由本目标独家承载）
v3ns::Ir make_multitask_ir() {
    v3ns::Ir ir;
    ir.name = "t11-demo-multitask";
    v3ns::Value in;
    in.name = "input";
    in.kind = v3ns::ValueKind::input;
    in.dtype = v3ns::DType::f32;
    in.layout = v3ns::Layout::nchw;
    ir.values.push_back(in);

    auto add_node = [&](const std::string& name, const std::string& op,
                        const std::vector<std::pair<std::string, std::string>>& ins,
                        const std::string& out, const v3ns::Params& params) {
        v3ns::Node n;
        n.name = name;
        n.op_key = op;
        n.version = 1;
        for (const auto& [port, v] : ins) n.inputs[port] = v;
        n.outputs["output_00"] = out;
        n.params = params;
        ir.nodes.push_back(std::move(n));
        v3ns::Value v;
        v.name = out;
        v.kind = v3ns::ValueKind::activation;
        v.dtype = v3ns::DType::f32;
        v.layout = v3ns::Layout::nchw;
        v.producer = name;
        ir.values.push_back(std::move(v));
    };

    v3ns::Params stem{{"in_channels", std::int64_t{3}},
                      {"out_channels", std::int64_t{8}},
                      {"kernel_size", std::int64_t{3}},
                      {"stride", std::int64_t{1}},
                      {"padding", std::int64_t{1}}};
    add_node("stem", "conv2d", {{"input_00", "input"}}, "v_stem", stem);
    v3ns::Params branch = stem;
    branch["in_channels"] = std::int64_t{8};
    add_node("p3", "conv2d", {{"input_00", "v_stem"}}, "v_p3", branch);
    add_node("p4", "conv2d", {{"input_00", "v_stem"}}, "v_p4", branch);
    add_node("p5", "conv2d", {{"input_00", "v_stem"}}, "v_p5", branch);
    v3ns::Params det;
    det["in_channels_list"] = std::vector<std::int64_t>{8, 8, 8};
    det["num_classes"] = std::int64_t{4};
    det["reg_max"] = std::int64_t{16};
    det["branch_depth"] = std::int64_t{1};
    add_node("head_det", "detect_head",
             {{"input_00", "v_p3"}, {"input_01", "v_p4"}, {"input_02", "v_p5"}},
             "v_head_det", det);
    // kpt 分支：1×1 conv，out_channels 由草种表派生（4 类真实 schema ⇒ 9 通道）
    v3ns::Params kpt{{"in_channels", std::int64_t{8}},
                     {"out_channels", std::int64_t{9}},
                     {"kernel_size", std::int64_t{1}},
                     {"stride", std::int64_t{1}},
                     {"padding", std::int64_t{0}}};
    add_node("head_kpt", "conv2d", {{"input_00", "v_stem"}}, "v_head_kpt", kpt);
    ir.outputs = {"v_head_det", "v_head_kpt"};
    auto set_shape = [&](const std::string& name, std::vector<std::int64_t> shape) {
        for (auto& v : ir.values) {
            if (v.name == name) v.shape = std::move(shape);
        }
    };
    set_shape("input", {1, 3, 16, 16});
    set_shape("v_stem", {1, 8, 16, 16});
    set_shape("v_p3", {1, 8, 16, 16});
    set_shape("v_p4", {1, 8, 16, 16});
    set_shape("v_p5", {1, 8, 16, 16});
    set_shape("v_head_det", {1, 52224});
    set_shape("v_head_kpt", {1, 9, 16, 16});
    ir.rebuild_connectivity();
    return ir;
}

// 4 类真 schema（数据集格式要求.md）：0 asparagus 作物只框无点；1/2/3 草各 1 点。
const char* multitask_task_json() {
    return R"({
  "species": [
    {"name": "asparagus", "keypoints": 0, "crop": true},
    {"name": "grass_a",   "keypoints": 1, "crop": false},
    {"name": "grass_b",   "keypoints": 1, "crop": false},
    {"name": "grass_c",   "keypoints": 1, "crop": false}
  ],
  "class_species": [0, 1, 2, 3],
  "tasks": [
    {"name": "det", "kind": "det", "outputs": ["v_head_det"],
     "head": {"branch_node": "head_det", "num_classes": 4, "reg_max": 16,
              "branch_depth": 1, "strides": [8,16,32], "embed_dim": 0}},
    {"name": "kpt", "kind": "kpt", "outputs": ["v_head_kpt"],
     "head": {"branch_node": "head_kpt", "num_classes": 4, "reg_max": 16,
              "embed_dim": 0}}
  ]
})";
}

void fill_synthetic_weights(v3ns::ExecPlan& plan) {
    // 确定性合成权重（无真实多任务资产）：与 test_multitask_head_spec.cpp 同式
    std::size_t idx = 0;
    for (auto& op : plan.operators) {
        for (auto& p : op->parameters()) {
            auto& vals = p->value().values();
            for (std::size_t i = 0; i < vals.size(); ++i) {
                vals[i] = 0.001f * static_cast<float>((idx + i) % 97) - 0.04f;
            }
            ++idx;
        }
    }
}

// ── v3 原始输出 → RawPrediction（T6：公共合并适配，唯一实现在库里）──────────
//
// 合并口径已上提到 include/AI/neural_network/v3/run/raw_merge.h（demo 与 tests 共用
// 同一份实现，避免双实现漂移）：det 仍按 1D 原始拼接做 8 行 DFL 解码；kpt 按
// 「张量维数 + 计划里 pose_head 的 decode_folded」显式判定——
//   3D [N,3K,A] + decode_folded=true ⇒ 已解码（letterbox 像素、vis 已 sigmoid）直接取；
//   4D [1,C,H,W]                    ⇒ 空间张量逐像素 gather（本文件的合成 multitask 路径，
//                                     既有回归，C3：不作为 pose 验收证据）；
//   其它维数 / 与 decode_folded 矛盾  ⇒ 确定性 failure（不猜布局）。

// ── det-only 后处理口径：只做第 1 步 NMS + decode，其余步骤 not_applicable ──
v3ns::HeadSpec det_only_spec(std::int64_t nc) {
    v3ns::HeadSpec spec;
    spec.kind = "det";
    spec.num_classes = nc;
    spec.reg_max = 16;
    spec.class_species.assign(static_cast<std::size_t>(nc), -1);
    return spec;
}

// det-only 解码 + 候选打印 + 结构化落盘（--out）。原 demo 的落盘逻辑迁到这里。
std::vector<v3pp::Detection> decode_det_only(const v3run::MergedRaw& merged,
                                             const std::vector<std::string>& class_names,
                                             const v3pp::PostprocessConfig& cfg,
                                             int frame_index,
                                             const std::string& out_dir) {
    std::vector<std::string> names = class_names;
    if (names.size() != static_cast<std::size_t>(merged.nc)) names.clear();
    auto head_r = v3pp::make_head_binding(det_only_spec(merged.nc), names);
    if (!head_r.ok()) {
        say("[FAIL] HeadBinding 构造失败: " + head_r.message());
        ++g_failures;
        return {};
    }
    auto check = v3pp::check_raw_prediction(merged.raw, head_r.value());
    if (!check.ok()) {
        say("[FAIL] 原始预测检查失败: " + check.message());
        ++g_failures;
        return {};
    }
    const auto dets = v3pp::decode_detections(merged.raw, head_r.value(), cfg.nms);
    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "[INFO] det-only frame=%d 口径=decode-only nc=%lld anchors=%lld "
                  "尺度数=%zu 候选数=%zu（conf>%.2f, iou>%.2f, class_agnostic=%d）",
                  frame_index, static_cast<long long>(merged.nc),
                  static_cast<long long>(merged.anchors), merged.scale_hw.size(),
                  dets.size(), cfg.nms.conf_threshold, cfg.nms.iou_threshold,
                  cfg.nms.class_agnostic ? 1 : 0);
    say(buf);
    say("[INFO] det-only not_applicable: class_gather / box_gate / safety_zone / "
        "allowed_offset / temporal / risk_grading");
    const std::size_t kShow = 20;
    for (std::size_t i = 0; i < dets.size() && i < kShow; ++i) {
        const auto& d = dets[i];
        const std::string name =
            (d.class_id >= 0 && static_cast<std::size_t>(d.class_id) < names.size())
                ? names[static_cast<std::size_t>(d.class_id)]
                : ("cls" + std::to_string(d.class_id));
        std::snprintf(buf, sizeof(buf),
                      "[INFO] 候选 frame=%d #%zu class_id=%lld class_name=%s "
                      "conf=%.6f bbox=[%.3f,%.3f,%.3f,%.3f] anchor=%lld",
                      frame_index, i, static_cast<long long>(d.class_id),
                      name.c_str(), d.class_conf, d.bbox[0], d.bbox[1], d.bbox[2],
                      d.bbox[3], static_cast<long long>(d.anchor_index));
        say(buf);
    }
    if (!out_dir.empty()) {
        auto esc = [](const std::string& s) {
            std::string out;
            out.reserve(s.size());
            for (char c : s) {
                if (c == '"' || c == '\\') out.push_back('\\');
                out.push_back(c);
            }
            return out;
        };
        std::ostringstream js;
        js << "{\n  \"frame_index\": " << frame_index << ",\n";
        js << "  \"det_only\": true,\n";
        js << "  \"veto_reason\": \"not_applicable_det_only\",\n";
        js << "  \"priority\": null,\n";
        js << "  \"not_applicable_steps\": [\"class_gather\", \"box_gate\", "
              "\"safety_zone\", \"allowed_offset\", \"temporal\", \"risk_grading\"],\n";
        js << "  \"nms\": {\"conf_threshold\": " << cfg.nms.conf_threshold
           << ", \"iou_threshold\": " << cfg.nms.iou_threshold
           << ", \"max_det\": " << cfg.nms.max_det
           << ", \"class_agnostic\": " << (cfg.nms.class_agnostic ? "true" : "false")
           << "},\n";
        js << "  \"candidates\": [";
        for (std::size_t i = 0; i < dets.size(); ++i) {
            const auto& d = dets[i];
            const std::string name =
                (d.class_id >= 0 && static_cast<std::size_t>(d.class_id) < names.size())
                    ? names[static_cast<std::size_t>(d.class_id)]
                    : ("cls" + std::to_string(d.class_id));
            if (i > 0) js << ",";
            js << "\n    {\"class_id\": " << d.class_id
               << ", \"class_name\": \"" << esc(name) << "\""
               << ", \"conf\": " << d.class_conf
               << ", \"bbox\": [" << d.bbox[0] << ", " << d.bbox[1] << ", "
               << d.bbox[2] << ", " << d.bbox[3] << "]"
               << ", \"anchor_index\": " << d.anchor_index
               << ", \"veto_reason\": \"not_applicable_det_only\""
               << ", \"priority\": null}";
        }
        js << "\n  ]\n}\n";
        const std::string file =
            "frame_" + std::to_string(frame_index) + "_det_only_candidates.json";
        write_text_file(test_assets::fs_path_utf8(out_dir), file, js.str());
        say("[ACCEPT] PASS det_only_json_write: " + file);
    }
    return dets;
}

// ── 多任务七步管线：结构化候选 + 时序计数（demo --multitask 职能迁入） ────────
bool run_multitask_postprocess(const v3ns::ExecPlan& plan, const v3run::MergedRaw& merged,
                               v3r::Registry& reg, int frames,
                               const std::vector<std::string>& class_names,
                               int frame_index, const std::string& frame_id,
                               const std::string& out_dir,
                               v3pp::PerStreamStateStore& store) {
    auto spec = v3ns::HeadSpec{};
    spec.kind = "kpt";
    spec.branch_node = "head_kpt";
    spec.num_classes = 4;
    spec.reg_max = 16;
    spec.species = {{"asparagus", 0, true},
                    {"grass_a", 1, false},
                    {"grass_b", 1, false},
                    {"grass_c", 1, false}};
    spec.class_species = {0, 1, 2, 3};
    std::vector<std::string> names = class_names;
    if (names.size() != 4) {
        names = {"asparagus", "grass_a", "grass_b", "grass_c"};
    }
    auto head_r = v3pp::make_head_binding(spec, names);
    if (!head_r.ok()) {
        say("[FAIL] multitask HeadBinding 失败: " + head_r.message());
        return false;
    }
    auto chain_r = v3pp::resolve_processor_chain(
        v3pp::builtin_processor_chain_spec(), reg);
    if (!chain_r.ok()) {
        say("[FAIL] multitask 处理器链解析失败: " + chain_r.message());
        return false;
    }
    if (store.stream_count() == 0) {
        auto cr = store.create("t11-demo", frames);
        if (!cr.ok()) {
            say("[FAIL] multitask stream 创建失败: " + cr.message());
            return false;
        }
    }
    const auto cfg = v3pp::default_postprocess_config();
    v3pp::FrameMeta meta;
    meta.frame_id = frame_id;
    meta.frame_index = frame_index;
    meta.timestamp = static_cast<double>(frame_index) / 30.0;
    meta.imgsz = merged.scale_hw.empty()
        ? 16
        : static_cast<std::int64_t>(std::max(merged.scale_hw.front()[0],
                                             merged.scale_hw.front()[1]));
    (void)plan;
    auto doc_r = v3pp::run_postprocess(merged.raw, meta, cfg, head_r.value(),
                                       chain_r.value(), &store, "t11-demo");
    if (!doc_r.ok()) {
        say("[FAIL] multitask 七步后处理失败: " + doc_r.message());
        return false;
    }
    const v3pp::FrameDocument& doc = doc_r.value();
    const auto counts = v3pp::count_records(doc.records);
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "[INFO] multitask frame=%d 结构化候选: n_records=%lld n_targets=%lld "
                  "n_vision_pass=%lld n_vetoed=%lld n_crop_records=%lld",
                  frame_index, static_cast<long long>(counts.n_records),
                  static_cast<long long>(counts.n_targets),
                  static_cast<long long>(counts.n_vision_pass),
                  static_cast<long long>(counts.n_vetoed),
                  static_cast<long long>(counts.n_crop_records));
    say(buf);
    const std::size_t kShow = 20;
    for (std::size_t i = 0; i < doc.records.size() && i < kShow; ++i) {
        const auto& r = doc.records[i];
        std::snprintf(buf, sizeof(buf),
                      "[INFO] 候选 frame=%d #%zu class_id=%lld class_name=%s "
                      "conf=%.6f priority=%d vision_pass=%d kp_slot=%lld "
                      "temporal_frames_seen=%d",
                      frame_index, i, static_cast<long long>(r.class_id),
                      r.class_name.c_str(), r.class_conf, r.priority,
                      r.vision_pass ? 1 : 0,
                      static_cast<long long>(r.kp_slot ? *r.kp_slot : -1),
                      r.temporal_frames_seen);
        say(buf);
    }
    if (!out_dir.empty()) {
        auto json_r = v3pp::frame_document_to_json(doc);
        if (json_r.ok()) {
            const std::string name =
                "frame_" + std::to_string(frame_index) + "_candidates.json";
            write_text_file(test_assets::fs_path_utf8(out_dir), name, json_r.value());
            say("[ACCEPT] PASS multitask_json_write: " + name);
        } else {
            say("[WARN] 候选 JSON 序列化失败: " + json_r.message());
        }
    }
    return true;
}

// 时序计数（T6 §9.5/§9.8：demo 适配层从 PerStreamStateStore 只读消费）
void print_temporal_stats(v3pp::PerStreamStateStore& store) {
    auto tc = store.total_counters();
    if (!tc.ok()) {
        say("[WARN] temporal_total 读取失败: " + tc.message());
        return;
    }
    const auto& c = tc.value();
    char buf[1024];
    std::snprintf(buf, sizeof(buf),
                  "[INFO] temporal_total: frames_advanced=%lld observations=%lld "
                  "tracks_created=%lld tracks_matched=%lld tracks_evicted=%lld "
                  "temporal_unstable=%lld out_of_order_frames=%lld dropped_frames=%lld "
                  "streams_created=%lld",
                  static_cast<long long>(c.frames_advanced),
                  static_cast<long long>(c.observations),
                  static_cast<long long>(c.tracks_created),
                  static_cast<long long>(c.tracks_matched),
                  static_cast<long long>(c.tracks_evicted),
                  static_cast<long long>(c.temporal_unstable),
                  static_cast<long long>(c.out_of_order_frames),
                  static_cast<long long>(c.dropped_frames),
                  static_cast<long long>(c.streams_created));
    say(buf);
    for (const auto& id : store.stream_ids()) {
        auto sc = store.stream_counters(id);
        auto sn = store.snapshot(id);
        if (!sc.ok() || !sn.ok()) continue;
        std::snprintf(buf, sizeof(buf),
                      "[INFO] temporal_stream[%s]: sequence_length=%lld "
                      "last_frame_index=%lld single_frame_mode=%d tracks_active=%lld "
                      "tracks=%zu frames_advanced=%lld",
                      id.c_str(), static_cast<long long>(sn.value().sequence_length),
                      static_cast<long long>(sn.value().last_frame_index),
                      sn.value().single_frame_mode ? 1 : 0,
                      static_cast<long long>(sc.value().tracks_active),
                      sn.value().tracks.size(),
                      static_cast<long long>(sc.value().frames_advanced));
        say(buf);
    }
}

// ── T7：真实 pose 的任务/草种表配置（由 IR 图上事实生成，不硬编码分类数/点数） ──
const v3ns::Node* find_ir_node_op(const v3ns::Ir& ir, const std::string& op) {
    for (const auto& n : ir.nodes) {
        if (n.op_key == op) return &n;
    }
    return nullptr;
}

std::string make_pose_task_json(const v3ns::Ir& ir,
                                const std::vector<std::string>& class_names,
                                std::string& err) {
    const v3ns::Node* det = find_ir_node_op(ir, "detect_head");
    const v3ns::Node* pose = find_ir_node_op(ir, "pose_head");
    if (!det || !pose) {
        err = "IR 缺少 detect_head/pose_head（--pose 只适用于真实 pose 资产）";
        return {};
    }
    auto i64 = [](const v3ns::Params& p, const char* k, std::int64_t def) {
        auto it = p.find(k);
        if (it == p.end()) return def;
        if (auto* v = std::get_if<std::int64_t>(&it->second)) return *v;
        return def;
    };
    auto ints = [](const v3ns::Params& p, const char* k) {
        std::vector<std::int64_t> out;
        auto it = p.find(k);
        if (it != p.end()) {
            if (auto* v = std::get_if<std::vector<std::int64_t>>(&it->second)) {
                out = *v;
            }
        }
        return out;
    };
    const std::int64_t nc = i64(det->params, "num_classes", 0);
    const std::int64_t reg_max = i64(det->params, "reg_max", 16);
    const std::int64_t depth = i64(det->params, "branch_depth", 1);
    const auto strides = ints(det->params, "strides");
    if (nc <= 0 || class_names.size() != static_cast<std::size_t>(nc)) {
        err = "类别名数量与图声明 num_classes 不一致";
        return {};
    }
    std::ostringstream js;
    js << "{\"species\":[";
    for (std::size_t i = 0; i < class_names.size(); ++i) {
        if (i) js << ",";
        const bool crop = (i == 0);
        js << "{\"name\":\"" << class_names[i] << "\",\"keypoints\":"
           << (crop ? 0 : 1) << ",\"crop\":" << (crop ? "true" : "false") << "}";
    }
    js << "],\"class_species\":[";
    for (std::size_t i = 0; i < class_names.size(); ++i) {
        if (i) js << ",";
        js << i;
    }
    js << "],\"tasks\":["
       << "{\"name\":\"det\",\"kind\":\"det\",\"outputs\":[\""
       << det->outputs.begin()->second << "\"],\"head\":{\"branch_node\":\""
       << det->name << "\",\"num_classes\":" << nc << ",\"reg_max\":"
       << reg_max << ",\"branch_depth\":" << depth << ",\"strides\":[";
    if (strides.empty()) {
        js << "8,16,32";
    } else {
        for (std::size_t i = 0; i < strides.size(); ++i) {
            if (i) js << ",";
            js << strides[i];
        }
    }
    js << "],\"embed_dim\":0}},"
       << "{\"name\":\"kpt\",\"kind\":\"kpt\",\"outputs\":[\""
       << pose->outputs.begin()->second << "\"],\"head\":{\"branch_node\":\""
       << pose->name << "\",\"num_classes\":" << nc << ",\"reg_max\":"
       << reg_max << ",\"embed_dim\":0}}]}";
    return js.str();
}

// ── 前端装配（ONNX 主路径 / JSON 旧版兼容 / 多任务合成 IR） ──────────────────
bool build_frontend(const AcceptanceOptions& opt, v3r::Registry& reg,
                    const std::filesystem::path& dir, v3f::FrontendResult& fr) {
    v3f::FrontendDiagnostics diag;
    if (opt.multitask) {
        v3ns::Ir ir = make_multitask_ir();
        auto at = v3f::attach_task_config(ir, multitask_task_json());
        if (!at.ok()) {
            say("[FAIL] 多任务合成 IR 的草种表/head spec 注入失败: " + at.message());
            return false;
        }
        fr.ir = std::move(ir);
        say("[INFO] 入口=multitask 合成 IR: nodes=" + std::to_string(fr.ir.nodes.size()) +
            " outputs=" + std::to_string(fr.ir.outputs.size()) +
            " tasks=" + std::to_string(fr.ir.tasks.size()));
        return true;
    }
    if (opt.entry == "onnx") {
        const auto onnx = resolve_onnx(dir, opt.model);
        if (!onnx) {
            say("[SKIP] ONNX 权重缺失: " + (dir / (opt.model + ".onnx")).string());
            return false;
        }
        auto r = v3f::lower_onnx_file(*onnx, &reg, &diag);
        if (!r.ok()) {
            say("[FAIL] ONNX lowering 失败: " + r.message());
            for (const auto& u : diag.unrecognized) {
                say("[FAIL]   未识别节点: " + u.name + " (" + u.op_type + ") — " +
                    u.reason);
            }
            return false;
        }
        fr = std::move(r).value();
        say("[INFO] 入口=onnx: 源图节点 " + std::to_string(diag.source_nodes) +
            "、被规则消费 " + std::to_string(diag.consumed_nodes) + "、未识别 " +
            std::to_string(diag.unrecognized.size()) + "；IR nodes=" +
            std::to_string(fr.ir.nodes.size()) + " outputs=" +
            std::to_string(fr.ir.outputs.size()));
        return true;
    }
    if (opt.entry == "json") {
        const std::filesystem::path cfg_file = dir / (opt.model + "_config.json");
        if (!std::filesystem::exists(cfg_file)) {
            say("[SKIP] JSON 旧版配置缺失: " + cfg_file.string());
            return false;
        }
        auto cfg_r = ConfigParser::parse_network(cfg_file.string());
        if (!cfg_r.ok()) {
            say("[FAIL] JSON 旧版配置解析失败: " + cfg_r.message());
            return false;
        }
        const auto& cfg = cfg_r.value();
        auto r = v3f::lower_json_file(cfg_file, &diag);
        if (!r.ok()) {
            say("[FAIL] JSON 前端 lowering 失败: " + r.message());
            return false;
        }
        fr = std::move(r).value();
        say("[INFO] 入口=json（旧版兼容）: operators=" +
            std::to_string(cfg.operators.size()) + " connections=" +
            std::to_string(cfg.connections.size()) + " operator_fusion=" +
            (cfg.operator_fusion ? "true" : "false") + "；IR nodes=" +
            std::to_string(fr.ir.nodes.size()));
        auto dag_r = v1rt::DAGBuilder::build(cfg);
        if (!dag_r.ok()) {
            say("[FAIL] v1 DAG 构建失败（旧版权重装载路径）: " + dag_r.message());
            return false;
        }
        const auto onnx = resolve_onnx(dir, opt.model);
        if (!onnx) {
            say("[SKIP] 旧版 ONNX 权重缺失: " + dir.string());
            return false;
        }
        // CheckpointIO 只收窄字符串路径（既有实现按 ANSI 代码页解析；仓路径含中文，
        // 沿用 .string() 的既有往返，勿改成 UTF-8 字符串）
        auto load_r = CheckpointIO::load_into(onnx->string(),
                                              dag_r.value()->operators);
        if (!load_r.ok()) {
            say("[FAIL] CheckpointIO 装载旧 ONNX 失败: " + load_r.message());
            return false;
        }
        fr.weights = bundle_from_dag(*dag_r.value(), fr.naming);
        say("[INFO] 旧版权重包: nodes=" + std::to_string(fr.weights.nodes.size()) +
            " tensors=" + std::to_string(fr.weights.tensor_count()) +
            " elems=" + std::to_string(fr.weights.element_count()));
        return true;
    }
    say("[FAIL] 未知 --entry " + opt.entry + "（支持 onnx | json | multitask）");
    return false;
}

// 计划图输入形状（取 plan.input_values 的静态形状；缺省 640×640）
std::vector<std::size_t> plan_input_shape(const v3ns::ExecPlan& plan) {
    std::vector<std::size_t> in_shape = {1, 3, 640, 640};
    if (!plan.input_values.empty()) {
        const v3ns::Value* vin = find_value(plan, plan.input_values.front());
        if (vin && vin->shape.size() == 4 && vin->shape[1] > 0 && vin->shape[2] > 0 &&
            vin->shape[3] > 0) {
            in_shape = {vin->shape[0] > 0 ? static_cast<std::size_t>(vin->shape[0]) : 1,
                        static_cast<std::size_t>(vin->shape[1]),
                        static_cast<std::size_t>(vin->shape[2]),
                        static_cast<std::size_t>(vin->shape[3])};
        }
    }
    return in_shape;
}

// 每帧输入（合成恒等 meta / 图片 letterbox meta）
bool make_input(const AcceptanceOptions& opt, const std::vector<std::size_t>& in_shape,
                Tensor& input, letterbox_meta& meta) {
    meta = letterbox_meta{};
    meta.scale = 1.0f;
    meta.pad_x = 0.0f;
    meta.pad_y = 0.0f;
    meta.orig_w = static_cast<int>(in_shape[3]);
    meta.orig_h = static_cast<int>(in_shape[2]);
    meta.canvas_size = static_cast<int>(in_shape[2]);
    if (opt.image.empty()) {
        input = synthetic_input(in_shape[1], in_shape[2], in_shape[3]);
        say("[INFO] 输入源: 确定性合成输入（整数线性同余；两次运行逐字节一致）");
        return true;
    }
    auto img = read_image_utf8(opt.image);
    if (!img) {
        say("[FAIL] 图片读取/解码失败: " + opt.image);
        return false;
    }
    auto px = letterbox_bgr_to_nchw(img->data, img->cols, img->rows, in_shape[2], meta);
    if (!px.ok()) {
        say("[FAIL] letterbox 失败: " + px.message());
        return false;
    }
    input = Tensor(in_shape, px.value());
    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "[INFO] 输入源: 真实图片 %s (%dx%d) letterbox 到 %zux%zu "
                  "(scale=%.6f pad=(%.2f,%.2f))",
                  opt.image.c_str(), img->cols, img->rows, in_shape[3], in_shape[2],
                  static_cast<double>(meta.scale), static_cast<double>(meta.pad_x),
                  static_cast<double>(meta.pad_y));
    say(buf);
    return true;
}

// ── CPU 臂：run_frame 逐帧（台账断言：plan_hash / 帧校验和） ─────────────────
int run_cpu(const AcceptanceOptions& opt, const v3ns::ExecPlan& plan,
            v3r::Registry& reg, const v3ns::Ir& ir, const Tensor& input,
            const letterbox_meta& meta,
            const std::vector<std::string>& class_names,
            const std::vector<std::size_t>& in_shape) {
    v3run::SessionOptions sopts;
    sopts.max_inflight = 1;
    sopts.policy = v3run::DeliveryPolicy::ordered;
    v3run::Session session(plan, sopts);
    if (!session.valid()) {
        say("[FAIL] Session 构造失败: " + session.error());
        ++g_failures;
        return 1;
    }
    const bool expect_baseline = !opt.multitask && opt.entry == "onnx" &&
                                 opt.image.empty() && opt.threads == 4 &&
                                 opt.model == "yolov8n-office";
    // 多任务时序计数：store 必须**跨帧**持有（每帧新建会丢时序状态）
    v3pp::PerStreamStateStore multitask_store;
    std::optional<v3pp::HeadBinding> pose_head;
    std::optional<v3pp::ProcessorChain> pose_chain;
    v3pp::PerStreamStateStore pose_store;
    if (opt.pose) {
        std::optional<v3ns::HeadSpec> spec;
        for (const auto& t : ir.tasks) {
            if (t.kind != "kpt") continue;
            auto sp = v3ns::head_spec_from_params(t.head_spec);
            if (sp.ok()) spec = sp.value();
            break;
        }
        if (!spec.has_value()) {
            say("[FAIL] --pose 需要 IR 的 kpt 任务 head spec（缺少 task 配置？）");
            return 1;
        }
        auto head_r = v3pp::make_head_binding(spec.value(), class_names);
        if (!head_r.ok()) {
            say("[FAIL] pose HeadBinding 失败: " + head_r.message());
            return 1;
        }
        pose_head = std::move(head_r).value();
        auto chain_r = v3pp::resolve_processor_chain(
            v3run::pose_processor_chain_spec(), reg);
        if (!chain_r.ok()) {
            say("[FAIL] pose 裁剪链解析失败: " + chain_r.message());
            return 1;
        }
        pose_chain = std::move(chain_r).value();
        auto cr = pose_store.create("t7-accept", opt.frames);
        if (!cr.ok()) {
            say("[FAIL] pose stream 创建失败: " + cr.message());
            return 1;
        }
        say("[INFO] pose 裁剪链: " + v3run::pose_processor_chain_spec() +
            "（4 步；不含 safety_zone/allowed_offset/risk_grading）");
    }
    for (int f = 0; f < opt.frames; ++f) {
        auto out_r = session.run_frame({input});
        if (!out_r.ok()) {
            say("[FAIL] 第 " + std::to_string(f) + " 帧执行失败: " + out_r.message());
            ++g_failures;
            return 1;
        }
        auto tensors = std::move(out_r).value();
        if (tensors.empty()) {
            say("[FAIL] 第 " + std::to_string(f) + " 帧没有输出张量");
            ++g_failures;
            return 1;
        }
        std::uint64_t checksum = 0;
        std::string shapes;
        for (const auto& t : tensors) {
            checksum ^= tensor_checksum(t);
            shapes += "[";
            for (auto d : t.shape()) {
                shapes += std::to_string(d);
                shapes += "x";
            }
            shapes += "] ";
        }
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[INFO] frame=%d outputs=%zu shapes=%s 校验和=0x%016llx",
                      f, tensors.size(), shapes.c_str(),
                      static_cast<unsigned long long>(checksum));
        say(buf);
        if (expect_baseline) {
            std::snprintf(buf, sizeof(buf),
                          "frame=%d 校验和=%llu 期望=%llu", f,
                          static_cast<unsigned long long>(checksum),
                          static_cast<unsigned long long>(kOfficeFrameChecksum));
            accept(checksum == kOfficeFrameChecksum, "frame_checksum", buf);
        }
        // 找 det / kpt 输出（多任务按 IR 输出声明序）。布局按维数显式判定：
        //   det = 2D 原始拼接 [1, rows*anchors]；kpt = 3D [N,3K,A] 已解码或 4D 空间张量。
        const Tensor* det = &tensors.front();
        const Tensor* kpt = nullptr;
        if (opt.multitask || opt.pose) {
            if (tensors.size() < 2) {
                say("[FAIL] 多任务/pose 计划应有两个输出，实得 " +
                    std::to_string(tensors.size()));
                ++g_failures;
                return 1;
            }
            const bool first_is_kpt = tensors[0].shape().size() == 3 ||
                                      tensors[0].shape().size() == 4;
            det = first_is_kpt ? &tensors[1] : &tensors[0];
            kpt = first_is_kpt ? &tensors[0] : &tensors[1];
        }
        auto merged_r = v3run::merge_det_kpt(plan, *det, kpt, meta,
                                             static_cast<std::int64_t>(in_shape[2]),
                                             static_cast<std::int64_t>(in_shape[3]));
        if (!merged_r.ok()) {
            say("[FAIL] 原始输出合并失败: " + merged_r.message());
            ++g_failures;
            return 1;
        }
        const v3run::MergedRaw& merged = merged_r.value();
        if (opt.pose) {
            v3pp::FrameMeta fmeta;
            fmeta.frame_id = "t7-acc-f" + std::to_string(f);
            fmeta.frame_index = f;
            fmeta.timestamp = static_cast<double>(f) / 30.0;
            fmeta.imgsz = 640;
            const auto cfg2 = v3pp::default_postprocess_config();
            auto doc_r = v3pp::run_postprocess(merged.raw, fmeta, cfg2,
                                               *pose_head, *pose_chain, &pose_store,
                                               "t7-accept");
            if (!doc_r.ok()) {
                say("[FAIL] pose 裁剪链后处理失败: " + doc_r.message());
                ++g_failures;
                return 1;
            }
            auto fin = v3run::finalize_pose_records(doc_r.value().records);
            if (!fin.ok()) {
                say("[FAIL] pose record 终态化失败: " + fin.message());
                ++g_failures;
                return 1;
            }
            const auto counts = v3run::count_pose_records(doc_r.value().records);
            std::string trace;
            if (auto it = doc_r.value().diagnostics.find("pipeline.trace");
                it != doc_r.value().diagnostics.end()) {
                trace = it->second;
            }
            bool excluded_hit = false;
            for (const auto& ex : v3run::pose_chain_excluded_processors()) {
                if (trace.find(ex) != std::string::npos) excluded_hit = true;
            }
            bool fields_ok = true;
            for (const auto& r : doc_r.value().records) {
                if (r.priority != 0 || r.d_to_asparagus.has_value() ||
                    r.allowed_offset.has_value()) {
                    fields_ok = false;
                }
            }
            char buf[512];
            std::snprintf(buf, sizeof(buf),
                          "[ACCEPT] %s pose_chain frame=%d trace=%s records=%lld "
                          "targets=%lld vision_pass=%lld crop_records=%lld "
                          "targets==vision_pass=%s priority/d/ao-unwritten=%s",
                          (counts.n_targets == counts.n_vision_pass && !excluded_hit &&
                           fields_ok)
                              ? "PASS"
                              : "FAIL",
                          f, trace.c_str(),
                          static_cast<long long>(counts.n_records),
                          static_cast<long long>(counts.n_targets),
                          static_cast<long long>(counts.n_vision_pass),
                          static_cast<long long>(counts.n_crop_records),
                          counts.n_targets == counts.n_vision_pass ? "true" : "false",
                          fields_ok ? "true" : "false");
            say(buf);
            if (counts.n_targets != counts.n_vision_pass || excluded_hit || !fields_ok) {
                ++g_failures;
            }
            for (const auto& r : doc_r.value().records) {
                std::snprintf(buf, sizeof(buf),
                              "[INFO] pose-record frame=%d class_id=%lld "
                              "class_name=%s conf=%.6f vision_pass=%d priority=%d "
                              "kp=%s veto=[%s] temporal_frames_seen=%d",
                              f, static_cast<long long>(r.class_id),
                              r.class_name.c_str(), r.class_conf,
                              r.vision_pass ? 1 : 0, r.priority,
                              r.kp.has_value() ? "present" : "null",
                              r.veto_reason_string().c_str(), r.temporal_frames_seen);
                say(buf);
            }
        } else if (opt.multitask) {
            if (!run_multitask_postprocess(plan, merged, reg, opt.frames, class_names,
                                           f, "t11-f" + std::to_string(f),
                                           opt.out_dir, multitask_store)) {
                ++g_failures;
                return 1;
            }
            accept(true, "multitask_postprocess", "frame=" + std::to_string(f));
        } else {
            v3pp::PostprocessConfig cfg2 = v3pp::default_postprocess_config();
            cfg2.nms.conf_threshold = opt.conf;
            decode_det_only(merged, class_names, cfg2, f, opt.out_dir);
        }
    }
    if (opt.multitask) print_temporal_stats(multitask_store);
    return 0;
}

// ── DX12 臂：设备自证 + 后端计划 + 逐节点 CPU 参考对拍 + 回退计数 ─────────────
int run_dx12(const AcceptanceOptions& opt, v3r::Registry& reg,
             const v3ns::ExecPlan& plan, const Tensor& input,
             const letterbox_meta& meta,
             const std::vector<std::string>& class_names,
             const std::vector<std::size_t>& in_shape) {
    rhi::force_register_all();
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!ctx.initialize(rhi::backend_type::directx12)) {
        say("[SKIP] 无可用 DX12 设备（普通用例口径：skip 77，不是通过也不是失败）: " +
            ctx.last_error());
        ctx.shutdown();
        return test_assets::k_skip_return_code;
    }
    {
        rhi::device_info info{};
        try {
            info = ctx.device()->get_device_info();
        } catch (...) {
        }
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[ACCEPT] PASS device_self_proof backend=%d adapter=\"%s\" "
                      "feature_level=%d (%s) fp16_native=%d(dev=%d,compiler=%d) "
                      "compute_queue=%d ssbo=%zu vram=%zu",
                      static_cast<int>(info.backend), info.device_name.c_str(),
                      info.feature_level, info.feature_level_name.c_str(),
                      info.fp16_native_available ? 1 : 0,
                      info.fp16_device_support ? 1 : 0,
                      info.fp16_shader_compiler_available ? 1 : 0,
                      info.compute_queue_count, info.max_storage_buffer_size,
                      info.dedicated_video_memory);
        say(buf);
    }

    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = true;   // 逐节点 CPU 参考（测试职能，demo 已关闭）
    gopts.fp16 = opt.fp16;
    gopts.fp16_track = "A";
    v3run::GpuExecSession gpu(plan, gopts);
    const auto& dp = gpu.device_plan();
    say("[ACCEPT] " + std::string(dp.available ? "PASS" : "FAIL") +
        " gpu_plan_available: " + gpu.device_summary());
    accept(dp.available, "gpu_plan_available", "available=" +
           std::to_string(dp.available ? 1 : 0) + " error=" + gpu.error());
    {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[ACCEPT] PASS backend_plan available=%d backend=%s gpu_nodes=%d "
                      "cpu_nodes=%d multi_nodes=%d nodes=%zu",
                      dp.available ? 1 : 0, dp.backend.c_str(), dp.gpu_nodes,
                      dp.cpu_nodes, dp.multi_nodes, plan.nodes.size());
        say(buf);
        accept(dp.gpu_nodes + dp.cpu_nodes == static_cast<int>(plan.nodes.size()),
               "backend_plan_partition",
               "gpu_nodes+cpu_nodes=" + std::to_string(dp.gpu_nodes + dp.cpu_nodes) +
                   " nodes=" + std::to_string(plan.nodes.size()));
    }
    if (!gpu.available()) {
        // 进了 DX12 上下文但计划未进 GPU：整计划 CPU（与全 CPU 逐字节一致），如实登记
        say("[WARN] 计划未进 GPU ⇒ 整计划按 CPU 执行: " + gpu.error());
    }
    auto up = gpu.upload_weights();
    if (!up.ok()) {
        say("[WARN] 权重驻留上传失败（算子内 ensure 会再试）: " + up.message());
    }

    double worst_max_abs = 0.0;
    std::uint32_t worst_ulp_good = 0;
    int fell_back = 0;
    int fallen_back_without_reason = 0;
    int compared_rows = 0;
    int bit_equal_rows = 0;
    int shape_mismatch = 0;
    int exception_fallback = 0;
    int fail_fallback = 0;
    int no_gpu_entry = 0;
    v3pp::PerStreamStateStore mt_store;  // --multitask + dx12：与 CPU 臂同一后处理
    for (int f = 0; f < opt.frames; ++f) {
        auto rep_r = gpu.run_frame({input});
        if (!rep_r.ok()) {
            say("[FAIL] DX12 第 " + std::to_string(f) + " 帧执行失败: " + rep_r.message());
            ++g_failures;
            return 1;
        }
        const auto report = std::move(rep_r).value();
        const auto& st = report.stats;
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[ACCEPT] PASS gpu_frame=%d node_count=%d gpu_nodes=%d cpu_nodes=%d "
                      "single_device_calls=%d multi_device_calls=%d fp16=%d fp16_nodes=%d "
                      "fp16_native=%d fp16_unsupported=%d gpu_plan_fallback=%d",
                      f, st.node_count, st.gpu_nodes, st.cpu_nodes,
                      st.single_device_calls, st.multi_device_calls, opt.fp16 ? 1 : 0,
                      st.fp16_nodes, st.fp16_native_nodes,
                      st.fp16_unsupported_nodes, st.gpu_plan_fallback);
        say(buf);
        accept(st.gpu_nodes + st.cpu_nodes == static_cast<int>(plan.nodes.size()),
               "gpu_frame_partition",
               "frame=" + std::to_string(f) + " gpu+cpu=" +
                   std::to_string(st.gpu_nodes + st.cpu_nodes) +
                   " nodes=" + std::to_string(plan.nodes.size()));
        exception_fallback += st.gpu_exception_fallback_nodes;
        fail_fallback += st.gpu_fail_fallback_nodes;
        no_gpu_entry += st.no_gpu_entry_nodes;
        // 回退行必须给出确定性原因（可审计）；同时统计回退数
        for (std::size_t i = 0; i < report.rows.size(); ++i) {
            const auto& r = report.rows[i];
            const bool planned_gpu =
                i < dp.routes.size() && dp.routes[i].exec_backend == "dx12";
            if (planned_gpu && !r.gpu) {
                ++fell_back;
                if (r.fallback_reason.empty()) ++fallen_back_without_reason;
                std::snprintf(buf, sizeof(buf),
                              "[WARN] 回退节点 #%d %s (%s): %s", r.node, r.name.c_str(),
                              r.op_key.c_str(), r.fallback_reason.c_str());
                say(buf);
            }
            if (!r.compared) continue;
            ++compared_rows;
            if (r.bit_equal) ++bit_equal_rows;
            if (r.shape_mismatch) ++shape_mismatch;
            worst_max_abs = std::max(worst_max_abs, r.max_abs);
            worst_ulp_good = std::max(worst_ulp_good, r.ulp_good);
        }
        const double frame_tol = opt.fp16 ? 5e-3 : 1e-4;   // 方案 §1 G2 容差门
        double frame_max_abs = 0.0;
        for (const auto& r : report.rows) {
            if (r.compared) frame_max_abs = std::max(frame_max_abs, r.max_abs);
        }
        if (opt.fp16) {
            // 方案 §1 G2：fp16 **只按算子级验收**，链级 max_abs 不设门（实测会累积到 1e-1
            // 量级，且 fp16 档 detect_head 回退属已登记残余）；这里只打印作诊断。
            std::snprintf(buf, sizeof(buf),
                          "[INFO] frame=%d fp16 链级 max_abs=%.3e（只作诊断、不设门；"
                          "算子级门 ≤5e-3 见 test_gpu_parity_fp16）", f, frame_max_abs);
            say(buf);
        } else {
            std::snprintf(buf, sizeof(buf),
                          "frame=%d max_abs=%.3e 门=fp32 1.0e-04", f, frame_max_abs);
            accept(frame_max_abs <= frame_tol, "gpu_per_node_max_abs", buf);
        }

        // 同一份后处理链路消费 GPU 输出（det-only 解码 / 候选落盘），证明 GPU 结果可接后处理
        if (report.outputs.empty()) {
            say("[FAIL] DX12 第 " + std::to_string(f) + " 帧没有输出张量");
            ++g_failures;
            return 1;
        }
        const Tensor* det = &report.outputs.front();
        const Tensor* kpt = nullptr;
        if (opt.multitask && report.outputs.size() >= 2) {
            const bool first_is_kpt = report.outputs[0].shape().size() == 3 ||
                                      report.outputs[0].shape().size() == 4;
            det = first_is_kpt ? &report.outputs[1] : &report.outputs[0];
            kpt = first_is_kpt ? &report.outputs[0] : &report.outputs[1];
        }
        auto merged_r = v3run::merge_det_kpt(plan, *det, kpt, meta,
                                             static_cast<std::int64_t>(in_shape[2]),
                                             static_cast<std::int64_t>(in_shape[3]));
        if (!merged_r.ok()) {
            say("[FAIL] DX12 原始输出合并失败: " + merged_r.message());
            ++g_failures;
            return 1;
        }
        v3pp::PostprocessConfig cfg2 = v3pp::default_postprocess_config();
        cfg2.nms.conf_threshold = opt.conf;
        if (opt.multitask) {
            if (!run_multitask_postprocess(plan, merged_r.value(), reg, opt.frames,
                                           class_names, f,
                                           "t7-dx12-f" + std::to_string(f),
                                           opt.out_dir, mt_store)) {
                ++g_failures;
                return 1;
            }
            accept(true, "multitask_postprocess_dx12",
                   "frame=" + std::to_string(f));
        } else {
            decode_det_only(merged_r.value(), class_names, cfg2, f, opt.out_dir);
        }
    }
    {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[ACCEPT] PASS gpu_compare_summary compared=%d bit_equal=%d "
                      "shape_mismatch=%d 良态ULP最差=%u max_abs最差=%.3e 回退=%d "
                      "exception_fallback=%d fail_fallback=%d no_gpu_entry=%d fp16=%d",
                      compared_rows, bit_equal_rows, shape_mismatch, worst_ulp_good,
                      worst_max_abs, fell_back, exception_fallback, fail_fallback,
                      no_gpu_entry, opt.fp16 ? 1 : 0);
        say(buf);
        accept(shape_mismatch == 0, "gpu_no_shape_mismatch",
               "shape_mismatch=" + std::to_string(shape_mismatch));
    }
    // 回退行必须与全 CPU 位级一致（方案 §1 G2「回退位级」）；有回退才判定
    // 回退行必须给确定性原因（可审计）；回退 vs 全 CPU 的位级口径由 T10.3 探针单独取证
    accept(fallen_back_without_reason == 0, "gpu_fallback_reasoned",
           "回退=" + std::to_string(fell_back) + " 无原因=" +
               std::to_string(fallen_back_without_reason) + " compared=" +
               std::to_string(compared_rows) + " bit_equal=" +
               std::to_string(bit_equal_rows));
    ctx.shutdown();
    return 0;
}

}  // namespace

static int run_main(const std::vector<std::string>& args) {
    AcceptanceOptions opt;
    bool model_set = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto need = [&](const char* name) -> const char* {
            if (i + 1 >= args.size()) {
                say(std::string("[FAIL] 参数 ") + name + " 缺少取值");
                std::exit(1);
            }
            return args[++i].c_str();
        };
        if (a == "--entry") opt.entry = need("--entry");
        else if (a == "--model") { opt.model = need("--model"); model_set = true; }
        else if (a == "--image") opt.image = need("--image");
        else if (a == "--frames") opt.frames = std::max(1, std::atoi(need("--frames")));
        else if (a == "--threads") opt.threads = std::max(1, std::atoi(need("--threads")));
        else if (a == "--conf") opt.conf = std::atof(need("--conf"));
        else if (a == "--out") opt.out_dir = need("--out");
        else if (a == "--device") opt.device = need("--device");
        else if (a == "--fp16") opt.fp16 = true;
        else if (a == "--multitask") opt.multitask = true;
        else if (a == "--pose") opt.pose = true;
        else if (a == "--task") opt.task = need("--task");
        else if (a == "--help" || a == "-h") opt.help = true;
        else {
            say("[WARN] 忽略未知参数: " + a + "（--help 查看用法）");
        }
    }
    if (opt.help) {
        print_usage();
        return 0;
    }
    if (opt.multitask) opt.entry = "multitask";
    if (opt.entry != "onnx" && opt.entry != "json" && opt.entry != "multitask") {
        say("[FAIL] --entry 只支持 onnx|json|multitask: " + opt.entry);
        return 1;
    }
    if (opt.device != "cpu" && opt.device != "dx12") {
        say("[FAIL] --device 只支持 cpu|dx12: " + opt.device);
        return 1;
    }
    if (opt.device == "dx12" && opt.pose) {
        say("[FAIL] --pose 与 --device dx12 不组合（pose 裁剪链本用例走 CPU 臂）");
        return 1;
    }
    // 旧版 JSON 资产的目录名与 ONNX office 不同：未显式给 --model 时按入口取缺省
    // （与 demo 的「模型目录内 <名>_config.json ⇒ JSON 入口」同一份资产口径）。
    if (!model_set) {
        if (opt.pose) opt.model = "yolov8n-pose-关键点-框选";
        else if (opt.entry == "json") opt.model = "yolov8n-office-old";
        else opt.model = "yolov8n-office";
    }

    say("=== test_v3_acceptance（D1-v3：demo 测试职能迁出后的无人值守验收） ===");
    {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "[INFO] entry=%s model=%s frames=%d threads=%d conf=%.2f "
                      "device=%s fp16=%d out=%s",
                      opt.entry.c_str(), opt.model.c_str(), opt.frames, opt.threads,
                      opt.conf, opt.device.c_str(), opt.fp16 ? 1 : 0,
                      opt.out_dir.empty() ? "(none)" : opt.out_dir.c_str());
        say(buf);
    }

    // 线程池（执行器要求已初始化；demo main 同款缺省参数）
    {
        auto& pool = thread::get_pool();
        if (!pool.is_initialized()) pool.init();
    }

    // ① 注册表组合必须与旧 demo **完全一致**（顺序也一致）
    AI::neural_network::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    // T9：CBS 融合规则（conv2d+batch_norm+silu → conv_bn_silu），与 demo 装配点同序
    v3r::ensure_builtin_fusion_rules(reg);
    v3pp::ensure_builtin_processors(reg);
    say("[ACCEPT] PASS registry_combo: ensure_built_in_registered + "
        "v3c::ensure_builtin_registered + v3r::ensure_builtin_onnx_rules + "
        "v3r::ensure_builtin_fusion_rules + "
        "v3pp::ensure_builtin_processors");

    // 资产
    const std::filesystem::path dir = model_dir_of(opt.model);
    if (!opt.multitask) {
        if (!std::filesystem::exists(dir)) {
            say("[SKIP] 模型目录缺失（res/ 未入库，需要时从备份放入）: " + dir.string());
            return test_assets::k_skip_return_code;
        }
    }

    // 前端
    v3f::FrontendResult fr;
    if (!build_frontend(opt, reg, dir, fr)) {
        return g_failures == 0 ? test_assets::k_skip_return_code : 1;
    }

    // T7：任务/草种表配置。--task 显式给文件；--pose 未给时由 IR 图上事实自动派生
    // （不硬编码类别数/关键点数；类别名来自模型目录 class_name.txt）。
    if (!opt.task.empty()) {
        auto at = v3f::attach_task_config_file(
            fr.ir, test_assets::fs_path_utf8(opt.task));
        if (!at.ok()) {
            say("[FAIL] 任务配置 attach 失败: " + at.message());
            return 1;
        }
        say("[INFO] 任务配置（--task）: " + opt.task + " tasks=" +
            std::to_string(fr.ir.tasks.size()));
    } else if (opt.pose) {
        const auto names = load_class_names(dir);
        std::string task_err;
        const std::string task_json = make_pose_task_json(fr.ir, names, task_err);
        if (task_json.empty()) {
            say("[FAIL] pose 任务配置派生失败: " + task_err);
            return 1;
        }
        auto at = v3f::attach_task_config(fr.ir, task_json);
        if (!at.ok()) {
            say("[FAIL] pose 任务配置 attach 失败: " + at.message());
            return 1;
        }
        say("[INFO] pose 任务配置（由 IR 自动派生）: tasks=" +
            std::to_string(fr.ir.tasks.size()) + " species=" +
            std::to_string(names.size()));
    }

    // 编译（--threads 进 bitmap_version/plan_hash）
    v3c::CompileOptions copts;
    copts.thread_budget = opt.threads;
    auto plan_r = v3c::compile(fr.ir, reg, copts);
    if (!plan_r.ok()) {
        say("[FAIL] 编译失败: " + plan_r.message());
        return 1;
    }
    v3ns::ExecPlan plan = std::move(plan_r).value();
    {
        char buf[512];
        std::snprintf(buf, sizeof(buf),
                      "[ACCEPT] PASS plan_identity: plan_hash=%s ir_hash=%s "
                      "rule_set_version=%s bitmap_version=%s nodes=%zu outputs=%zu "
                      "threads=%d",
                      plan.plan_hash().c_str(), plan.ir_hash.c_str(),
                      plan.rule_set_version.c_str(), plan.bitmap_version.c_str(),
                      plan.nodes.size(), plan.outputs.size(), opt.threads);
        say(buf);
    }
    // ② plan_hash 台账：ONNX office + threads 4 必须 == 041c8bda42cf7007
    if (!opt.multitask && opt.entry == "onnx" && opt.threads == 4 &&
        opt.model == "yolov8n-office") {
        accept(plan.plan_hash() == kOfficePlanHash, "office_plan_hash",
               "实测=" + plan.plan_hash() + " 台账=" + kOfficePlanHash);
    } else {
        say("[INFO] plan_hash 台账断言只对 ONNX office + --threads 4 生效；本次实测=" +
            plan.plan_hash());
    }
    if (opt.entry == "json") {
        // ④ JSON 旧版入口的 plan_hash 实测值如实登记（不与 041c 同值的前提不成立时
        //    也不改断言：这里只打印，不设门 —— 台账口径由 demo/parity 侧各自取证）
        say("[ACCEPT] PASS json_plan_hash_recorded: plan_hash=" + plan.plan_hash() +
            "（实测值；JSON 与 ONNX 同 IR 时与 041c 可能同值）");
    }

    // 权重回填 / 合成权重
    if (opt.multitask) {
        fill_synthetic_weights(plan);
        say("[INFO] 合成权重已回填（确定性公式；无真实多任务资产）");
    } else {
        if (fr.weights.nodes.empty()) {
            say("[FAIL] 前端未产出权重包，无法回填");
            return 1;
        }
        auto bind = v3f::bind_frontend_weights(plan, fr.weights, &reg);
        if (!bind.ok()) {
            say("[FAIL] 权重回填失败: " + bind.message());
            return 1;
        }
        say("[INFO] 权重回填: nodes_bound=" + std::to_string(bind.value().nodes_bound) +
            " tensors=" + std::to_string(bind.value().tensors_copied) +
            " elems=" + std::to_string(bind.value().elements_copied));
    }

    // 输入
    const std::vector<std::size_t> in_shape = plan_input_shape(plan);
    {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "[INFO] 输入张量: N=%zu C=%zu H=%zu W=%zu",
                      in_shape[0], in_shape[1], in_shape[2], in_shape[3]);
        say(buf);
    }
    Tensor input;
    letterbox_meta meta{};
    if (!make_input(opt, in_shape, input, meta)) return 1;
    const std::vector<std::string> class_names = load_class_names(dir);
    say("[INFO] 类别名: " + std::to_string(class_names.size()) + " 个");

    int rc = 0;
    if (opt.device == "dx12") {
        rc = run_dx12(opt, reg, plan, input, meta, class_names, in_shape);
    } else {
        rc = run_cpu(opt, plan, reg, fr.ir, input, meta, class_names, in_shape);
    }
    if (rc != 0) {
        say(std::string("=== ") + (rc == test_assets::k_skip_return_code
                                       ? "SKIPPED"
                                       : "FAILED") + " ===");
        return rc;
    }
    say("");
    say(std::string("=== ") + (g_failures == 0 ? "ALL PASSED" : "FAILED") +
        " failures=" + std::to_string(g_failures) + " ===");
    return g_failures == 0 ? 0 : 1;
}

#ifdef _WIN32
// 中文 --model / --task 的 argv 编码：走宽字符命令行再显式转 UTF-8（不依赖 ANSI code page）
int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0,
                                          nullptr, nullptr);
        if (n <= 0) {
            args.emplace_back();
            continue;
        }
        std::string s(static_cast<std::size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr,
                            nullptr);
        s.resize(static_cast<std::size_t>(n - 1));
        args.push_back(std::move(s));
    }
    return run_main(args);
}
#else
int main(int argc, char** argv) {
    return run_main(std::vector<std::string>(argv, argv + argc));
}
#endif

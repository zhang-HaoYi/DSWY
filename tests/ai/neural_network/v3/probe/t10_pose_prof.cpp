// t10_pose_prof.cpp - T10 阶段 2 取证探针：真实 pose 单帧逐节点墙钟
//
// 方案：docs/compose/plans/2026-11-29-yolov8-pose-原生接入与提速.md §6 T10
// 口径（§1 C8）：阶段 2 只报比值/分布，不判 FAIL；本探针只**取证**，不做判定。
//
// 本探针做的事（与 examples/yolov8_demo/run_yolov8.cpp 的 V3 CPU 路径同源）：
//   1) 真资产 lowering：yolov8n-pose-关键点-框选.onnx（nodes=38 outputs=2）
//   2) compile：thread_budget = runtime 线程池 core_threads()（与 demo 同源）
//   3) bind_frontend_weights
//   4) 读 input_letterbox_C_real.npy（gitignored 必需输入）
//   5) 用 demo 同款 SessionOptions 跑 N 帧（max_inflight=1 / latest / inline_intraop）
//   6) profile 层落盘 v3_profile.csv / _frames.csv / .json（dir 由 --profile-dir 指定，
//      缺省 build/t14_pose_evidence/t10_prof）
//   7) 输出两张图输出的原始字节 + fnv1a64，供「改前 vs 改后」memcmp 正确性门
//
// 关键：本 target 用 COMPILE_DEFS 带 MYLIB_V3_PROFILE=1（见 probe/CMakeLists.txt），
// 且把 executor.cpp / profile_layer.cpp **直接编进本 target**，因此不需要重编
// mylib_ai_neural_network_v3_executor 库、不改 include/debug/debug_config.hpp、
// 不加命令行 -D、不碰 CMakeCache（C7/C9）。

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "AI/neural_network/core/tensor.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/ir/validate.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/run/executor.h"
#include "AI/neural_network/v3/run/profile_layer.h"
#include "AI/neural_network/v3/run/processors/builtin_processors.h"
#include "thread/pool.hpp"

namespace nn = AI::neural_network;
namespace v3 = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;
namespace v3prof = AI::neural_network::v3::profile;

using nn::Tensor;

// 调试层实例：dir 显式给出（宏 MYLIB_V3_PROFILE_DECLARE_LAYER 只支持缺省 ""），
// 因此这里用等价的显式构造。目录必须已存在（层不创建目录）。
//
// T10 修复轮 F1：dir 改为**运行期可指定**（`--profile-dir <dir>`，缺省仍为旧路径以
// 保持既有命令行兼容）。原实现是静态对象 + 硬编码目录，任何一次运行都会覆盖上一次
// 的证据（23:16 的 gate 复跑就是这样覆盖掉 60 帧基线 CSV 的）。现在把层对象放到
// main 里按参数构造，取证表 / gate 复跑 / A/B 各臂各写独立目录，永不互相覆盖。
static std::string g_profile_dir = "build/t14_pose_evidence/t10_prof";
#if MYLIB_V3_PROFILE
static std::unique_ptr<v3prof::layer> g_v3_profile;
#endif

static std::uint64_t fnv1a64(const void* data, std::size_t n) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

static std::vector<unsigned char> read_file(const std::string& path, std::string& err) {
    std::vector<unsigned char> out;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        err = "open failed: " + path;
        return out;
    }
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n <= 0) {
        std::fclose(f);
        err = "empty file: " + path;
        return out;
    }
    out.resize(static_cast<std::size_t>(n));
    const std::size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (got != out.size()) {
        err = "short read: " + path;
        out.clear();
    }
    return out;
}

// 读取 .npy（'<f4'、C 序）
static bool read_npy_f32(const std::string& path, std::vector<float>& data,
                         std::vector<std::size_t>& shape, std::string& err) {
    std::vector<unsigned char> bytes = read_file(path, err);
    if (bytes.size() < 10) {
        err = "npy too small: " + path;
        return false;
    }
    if (std::memcmp(bytes.data(), "\x93NUMPY", 6) != 0) {
        err = "npy magic mismatch: " + path;
        return false;
    }
    const int major = bytes[6];
    std::size_t header_len = 0;
    std::size_t header_off = 0;
    if (major == 1) {
        header_len = static_cast<std::size_t>(bytes[8]) |
                     (static_cast<std::size_t>(bytes[9]) << 8);
        header_off = 10;
    } else if (major == 2 || major == 3) {
        header_len = static_cast<std::size_t>(bytes[8]) |
                     (static_cast<std::size_t>(bytes[9]) << 8) |
                     (static_cast<std::size_t>(bytes[10]) << 16) |
                     (static_cast<std::size_t>(bytes[11]) << 24);
        header_off = 12;
    } else {
        err = "npy version unsupported";
        return false;
    }
    if (header_off + header_len > bytes.size()) {
        err = "npy header truncated";
        return false;
    }
    const std::string header(reinterpret_cast<const char*>(bytes.data() + header_off),
                             header_len);
    if (header.find("'<f4'") == std::string::npos ||
        header.find("'fortran_order': False") == std::string::npos) {
        err = "npy not <f4 C-order: " + header;
        return false;
    }
    const std::size_t lp = header.find('(');
    const std::size_t rp = header.find(')', lp == std::string::npos ? 0 : lp);
    if (lp == std::string::npos || rp == std::string::npos) {
        err = "npy shape missing";
        return false;
    }
    shape.clear();
    std::size_t i = lp + 1;
    while (i < rp) {
        while (i < rp && (header[i] == ' ' || header[i] == ',')) ++i;
        if (i >= rp) break;
        long v = 0;
        bool any = false;
        while (i < rp && header[i] >= '0' && header[i] <= '9') {
            v = v * 10 + (header[i] - '0');
            ++i;
            any = true;
        }
        if (!any) break;
        shape.push_back(static_cast<std::size_t>(v));
        while (i < rp && header[i] != ',') ++i;
    }
    std::size_t n = 1;
    for (std::size_t d : shape) n *= d;
    const std::size_t data_off = header_off + header_len;
    if (bytes.size() - data_off != n * sizeof(float)) {
        err = "npy payload size mismatch: " +
              std::to_string(bytes.size() - data_off) + " vs " +
              std::to_string(n * sizeof(float));
        return false;
    }
    data.resize(n);
    std::memcpy(data.data(), bytes.data() + data_off, n * sizeof(float));
    return true;
}

static std::string shape_text(const Tensor& t) {
    std::string s = "[";
    for (std::size_t i = 0; i < t.ndim(); ++i) {
        s += (i ? "," : "") + std::to_string(t.dim(i));
    }
    return s + "]";
}

static bool write_bytes(const std::string& path, const void* p, std::size_t n) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const std::size_t got = std::fwrite(p, 1, n, f);
    std::fclose(f);
    return got == n;
}

static double percentile_nearest_rank(std::vector<double> v, double pct) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double rank = std::ceil(pct / 100.0 * static_cast<double>(v.size()));
    std::size_t idx = (rank < 1.0) ? 0 : static_cast<std::size_t>(rank - 1.0);
    if (idx >= v.size()) idx = v.size() - 1;
    return v[idx];
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    int frames = 20;
    int warmup = 3;
    int budget = 0;  // 0 = 用线程池 core_threads()（与 demo 同源）
    std::string golden_dir;  // 非空 ⇒ 与该目录下 out0/out1.bin 做 memcmp
    std::string tag = "base";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](int& dst) {
            if (i + 1 < argc) dst = std::atoi(argv[++i]);
        };
        auto nexts = [&](std::string& dst) {
            if (i + 1 < argc) dst = argv[++i];
        };
        if (a == "--frames") next(frames);
        else if (a == "--warmup") next(warmup);
        else if (a == "--budget") next(budget);
        else if (a == "--golden") nexts(golden_dir);
        else if (a == "--tag") nexts(tag);
        else if (a == "--profile-dir") nexts(g_profile_dir);
    }
    if (frames < 1) frames = 1;
    if (warmup < 0) warmup = 0;

#if MYLIB_V3_PROFILE
    g_v3_profile = std::make_unique<v3prof::layer>(g_profile_dir.c_str());
#endif

    std::printf("[probe] t10_pose_prof start tag=%s frames=%d warmup=%d\n", tag.c_str(),
                frames, warmup);
#if MYLIB_V3_PROFILE
    std::printf("[probe] MYLIB_V3_PROFILE=1 profile_dir=%s\n", g_profile_dir.c_str());
#else
    std::printf("[probe] MYLIB_V3_PROFILE=0 —— 本探针必须在 =1 下构建，否则无逐节点行\n");
#endif

    auto& pool = ::thread::get_pool();
    if (!pool.is_initialized()) pool.init();
    const int core_threads = static_cast<int>(pool.core_threads());
    std::printf("[pool] initialized core_threads=%d\n", core_threads);

    nn::ensure_built_in_registered();
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);
    v3::run::processors::ensure_builtin_processors(reg);
    std::printf("rule_set_version=%s\n", reg.rule_set_version().c_str());

    // ── 1) 真资产 lowering ────────────────────────────────────────────────
    const std::string model_path =
        "examples/yolov8_demo/res/models/yolov8n-pose-关键点-框选/"
        "yolov8n-pose-关键点-框选.onnx";
    v3f::FrontendDiagnostics diag;
    const std::filesystem::path fs_path(std::u8string(model_path.begin(), model_path.end()));
    auto lower_r = v3f::lower_onnx_file(fs_path, &reg, &diag);
    if (!lower_r.ok()) {
        std::printf("[lower] FAILED error=%s detail=%s\n", lower_r.message().c_str(),
                    diag.detail.c_str());
        return 2;
    }
    v3f::FrontendResult fn = std::move(lower_r).value();
    const v3::Ir& ir = fn.ir;
    std::printf("[lower] ok nodes=%zu outputs=%zu\n", ir.nodes.size(), ir.outputs.size());
    if (ir.nodes.size() != 38 || ir.outputs.size() != 2) {
        std::printf("[lower] 资产口径不符（期望 nodes=38 outputs=2）\n");
        return 2;
    }
    {
        const v3::ValidateReport rep = v3::validate(ir, reg);
        std::printf("[validate] diagnostics=%zu\n", rep.diagnostics.size());
    }

    // ── 2) compile ───────────────────────────────────────────────────────
    const int use_budget = (budget > 0) ? budget : core_threads;
    v3c::CompileOptions copts;
    copts.thread_budget = use_budget;
    copts.variant = v3::PlanVariant::infer;
    auto plan_r = v3c::compile(ir, reg, copts);
    if (!plan_r.ok()) {
        std::printf("[compile] FAILED: %s\n", plan_r.message().c_str());
        return 2;
    }
    v3::ExecPlan plan = std::move(plan_r).value();
    std::printf("[compile] nodes=%zu outputs=%zu budget=%d plan_hash=%s ir_hash=%s "
                "rule_set_version=%s bitmap_version=%s\n",
                plan.nodes.size(), plan.outputs.size(), use_budget,
                plan.plan_hash().c_str(), plan.ir_hash.c_str(),
                plan.rule_set_version.c_str(), plan.bitmap_version.c_str());

    // ── 3) bind 权重 ─────────────────────────────────────────────────────
    auto bind_r = v3f::bind_frontend_weights(plan, fn.weights, &reg);
    if (!bind_r.ok()) {
        std::printf("[bind] FAILED: %s\n", bind_r.message().c_str());
        return 2;
    }
    std::printf("[bind] nodes_bound=%d tensors=%zu elems=%zu bn_running=%zu\n",
                bind_r.value().nodes_bound, bind_r.value().tensors_copied,
                bind_r.value().elements_copied, bind_r.value().bn_running_sets);

    // ── 4) 输入真值 ──────────────────────────────────────────────────────
    std::vector<float> in_vals;
    std::vector<std::size_t> in_shape;
    std::string io_err;
    const std::string in_path = "build/t14_pose_evidence/input_letterbox_C_real.npy";
    if (!read_npy_f32(in_path, in_vals, in_shape, io_err)) {
        std::printf("[input] FAILED: %s\n", io_err.c_str());
        return 2;
    }
    if (in_shape != std::vector<std::size_t>({1, 3, 640, 640})) {
        std::printf("[input] shape 不符（期望 [1,3,640,640]）\n");
        return 2;
    }
    std::printf("[input] shape=[1,3,640,640] elems=%zu fnv1a64=%016llx\n", in_vals.size(),
                static_cast<unsigned long long>(
                    fnv1a64(in_vals.data(), in_vals.size() * sizeof(float))));
    Tensor input({1, 3, 640, 640}, in_vals);

    // ── 5) Session（demo 同款选项） ──────────────────────────────────────
    v3run::SessionOptions sopts;
    sopts.max_inflight = 1;
    sopts.policy = v3run::DeliveryPolicy::latest;
    sopts.inline_intraop = true;
    sopts.use_block_kernels = true;
    v3run::Session sess(plan, sopts);
    if (!sess.valid()) {
        std::printf("[session] invalid: %s\n", sess.error().c_str());
        return 2;
    }

    for (int i = 0; i < warmup; ++i) {
        auto r = sess.run_frame({input});
        if (!r.ok()) {
            std::printf("[warmup] frame %d FAILED: %s\n", i, r.message().c_str());
            return 3;
        }
    }
    std::printf("[run] warmup=%d done, measuring %d frames\n", warmup, frames);

    std::vector<double> walls;
    walls.reserve(static_cast<std::size_t>(frames));
    std::vector<Tensor> last_out;
    for (int i = 0; i < frames; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        auto r = sess.run_frame({input});
        const auto t1 = std::chrono::steady_clock::now();
        if (!r.ok()) {
            std::printf("[run] frame %d FAILED: %s\n", i, r.message().c_str());
            return 3;
        }
        const double ms =
            std::chrono::duration<double, std::milli>(t1 - t0).count();
        walls.push_back(ms);
        last_out = std::move(r).value();
        std::printf("[frame] i=%d wall_ms=%.3f\n", i, ms);
    }

    const v3run::SessionStats st = sess.stats();
    std::printf("[stats] plan_hash=%s node_count=%d blocks_dispatched=%llu "
                "blocks_completed=%llu nodes_inlined=%d inline_waits=%llu "
                "block_kernel_nodes=%d block_kernel_fallback_nodes=%d "
                "inline_policy=%s inline_intraop=%d max_inflight=%d\n",
                st.plan_hash.c_str(), st.node_count,
                static_cast<unsigned long long>(st.blocks_dispatched),
                static_cast<unsigned long long>(st.blocks_completed), st.nodes_inlined,
                static_cast<unsigned long long>(st.inline_waits), st.block_kernel_nodes,
                st.block_kernel_fallback_nodes,
                st.inline_policy.c_str(), st.inline_intraop ? 1 : 0,
                st.max_inflight);
    {
        std::string nb;
        for (std::size_t i = 0; i < st.node_blocks.size(); ++i) {
            nb += "n";
            if (i < 10) nb += "0";
            nb += std::to_string(i) + ":" + std::to_string(st.node_blocks[i].second) + " ";
        }
        std::printf("[stats] node_blocks=%s\n", nb.c_str());
    }
    std::printf("[wall] p50=%.3f p90=%.3f min=%.3f max=%.3f mean=%.3f n=%zu\n",
                percentile_nearest_rank(walls, 50.0), percentile_nearest_rank(walls, 90.0),
                *std::min_element(walls.begin(), walls.end()),
                *std::max_element(walls.begin(), walls.end()),
                std::accumulate(walls.begin(), walls.end(), 0.0) /
                    static_cast<double>(walls.size()),
                walls.size());

    // ── 6) 输出字节（正确性门用） ────────────────────────────────────────
    std::printf("[out] count=%zu\n", last_out.size());
    for (std::size_t i = 0; i < last_out.size(); ++i) {
        const Tensor& t = last_out[i];
        const std::uint64_t h = fnv1a64(t.data(), t.size() * sizeof(float));
        double sum = 0.0;
        for (std::size_t k = 0; k < t.size(); ++k) sum += static_cast<double>(t.data()[k]);
        std::printf("[out] #%zu shape=%s elems=%zu fnv1a64=%016llx sum=%.9g\n", i,
                    shape_text(t).c_str(), t.size(),
                    static_cast<unsigned long long>(h), sum);
        const std::string p = g_profile_dir + std::string("/out") + std::to_string(i) + ".bin";
        if (!write_bytes(p, t.data(), t.size() * sizeof(float))) {
            std::printf("[out] write FAILED %s\n", p.c_str());
        }
    }

    // ── 7) 正确性门：与 golden 目录 memcmp ───────────────────────────────
    int gate_fail = 0;
    if (!golden_dir.empty()) {
        for (std::size_t i = 0; i < last_out.size(); ++i) {
            const std::string gp = golden_dir + "/out" + std::to_string(i) + ".bin";
            std::string err;
            const std::vector<unsigned char> g = read_file(gp, err);
            const std::size_t n = last_out[i].size() * sizeof(float);
            if (g.size() != n) {
                std::printf("[gate] #%zu golden missing/size %zu vs %zu (%s)\n", i, g.size(),
                            n, err.c_str());
                ++gate_fail;
                continue;
            }
            const bool eq = std::memcmp(g.data(), last_out[i].data(), n) == 0;
            double max_abs = 0.0;
            const float* gv = reinterpret_cast<const float*>(g.data());
            for (std::size_t k = 0; k < last_out[i].size(); ++k) {
                const double d = std::fabs(static_cast<double>(gv[k]) -
                                           static_cast<double>(last_out[i].data()[k]));
                if (d > max_abs) max_abs = d;
            }
            std::printf("[gate] out#%zu memcmp_zero=%d max_abs=%.9g\n", i, eq ? 1 : 0,
                        max_abs);
            if (!eq) ++gate_fail;
        }
    }
    std::printf("[gate] golden=%s failures=%d\n",
                golden_dir.empty() ? "(none)" : golden_dir.c_str(), gate_fail);

#if MYLIB_V3_PROFILE
    const int fr = g_v3_profile ? g_v3_profile->flush_now() : -1;
    std::printf("[profile] flush_now=%d dir=%s\n", fr, g_profile_dir.c_str());
#else
    std::printf("[profile] disabled\n");
#endif

    std::printf("[probe] done frames=%d gate_failures=%d\n", frames, gate_fail);
    return gate_fail == 0 ? 0 : 4;
}

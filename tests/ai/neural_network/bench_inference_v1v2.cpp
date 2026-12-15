// bench_inference_v1v2.cpp - V1 / V2 推理两臂基准（真实 yolov8n + 合成图对照）
//
// 测什么（测量协议，T4a 修复轮：合成小图的 2.27× 不足以作性能结论，改用真实 yolov8n）：
// - **图的三档**（`--graphs office,official,synthetic`）：
//   ① office   —— `examples/yolov8_demo/res/models/yolov8n-office-old/` 的**配对产物**
//                  （`*_config.json` 走 `ConfigParser::parse_json` → `build_dag`；
//                   `*.onnx` 走 `engine->load`）。**结论以本档为准**（真实模型主力档）。
//   ② official —— `tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx` 官方直出：
//                  `versioning::onnx::load_ultralytics_onnx` 识别 → `save_recognized_onnx`
//                  写**临时**库内融合形态（RAII 清理，不留垃圾）→ `engine->load`。
//   ③ synthetic —— 合成确定性小图（无外部资产），只作对照，不据此下结论。
// - **吞吐档**：在途 3（`--max-inflight`），两臂各自跑同一串确定性帧，墙钟吞吐（帧/秒）之比。
// - **单帧延迟档**：在途恒 1（提交 1 帧 → 取走 1 帧）**单独成档**，不与流水线档混算。
// - **两档到达节奏**：① 真实到达间隔（`--interval-us`，缺省 3000µs = 3ms，**非 0**）
//   —— **结论以本档为准**；② 零间隔（submit 背靠背、**不施加背压**）—— **只作下限观察**，
//   不据此判红绿；该档会让「满队列丢最旧」真实发生，故吞吐会被丢帧钳住，
//   只报数（连同 dropped）不下结论。
// - **intraop 成对档（T4b）**：`--tiers intraop` —— 同进程、在途 1、**逐轮交替**测
//   `intraop=1`（T4a 基线：算子内多线程内核不激活）与 `intraop=N`（T4b 新内核），
//   报两档 p50/p95/p99 与吞吐之比 ⇒ 度量「算子内并行对单帧延迟的净收益」。
//   **该档不参与**下面的 2.5× 与单帧断言（阈值原样），且只允许在同一进程内看比值
//   （方案 R12：禁止跨窗口比较）。
//
// 测量协议（必须落实，否则数据不可用）：
// 1. **预热**：每臂每图在正式采样前丢弃 ≥10 帧（`--warmup`，缺省 12，解析时下限钉 10）；
//    并且**每轮计时前**再用同一台引擎丢弃 `--round-warmup` 帧（缺省 6）——每轮都重建引擎，
//    冷启动（算子缓存首分配 / 池线程首次计算 / 页错误 / CPU 频率爬升）会让「同一档三轮」
//    出现逐轮上扬的伪趋势，轮内预热就是为消除它（否则中位数会被冷启动污染）。
// 2. **样本**：每轮正式采样 ≥200 帧（`--frames` / `--latency-frames` 缺省 200）。
// 3. **重复 3 轮取中位数**（`--rounds`，缺省 3）；每轮报 p50 / p95 / p99 与平均帧耗时。
// 4. **两臂同输入**：同一份确定性张量（固定 LCG 种子，8 帧轮转池），并做 C3 对拍
//    （V1/V2 同输入 predict：原始输出最大绝对差 + 检测框集合一致），口径同
//    `test_parallel_inference.cpp` 的 C3 用例。对拍单独用 conf_threshold=0.01
//    （同 test_ultralytics_recognizer 口径）——噪声输入在 0.25 下几乎全滤空，
//    框集合比较会退化成「0 框对 0 框」；**该阈值只用于对拍，不影响计时档**。
// 5. **必须打印**：实际后端、CPU 型号 / 并行度 / SIMD 实现（GPU 档打适配器名 + 驱动版本；
//    缺省只跑 CPU，`--device rhi` 时两臂引擎接线到 RHI 并**逐臂打印实测设备**）、
//    图规模（算子数、参数量）、在途数、间隔、intra-op 设置。
//
// 输入分辨率（`--input-hw`，缺省 640 = yolov8n 原生）：
// - 同一份真实权重与图结构，只改输入边长；耗时随像素数近线性（实测 640: V1 ≈2649ms/帧、
//   320: ≈651ms/帧、160: ≈169ms/帧）。**CPU 后端在本机跑不满「640 + 200 帧 × 3 轮」**
//   （单臂单轮就要 ≈9 分钟），故正式采样协议（200 帧 × 3 轮）用 `--input-hw 160` 落地，
//   640 原生分辨率的结论以少帧诊断档补充（见检查点「未完成项/遗留风险」）。
//   这是**分辨率口径的取舍**，不是把结论建立在合成图上：图与权重都是真实 yolov8n。
//
// 断言（`--assert`，阈值**原样**，不允许放宽）：
// - 真实模型 real 档 3 帧在途吞吐 **≥2.5×V1**；
// - 真实模型单帧延迟档 **V2 ≤ V1**（p50，e2e）；
// - 两臂输出一致（C3，≤1e-5 且框集合一致）。
// 不通过就如实报数字（退出码 2），不得改阈值、不得删断言。短跑（frames<20 或未加
// `--assert`）只自检框架跑通，不做性能断言。
//
// T4 追加（只增，既有断言/阈值一行未动）：V3 三臂 —— V1 / V3-manual（JSON 前端）/
// V3-ONNX（ONNX 前端），逐轮交替（round i：V1 → manual → ONNX），office/official
// 图档各跑 real 与 latency 档；断言 V3 吞吐 ≥ V1、V3 单帧 e2e p50 ≤ V1、
// ONNX/manual 吞吐比 ∈ [0.75,1.33]（无系统性差异，比值落盘）。
// 只用未融合 37 节点计划：注册表不登记融合规则（T3 决策 D：conv_bn_silu 三源权重
// 合成未实现，T9 前不启用融合 arm）。
//
// 纪律：缺省只跑 CPU 后端；`--device rhi` 时按 T5 接线跑 GPU（逐臂 device 自证、
// 不一致即「测量无效（设备未接线）」跳过判定）；不碰 GPU/DX12 探针（R10 调试层探测除外）；
// 不跑 test_yolov8* / run_yolov8.exe；不改阈值。

#include "AI/neural_network/inference/i_inference_engine.h"
#include "AI/neural_network/inference/inference_engine.h"
#include "AI/neural_network/inference/parallel_inference_engine.h"
#include "AI/neural_network/inference/async_parallel_engine.h"
#include "AI/neural_network/inference/post_processor.h"
#include "AI/neural_network/core/config.h"
#include "AI/neural_network/core/gemm.h"
#include "AI/neural_network/core/cpu_dispatch.h"
#include "AI/neural_network/core/tensor.h"
// T4c：intraop 成对档跑完打印决策器观测面（get_intraop_sched_stats）
#include "AI/neural_network/core/intraop_scheduler.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/versioning/checkpoint_io.h"
#include "AI/neural_network/versioning/onnx/ultralytics_recognizer.h"
#include "AI/neural_network/compute/compute_context.h"

// T4：V3 三臂（V1 / V3-manual / V3-ONNX）——执行器只消费 ExecPlan
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/exec_plan.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/frontend/frontend.h"
#include "AI/neural_network/v3/frontend/json/frontend_json.h"
#include "AI/neural_network/v3/frontend/onnx/frontend_onnx.h"
#include "AI/neural_network/v3/frontend/weight_bind.h"
#include "AI/neural_network/v3/registry/builtin_rules.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/executor.h"
// T3（纯追加）：V3 GPU 臂——单帧顺序 GPU 执行器（GpuExecSession）。既有 CPU 臂仍走
// run::Session；两者只共享 ExecPlan 与核心算子，互不改语义。
#include "AI/neural_network/v3/run/gpu_executor.h"

#include "asset_skip.h"          // 真实模型资产缺失的统一跳过语义（缺 → 77；严格 → 1）
#include "runtime/thread_pool.hpp"
#include "message/print.hpp"

#include <algorithm>
#include <any>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef SOURCE_DIR
#define SOURCE_DIR "."
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>
#include <d3d12.h>
// T5 R10：DX 调试层探测（D3D12GetDebugInterface + 设备侧 ID3D12InfoQueue 结论）
#include "rhi/directx12/dx12_context.h"
#endif

using namespace AI::neural_network;
using namespace AI::neural_network::inference;

// T2 性能调试层：bench 是 T5 的证据来源，必须在**命名空间作用域**（main 所在 TU）里
// 挂一个静态实例 —— 否则 MYLIB_V3_PROFILE=1 的构建跑 bench 会零输出（全仓此前无任何
// layer 实例）。关闭态（缺省 0）下这两行整体消失：include 仍是空壳头，宏展开为空。
#include "AI/neural_network/v3/run/profile_layer.h"
MYLIB_V3_PROFILE_DECLARE_LAYER(g_v3_profile);

namespace onnx_std = AI::neural_network::versioning::onnx;
namespace v3ns = AI::neural_network::v3;
namespace v3c = AI::neural_network::v3::compile;
namespace v3f = AI::neural_network::v3::frontend;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;

namespace {

// ==============================================================================
// 参数
// ==============================================================================

// 图档名（与 --graphs 取值一致）
const char* const kGraphOffice = "office";
const char* const kGraphOfficial = "official";
const char* const kGraphSynthetic = "synthetic";

// ── T5 R10：D3D12 调试层状态（两臂同进程同状态；探测方式见 dx12_context.h 注释）──
// 有 SDK 探测失败 ⇒ 记 OFF/未知口径（R10）；状态 ON ⇒ 性能断言不作为结论（R10/R11）。
std::string debug_layer_state() {
#if defined(_WIN32)
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (ctx.available() && ctx.backend() != rhi::backend_type::directx12) {
        return "N/A(非DX12后端)";   // 调试层探测只对 DX12 有意义
    }
    return rhi::directx12::probe_dx12_debug_layer().label();
#else
    return "N/A(非 Windows)";
#endif
}

bool debug_layer_enabled() {
#if defined(_WIN32)
    return rhi::directx12::probe_dx12_debug_layer().enabled();
#else
    return false;
#endif
}

struct BenchArgs {
    // ── 测量协议（缺省即正式采样口径：≥200 帧 × 3 轮取中位数，预热 ≥10 帧）──
    int frames = 200;           // 吞吐档每臂每轮帧数
    int latency_frames = 200;   // 单帧延迟档每臂每轮帧数
    int rounds = 3;             // 重复轮数（取中位数）
    int warmup = 12;            // 预热帧数（每臂每图一次；丢弃；解析时下限 10）
    int round_warmup = 6;       // 轮内预热帧数（每轮计时前用**同一台引擎**丢弃，消除冷启动趋势）
    // ── 节奏与并发 ──
    int interval_us = 3000;     // real 档到达间隔（3ms；**非 0**）
    int max_inflight = 3;       // 吞吐档在途上限（方案 C4 缺省 3）
    int intraop = 0;            // V2 算子内并行宽度；0 = 引擎自动（T2 起 = 物理并行度）
    int max_frames = 3;         // V2 引擎内帧并发上限（T2 起与 ParallelInferenceEngine 缺省
                                // 及 AsyncParallelEngine::max_inflight 对齐 = 3）
    // ── 图与输入 ──
    int input_hw = 640;         // 真实模型的输入边长（yolov8n 原生 640；320 仅加速验证）
    std::vector<std::string> graphs = {kGraphOffice, kGraphOfficial, kGraphSynthetic};
    std::vector<std::string> tiers = {"real", "zero", "latency", "intraop"};
    // ── 其他 ──
    bool device_rhi = false;    // --device rhi（T5 修复轮：经 make_engine set_device
                                // 接到两臂引擎设备；缺省 false = CPU，行为不变）
    bool do_assert = false;     // --assert 启用性能验收断言
};

std::vector<std::string> split_list(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (const char c : s) {
        if (c == ',' || c == ' ') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool has_entry(const std::vector<std::string>& v, const std::string& key) {
    return std::find(v.begin(), v.end(), key) != v.end();
}

BenchArgs parse_args(int argc, char** argv) {
    BenchArgs a;
    // 环境变量优先于缺省（便于 CI/脚本控制短跑）
    if (const char* e = std::getenv("MYLIB_BENCH_FRAMES")) {
        const int v = std::atoi(e);
        if (v > 0) a.frames = v;
    }
    if (const char* e = std::getenv("MYLIB_BENCH_INTERVAL_US")) {
        const int v = std::atoi(e);
        if (v >= 0) a.interval_us = v;
    }
    if (const char* e = std::getenv("MYLIB_BENCH_DEVICE")) {
        a.device_rhi = (std::strcmp(e, "rhi") == 0);
    }
    if (const char* e = std::getenv("MYLIB_BENCH_ASSERT")) {
        a.do_assert = (std::strcmp(e, "1") == 0);
    }
    if (const char* e = std::getenv("MYLIB_BENCH_ROUNDS")) {
        const int v = std::atoi(e);
        if (v > 0) a.rounds = v;
    }
    if (const char* e = std::getenv("MYLIB_BENCH_GRAPHS")) {
        a.graphs = split_list(e);
    }
    if (const char* e = std::getenv("MYLIB_BENCH_TIERS")) {
        a.tiers = split_list(e);
    }
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        auto next_int = [&](int fallback) {
            if (i + 1 < argc) return std::atoi(argv[++i]);
            return fallback;
        };
        auto next_str = [&](const std::string& fallback) {
            if (i + 1 < argc) return std::string(argv[++i]);
            return fallback;
        };
        if (s == "--frames") a.frames = std::max(1, next_int(a.frames));
        else if (s == "--latency-frames")
            a.latency_frames = std::max(1, next_int(a.latency_frames));
        else if (s == "--rounds") a.rounds = std::max(1, next_int(a.rounds));
        else if (s == "--warmup") a.warmup = std::max(10, next_int(a.warmup));
        else if (s == "--round-warmup") a.round_warmup = std::max(0, next_int(a.round_warmup));
        else if (s == "--interval-us") a.interval_us = std::max(0, next_int(a.interval_us));
        else if (s == "--max-inflight") a.max_inflight = std::max(1, next_int(a.max_inflight));
        else if (s == "--intraop") a.intraop = std::max(0, next_int(a.intraop));
        else if (s == "--max-frames") a.max_frames = std::max(1, next_int(a.max_frames));
        else if (s == "--input-hw") a.input_hw = std::max(32, next_int(a.input_hw));
        else if (s == "--graphs") a.graphs = split_list(next_str(""));
        else if (s == "--tiers") a.tiers = split_list(next_str(""));
        else if (s == "--device") {
            if (i + 1 < argc) a.device_rhi = (std::string(argv[++i]) == "rhi");
        } else if (s == "--assert") a.do_assert = true;
        else if (s == "--help" || s == "-h") {
            std::printf(
                "用法: bench_inference_v1v2 [--graphs office,official,synthetic] "
                "[--tiers real,zero,latency,intraop] [--frames N] [--latency-frames N] "
                "[--rounds N] [--warmup N] [--round-warmup N] [--interval-us US] "
                "[--max-inflight N] "
                "[--intraop N] [--max-frames N] [--input-hw N] [--device cpu|rhi] "
                "[--assert]\n"
                "  缺省: --graphs office,official,synthetic --tiers real,zero,latency,intraop "
                "--frames 200 --latency-frames 200 --rounds 3 --warmup 12 "
                "--round-warmup 6 --interval-us 3000 --max-inflight 3 --input-hw 640\n"
                "  环境变量: MYLIB_BENCH_FRAMES / MYLIB_BENCH_INTERVAL_US / "
                "MYLIB_BENCH_DEVICE / MYLIB_BENCH_ASSERT / MYLIB_BENCH_ROUNDS / "
                "MYLIB_BENCH_GRAPHS / MYLIB_BENCH_TIERS\n");
            std::exit(0);
        }
    }
    if (a.graphs.empty()) a.graphs = {kGraphOffice, kGraphOfficial, kGraphSynthetic};
    if (a.tiers.empty()) a.tiers = {"real", "zero", "latency", "intraop"};
    return a;
}

// ==============================================================================
// 适配器与驱动信息（自证）
// ==============================================================================

const char* backend_name(rhi::backend_type t) {
    switch (t) {
        case rhi::backend_type::directx12: return "DX12";
        case rhi::backend_type::opengl:    return "OpenGL";
        case rhi::backend_type::vulkan:    return "Vulkan";
        case rhi::backend_type::none:      return "none";
        default:                           return "unknown";
    }
}

#if defined(_WIN32)
// 按适配器名匹配 DXGI 适配器，取其 UMD 驱动版本（CheckInterfaceSupport(ID3D12Device)）。
// 匹配不到时退回第一张适配器并标注。取不到返回 "unknown"。
std::string dxgi_driver_version_for(const std::string& want_name) {
    IDXGIFactory* factory = nullptr;
    if (FAILED(CreateDXGIFactory(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&factory))) ||
        !factory) {
        return "unknown";
    }
    std::string result = "unknown";
    std::string first_name;
    std::string first_version;
    IDXGIAdapter* adapter = nullptr;
    for (UINT i = 0;
         factory->EnumAdapters(i, &adapter) != DXGI_ERROR_NOT_FOUND && adapter; ++i) {
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(adapter->GetDesc(&desc))) {
            char name[256] = {};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name,
                                static_cast<int>(sizeof(name) - 1), nullptr, nullptr);
            std::string version = "unknown";
            LARGE_INTEGER umd{};
            if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(ID3D12Device), &umd))) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                              static_cast<unsigned>(HIWORD(umd.HighPart)),
                              static_cast<unsigned>(LOWORD(umd.HighPart)),
                              static_cast<unsigned>(HIWORD(umd.LowPart)),
                              static_cast<unsigned>(LOWORD(umd.LowPart)));
                version = buf;
            }
            if (first_name.empty()) {
                first_name = name;
                first_version = version;
            }
            if (want_name == name) {
                result = version;
                adapter->Release();
                break;
            }
        }
        adapter->Release();
        adapter = nullptr;
    }
    factory->Release();
    // 未按名字命中：退回首张适配器版本（并在调用处标注来源）
    if (result == "unknown" && !first_version.empty()) {
        result = first_version + "(" + first_name + ")";
    }
    return result;
}
#endif

// 打印实际执行后端与并行度 / 适配器与驱动（方案质量门要求）
void print_environment(const BenchArgs& args) {
    if (args.device_rhi) {
        auto& ctx = compute::compute_context::instance();
        const bool ok = ctx.available();
        const std::string adapter =
            ok ? ctx.device_limits().device_name : std::string("unavailable");
#if defined(_WIN32)
        const std::string driver = dxgi_driver_version_for(adapter);
#else
        const std::string driver = "unknown";
#endif
        std::printf(
            "[BENCH-ENV] backend=RHI(%s) available=%d adapter=\"%s\" driver=\"%s\" "
            "hw_concurrency=%u debug_layer=\"%s\"\n",
            ok ? backend_name(ctx.backend()) : "unavailable", ok ? 1 : 0,
            adapter.c_str(), driver.c_str(),
            static_cast<unsigned>(std::thread::hardware_concurrency()),
            debug_layer_state().c_str());
        if (!ok) {
            std::printf("[BENCH-ENV] 警告：GPU 后端不可用 ⇒ 两臂都将落到 CPU 路径，"
                        "结论只反映 CPU 性能（显式标注，不假装 GPU）。\n");
        }
    } else {
        auto& pool = runtime::get_pool();
        auto& dispatch = core::CPUDispatch::instance();
        if (!dispatch.is_initialized()) dispatch.init();
        const char* simd = dispatch.is_initialized()
                               ? core::gemm_impl_to_string(dispatch.best_gemm_impl())
                               : "cpudispatch-uninit";
        // CPU 档必须打印：CPU 型号 / 并行度（硬件线程、物理核、池核心线程）/ SIMD 实现
        std::printf(
            "[BENCH-ENV] backend=CPU cpu_brand=\"%s\" hw_threads=%u physical_cores=%u "
            "pool_core_threads=%u simd_gemm=%s avx512=%d\n",
            dispatch.cpu_brand().c_str(),
            static_cast<unsigned>(dispatch.hw_thread_count()),
            static_cast<unsigned>(dispatch.physical_core_count()),
            static_cast<unsigned>(pool.is_initialized() ? pool.core_threads() : 0),
            simd, dispatch.has_avx512() ? 1 : 0);
    }
    std::string graphs;
    for (const auto& g : args.graphs) {
        if (!graphs.empty()) graphs += ",";
        graphs += g;
    }
    std::string tiers;
    for (const auto& t : args.tiers) {
        if (!tiers.empty()) tiers += ",";
        tiers += t;
    }
    std::printf("[BENCH-ENV] graphs=%s tiers=%s frames=%d latency_frames=%d rounds=%d "
                "warmup=%d round_warmup=%d interval_us=%d max_inflight=%d input_hw=%d "
                "v2_max_frames=%d v2_intraop=%d(%s) assert=%d short=%d\n",
                graphs.c_str(), tiers.c_str(), args.frames, args.latency_frames,
                args.rounds, args.warmup, args.round_warmup, args.interval_us,
                args.max_inflight, args.input_hw, args.max_frames, args.intraop,
                args.intraop == 0 ? "auto" : "explicit", args.do_assert ? 1 : 0,
                (args.frames < 20) ? 1 : 0);
}

// ==============================================================================
// 路径工具（工作区路径含中文：UTF-8 / ANSI 两种窄形态各有消费方）
// ==============================================================================

std::filesystem::path fs_path_utf8(const std::string& p) {
    return test_assets::fs_path_utf8(p);
}

// 宽字符路径 → UTF-8 窄串（parser::onnx 等按 UTF-8 解释路径的入口用）
std::string to_utf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// 宽字符路径 → 本地 ANSI 窄串（CheckpointIO / engine->load 内部用窄 ifstream，
// 按 ANSI 代码页解释 ⇒ 必须用 path::string()，不能用 UTF-8 字节）
std::string to_native(const std::filesystem::path& p) {
    return p.string();
}

// 读文本文件（宽字符路径，避开窄 ifstream 的代码页问题）
bool read_text_file(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in.good()) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// ==============================================================================
// 合成基准图（对照档；无外部资产）
//
// 刻意做成**深流水线 + 节点耗时均衡**：
//   input[1,32,96,96]
//     → conv01(32→32,3x3,s2) [48x48]
//     → conv02(32→64,3x3,s2) [24x24]
//     → conv03 … conv12(64→64,3x3,s1) [24x24]（10 个等耗时节点，链式）
//     → detect_head(in={conv01[48x48,32c], conv12[24x24,64c]})
//
// 为什么这样设计（3 帧在途的理论上限，供判读）：
//   引擎内每个算子被守卫独占，3 帧并发时同一算子只能一帧接一帧地算 ⇒ 这是**流水线**
//   而不是「3 倍并行」：n 帧在 d 个等耗时阶段的加速比上限 ≈ n / (1 + (n-1)/d)。
//   n=3 时 d≈12 → ≈2.57×。本档只作对照（合成图参数仅 18200，不代表真实模型）。
// ==============================================================================

constexpr size_t kSynInC = 32;
constexpr size_t kSynHW = 96;
constexpr int kSynNumClasses = 8;
constexpr int kSynRegMax = 16;
constexpr int kChainConvs = 10;   // conv03 … conv12
constexpr int kChainChannels = 64;

NetworkConfig make_synthetic_graph() {
    NetworkConfig cfg;
    cfg.name = "v1v2_bench_graph";
    cfg.version = "1.0";
    cfg.operator_fusion = false;

    auto conv = [](const std::string& name, int in_c, int out_c, int s) {
        OperatorConfig o;
        o.type = "conv2d";
        o.name = name;
        o.params["in_channels"] = in_c;
        o.params["out_channels"] = out_c;
        o.params["kernel_size"] = 3;
        o.params["stride"] = s;
        o.params["padding"] = 1;
        return o;
    };

    OperatorConfig head;
    head.type = "detect_head";
    head.name = "head";
    head.params["in_channels_list"] = std::vector<int>{32, kChainChannels};
    head.params["num_classes"] = kSynNumClasses;
    head.params["reg_max"] = kSynRegMax;

    cfg.operators.push_back(conv("conv01", static_cast<int>(kSynInC), 32, 2));   // 96→48
    cfg.operators.push_back(conv("conv02", 32, kChainChannels, 2));              // 48→24
    cfg.connections.push_back({"conv01", "conv02", 0});

    std::string prev = "conv02";
    for (int i = 3; i < 3 + kChainConvs; ++i) {
        char name[16];
        std::snprintf(name, sizeof(name), "conv%02d", i);
        cfg.operators.push_back(conv(name, kChainChannels, kChainChannels, 1));
        cfg.connections.push_back({prev, std::string(name), 0});
        prev = std::string(name);
    }
    cfg.operators.push_back(head);

    // 两尺度接入 detect_head：浅层 conv01（48x48, 32c）与链末（24x24, kChainChannels）
    cfg.connections.push_back({"conv01", "head", 0});
    cfg.connections.push_back({prev, "head", 1});
    return cfg;
}

PostProcessConfig make_synthetic_post_config() {
    PostProcessConfig pc;
    pc.decoder = "detect_dfl_nms";
    pc.conf_threshold = 0.25f;
    pc.iou_threshold = 0.45f;
    pc.max_detections = 100;
    pc.num_classes = kSynNumClasses;
    pc.reg_max = kSynRegMax;
    pc.feat_h_list = {48, 24};
    pc.feat_w_list = {48, 24};
    pc.input_h = kSynHW;
    pc.input_w = kSynHW;
    pc.block_order = "cls_first";
    pc.batch_size = 1;
    return pc;
}

// 真实 yolov8 检测图的后处理配置（口径同 test_ultralytics_recognizer 的 fill_postprocess：
// 元数据全部来自 NetworkConfig 的 detect_head 参数 + 输入尺寸，不依赖运行时 router）
PostProcessConfig make_real_post_config(const NetworkConfig& cfg, size_t input_hw) {
    PostProcessConfig pc;
    pc.decoder = "detect_dfl_nms";
    pc.conf_threshold = 0.25f;
    pc.iou_threshold = 0.45f;
    pc.max_detections = 300;
    pc.batch_size = 1;
    pc.input_h = input_hw;
    pc.input_w = input_hw;
    for (const auto& op : cfg.operators) {
        if (op.type != "detect_head") continue;
        auto nc_it = op.params.find("num_classes");
        if (nc_it != op.params.end()) {
            if (auto* p = std::any_cast<int>(&nc_it->second)) pc.num_classes = *p;
        }
        auto rm_it = op.params.find("reg_max");
        if (rm_it != op.params.end()) {
            if (auto* p = std::any_cast<int>(&rm_it->second)) pc.reg_max = *p;
        }
        auto bo_it = op.params.find("block_order");
        if (bo_it != op.params.end()) {
            if (auto* s = std::any_cast<std::string>(&bo_it->second)) pc.block_order = *s;
        }
        // 尺度数由 detect_head 的 in_channels_list 个数决定；yolov8 三尺度 stride 8/16/32
        auto ic_it = op.params.find("in_channels_list");
        if (ic_it != op.params.end()) {
            if (auto* v = std::any_cast<std::vector<int>>(&ic_it->second)) {
                static const int kStrides[3] = {8, 16, 32};
                for (size_t s = 0; s < v->size() && s < 3; ++s) {
                    pc.feat_h_list.push_back(input_hw / static_cast<size_t>(kStrides[s]));
                    pc.feat_w_list.push_back(input_hw / static_cast<size_t>(kStrides[s]));
                }
            }
        }
        break;
    }
    return pc;
}

size_t first_in_channels(const NetworkConfig& cfg, size_t fallback) {
    for (const auto& op : cfg.operators) {
        if (op.type != "conv2d") continue;
        auto it = op.params.find("in_channels");
        if (it == op.params.end()) continue;
        if (auto* p = std::any_cast<int>(&it->second)) {
            if (*p > 0) return static_cast<size_t>(*p);
        }
    }
    return fallback;
}

// ==============================================================================
// 临时文件（RAII：官方直出识别结果的库内融合形态）
// ==============================================================================

class TempDir {
public:
    TempDir() = default;
    ~TempDir() { cleanup(); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    // 创建唯一临时子目录
    bool create(const std::string& tag, std::string& err) {
        std::error_code ec;
        const auto root = std::filesystem::temp_directory_path(ec);
        if (ec) {
            err = "无法获取系统临时目录: " + ec.message();
            return false;
        }
        const auto stamp =
            static_cast<long long>(std::chrono::system_clock::now().time_since_epoch().count());
        std::error_code dec;
        const auto dir = root / (tag + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir, dec);
        if (dec) {
            err = "无法创建临时子目录: " + dec.message();
            return false;
        }
        dir_ = dir;
        return true;
    }

    const std::filesystem::path& path() const { return dir_; }

    void cleanup() {
        if (dir_.empty()) return;
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);   // 失败只告警（不影响测量结论）
        if (ec) {
            std::printf("[BENCH] 警告：临时目录清理失败 %s（%s）\n",
                        dir_.string().c_str(), ec.message().c_str());
        }
        dir_.clear();
    }

private:
    std::filesystem::path dir_;
};

// ==============================================================================
// 图档（真实模型 / 合成对照）
// ==============================================================================

struct Graph {
    std::string tag;                  // office / official / synthetic
    std::string desc;                 // 人读描述（打印用）
    NetworkConfig cfg;
    PostProcessConfig post;
    std::string weights;              // 两臂共同加载的权重文件（库内融合形态 onnx / 合成 ckpt）
    std::string weights_label;        // 打印用的权重路径（UTF-8，避免中文路径乱码）
    size_t in_c = 3;
    size_t in_h = 0, in_w = 0;
    // 建好 DAG 后实测的图规模（打印 + 判读用）
    size_t dag_ops = 0;
    size_t param_elems = 0;
    size_t intraop_effective = 0;
    std::string temp_ckpt;            // 合成档的临时检查点（清理用）
    TempDir temp_dir;                 // 官方直出档的临时目录（RAII 清理）
    // ── T4 V3 三臂资产（UTF-8 路径）──
    // manual = JSON 前端（配对 config）；onnx = 标准 ONNX 前端（同一张图）
    std::string v3_cfg_path;
    std::string v3_onnx_path;
    bool v3_manual = false;
    bool v3_onnx = false;
};

bool build_office_graph(Graph& g, const BenchArgs& a, std::string& err) {
    const auto dir = fs_path_utf8(std::string(SOURCE_DIR) +
        "/examples/yolov8_demo/res/models/yolov8n-office-old");
    const auto cfg_path = dir / "yolov8n-office-old_config.json";
    const auto onnx_path = dir / "yolov8n-office-old.onnx";
    std::error_code e1, e2;
    if (!std::filesystem::exists(cfg_path, e1) || !std::filesystem::exists(onnx_path, e2)) {
        err = "missing";
        return false;
    }
    std::string text;
    if (!read_text_file(cfg_path, text)) {
        err = "读取配对 config 失败: " + to_utf8(cfg_path);
        return false;
    }
    auto parsed = ConfigParser::parse_json(text);
    if (!parsed.ok()) {
        err = "ConfigParser::parse_json 失败: " + parsed.message();
        return false;
    }
    g.cfg = std::move(parsed.value());
    g.post = make_real_post_config(g.cfg, static_cast<size_t>(a.input_hw));
    if (g.post.num_classes <= 0 || g.post.feat_h_list.empty()) {
        err = "detect_head 元数据不完整（num_classes/feat 尺度）";
        return false;
    }
    g.weights = to_native(onnx_path);   // 引擎 load 内部用窄 ifstream（ANSI 形态）
    g.weights_label = to_utf8(onnx_path);
    // T4 V3 臂：manual ← 配对 config JSON；ONNX ← 同图的官方标准 ONNX 资产
    g.v3_cfg_path = to_utf8(cfg_path);
    g.v3_manual = true;
    {
        const auto v3onnx = fs_path_utf8(std::string(SOURCE_DIR) +
            "/examples/yolov8_demo/res/models/yolov8n-office/yolov8n-office.onnx");
        std::error_code ec;
        if (std::filesystem::exists(v3onnx, ec)) {
            g.v3_onnx_path = to_utf8(v3onnx);
            g.v3_onnx = true;
        }
    }
    g.in_c = first_in_channels(g.cfg, 3);
    g.in_h = g.in_w = static_cast<size_t>(a.input_hw);
    g.desc = "配对产物 onnx+config（ConfigParser::parse_json → build_dag → load）";
    return true;
}

bool build_official_graph(Graph& g, const BenchArgs& a, std::string& err) {
    const auto src = fs_path_utf8(std::string(SOURCE_DIR) +
        "/tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx");
    std::error_code e1;
    if (!std::filesystem::exists(src, e1)) {
        err = "missing";
        return false;
    }
    onnx_std::recognizer_report report;
    auto rec = onnx_std::load_ultralytics_onnx(to_utf8(src), &report);   // 读盘入口吃 UTF-8
    if (!rec.ok()) {
        std::string detail = rec.message();
        if (!report.unrecognized.empty()) {
            detail += "；未识别节点=" + std::to_string(report.unrecognized.size());
        }
        err = "T3 识别失败（status=" +
              std::string(onnx_std::recognizer_status_name(report.status)) + "）: " + detail;
        return false;
    }
    std::string tmp_err;
    if (!g.temp_dir.create("mylib_bench_official", tmp_err)) {
        err = tmp_err;
        return false;
    }
    const auto fused = g.temp_dir.path() / "yolov8n_mylib_fused.onnx";
    auto saved = onnx_std::save_recognized_onnx(rec.value(), to_native(fused));
    if (!saved.ok()) {
        err = "save_recognized_onnx 失败: " + saved.message();
        return false;
    }
    g.cfg = rec.value().config;
    g.post = make_real_post_config(g.cfg, static_cast<size_t>(a.input_hw));
    if (g.post.num_classes <= 0 || g.post.feat_h_list.empty()) {
        err = "detect_head 元数据不完整（num_classes/feat 尺度）";
        return false;
    }
    g.weights = to_native(fused);
    g.weights_label = to_utf8(fused);
    // T4 V3 ONNX 臂直接用官方直出标准 ONNX（不落盘中间件，前端自己 lowering）
    g.v3_onnx_path = to_utf8(src);
    g.v3_onnx = true;
    g.in_c = first_in_channels(g.cfg, 3);
    g.in_h = g.in_w = static_cast<size_t>(a.input_hw);
    g.desc = "官方直出 onnx（load_ultralytics_onnx → save_recognized_onnx 临时融合图 → load）";
    std::printf("[BENCH-GRAPH] graph=official T3 识别: 节点=%zu 全部消费=%d 内部算子=%zu "
                "融合图=%s\n",
                report.node_count, report.consumed_nodes == report.node_count ? 1 : 0,
                rec.value().operators.size(), g.weights_label.c_str());
    return true;
}

bool build_synthetic_graph(Graph& g, std::string& err) {
    (void)err;
    g.cfg = make_synthetic_graph();
    g.post = make_synthetic_post_config();
    g.in_c = kSynInC;
    g.in_h = g.in_w = kSynHW;
    g.desc = "合成确定性小图（对照档；参数少，不代表真实模型）";
    return true;
}

// ==============================================================================
// 输入（确定性；两臂同一份）
// ==============================================================================

// 固定 LCG 种子生成的确定性张量池（8 帧轮转）。
// 为什么用池而不是每帧生成：生成 640×640×3 的 LCG 序列本身要 ~1ms，会混进墙钟；
// 池化后两臂看到**完全相同**的输入序列（同一 seed 同一内容），且生成成本只在建池时付一次。
class InputPool {
public:
    void build(size_t c, size_t h, size_t w) {
        frames_.clear();
        frames_.reserve(kPoolSize);
        for (uint32_t i = 0; i < kPoolSize; ++i) {
            frames_.push_back(make_tensor(c, h, w, i + 1));
        }
    }
    const Tensor& at(int frame_index) const {
        return frames_[static_cast<size_t>(frame_index) % frames_.size()];
    }
    size_t size() const { return frames_.size(); }

private:
    static constexpr uint32_t kPoolSize = 8;
    static Tensor make_tensor(size_t c, size_t h, size_t w, uint32_t seed) {
        uint32_t s = seed * 2654435761u + 7u;
        std::vector<float> data(c * h * w);
        for (size_t i = 0; i < data.size(); ++i) {
            s = s * 1664525u + 1013904223u;
            data[i] = static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f;   // [0,1] 图像值域
        }
        return Tensor({1, c, h, w}, data);
    }
    std::vector<Tensor> frames_;
};

// ==============================================================================
// 权重来源（两臂逐字节相同）
//
// - 真实模型：两臂都 `load` 同一个库内融合形态 onnx（同一文件 ⇒ 权重逐字节相同）。
// - 合成图  ：无外部权重 ⇒ V2 填确定性权重后经 CheckpointIO 落临时检查点，V1 回填
//             （沿用上一子轮的 C3 口径）。
// ==============================================================================

void fill_deterministic_weights(IInferenceEngine& eng) {
    uint32_t s = 0x12345678u;
    for (auto& op : eng.operators()) {
        if (!op) continue;
        for (auto* p : op->parameters()) {
            if (!p) continue;
            auto& v = p->value();
            for (size_t i = 0; i < v.size(); ++i) {
                s = s * 1664525u + 1013904223u;
                const float f = static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f;
                v.data()[i] = (f - 0.5f) * 0.4f;
            }
        }
    }
}

size_t total_param_elements(const IInferenceEngine& eng) {
    size_t total = 0;
    for (const auto& op : eng.operators()) {
        if (!op) continue;
        for (const auto* p : op->parameters()) {
            if (p) total += p->value().size();
        }
    }
    return total;
}

std::string temp_checkpoint_path() {
    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = std::filesystem::current_path();
    const auto stamp = static_cast<long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return (dir / ("mylib_bench_v1v2_" + std::to_string(stamp) + ".json")).string();
}

// 引擎实测设备名（T5 修复轮自证打印用；取 engine->device() 实值，不是请求值）
const char* device_name(compute::compute_device d) {
    return d == compute::compute_device::RHI ? "RHI" : "CPU";
}

// 两臂引擎工厂（同一 cfg / 同一 post / 同一份权重）
// @param post_override 非空时覆盖 g.post（C3 对拍用更低 conf 阈值，见 run_parity；
//        计时档不用覆盖，保持 g.post 与两臂一致）
//
// T5 修复轮（设备接线）：`--device rhi` 时在 build_dag **之前** set_device(RHI)——
// 排序照 test_v2_dx12_parallel.cpp:221/226（「先设设备（build_dag 时下发算子）」）；
// run_yolov8.cpp:1586 是在 build/load **之后**设，两者等价：V1 每次前向入口都重新下发
// 设备（inference_engine.cpp:262-266），V2 的 build_dag 末尾与 set_device 都会调
// apply_device_to_operators_（parallel_inference_engine.cpp:341/:929），load 只回填
// 权重不换算子对象。缺省（不带 --device rhi）不调用 set_device ⇒ 设备保持缺省 CPU
// （inference_engine.h:119、parallel_inference_engine.h:178），行为逐字不变。
std::unique_ptr<IInferenceEngine> make_engine(const Graph& g, bool v2, const BenchArgs& args,
                                              const PostProcessConfig* post_override = nullptr) {
    const PostProcessConfig& post = post_override ? *post_override : g.post;
    if (v2) {
        ParallelInferenceEngine::Options opts;
        opts.max_concurrent_frames = static_cast<size_t>(args.max_frames);
        opts.intraop_subtasks = static_cast<size_t>(args.intraop);  // 0 = 引擎自动
        opts.enable_interop = true;
        auto eng = std::make_unique<ParallelInferenceEngine>(opts);
        if (args.device_rhi) eng->set_device(compute::compute_device::RHI);
        if (!eng->build_dag(g.cfg).ok()) return nullptr;
        eng->set_training(false);   // 推理态（BatchNorm 用 running 统计）
        if (!g.weights.empty() && !eng->load(g.weights).ok()) return nullptr;
        eng->set_postprocess_config(post);
        return eng;
    }
    auto eng = std::make_unique<InferenceEngine>();
    if (args.device_rhi) eng->set_device(compute::compute_device::RHI);
    if (!eng->build_dag(g.cfg).ok()) return nullptr;
    eng->set_training(false);
    if (!g.weights.empty() && !eng->load(g.weights).ok()) return nullptr;
    eng->set_postprocess_config(post);
    return eng;
}

// 图档准备：建图 → 定权 → 实测图规模（算子数 / 参数量 / 生效 intra-op）
bool prepare_graph(Graph& g, const BenchArgs& a, std::string& err) {
    if (g.tag == kGraphOffice) {
        if (!build_office_graph(g, a, err)) return false;
    } else if (g.tag == kGraphOfficial) {
        if (!build_official_graph(g, a, err)) return false;
    } else {
        if (!build_synthetic_graph(g, err)) return false;
    }

    // 用一台一次性 V2 引擎定权 + 量图规模（真实模型直接 load 同一文件；合成图先落检查点）
    auto probe = make_engine(g, /*v2=*/true, a);
    if (!probe) {
        err = "图档探测引擎构建失败（build_dag/load）";
        return false;
    }
    if (g.weights.empty()) {
        fill_deterministic_weights(*probe);
        g.temp_ckpt = temp_checkpoint_path();
        auto save_res = CheckpointIO::save(probe->operators(), g.temp_ckpt);
        if (!save_res.ok()) {
            err = "合成图权重落检查点失败: " + save_res.message();
            return false;
        }
        g.weights = g.temp_ckpt;
        g.weights_label = g.temp_ckpt;
    }
    g.dag_ops = probe->operators().size();
    g.param_elems = total_param_elements(*probe);
    if (auto* v2 = dynamic_cast<ParallelInferenceEngine*>(probe.get())) {
        g.intraop_effective = v2->stats().intraop_subtasks;
    }
    std::printf("[BENCH-GRAPH] graph=%s cfg_ops=%zu dag_ops=%zu params=%zu in=%zux%zux%zu "
                "classes=%d reg_max=%d feat=%zu scales intraop_effective=%zu weights=%s\n",
                g.tag.c_str(), g.cfg.operators.size(), g.dag_ops, g.param_elems, g.in_c,
                g.in_h, g.in_w, g.post.num_classes, g.post.reg_max,
                g.post.feat_h_list.size(), g.intraop_effective,
                g.weights_label.c_str());
    std::printf("[BENCH-GRAPH] graph=%s desc=%s\n", g.tag.c_str(), g.desc.c_str());
    return true;
}

// ==============================================================================
// 统计
// ==============================================================================

double percentile(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    const size_t idx = static_cast<size_t>(std::min<double>(
        static_cast<double>(sorted.size() - 1),
        std::floor(p * static_cast<double>(sorted.size()))));
    return sorted[idx];
}

double mean_of(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double sum = 0.0;
    for (const double x : v) sum += x;
    return sum / static_cast<double>(v.size());
}

double median_of(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    std::vector<double> s = v;
    std::sort(s.begin(), s.end());
    return s[s.size() / 2];   // 3 轮取中位数
}

struct RoundMetrics {
    bool valid = false;
    double throughput_fps = 0.0;
    double elapsed_ms = 0.0;
    double frame_avg_ms = 0.0, frame_p50_ms = 0.0, frame_p95_ms = 0.0, frame_p99_ms = 0.0;
    double e2e_avg_ms = 0.0, e2e_p50_ms = 0.0, e2e_p95_ms = 0.0, e2e_p99_ms = 0.0;
    int requested = 0, accepted = 0, taken = 0;
    uint64_t dropped = 0, failed = 0;
    // T5 修复轮：本臂引擎实测设备（engine->device() 实值；RHI=已接线到 --device rhi，
    // CPU=缺省/未接线）——逐臂自证 + 判定段设备一致性门共用此字段
    std::string device;
    // V2 引擎统计（仅 V2 臂有效；判读 inter-op / 守卫 / 帧并发用）
    size_t v2_peak_frames = 0, v2_peak_nodes = 0, v2_serial_frames = 0;
    uint64_t v2_interop_tasks = 0, v2_guard_contentions = 0;
};

RoundMetrics median_of_rounds(const std::vector<RoundMetrics>& rounds) {
    RoundMetrics m;
    if (rounds.empty()) return m;
    std::vector<double> fps, avg, p50, p95, p99, e_avg, e_p50, e_p95, e_p99;
    for (const auto& r : rounds) {
        fps.push_back(r.throughput_fps);
        avg.push_back(r.frame_avg_ms);
        p50.push_back(r.frame_p50_ms);
        p95.push_back(r.frame_p95_ms);
        p99.push_back(r.frame_p99_ms);
        e_avg.push_back(r.e2e_avg_ms);
        e_p50.push_back(r.e2e_p50_ms);
        e_p95.push_back(r.e2e_p95_ms);
        e_p99.push_back(r.e2e_p99_ms);
    }
    m.valid = true;
    m.throughput_fps = median_of(fps);
    m.frame_avg_ms = median_of(avg);
    m.frame_p50_ms = median_of(p50);
    m.frame_p95_ms = median_of(p95);
    m.frame_p99_ms = median_of(p99);
    m.e2e_avg_ms = median_of(e_avg);
    m.e2e_p50_ms = median_of(e_p50);
    m.e2e_p95_ms = median_of(e_p95);
    m.e2e_p99_ms = median_of(e_p99);
    m.requested = rounds.front().requested;
    m.accepted = rounds.front().accepted;
    m.taken = rounds.front().taken;
    m.dropped = rounds.front().dropped;
    m.failed = rounds.front().failed;
    m.device = rounds.front().device;   // 各轮同一台引擎工厂构造，取首轮实测设备
    m.v2_peak_frames = rounds.front().v2_peak_frames;
    m.v2_peak_nodes = rounds.front().v2_peak_nodes;
    m.v2_serial_frames = rounds.front().v2_serial_frames;
    m.v2_interop_tasks = rounds.front().v2_interop_tasks;
    m.v2_guard_contentions = rounds.front().v2_guard_contentions;
    return m;
}

struct TierArmResult {
    std::string graph, tier, arm;
    int inflight = 0, interval_us = 0;
    // T5 R11：本臂测量时的 DX 调试层状态（逐臂打印 + 断言段两臂一致性比对；
    // 两臂同进程 ⇒ 结构上同状态，字段留证）
    std::string debug_state;
    std::vector<RoundMetrics> rounds;
    RoundMetrics median;
};

const TierArmResult* find_result(const std::vector<TierArmResult>& v, const std::string& graph,
                                 const std::string& tier, const std::string& arm) {
    const TierArmResult* hit = nullptr;
    for (const auto& r : v) {
        if (r.graph == graph && r.tier == tier && r.arm == arm) hit = &r;
    }
    return hit;
}

// ==============================================================================
// 测量
// ==============================================================================

// 轮内预热帧的 frame_id 基址（只用于区分，不参与统计）
constexpr uint64_t kRoundWarmupFrameId = 1'000'000'000ull;

struct Collected {
    std::vector<double> frame_ms;   // 引擎内单帧耗时（result.elapsed_ms）
    std::vector<double> e2e_ms;     // submit → 取走（含排队；单帧档即端到端延迟）
    int accepted = 0, taken = 0;
    uint64_t dropped = 0, failed = 0;
};

void collect_one(Collected& c, const AsyncParallelEngine::AsyncResult& got) {
    if (!got.result.ok) {
        ++c.failed;
    }
    c.frame_ms.push_back(static_cast<double>(got.result.elapsed_ms));
    const auto now = std::chrono::steady_clock::now();
    c.e2e_ms.push_back(
        std::chrono::duration<double, std::milli>(now - got.submit_tp).count());
}

RoundMetrics summarise(const Collected& c, double elapsed_ms) {
    RoundMetrics m;
    m.valid = true;
    m.elapsed_ms = elapsed_ms;
    m.requested = 0;   // 由调用方填
    m.accepted = c.accepted;
    m.taken = c.taken;
    m.dropped = c.dropped;
    m.failed = c.failed;
    m.throughput_fps = (elapsed_ms > 0.0 && c.taken > 0)
                           ? (static_cast<double>(c.taken) * 1000.0 / elapsed_ms)
                           : 0.0;
    m.frame_avg_ms = mean_of(c.frame_ms);
    std::vector<double> sorted_frame = c.frame_ms;
    std::sort(sorted_frame.begin(), sorted_frame.end());
    m.frame_p50_ms = percentile(sorted_frame, 0.50);
    m.frame_p95_ms = percentile(sorted_frame, 0.95);
    m.frame_p99_ms = percentile(sorted_frame, 0.99);
    m.e2e_avg_ms = mean_of(c.e2e_ms);
    std::vector<double> sorted_e2e = c.e2e_ms;
    std::sort(sorted_e2e.begin(), sorted_e2e.end());
    m.e2e_p50_ms = percentile(sorted_e2e, 0.50);
    m.e2e_p95_ms = percentile(sorted_e2e, 0.95);
    m.e2e_p99_ms = percentile(sorted_e2e, 0.99);
    return m;
}

// 预热：丢弃前 warmup 帧（≥10），把代码页/池线程/算子缓存/分配器预热掉
bool run_warmup(const Graph& g, const InputPool& pool, const BenchArgs& args, bool v2) {
    auto engine = make_engine(g, v2, args);
    if (!engine) return false;
    AsyncParallelEngine async(std::move(engine),
                              AsyncParallelEngine::Options{
                                  static_cast<size_t>(args.max_inflight)});
    if (!async.valid()) return false;
    int accepted = 0, taken = 0;
    const int n = std::max(10, args.warmup);
    for (int i = 0; i < n; ++i) {
        while (accepted - taken >= args.max_inflight) {
            auto got = async.wait_take_result(std::chrono::milliseconds(60000));
            if (!got.has_value()) break;
            ++taken;
        }
        if (async.submit(pool.at(i), static_cast<uint64_t>(i)) == 0) ++accepted;
        while (auto got = async.try_take_result()) {
            (void)got;
            ++taken;
        }
    }
    while (taken < accepted) {
        auto got = async.wait_take_result(std::chrono::milliseconds(60000));
        if (!got.has_value()) break;
        ++taken;
    }
    return taken > 0;
}

// 单轮测量
// - tier == "latency"：在途 1（提交 1 帧 → 等结果），端到端延迟档（**不与流水线档混算**）
// - tier == "real"   ：真实到达间隔（interval_us） + 背压（在途恒定 = max_inflight）
// - tier == "zero"   ：零间隔、**不背压**（满队列丢最旧真实发生）⇒ 只作下限观察
// - print_tier：打印用的档名（T4b 的 intraop 成对档复用 latency 的测量体，但日志要能
//   区分「intraop=1 基线」与「intraop=N」两臂；为空则与 tier 同名）
RoundMetrics run_round(const Graph& g, const InputPool& pool, const BenchArgs& args,
                       bool v2, const std::string& tier, int inflight, int frames,
                       const char* print_tier = nullptr) {
    const std::string label = print_tier ? std::string(print_tier) : tier;
    RoundMetrics m;
    auto engine = make_engine(g, v2, args);
    if (!engine) {
        std::printf("[BENCH] 引擎构建失败 graph=%s tier=%s arm=%s\n", g.tag.c_str(),
                    label.c_str(), v2 ? "V2" : "V1");
        return m;
    }
    auto* raw_engine = engine.get();   // async 接管所有权后仍存活于本作用域内
    // T5 修复轮：逐计时臂自证执行设备——取 engine->device() 实值（不是请求值）：
    // --device rhi 接线成功 ⇒ "RHI"；缺省不带该 flag ⇒ "CPU"（如实标注，不冒充 DX12）。
    const std::string arm_device = device_name(raw_engine->device());
    std::printf("[BENCH-ARM-STATE] graph=%s tier=%s arm=%s device=\"%s\"\n",
                g.tag.c_str(), label.c_str(), v2 ? "V2" : "V1", arm_device.c_str());
    AsyncParallelEngine async(std::move(engine),
                              AsyncParallelEngine::Options{static_cast<size_t>(inflight)});
    if (!async.valid()) {
        std::printf("[BENCH] 引擎无效 graph=%s tier=%s arm=%s\n", g.tag.c_str(),
                    label.c_str(), v2 ? "V2" : "V1");
        return m;
    }

    Collected c;
    c.frame_ms.reserve(static_cast<size_t>(frames));
    c.e2e_ms.reserve(static_cast<size_t>(frames));

    // ── 轮内预热（测量正确性的关键）──
    // 每轮都会重建引擎（AsyncParallelEngine 接管所有权），冷启动成本（算子侧缓存首分配、
    // 池线程首次真正参与计算、页错误、CPU 频率爬升）会压在前若干帧上，造成「同一档三轮
    // 逐轮上扬」的伪趋势（官方直出档实测 V2 三轮 12.94→14.66→17.27 fps）。
    // 故在**计时开始前**用同一台引擎丢弃 round_warmup 帧（submit→wait 成对，保证计时
    // 起点时在途为 0、且预热帧不进统计）。
    for (int i = 0; i < args.round_warmup; ++i) {
        if (async.submit(pool.at(i), kRoundWarmupFrameId + static_cast<uint64_t>(i)) != 0) {
            break;   // 队列满（正常不会发生在 submit→wait 成对时）
        }
        auto warm = async.wait_take_result(std::chrono::milliseconds(60000));
        if (!warm.has_value()) break;
    }

    const auto t0 = std::chrono::steady_clock::now();
    // 单帧延迟档：严格「提交 1 → 取 1」，在途恒 1
    if (tier == "latency") {
        for (int i = 0; i < frames; ++i) {
            const size_t dropped =
                async.submit(pool.at(i), static_cast<uint64_t>(i));
            if (dropped != 0) {
                ++c.dropped;
                continue;
            }
            ++c.accepted;
            auto got = async.wait_take_result(std::chrono::milliseconds(60000));
            if (!got.has_value()) break;
            ++c.taken;
            collect_one(c, *got);
        }
    } else {
        const bool backpressure = (tier == "real");
        const int interval_us = (tier == "real") ? std::max(1, args.interval_us) : 0;
        for (int i = 0; i < frames; ++i) {
            if (interval_us > 0 && i > 0) {
                const auto due = t0 + std::chrono::microseconds(
                                           static_cast<long long>(interval_us) * i);
                std::this_thread::sleep_until(due);
            }
            if (backpressure) {
                // 在途满 → 先取一个结果（可阻塞等待），使在途恒定保持 max_inflight：
                // 这样测到的是**容量**（帧/秒），而不是被「满队列丢最旧」钳住的数字。
                while (c.accepted - c.taken >= inflight) {
                    auto got = async.wait_take_result(std::chrono::milliseconds(60000));
                    if (!got.has_value()) break;
                    ++c.taken;
                    collect_one(c, *got);
                }
            }
            const size_t dropped = async.submit(pool.at(i), static_cast<uint64_t>(i));
            if (dropped == 0) {
                ++c.accepted;
            } else {
                ++c.dropped;
            }
            while (auto got = async.try_take_result()) {
                ++c.taken;
                collect_one(c, *got);
            }
        }
    }

    // 收尾：等待剩余已接受帧交付
    while (c.taken < c.accepted) {
        auto got = async.wait_take_result(std::chrono::milliseconds(60000));
        if (!got.has_value()) break;
        ++c.taken;
        collect_one(c, *got);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    m = summarise(c, elapsed_ms);
    m.requested = frames;
    m.device = arm_device;   // 本臂实测设备（engine->device()，计时全程未变）
    if (v2) {
        if (auto* par = dynamic_cast<ParallelInferenceEngine*>(raw_engine)) {
            const auto st = par->stats();
            m.v2_peak_frames = st.peak_concurrent_frames;
            m.v2_peak_nodes = st.peak_nodes_in_flight;
            m.v2_serial_frames = static_cast<size_t>(st.serial_frames);
            m.v2_interop_tasks = st.interop_node_tasks;
            m.v2_guard_contentions = st.guard_contentions;
        }
    }
    return m;
}

void print_round(const Graph& g, const std::string& tier, const std::string& arm,
                 int inflight, int interval_us, int round, const RoundMetrics& m) {
    std::printf("[BENCH] graph=%s tier=%s arm=%s inflight=%d interval_us=%d round=%d "
                "frames_req=%d accepted=%d taken=%d dropped=%llu failed=%llu "
                "elapsed_ms=%.1f throughput_fps=%.2f frame_avg_ms=%.3f frame_p50_ms=%.3f "
                "frame_p95_ms=%.3f frame_p99_ms=%.3f e2e_p50_ms=%.3f e2e_p95_ms=%.3f "
                "e2e_p99_ms=%.3f v2_peak_frames=%zu v2_peak_nodes=%zu v2_interop=%llu "
                "v2_guard=%llu v2_serial=%zu\n",
                g.tag.c_str(), tier.c_str(), arm.c_str(), inflight, interval_us, round,
                m.requested, m.accepted, m.taken,
                static_cast<unsigned long long>(m.dropped),
                static_cast<unsigned long long>(m.failed), m.elapsed_ms,
                m.throughput_fps, m.frame_avg_ms, m.frame_p50_ms, m.frame_p95_ms,
                m.frame_p99_ms, m.e2e_p50_ms, m.e2e_p95_ms, m.e2e_p99_ms,
                m.v2_peak_frames, m.v2_peak_nodes,
                static_cast<unsigned long long>(m.v2_interop_tasks),
                static_cast<unsigned long long>(m.v2_guard_contentions), m.v2_serial_frames);
}

void print_median(const Graph& g, const std::string& tier, const std::string& arm,
                  int inflight, int interval_us, const std::vector<RoundMetrics>& rounds) {
    const RoundMetrics m = median_of_rounds(rounds);
    std::printf("[BENCH-MED] graph=%s tier=%s arm=%s inflight=%d interval_us=%d "
                "rounds=%zu throughput_fps=%.2f (per-round:",
                g.tag.c_str(), tier.c_str(), arm.c_str(), inflight, interval_us,
                rounds.size(), m.throughput_fps);
    for (const auto& r : rounds) std::printf(" %.2f", r.throughput_fps);
    std::printf(") frame_avg_ms=%.3f frame_p50_ms=%.3f frame_p95_ms=%.3f frame_p99_ms=%.3f "
                "e2e_avg_ms=%.3f e2e_p50_ms=%.3f e2e_p95_ms=%.3f e2e_p99_ms=%.3f "
                "dropped=%llu failed=%llu\n",
                m.frame_avg_ms, m.frame_p50_ms, m.frame_p95_ms, m.frame_p99_ms,
                m.e2e_avg_ms, m.e2e_p50_ms, m.e2e_p95_ms, m.e2e_p99_ms,
                static_cast<unsigned long long>(m.dropped),
                static_cast<unsigned long long>(m.failed));
}

// ==============================================================================
// T4：V3 三臂（V1 / V3-manual / V3-ONNX）
//
// 口径（方案 §6 T4 / §9.4）：
// - 同一张图的两条前端：V3-manual = 配对 config JSON → JSON 前端 → IR → compile；
//   V3-ONNX = 标准 ONNX → ONNX 前端 → IR → compile。两臂权重同源（ONNX 权重包），
//   plan_hash 相同 ⇒ 执行期同一计划；比值应≈1.0（偏离说明前端未收敛或计划不同）。
// - 同机、同进程、逐轮交替：round i 内先 V1、再 V3-manual、再 V3-ONNX，
//   与既有 V1/V2 交替口径一致（禁止跨窗口比较）。
// - 断言（仅 --assert 长跑）：V3 吞吐 ≥ V1、V3 单帧 e2e p50 ≤ V1；
//   ONNX/manual 吞吐比值落在 [0.75, 1.33]（无系统性差异，比值落盘）。
// - 只用未融合 37 节点计划：注册表不登记融合规则（T3 决策 D：conv_bn_silu 三源
//   权重合成未实现，T9 前不启用融合 arm）。
// ==============================================================================

struct V3Bundle {
    v3ns::ExecPlan plan;
    bool ok = false;
    std::string err;
};

// T6 fusion arm（bench-only，env 门控）：MYLIB_V3_FUSION=1 ⇒ 本进程额外登记内置融合
// 规则并把 CompileOptions::enable_fusion 置 true（CBS 三连 37→23 节点）。
// 缺省（env 不设）零改动：不登记融合规则、不跑融合 pass，plan_hash/输出行逐字不变。
bool v3_fusion_arm() {
    const char* e = std::getenv("MYLIB_V3_FUSION");
    return (e != nullptr && e[0] == '1' && e[1] == '\0');
}

// 构建 V3 计划（编译 + 权重回填）。manual 臂的权重来自同一 ONNX 资产的前端权重包
// （两条前端只差 IR 来源；权重逐字节同源）。
bool build_v3_plan(const Graph& g, const char* arm, V3Bundle& out) {
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    v3r::ensure_builtin_onnx_rules(reg);   // 两臂同注册表 ⇒ plan_hash 可比
    const bool fusion_arm = v3_fusion_arm();
    if (fusion_arm) {
        // 融合规则只在本 arm 登记：rule_set_version 随快照变（两臂同注册表仍可比）
        v3r::ensure_builtin_fusion_rules(reg);
    }
    v3c::CompileOptions opts;
    // 线程预算 = 块划分上限（编译期位图）。缺省 2：本机 office@160 的预算扫描
    // （2/4/8/16/32，t4_v3_logs/fix_bench_final_b*.out）显示 real 档各预算吞吐
    // 均 ≥ V1（b2 manual/onnx 2.575/2.693），latency 档 b2 最好（e2e_p50 比
    // 1.042/1.053）；预算越大，无块内核节点的完成令牌任务越多、单帧越慢
    // （b4 1.088/1.053、b8 1.116/1.095、b16 1.135/1.189、b32 1.527/2.250）。
    // 目标：latency 档单帧 e2e p50 ≤ V1；2026-11-15 修复前实测 1.05~1.07，
    // 修复后 b2 实测 1.042~1.053 —— 仍未达标（如实记录，见
    // t4_v3_logs/fix_bench_office_final*.out 与 executor.md §10 的归因）。
    // MYLIB_V3_BUDGET 仅作诊断扫描用（不改变 bench 断言）。
    int v3_budget = 2;
    if (const char* e = std::getenv("MYLIB_V3_BUDGET")) {
        const int v = std::atoi(e);
        if (v > 0) v3_budget = std::min(v, 64);
    }
    opts.thread_budget = v3_budget;
    // T6 fusion arm：仅在 MYLIB_V3_FUSION=1 时启用融合 pass（缺省 false 不变）
    opts.enable_fusion = fusion_arm;

    // 融合 plan 的节点数 < 权重包节点数，回填必须带注册表（FusionRule::weight_fold）；
    // 非融合 arm 传 nullptr 与改前调用逐字等价。
    auto bind_arm_weights = [&](v3ns::ExecPlan& plan, const v3f::WeightBundle& w) {
        return v3f::bind_frontend_weights(plan, w, fusion_arm ? &reg : nullptr);
    };
    // 纯新增行（仅融合 arm 打印）：节点数/融合数/规则集版本自证本 arm 的装配口径
    auto print_kind = [&](const v3ns::ExecPlan& plan) {
        if (!fusion_arm) return;
        std::printf("[BENCH-V3-KIND] graph=%s arm=%s fusion=1 nodes=%zu fusions=%zu "
                    "rule_set=%s\n",
                    g.tag.c_str(), arm, plan.nodes.size(), plan.fusions.size(),
                    reg.rule_set_version().c_str());
    };

    const bool manual = (std::string(arm) == "manual");
    if (manual) {
        if (!g.v3_manual) {
            out.err = "该图档无 JSON 配置资产";
            return false;
        }
        auto jr = v3f::lower_json_file(fs_path_utf8(g.v3_cfg_path));
        if (!jr.ok()) {
            out.err = "JSON 前端失败: " + jr.message();
            return false;
        }
        auto pr = v3c::compile(jr.value().ir, reg, opts);
        if (!pr.ok()) {
            out.err = "compile 失败: " + pr.message();
            return false;
        }
        // 权重同源：从同一 ONNX 资产的前端权重包回填（manual 的图与 ONNX 同 IR）
        if (!g.v3_onnx) {
            out.err = "manual 臂缺 ONNX 权重源";
            return false;
        }
        auto wr = v3f::lower_onnx_file(fs_path_utf8(g.v3_onnx_path), &reg);
        if (!wr.ok()) {
            out.err = "ONNX 权重源失败: " + wr.message();
            return false;
        }
        auto bind = bind_arm_weights(pr.value(), wr.value().weights);
        if (!bind.ok()) {
            out.err = "权重回填失败: " + bind.message();
            return false;
        }
        print_kind(pr.value());
        std::printf("[BENCH-V3-PLAN] graph=%s arm=%s nodes=%zu plan_hash=%s "
                    "bitmap=%s budget=%d bound_tensors=%zu\n",
                    g.tag.c_str(), arm, pr.value().nodes.size(),
                    pr.value().plan_hash().c_str(), pr.value().bitmap_version.c_str(),
                    pr.value().bitmap.thread_budget, bind.value().tensors_copied);
        out.plan = std::move(pr).value();
        out.ok = true;
        return true;
    }

    if (!g.v3_onnx) {
        out.err = "该图档无标准 ONNX 资产";
        return false;
    }
    auto orr = v3f::lower_onnx_file(fs_path_utf8(g.v3_onnx_path), &reg);
    if (!orr.ok()) {
        out.err = "ONNX 前端失败: " + orr.message();
        return false;
    }
    auto pr = v3c::compile(orr.value().ir, reg, opts);
    if (!pr.ok()) {
        out.err = "compile 失败: " + pr.message();
        return false;
    }
    auto bind = bind_arm_weights(pr.value(), orr.value().weights);
    if (!bind.ok()) {
        out.err = "权重回填失败: " + bind.message();
        return false;
    }
    print_kind(pr.value());
    std::printf("[BENCH-V3-PLAN] graph=%s arm=%s nodes=%zu plan_hash=%s bitmap=%s "
                "budget=%d bound_tensors=%zu\n",
                g.tag.c_str(), arm, pr.value().nodes.size(), pr.value().plan_hash().c_str(),
                pr.value().bitmap_version.c_str(), pr.value().bitmap.thread_budget,
                bind.value().tensors_copied);
    out.plan = std::move(pr).value();
    out.ok = true;
    return true;
}

// V3 内联执行策略（用户 2026-11-15 裁定）：缺省 auto_single_frame（仅在途 1 时内联
// 非块内核节点）；MYLIB_V3_INLINE=auto|always|never 与 MYLIB_V3_INLINE_INTRAOP=0|1
// 仅作诊断扫描，不改变任何断言/阈值。
v3run::InlinePolicy v3_inline_policy() {
    const char* e = std::getenv("MYLIB_V3_INLINE");
    if (e != nullptr) {
        if (std::strcmp(e, "never") == 0) return v3run::InlinePolicy::never;
        if (std::strcmp(e, "always") == 0) return v3run::InlinePolicy::always;
    }
    return v3run::InlinePolicy::auto_single_frame;
}

bool v3_inline_intraop() {
    const char* e = std::getenv("MYLIB_V3_INLINE_INTRAOP");
    return (e != nullptr && e[0] == '1');
}

// 单轮 V3 测量（与 run_round 同节奏：latency 在途 1 逐帧提交-取走；real 档
// 到达间隔 + 背压；round-warmup 用同一 Session 丢弃）
// T3（只追加 device_tag 缺省参数）：device_tag 由调用方如实给出（本执行体恒为 CPU 路径，
// 缺省 "CPU"）；GPU 臂走下面的 run_v3_round_gpu，不共用本函数。
RoundMetrics run_v3_round(const Graph& g, const InputPool& pool, const BenchArgs& args,
                          v3run::Session& session, const std::string& tier, int inflight,
                          int frames, const char* arm, const char* device_tag = "CPU") {
    RoundMetrics m;
    const std::string label = tier;
    std::printf("[BENCH-ARM-STATE] graph=%s tier=%s arm=%s device=\"%s\"\n",
                g.tag.c_str(), label.c_str(), arm, device_tag);

    for (int i = 0; i < args.round_warmup; ++i) {
        auto s = session.submit({pool.at(i)});
        if (!s.ok()) break;
        auto warm = session.wait_take(std::chrono::milliseconds(60000));
        if (!warm.has_value()) break;
    }

    Collected c;
    c.frame_ms.reserve(static_cast<size_t>(frames));
    c.e2e_ms.reserve(static_cast<size_t>(frames));
    std::map<std::uint64_t, std::chrono::steady_clock::time_point> submit_tp;
    auto record = [&](const v3run::Delivery& d) {
        if (!d.ok) ++c.failed;
        c.frame_ms.push_back(d.frame_ms);
        auto it = submit_tp.find(d.seq);
        if (it != submit_tp.end()) {
            const auto now = std::chrono::steady_clock::now();
            c.e2e_ms.push_back(
                std::chrono::duration<double, std::milli>(now - it->second).count());
        }
        ++c.taken;
    };

    const auto t0 = std::chrono::steady_clock::now();
    if (tier == "latency") {
        for (int i = 0; i < frames; ++i) {
            auto s = session.submit({pool.at(i)});
            if (!s.ok()) {
                ++c.dropped;
                continue;
            }
            ++c.accepted;
            submit_tp[s.value()] = std::chrono::steady_clock::now();
            auto d = session.wait_take(std::chrono::milliseconds(60000));
            if (!d.has_value()) break;
            record(*d);
        }
    } else {
        const int interval_us = std::max(1, args.interval_us);
        for (int i = 0; i < frames; ++i) {
            if (i > 0) {
                const auto due =
                    t0 + std::chrono::microseconds(static_cast<long long>(interval_us) * i);
                std::this_thread::sleep_until(due);
            }
            while (c.accepted - c.taken >= inflight) {
                auto d = session.wait_take(std::chrono::milliseconds(60000));
                if (!d.has_value()) break;
                record(*d);
            }
            auto s = session.submit({pool.at(i)});
            if (!s.ok()) {
                ++c.dropped;
                continue;
            }
            ++c.accepted;
            submit_tp[s.value()] = std::chrono::steady_clock::now();
            while (auto d = session.try_take()) record(*d);
        }
    }
    while (c.taken < c.accepted) {
        auto d = session.wait_take(std::chrono::milliseconds(60000));
        if (!d.has_value()) break;
        record(*d);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();

    m = summarise(c, elapsed_ms);
    m.requested = frames;
    m.device = device_tag;
    // 可证观测（C16）：内联策略与内联执行节点数（诊断用，不参与断言）
    const v3run::SessionStats st = session.stats();
    std::printf("[BENCH-V3-INLINE] graph=%s tier=%s arm=%s policy=%s intraop=%d nodes_inlined=%llu "
                "inline_waits=%llu\n",
                g.tag.c_str(), tier.c_str(), arm, st.inline_policy.c_str(), st.inline_intraop ? 1 : 0,
                static_cast<unsigned long long>(st.nodes_inlined),
                static_cast<unsigned long long>(st.inline_waits));
    return m;
}

// ==============================================================================
// T3（纯追加）：V3 GPU 臂 —— GpuExecSession 单轮测量
//
// 为什么另开一个执行体重载、而不是把 run_v3_round 参数化：CPU 臂（run::Session，并行
// + 在途 + 交付策略）与 GPU 臂（GpuExecSession，顺序单帧）的执行体完全不同；CPU 臂
// 一行不动，才能保证 `--device cpu` 的读数与改动前逐字一致（C10 纯追加）。
//
// 口径（尽量与 run_v3_round 对齐）：
// - frame_ms：单帧执行体墙钟（CPU 版取 Delivery.frame_ms；GPU 版取 run_frame 墙钟）；
// - e2e_ms  ：提交 → 取走（GPU 版顺序执行、无队列 ⇒ 与 frame_ms 同点取样，故两列相等，
//             此处如实记录而不假装有排队/背压）；
// - 轮内预热：同一台会话丢弃（与 CPU 版同节奏）；
// - **compare_per_node 必须显式 false**：GpuExecOptions 的缺省是 true，会在同一帧里再
//   跑一遍纯 CPU 参考，把口径污染成「GPU 帧 + 全 CPU 帧」（T10.4 已有教训：4.47 s/帧）。
//   本函数在 [BENCH-V3-GPU-CFG] 行打印实际生效的选项，供质量轮取证。
// ==============================================================================

// V3 GPU 臂的退出码（0 = 无异常；77 = 无可用 GPU 上下文（跳过）；1 = 硬失败）。
// 由 run_v3_tiers_gpu 经 raise_v3_gpu_abort 置位、main 在图表循环之后统一出口——
// 绝不让 V3 臂静默退化为 CPU 臂。优先级：硬失败(1) > 跳过(77) > 正常(0)。
int g_v3_gpu_abort_code = 0;

void raise_v3_gpu_abort(int code) {
    if (code == 1 || g_v3_gpu_abort_code == 0) g_v3_gpu_abort_code = code;
}

RoundMetrics run_v3_round_gpu(const Graph& g, const InputPool& pool, const BenchArgs& args,
                              v3run::GpuExecSession& session, const v3run::GpuExecOptions& gopts,
                              const std::string& tier, int inflight, int frames, const char* arm,
                              const char* device_tag) {
    RoundMetrics m;
    std::printf("[BENCH-ARM-STATE] graph=%s tier=%s arm=%s device=\"%s\"\n", g.tag.c_str(),
                tier.c_str(), arm, device_tag);
    // 口径取证：选项真值 + 执行体形态（顺序单帧 ⇒ 实际在途恒为 1）
    std::printf("[BENCH-V3-GPU-CFG] graph=%s tier=%s arm=%s inflight_req=%d "
                "effective_inflight=1 exec=GpuExecSession(sequential,single-frame) "
                "compare_per_node=%d fp16=%d fp16_track=\"%s\" available=%d "
                "device_summary=\"%s\"\n",
                g.tag.c_str(), tier.c_str(), arm, inflight, gopts.compare_per_node ? 1 : 0,
                gopts.fp16 ? 1 : 0, gopts.fp16_track.c_str(), session.available() ? 1 : 0,
                session.device_summary().c_str());

    // 权重驻留：bind_weights 之后一次（幂等；帧内不再上传）
    {
        auto up = session.upload_weights();
        if (!up.ok()) {
            std::printf("[BENCH-V3-GPU] 权重驻留失败 arm=%s: %s（帧内算子仍会再试）\n", arm,
                        up.error_string().c_str());
        }
    }

    for (int i = 0; i < args.round_warmup; ++i) {
        auto warm = session.run_frame({pool.at(i)});
        if (!warm.ok()) {
            std::printf("[BENCH-V3-GPU] 预热帧失败 arm=%s frame=%d: %s\n", arm, i,
                        warm.error_string().c_str());
            break;
        }
    }

    Collected c;
    c.frame_ms.reserve(static_cast<size_t>(frames));
    c.e2e_ms.reserve(static_cast<size_t>(frames));
    std::uint64_t gpu_nodes = 0, cpu_nodes = 0, single_calls = 0, multi_calls = 0;
    std::uint64_t downloads = 0, frame_uploads = 0, fallback_nodes = 0;
    // T6 M1（修复轮，纯追加）：惰性 CPU 镜像的取证列。downloads 口径不变，下列四项
    // 只做增量记账，不改任何既有列/门。
    std::uint64_t download_bytes = 0, deferred_nodes = 0, lazy_mirror_downloads = 0;
    std::uint64_t mirror_failure_nodes = 0;
    // T6 M2（纯追加）：命令批取证列（不改 COUNT/LAZY 的任何字段/格式）
    std::uint64_t batch_calls = 0, batch_submits = 0, batch_flushes = 0;
    int batch_frames = 0;
    int zero_gpu_frames = 0, measured = 0;

    // T6 M1（修复轮）：显存峰值 —— 在**帧边界**采样 compute_context::query_vram
    // （DX12 后端 = DXGI IDXGIAdapter3::QueryVideoMemoryInfo(LOCAL) 的 CurrentUsage）。
    // 口径：适配器级 LocalUsage（**含其它进程**），不是本进程独占；只在同窗/同臂间比较。
    // 采样点全部落在 run_frame 的计时窗口之外 ⇒ 不影响 frame_ms。
    std::uint64_t vram_peak_used = 0, vram_total = 0;
    auto sample_vram = [&]() {
        compute::compute_context::vram_info vi;
        if (compute::compute_context::instance().query_vram(vi)) {
            if (vi.used_bytes > vram_peak_used) vram_peak_used = vi.used_bytes;
            if (vi.total_bytes > vram_total) vram_total = vi.total_bytes;
        }
    };
    sample_vram();

    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        if (tier != "latency" && i > 0) {
            const int interval_us = std::max(1, args.interval_us);
            const auto due =
                t0 + std::chrono::microseconds(static_cast<long long>(interval_us) * i);
            std::this_thread::sleep_until(due);
        }
        const auto s0 = std::chrono::steady_clock::now();
        auto r = session.run_frame({pool.at(i)});
        const auto s1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(s1 - s0).count();
        sample_vram();   // 计时窗口之外（不污染 frame_ms）
        ++c.accepted;
        ++c.taken;
        c.frame_ms.push_back(ms);
        c.e2e_ms.push_back(ms);   // 顺序执行无队列：提交即执行，与 frame_ms 同点
        if (!r.ok()) {
            ++c.failed;
            std::printf("[BENCH-V3-GPU] 帧失败 arm=%s frame=%d: %s\n", arm, i,
                        r.error_string().c_str());
            // T6 M1 修复轮：失败帧的 report 不返回 ⇒ 镜像物化失败计数从会话侧取，
            // 单独一行落盘（既有「帧失败」行格式一字不动）。计数为 0 的房子不打印，
            // 避免把「非镜像原因的失败」误读成镜像失败。
            const int mirror_fails = session.last_frame_mirror_failure_nodes();
            mirror_failure_nodes += static_cast<std::uint64_t>(mirror_fails);
            if (mirror_fails > 0) {
                std::printf("[BENCH-V3-GPU-LAZY-FAIL] graph=%s tier=%s arm=%s frame=%d "
                            "mirror_failure_nodes=%d\n",
                            g.tag.c_str(), tier.c_str(), arm, i, mirror_fails);
            }
            continue;
        }
        const v3run::GpuFrameReport& rep = r.value();
        gpu_nodes += static_cast<std::uint64_t>(rep.stats.gpu_nodes);
        cpu_nodes += static_cast<std::uint64_t>(rep.stats.cpu_nodes);
        single_calls += static_cast<std::uint64_t>(rep.stats.single_device_calls);
        multi_calls += static_cast<std::uint64_t>(rep.stats.multi_device_calls);
        downloads += rep.stats.downloads;
        frame_uploads += rep.stats.uploads;
        download_bytes += rep.stats.download_bytes;
        deferred_nodes += static_cast<std::uint64_t>(rep.stats.deferred_nodes);
        lazy_mirror_downloads += rep.stats.lazy_mirror_downloads;
        mirror_failure_nodes += static_cast<std::uint64_t>(rep.stats.mirror_failure_nodes);
        batch_calls += static_cast<std::uint64_t>(rep.stats.batch.calls);
        batch_submits += static_cast<std::uint64_t>(rep.stats.batch.submits);
        batch_flushes += rep.stats.batch.flushes;
        if (rep.stats.batch.calls > 0) ++batch_frames;
        fallback_nodes += static_cast<std::uint64_t>(rep.stats.gpu_exception_fallback_nodes +
                                                     rep.stats.gpu_fail_fallback_nodes +
                                                     rep.stats.gpu_internal_cpu_nodes);
        if (rep.stats.gpu_nodes == 0) ++zero_gpu_frames;
        ++measured;
        // 逐帧取证只打前 3 帧（长跑时不刷屏；总量见收尾的 COUNT 行）
        if (i < 3) {
            std::printf("[BENCH-V3-GPU-FRAME] graph=%s tier=%s arm=%s frame=%d "
                        "gpu_nodes=%d cpu_nodes=%d single=%d multi=%d downloads=%llu "
                        "outputs=%zu frame_ms=%.3f\n",
                        g.tag.c_str(), tier.c_str(), arm, i, rep.stats.gpu_nodes,
                        rep.stats.cpu_nodes, rep.stats.single_device_calls,
                        rep.stats.multi_device_calls,
                        static_cast<unsigned long long>(rep.stats.downloads),
                        rep.outputs.size(), ms);
        }
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    m = summarise(c, elapsed_ms);
    m.requested = frames;
    m.device = device_tag;   // 如实填写（GPU 臂 = "dx12"），绝不沿用 "CPU"
    std::printf("[BENCH-V3-GPU-COUNT] graph=%s tier=%s arm=%s frames=%d measured=%d failed=%llu "
                "gpu_nodes=%llu cpu_nodes=%llu fallback_nodes=%llu single_device_calls=%llu "
                "multi_device_calls=%llu downloads=%llu frame_uploads=%llu "
                "zero_gpu_frames=%d compare_per_node=%d\n",
                g.tag.c_str(), tier.c_str(), arm, frames, measured,
                static_cast<unsigned long long>(c.failed),
                static_cast<unsigned long long>(gpu_nodes),
                static_cast<unsigned long long>(cpu_nodes),
                static_cast<unsigned long long>(fallback_nodes),
                static_cast<unsigned long long>(single_calls),
                static_cast<unsigned long long>(multi_calls),
                static_cast<unsigned long long>(downloads),
                static_cast<unsigned long long>(frame_uploads), zero_gpu_frames,
                gopts.compare_per_node ? 1 : 0);
    // T6 M1（修复轮，纯追加）：惰性 CPU 镜像的取值列 —— 与上一行 [BENCH-V3-GPU-COUNT]
    // 并存、不改其字段/格式。track 取会话**实际生效**的档位（env/选项优先级由执行器
    // 决定，本行不重算）；MirrorFailure 为「回退前物化输入镜像失败」的 V3R1015 计数
    // （失败帧的计数也从会话侧并入，不再丢弃）。
    std::printf("[BENCH-V3-GPU-LAZY] graph=%s tier=%s arm=%s track=%s downloads=%llu "
                "download_bytes=%llu deferred_nodes=%llu lazy_mirror_downloads=%llu "
                "mirror_failure_nodes=%llu vram_peak_used_bytes=%llu vram_total_bytes=%llu\n",
                g.tag.c_str(), tier.c_str(), arm,
                session.effective_eager_downloads() ? "eager" : "lazy",
                static_cast<unsigned long long>(downloads),
                static_cast<unsigned long long>(download_bytes),
                static_cast<unsigned long long>(deferred_nodes),
                static_cast<unsigned long long>(lazy_mirror_downloads),
                static_cast<unsigned long long>(mirror_failure_nodes),
                static_cast<unsigned long long>(vram_peak_used),
                static_cast<unsigned long long>(vram_total));

    // T6 M2（纯追加）：命令批的取值列 —— 与 [BENCH-V3-GPU-COUNT]/[BENCH-V3-GPU-LAZY] 并存，
    // **不改两行的任何字段/格式**。mode 取会话**实际生效**的批档（env/选项优先级由执行器
    // 决定，本行不重算）；flushes = 批内被 CPU 读回强制同步的次数（目标 0；>0 说明该帧
    // 有节点把批拆了 —— 结果仍正确，只是收益缩水，见 gpu_executor.h 的批注释）。
    // T6 M3（纯追加，行尾新键）：batch_chunk = 会话实际生效的子批粒度（0 = 整帧批/未开批；
    // K>=2 = 每 K 节点一次 end_batch_submit；calls/submits 此时 = 段数）。
    std::printf("[BENCH-V3-GPU-BATCH] graph=%s tier=%s arm=%s mode=%s batch_frames=%d "
                "batch_calls=%llu batch_submits=%llu flushes=%llu measured=%d batch_chunk=%d\n",
                g.tag.c_str(), tier.c_str(), arm,
                session.effective_batch_kernels() ? "batch" : "off", batch_frames,
                static_cast<unsigned long long>(batch_calls),
                static_cast<unsigned long long>(batch_submits),
                static_cast<unsigned long long>(batch_flushes), measured,
                session.effective_batch_chunk());

    // 硬门：一帧都没落到 GPU ⇒ 该臂的读数只是 CPU 读数，不得冒充 GPU（更不得静默退化）
    if (measured == 0 || gpu_nodes == 0) {
        std::printf("[BENCH-V3-GPU] 硬失败：arm=%s 未产出任何 GPU 节点读数"
                    "（measured=%d gpu_nodes=%llu zero_gpu_frames=%d）——"
                    "本次读数不作 GPU 结论\n",
                    arm, measured, static_cast<unsigned long long>(gpu_nodes), zero_gpu_frames);
        raise_v3_gpu_abort(1);
        m.valid = false;
    } else if (zero_gpu_frames > 0) {
        // 部分帧全 CPU（例如设备丢失/资源耗尽）：如实告警，不悄悄当成 GPU 帧
        std::printf("[BENCH-V3-GPU] 警告：arm=%s 有 %d/%d 帧 gpu_nodes=0（该帧实为 CPU 帧）\n",
                    arm, zero_gpu_frames, measured);
    }
    return m;
}

struct V3TierResult {
    std::string graph;
    std::string tier;
    bool has_manual = false;
    bool has_onnx = false;
    bool valid = false;
    RoundMetrics v1;
    RoundMetrics manual;
    RoundMetrics onnx;
};

// ==============================================================================
// T3（纯追加）：V3 两臂的 GPU 档（--device rhi ⇒ 走 GpuExecSession）
//
// 与 CPU 档（run_v3_tiers，原样未动）的差异只在执行体：
// - V3 两臂用 GpuExecSession（顺序单帧，每轮新建一台会话、轮内预热丢弃）；
// - V1 对照臂仍是 run_round（CPU 引擎）⇒ 比值是「V3 GPU 臂 vs V1 CPU 臂」，跨设备
//   比值，判读时必须连 device 标签一起看（[BENCH-ARM-STATE] device="dx12"）；
// - 臂名沿用 V3-manual / V3-ONNX（不额外加后缀）：设备差异由 device 字段与
//   [BENCH-V3-GPU-CFG]/[BENCH-V3-GPU-COUNT] 两行自证，避免既有 ratio/median 行口径漂移；
// - GPU 不可用 ⇒ 打印 [SKIP] 并置 77（仓内 asset_skip 同口径），**绝不静默退化为 CPU 臂**；
// - GPU 臂跑完但 gpu_nodes==0 ⇒ 硬失败（exit 1），同样不冒充 GPU 读数。
// ==============================================================================
std::vector<V3TierResult> run_v3_tiers_gpu(const Graph& g, const InputPool& pool,
                                           const BenchArgs& args,
                                           const V3Bundle& manual_bundle,
                                           const V3Bundle& onnx_bundle,
                                           std::vector<V3TierResult> out) {
    if (!manual_bundle.ok && !onnx_bundle.ok) return out;

    // 性能臂选项：compare_per_node 必须显式 false（缺省 true 会在同一帧再跑一遍纯 CPU
    // 参考 ⇒ 口径污染；T10.4 教训 4.47 s/帧）。fp16 主档保持 false（纯 fp32）。
    v3run::GpuExecOptions gopts;
    gopts.compare_per_node = false;
    gopts.fp16 = false;
    gopts.fp16_track = "A";

    // 设备可用性前置探测（用真实计划探，不造假设备）：不可用 ⇒ 跳过整段 V3，退出码 77
    {
        const v3ns::ExecPlan& probe_plan =
            manual_bundle.ok ? manual_bundle.plan : onnx_bundle.plan;
        v3run::GpuExecSession probe(probe_plan, gopts);
        std::printf("[BENCH-V3-GPU-PROBE] graph=%s available=%d error=\"%s\" "
                    "device_summary=\"%s\" compare_per_node=%d\n",
                    g.tag.c_str(), probe.available() ? 1 : 0, probe.error().c_str(),
                    probe.device_summary().c_str(), gopts.compare_per_node ? 1 : 0);
        if (!probe.available()) {
            std::printf("[SKIP] 无可用 GPU 上下文：graph=%s 请求 --device rhi 但 V3 GPU 臂"
                        "不可用（%s）——V3 GPU 臂未执行，绝不静默退化为 CPU 臂\n",
                        g.tag.c_str(),
                        probe.error().empty() ? "GpuDevicePlan.available=false"
                                              : probe.error().c_str());
            raise_v3_gpu_abort(test_assets::k_skip_return_code);
            return out;
        }
    }

    for (const char* tier_c : {"real", "latency"}) {
        const std::string tier = tier_c;
        if (!has_entry(args.tiers, tier)) continue;
        const bool is_latency = (tier == "latency");
        const int inflight = is_latency ? 1 : args.max_inflight;
        const int frames = is_latency ? args.latency_frames : args.frames;
        // GPU 执行体是顺序单帧 ⇒ 打印/落表用有效在途 1（请求值在 CFG 行照打印）
        const int gpu_inflight = 1;
        const int interval_us = is_latency ? 0 : args.interval_us;
        std::vector<RoundMetrics> v1_rounds, manual_rounds, onnx_rounds;
        for (int round = 1; round <= args.rounds; ++round) {
            // V1 对照臂：与 CPU 档逐字同一条路径（run_round，不带 --assert 时不判门）
            const RoundMetrics m1 =
                run_round(g, pool, args, /*v2=*/false, tier, inflight, frames);
            if (!m1.valid) {
                std::printf("[BENCH-V3] graph=%s tier=%s V1 轮失败\n", g.tag.c_str(),
                            tier.c_str());
                return out;
            }
            print_round(g, tier, "V1", inflight, interval_us, round, m1);
            v1_rounds.push_back(m1);
            if (manual_bundle.ok) {
                v3run::GpuExecSession gsession(manual_bundle.plan, gopts);
                if (!gsession.available()) {
                    std::printf("[BENCH-V3-GPU] manual 会话不可用: %s\n",
                                gsession.error().c_str());
                    raise_v3_gpu_abort(test_assets::k_skip_return_code);
                    return out;
                }
                const RoundMetrics mm = run_v3_round_gpu(g, pool, args, gsession, gopts, tier,
                                                        gpu_inflight, frames, "V3-manual", "dx12");
                if (!mm.valid) return out;
                print_round(g, tier, "V3-manual", gpu_inflight, interval_us, round, mm);
                manual_rounds.push_back(mm);
            }
            if (onnx_bundle.ok) {
                v3run::GpuExecSession gsession(onnx_bundle.plan, gopts);
                if (!gsession.available()) {
                    std::printf("[BENCH-V3-GPU] onnx 会话不可用: %s\n",
                                gsession.error().c_str());
                    raise_v3_gpu_abort(test_assets::k_skip_return_code);
                    return out;
                }
                const RoundMetrics mo = run_v3_round_gpu(g, pool, args, gsession, gopts, tier,
                                                        gpu_inflight, frames, "V3-ONNX", "dx12");
                if (!mo.valid) return out;
                print_round(g, tier, "V3-ONNX", gpu_inflight, interval_us, round, mo);
                onnx_rounds.push_back(mo);
            }
        }
        V3TierResult r;
        r.graph = g.tag;
        r.tier = tier;
        r.has_manual = manual_bundle.ok;
        r.has_onnx = onnx_bundle.ok;
        r.v1 = median_of_rounds(v1_rounds);
        if (r.has_manual) {
            r.manual = median_of_rounds(manual_rounds);
            print_median(g, tier, "V3-manual", gpu_inflight, interval_us, manual_rounds);
        }
        if (r.has_onnx) {
            r.onnx = median_of_rounds(onnx_rounds);
            print_median(g, tier, "V3-ONNX", gpu_inflight, interval_us, onnx_rounds);
        }
        print_median(g, tier, "V1(v3cmp)", inflight, interval_us, v1_rounds);
        if (r.v1.throughput_fps > 0.0) {
            const double tp_m = r.has_manual && r.manual.throughput_fps > 0.0
                                    ? r.manual.throughput_fps / r.v1.throughput_fps
                                    : 0.0;
            const double tp_o = r.has_onnx && r.onnx.throughput_fps > 0.0
                                    ? r.onnx.throughput_fps / r.v1.throughput_fps
                                    : 0.0;
            const double lat_m = r.has_manual && r.manual.e2e_p50_ms > 0.0 &&
                                         r.v1.e2e_p50_ms > 0.0
                                     ? r.manual.e2e_p50_ms / r.v1.e2e_p50_ms
                                     : 0.0;
            const double lat_o = r.has_onnx && r.onnx.e2e_p50_ms > 0.0 &&
                                         r.v1.e2e_p50_ms > 0.0
                                     ? r.onnx.e2e_p50_ms / r.v1.e2e_p50_ms
                                     : 0.0;
            // GPU 档专用：两臂各自的实测设备 + 逐臂中位数（取证用，不改任何断言）
            std::printf("[BENCH-V3-GPU-RATIO] graph=%s tier=%s "
                        "manual_device=\"%s\" onnx_device=\"%s\" v1_device=\"%s\" "
                        "v3manual_tp_over_v1=%.3f v3onnx_tp_over_v1=%.3f "
                        "v3manual_lat_over_v1=%.3f v3onnx_lat_over_v1=%.3f "
                        "v3manual_frame_p50_ms=%.3f v3onnx_frame_p50_ms=%.3f "
                        "v1_frame_p50_ms=%.3f\n",
                        g.tag.c_str(), tier.c_str(), r.manual.device.c_str(),
                        r.onnx.device.c_str(), r.v1.device.c_str(), tp_m, tp_o, lat_m, lat_o,
                        r.manual.frame_p50_ms, r.onnx.frame_p50_ms, r.v1.frame_p50_ms);
        }
        r.valid = true;
        out.push_back(std::move(r));
    }
    return out;
}

// ==============================================================================
// T5（诊断探针，纯追加，env 门控）：V3 两臂的 intraop 决策器**增量**打印
//
// 要回答的问题：`MYLIB_V3_INLINE_INTRAOP=1` 时 `core::decide_intraop` 到底有没有被
// 调用、判成什么、拒绝原因是什么。上一轮 640 A/B 无收益、160 位级可能「空过」，缺的
// 正是决策器视角的证据。
//
// 为什么必须在**快照之间求差**：`get_intraop_sched_stats()` 是进程累计值，同一进程里
// V1 对照臂（V1 缺省开 intraop）也往同一批计数器里记数。故在 V1 轮**之后**、V3-manual
// **之前**取一次快照，V3-ONNX 结束后再取一次，只打印这段区间的增量 ⇒ 只统计 V3 两臂。
//
// 约束：只读（`get_intraop_sched_stats()` 是只读出口）+ 只打印；不 reset 统计/滑窗
// （避免污染后续学习状态），不改任何判据/阈值/断言。不设 `MYLIB_V3_INTRAOP_STATS=1`
// 时**不产生任何输出**（既有 stdout 逐字不变），只剩两次快照拷贝的开销。
// ==============================================================================
namespace intraop_probe {

constexpr int kRejectKinds = static_cast<int>(core::intraop_reject::kinds);
constexpr int kOpKinds = static_cast<int>(core::intraop_op_kind::kinds);
const char* const kKindName[kOpKinds] = {"conv2d", "pooling", "concat"};

bool stats_enabled() {
    const char* e = std::getenv("MYLIB_V3_INTRAOP_STATS");
    return e != nullptr && e[0] == '1';
}

unsigned long long sub_u64(uint64_t after, uint64_t before) {
    return static_cast<unsigned long long>(after >= before ? after - before : 0);
}

// 打印 [before, after) 区间的增量。peak_* 是进程级单调峰值 ⇒ 单独给出增量（本轮是否
// 改写了历史峰值）与绝对值（历史峰值本身），两者都摆出来避免「delta=0」被误读成
// 「没并行过」——真判据是 parallel_calls。
void print_delta(const char* graph, const std::string& tier, int round, int inline_intraop,
                 const core::intraop_sched_stats& before,
                 const core::intraop_sched_stats& after) {
    if (!stats_enabled()) return;
    unsigned long long rej[kRejectKinds] = {};
    unsigned long long rej_by_kind[kRejectKinds][kOpKinds] = {};
    unsigned long long rej_kind_sum = 0;
    unsigned long long rej_flat_sum = 0;
    for (int r = 0; r < kRejectKinds; ++r) {
        rej[r] = sub_u64(after.reject_reason[r], before.reject_reason[r]);
        rej_flat_sum += rej[r];
        for (int k = 0; k < kOpKinds; ++k) {
            rej_by_kind[r][k] =
                sub_u64(after.reject_reason_by_kind[r][k], before.reject_reason_by_kind[r][k]);
            rej_kind_sum += rej_by_kind[r][k];
        }
    }
    std::printf(
        "[INTRAOP-STATS] graph=%s tier=%s round=%d arm=V3 inline_intraop=%d "
        "scope=V3-manual+V3-ONNX "
        "decisions=%llu parallel_calls=%llu rejected_calls=%llu rejected_degraded=%llu "
        "decisions_by_kind=conv2d:%llu/pooling:%llu/concat:%llu "
        "peak_blocks=%llu peak_blocks_abs=%llu "
        "peak_inflight=%llu peak_inflight_abs=%llu "
        "unit_samples=%llu overhead_samples=%llu "
        "load_instant=%d last_reject=%s last_blocks=%d\n",
        graph, tier.c_str(), round, inline_intraop,
        sub_u64(after.decisions, before.decisions),
        sub_u64(after.parallel_calls, before.parallel_calls),
        sub_u64(after.rejected_calls, before.rejected_calls),
        sub_u64(after.rejected_degraded, before.rejected_degraded),
        sub_u64(after.decisions_by_kind[0], before.decisions_by_kind[0]),
        sub_u64(after.decisions_by_kind[1], before.decisions_by_kind[1]),
        sub_u64(after.decisions_by_kind[2], before.decisions_by_kind[2]),
        sub_u64(after.peak_blocks, before.peak_blocks),
        static_cast<unsigned long long>(after.peak_blocks),
        sub_u64(after.peak_inflight_blocks, before.peak_inflight_blocks),
        static_cast<unsigned long long>(after.peak_inflight_blocks),
        sub_u64(after.unit_samples, before.unit_samples),
        sub_u64(after.overhead_samples, before.overhead_samples),
        after.load_instant, core::intraop_reject_name(after.last_reject), after.last_blocks);
    // 第二行：拒绝原因一维账 + 按算子种类的矩阵（只列和 >0 的行，保持可读）。
    std::printf("[INTRAOP-STATS-KIND] graph=%s tier=%s round=%d reject_reason[%d]=(",
                graph, tier.c_str(), round, kRejectKinds);
    for (int r = 0; r < kRejectKinds; ++r) {
        std::printf("%s%s:%llu", r == 0 ? "" : ",", core::intraop_reject_name(
                                                  static_cast<core::intraop_reject>(r)), rej[r]);
    }
    std::printf(") per_kind=(");
    bool first_row = true;
    for (int r = 0; r < kRejectKinds; ++r) {
        unsigned long long row_sum = 0;
        for (int k = 0; k < kOpKinds; ++k) row_sum += rej_by_kind[r][k];
        if (row_sum == 0) continue;
        std::printf("%s%s{", first_row ? "" : "; ",
                    core::intraop_reject_name(static_cast<core::intraop_reject>(r)));
        first_row = false;
        for (int k = 0; k < kOpKinds; ++k) {
            std::printf("%s%s:%llu", k == 0 ? "" : ",", kKindName[k], rej_by_kind[r][k]);
        }
        std::printf("}");
    }
    std::printf(") rej_sum=%llu reject_flat_sum=%llu consistent=%d\n", rej_kind_sum, rej_flat_sum,
                rej_kind_sum == rej_flat_sum ? 1 : 0);
}

}  // namespace intraop_probe

// 图档级：建两臂计划（各一次），逐轮交替跑 V1 / V3-manual / V3-ONNX
std::vector<V3TierResult> run_v3_tiers(const Graph& g, const InputPool& pool,
                                       const BenchArgs& args) {
    std::vector<V3TierResult> out;
    if (!g.v3_manual && !g.v3_onnx) {
        std::printf("[BENCH-V3] graph=%s skip：无 V3 前端资产（合成档只保留 V1/V2 对照）\n",
                    g.tag.c_str());
        return out;
    }
    V3Bundle manual_bundle;
    V3Bundle onnx_bundle;
    if (g.v3_manual && !build_v3_plan(g, "manual", manual_bundle)) {
        std::printf("[BENCH-V3] graph=%s manual 计划构建失败: %s\n", g.tag.c_str(),
                    manual_bundle.err.c_str());
    }
    if (g.v3_onnx && !build_v3_plan(g, "onnx", onnx_bundle)) {
        std::printf("[BENCH-V3] graph=%s onnx 计划构建失败: %s\n", g.tag.c_str(),
                    onnx_bundle.err.c_str());
    }
    if (manual_bundle.ok && onnx_bundle.ok) {
        std::printf("[BENCH-V3-PLAN-EQ] graph=%s manual_hash=%s onnx_hash=%s equal=%d "
                    "manual_bitmap=%s onnx_bitmap=%s\n",
                    g.tag.c_str(), manual_bundle.plan.plan_hash().c_str(),
                    onnx_bundle.plan.plan_hash().c_str(),
                    manual_bundle.plan.plan_hash() == onnx_bundle.plan.plan_hash() ? 1 : 0,
                    manual_bundle.plan.bitmap_version.c_str(),
                    onnx_bundle.plan.bitmap_version.c_str());
    }
    if (!manual_bundle.ok && !onnx_bundle.ok) return out;

    // T3（纯追加）：--device rhi ⇒ V3 两臂改走 GpuExecSession（GPU 档）。
    // 缺省（--device cpu / 不带 --device）走下面的 CPU 档，逐字未动。
    if (args.device_rhi) {
        return run_v3_tiers_gpu(g, pool, args, manual_bundle, onnx_bundle, std::move(out));
    }

    for (const char* tier_c : {"real", "latency"}) {
        const std::string tier = tier_c;
        if (!has_entry(args.tiers, tier)) continue;
        const bool is_latency = (tier == "latency");
        const int inflight = is_latency ? 1 : args.max_inflight;
        const int frames = is_latency ? args.latency_frames : args.frames;
        std::vector<RoundMetrics> v1_rounds, manual_rounds, onnx_rounds;
        for (int round = 1; round <= args.rounds; ++round) {
            const RoundMetrics m1 =
                run_round(g, pool, args, /*v2=*/false, tier, inflight, frames);
            if (!m1.valid) {
                std::printf("[BENCH-V3] graph=%s tier=%s V1 轮失败\n", g.tag.c_str(),
                            tier.c_str());
                return out;
            }
            print_round(g, tier, "V1", inflight, is_latency ? 0 : args.interval_us, round, m1);
            v1_rounds.push_back(m1);
            // T5 诊断探针（纯追加，env 门控）：V3 两臂开始前取一次决策器快照。
            // 位置在 V1 轮之后 ⇒ V1 对照臂（缺省开 intraop）的计数落在区间之外。
            const core::intraop_sched_stats probe_pre = core::get_intraop_sched_stats();
            if (manual_bundle.ok) {
                v3run::SessionOptions so;
                so.max_inflight = inflight;
                so.policy = v3run::DeliveryPolicy::ordered;
                so.inline_policy = v3_inline_policy();
                so.inline_intraop = v3_inline_intraop();
                v3run::Session session(manual_bundle.plan, so);
                if (!session.valid()) {
                    std::printf("[BENCH-V3] manual Session 无效: %s\n", session.error().c_str());
                    return out;
                }
                const RoundMetrics mm =
                    run_v3_round(g, pool, args, session, tier, inflight, frames, "V3-manual");
                if (!mm.valid) return out;
                print_round(g, tier, "V3-manual", inflight,
                            is_latency ? 0 : args.interval_us, round, mm);
                manual_rounds.push_back(mm);
            }
            if (onnx_bundle.ok) {
                v3run::SessionOptions so;
                so.max_inflight = inflight;
                so.policy = v3run::DeliveryPolicy::ordered;
                so.inline_policy = v3_inline_policy();
                so.inline_intraop = v3_inline_intraop();
                v3run::Session session(onnx_bundle.plan, so);
                if (!session.valid()) {
                    std::printf("[BENCH-V3] onnx Session 无效: %s\n", session.error().c_str());
                    return out;
                }
                const RoundMetrics mo =
                    run_v3_round(g, pool, args, session, tier, inflight, frames, "V3-ONNX");
                if (!mo.valid) return out;
                print_round(g, tier, "V3-ONNX", inflight, is_latency ? 0 : args.interval_us,
                            round, mo);
                onnx_rounds.push_back(mo);
            }
            // T5 诊断探针（纯追加，env 门控）：V3-ONNX 结束后取快照并打印本轮的增量。
            intraop_probe::print_delta(g.tag.c_str(), tier, round, v3_inline_intraop() ? 1 : 0,
                                       probe_pre, core::get_intraop_sched_stats());
        }
        V3TierResult r;
        r.graph = g.tag;
        r.tier = tier;
        r.has_manual = manual_bundle.ok;
        r.has_onnx = onnx_bundle.ok;
        r.v1 = median_of_rounds(v1_rounds);
        if (r.has_manual) {
            r.manual = median_of_rounds(manual_rounds);
            print_median(g, tier, "V3-manual", inflight,
                         is_latency ? 0 : args.interval_us, manual_rounds);
        }
        if (r.has_onnx) {
            r.onnx = median_of_rounds(onnx_rounds);
            print_median(g, tier, "V3-ONNX", inflight, is_latency ? 0 : args.interval_us,
                         onnx_rounds);
        }
        print_median(g, tier, "V1(v3cmp)", inflight, is_latency ? 0 : args.interval_us,
                     v1_rounds);
        if (r.v1.throughput_fps > 0.0) {
            const double tp_m = r.has_manual && r.manual.throughput_fps > 0.0
                                    ? r.manual.throughput_fps / r.v1.throughput_fps
                                    : 0.0;
            const double tp_o = r.has_onnx && r.onnx.throughput_fps > 0.0
                                    ? r.onnx.throughput_fps / r.v1.throughput_fps
                                    : 0.0;
            const double lat_m = r.has_manual && r.manual.e2e_p50_ms > 0.0 &&
                                         r.v1.e2e_p50_ms > 0.0
                                     ? r.manual.e2e_p50_ms / r.v1.e2e_p50_ms
                                     : 0.0;
            const double lat_o = r.has_onnx && r.onnx.e2e_p50_ms > 0.0 &&
                                         r.v1.e2e_p50_ms > 0.0
                                     ? r.onnx.e2e_p50_ms / r.v1.e2e_p50_ms
                                     : 0.0;
            const double onnx_over_manual =
                (r.has_manual && r.has_onnx && r.manual.throughput_fps > 0.0)
                    ? r.onnx.throughput_fps / r.manual.throughput_fps
                    : 0.0;
            std::printf("[BENCH-V3-RATIO] graph=%s tier=%s inflight=%d "
                        "v3manual_tp_over_v1=%.3f v3onnx_tp_over_v1=%.3f "
                        "v3manual_lat_over_v1=%.3f v3onnx_lat_over_v1=%.3f "
                        "onnx_tp_over_manual=%.3f\n",
                        g.tag.c_str(), tier.c_str(), inflight, tp_m, tp_o, lat_m, lat_o,
                        onnx_over_manual);
        }
        r.valid = true;
        out.push_back(std::move(r));
    }
    return out;
}

// ==============================================================================
// T4b：单帧延迟成对档 —— intraop=1（T4a 基线）vs intraop=N（T4b 算子内多线程）
//
// 为什么单独成档、且必须**同进程交替**测：
// 方案 R12 已明确禁止跨窗口比较——本机同晚 V1 读数可漂 69%，跨进程/跨时段的比值完全
// 不可信。故这里在同一进程里，把两档（intraop=1 与 intraop=N）**逐轮交替**各测一遍
// （round i 内先 1 后 N），两臂在时间上相邻、机器状态相近；仍按臂聚合各轮取中位数。
//
// 两臂的语义差异（判读要点）：
//   · intraop=1：线程局部提示被置 0 ⇒ conv2d/pooling/concat 的算子内多线程内核**不激活**
//     （走原单线程路径），gemm 也不做行块并行 ⇒ 与 T4a 的 hint<=1 路径逐字同构，
//     等价于「T4b 之前」的单帧延迟基线；
//   · intraop=N：新内核激活（conv2d 按输出空间列、pooling 按输出行、concat 按输出行段）。
//   ⇒ frame_p50_v2_over_base < 1.0 即「算子内并行对单帧延迟的净收益」。
//
// 本档**不参与** real 档 2.5× 与 latency 档断言（阈值原样，一行不动）。
// ==============================================================================

// 采样时刻（人读；R12 要求一切性能读数带日期与机器负载说明）
std::string sampling_stamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm_buf{};
#if defined(_WIN32)
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[64] = {};
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm_buf);
    return std::string(buf);
}

// intraop 成对档：两臂都是 V2 引擎、都在途 1（单帧延迟语义），只差 intraop 宽度
bool run_intraop_tier(const Graph& g, const InputPool& pool, const BenchArgs& args) {
    const int hw = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));

    // ── T2 修复轮（P2-1）：本档开头复位决策器统计，消除**跨图/跨档累计污染** ──
    // BUG（修复前）：`get_intraop_sched_stats()` 返回的是**进程累计**值，而全文件没有
    // 任何 `reset_intraop_sched_stats()` 调用 ⇒ 多图/多档同进程运行时，本档的
    // `[BENCH-INTRAOP-SCHED]` / `[BENCH-INTRAOP-FLIGHT]` 两行实际混入了
    // office/official/real/zero/latency **全部**决策。质量轮实跑
    // `--graphs synthetic --tiers real,zero,latency,intraop` 得
    // `load_peak_inflight2=16.00`（本档两臂都在途 1，物理上不可能出现"在途 2 档"的样本）
    // ⇒ 跨档污染的硬证据。
    //
    // 选择「复位」而不是「改标签为 scope=process-cumulative」的理由（质量轮二选一）：
    //   · 判读价值：本档要回答的是"这个图、这个档、这两臂的宽度解耦效果"，累计值里
    //     混着别的图的算子分布，连 `speedup_mean[kind]` / `unit_cost_ns[kind]` 都被污染
    //     ⇒ 除了能自证"跑过"，判读价值接近于零；明示口径只是把坏数据标注得更诚实。
    //   · 复位**不损害后续档**：`reset_intraop_sched_stats()` 清的是三个性能滑窗
    //     （`unit_cost` / `overhead` / `speedup`）与统计计数（`intraop_scheduler.h:269-270`
    //     注释；`.cpp:reset_intraop_sched_stats` 实现），而**本档是 tiers 循环里的最后一档
    //     语义**——两臂都已跑完，本档末尾也不再有第二个档依赖"跨档学习"。
    //     即便用户在 `--tiers` 里把 intraop 放到中间，代价也只是后续档要重新冷启动学习
    //     （探针 1 次/算子 + 加速比滑窗重填，由预热帧吸收），**不会**导致功能错误；
    //     反过来留下累计值会让本档数字永久不可用。
    //   · 不改变任何断言：本档不参与 real/latency 的 2.5× 与单帧延迟断言（阈值原样）。
    //
    // 注意 reset 会清 `g_inflight_blocks` 与**本线程**的 `t_reserved_blocks`
    // （`intraop_scheduler.cpp:reset_intraop_sched_stats` 末尾两行），故必须在本档任何
    // 引擎构造 / 帧提交**之前**调用——此时上一档已排干（`run_round` 收尾
    // `while (c.taken < c.accepted)` + 引擎析构），同步复位是安全的。
    core::reset_intraop_sched_stats();
    int n_val = args.intraop;
    if (n_val <= 0) {
        // T2 起与 ParallelInferenceEngine 的自动宽度**同源**：缺省 = 物理并行度
        // （`intraop_subtasks == 0` ⇒ 取池的实际 core_threads，退化到 hardware_concurrency）。
        // 旧式 `hw / max_frames` 已随 T2 的宽度解耦作废——此处若仍按旧式算 8，
        // 本档的 wide 臂就测不到引擎的真实声明宽度，比值会失去意义。
        // 优先取池的实际 core_threads，与引擎实现同一条推导（池本档已由 main 初始化）。
        n_val = 0;
        {
            auto& pool = runtime::get_pool();
            if (pool.is_initialized() && pool.core_threads() > 0) {
                n_val = static_cast<int>(pool.core_threads());
            }
        }
        if (n_val <= 0) n_val = hw;
    }
    if (n_val < 2) n_val = 2;

    BenchArgs a_base = args;
    a_base.intraop = 1;
    BenchArgs a_wide = args;
    a_wide.intraop = n_val;

    const int frames = args.latency_frames;
    std::printf("[BENCH-INTRAOP] graph=%s tier=intraop inflight=1 frames=%d rounds=%d "
                "intraop_base=1 intraop_wide=%d sampling_time=%s "
                "note=\"同进程逐轮交替测两档；仅比值可比，禁止跨窗口比较\"\n",
                g.tag.c_str(), frames, args.rounds, n_val, sampling_stamp().c_str());

    std::vector<RoundMetrics> base_rounds, wide_rounds;
    base_rounds.reserve(static_cast<size_t>(args.rounds));
    wide_rounds.reserve(static_cast<size_t>(args.rounds));

    for (int round = 1; round <= args.rounds; ++round) {
        // 逐轮交替：round i 内先 baseline（intraop=1）后 wide（intraop=N）
        RoundMetrics m_base = run_round(g, pool, a_base, /*v2=*/true, "latency", 1, frames,
                                        "intraop1");
        if (!m_base.valid) return false;
        print_round(g, "intraop1", "V2", 1, 0, round, m_base);
        base_rounds.push_back(m_base);

        RoundMetrics m_wide = run_round(g, pool, a_wide, /*v2=*/true, "latency", 1, frames,
                                        "intraopN");
        if (!m_wide.valid) return false;
        print_round(g, "intraopN", "V2", 1, 0, round, m_wide);
        wide_rounds.push_back(m_wide);
    }

    const RoundMetrics mb = median_of_rounds(base_rounds);
    const RoundMetrics mw = median_of_rounds(wide_rounds);

    std::printf("[BENCH-INTRAOP-MED] graph=%s inflight=1 rounds=%zu intraop=1 "
                "throughput_fps=%.2f frame_avg_ms=%.3f frame_p50_ms=%.3f frame_p95_ms=%.3f "
                "frame_p99_ms=%.3f e2e_p50_ms=%.3f e2e_p95_ms=%.3f e2e_p99_ms=%.3f\n",
                g.tag.c_str(), base_rounds.size(), mb.throughput_fps, mb.frame_avg_ms,
                mb.frame_p50_ms, mb.frame_p95_ms, mb.frame_p99_ms, mb.e2e_p50_ms,
                mb.e2e_p95_ms, mb.e2e_p99_ms);
    std::printf("[BENCH-INTRAOP-MED] graph=%s inflight=1 rounds=%zu intraop=%d "
                "throughput_fps=%.2f frame_avg_ms=%.3f frame_p50_ms=%.3f frame_p95_ms=%.3f "
                "frame_p99_ms=%.3f e2e_p50_ms=%.3f e2e_p95_ms=%.3f e2e_p99_ms=%.3f\n",
                g.tag.c_str(), wide_rounds.size(), n_val, mw.throughput_fps, mw.frame_avg_ms,
                mw.frame_p50_ms, mw.frame_p95_ms, mw.frame_p99_ms, mw.e2e_p50_ms,
                mw.e2e_p95_ms, mw.e2e_p99_ms);

    const double frame_p50_ratio =
        (mb.frame_p50_ms > 0.0) ? (mw.frame_p50_ms / mb.frame_p50_ms) : 0.0;
    const double frame_p95_ratio =
        (mb.frame_p95_ms > 0.0) ? (mw.frame_p95_ms / mb.frame_p95_ms) : 0.0;
    const double frame_p99_ratio =
        (mb.frame_p99_ms > 0.0) ? (mw.frame_p99_ms / mb.frame_p99_ms) : 0.0;
    const double e2e_p50_ratio = (mb.e2e_p50_ms > 0.0) ? (mw.e2e_p50_ms / mb.e2e_p50_ms) : 0.0;
    const double e2e_p95_ratio = (mb.e2e_p95_ms > 0.0) ? (mw.e2e_p95_ms / mb.e2e_p95_ms) : 0.0;
    const double e2e_p99_ratio = (mb.e2e_p99_ms > 0.0) ? (mw.e2e_p99_ms / mb.e2e_p99_ms) : 0.0;
    const double tp_ratio =
        (mb.throughput_fps > 0.0) ? (mw.throughput_fps / mb.throughput_fps) : 0.0;

    std::printf("[BENCH-INTRAOP-RATIO] graph=%s intraop_wide=%d frame_p50_v2_over_base=%.3f "
                "frame_p95=%.3f frame_p99=%.3f e2e_p50=%.3f e2e_p95=%.3f e2e_p99=%.3f "
                "throughput_v2_over_base=%.3f (<1.0=延迟净收益) sampling_time=%s\n",
                g.tag.c_str(), n_val, frame_p50_ratio, frame_p95_ratio, frame_p99_ratio,
                e2e_p50_ratio, e2e_p95_ratio, e2e_p99_ratio, tp_ratio,
                sampling_stamp().c_str());

    // ── T4c 观测面：本档跑完后决策器的计数 / 拒绝原因分布 / 三个滑窗 ──
    // （决策数、并行数、拒绝原因分布、滑窗均值——成对档判读时的可观测依据）
    const auto ss = core::get_intraop_sched_stats();
    std::printf("[BENCH-INTRAOP-SCHED] graph=%s decisions=%llu parallel_calls=%llu "
                "rejected=%llu rejected_degraded=%llu "
                "rej_hint_off=%llu rej_env=%llu rej_pool_uninit=%llu rej_in_pool=%llu "
                "rej_grain=%llu rej_load_sat=%llu rej_not_worth=%llu "
                "peak_blocks=%llu peak_width_budget=%llu "
                "unit_conv_ns=%.4f unit_pool_ns=%.4f unit_concat_ns=%.4f unit_samples=%llu "
                "overhead_ns=%.0f overhead_samples=%llu "
                "load_mean=%.2f load_instant=%d load_samples=%llu sampling_time=%s\n",

                g.tag.c_str(),
                static_cast<unsigned long long>(ss.decisions),
                static_cast<unsigned long long>(ss.parallel_calls),
                static_cast<unsigned long long>(ss.rejected_calls),
                static_cast<unsigned long long>(ss.rejected_degraded),
                static_cast<unsigned long long>(ss.reject_reason[1]),   // hint_off
                static_cast<unsigned long long>(ss.reject_reason[2]),   // env_off
                static_cast<unsigned long long>(ss.reject_reason[3]),   // pool_uninit
                static_cast<unsigned long long>(ss.reject_reason[4]),   // in_pool_task
                static_cast<unsigned long long>(ss.reject_reason[5]),   // grain
                static_cast<unsigned long long>(ss.reject_reason[6]),   // load_saturated
                static_cast<unsigned long long>(ss.reject_reason[7]),   // not_worthwhile
                static_cast<unsigned long long>(ss.peak_blocks),
                static_cast<unsigned long long>(ss.peak_width_budget),
                ss.unit_cost_ns[0], ss.unit_cost_ns[1], ss.unit_cost_ns[2],
                static_cast<unsigned long long>(ss.unit_samples),
                ss.overhead_ns,
                static_cast<unsigned long long>(ss.overhead_samples),
                ss.load_mean, ss.load_instant,
                static_cast<unsigned long long>(ss.load_samples),
                sampling_stamp().c_str());

    // ── T2 扩围：超订防线的运行期判据 ──
    // `peak_inflight_blocks <= cap_inflight` 是 C6 的**真判据**（方案 §6 T2 质量门）。
    // 与上面的 peak_blocks 区别：后者只是单次决策给出的块数峰值（只能证明「被 hint 截断」），
    // 本行才是「多帧叠加后的总在飞块数」——决策前预留 + 执行期补差额共同维护。
    //
    // ── T2 修复轮（P1-2）：判据分母由 pool_threads 改为 cap_inflight ──
    // BUG（修复前）：这里判的是 `peak_inflight_blocks > pool_threads`（分母 32），而决策器
    // 的硬门 `cap = threads − 1 = 31`（`intraop_scheduler.cpp` ⑦ `:802` 附近
    // `const int cap = (threads > 0) ? (threads - 1) : 0;`）⇒ `peak ≤ 31 < 32` **恒成立**
    // ⇒ 这个指示器**永不报警**（结构性恒 0）。实跑 `peak=31`、甚至旧版首实现的 `37`
    // 都在旧判据下毫无意义地"通过"了一部分/全部场景，指示器等于没接线。
    //
    // FIX：① 打印 `cap_inflight = pool_threads − 1`（把分母显式化）；
    //      ② 判据改用 `peak > cap_inflight`（与硬门的 cap 同源，才判得动）。
    //      ③ 同时保留旧判据 `oversubscribed_vs_threads`（**只作对照**，结构性恒 0），
    //         让读者一眼看出"新旧分母差 1"正是修复点，不必翻代码。
    //
    // ── T2 修复轮（P1-2）：补一条**非结构性**的真实并发证据 ──
    // 上方判据只证明「闸门接线正确」（CAS 结构性保证 ≤ cap），**证明不了**
    // 「真实负载没超订」。故并列打印：
    //   · `peak_concurrent_frames`：本档两臂各轮 `ParallelInferenceEngine::stats()` 的
    //     帧级并发峰值（测得值，非结构量）；
    //   · `demand_frames_x_blocks = peak_concurrent_frames × peak_blocks`：**无闸门时**的
    //     乘性需求（两个独立测量的极值之积）与池线程数的比值。
    //     这是 C6 担心的真实形态：T3 之后 inter-op 真投池，倍率会变成
    //     「帧数 × 批内节点数 × 块数」，`>1.00x` 的部分正是被预留硬门吸收掉的量。
    //     它**不**参与判定（不是阈值，C2 不动），只是把"闸门到底挡住了多少"如实摆出来。
    const int pool_threads_now = [] {
        auto& pool = runtime::get_pool();
        if (!pool.is_initialized()) return 0;
        const size_t n = pool.core_threads();
        return (n > 0) ? static_cast<int>(n) : 0;
    }();
    // 硬门 cap = 池线程数 − 1（与 `intraop_scheduler.cpp` ⑦ 的 cap 逐字同源）
    const int cap_inflight = (pool_threads_now > 0) ? (pool_threads_now - 1) : 0;
    const int64_t peak_inflight = static_cast<int64_t>(ss.peak_inflight_blocks);
    // 判据本体抽成一个 lambda：实测值与下面的自检用**同一条表达式**，避免"自检和判据
    // 各写一遍"造成的假证据。
    const auto oversubscribed_at = [](int64_t peak, int cap) -> int {
        return (cap > 0 && peak > cap) ? 1 : 0;
    };
    const auto oversubscribed_old_at = [](int64_t peak, int threads) -> int {
        return (threads > 0 && peak > threads) ? 1 : 0;
    };
    const int oversubscribed = oversubscribed_at(peak_inflight, cap_inflight);
    // 对照：旧判据（分母 = pool_threads）。它对**实测值**结构性恒 0（peak ≤ cap < threads）。
    const int oversubscribed_vs_threads = oversubscribed_old_at(peak_inflight, pool_threads_now);
    // **指示器非结构性零的自检（P1-2 验收证据，不是断言、不参与判定）**：
    // 在「刚好溢出 1 块」这个唯一被旧判据漏掉的形态（peak = cap + 1 = pool_threads）上
    // 分别代入新旧判据 ⇒ 期望新判据 1、旧判据 0。若哪天有人把分母改回 pool_threads，
    // 这两个数会同时变成 0/0（旧判据恒不报警）而当场暴露。
    const int selftest_new_at_cap_plus1 = oversubscribed_at(cap_inflight + 1, cap_inflight);
    const int selftest_old_at_cap_plus1 =
        oversubscribed_old_at(cap_inflight + 1, pool_threads_now);
    // 真实并发证据：本档两臂各轮的帧级并发峰值取 max（V1 臂恒 0，取 max 即 V2 实测值）
    size_t peak_frames_tier = 0;
    for (const auto& r : base_rounds) peak_frames_tier = std::max(peak_frames_tier, r.v2_peak_frames);
    for (const auto& r : wide_rounds) peak_frames_tier = std::max(peak_frames_tier, r.v2_peak_frames);
    const uint64_t demand_frames_x_blocks =
        static_cast<uint64_t>(peak_frames_tier) * ss.peak_blocks;
    const double demand_vs_pool = (pool_threads_now > 0)
        ? static_cast<double>(demand_frames_x_blocks) / static_cast<double>(pool_threads_now)
        : 0.0;
    std::printf("[BENCH-INTRAOP-FLIGHT] graph=%s peak_inflight_blocks=%llu pool_threads=%d "
                "cap_inflight=%d oversubscribed=%d oversubscribed_vs_threads=%d(旧判据/恒0) "
                "selftest_new_at_cap_plus1=%d selftest_old_at_cap_plus1=%d "
                "peak_concurrent_frames=%llu demand_frames_x_blocks=%llu demand_vs_pool=%.2fx "
                "load_effective_mean=%.2f load_effective_peak=%.2f load_effective_samples=%llu "
                "load_peak_inflight0=%.2f(n=%llu) inflight1=%.2f(n=%llu) inflight2=%.2f(n=%llu) "
                "inflight3plus=%.2f(n=%llu) sampling_time=%s\n",
                g.tag.c_str(),
                static_cast<unsigned long long>(ss.peak_inflight_blocks), pool_threads_now,
                cap_inflight, oversubscribed, oversubscribed_vs_threads,
                selftest_new_at_cap_plus1, selftest_old_at_cap_plus1,
                static_cast<unsigned long long>(peak_frames_tier),
                static_cast<unsigned long long>(demand_frames_x_blocks), demand_vs_pool,
                ss.load_effective_mean, ss.load_effective_peak,
                static_cast<unsigned long long>(ss.load_effective_samples),
                ss.load_peak_by_inflight[0],
                static_cast<unsigned long long>(ss.load_samples_by_inflight[0]),
                ss.load_peak_by_inflight[1],
                static_cast<unsigned long long>(ss.load_samples_by_inflight[1]),
                ss.load_peak_by_inflight[2],
                static_cast<unsigned long long>(ss.load_samples_by_inflight[2]),
                ss.load_peak_by_inflight[3],
                static_cast<unsigned long long>(ss.load_samples_by_inflight[3]),
                sampling_stamp().c_str());
    return true;
}

// ==============================================================================
// C3 对拍（两臂同输入 ⇒ 原始输出 ≤1e-5 且检测框集合一致）
// 口径复用 test_parallel_inference.cpp 的 C3 用例。
// ==============================================================================

struct ParityResult {
    bool ran = false;
    bool shapes_equal = false;
    float output_max_abs_diff = -1.0f;
    bool boxes_equal = false;
    float box_max_coord_diff = -1.0f;
    size_t boxes_v1 = 0, boxes_v2 = 0;
    size_t compared_elems = 0;
    float conf_threshold = 0.0f;   // 对拍用的 conf 阈值（打印以便判读框集合是否空跑）
    // T5 修复轮：对拍两臂引擎的实测设备（同经 make_engine 构造 ⇒ 与计时臂同一接线）
    std::string device_v1, device_v2;
    std::string error;
};

bool max_abs_diff(const Tensor& a, const Tensor& b, float& diff_out) {
    if (a.size() != b.size()) return false;
    const auto& av = a.values();
    const auto& bv = b.values();
    float d = 0.0f;
    for (size_t i = 0; i < av.size(); ++i) {
        const float cur = std::fabs(av[i] - bv[i]);
        if (!(cur == cur)) return false;   // NaN
        if (cur > d) d = cur;
    }
    diff_out = d;
    return true;
}

bool detections_equal(const std::vector<std::vector<Detection>>& a,
                      const std::vector<std::vector<Detection>>& b, float tol,
                      float& worst_out) {
    if (a.size() != b.size()) return false;
    float worst = 0.0f;
    for (size_t s = 0; s < a.size(); ++s) {
        if (a[s].size() != b[s].size()) return false;
        for (size_t i = 0; i < a[s].size(); ++i) {
            if (a[s][i].class_id != b[s][i].class_id) return false;
            worst = std::max({worst, std::fabs(a[s][i].l - b[s][i].l),
                              std::fabs(a[s][i].t - b[s][i].t),
                              std::fabs(a[s][i].r - b[s][i].r),
                              std::fabs(a[s][i].b - b[s][i].b),
                              std::fabs(a[s][i].confidence - b[s][i].confidence)});
        }
    }
    worst_out = worst;
    return worst <= tol;
}

ParityResult run_parity(const Graph& g, const InputPool& pool, const BenchArgs& args) {
    ParityResult pr;
    // C3 对拍取更低 conf 阈值（0.01，同 test_ultralytics_recognizer 的口径）：真实模型
    // 吃到确定性噪声输入时 0.25 会几乎滤空，框集合比较就退化成「0 框对 0 框」；
    // 0.01 才能让「框数/类别/坐标」的比较真正有内容。**只用于对拍，不影响计时档**。
    PostProcessConfig parity_post = g.post;
    parity_post.conf_threshold = 0.01f;
    pr.conf_threshold = parity_post.conf_threshold;
    auto v1 = make_engine(g, /*v2=*/false, args, &parity_post);
    auto v2 = make_engine(g, /*v2=*/true, args, &parity_post);
    if (!v1 || !v2) {
        pr.error = "对拍引擎构建失败";
        return pr;
    }
    // T5 修复轮：对拍两臂也走同一 make_engine 接线，记录实测设备（自证对拍口径）
    pr.device_v1 = device_name(v1->device());
    pr.device_v2 = device_name(v2->device());
    const Tensor& input = pool.at(0);
    auto r1 = v1->predict(input);
    auto r2 = v2->predict(input);
    if (!r1.ok() || !r2.ok()) {
        pr.error = std::string("predict 失败: ") + (r1.ok() ? r2.message() : r1.message());
        return pr;
    }
    if (!r1.value().ok || !r2.value().ok) {
        pr.error = std::string("predict 内部失败: ") +
                   (r1.value().ok ? r2.value().error : r1.value().error);
        return pr;
    }
    pr.shapes_equal = (r1.value().outputs.size() == r2.value().outputs.size());
    float worst = 0.0f;
    bool diff_ok = pr.shapes_equal;
    for (size_t o = 0; o < r1.value().outputs.size() && o < r2.value().outputs.size(); ++o) {
        float d = 0.0f;
        if (!max_abs_diff(r1.value().outputs[o], r2.value().outputs[o], d)) {
            diff_ok = false;
            break;
        }
        pr.compared_elems += r1.value().outputs[o].size();
        worst = std::max(worst, d);
    }
    pr.output_max_abs_diff = diff_ok ? worst : -1.0f;
    float box_diff = 0.0f;
    pr.boxes_equal = detections_equal(r1.value().detections, r2.value().detections,
                                      1e-5f, box_diff);
    pr.box_max_coord_diff = pr.boxes_equal ? box_diff : -1.0f;
    for (const auto& sample : r1.value().detections) pr.boxes_v1 += sample.size();
    for (const auto& sample : r2.value().detections) pr.boxes_v2 += sample.size();
    pr.ran = true;
    return pr;
}

void print_parity(const Graph& g, const ParityResult& pr) {
    if (!pr.ran) {
        std::printf("[BENCH-PARITY] graph=%s ran=0 device_v1=\"%s\" device_v2=\"%s\" "
                    "error=%s\n",
                    g.tag.c_str(), pr.device_v1.c_str(), pr.device_v2.c_str(),
                    pr.error.c_str());
        return;
    }
    std::printf("[BENCH-PARITY] graph=%s ran=1 device_v1=\"%s\" device_v2=\"%s\" "
                "conf_threshold=%.3f output_max_abs_diff=%.3e "
                "elems=%zu shapes_equal=%d boxes_equal=%d box_max_coord_diff=%.3e "
                "boxes_v1=%zu boxes_v2=%zu\n",
                g.tag.c_str(), pr.device_v1.c_str(), pr.device_v2.c_str(),
                static_cast<double>(pr.conf_threshold),
                static_cast<double>(pr.output_max_abs_diff),
                pr.compared_elems, pr.shapes_equal ? 1 : 0, pr.boxes_equal ? 1 : 0,
                static_cast<double>(pr.box_max_coord_diff), pr.boxes_v1, pr.boxes_v2);
}

} // namespace

// ==============================================================================
// main
// ==============================================================================

int main(int argc, char** argv) {
    const BenchArgs args = parse_args(argc, argv);
    ensure_built_in_registered();

    // 两臂必须看到同一套线程池：显式以硬件并发初始化（绝不重复 init）
    {
        auto& pool = runtime::get_pool();
        if (!pool.is_initialized()) {
            unsigned hw = std::thread::hardware_concurrency();
            if (hw == 0) hw = 4;
            pool.init(hw, true, hw * 2);
        }
    }

    // ── T5 R10：--device rhi 时显式初始化计算上下文——否则 [BENCH-ENV] 与逐臂
    // 调试层探测只能拿到「未知」、两臂静默落到 CPU 路径（既有的 available=0 告警）。
    // 初始化失败不致命：保持既有告警与 CPU 退化路径逐字不变；绝不设 SKIP/改阈值。
    if (args.device_rhi) {
        (void)compute::compute_context::instance().initialize();
    }

    // ── 资产探测：请求的图档需要真实模型时，缺失按统一跳过语义退出 ──
    {
        std::vector<std::string> needed;
        for (const auto& tag : args.graphs) {
            if (tag == kGraphOffice) {
                const std::string dir = std::string(SOURCE_DIR) +
                    "/examples/yolov8_demo/res/models/yolov8n-office-old";
                needed.push_back(dir + "/yolov8n-office-old.onnx");
                needed.push_back(dir + "/yolov8n-office-old_config.json");
            } else if (tag == kGraphOfficial) {
                needed.push_back(std::string(SOURCE_DIR) +
                    "/tests/ai/demo/yolov8/res/models/models/yolov8n/yolov8n.onnx");
            }
        }
        const auto missing = test_assets::missing_assets(needed, /*verbose=*/true);
        if (!missing.empty()) {
            // 缺资产：77（CTest 记 Skipped）/ MYLIB_REQUIRE_ASSETS 置位时 1（Failed）
            return test_assets::missing_assets_exit_code(missing);
        }
    }

    print_environment(args);

    std::vector<TierArmResult> results;
    std::vector<ParityResult> parities;
    std::vector<V3TierResult> v3_results;   // T4：V1 / V3-manual / V3-ONNX 同机交替

    for (const auto& tag : args.graphs) {
        Graph g;
        g.tag = tag;
        std::string err;
        if (!prepare_graph(g, args, err)) {
            std::printf("[BENCH] 图档准备失败 graph=%s: %s\n", tag.c_str(), err.c_str());
            return 1;
        }

        InputPool pool;
        pool.build(g.in_c, g.in_h, g.in_w);

        // C3：两臂同输入一致性（无条件报数；--assert 时作为断言之一）
        ParityResult pr = run_parity(g, pool, args);
        print_parity(g, pr);
        parities.push_back(pr);

        // 预热：每臂每图一次（丢弃前 ≥10 帧；之后各轮共享已预热的池/代码/分配器）
        for (int v2 = 0; v2 < 2; ++v2) {
            if (!run_warmup(g, pool, args, v2 == 1)) {
                std::printf("[BENCH] 预热失败 graph=%s arm=%s\n", tag.c_str(),
                            v2 ? "V2" : "V1");
                return 1;
            }
        }

        for (const auto& tier : args.tiers) {
            // T4b：intraop 成对档走独立测量体（两臂都是 V2，只差 intraop 宽度；
            // 不参与 real/latency 的断言，阈值原样）
            if (tier == "intraop") {
                if (!run_intraop_tier(g, pool, args)) {
                    std::printf("[BENCH] intraop 成对档失败 graph=%s\n", tag.c_str());
                    return 1;
                }
                continue;
            }
            const bool is_latency = (tier == "latency");
            const int inflight = is_latency ? 1 : args.max_inflight;
            const int interval_us = (tier == "real") ? std::max(1, args.interval_us) : 0;
            const int frames = is_latency ? args.latency_frames : args.frames;

            // 两臂**逐轮交替**（round i：先 V1 后 V2）——此前是「先跑完全部 V1 轮次、
            // 再跑全部 V2 轮次」，后跑的那一臂整体处于更高的 CPU 频率/温度区间，存在
            // 系统性漂移偏差（比值会被高估或低估，取决于哪一臂先跑）。交替后两臂在时间上
            // 相邻、机器状态相近；**中位数口径不变**（仍按臂聚合各轮后取中位数）。
            std::vector<TierArmResult> arms(2);
            for (int v2 = 0; v2 < 2; ++v2) {
                TierArmResult& tr = arms[static_cast<size_t>(v2)];
                tr.graph = tag;
                tr.tier = tier;
                tr.arm = v2 ? "V2" : "V1";
                tr.inflight = inflight;
                tr.interval_us = interval_us;
                // T5 R11：逐臂打印调试层状态（同进程两臂同状态；ON ⇒ 两臂同时作废）
                tr.debug_state = debug_layer_state();
                std::printf("[BENCH-ARM-STATE] graph=%s tier=%s arm=%s debug_layer=\"%s\"\n",
                            tag.c_str(), tier.c_str(), tr.arm.c_str(),
                            tr.debug_state.c_str());
            }
            for (int round = 1; round <= args.rounds; ++round) {
                for (int v2 = 0; v2 < 2; ++v2) {
                    TierArmResult& tr = arms[static_cast<size_t>(v2)];
                    const RoundMetrics m =
                        run_round(g, pool, args, v2 == 1, tier, inflight, frames);
                    if (!m.valid) return 1;
                    print_round(g, tier, tr.arm, inflight, interval_us, round, m);
                    tr.rounds.push_back(m);
                }
            }
            for (int v2 = 0; v2 < 2; ++v2) {
                TierArmResult& tr = arms[static_cast<size_t>(v2)];
                tr.median = median_of_rounds(tr.rounds);
                print_median(g, tier, tr.arm, inflight, interval_us, tr.rounds);
                results.push_back(std::move(tr));
            }

            // 每档立即打印比值（便于机器判读）
            const auto* r1 = find_result(results, tag, tier, "V1");
            const auto* r2 = find_result(results, tag, tier, "V2");
            if (r1 && r2) {
                std::printf("[BENCH-RATIO] graph=%s tier=%s throughput_v2_over_v1=%.3f "
                            "frame_p50_v2_over_v1=%.3f e2e_p50_v2_over_v1=%.3f\n",
                            tag.c_str(), tier.c_str(),
                            (r1->median.throughput_fps > 0.0)
                                ? r2->median.throughput_fps / r1->median.throughput_fps
                                : 0.0,
                            (r1->median.frame_p50_ms > 0.0)
                                ? r2->median.frame_p50_ms / r1->median.frame_p50_ms
                                : 0.0,
                            (r1->median.e2e_p50_ms > 0.0)
                                ? r2->median.e2e_p50_ms / r1->median.e2e_p50_ms
                                : 0.0);
            }
        }
        // T4：本图档的 V3 三臂段（同一张图的两条前端 vs V1；逐轮交替）
        {
            std::vector<V3TierResult> got = run_v3_tiers(g, pool, args);
            for (auto& r : got) v3_results.push_back(std::move(r));
        }
        // 本图档跑完：清理合成档的临时检查点（官方档临时目录由 TempDir 析构清理）
        if (!g.temp_ckpt.empty()) {
            std::error_code ec;
            std::filesystem::remove(g.temp_ckpt, ec);
            if (ec) {
                std::printf("[BENCH] 警告：临时检查点清理失败 %s（%s）\n",
                            g.temp_ckpt.c_str(), ec.message().c_str());
            }
            g.temp_ckpt.clear();
        }
    }

    // ── 汇总表（3 轮中位数；机器可读 + 人读均可用）──
    std::printf("[BENCH-TABLE-BEGIN]\n");
    for (const auto& r : results) {
        const TierArmResult* peer = find_result(
            results, r.graph, r.tier, (r.arm == "V1") ? "V2" : "V1");
        const double ratio = (r.arm == "V2" && peer && peer->median.throughput_fps > 0.0)
                                 ? r.median.throughput_fps / peer->median.throughput_fps
                                 : 0.0;
        std::printf("[BENCH-TABLE] tier=%s graph=%s inflight=%d interval_us=%d arm=%s "
                    "throughput_fps=%.2f frame_p50_ms=%.3f frame_p95_ms=%.3f "
                    "frame_p99_ms=%.3f throughput_ratio_v2_over_v1=%.3f\n",
                    r.tier.c_str(), r.graph.c_str(), r.inflight, r.interval_us,
                    r.arm.c_str(), r.median.throughput_fps, r.median.frame_p50_ms,
                    r.median.frame_p95_ms, r.median.frame_p99_ms, ratio);
    }
    std::printf("[BENCH-TABLE-END]\n");

    // ── T3（纯追加）：V3 GPU 臂的出口门 ──
    // 只在 --device rhi 且 V3 臂实际尝试过 GPU 时才可能非 0：
    //   77 = 无可用 GPU 上下文（跳过，与 asset_skip 同口径，不静默退化为 CPU 臂）；
    //    1 = GPU 臂跑完但 gpu_nodes==0（硬失败，读数不得冒充 GPU）。
    // 缺省 CPU 路径下该值恒为 0 ⇒ 行为与接线前完全一致。
    if (g_v3_gpu_abort_code != 0) {
        std::printf("[BENCH-V3-GPU-ABORT] exit=%d（%s）\n", g_v3_gpu_abort_code,
                    g_v3_gpu_abort_code == test_assets::k_skip_return_code
                        ? "无可用 GPU 上下文：V3 GPU 臂未执行"
                        : "V3 GPU 臂未产出 GPU 读数：硬失败");
        return g_v3_gpu_abort_code;
    }

    // ── 短跑自检 / 断言 ──
    if (args.frames < 20 || args.rounds < 1 || !args.do_assert) {
        std::printf("[BENCH-SHORT] 短跑自检模式：框架各图各档两臂均已跑通，"
                    "性能目标（real 档吞吐 ≥2.5×V1 且单帧延迟不劣于 V1）不在本轮断言。\n");
        return 0;
    }

    // 主判据图：真实模型优先（office > official）；只有合成图时退化为对照并明确告警
    std::string primary;
    for (const char* cand : {kGraphOffice, kGraphOfficial, kGraphSynthetic}) {
        if (has_entry(args.graphs, cand)) {
            primary = cand;
            break;
        }
    }
    if (primary == kGraphSynthetic) {
        std::printf("[BENCH-VERDICT] 警告：本次只跑了合成对照图，断言不构成真实模型性能结论\n");
    }
    const auto* rt_v1 = find_result(results, primary, "real", "V1");
    const auto* rt_v2 = find_result(results, primary, "real", "V2");
    const auto* lt_v1 = find_result(results, primary, "latency", "V1");
    const auto* lt_v2 = find_result(results, primary, "latency", "V2");

    if (!rt_v1 || !rt_v2 || rt_v1->median.throughput_fps <= 0.0) {
        std::printf("[BENCH-FAIL] graph=%s real 档结果缺失，无法判定吞吐\n", primary.c_str());
        return 2;
    }
    const double tp_ratio = rt_v2->median.throughput_fps / rt_v1->median.throughput_fps;
    const bool tp_ok = tp_ratio >= 2.5;   // 阈值原样：3 帧在途吞吐 ≥2.5×V1（R10/R11 只加状态门，阈值不动）

    bool lat_ok = false;
    double lat_ratio = 0.0;
    if (lt_v1 && lt_v2 && lt_v1->median.e2e_p50_ms > 0.0) {
        lat_ratio = lt_v2->median.e2e_p50_ms / lt_v1->median.e2e_p50_ms;
        lat_ok = lat_ratio <= 1.0;        // 阈值原样：单帧延迟 V2 ≤ V1
    } else {
        std::printf("[BENCH-FAIL] graph=%s 单帧延迟档（在途 1）结果缺失，"
                    "无法判定单帧延迟（请确认 --tiers 含 latency）\n", primary.c_str());
    }

    // ── T5 R10/R11：两臂调试层状态门（本节只决定「判不判」，不改任何阈值）──
    // R10：调试层开启按 dispatch 计 2–3 倍开销 ⇒ ON 时 2.5×/单帧断言**不作为结论**，
    //       标注「测量无效（带调试层）」并跳过；两臂数字同时作废（不是只作废 V2）。
    // R11：两臂必须同状态——同进程逐臂打印 [BENCH-ARM-STATE]，状态不一致同样不判。
    // 无 SDK/探测失败按 OFF/未知口径记录（R10），不拦截判定。
    const std::string dbg_v1 = rt_v1->debug_state;
    const std::string dbg_v2 = rt_v2->debug_state;
    const bool arms_same_state = (dbg_v1 == dbg_v2);
    const bool debug_on = debug_layer_enabled();
    bool skip_perf = false;
    // ── T5 修复轮：设备接线门（本节只决定「判不判」，不改任何阈值）──
    // 请求设备与两臂**实测**设备（engine->device()，取自计时臂中位数）必须一致：
    //   · --device rhi 而任一臂实测 ≠RHI（未接上/被打回 CPU）⇒ 「测量无效（设备未接线）」，
    //     2.5×/单帧断言跳过，**绝不产出 DX12 结论**；
    //   · --device rhi 而 GPU 上下文不可用 ⇒ 引擎虽标 RHI、实际回退 CPU，同样作废；
    //   · 反向同理：不带 --device rhi 而实测 ≠CPU 也作废（不得冒充 DX12）。
    // 缺省 CPU 路径实测必为 CPU ⇒ 本门不触发，行为与接线前完全一致。
    const std::string dev_want = args.device_rhi ? "RHI" : "CPU";
    const std::string dev_v1 = rt_v1->median.device;
    const std::string dev_v2 = rt_v2->median.device;
    {
        const bool dev_match = (dev_v1 == dev_want && dev_v2 == dev_want);
        const bool ctx_ok = !args.device_rhi ||
                            compute::compute_context::instance().available();
        if (!dev_match || !ctx_ok) {
            skip_perf = true;
            std::printf("[BENCH-VERDICT] 测量无效（设备未接线）：请求 device=%s "
                        "实测 V1=\"%s\" V2=\"%s\" ctx_available=%d —— "
                        "2.5×/单帧断言跳过，本次读数不作 DX12/CPU 结论\n",
                        dev_want.c_str(), dev_v1.c_str(), dev_v2.c_str(),
                        ctx_ok ? 1 : 0);
        }
    }
    if (debug_on) {
        skip_perf = true;
        std::printf("[BENCH-VERDICT] 测量无效（带调试层）：V1=\"%s\" V2=\"%s\" —— "
                    "2.5×/单帧断言跳过；关闭调试层后重采 V1 基线再判（R10/R11）\n",
                    dbg_v1.c_str(), dbg_v2.c_str());
    } else if (!arms_same_state) {
        skip_perf = true;
        std::printf("[BENCH-VERDICT] 两臂调试层状态不一致：V1=\"%s\" V2=\"%s\" —— "
                    "无同状态证据，2.5×/单帧断言不判（R11）\n",
                    dbg_v1.c_str(), dbg_v2.c_str());
    }

    // C3：两臂输出一致（主判据图）
    const ParityResult* prim_parity = nullptr;
    {
        size_t idx = 0;
        for (const auto& tag : args.graphs) {
            if (tag == primary && idx < parities.size()) prim_parity = &parities[idx];
            ++idx;
        }
    }
    // C3 按 R15③/R17④ 收口到结果级：判据 = boxes_equal（框数/类别一致 + 坐标与分数 ≤1e-5，
    // 由 detections_equal(..., 1e-5f, ...) 计算）。output_max_abs_diff 只照打印、作参考不设门
    // （两臂块划分不一致时 gemm N 余数路径固有 ULP 差，已登记于 CONTEXT.md）。
    const bool parity_ok = (prim_parity != nullptr) && prim_parity->ran &&
                           prim_parity->shapes_equal &&
                           prim_parity->output_max_abs_diff >= 0.0f &&
                           prim_parity->boxes_equal;

    const char* tp_verdict = skip_perf ? "SKIP(测量无效)" : (tp_ok ? "PASS" : "FAIL");
    const char* lat_verdict = skip_perf ? "SKIP(测量无效)" : (lat_ok ? "PASS" : "FAIL");
    std::printf("[BENCH-VERDICT] graph=%s cadence=real throughput_v2_over_v1=%.3f (需 ≥2.5) "
                "%s | latency_e2e_p50_v2_over_v1=%.3f (需 ≤1.0) %s | "
                "c3_output_diff=%.3e (参考、不设门) boxes_equal=%d (结果级判据) %s | "
                "device_want=%s device_v1=%s device_v2=%s\n",
                primary.c_str(), tp_ratio, tp_verdict, lat_ratio,
                lat_verdict,
                prim_parity ? static_cast<double>(prim_parity->output_max_abs_diff) : -1.0,
                (prim_parity && prim_parity->boxes_equal) ? 1 : 0,
                parity_ok ? "PASS" : "FAIL",
                dev_want.c_str(), dev_v1.c_str(), dev_v2.c_str());
    const bool tp_effective_ok = skip_perf || tp_ok;      // 状态门跳过 ⇒ 不作为失败
    const bool lat_effective_ok = skip_perf || lat_ok;

    // ── T4：V3 三臂判据（只增；既有 2.5× 与 lat_ratio 阈值/断言一行不动）──
    // real 档：V3 吞吐 ≥ V1；latency 档：V3 单帧 e2e p50 ≤ V1；
    // 两前端（manual/ONNX）在 real 档的吞吐比值须落在 [0.75,1.33]（无系统性差异）。
    bool v3_ok = true;
    bool v3_any = false;
    const auto ratio_or_zero = [](double num, double den) {
        return (den > 0.0) ? (num / den) : 0.0;
    };
    for (const auto& r : v3_results) {
        if (!r.valid) continue;
        v3_any = true;
        const double tp_m = r.has_manual
                                ? ratio_or_zero(r.manual.throughput_fps, r.v1.throughput_fps)
                                : 0.0;
        const double tp_o = r.has_onnx
                                ? ratio_or_zero(r.onnx.throughput_fps, r.v1.throughput_fps)
                                : 0.0;
        const double lat_m = r.has_manual
                                 ? ratio_or_zero(r.manual.e2e_p50_ms, r.v1.e2e_p50_ms)
                                 : 0.0;
        const double lat_o = r.has_onnx
                                 ? ratio_or_zero(r.onnx.e2e_p50_ms, r.v1.e2e_p50_ms)
                                 : 0.0;
        const double onnx_over_manual =
            (r.has_manual && r.has_onnx)
                ? ratio_or_zero(r.onnx.throughput_fps, r.manual.throughput_fps)
                : 0.0;
        bool tp_ok_m = true, tp_ok_o = true, lat_ok_m = true, lat_ok_o = true;
        if (r.tier == "real") {
            tp_ok_m = !r.has_manual ||
                      (r.v1.throughput_fps > 0.0 && r.manual.throughput_fps > 0.0 &&
                       tp_m >= 1.0);
            tp_ok_o = !r.has_onnx ||
                      (r.v1.throughput_fps > 0.0 && r.onnx.throughput_fps > 0.0 &&
                       tp_o >= 1.0);
        } else if (r.tier == "latency") {
            lat_ok_m = !r.has_manual ||
                       (r.v1.e2e_p50_ms <= 0.0 ||
                        (r.manual.e2e_p50_ms > 0.0 && lat_m <= 1.0));
            lat_ok_o = !r.has_onnx ||
                       (r.v1.e2e_p50_ms <= 0.0 ||
                        (r.onnx.e2e_p50_ms > 0.0 && lat_o <= 1.0));
        }
        const bool frontend_ok =
            !(r.has_manual && r.has_onnx) ||
            (r.tier != "real") ||
            (onnx_over_manual >= 0.75 && onnx_over_manual <= 1.33);
        const bool tier_ok = tp_ok_m && tp_ok_o && lat_ok_m && lat_ok_o && frontend_ok;
        v3_ok = v3_ok && tier_ok;
        std::printf("[BENCH-V3-VERDICT] graph=%s tier=%s "
                    "v3manual_tp_over_v1=%.3f v3onnx_tp_over_v1=%.3f "
                    "v3manual_lat_over_v1=%.3f v3onnx_lat_over_v1=%.3f "
                    "onnx_tp_over_manual=%.3f %s\n",
                    r.graph.c_str(), r.tier.c_str(), tp_m, tp_o, lat_m, lat_o,
                    onnx_over_manual, tier_ok ? "PASS" : "FAIL");
    }
    if (!v3_any) {
        std::printf("[BENCH-V3-VERDICT] 未运行（无 V3 前端资产，或 --tiers 不含 "
                    "real/latency）\n");
    }
    const bool v3_effective_ok = skip_perf || v3_ok;
    return (tp_effective_ok && lat_effective_ok && parity_ok && v3_effective_ok) ? 0 : 2;
}

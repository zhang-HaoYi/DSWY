// t10_gpu_probe.cpp - T10.0 探针（只加探针代码与数据，不改生产代码）
//
// 方案：docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md §6 T10.0 / §7 探针清单。
// 目的：为 T10.1 阈值定稿取数据，不参与 ctest、不进默认构建（CMake 目标 EXCLUDE_FROM_ALL）。
//
// 产出（stdout + build/t10_probe_logs/t10_gpu_probe.log 双写）：
//   1) 设备矩阵：注册后端 / select_backend(auto) / create_with_fallback(dx12) 实际后端 /
//      compute_context backend+available / device_info / fp16 native+DXC / debug layer /
//      VRAM 预算与当前 / DX12 真实 adapter + feature level + compute queue + wave 能力
//      （feature level / adapter / compute queue 当前无通用 RHI API ⇒ 探针直调 DXGI/D3D12，
//        只读查询，不改生产头；取不到就如实标「无 API」）
//   2) 13 个 V3 注册表算子键 × 多 shape × {fp32, fp16-A(, fp16-B)} 的 GPU vs CPU
//      max_abs / max_ulp / diff 表；无 GPU 实现 / 不可测的键显式标注原因
//   3) inflight 缓存：同一算子在“前层 GPU 输出”两条帧上连跑两次，断言第一次输出仍正确、
//      缓存已指向第二次（确定性结论）
//   4) CPU 重复运行位级一致（同输入连跑两次 memcmp==0）——回归基线
//   5) 显存：单帧/两帧 query_vram 前后差 + buffer_pool stats_summary + 几何推算对照
//   6) 阈值建议表（只给建议，不擅自定稿）
//
// 13 个注册表键（src/AI/neural_network/v3/compile/lower.cpp:150-251 注册）：
//   conv2d, batch_norm, silu, max_pool2d, upsample, concat, c2f, sppf, detect_head,
//   conv_bn_silu, dense, activation, dfl_anchor
// 其中：
//   - concat / detect_head 只有 forward_multi_device（无 forward_device）⇒ 按输入数分流；
//   - dfl_anchor 编译期常量折叠（lower.cpp:228-236 无算子）⇒ 标「编译期折叠，无需执行」；
//   - conv_bn_silu 有 fp16 存储核（路线 A，无 native 源）⇒ 与其它键同口径实跑 fp16-A 档。
//
// 退出码：0 = 数据齐；2 = 硬失败（CPU 重复非位级 / 参考失败）；77 = 无 GPU/DX12（跳过）。
//
// 说明（回退档位）：本探针只做「算子级 GPU vs CPU」，不涉及 V3 执行器回退（T10.3）。
// 算子级 GPU 失败时各算子的 CPU 回退分支会被如实记为 CPU-FALLBACK 行。

#include "AI/neural_network/compute/compute_context.h"
#include "AI/neural_network/gpu/compute_io.h"
#include "AI/neural_network/gpu/gpu_operator.h"
#include "AI/neural_network/operators/batch_norm_operator.h"
#include "AI/neural_network/operators/composite_operator.h"
#include "AI/neural_network/registry/builtin_registry.h"
#include "AI/neural_network/v3/compile/compile.h"
#include "AI/neural_network/v3/compile/lower.h"
#include "AI/neural_network/v3/ir/ir.h"
#include "AI/neural_network/v3/registry/registry.h"
#include "AI/neural_network/v3/run/interpreter.h"

#include "rhi/backend_registry.h"
#include "rhi/buffer_pool.h"
#include "rhi/context.h"
#include "rhi/force_register_all.h"
#include "rhi/fp16_env.h"

#include "../t10_parity_keys.h"        // 13 键清单（与 test_gpu_parity_ops 共享同一份）
#include "../test_op_parity_common.h"  // compare_outputs / ulp_diff / ensure_pool

#if defined(_WIN32) && defined(MYLIB_RHI_HAS_DX12)
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
// 只读诊断用：取 ID3D12Device 做 feature level / adapter / 队列 / wave 能力查询。
// 不修改任何生产头；RHI 目前没有通用能力 API（T10.2 才补），探针直调 D3D12/DXGI。
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_device.h"
#define T10_PROBE_DX12_DETAIL 1
#endif

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <vector>

using namespace AI::neural_network;
using namespace AI::neural_network::v3;  // Ir / Node / Value / Params / ParamValue
namespace v3c = AI::neural_network::v3::compile;
namespace v3r = AI::neural_network::v3::registry;
namespace v3run = AI::neural_network::v3::run;

namespace {

// ────────────────────────────────────────────────────────────────────────────
// 双写日志（stdout + build/ 落盘；相对路径纯 ASCII，规避中文工作区路径窄字符 API）
// ────────────────────────────────────────────────────────────────────────────
constexpr const char* kLogDir = "build/t10_probe_logs";
constexpr const char* kLogPath = "build/t10_probe_logs/t10_gpu_probe.log";
std::ofstream g_log;
bool g_log_ok = false;
bool g_silent = false;  // 子进程内静默“完整设备矩阵”，只打一行摘要

void say(const std::string& s) {
    if (g_silent) return;
    std::printf("%s\n", s.c_str());
    // 子进程被崩溃终止时，stdout 必须是行级已落盘的（父进程靠它保住已完成单元的 [ROW]）
    std::fflush(stdout);
    if (g_log_ok) {
        g_log << s << "\n";
        g_log.flush();
    }
}

void sayf(const char* fmt, ...) {
    char buf[8192];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    say(buf);
}

int g_hard_failures = 0;

const char* bname(rhi::backend_type t) {
    switch (t) {
        case rhi::backend_type::opengl:    return "opengl";
        case rhi::backend_type::vulkan:    return "vulkan";
        case rhi::backend_type::directx12: return "directx12";
        case rhi::backend_type::metal:     return "metal";
        case rhi::backend_type::webui:     return "webui";
        default:                           return "none";
    }
}

std::string shape_str(const std::vector<std::size_t>& s) {
    std::string out = "(";
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i) out += ",";
        out += std::to_string(s[i]);
    }
    out += ")";
    return out;
}

std::string shape_str_multi(const std::vector<Tensor>& ts) {
    std::string out;
    for (std::size_t i = 0; i < ts.size(); ++i) {
        if (i) out += "+";
        out += shape_str(ts[i].shape());
    }
    return out;
}

// 确定性输入（LCG，与 T9 对拍同口径：±1）
Tensor make_input(const std::vector<std::size_t>& shape, std::uint32_t seed) {
    std::size_t n = 1;
    for (std::size_t d : shape) n *= d;
    std::vector<float> data(n);
    std::uint32_t s = seed * 2654435761u + 7u;
    for (std::size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        data[i] = (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f) * 2.0f;
    }
    return Tensor(shape, data);
}

// ────────────────────────────────────────────────────────────────────────────
// 设备矩阵
// ────────────────────────────────────────────────────────────────────────────
struct DeviceMatrix {
    int registered_count = 0;
    std::vector<rhi::backend_type> registered;
    rhi::backend_type auto_pick = rhi::backend_type::none;
    bool fallback_ok = false;
    rhi::backend_type fallback_actual = rhi::backend_type::none;
    bool ctx_available = false;
    rhi::backend_type ctx_backend = rhi::backend_type::none;
    rhi::device_info info;
    bool fp16_cache_probed = false;
    bool fp16_native_cache = false;
    bool fp16_native_lazy = false;
    int fp16_cache_raw = -1;
    bool dxc_build = false;
    bool vram_ok = false;
    std::size_t vram_total = 0;
    std::size_t vram_used = 0;
    // DX12 真实查询（无通用 API，探针直调）
    bool dx12_detail = false;
    std::string adapter_name;
    std::size_t adapter_vram = 0;
    std::string feature_level;
    bool compute_queue = false;
    bool uma = false;
    bool wave_ops = false;
    std::uint32_t wave_lane_max = 0;
    int resource_binding_tier = -1;
    std::string debug_layer;
};

#if defined(T10_PROBE_DX12_DETAIL)
const char* fl_name(D3D_FEATURE_LEVEL fl) {
    switch (fl) {
        case D3D_FEATURE_LEVEL_12_2: return "12_2";
        case D3D_FEATURE_LEVEL_12_1: return "12_1";
        case D3D_FEATURE_LEVEL_12_0: return "12_0";
        case D3D_FEATURE_LEVEL_11_1: return "11_1";
        case D3D_FEATURE_LEVEL_11_0: return "11_0";
        case D3D_FEATURE_LEVEL_10_1: return "10_1";
        case D3D_FEATURE_LEVEL_10_0: return "10_0";
        default:                     return "unknown";
    }
}

void collect_dx12_detail(DeviceMatrix& m, AI::neural_network::compute::compute_context& ctx) {
    auto* dev = dynamic_cast<rhi::directx12::dx12_device*>(ctx.device().get());
    if (!dev) {
        m.adapter_name = "无 API（compute_context 设备不是 dx12_device）";
        return;
    }
    ID3D12Device* d3d = dev->get_d3d12_device();
    if (!d3d) {
        m.adapter_name = "无 API（dx12_device 未持 ID3D12Device）";
        return;
    }
    m.dx12_detail = true;

    // feature level：显式给候选数组（pFeatureLevelsRequested=nullptr 在部分运行库
    // 返回 E_INVALIDARG，实测本机就是失败 ⇒ 改显式数组，取回填的 MaxSupportedFeatureLevel）
    static const D3D_FEATURE_LEVEL kLevels[] = {
        D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0};
    D3D12_FEATURE_DATA_FEATURE_LEVELS fls = {};
    fls.NumFeatureLevels = static_cast<UINT>(sizeof(kLevels) / sizeof(kLevels[0]));
    fls.pFeatureLevelsRequested = kLevels;
    const HRESULT hr_fl =
        d3d->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS, &fls, sizeof(fls));
    if (SUCCEEDED(hr_fl)) {
        m.feature_level = fl_name(fls.MaxSupportedFeatureLevel);
    } else {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "无 API（CheckFeatureSupport hr=0x%08X）",
                      static_cast<unsigned>(hr_fl));
        m.feature_level = buf;
    }

    // adapter 真实名 + 专用显存（DXGI）。
    // D3D12 的 ID3D12Device **不**实现 D3D11 时代的 IDXGIDevice（实测 E_NOINTERFACE
    // 0x2147500034）⇒ 用 GetAdapterLuid() + DXGI 枚举按 LUID 匹配（D3D12 官方路径）。
    std::string dxgi_step = "ok";
    const LUID luid = d3d->GetAdapterLuid();
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        dxgi_step = "CreateDXGIFactory1 hr=0x" + std::to_string((unsigned)hr);
    } else {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND;
             ++i) {
            DXGI_ADAPTER_DESC1 desc = {};
            if (FAILED(adapter->GetDesc1(&desc))) continue;
            if (desc.AdapterLuid.LowPart != luid.LowPart ||
                desc.AdapterLuid.HighPart != luid.HighPart) {
                continue;
            }
            const std::wstring wname(desc.Description);
            std::string name;
            name.reserve(wname.size());
            for (wchar_t wc : wname) {
                name.push_back(wc < 128 ? static_cast<char>(wc) : '?');
            }
            m.adapter_name = name;
            m.adapter_vram = static_cast<std::size_t>(desc.DedicatedVideoMemory);
            break;
        }
        if (m.adapter_name.empty()) {
            char buf[128];
            std::snprintf(buf, sizeof(buf),
                          "无 API（DXGI 未匹配 LUID 0x%08X:0x%08X）",
                          static_cast<unsigned>(luid.HighPart),
                          static_cast<unsigned>(luid.LowPart));
            dxgi_step = buf;
        }
    }
    if (m.adapter_name.empty()) m.adapter_name = "无 API（DXGI: " + dxgi_step + "）";

    // 架构（UMA 标记）
    D3D12_FEATURE_DATA_ARCHITECTURE arch = {};
    if (SUCCEEDED(d3d->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch,
                                           sizeof(arch)))) {
        m.uma = arch.UMA != 0;
    }

    // D3D12 OPTIONS / OPTIONS1：资源绑定层 + wave 能力
    D3D12_FEATURE_DATA_D3D12_OPTIONS opts = {};
    if (SUCCEEDED(d3d->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &opts,
                                           sizeof(opts)))) {
        m.resource_binding_tier = static_cast<int>(opts.ResourceBindingTier);
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 opts1 = {};
    if (SUCCEEDED(d3d->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &opts1,
                                           sizeof(opts1)))) {
        m.wave_ops = opts1.WaveOps != 0;
        m.wave_lane_max = opts1.WaveLaneCountMax;
    }

    // compute queue：DX12 上下文独立建 COMPUTE 队列（dx12_context.h:983）
    if (auto* c12 = dev->get_context()) {
        m.compute_queue = c12->get_compute_command_queue() != nullptr;
    }
}
#endif  // T10_PROBE_DX12_DETAIL

DeviceMatrix collect_device_matrix() {
    DeviceMatrix m;
    say("[UNIT] matrix：设备矩阵");
    sayf("[DEV] force_register_all -> %d", rhi::force_register_all());
    m.registered = rhi::backend_registry::instance().get_registered_types();
    m.registered_count = static_cast<int>(m.registered.size());
    std::string reg_line;
    for (std::size_t i = 0; i < m.registered.size(); ++i) {
        if (i) reg_line += ", ";
        reg_line += bname(m.registered[i]);
    }
    sayf("[DEV] registered_types=%d [%s]", m.registered_count, reg_line.c_str());
    sayf("[DEV] registered(probe): dx12=%d vk=%d gl=%d",
         rhi::backend_registry::instance().is_backend_registered(
             rhi::backend_type::directx12) ? 1 : 0,
         rhi::backend_registry::instance().is_backend_registered(
             rhi::backend_type::vulkan) ? 1 : 0,
         rhi::backend_registry::instance().is_backend_registered(
             rhi::backend_type::opengl) ? 1 : 0);

    m.auto_pick = rhi::context_factory::select_backend(rhi::backend_type::none);
    sayf("[DEV] select_backend(auto=none) -> %s（仅查注册表，不试 initialize）",
         bname(m.auto_pick));
    if (m.auto_pick == rhi::backend_type::vulkan) {
        say("[DEV] 注意：auto 选中 vk（G4：VK compute 占位未实现，AI compute 不得选中 vk）");
    }
    sayf("[DEV] select_backend(preferred=directx12) -> %s",
         bname(rhi::context_factory::select_backend(rhi::backend_type::directx12)));

    // create_with_fallback(dx12) 的“实际后端”：临时建一次上下文后立即 shutdown
    try {
        auto tmp = rhi::context_factory::create_with_fallback(rhi::backend_type::directx12);
        if (tmp) {
            m.fallback_ok = true;
            m.fallback_actual = tmp->get_backend_type();
            tmp->shutdown();
        }
    } catch (const std::exception& e) {
        sayf("[DEV] create_with_fallback(directx12) 抛异常: %s", e.what());
    } catch (...) {
        say("[DEV] create_with_fallback(directx12) 抛未知异常");
    }
    sayf("[DEV] create_with_fallback(directx12) -> %s",
         m.fallback_ok ? bname(m.fallback_actual) : "nullptr（全部候选失败）");

    // 计算上下文：显式优先 DX12（失败按 RHI 语义回退 GL）；不选中 vk
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    const bool init_ok = ctx.initialize(rhi::backend_type::directx12);
    m.ctx_available = init_ok && ctx.available();
    m.ctx_backend = init_ok ? ctx.backend() : rhi::backend_type::none;
    sayf("[DEV] compute_context.initialize(directx12) -> ok=%d available=%d backend=%s",
         init_ok ? 1 : 0, m.ctx_available ? 1 : 0, bname(m.ctx_backend));
    if (!m.ctx_available) {
        sayf("[DEV] last_error=%s", ctx.last_error().c_str());
        return m;
    }

    try {
        m.info = ctx.device()->get_device_info();
    } catch (...) {
        say("[DEV] get_device_info 抛异常，按空值记录");
    }
    sayf("[DEV] device_info.name=\"%s\" max_work_group_size=%u "
         "max_work_group_count=[%u,%u,%u] max_storage_buffer_size=%zu "
         "dedicated_video_memory=%zu dedicated_system_memory=%zu",
         m.info.device_name.c_str(), m.info.max_compute_work_group_size,
         m.info.max_compute_work_group_count[0], m.info.max_compute_work_group_count[1],
         m.info.max_compute_work_group_count[2],
         static_cast<std::size_t>(m.info.max_storage_buffer_size),
         static_cast<std::size_t>(m.info.dedicated_video_memory),
         static_cast<std::size_t>(m.info.dedicated_system_memory));
    sayf("[DEV] device_info 口径注：dx12 get_device_info 的 device_name 是占位 "
         "\"DirectX 12 Device\"（dx12_device.h:390），无真实 adapter 名");

    // fp16 native（DXC cs_6_2）
#if defined(MYLIB_RHI_FP16_HAS_DXC)
    m.dxc_build = true;
#endif
    m.fp16_cache_raw = rhi::g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed);
    m.fp16_cache_probed = m.fp16_cache_raw >= 0;
    m.fp16_native_cache = rhi::dx12_native_fp16_available();
    m.fp16_native_lazy = rhi::dx12_native_fp16_available_lazily();
    m.fp16_cache_raw = rhi::g_dx12_native_fp16_avail_cache.load(std::memory_order_relaxed);
    sayf("[DEV] fp16 native(DXC): build_has_dxc=%d override=%d cache_raw=%d "
         "cache_query=%d lazy_probe=%d",
         m.dxc_build ? 1 : 0,
         rhi::g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed),
         m.fp16_cache_raw, m.fp16_native_cache ? 1 : 0, m.fp16_native_lazy ? 1 : 0);
    sayf("[DEV] fp16 A 轨(_fp16)=fp32 算 + fp16 存（precision_scope(true) 包 GPU 调用）；"
         "B 轨(_fp16_native)=DXC cs_6_2，全仓仅 conv2d/dense 有 native 源");

    // debug layer
    try {
        const auto st = rhi::directx12::probe_dx12_debug_layer();
        sayf("[DEV] dx12 debug layer: interface=%d interface1=%d device_probed=%d "
             "info_queue=%d => %s",
             st.interface_present ? 1 : 0, st.interface1_present ? 1 : 0,
             st.device_probed ? 1 : 0, st.device_info_queue ? 1 : 0, st.label());
        m.debug_layer = st.label();
    } catch (...) {
        m.debug_layer = "探测异常";
        say("[DEV] dx12 debug layer 探测异常");
    }

    // VRAM
    AI::neural_network::compute::compute_context::vram_info vi;
    m.vram_ok = ctx.query_vram(vi);
    m.vram_total = vi.total_bytes;
    m.vram_used = vi.used_bytes;
    if (m.vram_ok) {
        sayf("[DEV] query_vram: total=%zu B (%.1f MB) used=%zu B (%.1f MB) usage_pct=%d",
             m.vram_total, static_cast<double>(m.vram_total) / 1048576.0,
             m.vram_used, static_cast<double>(m.vram_used) / 1048576.0, vi.usage_pct);
    } else {
        say("[DEV] query_vram: 不可用（后端不支持或查询失败）");
    }
    if (auto pool = ctx.buffer_pool()) {
        sayf("[DEV] buffer_pool.stats_summary: %s", pool->stats_summary().c_str());
    } else {
        say("[DEV] buffer_pool: 未接入");
    }

#if defined(T10_PROBE_DX12_DETAIL)
    collect_dx12_detail(m, ctx);
    if (m.dx12_detail) {
        sayf("[DEV] DX12 直查（无通用 RHI API，探针直调 D3D12/DXGI）: adapter=\"%s\" "
             "dedicated_video_memory=%zu B (%.1f MB)",
             m.adapter_name.c_str(), m.adapter_vram,
             static_cast<double>(m.adapter_vram) / 1048576.0);
        sayf("[DEV] feature_level=%s UMA=%d resource_binding_tier=%d wave_ops=%d "
             "wave_lane_max=%u compute_queue=%d",
             m.feature_level.c_str(), m.uma ? 1 : 0, m.resource_binding_tier,
             m.wave_ops ? 1 : 0, m.wave_lane_max, m.compute_queue ? 1 : 0);
    } else {
        sayf("[DEV] DX12 直查不可用: %s", m.adapter_name.c_str());
    }
#else
    say("[DEV] DX12 直查：本构建未包含 DX12 后端（无 API）");
#endif
    return m;
}

// ────────────────────────────────────────────────────────────────────────────
// 13 键的单节点 IR 构造（每键多个 shape 档）
// ────────────────────────────────────────────────────────────────────────────
ParamValue I(std::int64_t v) { return v; }
ParamValue D(double v) { return v; }
ParamValue B(bool v) { return v; }
ParamValue S(const char* v) { return std::string(v); }
ParamValue IL(std::initializer_list<std::int64_t> v) {
    return std::vector<std::int64_t>(v);
}
ParamValue FL(std::initializer_list<double> v) { return std::vector<double>(v); }

Value make_value(const std::string& name, const std::string& producer, ValueKind kind) {
    Value v;
    v.name = name;
    v.kind = kind;
    v.dtype = DType::f32;
    v.layout = Layout::nchw;
    v.producer = producer;
    return v;
}

void add_node(Ir& ir, const std::string& name, const std::string& op,
              std::map<std::string, std::string> inputs, const std::string& out,
              Params params) {
    Node n;
    n.name = name;
    n.op_key = op;
    n.version = 1;
    n.inputs = std::move(inputs);
    n.outputs = {{"output_00", out}};
    n.params = std::move(params);
    ir.nodes.push_back(std::move(n));
    ir.values.push_back(make_value(out, name, ValueKind::activation));
}

struct KeyDef {
    const char* key;
    int tiers;          // 可执行的 shape 档数
    const char* note;   // 口径注（fp16/折叠等）
};

// 探针本地元数据（tiers/note）。**键名不在这里重复写**：键清单来自共享头文件
// ../t10_parity_keys.h（与 test_gpu_parity_ops.cpp 同一份），本表只按键名挂元数据。
// 两侧绑定在运行期核对：父进程模式打印 [KEYS] bind=header keys=.. local_meta=..
// meta_not_in_header=.. header_without_meta=.. => SAME，任一不符即硬失败。
struct KeyMeta {
    const char* key;
    int tiers;
    const char* note;
};
const KeyMeta kKeyMeta[] = {
    {"activation", 3, ""},
    {"batch_norm", 3, ""},
    {"c2f", 2, ""},
    {"concat", 3, "多输入：只有 forward_multi_device"},
    {"conv2d", 4, "B 轨 native fp16 专用"},
    {"conv_bn_silu", 3, "fp16 存储核（路线 A，无 native 源）⇒ fp16-A 实跑"},
    {"dense", 2, "B 轨 native fp16 专用"},
    {"detect_head", 2, "多输入：只有 forward_multi_device"},
    {"dfl_anchor", 0, "编译期常量折叠，无需执行"},
    {"max_pool2d", 3, ""},
    {"silu", 3, ""},
    {"sppf", 2, ""},
    {"upsample", 3, ""},
};

// 键名存储（KeyDef.key 指向这里，生命周期 = 整个 TU；避免指向临时 vector 的元素）。
const std::vector<std::string> g_probe_key_names = t10_parity::probe_key_vector();

std::vector<KeyDef> make_key_defs() {
    std::vector<KeyDef> out;
    out.reserve(g_probe_key_names.size());
    for (const std::string& key : g_probe_key_names) {
        int tiers = 0;
        const char* note = "（本地元数据缺该键）";
        for (const KeyMeta& m : kKeyMeta) {
            if (key == m.key) {
                tiers = m.tiers;
                note = m.note;
                break;
            }
        }
        out.push_back(KeyDef{key.c_str(), tiers, note});
    }
    return out;
}

// 顺序 = 共享头文件的键顺序（= 注册表键升序）；13 键与 ops 侧 kExpected 同源。
const std::vector<KeyDef> kKeys = make_key_defs();

// 每键每档 → 输入形状 + 参数。tier 的语义见本函数各分支注释（160/320/640 档）。
bool build_case(const std::string& key, int tier, Ir& ir, std::vector<Tensor>& inputs,
                std::string& shape_label) {
    const std::uint32_t seed = static_cast<std::uint32_t>(key.size() * 31 + tier + 1);
    if (key == "conv2d" || key == "conv_bn_silu") {
        if (tier == 3) {
            // 通道变化档：1×1 卷积 16→16
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                     {{"in_channels", I(16)}, {"out_channels", I(16)},
                      {"kernel_size", I(1)}, {"stride", I(1)}, {"padding", I(0)}});
            inputs = {make_input({1, 16, 160, 160}, seed)};
        } else {
            const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                     {{"in_channels", I(3)}, {"out_channels", I(8)},
                      {"kernel_size", I(3)}, {"stride", I(2)}, {"padding", I(1)}});
            inputs = {make_input({1, 3, hw, hw}, seed)};
        }
    } else if (key == "batch_norm") {
        const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "batch_norm", {{"input_00", "x"}}, "y",
                 {{"num_features", I(8)}});
        inputs = {make_input({1, 8, hw, hw}, seed)};
    } else if (key == "silu" || key == "activation" || key == "max_pool2d") {
        if (tier == 2) {
            // 与 conv 同口径的 1×3×640×640 档（覆盖“office 输入尺度”）
            ir.values.push_back(make_value("x", "", ValueKind::input));
            if (key == "max_pool2d") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                         {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
            } else if (key == "activation") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {{"type", S("relu")}});
            } else {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {});
            }
            inputs = {make_input({1, 3, 640, 640}, seed)};
        } else {
            const std::size_t hw = (tier == 0) ? 160 : 320;
            ir.values.push_back(make_value("x", "", ValueKind::input));
            if (key == "max_pool2d") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                         {{"kernel_size", I(2)}, {"stride", I(2)}, {"padding", I(0)}});
            } else if (key == "activation") {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {{"type", S("relu")}});
            } else {
                add_node(ir, "n", key, {{"input_00", "x"}}, "y", {});
            }
            inputs = {make_input({1, 8, hw, hw}, seed)};
        }
    } else if (key == "upsample") {
        const std::size_t hw = (tier == 0) ? 80 : (tier == 1 ? 160 : 320);
        const std::size_t ch = (tier == 2) ? 3 : 8;
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", key, {{"input_00", "x"}}, "y",
                 {{"mode", S("nearest")}, {"scale_factor", I(2)}});
        inputs = {make_input({1, ch, hw, hw}, seed)};
    } else if (key == "concat") {
        const std::size_t hw = (tier == 0) ? 160 : (tier == 1 ? 320 : 640);
        ir.values.push_back(make_value("in_a", "", ValueKind::input));
        ir.values.push_back(make_value("in_b", "", ValueKind::input));
        add_node(ir, "n", "concat", {{"input_00", "in_a"}, {"input_01", "in_b"}}, "y",
                 {{"dim", I(1)}});
        inputs = {make_input({1, 4, hw, hw}, seed), make_input({1, 4, hw, hw}, seed + 101)};
    } else if (key == "c2f") {
        const std::size_t hw = (tier == 0) ? 160 : 320;
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "c2f", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)}, {"n", I(1)},
                  {"shortcut", B(true)}});
        inputs = {make_input({1, 8, hw, hw}, seed)};
    } else if (key == "sppf") {
        const std::size_t hw = (tier == 0) ? 160 : 320;
        ir.values.push_back(make_value("x", "", ValueKind::input));
        add_node(ir, "n", "sppf", {{"input_00", "x"}}, "y",
                 {{"in_channels", I(8)}, {"out_channels", I(8)}, {"kernel_size", I(5)},
                  {"mid_channels", I(4)}});
        inputs = {make_input({1, 8, hw, hw}, seed)};
    } else if (key == "detect_head") {
        // tier0 = 160 输入尺度（20/10/5），tier1 = 640 输入尺度（80/40/20）
        const std::size_t h0 = (tier == 0) ? 20 : 80;
        ir.values.push_back(make_value("in0", "", ValueKind::input));
        ir.values.push_back(make_value("in1", "", ValueKind::input));
        ir.values.push_back(make_value("in2", "", ValueKind::input));
        add_node(ir, "n", "detect_head",
                 {{"input_00", "in0"}, {"input_01", "in1"}, {"input_02", "in2"}}, "y",
                 {{"in_channels_list", IL({8, 16, 32})},
                  {"num_classes", I(4)},
                  {"reg_max", I(16)},
                  {"branch_depth", I(1)},
                  {"strides", IL({8, 16, 32})}});
        inputs = {make_input({1, 8, h0, h0}, seed),
                  make_input({1, 16, h0 / 2, h0 / 2}, seed + 11),
                  make_input({1, 32, h0 / 4, h0 / 4}, seed + 22)};
    } else if (key == "dense") {
        if (tier == 0) {
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", "dense", {{"input_00", "x"}}, "y",
                     {{"in_features", I(64)}, {"out_features", I(128)}});
            inputs = {make_input({1, 64}, seed)};
        } else {
            ir.values.push_back(make_value("x", "", ValueKind::input));
            add_node(ir, "n", "dense", {{"input_00", "x"}}, "y",
                     {{"in_features", I(256)}, {"out_features", I(512)}});
            inputs = {make_input({4, 256}, seed)};
        }
    } else {
        return false;
    }
    ir.outputs = {"y"};
    ir.rebuild_connectivity();
    shape_label = shape_str_multi(inputs);
    return true;
}

// dfl_anchor：只验证编译期折叠（无算子实例可执行）
bool build_dfl_case(Ir& ir, std::vector<Tensor>& inputs) {
    ir.values.push_back(make_value("x", "", ValueKind::input));
    add_node(ir, "n_silu", "silu", {{"input_00", "x"}}, "v_s", {});
    {
        Node a;
        a.name = "n_anchor";
        a.op_key = "dfl_anchor";
        a.version = 1;
        a.outputs = {{"output_00", "v_a"}};
        a.params = {{"values", FL({0.125, 0.25, 0.375, 0.5})}};
        ir.nodes.push_back(std::move(a));
        ir.values.push_back(make_value("v_a", "n_anchor", ValueKind::constant));
    }
    add_node(ir, "n_cat", "concat",
             {{"input_00", "v_s"}, {"input_01", "v_a"}}, "y", {{"dim", I(1)}});
    ir.outputs = {"y"};
    inputs = {make_input({1, 4, 4, 4}, 16)};
    ir.rebuild_connectivity();
    return true;
}

// ────────────────────────────────────────────────────────────────────────────
// 权重：确定性填充（同 T9 对拍口径）；CPU/GPU 两条路径消费同一份算子实例
// ────────────────────────────────────────────────────────────────────────────
void collect_bns(OperatorBase* op, std::vector<operators::BatchNormOperator*>& out) {
    if (!op) return;
    if (auto* bn = dynamic_cast<operators::BatchNormOperator*>(op)) {
        out.push_back(bn);
        return;
    }
    if (auto* comp = dynamic_cast<operators::CompositeOperator*>(op)) {
        for (auto& sub : comp->sub_operators()) collect_bns(sub.get(), out);
    }
}

void fill_weights(OperatorBase* op, std::uint32_t seed) {
    if (!op) return;
    auto& params = op->parameters();
    for (std::size_t pi = 0; pi < params.size(); ++pi) {
        Parameter* p = params[pi];
        if (!p) continue;
        Tensor& t = p->value();
        float* d = t.data();
        for (std::size_t i = 0; i < t.size(); ++i) {
            const std::int64_t k = static_cast<std::int64_t>(i) +
                                   13 * static_cast<std::int64_t>(pi) +
                                   7 * static_cast<std::int64_t>(seed);
            d[i] = (static_cast<float>(k % 197) - 98.0f) / 400.0f;  // ±0.245
        }
        p->touch();
    }
    std::vector<operators::BatchNormOperator*> bns;
    collect_bns(op, bns);
    for (std::size_t bi = 0; bi < bns.size(); ++bi) {
        const std::size_t C = bns[bi]->running_mean().size();
        core::aligned_vector<float> mean(C), var(C);
        for (std::size_t c = 0; c < C; ++c) {
            mean[c] = 0.05f * static_cast<float>((c + 1) % 5) - 0.10f;
            var[c] = 0.45f + 0.10f * static_cast<float>((c + bi) % 7);
        }
        (void)bns[bi]->set_running(mean, var);
    }
}

void fill_plan_weights(ExecPlan& plan, std::uint32_t seed) {
    for (std::size_t i = 0; i < plan.operators.size(); ++i) {
        fill_weights(plan.operators[i].get(), seed + static_cast<std::uint32_t>(i));
    }
}

// ────────────────────────────────────────────────────────────────────────────
// GPU 前向（模拟“前层 GPU 输出”：输入先上传，多输入算子因此才会走 GPU 路径）
// ────────────────────────────────────────────────────────────────────────────
bool upload_tensor(const Tensor& t, gpu::GpuTensor& out) {
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!ctx.allocate_gpu_tensor(out, t.size(), LayoutKind::image, ctx.active_dtype())) {
        return false;
    }
    out.set_host(t.values(), LayoutKind::image);
    if (t.ndim() > 0) {
        std::vector<std::size_t> shape(t.shape().begin(), t.shape().end());
        out.set_shape(shape);
    }
    return ctx.upload_to_gpu(out);
}

struct GpuRun {
    bool dispatch_ok = false;
    bool gpu_result = false;   // 结果在 GPU（未回退）
    bool compared = false;
    std::string err;
    op_parity::CompareResult cmp;
    std::vector<float> data;   // 下载后的输出（恒 fp32；fp16 存储已 unpack）
};

GpuRun run_gpu_forward(ExecPlan& plan, const std::vector<Tensor>& inputs,
                       const std::string& tag) {
    GpuRun r;
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    // 崩溃定位：本行已 printf+fflush，若随后子进程被 fail-fast 终止，父进程日志里
    // 就停在 [GPU] <tag> start（= op->forward_device 内部），而不是停在上一行 [CPUREP]。
    sayf("[GPU] %-32s start inputs=%zu", tag.c_str(), inputs.size());
    if (plan.operators.empty()) {
        r.err = "plan.operators 为空";
        sayf("[GPU] %-32s fail: %s", tag.c_str(), r.err.c_str());
        return r;
    }
    OperatorBase* op = plan.operators[0].get();
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op);
    if (!gop) {
        r.err = "算子不是 GpuOperator（无 set_compute_device / GPU 入口）";
        sayf("[GPU] %-32s fail: %s", tag.c_str(), r.err.c_str());
        return r;
    }
    gop->set_compute_device(AI::neural_network::compute::compute_device::RHI);

    std::vector<gpu::GpuTensor> gts(inputs.size());
    std::vector<gpu::ComputeInput> cis(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!upload_tensor(inputs[i], gts[i])) {
            r.err = "输入上传 GPU 失败";
            sayf("[GPU] %-32s fail: %s", tag.c_str(), r.err.c_str());
            return r;
        }
        cis[i].device = AI::neural_network::compute::compute_device::RHI;
        cis[i].layout = LayoutKind::image;
        cis[i].cpu = inputs[i];          // 同时带 CPU 镜像 ⇒ 算子失败时可回退（链上真实形态）
        cis[i].gpu = gts[i].share_buffer();
    }

    // 用 try/catch 包住 GPU 前向：RHI 在部分失败路径会抛 rhi_error（非 result 语义），
    // 未捕获异常会经 std::terminate 变成进程级 0xC0000409 ⇒ 探针要能区分
    // 「算子抛异常」与「进程 fail-fast 中止」两种不可测原因。
    bool threw = false;
    mylib::result<gpu::ComputeOutput> out = [&]() -> mylib::result<gpu::ComputeOutput> {
        try {
            return (inputs.size() == 1) ? op->forward_device(cis[0])
                                        : op->forward_multi_device(cis);
        } catch (const std::exception& e) {
            threw = true;
            r.err = std::string("GPU 前向抛异常: ") + e.what();
        } catch (...) {
            threw = true;
            r.err = "GPU 前向抛未知异常（非 std::exception）";
        }
        return mylib::result<gpu::ComputeOutput>::failure(mylib::error_code::internal_error,
                                                          r.err);
    }();
    if (threw) {
        sayf("[GPU] %-32s THREW: %s", tag.c_str(), r.err.c_str());
        return r;
    }
    if (!out.ok()) {
        r.err = out.message();
        sayf("[GPU] %-32s dispatch-fail: %s", tag.c_str(), r.err.c_str());
        return r;
    }
    r.dispatch_ok = true;
    gpu::ComputeOutput& co = out.value();
    if (co.has_gpu()) {
        r.gpu_result = true;
        if (!ctx.download_from_gpu(co.gpu)) {
            r.err = "download_from_gpu 失败: " + ctx.last_error();
            sayf("[GPU] %-32s download-fail: %s", tag.c_str(), r.err.c_str());
            return r;
        }
        r.data = co.gpu.host_data();
    } else if (co.has_cpu()) {
        r.data.assign(co.cpu.data(), co.cpu.data() + co.cpu.size());
    } else {
        r.err = "输出既无 GPU 也无 CPU 数据";
        sayf("[GPU] %-32s fail: %s", tag.c_str(), r.err.c_str());
        return r;
    }
    sayf("[GPU] %-32s ok gpu_result=%d n=%zu", tag.c_str(), r.gpu_result ? 1 : 0,
         r.data.size());
    return r;
}

// ────────────────────────────────────────────────────────────────────────────
// 采集表
// ────────────────────────────────────────────────────────────────────────────
// 附加数值分布：ULP 只在「良态」元素上有意义（近零元素跨 0 时指数差可达 2^24 级，
// fp32 实测全体 max_ulp 6e6 全部来自近零元素）。因此按 CPU 参考的绝对值分档统计。
struct QualityExtra {
    std::uint32_t ulp_y1e3 = 0;  // |ref| >= 1e-3
    std::uint32_t ulp_y5e2 = 0;  // |ref| >= 5e-2（良态主口径）
    std::uint32_t ulp_y5e1 = 0;  // |ref| >= 5e-1（强信号）
    double max_rel = 0.0;        // max |a-b|/|b|（仅 |ref| >= 1e-3）
    std::size_t elems_ge_1e3 = 0;
};

QualityExtra quality_extra(const std::vector<float>& got, const Tensor& ref) {
    QualityExtra q;
    if (got.size() != ref.size()) return q;
    for (std::size_t i = 0; i < got.size(); ++i) {
        const float rv = ref.data()[i];
        const float av = got[i];
        const double abs_r = std::fabs(static_cast<double>(rv));
        if (abs_r < 1e-3) continue;
        ++q.elems_ge_1e3;
        const std::uint32_t u = op_parity::ulp_diff(av, rv);
        if (u > q.ulp_y1e3) q.ulp_y1e3 = u;
        if (abs_r >= 5e-2) {
            if (u > q.ulp_y5e2) q.ulp_y5e2 = u;
        }
        if (abs_r >= 5e-1) {
            if (u > q.ulp_y5e1) q.ulp_y5e1 = u;
        }
        const double rel = std::fabs(static_cast<double>(av) - rv) / abs_r;
        if (rel > q.max_rel) q.max_rel = rel;
    }
    return q;
}

struct Row {
    std::string key;
    std::string shape;
    std::string track;   // fp32 / fp16-A / fp16-B
    std::string status;  // OK / CPU-FALLBACK / NO-GPU-IMPL / GPU-FAIL / SKIP / N/A
    std::string note;
    op_parity::CompareResult cmp;
    bool compared = false;
    QualityExtra q;
};

std::vector<Row> g_rows;

void print_row(const Row& r) {
    if (r.compared) {
        sayf("[OP] %-13s %-30s %-7s %-12s max_abs=%-11.6g max_ulp=%-10u "
             "ulp@1e-3=%-8u ulp@5e-2=%-7u ulp@5e-1=%-7u max_rel=%-10.3g diff=%-8zu "
             "elems=%-8zu %s",
             r.key.c_str(), r.shape.c_str(), r.track.c_str(), r.status.c_str(),
             r.cmp.max_abs, r.cmp.max_ulp, r.q.ulp_y1e3, r.q.ulp_y5e2, r.q.ulp_y5e1,
             r.q.max_rel, r.cmp.diff_elems, r.cmp.elems, r.note.c_str());
    } else {
        sayf("[OP] %-13s %-30s %-7s %-12s %s", r.key.c_str(), r.shape.c_str(),
             r.track.c_str(), r.status.c_str(), r.note.c_str());
    }
    // 机器可读行（父进程按单元子进程收集后聚合；note 里的 '|' 换成 '/'）
    std::string note = r.note;
    for (char& c : note) {
        if (c == '|' || c == '\n' || c == '\r') c = '/';
    }
    sayf("[ROW]|%s|%s|%s|%s|%.9g|%u|%u|%u|%u|%.9g|%zu|%zu|%zu|%s", r.key.c_str(),
         r.shape.c_str(), r.track.c_str(), r.status.c_str(),
         r.compared ? r.cmp.max_abs : 0.0, r.compared ? r.cmp.max_ulp : 0u,
         r.q.ulp_y1e3, r.q.ulp_y5e2, r.q.ulp_y5e1, r.q.max_rel,
         r.compared ? r.cmp.diff_elems : 0u, r.compared ? r.cmp.elems : 0u,
         r.q.elems_ge_1e3, note.c_str());
}

// CPU 重复运行位级一致（回归基线）
struct CpuRepeat {
    bool ran = false;
    bool bit_equal = false;
    std::size_t diff = 0;
};

CpuRepeat cpu_repeat_check(ExecPlan& plan, const std::vector<Tensor>& inputs,
                           const std::vector<Tensor>& ref) {
    CpuRepeat r;
    v3run::Interpreter interp(plan);
    auto again = interp.forward(inputs);
    if (!again.ok()) return r;
    r.ran = true;
    const op_parity::CompareResult c = op_parity::compare_outputs(again.value(), ref);
    r.bit_equal = c.bit_equal;
    r.diff = c.diff_elems;
    return r;
}

// 单键单档：CPU 参考 + CPU 重复 + fp32/fp16-A(/fp16-B) GPU 对比
void run_key_tier(const std::string& key, int tier, const KeyDef& kd,
                  const v3r::Registry& reg) {
    Ir ir;
    std::vector<Tensor> inputs;
    std::string shape_label;
    if (!build_case(key, tier, ir, inputs, shape_label)) return;

    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, opts);
    if (!plan_r.ok()) {
        Row r;
        r.key = key;
        r.shape = shape_label;
        r.track = "-";
        r.status = "COMPILE-FAIL";
        r.note = plan_r.message();
        g_rows.push_back(r);
        print_row(g_rows.back());
        ++g_hard_failures;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    const std::uint32_t wseed = static_cast<std::uint32_t>(key.size() * 17 + tier * 5 + 3);
    fill_plan_weights(plan, wseed);

    // 内存计划口实（证明 peak_bytes 不可用于显存口径）
    const auto dynamic_slots = [&plan]() {
        std::size_t d = 0;
        for (const auto& s : plan.memory.slots) {
            if (s.dynamic) ++d;
        }
        return d;
    }();
    sayf("[PLAN] %-13s %-30s nodes=%zu operators=%zu plan_hash=%s peak_bytes=%lld "
         "arena_bytes=%lld slots=%zu(dynamic=%zu)",
         key.c_str(), shape_label.c_str(), plan.nodes.size(), plan.operators.size(),
         plan.plan_hash().c_str(), static_cast<long long>(plan.memory.peak_bytes),
         static_cast<long long>(plan.memory.arena_bytes), plan.memory.slots.size(),
         dynamic_slots);

    // CPU 参考（v3 解释器 = 单节点 forward/forward_multi；GPU 必须与它一致）
    v3run::Interpreter interp(plan);
    auto ref_r = interp.forward(inputs);
    if (!ref_r.ok()) {
        Row r;
        r.key = key;
        r.shape = shape_label;
        r.track = "-";
        r.status = "REF-FAIL";
        r.note = ref_r.message();
        g_rows.push_back(r);
        print_row(g_rows.back());
        ++g_hard_failures;
        return;
    }
    const std::vector<Tensor> ref = ref_r.value();

    // CPU 重复运行位级
    const CpuRepeat rep = cpu_repeat_check(plan, inputs, ref);
    sayf("[CPUREP] %-13s %-30s ran=%d bit_equal=%d diff=%zu", key.c_str(),
         shape_label.c_str(), rep.ran ? 1 : 0, rep.bit_equal ? 1 : 0, rep.diff);
    if (!rep.ran || !rep.bit_equal) ++g_hard_failures;

    // 是否有 GPU 候选入口（算子声明的 GPU 快路径）
    bool supports_gpu = false;
    bool is_gpu_operator = false;
    if (!plan.operators.empty()) {
        supports_gpu = plan.operators[0]->supports_gpu();
        is_gpu_operator = dynamic_cast<gpu::GpuOperator*>(plan.operators[0].get()) != nullptr;
    }

    struct Track {
        const char* name;
        bool fp16;
        bool native_b_track;  // 强制 DXC native（仅 conv2d/dense 有 native 源）
    };
    std::vector<Track> tracks;
    tracks.push_back({"fp32", false, false});
    // 13 键同口径：cbs 自 T6 起有 fp16 存储核（路线 A，无 native 源）⇒ 实跑 fp16-A，
    // 不再有「显式拒绝 fp16 ⇒ SKIP」的特例。
    tracks.push_back({"fp16-A", true, false});
    if (key == "conv2d" || key == "dense") {
        tracks.push_back({"fp16-B", true, true});
    }

    for (const Track& tr : tracks) {
        Row r;
        r.key = key;
        r.shape = shape_label;
        r.track = tr.name;
        if (!is_gpu_operator || !supports_gpu) {
            r.status = "NO-GPU-IMPL";
            r.note = is_gpu_operator ? "算子 supports_gpu()==false"
                                     : "算子未多继承 GpuOperator";
            g_rows.push_back(r);
            print_row(g_rows.back());
            continue;
        }
        // fp16 两轨的**显式**分离（否则 DXC 可用时 A 轨会自动选 native，两轨同值）：
        //   fp16-A = 强制路线 A（RHI_FP16_LEGACY_FP32 语义：fp32 算 + fp16 存）
        //   fp16-B = 强制路线 B（g_dx12_native_fp16_avail_override=1，DXC cs_6_2）
        const bool saved_legacy = rhi::fp16_legacy_fp32;
        if (std::string(tr.name) == "fp16-A") {
            rhi::fp16_legacy_fp32 = true;
        } else if (tr.native_b_track) {
            rhi::fp16_legacy_fp32 = false;
            rhi::g_dx12_native_fp16_avail_override.store(1, std::memory_order_relaxed);
        }
        GpuRun run;
        const std::string tag = key + "@" + shape_label + " " + tr.name;
        if (tr.fp16) {
            AI::neural_network::compute::precision_scope scope(true);
            run = run_gpu_forward(plan, inputs, tag);
        } else {
            run = run_gpu_forward(plan, inputs, tag);
        }
        rhi::fp16_legacy_fp32 = saved_legacy;
        if (tr.native_b_track) {
            rhi::g_dx12_native_fp16_avail_override.store(-1, std::memory_order_relaxed);
        }

        if (!run.dispatch_ok) {
            r.status = "GPU-FAIL";
            r.note = run.err;
            g_rows.push_back(r);
            print_row(g_rows.back());
            continue;
        }
        if (!run.gpu_result) {
            // 算子内部回退到 CPU（返回 CPU 结果）：如实记录，数值上必然与参考位级
            r.status = "CPU-FALLBACK";
            r.note = "算子返回 CPU 结果（内部回退），数值位级对照见下";
            r.compared = true;
            {
                Tensor gotT(ref[0].shape(), run.data);
                r.cmp = op_parity::compare_outputs({gotT}, ref);
                r.q.ulp_y1e3 = r.cmp.max_ulp;
                r.q.ulp_y5e2 = r.cmp.max_ulp;
                r.q.ulp_y5e1 = r.cmp.max_ulp;
                r.q.elems_ge_1e3 = r.cmp.elems;
            }
            g_rows.push_back(r);
            print_row(g_rows.back());
            continue;
        }
        // GPU 结果：与 CPU 参考比
        const std::vector<std::size_t> ref_shape =
            ref.empty() ? std::vector<std::size_t>{run.data.size()} : ref[0].shape();
        Tensor gotT(ref_shape, run.data);
        r.cmp = op_parity::compare_outputs({gotT}, ref);
        r.compared = true;
        // 良态分布（按 |CPU 参考| 分档；近零元素的 ULP 无意义）
        r.q = quality_extra(run.data, ref[0]);
        if (r.cmp.shape_mismatch) {
            r.status = "SHAPE-MISMATCH";
            r.note = "GPU 输出元素数/形状与 CPU 参考不一致";
            ++g_hard_failures;
        } else {
            r.status = "OK";
            r.note = "";
        }
        g_rows.push_back(r);
        print_row(g_rows.back());
    }
    (void)kd;
}

void run_dfl_anchor(const v3r::Registry& reg) {
    Ir ir;
    std::vector<Tensor> inputs;
    build_dfl_case(ir, inputs);
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, opts);
    Row r;
    r.key = "dfl_anchor";
    r.shape = shape_str_multi(inputs);
    r.track = "-";
    if (!plan_r.ok()) {
        r.status = "COMPILE-FAIL";
        r.note = plan_r.message();
        ++g_hard_failures;
        g_rows.push_back(r);
        print_row(g_rows.back());
        return;
    }
    ExecPlan& plan = plan_r.value();
    std::size_t anchors = 0;
    const std::vector<double>* folded = nullptr;
    for (const auto& n : plan.nodes) {
        if (n.op_key == "dfl_anchor") ++anchors;
        auto it = n.params.find("dfl_anchor");
        if (it != n.params.end()) folded = std::get_if<std::vector<double>>(&it->second);
    }
    const std::vector<double> expect = {0.125, 0.25, 0.375, 0.5};
    bool bit = folded != nullptr && folded->size() == expect.size();
    if (bit) {
        for (std::size_t i = 0; i < expect.size(); ++i) {
            if (std::memcmp(&(*folded)[i], &expect[i], sizeof(double)) != 0) bit = false;
        }
    }
    // CPU 参考（折叠后的 silu+concat 图）与重复位级
    v3run::Interpreter interp(plan);
    auto ref_r = interp.forward(inputs);
    bool rep_ok = false;
    std::size_t rep_diff = 0;
    if (ref_r.ok()) {
        const CpuRepeat rep = cpu_repeat_check(plan, inputs, ref_r.value());
        rep_ok = rep.bit_equal;
        rep_diff = rep.diff;
        if (!rep.bit_equal) ++g_hard_failures;
    } else {
        ++g_hard_failures;
    }
    r.status = bit ? "N/A" : "FOLD-FAIL";
    r.note = "编译期常量折叠，无需执行；nodes=" + std::to_string(plan.nodes.size()) +
             " anchor_nodes=" + std::to_string(anchors) +
             " folded_bitequal=" + std::string(bit ? "YES" : "NO") +
             " cpu_repeat_bitequal=" + std::string(rep_ok ? "YES" : "NO") +
             " cpu_repeat_diff=" + std::to_string(rep_diff);
    if (!bit) ++g_hard_failures;
    g_rows.push_back(r);
    print_row(g_rows.back());
}

// ────────────────────────────────────────────────────────────────────────────
// inflight 缓存复现（同一 GpuOperator 实例连跑两帧，第 2 帧改输入）
// ────────────────────────────────────────────────────────────────────────────
void run_inflight_probe(const v3r::Registry& reg) {
    say("");
    say("[UNIT] inflight：同一算子实例两帧（第 2 帧改输入；算子级，对应 max_inflight=2 风险）");
    Ir ir;
    std::vector<Tensor> unused;
    std::string label;
    build_case("conv2d", 0, ir, unused, label);
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, opts);
    if (!plan_r.ok()) {
        sayf("[INFLIGHT] compile 失败: %s", plan_r.message().c_str());
        ++g_hard_failures;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    fill_plan_weights(plan, 4242);
    const Tensor x1 = make_input({1, 3, 160, 160}, 900);
    const Tensor x2 = make_input({1, 3, 160, 160}, 901);

    // CPU 参考（同一实例、同解释器）
    v3run::Interpreter interp(plan);
    auto r1 = interp.forward({x1});
    auto r2 = interp.forward({x2});
    if (!r1.ok() || !r2.ok()) {
        say("[INFLIGHT] CPU 参考失败，跳过");
        ++g_hard_failures;
        return;
    }
    const std::vector<Tensor> ref1 = r1.value();
    const std::vector<Tensor> ref2 = r2.value();
    // x1 != x2（确保“改输入”真有影响）
    bool inputs_differ = x1.size() == x2.size() &&
        std::memcmp(x1.data(), x2.data(), x1.size() * sizeof(float)) != 0;
    sayf("[INFLIGHT] inputs_differ=%d", inputs_differ ? 1 : 0);

    OperatorBase* op = plan.operators[0].get();
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op);
    if (!gop) {
        say("[INFLIGHT] 算子不是 GpuOperator，跳过");
        return;
    }
    gop->set_compute_device(AI::neural_network::compute::compute_device::RHI);
    auto& ctx = AI::neural_network::compute::compute_context::instance();

    // 帧 1：走 CPU 输入自传（from_cpu 自传路径，覆盖 run_gpu_forward 的 has_cpu 分支）
    gpu::ComputeInput ci1 = gpu::ComputeInput::from_cpu(x1, LayoutKind::image);
    auto f1 = op->forward_device(ci1);
    if (!f1.ok() || !f1.value().has_gpu()) {
        sayf("[INFLIGHT] 帧 1 GPU 前向失败（或回退 CPU）: %s",
             f1.ok() ? "回退 CPU" : f1.message().c_str());
        if (!f1.ok()) ++g_hard_failures;
        return;
    }
    // 保留帧 1 的输出句柄（模拟调用方在下一次前向之后仍持有本帧结果）
    gpu::GpuTensor keep1 = f1.value().gpu.share_buffer();
    const rhi::buffer* ptr1 = keep1.buffer_ptr();

    // 帧 2：同一实例、改输入（模拟第 2 帧）
    gpu::ComputeInput ci2 = gpu::ComputeInput::from_cpu(x2, LayoutKind::image);
    auto f2 = op->forward_device(ci2);
    if (!f2.ok() || !f2.value().has_gpu()) {
        sayf("[INFLIGHT] 帧 2 GPU 前向失败: %s",
             f2.ok() ? "回退 CPU" : f2.message().c_str());
        if (!f2.ok()) ++g_hard_failures;
        return;
    }
    auto keep2 = f2.value().gpu.share_buffer();
    const rhi::buffer* ptr2 = keep2.buffer_ptr();
    const rhi::buffer* cache_ptr = gop->gpu_output_cache().buffer_ptr();
    const bool cache_points_second = (cache_ptr == ptr2);
    const bool buffers_distinct = (ptr1 != ptr2);

    // 帧 1 结果在帧 2 之后仍可下载且正确？
    gpu::GpuTensor d1 = keep1.share_buffer();
    bool dl1 = ctx.download_from_gpu(d1);
    gpu::GpuTensor d2 = keep2.share_buffer();
    bool dl2 = ctx.download_from_gpu(d2);
    op_parity::CompareResult c1, c2;
    if (dl1) {
        Tensor t(ref1[0].shape(), d1.host_data());
        c1 = op_parity::compare_outputs({t}, ref1);
    }
    if (dl2) {
        Tensor t(ref2[0].shape(), d2.host_data());
        c2 = op_parity::compare_outputs({t}, ref2);
    }
    sayf("[INFLIGHT] buffers_distinct=%d cache_points_frame2=%d", buffers_distinct ? 1 : 0,
         cache_points_second ? 1 : 0);
    sayf("[INFLIGHT] frame1-after-frame2: download=%d diff=%zu max_abs=%.6g max_ulp=%u "
         "bit_equal=%d",
         dl1 ? 1 : 0, c1.diff_elems, c1.max_abs, c1.max_ulp, c1.bit_equal ? 1 : 0);
    sayf("[INFLIGHT] frame2: download=%d diff=%zu max_abs=%.6g max_ulp=%u bit_equal=%d",
         dl2 ? 1 : 0, c2.diff_elems, c2.max_abs, c2.max_ulp, c2.bit_equal ? 1 : 0);
    const bool ok = inputs_differ && buffers_distinct && cache_points_second && dl1 && dl2 &&
                    !c1.shape_mismatch && !c2.shape_mismatch && c1.max_abs < 1e-3 &&
                    c2.max_abs < 1e-3;
    sayf("[INFLIGHT] 结论: %s", ok ? "PASS（两帧顺序执行互不污染；缓存指向第 2 帧；"
                                     "第 1 帧结果在帧 2 之后仍正确）"
                                   : "FAIL（见上；需在 T10.3 前定克隆实例/显式每帧槽）");
    if (!ok) ++g_hard_failures;
}

// ────────────────────────────────────────────────────────────────────────────
// 显存：单帧/两帧 query_vram 差 + 池统计 + 几何推算
// ────────────────────────────────────────────────────────────────────────────
void vram_snapshot(const char* tag) {
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    AI::neural_network::compute::compute_context::vram_info vi;
    const bool ok = ctx.query_vram(vi);
    if (ok) {
        sayf("[VRAM] %-22s total=%zu used=%zu (%.2f MB) pct=%d", tag, vi.total_bytes,
             vi.used_bytes, static_cast<double>(vi.used_bytes) / 1048576.0, vi.usage_pct);
    } else {
        sayf("[VRAM] %-22s query_vram 不可用", tag);
    }
    if (auto pool = ctx.buffer_pool()) {
        sayf("[VRAM] %-22s pool: %s", tag, pool->stats_summary().c_str());
    } else {
        sayf("[VRAM] %-22s pool: 未接入", tag);
    }
}

void run_vram_probe(const v3r::Registry& reg) {
    say("");
    say("[UNIT] vram：单帧/两帧（conv2d 1×3×640×640，GPU）");
    Ir ir;
    std::vector<Tensor> unused;
    std::string label;
    build_case("conv2d", 2, ir, unused, label);  // 640 档
    v3c::CompileOptions opts;
    opts.thread_budget = 4;
    auto plan_r = v3c::compile(ir, reg, opts);
    if (!plan_r.ok()) {
        sayf("[VRAM] compile 失败: %s", plan_r.message().c_str());
        ++g_hard_failures;
        return;
    }
    ExecPlan plan = std::move(plan_r).value();
    fill_plan_weights(plan, 7777);
    sayf("[VRAM] plan.memory.peak_bytes=%lld arena_bytes=%lld slots=%zu "
         "（方案 §6 口径注：两前端不传播 shape ⇒ 槽全 dynamic、peak 不可用于显存口径）",
         static_cast<long long>(plan.memory.peak_bytes),
         static_cast<long long>(plan.memory.arena_bytes), plan.memory.slots.size());

    // 几何推算
    const std::size_t in_elems = 1ull * 3 * 640 * 640;
    const std::size_t out_elems = 1ull * 8 * 320 * 320;
    const std::size_t w_bytes = (8ull * 3 * 3 * 3 + 8) * sizeof(float);
    const std::size_t in_bytes = in_elems * sizeof(float);
    const std::size_t out_bytes = out_elems * sizeof(float);
    sayf("[VRAM] 几何: 输入=%.1f MB 输出=%.1f MB 权重=%zu B ⇒ 单帧≈%.1f MB 两帧≈%.1f MB",
         static_cast<double>(in_bytes) / 1048576.0,
         static_cast<double>(out_bytes) / 1048576.0, w_bytes,
         static_cast<double>(in_bytes + out_bytes + w_bytes) / 1048576.0,
         static_cast<double>(2 * (in_bytes + out_bytes) + w_bytes) / 1048576.0);
    sayf("[VRAM] 参考（方案审计值，office 640 输入）: 输入 1×3×640×640=4,915,200 B；"
         "单帧 plan 值级峰值≈13,107,200 B；两帧≈26,214,400 B；权重 12,677,104 B");

    vram_snapshot("before");

    OperatorBase* op = plan.operators[0].get();
    auto* gop = dynamic_cast<gpu::GpuOperator*>(op);
    if (!gop) {
        say("[VRAM] 算子不是 GpuOperator，跳过帧测量");
        return;
    }
    gop->set_compute_device(AI::neural_network::compute::compute_device::RHI);
    const Tensor x1 = make_input({1, 3, 640, 640}, 7001);
    const Tensor x2 = make_input({1, 3, 640, 640}, 7002);

    gpu::GpuTensor held1, held2;
    {
        gpu::ComputeInput ci = gpu::ComputeInput::from_cpu(x1, LayoutKind::image);
        auto f1 = op->forward_device(ci);
        if (!f1.ok() || !f1.value().has_gpu()) {
            sayf("[VRAM] 单帧 GPU 前向未成功: %s",
                 f1.ok() ? "回退 CPU" : f1.message().c_str());
            return;
        }
        held1 = f1.value().gpu.share_buffer();
        vram_snapshot("after-frame1");
        gpu::ComputeInput ci2 = gpu::ComputeInput::from_cpu(x2, LayoutKind::image);
        auto f2 = op->forward_device(ci2);
        if (!f2.ok() || !f2.value().has_gpu()) {
            sayf("[VRAM] 两帧 GPU 前向未成功: %s",
                 f2.ok() ? "回退 CPU" : f2.message().c_str());
            return;
        }
        held2 = f2.value().gpu.share_buffer();
        vram_snapshot("after-frame2");
    }
    held1 = gpu::GpuTensor();
    held2 = gpu::GpuTensor();
    vram_snapshot("after-release");
}

// ────────────────────────────────────────────────────────────────────────────
// 阈值建议（只给建议，不擅自定稿）
// ────────────────────────────────────────────────────────────────────────────
double nice_ceil(double x) {
    if (x <= 0.0) return 0.0;
    const double exp10 = std::floor(std::log10(x));
    const double base = std::pow(10.0, exp10);
    const double m = x / base;
    double pick = 1.0;
    if (m <= 1.0) pick = 1.0;
    else if (m <= 2.0) pick = 2.0;
    else if (m <= 5.0) pick = 5.0;
    else pick = 10.0;
    return pick * base;
}

std::uint32_t ulp_ceil2x(std::uint32_t u) {
    if (u == 0) return 0;
    std::uint64_t v = static_cast<std::uint64_t>(u) * 2ull;
    std::uint64_t p = 1;
    while (p < v) p <<= 1;
    if (p > 0xFFFFFFFFull) p = 0xFFFFFFFFull;
    return static_cast<std::uint32_t>(p);
}

void print_threshold_suggestion(const std::vector<Row>& rows) {
    say("");
    say("[SEC] 7) 阈值建议（探针实测分布 → 候选值；仅建议，需 T10.1 与用户确认后定稿）");
    struct Stat {
        bool has = false;
        double max_abs = 0.0;
        double max_rel = 0.0;
        std::uint32_t max_ulp = 0;
        std::uint32_t ulp_y1e3 = 0;
        std::uint32_t ulp_y5e2 = 0;
        std::uint32_t ulp_y5e1 = 0;
        std::size_t samples = 0;
        std::string worst_key;
    };
    Stat fp32, fp16a, fp16b;
    std::map<std::string, double> fp32_abs_by_key;
    std::map<std::string, double> fp16_abs_by_key;
    for (const Row& r : rows) {
        if (!r.compared) continue;
        Stat* s = nullptr;
        std::map<std::string, double>* by_key = nullptr;
        if (r.track == "fp32") {
            s = &fp32;
            by_key = &fp32_abs_by_key;
        } else if (r.track == "fp16-A") {
            s = &fp16a;
            by_key = &fp16_abs_by_key;
        } else if (r.track == "fp16-B") {
            s = &fp16b;
            by_key = &fp16_abs_by_key;
        } else {
            continue;
        }
        s->has = true;
        ++s->samples;
        if (r.cmp.max_abs > s->max_abs) {
            s->max_abs = r.cmp.max_abs;
            s->worst_key = r.key + "@" + r.shape;
        }
        if (r.cmp.max_ulp > s->max_ulp) s->max_ulp = r.cmp.max_ulp;
        if (r.q.ulp_y1e3 > s->ulp_y1e3) s->ulp_y1e3 = r.q.ulp_y1e3;
        if (r.q.ulp_y5e2 > s->ulp_y5e2) s->ulp_y5e2 = r.q.ulp_y5e2;
        if (r.q.ulp_y5e1 > s->ulp_y5e1) s->ulp_y5e1 = r.q.ulp_y5e1;
        if (r.q.max_rel > s->max_rel) s->max_rel = r.q.max_rel;
        double& v = (*by_key)[r.key];
        if (r.cmp.max_abs > v) v = r.cmp.max_abs;
    }
    const auto emit = [](const char* name, const Stat& s, double abs_cap,
                         std::uint32_t ulp_cap) {
        if (!s.has) {
            sayf("[THRESH] %-7s 无有效样本（无 GPU 结果）", name);
            return;
        }
        sayf("[THRESH] %-7s samples=%-3zu max_abs=%.6g max_rel=%.3g "
             "ulp[全体]=%u ulp[|ref|>=1e-3]=%u ulp[>=5e-2]=%u ulp[>=5e-1]=%u worst=%s",
             name, s.samples, s.max_abs, s.max_rel, s.max_ulp, s.ulp_y1e3,
             s.ulp_y5e2, s.ulp_y5e1, s.worst_key.c_str());
        const double cand_abs = std::max(nice_ceil(s.max_abs * 2.0), abs_cap);
        // 良态 ULP 主口径 = |ref|>=5e-2（强信号与良态都要覆盖；近零不参与）
        const std::uint32_t base_ulp =
            std::max(s.ulp_y5e2, s.ulp_y5e1);
        const std::uint32_t cand_ulp = std::max(ulp_ceil2x(base_ulp), ulp_cap);
        sayf("[THRESH] %-7s 候选门: max_abs <= %.6g（实测×2 → 1/2/5 台阶） / "
             "良态 max_ulp <= %u（实测×2 → 2 的幂，口径 |ref|>=5e-2）",
             name, cand_abs, cand_ulp);
    };
    emit("fp32", fp32, 1e-4, 64);
    emit("fp16-A", fp16a, 1e-3, 0);
    emit("fp16-B", fp16b, 1e-3, 0);
    say("[THRESH] per-key 实测 max_abs（fp32）:");
    for (const auto& [k, v] : fp32_abs_by_key) {
        sayf("[THRESH]   %-13s fp32 max_abs=%.6g", k.c_str(), v);
    }
    if (!fp16_abs_by_key.empty()) {
        say("[THRESH] per-key 实测 max_abs（fp16-A/B 取大）:");
        for (const auto& [k, v] : fp16_abs_by_key) {
            sayf("[THRESH]   %-13s fp16 max_abs=%.6g", k.c_str(), v);
        }
    }
    say("[THRESH] 口径注：本次探针为算子级 GPU vs CPU（参考=CPU fp32）；"
        "未涉 V3 执行器回退（T10.3）；回退档天然位级由 memcmp CPU 重复运行覆盖。");
    say("[THRESH] 未定稿：以上仅为候选值，最终阈值须 T10.1 与用户确认。");
}

// ────────────────────────────────────────────────────────────────────────────
// 进程隔离：每个测量单元一个子进程（父进程 spawn 自己）
//
// 为什么：实测本机 `dense` 的 GPU 前向会触发 0xC0000409 fail-fast（STATUS_STACK_
// BUFFER_OVERRUN 类终止）——单进程跑会让整批数据一起消失。改为：
//   - 父进程 `t10_gpu_probe.exe` 逐个 spawn `t10_gpu_probe.exe --child=<unit>`；
//   - 单元崩溃只损失该单元，父进程记录子进程原始退出码（0xC0000409 等）作为取证；
//   - 每个单元输出 [ROW] 机器行，父进程聚合出 13 键表与阈值建议；
//   - 子进程输出重定向到 build/t10_probe_logs/child_<unit>.log（每轮覆盖，留证）。
// 子进程 exit code：0 = 数据齐；2 = 硬失败（CPU 重复非位级/参考失败等）；77 = 无 GPU。
// ────────────────────────────────────────────────────────────────────────────

std::string sanitize_unit(const std::string& s) {
    std::string out;
    for (char c : s) out.push_back((c == ':' || c == '/' || c == '\\') ? '_' : c);
    return out;
}

#if defined(_WIN32)
std::wstring widen_ascii(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

// 运行一个子进程单元；返回其 stdout+stderr 文本，rc = 退出码（崩溃时为 Windows 异常码）
std::string spawn_child(const std::string& spec, int& rc) {
    rc = -1;
    const std::string rel_log =
        std::string(kLogDir) + "/child_" + sanitize_unit(spec) + ".log";
    wchar_t exe[MAX_PATH * 4] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (n == 0) return {};
    std::wstring cmd = L"\"";
    cmd += exe;
    cmd += L"\" --child=";
    cmd += widen_ascii(spec);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    const std::wstring wlog = widen_ascii(rel_log);
    HANDLE hfile = CreateFileW(wlog.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hfile == INVALID_HANDLE_VALUE) return {};

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hfile;
    si.hStdError = hfile;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');
    const BOOL ok = CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, 0,
                                   nullptr, nullptr, &si, &pi);
    CloseHandle(hfile);
    if (!ok) return {};
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    rc = static_cast<int>(code);

    std::ifstream f(rel_log, std::ios::binary);
    if (!f) return {};
    return std::string((std::istreambuf_iterator<char>(f)),
                       std::istreambuf_iterator<char>());
}
#else
std::string spawn_child(const std::string& spec, int& rc) {
    rc = -1;
    (void)spec;
    say("[CHILD] 非 Windows 平台：子进程隔离未实现");
    return {};
}
#endif

std::vector<std::string> split_lines(std::string text) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : text) {
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool parse_row_line(const std::string& line, Row& r) {
    if (line.rfind("[ROW]|", 0) != 0) return false;
    std::vector<std::string> t;
    std::string cur;
    for (char c : line) {
        if (c == '|') {
            t.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    t.push_back(cur);
    // [ROW]|key|shape|track|status|max_abs|max_ulp|ulp1e3|ulp5e2|ulp5e1|max_rel|
    //       diff|elems|elems_ge_1e3|note
    if (t.size() < 15) return false;
    r.key = t[1];
    r.shape = t[2];
    r.track = t[3];
    r.status = t[4];
    r.cmp.max_abs = std::atof(t[5].c_str());
    r.cmp.max_ulp = static_cast<std::uint32_t>(std::strtoul(t[6].c_str(), nullptr, 10));
    r.q.ulp_y1e3 = static_cast<std::uint32_t>(std::strtoul(t[7].c_str(), nullptr, 10));
    r.q.ulp_y5e2 = static_cast<std::uint32_t>(std::strtoul(t[8].c_str(), nullptr, 10));
    r.q.ulp_y5e1 = static_cast<std::uint32_t>(std::strtoul(t[9].c_str(), nullptr, 10));
    r.q.max_rel = std::atof(t[10].c_str());
    r.cmp.diff_elems = static_cast<std::size_t>(std::strtoull(t[11].c_str(), nullptr, 10));
    r.cmp.elems = static_cast<std::size_t>(std::strtoull(t[12].c_str(), nullptr, 10));
    r.q.elems_ge_1e3 =
        static_cast<std::size_t>(std::strtoull(t[13].c_str(), nullptr, 10));
    r.note = t[14];
    r.compared = (r.status == "OK" || r.status == "CPU-FALLBACK" ||
                  r.status == "SHAPE-MISMATCH");
    return true;
}

// 13 键 × track 实测最差值（父进程聚合表）
void print_agg_table(const std::vector<Row>& rows) {
    struct Agg {
        bool has = false;
        double max_abs = 0.0;
        double max_rel = 0.0;
        std::uint32_t max_ulp = 0;
        std::uint32_t ulp_y1e3 = 0;
        std::uint32_t ulp_y5e2 = 0;
        std::uint32_t ulp_y5e1 = 0;
        std::size_t samples = 0;
        bool any_fail = false;
        std::string worst_shape;
    };
    std::map<std::string, std::map<std::string, Agg>> agg;
    for (const Row& r : rows) {
        Agg& a = agg[r.key][r.track];
        a.has = true;
        ++a.samples;
        if (r.status != "OK" && r.status != "CPU-FALLBACK" && r.status != "N/A") {
            a.any_fail = true;
        }
        if (r.compared) {
            if (r.cmp.max_abs >= a.max_abs) {
                a.max_abs = r.cmp.max_abs;
                a.worst_shape = r.shape;
            }
            if (r.cmp.max_ulp > a.max_ulp) a.max_ulp = r.cmp.max_ulp;
            if (r.q.ulp_y1e3 > a.ulp_y1e3) a.ulp_y1e3 = r.q.ulp_y1e3;
            if (r.q.ulp_y5e2 > a.ulp_y5e2) a.ulp_y5e2 = r.q.ulp_y5e2;
            if (r.q.ulp_y5e1 > a.ulp_y5e1) a.ulp_y5e1 = r.q.ulp_y5e1;
            if (r.q.max_rel > a.max_rel) a.max_rel = r.q.max_rel;
        }
    }
    say("");
    say("[SEC] 6) 13 键 × track 实测最差值聚合（GPU vs CPU，参考 = CPU fp32）");
    sayf("[AGG] %-13s %-7s %-12s %-10s %-9s %-8s %-8s %-5s %s", "算子", "track",
         "max_abs", "max_rel", "ulp@1e-3", "ulp@5e-2", "ulp@5e-1", "样本",
         "状态 / 最差档");
    for (const auto& [key, tracks] : agg) {
        for (const auto& [track, a] : tracks) {
            const char* flag = a.any_fail ? "含非 OK 档" : "OK";
            sayf("[AGG] %-13s %-7s %-12.6g %-10.3g %-9u %-8u %-8u %-5zu %s %s",
                 key.c_str(), track.c_str(), a.max_abs, a.max_rel, a.ulp_y1e3,
                 a.ulp_y5e2, a.ulp_y5e1, a.samples, flag, a.worst_shape.c_str());
        }
    }
    say("[AGG] ULP 分档口径: ulp@X = 仅统计 |CPU 参考| >= X 的元素（近零元素跨 0 时"
        " ULP 指数差可达 2^24 级，无参考意义）；max_rel = max |a-b|/|b|（|b|>=1e-3）");
}

// 子进程单元执行
int run_child_mode(const std::string& spec) {
    ensure_built_in_registered();
    op_parity::ensure_pool();
    DeviceMatrix dm;
    if (spec == "matrix") {
        dm = collect_device_matrix();
    } else {
        g_silent = true;
        dm = collect_device_matrix();
        g_silent = false;
    }
    auto& ctx = AI::neural_network::compute::compute_context::instance();
    if (!dm.ctx_available) {
        sayf("[SKIP] 无可用 GPU 上下文: %s", ctx.last_error().c_str());
        ctx.shutdown();
        return 77;
    }
    if (spec != "matrix") {
        sayf("[DEV-Q] backend=%s fp16_native=%d dxc_build=%d debug_layer=%s "
             "vram=%zu/%zu pool=%s",
             bname(dm.ctx_backend), dm.fp16_native_cache ? 1 : 0, dm.dxc_build ? 1 : 0,
             dm.debug_layer.c_str(), dm.vram_used, dm.vram_total,
             ctx.buffer_pool() ? ctx.buffer_pool()->stats_summary().c_str() : "未接入");
        sayf("[CHILD] spec=%s", spec.c_str());
    }

    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    int rc = 0;
    if (spec == "matrix") {
        rc = 0;
    } else if (spec == "dfl") {
        run_dfl_anchor(reg);
    } else if (spec == "inflight") {
        run_inflight_probe(reg);
    } else if (spec == "vram") {
        run_vram_probe(reg);
    } else if (spec.rfind("key:", 0) == 0) {
        const std::string key = spec.substr(4);
        const KeyDef* kd = nullptr;
        for (const KeyDef& k : kKeys) {
            if (key == k.key) {
                kd = &k;
                break;
            }
        }
        if (!kd) {
            sayf("[CHILD] 未知键: %s", key.c_str());
            ctx.shutdown();
            return 2;
        }
        sayf("[KEY] %-13s tiers=%d note=%s", kd->key, kd->tiers,
             kd->note[0] ? kd->note : "-");
        for (int t = 0; t < kd->tiers; ++t) run_key_tier(kd->key, t, *kd, reg);
    } else {
        sayf("[CHILD] 未知单元: %s", spec.c_str());
        ctx.shutdown();
        return 2;
    }
    rc = (g_hard_failures == 0) ? 0 : 2;
    ctx.shutdown();
    return rc;
}

// 父进程：编排子进程 + 聚合
int run_parent_mode() {
    std::error_code ec;
    std::filesystem::create_directories(kLogDir, ec);
    g_log.open(kLogPath, std::ios::binary | std::ios::trunc);
    g_log_ok = g_log.is_open();

    say("========================================================================");
    say("T10.0 GPU 探针（方案 docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md");
    say("§6 T10.0 / §7 探针清单）—— 只加探针代码与数据，不改生产代码");
    sayf("log 落盘: %s%s", kLogPath, g_log_ok ? "" : "（打开失败：仅 stdout）");
    say("编排：单元级子进程隔离（每单元独立 GPU 上下文 + 独立退出码；崩溃只损失该单元）");
    say("========================================================================");

    // 13 键覆盖自证（只依赖注册表，不需要 GPU）
    v3r::Registry reg;
    v3c::ensure_builtin_registered(reg);
    const std::vector<std::string> keys = reg.operator_keys();

    // 键清单绑定（T10.4 修复轮②）：探针键名来自共享头文件 ../t10_parity_keys.h，
    // 本地 kKeyMeta 只挂 tiers/note。三个方向都必须同集：
    //   ① 头文件清单自身无重复；② 本地元数据不残留头文件之外的键（meta_not_in_header=0）；
    //   ③ 头文件每个键都有本地元数据（header_without_meta=0，避免 tiers 静默为 0 漏跑）。
    std::size_t meta_not_in_header = 0;
    for (const KeyMeta& m : kKeyMeta) {
        if (!t10_parity::probe_has_key(m.key)) ++meta_not_in_header;
    }
    std::size_t header_without_meta = 0;
    for (const std::string& k : g_probe_key_names) {
        if (std::find_if(std::begin(kKeyMeta), std::end(kKeyMeta),
                         [&k](const KeyMeta& m) { return k == m.key; }) ==
            std::end(kKeyMeta)) {
            ++header_without_meta;
        }
    }
    const bool key_bind_ok = t10_parity::probe_key_list_ok() && meta_not_in_header == 0 &&
                             header_without_meta == 0;
    sayf("[KEYS] bind=header keys=%zu local_meta=%zu dup=%zu meta_not_in_header=%zu "
         "header_without_meta=%zu => %s",
         t10_parity::kGpuParityKeyCount, sizeof(kKeyMeta) / sizeof(kKeyMeta[0]),
         t10_parity::probe_key_duplicates(), meta_not_in_header, header_without_meta,
         key_bind_ok ? "SAME" : "MISMATCH");

    std::vector<std::string> builder_keys;
    for (const KeyDef& kd : kKeys) builder_keys.push_back(kd.key);
    // T9 修复轮：核对口径 = 注册表键集 − 非 GPU 对拍排除集（kNonGpuParityKeys，
    // 语义 = 不适用本通用单输入算子对拍夹具的三输入复合头，现为 pose_head；T2 起
    // pose_head 已有 GPU 入口）== 探针键集（kKeys）。
    const std::set<std::string> reg_set(keys.begin(), keys.end());
    const std::set<std::string> excl_set = t10_parity::non_gpu_parity_key_set();
    const std::set<std::string> reg_subset = t10_parity::gpu_parity_subset(reg_set);
    std::vector<std::string> missing, extra;
    for (const std::string& k : reg_subset) {
        if (std::find(builder_keys.begin(), builder_keys.end(), k) == builder_keys.end()) {
            missing.push_back(k);
        }
    }
    for (const std::string& k : builder_keys) {
        if (reg_subset.count(k) == 0) extra.push_back(k);
    }
    // 排除集自检：排除键必须真的在注册表里（过期排除会掩盖注册表缩键）。
    std::vector<std::string> excl_missing;
    for (const std::string& k : excl_set) {
        if (reg_set.count(k) == 0) excl_missing.push_back(k);
    }
    sayf("[COV] registry_operator_keys=%zu excluded=%zu gpu_parity_subset=%zu "
         "builder_keys=%zu missing=%zu extra=%zu excl_missing=%zu",
         keys.size(), excl_set.size(), reg_subset.size(), builder_keys.size(),
         missing.size(), extra.size(), excl_missing.size());
    for (const auto& k : missing) sayf("[COV] MISSING %s", k.c_str());
    for (const auto& k : extra) sayf("[COV] EXTRA %s", k.c_str());
    for (const auto& k : excl_missing) sayf("[COV] EXCL-MISSING %s", k.c_str());
    for (const auto& k : excl_set) sayf("[COV] REG-EXCLUDED %s", k.c_str());
    int hard = 0;
    if (!key_bind_ok) ++hard;
    if (!missing.empty() || !extra.empty() || !excl_missing.empty() ||
        builder_keys.size() != reg_subset.size()) ++hard;

    std::vector<Row> rows;
    int child_count = 0;
    int child_fail = 0;
    const auto run_unit = [&](const std::string& spec) {
        int rc = 0;
        const std::string out = spawn_child(spec, rc);
        ++child_count;
        sayf("[CHILD] %-28s rc=%d (0x%08X)%s", spec.c_str(), rc,
             static_cast<unsigned>(rc),
             (rc == 0 || rc == 77) ? "" : "  <== 子进程失败/崩溃");
        for (const std::string& line : split_lines(out)) {
            if (line.empty()) continue;
            say(line);
            Row r;
            if (parse_row_line(line, r)) rows.push_back(std::move(r));
        }
        if (rc != 0 && rc != 77) {
            ++child_fail;
            ++hard;
            // 单元崩溃/失败但没有任何 [ROW] ⇒ 合成一行取证（否则聚合表会静默缺行）
            const std::string key = (spec.rfind("key:", 0) == 0) ? spec.substr(4) : spec;
            bool has_row = false;
            for (const Row& r : rows) {
                if (r.key == key) {
                    has_row = true;
                    break;
                }
            }
            if (!has_row && spec != "matrix") {
                Row r;
                r.key = key;
                r.shape = "(子进程崩溃/失败，未产出)";
                r.track = "-";
                r.status = "CRASH";
                r.note = "child rc=0x" + std::to_string(static_cast<unsigned>(rc));
                rows.push_back(r);
            }
        }
        return rc;
    };

    say("");
    say("[SEC] 1) 设备矩阵");
    const int matrix_rc = run_unit("matrix");
    if (matrix_rc == 77) {
        say("");
        say("[SKIP] 无可用 GPU 上下文（DX12/GL 均不可用）⇒ 退出码 77（沿用 asset_skip 约定）");
        say("[SKIP] 下一步: 需带 DX12 显卡/驱动的机器；T10.3 起 GPU 用例按此跳过或硬失败由 T10.1 定");
        if (g_log_ok) g_log.close();
        return 77;
    }

    say("");
    say("[SEC] 2) 13 键 × shape × {fp32, fp16} 的 GPU vs CPU");
    for (const KeyDef& kd : kKeys) {
        if (std::string(kd.key) == "dfl_anchor") {
            run_unit("dfl");
        } else {
            run_unit(std::string("key:") + kd.key);
        }
    }

    say("");
    say("[SEC] 3) inflight 缓存（同一算子实例两帧）");
    run_unit("inflight");

    say("");
    say("[SEC] 4) 回退档位说明");
    say("[FALLBACK] 本探针只做算子级 GPU vs CPU：算子 GPU 失败时其内部 CPU 回退分支"
        "如实记为 CPU-FALLBACK（返回 CPU 结果）。");
    say("[FALLBACK] V3 执行器级回退（节点级 GPU→CPU、回退计数、回退位级）属 T10.3，"
        "本探针不覆盖；CPU 重复运行位级一致已逐档断言（见各单元 [CPUREP]）。");
    say("[FALLBACK] 各单元以独立子进程跑：退出码 0=数据齐、2=硬失败、其他=崩溃异常码"
        "（子进程日志 build/t10_probe_logs/child_*.log）。");

    say("");
    say("[SEC] 5) 显存：单帧/两帧 query_vram 差 + 缓冲池统计 + 几何推算");
    run_unit("vram");

    print_agg_table(rows);
    // CPU 重复运行位级一致汇总（从子进程输出里数 [CPUREP] 行）
    print_threshold_suggestion(rows);

    std::map<std::string, int> by_status;
    for (const Row& r : rows) ++by_status[r.status];
    say("");
    say("[SEC] 8) 汇总");
    sayf("[SUM] rows=%zu child_units=%d child_fail=%d", rows.size(), child_count,
         child_fail);
    for (const auto& [k, v] : by_status) sayf("[SUM] status %-14s = %d", k.c_str(), v);
    sayf("[SUM] hard_failures=%d", hard);
    sayf("[SUM] log=%s", kLogPath);
    sayf("[SUM] 子进程单元日志: %s/child_*.log", kLogDir);
    say(hard == 0 ? "[SUM] 结论: PASS（数据齐）"
                  : "[SUM] 结论: FAIL（存在硬失败/子进程崩溃，见 [CHILD]/[OP] 行）");
    if (g_log_ok) g_log.close();
    return hard == 0 ? 0 : 2;
}

// ────────────────────────────────────────────────────────────────────────────
}  // namespace

int main(int argc, char** argv) {
    std::string child_spec;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a.rfind("--child=", 0) == 0) child_spec = a.substr(8);
    }
    if (!child_spec.empty()) return run_child_mode(child_spec);
    return run_parent_mode();
}

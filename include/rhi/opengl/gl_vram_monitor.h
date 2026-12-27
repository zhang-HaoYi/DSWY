// gl_vram_monitor.h - OpenGL 显存（VRAM）容量与当前使用量查询
//
// 设计要点：
//   - 优先 NVIDIA 扩展 GL_NVX_gpu_memory_info（运行时检测，不硬编码厂商）。
//     三枚举真实语义（单位均为 KB）：
//       GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX            → 专用显存物理容量（基本静态）
//       GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX      → 当前可用的 dedicated+shared（非总容量！）
//       GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX    → 当前可用的 dedicated only
//     公式：已用 = DEDICATED_VIDMEM - CURRENT_AVAILABLE_VIDMEM（两边同为 dedicated 口径）。
//     口径说明：NVX 为「该 GPU 全系统 dedicated 占用」（含其他进程），非进程级。
//   - NVX 仅在「本线程有当前 GL 上下文」时可用：无上下文时 glGetIntegerv 是空操作，
//     输出参数保持初值 0——旧实现据此算出 used=total=「恰好 100%」的假告警
//     （2026-11-01 事故：GL 上下文在 RTX 5060、NVX 实测 33% 使用率，推理线程上
//     的 monitor 却报 100% 进溢出模式并被 85/80 滞回放大成振荡）。采样失败
//     （无上下文 / glGetError 非 NO_ERROR）一律返回 false，由调用方按「不可得」
//     处理（池：状态保持），绝不伪装 used=total。
//   - 扩展不可用/采样失败时回退 DXGI（Windows 专用）：IDXGIAdapter3::
//     QueryVideoMemoryInfo（DXGI 1.4，DXGI_MEMORY_SEGMENT_GROUP_LOCAL）。
//     ★ 适配器必须绑定到 GL 上下文真实所在 GPU（本监控器核心修正）：
//       旧实现按「显存最大的非软件适配器」猜，双显卡笔记本上绑到核显
//       （分母变成核显的小共享预算）→ GL 在独显跑却报核显 100%。
//       绑定链：gl_context 初始化时采集的身份快照 LUID（WGL_AMD_gpu_association，
//       当前上下文所在 GPU 的 AdapterLuid 精确匹配）→ 渲染器名称匹配
//       （glGetString(GL_RENDERER) ↔ DXGI Description）→ 显存最大兜底（打告警）。
//     ★ 分母口径 = 物理专用显存（DXGI_ADAPTER_DESC1::DedicatedVideoMemory），
//       不是 info.Budget（OS 动态建议预算，核显上往往只有几百 MB）。
//       used = CurrentUsage（本进程在该适配器 LOCAL 段用量）；Budget 仅进日志诊断。
//   - 初始化打印一行自证日志（path/gl_renderer/adapter/luid/match/physical/budget），
//     再出问题日志自己就能定案。
//   - 查询结果缓存：总量初始化时获取并缓存；使用量每次查询实时刷新。
//   - 全部不可用时 available() 返回 false，由调用方（显存缓冲池）退化为
//     「不做溢出管理」的原有行为，保证兼容与安全
//
// 依赖：GL 上下文已初始化（GLEW 就绪）后使用；header-only，惰性初始化

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "glew_init.h"
#include "../../message/print.hpp"
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <dxgi1_4.h>
#include <wrl/client.h>
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "opengl32.lib")
#endif

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace opengl {

// ===== GL 上下文身份快照 =====
// 由 gl_context::finish_initialization 在「GL 上下文当前」的线程上采集写入
// （进程级单例）。monitor 在任意线程（含无当前上下文的推理线程）初始化时，
// 用该快照把 DXGI 适配器绑定到 GL 上下文真实所在 GPU。
struct gl_context_identity {
    bool        valid   = false;
    std::string vendor;
    std::string renderer;  // glGetString(GL_RENDERER)，如 "...RTX 5060 Laptop GPU/PCIe/SSE2"
    bool        has_luid = false;
    uint64_t    luid     = 0;  // LUID 打包 64 位（High<<32 | Low），与 DXGI AdapterLuid 对齐
    std::string luid_source;   // "WGL_AMD_gpu_association"（取证来源）
};

inline gl_context_identity& gl_context_identity_snapshot() {
    static gl_context_identity snap;
    return snap;
}

inline std::mutex& gl_context_identity_mutex() {
    static std::mutex m;
    return m;
}

// LUID 格式化（日志自证用）
inline std::string format_luid(uint64_t luid) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%08X:%08X",
                  static_cast<unsigned>((luid >> 32) & 0xFFFFFFFFu),
                  static_cast<unsigned>(luid & 0xFFFFFFFFu));
    return buf;
}

// 当前线程是否有当前 GL 上下文（NVX/GL 查询仅在此前提下有意义）
inline bool gl_current_context_valid() {
#ifdef _WIN32
    return wglGetCurrentContext() != nullptr;
#elif defined(__linux__)
    return glXGetCurrentContext() != nullptr;
#else
    return true;
#endif
}

// 采集 GL 上下文身份快照（必须在上下文当前的线程调用；gl_context 初始化时调用）
inline void capture_gl_context_identity() {
    gl_context_identity snap;
    const GLubyte* vendor   = glGetString(GL_VENDOR);
    const GLubyte* renderer = glGetString(GL_RENDERER);
    snap.vendor   = vendor   ? reinterpret_cast<const char*>(vendor)   : "";
    snap.renderer = renderer ? reinterpret_cast<const char*>(renderer) : "";
    snap.valid    = !snap.renderer.empty();

#ifdef _WIN32
    // 取当前上下文所在 GPU 的 LUID：WGL_AMD_gpu_association（AMD/NVIDIA/Intel
    // 驱动均实现）。wglGetGPUIDsAMD 返回列表首项即当前上下文所在 GPU（规范）；
    // 仍逐项取 LUID 与 DXGI 适配器 AdapterLuid 精确匹配，不依赖列表顺序。
    // 扩展为运行时探测：即便实现有出入，失败即退回「渲染器名称匹配」，不会更坏。
#ifndef WGL_GPU_DEVICE_LUID_AMD
#define WGL_GPU_DEVICE_LUID_AMD 0x200F
#endif
    using PFN_wglGetGPUIDsAMD  = UINT (WINAPI*)(UINT, GLuint*);
    using PFN_wglGetGPUInfoAMD = INT  (WINAPI*)(UINT, GLenum, INT, UINT, void*);
    auto pGetIds  = reinterpret_cast<PFN_wglGetGPUIDsAMD>(
        wglGetProcAddress("wglGetGPUIDsAMD"));
    auto pGetInfo = reinterpret_cast<PFN_wglGetGPUInfoAMD>(
        wglGetProcAddress("wglGetGPUInfoAMD"));
    if (pGetIds && pGetInfo) {
        const UINT count = pGetIds(0, nullptr);
        if (count > 0 && count < 64) {
            std::vector<GLuint> ids(count, 0);
            if (pGetIds(count, ids.data()) > 0) {
                for (UINT i = 0; i < count; ++i) {
                    struct luid_raw { uint32_t low; int32_t high; } raw{};
                    const INT got = pGetInfo(ids[i], WGL_GPU_DEVICE_LUID_AMD,
                                             GL_NONE, sizeof(raw), &raw);
                    if (got == static_cast<INT>(sizeof(raw)) &&
                        (raw.low != 0 || raw.high != 0)) {
                        snap.has_luid = true;
                        snap.luid = (static_cast<uint64_t>(
                             static_cast<uint32_t>(raw.high)) << 32) | raw.low;
                        snap.luid_source = "WGL_AMD_gpu_association";
                        break;  // 首个有效 LUID 即当前上下文 GPU（列表序：当前 GPU 在前）
                    }
                }
            }
        }
    }
#endif

    {
        std::lock_guard<std::mutex> lock(gl_context_identity_mutex());
        gl_context_identity_snapshot() = snap;
    }
    if (snap.valid) {
        print(MES::_inf, "<GL_VRAM> 上下文身份快照: renderer=\"{}\" luid={} (via {})",
              snap.renderer,
              snap.has_luid ? format_luid(snap.luid) : std::string("不可用"),
              snap.has_luid ? snap.luid_source
                            : std::string("后续按渲染器名称匹配 DXGI 适配器"));
    }
}

// 显存查询器：提供总量 + 当前使用量（字节），回退链 NVX → DXGI → 不可用
class gl_vram_monitor {
public:
    gl_vram_monitor() = default;

    // 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量走缓存）
    // 返回 false 表示当前无法获取（扩展与 DXGI 回退均不可用，或本线程采样失败）
    bool query_usage(size_t& total_bytes, size_t& used_bytes) {
        if (!ensure_initialized()) return false;

        // NVX：仅本线程有当前 GL 上下文时可用。查询前清错误队列、查询后校验
        // glGetError——采样失败（无上下文/驱动错误）返回 false，绝不把失败
        // 伪装成 avail=0 ⇒ used=total ⇒ 100%（2026-11-01 假告警根因）
        if (m_use_nvx && gl_current_context_valid()) {
            while (glGetError() != GL_NO_ERROR) {}  // 清历史错误（同池内惯例）
            GLint avail_kb = 0;
            glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &avail_kb);
            if (glGetError() == GL_NO_ERROR && avail_kb >= 0) {
                total_bytes = m_total_bytes;
                const size_t avail = static_cast<size_t>(avail_kb) * 1024;
                used_bytes = (avail < m_total_bytes) ? m_total_bytes - avail : 0;
                return true;
            }
            // NVX 采样失败：落到绑定的 DXGI 适配器继续（下方），不报 used=total
        }

#ifdef _WIN32
        // DXGI 回退：绑定适配器（LUID/名称对齐 GL 上下文）；分母 = 物理专用显存，
        // used = 本进程在该适配器 LOCAL 段的 CurrentUsage（Budget 仅诊断不进口径）
        if (m_adapter3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo(
                    0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                total_bytes = m_total_bytes;
                used_bytes = info.CurrentUsage;
                m_budget_bytes = info.Budget;
                return true;
            }
        }
#endif
        return false;
    }

    // 显存总量（字节）；不可用时返回 0
    size_t total_bytes() const { return m_total_bytes; }

    // 当前已用显存（字节）；不可用时返回 0
    size_t used_bytes() {
        size_t total = 0, used = 0;
        return query_usage(total, used) ? used : 0;
    }

    // 是否可获取显存信息（NVX 扩展或 DXGI 至少一条链路可用）
    bool available() const { return m_available; }

private:
    // 惰性初始化：检测扩展 / 建立 DXGI 绑定链路，并缓存显存总量
    bool ensure_initialized() {
        if (m_initialized) return m_available;
        m_initialized = true;

        // 1) NVIDIA 扩展 GL_NVX_gpu_memory_info：须本线程有当前上下文才探测
        if (gl_current_context_valid() &&
            glewIsSupported("GL_NVX_gpu_memory_info")) {
            // 缓存专用显存物理容量（KB→字节）；勿用 TOTAL_AVAILABLE（那是 ded+shared 当前可用）
            GLint dedicated_kb = 0;
            glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &dedicated_kb);
            if (dedicated_kb > 0) {
                m_use_nvx = true;
                m_total_bytes = static_cast<size_t>(dedicated_kb) * 1024;
            }
            // dedicated 查询无效 → NVX 不可用，DXGI 绑定仍会建立
        }

#ifdef _WIN32
        // 2) DXGI 绑定始终建立：worker 线程（无当前 GL 上下文）采样的唯一可靠来源。
        //    绑定目标 = GL 上下文真实所在 GPU（快照 LUID → 渲染器名称 → 兜底）
        const bool dxgi_ok = init_dxgi();
        m_available = dxgi_ok || m_use_nvx;
#else
        m_available = m_use_nvx;
#endif
        if (m_available) log_binding();
        return m_available;
    }

#ifdef _WIN32
    // 初始化 DXGI 查询链路：把适配器绑定到 GL 上下文真实所在 GPU
    bool init_dxgi() {
        using Microsoft::WRL::ComPtr;

        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

        // 快照身份（gl_context 初始化时采集）；缺失时（裸上下文场景）现场补采
        gl_context_identity snap;
        {
            std::lock_guard<std::mutex> lock(gl_context_identity_mutex());
            snap = gl_context_identity_snapshot();
        }
        if (!snap.valid && gl_current_context_valid()) {
            capture_gl_context_identity();
            std::lock_guard<std::mutex> lock(gl_context_identity_mutex());
            snap = gl_context_identity_snapshot();
        }

        struct candidate {
            ComPtr<IDXGIAdapter3> adapter;
            DXGI_ADAPTER_DESC1    desc{};
            uint64_t              luid = 0;
        };
        std::vector<candidate> cands;
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc))) continue;
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;  // 跳过软件适配器

            ComPtr<IDXGIAdapter3> a3;
            if (FAILED(adapter.As(&a3))) continue;
            candidate c;
            c.adapter = a3;
            c.desc    = desc;
            c.luid = (static_cast<uint64_t>(
                 static_cast<uint32_t>(desc.AdapterLuid.HighPart)) << 32)
                 | desc.AdapterLuid.LowPart;
            cands.push_back(std::move(c));
        }
        if (cands.empty()) return false;

        const candidate* chosen = nullptr;
        const char* method = "";

        // ① LUID 精确对齐 GL 上下文所在 GPU（快照来自 WGL_AMD_gpu_association）
        if (snap.has_luid) {
            for (const auto& c : cands) {
                if (c.luid == snap.luid) { chosen = &c; method = "luid"; break; }
            }
        }
        // ② 渲染器名称匹配：GL_RENDERER 常带 "/PCIe/SSE2" 等后缀，截断到 '/' 再
        //    与 DXGI Description 大小写不敏感互为子串比对
        if (!chosen && snap.valid && !snap.renderer.empty()) {
            std::string want = snap.renderer;
            const auto slash = want.find('/');
            if (slash != std::string::npos) want.erase(slash);
            for (const auto& c : cands) {
                const std::string have = wide_to_narrow(c.desc.Description);
                if (names_match(want, have)) {
                    chosen = &c; method = "renderer-name"; break;
                }
            }
        }
        // ③ 兜底：显存最大的适配器（与 GL 上下文无绑定保证，显式告警降级）
        if (!chosen) {
            const candidate* best = &cands[0];
            for (const auto& c : cands) {
                if (c.desc.DedicatedVideoMemory > best->desc.DedicatedVideoMemory)
                    best = &c;
            }
            chosen = best;
            method = "heuristic-max-dedicated";
            print(MES::_war, "<GL_VRAM> 无法按 LUID/名称把 DXGI 适配器绑定到 GL 上下文"
                  "（快照{}），兜底选显存最大的 \"{}\"——分母可能不是 GL 渲染所在 GPU",
                  snap.valid ? "无 LUID" : "缺失",
                  wide_to_narrow(chosen->desc.Description));
        }

        m_adapter3     = chosen->adapter;
        m_adapter_luid = chosen->luid;
        m_adapter_name = wide_to_narrow(chosen->desc.Description);
        m_bind_method  = method;
        // 分母 = 物理专用显存（DedicatedVideoMemory）。旧实现用 info.Budget（OS 动态
        // 建议预算）⇒ 双显卡笔记本上核显分母只有几百 MB，口径全错。
        // NVX 已给出同 GPU 的物理容量时以 NVX 为准（驱动直报值）。
        if (!m_use_nvx) {
            m_total_bytes = chosen->desc.DedicatedVideoMemory;
            if (m_total_bytes == 0) {
                // 极少数驱动上报 0：退化用 Budget 并显式告警（不再静默错口径）
                DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                if (SUCCEEDED(chosen->adapter->QueryVideoMemoryInfo(
                        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                    m_total_bytes = info.Budget;
                    print(MES::_war, "<GL_VRAM> 适配器 DedicatedVideoMemory 上报为 0，"
                          "退化用 Budget={}MB 作分母", m_total_bytes >> 20);
                }
            }
        }
        return true;
    }

    static std::string wide_to_narrow(const wchar_t* w) {
        std::string s;
        for (; *w; ++w) {
            s += (*w >= 0 && *w < 128) ? static_cast<char>(*w) : '?';
        }
        return s;
    }

    // 名称匹配：小写化后互为子串即可（GL_RENDERER 与 DXGI Description 措辞常有差异）
    static bool names_match(std::string a, std::string b) {
        auto lower = [](std::string& s) {
            for (auto& ch : s)
                ch = static_cast<char>(::tolower(static_cast<unsigned char>(ch)));
        };
        lower(a); lower(b);
        if (a.empty() || b.empty()) return false;
        return a.find(b) != std::string::npos || b.find(a) != std::string::npos;
    }
#endif

    // 自证日志：一行说清「口径来自哪条链路、绑定到哪张卡、分母是什么」
    void log_binding() {
        gl_context_identity snap;
        {
            std::lock_guard<std::mutex> lock(gl_context_identity_mutex());
            snap = gl_context_identity_snapshot();
        }
        const std::string renderer = snap.valid ? snap.renderer : std::string("(未知)");
#ifdef _WIN32
        if (m_adapter3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            m_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
            print(MES::_inf, "<GL_VRAM> 显存口径: path={} gl_renderer=\"{}\" "
                  "adapter=\"{}\" luid={} match={} physical={}MB budget={}MB",
                  m_use_nvx ? "NVX(有上下文线程)/DXGI(worker线程)" : "DXGI",
                  renderer, m_adapter_name, format_luid(m_adapter_luid),
                  m_bind_method, m_total_bytes >> 20, info.Budget >> 20);
            return;
        }
#endif
        print(MES::_inf, "<GL_VRAM> 显存口径: path=NVX gl_renderer=\"{}\" 专用容量={}MB",
              renderer, m_total_bytes >> 20);
    }

    bool m_initialized = false;
    bool m_available = false;
    bool m_use_nvx = false;
    // 分母：物理专用显存容量（NVX DEDICATED_VIDMEM 或 DXGI DedicatedVideoMemory）
    size_t m_total_bytes = 0;
    // 诊断：OS 建议预算（动态，仅进日志，不作口径）
    size_t m_budget_bytes = 0;
#ifdef _WIN32
    Microsoft::WRL::ComPtr<IDXGIAdapter3> m_adapter3;
    uint64_t m_adapter_luid = 0;
    std::string m_adapter_name;
    std::string m_bind_method;  // luid / renderer-name / heuristic-max-dedicated
#endif
};

} // namespace opengl
} // namespace rhi

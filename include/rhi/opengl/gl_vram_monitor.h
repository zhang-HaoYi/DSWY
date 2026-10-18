// gl_vram_monitor.h - OpenGL 显存（VRAM）容量与当前使用量查询
//
// 设计要点：
//   - 优先 NVIDIA 扩展 GL_NVX_gpu_memory_info（运行时检测，不硬编码厂商）。
//     三枚举真实语义（单位均为 KB）：
//       GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX            → 专用显存总容量（基本静态）
//       GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX      → 当前可用的 dedicated+shared（非总容量！）
//       GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX    → 当前可用的 dedicated only
//     公式：已用 = DEDICATED_VIDMEM - CURRENT_AVAILABLE_VIDMEM（两边同为 dedicated 口径）。
//     口径说明：NVX 为「该 GPU 全系统 dedicated 占用」（含其他进程），非进程级；
//     与 dx12_vram_monitor（DXGI 进程级 CurrentUsage/Budget）不同，笔记本 shared 池
//     很大时若误用 TOTAL_AVAILABLE 作总容量会把 used 虚高。
//     扩展可用性用 glewIsSupported 运行时判定
//   - 扩展不可用时回退 DXGI（Windows 专用）：IDXGIAdapter3::QueryVideoMemoryInfo
//     （DXGI 1.4，DXGI_MEMORY_SEGMENT_GROUP_LOCAL）→ Budget（总容量）/ CurrentUsage（当前使用），
//     适配器选择「显存最大的非软件适配器」（笔记本场景即独显，与 GL 渲染设备一致）
//   - 查询结果缓存：总容量初始化时获取并缓存（NVX/DXGI 总量基本静态）；当前使用量
//     每次查询实时刷新（NVX 查询开销极低，DXGI 路径同样轻量）
//   - 全部不可用时 available() 返回 false，由调用方（显存缓冲池）退化为
//     「不做溢出管理」的原有行为，保证兼容与安全
//
// 依赖：GL 上下文已初始化（GLEW 就绪）后使用；header-only，惰性初始化

#pragma once

#include "glew_init.h"
#include <cstdint>

#ifdef _WIN32
#include <dxgi1_4.h>
#include <wrl/client.h>
#pragma comment(lib, "dxgi.lib")
#endif

namespace rhi {
namespace opengl {

// 显存查询器：提供总量 + 当前使用量（字节），回退链 NVX → DXGI → 不可用
class gl_vram_monitor {
public:
    gl_vram_monitor() = default;

    // 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量走缓存）
    // 返回 false 表示当前无法获取（扩展与 DXGI 回退均不可用）
    bool query_usage(size_t& total_bytes, size_t& used_bytes) {
        if (!ensure_initialized()) return false;

        if (m_use_nvx) {
            // NVX：查询「当前可用 dedicated」（KB），已用 = 缓存的 dedicated 总容量 - 可用
            // （两边同为 dedicated 口径；avail 超 total 时钳 used=0）
            GLint avail_kb = 0;
            glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &avail_kb);
            total_bytes = m_total_bytes;
            const size_t avail = (avail_kb > 0) ? static_cast<size_t>(avail_kb) * 1024 : 0;
            used_bytes = (avail < m_total_bytes) ? m_total_bytes - avail : 0;
            return true;
        }

#ifdef _WIN32
        // DXGI 回退：QueryVideoMemoryInfo 直接返回当前使用量（字节）
        if (m_adapter3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo(
                    0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
                total_bytes = info.Budget;
                used_bytes = info.CurrentUsage;
                m_total_bytes = info.Budget;  // Budget 可能随驱动动态调整，顺手刷新缓存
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
    // 惰性初始化：检测扩展 / 建立 DXGI 链路，并缓存显存总量
    bool ensure_initialized() {
        if (m_initialized) return m_available;
        m_initialized = true;

        // 1) NVIDIA 扩展 GL_NVX_gpu_memory_info：glewIsSupported 运行时检测
        if (glewIsSupported("GL_NVX_gpu_memory_info")) {
            // 缓存专用显存总容量（KB→字节）；勿用 TOTAL_AVAILABLE（那是 ded+shared 当前可用）
            GLint dedicated_kb = 0;
            glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &dedicated_kb);
            if (dedicated_kb > 0) {
                m_use_nvx = true;
                m_total_bytes = static_cast<size_t>(dedicated_kb) * 1024;
                m_available = true;
                return true;
            }
            // dedicated 查询无效 → 视 NVX 不可用，继续 DXGI 回退
        }

#ifdef _WIN32
        // 2) DXGI 回退（Windows）：枚举适配器，选显存最大的非软件适配器
        if (init_dxgi()) {
            m_available = true;
            return true;
        }
#endif
        return false;
    }

#ifdef _WIN32
    // 初始化 DXGI 查询链路：找到与 GL 渲染设备一致的独显适配器
    bool init_dxgi() {
        using Microsoft::WRL::ComPtr;

        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

        SIZE_T best_vram = 0;
        ComPtr<IDXGIAdapter3> best;
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc))) continue;
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;  // 跳过软件适配器

            ComPtr<IDXGIAdapter3> a3;
            if (FAILED(adapter.As(&a3))) continue;
            if (desc.DedicatedVideoMemory > best_vram) {
                best_vram = desc.DedicatedVideoMemory;
                best = a3;
            }
        }
        if (!best) return false;

        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (FAILED(best->QueryVideoMemoryInfo(
                0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return false;
        m_adapter3 = best;
        m_total_bytes = info.Budget;
        return true;
    }
#endif

    bool m_initialized = false;
    bool m_available = false;
    bool m_use_nvx = false;
    size_t m_total_bytes = 0;
#ifdef _WIN32
    Microsoft::WRL::ComPtr<IDXGIAdapter3> m_adapter3;
#endif
};

} // namespace opengl
} // namespace rhi

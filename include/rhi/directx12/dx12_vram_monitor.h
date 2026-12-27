// dx12_vram_monitor.h - DirectX 12 显存（VRAM）容量与当前使用量查询
//
// 对齐 gl_vram_monitor.h（OpenGL 显存监视器）的接口与职责，用 DX12 原生写法：
//   - DXGI 1.4：IDXGIAdapter3::QueryVideoMemoryInfo（DXGI_MEMORY_SEGMENT_GROUP_LOCAL）
//     → Budget（总容量）/ CurrentUsage（当前使用）
//   - 适配器选择「显存最大的非软件适配器」（笔记本场景即独显），与渲染设备一致；
//     与 GL 侧 DXGI 回退路径的选择逻辑保持一致
//   - 查询结果缓存：总容量初始化时获取并缓存（Budget 每次刷新）；当前使用量
//     每次查询实时刷新
//   - 全部不可用时 available() 返回 false，由调用方退化为「不做显存管理」的原有行为
//
// 依赖：仅需 DXGI（无需 GL 上下文）；header-only，惰性初始化。DX12 显存缓冲池
// （dx12_buffer_pool）当前不管理显存水位，本监视器供上层（如训练健康输出、
// 显存告警）独立使用。

#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include <cstdint>
#include <dxgi1_6.h>
#include <wrl/client.h>

#pragma comment(lib, "dxgi.lib")

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace directx12 {

// 显存查询器：提供总量 + 当前使用量（字节），DXGI 链路
class dx12_vram_monitor {
public:
    dx12_vram_monitor() = default;

    // 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量刷新 Budget 缓存）
    // 返回 false 表示当前无法获取（DXGI 链路不可用）
    bool query_usage(size_t& total_bytes, size_t& used_bytes) {
        if (!ensure_initialized()) return false;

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
        return false;
    }

    // 显存总量（字节）；不可用时返回 0
    size_t total_bytes() const { return m_total_bytes; }

    // 当前已用显存（字节）；不可用时返回 0
    size_t used_bytes() {
        size_t total = 0, used = 0;
        return query_usage(total, used) ? used : 0;
    }

    // 是否可获取显存信息（DXGI 链路可用）
    bool available() const { return m_available; }

private:
    // 惰性初始化：建立 DXGI 查询链路并缓存显存总量
    bool ensure_initialized() {
        if (m_initialized) return m_available;
        m_initialized = true;

        if (init_dxgi()) {
            m_available = true;
            return true;
        }
        return false;
    }

    // 初始化 DXGI 查询链路：找到显存最大的非软件适配器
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

    bool m_initialized = false;
    bool m_available = false;
    size_t m_total_bytes = 0;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> m_adapter3;
};

} // namespace directx12
} // namespace rhi

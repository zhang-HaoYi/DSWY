# gl_vram_monitor

> 模块文件：`include/rhi/opengl/gl_vram_monitor.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_vram_monitor 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_vram_monitor.h` 的职责是：定义 gl_vram_monitor 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_vram_monitor` | 显存查询器：提供总量 + 当前使用量（字节），回退链 NVX → DXGI → 不可用 | 与 `runtime::device::GpuProbe`（nvidia-smi 静态容量/设备清单）共存，不是替换 |
| `gl_context_identity` | GL 上下文身份快照（renderer / luid / luid_source），供 DXGI 适配器绑定 | 由 `gl_context::finish_initialization` 在上下文当前线程采集 |

设计要点：

- `gl_vram_monitor`：显存查询器：提供总量 + 当前使用量（字节），回退链 NVX → DXGI → 不可用；DXGI 回退侧按**快照 LUID → 渲染器名称 → 显存最大兜底**把适配器绑定到 GL 上下文真实所在 GPU，分母取**物理专用显存**（NVX `DEDICATED_VIDMEM` 或 DXGI `DedicatedVideoMemory`），`Budget` 仅进日志诊断、不作口径；采样失败（无当前上下文 / `glGetError` 非 `NO_ERROR`）一律返回 `false`，绝不伪装 `used=total`（2026-11-01 假告警根因）。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_vram_monitor.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `dxgi1_4.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_vram_monitor`

显存查询器：提供总量 + 当前使用量（字节），回退链 NVX → DXGI → 不可用

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `m_total_bytes` | `#endif bool m_initialized = false; bool m_available = false; bool m_use_nvx = false; size_t` | `0; #ifdef _WIN32 Microsoft::WRL::ComPtr<IDXGIAdapter3> m_adapter3; #endif` | 未提供说明 |

## 4. API 参考

### `gl_vram_monitor`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool query_usage(size_t& total_bytes, size_t& used_bytes)` | total_bytes: size_t&, used_bytes: size_t& | `bool` | 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量走缓存） 返回 false 表示当前无法获取（扩展与 DXGI 回退均不可用） |
| `size_t total_bytes() const` | 无 | `size_t` | 显存总量（字节） |
| `public: gl_vram_monitor() = default` | 无 | `public:` | 未提供说明 |
| `bool query_usage(size_t& total_bytes, size_t& used_bytes) { if (!ensure_initialized()) return false; if (m_use_nvx && gl_current_context_valid()) { while (glGetError() != GL_NO_ERROR) {} GLint avail_kb = 0; glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &avail_kb); if (glGetError() == GL_NO_ERROR && avail_kb >= 0) { total_bytes = m_total_bytes; const size_t avail = static_cast<size_t>(avail_kb) * 1024; used_bytes = (avail < m_total_bytes) ? m_total_bytes - avail : 0; return true; } } #ifdef _WIN32 if (m_adapter3) { DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) { total_bytes = m_total_bytes; used_bytes = info.CurrentUsage; m_budget_bytes = info.Budget; return true; } } #endif return false; }` | total_bytes: size_t&, used_bytes: size_t& | `bool` | 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量走缓存）；NVX 仅在有当前 GL 上下文且 `glGetError` 干净时采信，采样失败返回 false 不伪装 used=total；DXGI 侧分母取缓存的物理专用显存，`Budget` 只写诊断字段 |
| `glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &avail_kb)` | GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX: GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, avail_kb: & | `构造` | 未提供说明 |
| `size_t used_bytes() { size_t total = 0, used = 0; return query_usage(total, used) ? used : 0; }` | used: ) { size_t total = 0, = 0; return query_usage(total, used: used | `size_t` | 当前已用显存（字节） |
| `bool available() const { return m_available; }` | 无 | `bool` | 是否可获取显存信息（NVX 扩展或 DXGI 至少一条链路可用） |
| `private: bool ensure_initialized() { if (m_initialized) return m_available; m_initialized = true; if (glewIsSupported("GL_NVX_gpu_memory_info")) { GLint dedicated_kb = 0; glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &dedicated_kb); if (dedicated_kb > 0) { m_use_nvx = true; m_total_bytes = static_cast<size_t>(dedicated_kb) * 1024; m_available = true; return true; } } #ifdef _WIN32 if (init_dxgi()) { m_available = true; return true; } #endif return false; }` | dedicated_kb: ) { if (m_initialized) return m_available; m_initialized = true; if (glewIsSupported("GL_NVX_gpu_memory_info")) { GLint = 0; glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, m_available: &dedicated_kb); if (dedicated_kb > 0) { m_use_nvx = true; m_total_bytes = static_cast<size_t>(dedicated_kb) * 1024; = true; return true; } } #ifdef _WIN32 if (init_dxgi() | `private: bool` | 惰性初始化：检测扩展 / 建立 DXGI 链路，并缓存显存总量 |
| `glGetIntegerv(GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, &dedicated_kb)` | GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX: GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX, dedicated_kb: & | `构造` | 未提供说明 |
| `#ifdef _WIN32 bool init_dxgi() { using Microsoft::WRL::ComPtr; ComPtr<IDXGIFactory1> factory; if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false; SIZE_T best_vram = 0; ComPtr<IDXGIAdapter3> best; ComPtr<IDXGIAdapter1> adapter; for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 desc{}; if (FAILED(adapter->GetDesc1(&desc))) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue; ComPtr<IDXGIAdapter3> a3; if (FAILED(adapter.As(&a3))) continue; if (desc.DedicatedVideoMemory > best_vram) { best_vram = desc.DedicatedVideoMemory; best = a3; } } if (!best) return false; DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (FAILED(best->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return false; m_adapter3 = best; m_total_bytes = info.Budget; return true; }` | i: ) { using Microsoft::WRL::ComPtr; ComPtr<IDXGIFactory1> factory; if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false; SIZE_T best_vram = 0; ComPtr<IDXGIAdapter3> best; ComPtr<IDXGIAdapter1> adapter; for (UINT = 0; factory->EnumAdapters1(i, best: &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 desc{}; if (FAILED(adapter->GetDesc1(&desc))) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue; ComPtr<IDXGIAdapter3> a3; if (FAILED(adapter.As(&a3))) continue; if (desc.DedicatedVideoMemory > best_vram) { best_vram = desc.DedicatedVideoMemory; = a3; } } if (!best) return false; DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (FAILED(best->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) | `#ifdef _WIN32 bool` | 初始化 DXGI 查询链路：找到与 GL 渲染设备一致的独显适配器 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**为什么返回值需要逐项检查？**  
源码没有统一异常通道，失败分支通过 `false`、`nullptr` 或空对象返回。

**头文件中的默认参数是否可以省略？**  
签名中带有默认值的参数可以省略，省略后的行为等同于在调用处显式传入该默认值。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


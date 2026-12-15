# dx12_vram_monitor

> 模块文件：`include/rhi/directx12/dx12_vram_monitor.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_vram_monitor 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_vram_monitor.h` 的职责是：定义 dx12_vram_monitor 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_vram_monitor` | 显存查询器：提供总量 + 当前使用量（字节），DXGI 链路 | 与 `gl_vram_monitor` 接口一致、与 `runtime::device::GpuProbe` 共存（不是替换） |

设计要点：

- `dx12_vram_monitor`：显存查询器：提供总量 + 当前使用量（字节），DXGI 链路；适配器取「显存最大的非软件适配器」，`Budget` 作总量并随每次查询刷新缓存。
- 与 `runtime::device` 的职责边界（两者共存，不是替换）：`runtime::device::GpuProbe`（默认注册 nvidia-smi 后端）面向灵枢资源闸门/非图形场景，只给静态容量（`vram_bytes`）+ 设备清单 + 系统 RAM 可用量，**无 `used_bytes`/`usage_pct`**；本监视器保留与渲染设备一致的适配器选择与实时水位查询，供 buffer pool 溢出控制使用。`nvidia-smi` 无 LUID，用它替代本监视器会复现 2026-11-01 绑错适配器事故。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_vram_monitor.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `dxgi1_6.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class dx12_vram_monitor`

显存查询器：提供总量 + 当前使用量（字节），DXGI 链路

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `info` | `DXGI_QUERY_VIDEO_MEMORY_INFO` | `见定义` | 未提供说明 |
| `m_adapter3` | `m_adapter3` | `best` | 未提供说明 |
| `m_total_bytes` | `m_total_bytes` | `info.Budget` | Budget 可能随驱动动态调整，顺手刷新缓存 |
| `true` | `return` | `见定义` | 未提供说明 |
| `m_total_bytes` | `} bool m_initialized = false; bool m_available = false; size_t` | `0; Microsoft::WRL::ComPtr<IDXGIAdapter3> m_adapter3;` | Budget 可能随驱动动态调整，顺手刷新缓存 |

## 4. API 参考

### `dx12_vram_monitor`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool query_usage(size_t& total_bytes, size_t& used_bytes)` | total_bytes: size_t&, used_bytes: size_t& | `bool` | 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量刷新 Budget 缓存） 返回 false 表示当前无法获取（DXGI 链路不可用） |
| `size_t total_bytes() const` | 无 | `size_t` | 显存总量（字节） |
| `} if (!best) return false` | best: ! | `}` | 未提供说明 |
| `public: dx12_vram_monitor() = default` | 无 | `public:` | 未提供说明 |
| `bool query_usage(size_t& total_bytes, size_t& used_bytes) { if (!ensure_initialized()) return false; if (m_adapter3) { DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) { total_bytes = info.Budget; used_bytes = info.CurrentUsage; m_total_bytes = info.Budget; return true; } } return false; }` | total_bytes: size_t&, size_t& used_bytes) { if (!ensure_initialized()) return false; if (m_adapter3) { DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)): size_t& used_bytes) { if (!ensure_initialized()) return false; if (m_adapter3) { DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (SUCCEEDED(m_adapter3->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) | `bool` | 查询当前显存使用情况（每次调用刷新 CURRENT 使用量，总量刷新 Budget 缓存） 返回 false 表示当前无法获取（DXGI 链路不可用） |
| `size_t used_bytes() { size_t total = 0, used = 0; return query_usage(total, used) ? used : 0; }` | used: ) { size_t total = 0, = 0; return query_usage(total, used: used | `size_t` | 当前已用显存（字节） |
| `bool available() const { return m_available; }` | 无 | `bool` | 是否可获取显存信息（DXGI 链路可用） |
| `private: bool ensure_initialized() { if (m_initialized) return m_available; m_initialized = true; if (init_dxgi()) { m_available = true; return true; } return false; }` | m_initialized: ) { if (m_initialized) return m_available; = true; if (init_dxgi() | `private: bool` | 惰性初始化：建立 DXGI 查询链路并缓存显存总量 |
| `bool init_dxgi() { using Microsoft::WRL::ComPtr; ComPtr<IDXGIFactory1> factory; if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false; SIZE_T best_vram = 0; ComPtr<IDXGIAdapter3> best; ComPtr<IDXGIAdapter1> adapter; for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 desc{}; if (FAILED(adapter->GetDesc1(&desc))) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue; ComPtr<IDXGIAdapter3> a3; if (FAILED(adapter.As(&a3))) continue; if (desc.DedicatedVideoMemory > best_vram) { best_vram = desc.DedicatedVideoMemory; best = a3; } } if (!best) return false; DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (FAILED(best->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return false; m_adapter3 = best; m_total_bytes = info.Budget; return true; }` | i: ) { using Microsoft::WRL::ComPtr; ComPtr<IDXGIFactory1> factory; if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false; SIZE_T best_vram = 0; ComPtr<IDXGIAdapter3> best; ComPtr<IDXGIAdapter1> adapter; for (UINT = 0; factory->EnumAdapters1(i, best: &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 desc{}; if (FAILED(adapter->GetDesc1(&desc))) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue; ComPtr<IDXGIAdapter3> a3; if (FAILED(adapter.As(&a3))) continue; if (desc.DedicatedVideoMemory > best_vram) { best_vram = desc.DedicatedVideoMemory; = a3; } } if (!best) return false; DXGI_QUERY_VIDEO_MEMORY_INFO info{}; if (FAILED(best->QueryVideoMemoryInfo( 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) | `bool` | 初始化 DXGI 查询链路：找到显存最大的非软件适配器 |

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


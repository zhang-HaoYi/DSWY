# dx12_multi_gpu

> 模块文件：`include/rhi/directx12/dx12_multi_gpu.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_gpu_adapter、dx12_multi_gpu_enumerator、dx12_explicit_multi_gpu、linked_gpu_group、dx12_gpu_selector 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_multi_gpu.h` 的职责是：定义 dx12_gpu_adapter、dx12_multi_gpu_enumerator、dx12_explicit_multi_gpu、linked_gpu_group、dx12_gpu_selector 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_gpu_adapter` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_multi_gpu_enumerator` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_explicit_multi_gpu` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `linked_gpu_group` | device/command_queue/fence | 具体后端或调用方按接口使用 |
| `dx12_gpu_selector` | 异构交火分组检测：识别可交火设备组，供跨 GPU 共享/同步/负载分配使用 | 具体后端或调用方按接口使用 |

设计要点：

- `linked_gpu_group`：device/command_queue/fence

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_multi_gpu.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../multi_gpu.h` | 由源码声明引入 |
| `#include` | `dx12_context.h` | 由源码声明引入 |
| `#include` | `dx12_device.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `d3d12.h` | 由源码声明引入 |
| `#include` | `dxgi1_6.h` | 由源码声明引入 |
| `#include` | `wrl/client.h` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `map` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `algorithm` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class dx12_gpu_adapter`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `desc` | `DXGI_ADAPTER_DESC1` | `见定义` | 未提供说明 |
| `return` | `return` | `见定义` | 未提供说明 |
| `m_adapter` | `#endif } ComPtr<IDXGIAdapter1>` | `见定义` | 未提供说明 |
| `m_feature_level` | `D3D_FEATURE_LEVEL` | `见定义` | 未提供说明 |
| `m_info` | `gpu_adapter_info` | `见定义` | 未提供说明 |

### `class dx12_multi_gpu_enumerator`

无公开字段。

### `class dx12_explicit_multi_gpu`

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `group.node_mask |` | `group.node_mask |` | `node_bit` | 未提供说明 |

### `struct linked_gpu_group`

device/command_queue/fence

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `devices` | `std::vector<ComPtr<ID3D12Device>>` | `见定义` | 未提供说明 |
| `command_queues` | `std::vector<ComPtr<ID3D12CommandQueue>>` | `见定义` | 未提供说明 |
| `fences` | `std::vector<ComPtr<ID3D12Fence>>` | `见定义` | 每设备同步：fence（共享句柄跨设备）+ 每设备 fence value |
| `fence_values` | `std::vector<UINT64>` | `见定义` | 未提供说明 |
| `node_masks` | `std::vector<UINT>` | `见定义` | 每设备 node mask（位索引 = 组内设备序） |
| `node_mask` | `uint32_t` | `0` | 未提供说明 |
| `is_linked` | `bool` | `false` | 未提供说明 |
| `device_names` | `std::vector<std::string>` | `见定义` | 诊断/负载分配用 |

### `class dx12_gpu_selector`

异构交火分组检测：识别可交火设备组，供跨 GPU 共享/同步/负载分配使用

无公开字段。

## 4. API 参考

### `dx12_gpu_adapter`

继承关系：`public gpu_adapter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `const gpu_adapter_info& get_info() const override` | 无 | `const gpu_adapter_info&` | 未提供说明 |
| `} bool is_valid() const override { return m_adapter != nullptr` | 无 | `} bool` | 未提供说明 |
| `} backend_type get_backend_type() const override { return backend_type::directx12` | 无 | `} backend_type` | 未提供说明 |
| `} ComPtr<IDXGIAdapter1> get_dxgi_adapter() const { return m_adapter` | 无 | `} ComPtr<IDXGIAdapter1>` | 未提供说明 |
| `} void query_adapter_info() { if (!m_adapter) return` | m_adapter: ) { if (! | `} void` | 未提供说明 |
| `HRESULT hr = m_adapter->GetDesc1(&desc); if (FAILED(hr)) { print(MES::_err, "<DX12_GPU_Adapter> 获取适配器描述失败")` | _err: &desc); if (FAILED(hr)) { print(MES::, "<DX12_GPU_Adapter> 获取适配器描述失败": "<DX12_GPU_Adapter> 获取适配器描述失败" | `HRESULT hr = m_adapter->` | 未提供说明 |
| `} char name[256]; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr); m_info.name = name; m_info.description = name; m_info.vendor_id = desc.VendorId; m_info.device_id = desc.DeviceId; m_info.dedicated_video_memory = desc.DedicatedVideoMemory; m_info.dedicated_system_memory = desc.DedicatedSystemMemory; m_info.shared_system_memory = desc.SharedSystemMemory; m_info.adapter_luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32) \| static_cast<uint64_t>(desc.AdapterLuid.LowPart); m_info.is_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0; m_info.vendor = determine_vendor(desc.VendorId); query_compute_capabilities(); } gpu_vendor determine_vendor(uint32_t vendor_id)` | CP_UTF8: CP_UTF8, 0: 0, Description: desc., -1: -1, name: name, sizeof(name): sizeof(name), nullptr: nullptr, vendor: nullptr); m_info.name = name; m_info.description = name; m_info.vendor_id = desc.VendorId; m_info.device_id = desc.DeviceId; m_info.dedicated_video_memory = desc.DedicatedVideoMemory; m_info.dedicated_system_memory = desc.DedicatedSystemMemory; m_info.shared_system_memory = desc.SharedSystemMemory; m_info.adapter_luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32) \| static_cast<uint64_t>(desc.AdapterLuid.LowPart); m_info.is_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0; m_info. = determine_vendor(desc.VendorId); query_compute_capabilities(); } gpu_vendor determine_vendor(uint32_t vendor_id | `} char name[256];` | 未提供说明 |
| `void query_compute_capabilities() { ComPtr<ID3D12Device> device; HRESULT hr = D3D12CreateDevice(m_adapter.Get(), m_feature_level, IID_PPV_ARGS(&device)); if (FAILED(hr)) return; D3D12_FEATURE_DATA_D3D12_OPTIONS options = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) { m_info.max_work_group_size = 1024; } D3D12_FEATURE_DATA_ARCHITECTURE1 arch = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, &arch, sizeof(arch)))) { m_info.compute_units = 1; }` | hr: ) { ComPtr<ID3D12Device> device; HRESULT = D3D12CreateDevice(m_adapter.Get(), m_feature_level: m_feature_level, arch: IID_PPV_ARGS(&device)); if (FAILED(hr)) return; D3D12_FEATURE_DATA_D3D12_OPTIONS options = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) { m_info.max_work_group_size = 1024; } D3D12_FEATURE_DATA_ARCHITECTURE1 = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, arch: &, sizeof(arch))): sizeof(arch))) | `void` | 未提供说明 |
| `#if defined(D3D12_FEATURE_RAYTRACING_TIER) D3D12_FEATURE_DATA_RAYTRACING_TIER rt_tier =` | D3D12_FEATURE_RAYTRACING_TIER: D3D12_FEATURE_RAYTRACING_TIER | `#if` | 未提供说明 |
| `#endif #if defined(D3D12_FEATURE_MESH_SHADER_TIER) D3D12_FEATURE_DATA_MESH_SHADER_TIER ms_tier =` | D3D12_FEATURE_MESH_SHADER_TIER: D3D12_FEATURE_MESH_SHADER_TIER | `#endif #if` | 未提供说明 |
| `public: dx12_gpu_adapter(ComPtr<IDXGIAdapter1> adapter, D3D_FEATURE_LEVEL feature_level) : m_adapter(adapter), m_feature_level(feature_level) { query_adapter_info(); }` | adapter: ComPtr<IDXGIAdapter1>, D3D_FEATURE_LEVEL feature_level) : m_adapter(adapter), m_feature_level(feature_level) { query_adapter_info(: D3D_FEATURE_LEVEL feature_level) : m_adapter(adapter), m_feature_level(feature_level) { query_adapter_info( | `public:` | 未提供说明 |
| `query_adapter_info()` | 无 | `构造` | 未提供说明 |
| `std::unique_ptr<device> create_device() override { if (!m_adapter) return nullptr; ComPtr<ID3D12Device> device; HRESULT hr = D3D12CreateDevice(m_adapter.Get(), m_feature_level, IID_PPV_ARGS(&device)); if (FAILED(hr)) { print(MES::_err, "<DX12_GPU_Adapter> 创建设备失败"); return nullptr; } auto context = std::make_unique<dx12_context>(); if (!context->initialize_with_device(device)) { print(MES::_err, "<DX12_GPU_Adapter> 初始化上下文失败"); return nullptr; } return context->get_device(); }` | hr: ) override { if (!m_adapter) return nullptr; ComPtr<ID3D12Device> device; HRESULT = D3D12CreateDevice(m_adapter.Get(), m_feature_level: m_feature_level, _err: IID_PPV_ARGS(&device)); if (FAILED(hr)) { print(MES::, context: "<DX12_GPU_Adapter> 创建设备失败"); return nullptr; } auto = std::make_unique<dx12_context>(); if (!context->initialize_with_device(device)) { print(MES::_err, "<DX12_GPU_Adapter> 初始化上下文失败"); return nullptr; } return context->get_device( | `std::unique_ptr<device>` | 未提供说明 |
| `HRESULT hr = D3D12CreateDevice(m_adapter.Get(), m_feature_level, IID_PPV_ARGS(&device))` | m_adapter.Get(): m_adapter.Get(), m_feature_level: m_feature_level, IID_PPV_ARGS(&device): IID_PPV_ARGS(&device) | `HRESULT hr =` | 未提供说明 |
| `print(MES::_err, "<DX12_GPU_Adapter> 创建设备失败")` | _err: MES::, "<DX12_GPU_Adapter> 创建设备失败": "<DX12_GPU_Adapter> 创建设备失败" | `构造` | 未提供说明 |
| `print(MES::_err, "<DX12_GPU_Adapter> 初始化上下文失败")` | _err: MES::, "<DX12_GPU_Adapter> 初始化上下文失败": "<DX12_GPU_Adapter> 初始化上下文失败" | `构造` | 未提供说明 |
| `return context->get_device()` | 无 | `return context->` | 未提供说明 |
| `private: void query_adapter_info() { if (!m_adapter) return; DXGI_ADAPTER_DESC1 desc; HRESULT hr = m_adapter->GetDesc1(&desc); if (FAILED(hr)) { print(MES::_err, "<DX12_GPU_Adapter> 获取适配器描述失败"); return; } char name[256]; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr); m_info.name = name; m_info.description = name; m_info.vendor_id = desc.VendorId; m_info.device_id = desc.DeviceId; m_info.dedicated_video_memory = desc.DedicatedVideoMemory; m_info.dedicated_system_memory = desc.DedicatedSystemMemory; m_info.shared_system_memory = desc.SharedSystemMemory; m_info.adapter_luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32) \| static_cast<uint64_t>(desc.AdapterLuid.LowPart); m_info.is_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0; m_info.vendor = determine_vendor(desc.VendorId); query_compute_capabilities(); }` | vendor: ) { if (!m_adapter) return; DXGI_ADAPTER_DESC1 desc; HRESULT hr = m_adapter->GetDesc1(&desc); if (FAILED(hr)) { print(MES::_err, "<DX12_GPU_Adapter> 获取适配器描述失败"); return; } char name[256]; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr); m_info.name = name; m_info.description = name; m_info.vendor_id = desc.VendorId; m_info.device_id = desc.DeviceId; m_info.dedicated_video_memory = desc.DedicatedVideoMemory; m_info.dedicated_system_memory = desc.DedicatedSystemMemory; m_info.shared_system_memory = desc.SharedSystemMemory; m_info.adapter_luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32) \| static_cast<uint64_t>(desc.AdapterLuid.LowPart); m_info.is_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0; m_info. = determine_vendor(desc.VendorId); query_compute_capabilities( | `private: void` | 未提供说明 |
| `HRESULT hr = m_adapter->GetDesc1(&desc)` | desc: & | `HRESULT hr = m_adapter->` | 未提供说明 |
| `print(MES::_err, "<DX12_GPU_Adapter> 获取适配器描述失败")` | _err: MES::, "<DX12_GPU_Adapter> 获取适配器描述失败": "<DX12_GPU_Adapter> 获取适配器描述失败" | `构造` | 未提供说明 |
| `WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr)` | CP_UTF8: CP_UTF8, 0: 0, Description: desc., -1: -1, name: name, sizeof(name): sizeof(name), nullptr: nullptr, nullptr: nullptr | `构造` | 未提供说明 |
| `m_info.vendor = determine_vendor(desc.VendorId)` | VendorId: desc. | `m_info.vendor =` | 未提供说明 |
| `query_compute_capabilities()` | 无 | `构造` | 未提供说明 |
| `gpu_vendor determine_vendor(uint32_t vendor_id) { switch (vendor_id) { case 0x10DE: return gpu_vendor::nvidia; case 0x1002: case 0x1022: return gpu_vendor::amd; case 0x8086: case 0x8087: return gpu_vendor::intel; case 0x1414: return gpu_vendor::microsoft; case 0x5143: return gpu_vendor::qualcomm; case 0x13B5: return gpu_vendor::arm; case 0x14E4: return gpu_vendor::broadcom; default: return gpu_vendor::unknown; } }` | vendor_id: uint32_t vendor_id) { switch ( | `gpu_vendor` | 未提供说明 |
| `void query_compute_capabilities() { ComPtr<ID3D12Device> device; HRESULT hr = D3D12CreateDevice(m_adapter.Get(), m_feature_level, IID_PPV_ARGS(&device)); if (FAILED(hr)) return; D3D12_FEATURE_DATA_D3D12_OPTIONS options = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) { m_info.max_work_group_size = 1024; } D3D12_FEATURE_DATA_ARCHITECTURE1 arch = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, &arch, sizeof(arch)))) { m_info.compute_units = 1; } #if defined(D3D12_FEATURE_RAYTRACING_TIER) D3D12_FEATURE_DATA_RAYTRACING_TIER rt_tier = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_RAYTRACING_TIER, &rt_tier, sizeof(rt_tier)))) { m_info.supports_raytracing = rt_tier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED; } #endif #if defined(D3D12_FEATURE_MESH_SHADER_TIER) D3D12_FEATURE_DATA_MESH_SHADER_TIER ms_tier = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MESH_SHADER_TIER, &ms_tier, sizeof(ms_tier)))) { m_info.supports_mesh_shader = ms_tier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED; } #endif }` | hr: ) { ComPtr<ID3D12Device> device; HRESULT = D3D12CreateDevice(m_adapter.Get(), m_feature_level: m_feature_level, arch: IID_PPV_ARGS(&device)); if (FAILED(hr)) return; D3D12_FEATURE_DATA_D3D12_OPTIONS options = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options)))) { m_info.max_work_group_size = 1024; } D3D12_FEATURE_DATA_ARCHITECTURE1 = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, arch: &, ms_tier: sizeof(arch)))) { m_info.compute_units = 1; } #if defined(D3D12_FEATURE_RAYTRACING_TIER) D3D12_FEATURE_DATA_RAYTRACING_TIER rt_tier = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_RAYTRACING_TIER, &rt_tier, sizeof(rt_tier)))) { m_info.supports_raytracing = rt_tier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED; } #endif #if defined(D3D12_FEATURE_MESH_SHADER_TIER) D3D12_FEATURE_DATA_MESH_SHADER_TIER = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MESH_SHADER_TIER, &ms_tier, sizeof(ms_tier))) | `void` | 未提供说明 |

### `dx12_multi_gpu_enumerator`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static std::unique_ptr<gpu_adapter> get_warp_adapter()` | 无 | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `public: static std::vector<std::unique_ptr<gpu_adapter>> enumerate_adapters() { std::vector<std::unique_ptr<gpu_adapter>> adapters; #ifdef _DEBUG ComPtr<ID3D12Debug> debug_controller; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) { debug_controller->EnableDebugLayer(); } #endif ComPtr<IDXGIFactory4> factory; HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); if (FAILED(hr)) { print(MES::_err, "<DX12_MultiGPU> 创建DXGI工厂失败"); return adapters; } ComPtr<IDXGIAdapter1> adapter; for (UINT i = 0; DXGI_ERROR_NOT_FOUND != factory->EnumAdapters1(i, &adapter); ++i) { DXGI_ADAPTER_DESC1 desc; hr = adapter->GetDesc1(&desc); if (FAILED(hr)) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { continue; } D3D_FEATURE_LEVEL feature_levels[] = { D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 }; D3D_FEATURE_LEVEL supported_level = D3D_FEATURE_LEVEL_11_0; bool supports_d3d12 = false; for (auto level : feature_levels) { hr = D3D12CreateDevice(adapter.Get(), level, _uuidof(ID3D12Device), nullptr); if (SUCCEEDED(hr)) { supported_level = level; supports_d3d12 = true; break; } } if (supports_d3d12) { auto dx12_adapter = std::make_unique<dx12_gpu_adapter>(adapter, supported_level); adapters.push_back(std::move(dx12_adapter)); char name[256]; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr); print(MES::_inf, "<DX12_MultiGPU> 发现适配器: " + std::string(name)); } } print(MES::_inf, "<DX12_MultiGPU> 枚举完成，找到 " + std::to_string(adapters.size()) + " 个适配器"); return adapters; }` | dx12_adapter: ) { std::vector<std::unique_ptr<gpu_adapter>> adapters; #ifdef _DEBUG ComPtr<ID3D12Debug> debug_controller; if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) { debug_controller->EnableDebugLayer(); } #endif ComPtr<IDXGIFactory4> factory; HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); if (FAILED(hr)) { print(MES::_err, "<DX12_MultiGPU> 创建DXGI工厂失败"); return adapters; } ComPtr<IDXGIAdapter1> adapter; for (UINT i = 0; DXGI_ERROR_NOT_FOUND != factory->EnumAdapters1(i, &adapter); ++i) { DXGI_ADAPTER_DESC1 desc; hr = adapter->GetDesc1(&desc); if (FAILED(hr)) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { continue; } D3D_FEATURE_LEVEL feature_levels[] = { D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 }; D3D_FEATURE_LEVEL supported_level = D3D_FEATURE_LEVEL_11_0; bool supports_d3d12 = false; for (auto level : feature_levels) { hr = D3D12CreateDevice(adapter.Get(), level, _uuidof(ID3D12Device), nullptr); if (SUCCEEDED(hr)) { supported_level = level; supports_d3d12 = true; break; } } if (supports_d3d12) { auto = std::make_unique<dx12_gpu_adapter>(adapter, supported_level); adapters.push_back(std::move(dx12_adapter)); char name[256]; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr); print(MES::_inf, "<DX12_MultiGPU> 发现适配器: " + std::string(name)); } } print(MES::_inf, "<DX12_MultiGPU> 枚举完成，找到 " + std::to_string(adapters.size()) + " 个适配器" | `public: static std::vector<std::unique_ptr<gpu_adapter>>` | 未提供说明 |
| `debug_controller->EnableDebugLayer()` | 无 | `debug_controller->` | 未提供说明 |
| `HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory))` | IID_PPV_ARGS(&factory): IID_PPV_ARGS(&factory) | `HRESULT hr =` | 未提供说明 |
| `print(MES::_err, "<DX12_MultiGPU> 创建DXGI工厂失败")` | _err: MES::, "<DX12_MultiGPU> 创建DXGI工厂失败": "<DX12_MultiGPU> 创建DXGI工厂失败" | `构造` | 未提供说明 |
| `DXGI_ERROR_NOT_FOUND != factory->EnumAdapters1(i, &adapter)` | i: i, adapter: & | `DXGI_ERROR_NOT_FOUND != factory->` | 未提供说明 |
| `hr = adapter->GetDesc1(&desc)` | desc: & | `hr = adapter->` | 未提供说明 |
| `hr = D3D12CreateDevice(adapter.Get(), level, _uuidof(ID3D12Device), nullptr)` | adapter.Get(): adapter.Get(), level: level, _uuidof(ID3D12Device): _uuidof(ID3D12Device), nullptr: nullptr | `hr =` | 未提供说明 |
| `adapters.push_back(std::move(dx12_adapter))` | std::move(dx12_adapter): std::move(dx12_adapter) | `adapters.` | 未提供说明 |
| `WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr)` | CP_UTF8: CP_UTF8, 0: 0, Description: desc., -1: -1, name: name, sizeof(name): sizeof(name), nullptr: nullptr, nullptr: nullptr | `构造` | 未提供说明 |
| `print(MES::_inf, "<DX12_MultiGPU> 发现适配器: " + std::string(name))` | _inf: MES::, "<DX12_MultiGPU> 发现适配器: " + std::string(name): "<DX12_MultiGPU> 发现适配器: " + std::string(name) | `构造` | 未提供说明 |
| `print(MES::_inf, "<DX12_MultiGPU> 枚举完成，找到 " + std::to_string(adapters.size()) + " 个适配器")` | _inf: MES::, "<DX12_MultiGPU> 枚举完成，找到 " + std::to_string(adapters.size()) + " 个适配器": "<DX12_MultiGPU> 枚举完成，找到 " + std::to_string(adapters.size()) + " 个适配器" | `构造` | 未提供说明 |
| `static std::unique_ptr<gpu_adapter> get_warp_adapter() { ComPtr<IDXGIFactory4> factory; HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); if (FAILED(hr)) return nullptr; ComPtr<IDXGIAdapter1> warp_adapter; hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter)); if (FAILED(hr)) { print(MES::_err, "<DX12_MultiGPU> 获取WARP适配器失败"); return nullptr; } print(MES::_inf, "<DX12_MultiGPU> 使用WARP软件渲染器"); return std::make_unique<dx12_gpu_adapter>(warp_adapter, D3D_FEATURE_LEVEL_11_0); }` | hr: ) { ComPtr<IDXGIFactory4> factory; HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)); if (FAILED(hr)) return nullptr; ComPtr<IDXGIAdapter1> warp_adapter; = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter)); if (FAILED(hr)) { print(MES::_err, "<DX12_MultiGPU> 获取WARP适配器失败"); return nullptr; } print(MES::_inf, "<DX12_MultiGPU> 使用WARP软件渲染器"); return std::make_unique<dx12_gpu_adapter>(warp_adapter, D3D_FEATURE_LEVEL_11_0 | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter))` | IID_PPV_ARGS(&warp_adapter): IID_PPV_ARGS(&warp_adapter) | `hr = factory->` | 未提供说明 |
| `print(MES::_err, "<DX12_MultiGPU> 获取WARP适配器失败")` | _err: MES::, "<DX12_MultiGPU> 获取WARP适配器失败": "<DX12_MultiGPU> 获取WARP适配器失败" | `构造` | 未提供说明 |
| `print(MES::_inf, "<DX12_MultiGPU> 使用WARP软件渲染器")` | _inf: MES::, "<DX12_MultiGPU> 使用WARP软件渲染器": "<DX12_MultiGPU> 使用WARP软件渲染器" | `构造` | 未提供说明 |
| `static std::unique_ptr<gpu_adapter> get_best_adapter() { auto adapters = enumerate_adapters(); if (adapters.empty()) { return get_warp_adapter(); } size_t best_idx = 0; size_t max_vram = 0; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); if (info.dedicated_video_memory > max_vram) { max_vram = info.dedicated_video_memory; best_idx = i; } } print(MES::_inf, "<DX12_MultiGPU> 选择最佳适配器: " + adapters[best_idx]->get_info().name); return std::move(adapters[best_idx]); }` | best_idx: ) { auto adapters = enumerate_adapters(); if (adapters.empty()) { return get_warp_adapter(); } size_t best_idx = 0; size_t max_vram = 0; for (size_t i = 0; i < adapters.size(); ++i) { const auto& info = adapters[i]->get_info(); if (info.dedicated_video_memory > max_vram) { max_vram = info.dedicated_video_memory; = i; } } print(MES::_inf, "<DX12_MultiGPU> 选择最佳适配器: " + adapters[best_idx]->get_info().name); return std::move(adapters[best_idx] | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `auto adapters = enumerate_adapters()` | 无 | `auto adapters =` | 未提供说明 |
| `i < adapters.size()` | 无 | `i < adapters.` | 未提供说明 |
| `const auto& info = adapters[i]->get_info()` | 无 | `const auto& info = adapters[i]->` | 未提供说明 |
| `print(MES::_inf, "<DX12_MultiGPU> 选择最佳适配器: " + adapters[best_idx]->get_info().name)` | _inf: MES::, name: "<DX12_MultiGPU> 选择最佳适配器: " + adapters[best_idx]->get_info(). | `构造` | 未提供说明 |
| `return std::move(adapters[best_idx])` | adapters: adapters[best_idx] | `return` | 未提供说明 |

### `dx12_explicit_multi_gpu`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `; static bool check_cross_gpu_support(ID3D12Device* device1, ID3D12Device* device2)` | device1: ID3D12Device*, device2: ID3D12Device* | `; static bool` | 检测跨 GPU 支持：异构交火下任意两台设备均可通过共享句柄交火 |
| `group.devices.push_back(device)` | device: device | `group.devices.` | 未提供说明 |
| `group.command_queues.push_back(queue)` | queue: queue | `group.command_queues.` | 未提供说明 |
| `group.fences.push_back(fence)` | fence: fence | `group.fences.` | 未提供说明 |
| `group.fence_values.push_back(1)` | 1: 1 | `group.fence_values.` | 未提供说明 |
| `group.node_masks.push_back(node_bit)` | node_bit: node_bit | `group.node_masks.` | 未提供说明 |
| `node_bit <<= 1; group.device_names.push_back(adapter->get_info().name); print(MES::_inf, "<DX12_Crossfire> 组内设备[` | name: adapter->get_info(). | `node_bit <<= 1; group.device_names.` | 未提供说明 |
| `size_t device_count() const { return devices.size(); }` | ) const { return devices.size(: ) const { return devices.size( | `size_t` | 组内设备数 |
| `return devices.size()` | 无 | `return devices.` | 组内设备数 |
| `bool is_single() const { return devices.size() <= 1; }` | ) const { return devices.size(: ) const { return devices.size( | `bool` | 是否仅单设备（单卡模式） |
| `static bool check_cross_gpu_support(ID3D12Device* device1, ID3D12Device* device2) { if (!device1 \|\| !device2) return false; return true; }` | device1: ID3D12Device*, device2: ID3D12Device* device2) { if (!device1 \|\| ! | `bool` | 检测跨 GPU 支持：异构交火下任意两台设备均可通过共享句柄交火 |
| `static std::vector<linked_gpu_group> detect_linked_groups() { std::vector<linked_gpu_group> groups; auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); if (adapters.empty()) return groups; std::map<std::pair<uint32_t, uint32_t>, std::vector<std::unique_ptr<gpu_adapter>>> by_model; for (auto& adapter : adapters) { const auto& info = adapter->get_info(); by_model[{info.vendor_id, info.device_id}].push_back(std::move(adapter)); } for (auto& [model_key, model_adapters] : by_model) { linked_gpu_group group; uint32_t node_bit = 1; for (auto& adapter : model_adapters) { auto* dx12_adapter = dynamic_cast<dx12_gpu_adapter*>(adapter.get()); if (!dx12_adapter) continue; ComPtr<ID3D12Device> device; if (FAILED(D3D12CreateDevice(dx12_adapter->get_dxgi_adapter().Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) continue; D3D12_COMMAND_QUEUE_DESC queue_desc = {}; queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE; ComPtr<ID3D12CommandQueue> queue; if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) continue; ComPtr<ID3D12Fence> fence; if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)))) continue; group.devices.push_back(device); group.command_queues.push_back(queue); group.fences.push_back(fence); group.fence_values.push_back(1); group.node_masks.push_back(node_bit); group.node_mask \|= node_bit; node_bit <<= 1; group.device_names.push_back(adapter->get_info().name); print(MES::_inf, "<DX12_Crossfire> 组内设备[{}]: {} (node_mask=0x{:X})", group.devices.size() - 1, adapter->get_info().name, node_bit >> 1); } group.is_linked = group.devices.size() > 1; if (!group.devices.empty()) { groups.push_back(std::move(group)); } } print(MES::_inf, "<DX12_Crossfire> 分组完成，共 {} 组（交火组 {} 组）", groups.size(), std::count_if(groups.begin(), groups.end(), [](const linked_gpu_group& g) { return g.is_linked; })); return groups; }` | adapters: ) { std::vector<linked_gpu_group> groups; auto = dx12_multi_gpu_enumerator::enumerate_adapters(); if (adapters.empty()) return groups; std::map<std::pair<uint32_t, uint32_t>, info: std::vector<std::unique_ptr<gpu_adapter>>> by_model; for (auto& adapter : adapters) { const auto& = adapter->get_info(); by_model[{info.vendor_id, info.device_id}].push_back(std::move(adapter)); } for (auto& [model_key, dx12_adapter: model_adapters] : by_model) { linked_gpu_group group; uint32_t node_bit = 1; for (auto& adapter : model_adapters) { auto* = dynamic_cast<dx12_gpu_adapter*>(adapter.get()); if (!dx12_adapter) continue; ComPtr<ID3D12Device> device; if (FAILED(D3D12CreateDevice(dx12_adapter->get_dxgi_adapter().Get(), D3D_FEATURE_LEVEL_11_0: D3D_FEATURE_LEVEL_11_0, is_linked: IID_PPV_ARGS(&device)))) continue; D3D12_COMMAND_QUEUE_DESC queue_desc = {}; queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE; ComPtr<ID3D12CommandQueue> queue; if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) continue; ComPtr<ID3D12Fence> fence; if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)))) continue; group.devices.push_back(device); group.command_queues.push_back(queue); group.fences.push_back(fence); group.fence_values.push_back(1); group.node_masks.push_back(node_bit); group.node_mask \|= node_bit; node_bit <<= 1; group.device_names.push_back(adapter->get_info().name); print(MES::_inf, "<DX12_Crossfire> 组内设备[{}]: {} (node_mask=0x{:X})", group.devices.size() - 1, adapter->get_info().name, node_bit >> 1); } group. = group.devices.size() > 1; if (!group.devices.empty()) { groups.push_back(std::move(group)); } } print(MES::_inf, "<DX12_Crossfire> 分组完成，共 {} 组（交火组 {} 组）", groups.size(), std::count_if(groups.begin(), groups.end(), [](const linked_gpu_group& g) { return g.is_linked; }) | `std::vector<linked_gpu_group>` | 异构交火分组检测：枚举全部适配器，按「厂商 + 设备 ID」分组， 每组内的异构设备各自创建 device/queue/fence，并分配 node mask |
| `auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters()` | 无 | `auto adapters =` | 未提供说明 |
| `const auto& info = adapter->get_info()` | 无 | `const auto& info = adapter->` | 未提供说明 |
| `].push_back(std::move(adapter))` | std::move(adapter): std::move(adapter) | `].` | 未提供说明 |
| `print(MES::_inf, "<DX12_Crossfire> 组内设备[{}]: {} (node_mask=0x{:X})", group.devices.size() - 1, adapter->get_info().name, node_bit >> 1)` | _inf: MES::, node_mask: "<DX12_Crossfire> 组内设备[{}]: {} ( = 0x{:X})", group.devices.size() - 1: group.devices.size() - 1, adapter->get_info().name, node_bit >> 1: adapter->get_info().name, node_bit >> 1 | `构造` | 未提供说明 |
| `groups.push_back(std::move(group))` | std::move(group): std::move(group) | `groups.` | 未提供说明 |
| `print(MES::_inf, "<DX12_Crossfire> 分组完成，共 {} 组（交火组 {} 组）", groups.size(), std::count_if(groups.begin(), groups.end(), [](const linked_gpu_group& g) { return g.is_linked; }))` | _inf: MES::, "<DX12_Crossfire> 分组完成，共 {} 组（交火组 {} 组）": "<DX12_Crossfire> 分组完成，共 {} 组（交火组 {} 组）", groups.size(): groups.size(), std::count_if(groups.begin(), groups.end(), [](const linked_gpu_group& g) { return g.is_linked; }): std::count_if(groups.begin(), groups.end(), [](const linked_gpu_group& g) { return g.is_linked; }) | `构造` | 未提供说明 |
| `static bool create_shared_resource(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc, ComPtr<ID3D12Resource>& resource, HANDLE& shared_handle) { if (!device) return false; D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = D3D12_HEAP_TYPE_DEFAULT; heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_ALLOCATION_INFO alloc_info = device->GetResourceAllocationInfo(0, 1, &desc); D3D12_HEAP_DESC heap_desc = {}; heap_desc.SizeInBytes = alloc_info.SizeInBytes; heap_desc.Properties = heap_props; heap_desc.Alignment = alloc_info.Alignment; heap_desc.Flags = D3D12_HEAP_FLAG_SHARED; ComPtr<ID3D12Heap> heap; HRESULT hr = device->CreateHeap(&heap_desc, IID_PPV_ARGS(&heap)); if (FAILED(hr)) return false; hr = device->CreatePlacedResource(heap.Get(), 0, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource)); if (FAILED(hr)) return false; hr = device->CreateSharedHandle(resource.Get(), nullptr, GENERIC_ALL, nullptr, &shared_handle); if (FAILED(hr)) return false; return true; }` | device: ID3D12Device*, desc: const D3D12_RESOURCE_DESC&, resource: ComPtr<ID3D12Resource>&, hr: HANDLE& shared_handle) { if (!device) return false; D3D12_HEAP_PROPERTIES heap_props = {}; heap_props.Type = D3D12_HEAP_TYPE_DEFAULT; heap_props.CreationNodeMask = 1; heap_props.VisibleNodeMask = 1; D3D12_RESOURCE_ALLOCATION_INFO alloc_info = device->GetResourceAllocationInfo(0, 1, &desc); D3D12_HEAP_DESC heap_desc = {}; heap_desc.SizeInBytes = alloc_info.SizeInBytes; heap_desc.Properties = heap_props; heap_desc.Alignment = alloc_info.Alignment; heap_desc.Flags = D3D12_HEAP_FLAG_SHARED; ComPtr<ID3D12Heap> heap; HRESULT hr = device->CreateHeap(&heap_desc, IID_PPV_ARGS(&heap)); if (FAILED(hr)) return false; hr = device->CreatePlacedResource(heap.Get(), 0, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource)); if (FAILED(hr)) return false; = device->CreateSharedHandle(resource.Get(), nullptr, GENERIC_ALL, nullptr, &shared_handle); if (FAILED(hr) | `bool` | ---- 跨设备共享资源（异构交火核心：共享堆 + 共享句柄）---- |
| `D3D12_RESOURCE_ALLOCATION_INFO alloc_info = device->GetResourceAllocationInfo(0, 1, &desc)` | 0: 0, 1: 1, desc: & | `D3D12_RESOURCE_ALLOCATION_INFO alloc_info = device->` | 未提供说明 |
| `HRESULT hr = device->CreateHeap(&heap_desc, IID_PPV_ARGS(&heap))` | heap_desc: &, IID_PPV_ARGS(&heap): IID_PPV_ARGS(&heap) | `HRESULT hr = device->` | 未提供说明 |
| `hr = device->CreatePlacedResource(heap.Get(), 0, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource))` | heap.Get(): heap.Get(), 0: 0, desc: &, D3D12_RESOURCE_STATE_COMMON: D3D12_RESOURCE_STATE_COMMON, nullptr: nullptr, IID_PPV_ARGS(&resource): IID_PPV_ARGS(&resource) | `hr = device->` | 未提供说明 |
| `hr = device->CreateSharedHandle(resource.Get(), nullptr, GENERIC_ALL, nullptr, &shared_handle)` | resource.Get(): resource.Get(), nullptr: nullptr, GENERIC_ALL: GENERIC_ALL, nullptr: nullptr, shared_handle: & | `hr = device->` | 未提供说明 |
| `static bool open_shared_resource(ID3D12Device* device, HANDLE shared_handle, ComPtr<ID3D12Resource>& resource) { if (!device) return false; HRESULT hr = device->OpenSharedHandle(shared_handle, IID_PPV_ARGS(&resource)); return SUCCEEDED(hr); }` | device: ID3D12Device*, shared_handle: HANDLE, hr: ComPtr<ID3D12Resource>& resource) { if (!device) return false; HRESULT = device->OpenSharedHandle(shared_handle, IID_PPV_ARGS(&resource)); return SUCCEEDED(hr | `bool` | 未提供说明 |
| `HRESULT hr = device->OpenSharedHandle(shared_handle, IID_PPV_ARGS(&resource))` | shared_handle: shared_handle, IID_PPV_ARGS(&resource): IID_PPV_ARGS(&resource) | `HRESULT hr = device->` | 未提供说明 |
| `return SUCCEEDED(hr)` | hr: hr | `return` | 未提供说明 |
| `static bool create_shared_fence(ID3D12Device* device, ComPtr<ID3D12Fence>& fence, HANDLE& shared_handle) { if (!device) return false; if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)))) return false; if (FAILED(device->CreateSharedHandle(fence.Get(), nullptr, GENERIC_ALL, nullptr, &shared_handle))) { return false; } return true; }` | device: ID3D12Device*, fence: ComPtr<ID3D12Fence>&, HANDLE& shared_handle) { if (!device) return false; if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)))) return false; if (FAILED(device->CreateSharedHandle(fence.Get(): HANDLE& shared_handle) { if (!device) return false; if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence)))) return false; if (FAILED(device->CreateSharedHandle(fence.Get(), nullptr: nullptr, GENERIC_ALL: GENERIC_ALL, nullptr: nullptr, &shared_handle)): &shared_handle)) | `bool` | 在组内任一设备创建可跨设备共享的 fence，返回共享句柄 |
| `static bool open_shared_fence(ID3D12Device* device, HANDLE shared_handle, ComPtr<ID3D12Fence>& fence) { if (!device) return false; return SUCCEEDED(device->OpenSharedHandle(shared_handle, IID_PPV_ARGS(&fence))); }` | device: ID3D12Device*, shared_handle: HANDLE, shared_handle: ComPtr<ID3D12Fence>& fence) { if (!device) return false; return SUCCEEDED(device->OpenSharedHandle(, IID_PPV_ARGS(&fence)): IID_PPV_ARGS(&fence)) | `bool` | 在另一台异构设备上打开共享 fence（用于跨设备 wait/signal） |
| `return SUCCEEDED(device->OpenSharedHandle(shared_handle, IID_PPV_ARGS(&fence)))` | shared_handle: device->OpenSharedHandle(, IID_PPV_ARGS(&fence)): IID_PPV_ARGS(&fence)) | `return` | 未提供说明 |
| `static bool wait_device_fence(linked_gpu_group& group, size_t dev_index, DWORD timeout_ms = 5000) { if (dev_index >= group.devices.size() \|\| !group.fences[dev_index]) return false; ID3D12Fence* fence = group.fences[dev_index].Get(); const UINT64 value = group.fence_values[dev_index]; if (fence->GetCompletedValue() >= value) return true; HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr); if (!event) return false; fence->SetEventOnCompletion(value, event); DWORD ret = WaitForSingleObject(event, timeout_ms); CloseHandle(event); return ret == WAIT_OBJECT_0; }` | group: linked_gpu_group&, dev_index: size_t, ret: DWORD timeout_ms = 5000) { if (dev_index >= group.devices.size() \|\| !group.fences[dev_index]) return false; ID3D12Fence* fence = group.fences[dev_index].Get(); const UINT64 value = group.fence_values[dev_index]; if (fence->GetCompletedValue() >= value) return true; HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr); if (!event) return false; fence->SetEventOnCompletion(value, event); DWORD = WaitForSingleObject(event, timeout_ms); CloseHandle(event | `bool` | 等待指定设备的 fence 完成（等待主设备/从设备的 GPU 工作） |
| `ID3D12Fence* fence = group.fences[dev_index].Get()` | 无 | `ID3D12Fence* fence = group.fences[dev_index].` | 未提供说明 |
| `HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr)` | nullptr: nullptr, FALSE: FALSE, FALSE: FALSE, nullptr: nullptr | `HANDLE event =` | 未提供说明 |
| `fence->SetEventOnCompletion(value, event)` | value: value, event: event | `fence->` | 未提供说明 |
| `DWORD ret = WaitForSingleObject(event, timeout_ms)` | event: event, timeout_ms: timeout_ms | `DWORD ret =` | 未提供说明 |
| `CloseHandle(event)` | event: event | `构造` | 未提供说明 |
| `static bool signal_device_fence(linked_gpu_group& group, size_t dev_index) { if (dev_index >= group.devices.size() \|\| !group.command_queues[dev_index] \|\| !group.fences[dev_index]) return false; HRESULT hr = group.command_queues[dev_index]->Signal( group.fences[dev_index].Get(), group.fence_values[dev_index]); return SUCCEEDED(hr); }` | group: linked_gpu_group&, hr: size_t dev_index) { if (dev_index >= group.devices.size() \|\| !group.command_queues[dev_index] \|\| !group.fences[dev_index]) return false; HRESULT = group.command_queues[dev_index]->Signal( group.fences[dev_index].Get(), group.fence_values[dev_index]); return SUCCEEDED(hr | `bool` | 信号指定设备的 fence（提交后调用，推进 fence value） |
| `HRESULT hr = group.command_queues[dev_index]->Signal( group.fences[dev_index].Get(), group.fence_values[dev_index])` | group.fences[dev_index].Get(): group.fences[dev_index].Get(), fence_values: group.fence_values[dev_index] | `HRESULT hr = group.command_queues[dev_index]->` | 未提供说明 |
| `static bool wait_for_other_device(linked_gpu_group& group, size_t waiter, size_t producer, DWORD timeout_ms = 5000) { if (waiter >= group.devices.size() \|\| producer >= group.devices.size()) return false; ID3D12Fence* producer_fence = group.fences[producer].Get(); const UINT64 value = group.fence_values[producer] - 1; HRESULT hr = group.command_queues[waiter]->Wait(producer_fence, value); return SUCCEEDED(hr); }` | group: linked_gpu_group&, waiter: size_t, producer: size_t, hr: DWORD timeout_ms = 5000) { if (waiter >= group.devices.size() \|\| producer >= group.devices.size()) return false; ID3D12Fence* producer_fence = group.fences[producer].Get(); const UINT64 value = group.fence_values[producer] - 1; HRESULT = group.command_queues[waiter]->Wait(producer_fence, value); return SUCCEEDED(hr | `bool` | 跨设备依赖：从设备执行前，等待主设备 fence 完成（保证从设备读主设备输出） |
| `HRESULT hr = group.command_queues[waiter]->Wait(producer_fence, value)` | producer_fence: producer_fence, value: value | `HRESULT hr = group.command_queues[waiter]->` | 从设备队列等待主设备 fence（跨设备队列同步） |
| `static std::vector<uint32_t> distribute_work_by_vram(const linked_gpu_group& group, uint32_t total_units) { std::vector<uint32_t> result(group.devices.size(), 0); if (group.devices.empty() \|\| total_units == 0) return result; std::vector<SIZE_T> vram(group.devices.size(), 0); SIZE_T total_vram = 0; { ComPtr<IDXGIFactory1> factory; if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { ComPtr<IDXGIAdapter1> adapter; for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 desc{}; if (FAILED(adapter->GetDesc1(&desc))) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue; vram[0] = std::max<SIZE_T>(vram[0], desc.DedicatedVideoMemory); } } for (auto& v : vram) { if (v == 0) v = 1; total_vram += v; } } uint32_t allocated = 0; for (size_t i = 0; i < group.devices.size(); ++i) { if (i + 1 == group.devices.size()) { result[i] = total_units - allocated; } else { result[i] = static_cast<uint32_t>( (static_cast<uint64_t>(total_units) * vram[i]) / total_vram); allocated += result[i]; } } return result; }` | group: const linked_gpu_group&, uint32_t total_units) { std::vector<uint32_t> result(group.devices.size(): uint32_t total_units) { std::vector<uint32_t> result(group.devices.size(), 0); if (group.devices.empty() \|\| total_units =: 0); if (group.devices.empty() \|\| total_units = = 0) return result; std::vector<SIZE_T> vram(group.devices.size(), i: 0); SIZE_T total_vram = 0; { ComPtr<IDXGIFactory1> factory; if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { ComPtr<IDXGIAdapter1> adapter; for (UINT = 0; factory->EnumAdapters1(i, result: &adapter) != DXGI_ERROR_NOT_FOUND; ++i) { DXGI_ADAPTER_DESC1 desc{}; if (FAILED(adapter->GetDesc1(&desc))) continue; if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue; vram[0] = std::max<SIZE_T>(vram[0], desc.DedicatedVideoMemory); } } for (auto& v : vram) { if (v == 0) v = 1; total_vram += v; } } uint32_t allocated = 0; for (size_t i = 0; i < group.devices.size(); ++i) { if (i + 1 == group.devices.size()) { result[i] = total_units - allocated; } else { result[i] = static_cast<uint32_t>( (static_cast<uint64_t>(total_units) * vram[i]) / total_vram | `std::vector<uint32_t>` | 输入：总工作单元数（如 batch 数），按每设备显存比例分配（若未知显存则均分） 返回：每设备应承担的工作单元数，索引与 group.devices 对应 |
| `std::vector<uint32_t> result(group.devices.size(), 0)` | group.devices.size(): group.devices.size(), 0: 0 | `std::vector<uint32_t>` | 未提供说明 |
| `std::vector<SIZE_T> vram(group.devices.size(), 0)` | group.devices.size(): group.devices.size(), 0: 0 | `std::vector<SIZE_T>` | 查询每设备显存（DXGI adapter desc） |

### `linked_gpu_group`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `size_t device_count() const` | 无 | `size_t` | 组内设备数 |
| `bool is_single() const` | 无 | `bool` | 是否仅单设备（单卡模式） |
| `size_t device_count() const { return devices.size(); }` | ) const { return devices.size(: ) const { return devices.size( | `size_t` | 组内设备数 |
| `return devices.size()` | 无 | `return devices.` | 组内设备数 |
| `bool is_single() const { return devices.size() <= 1; }` | ) const { return devices.size(: ) const { return devices.size( | `bool` | 是否仅单设备（单卡模式） |

### `dx12_gpu_selector`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static gpu_adapter_info get_gpu_info_by_index(uint32_t index)` | index: uint32_t | `gpu_adapter_info` | 未提供说明 |
| `static std::unique_ptr<device> create_device_for_adapter(gpu_adapter* adapter)` | adapter: gpu_adapter* | `std::unique_ptr<device>` | 未提供说明 |
| `static void print_gpu_list()` | 无 | `void` | 未提供说明 |
| `public: static std::vector<gpu_adapter_info> get_all_gpu_info() { std::vector<gpu_adapter_info> infos; auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (const auto& adapter : adapters) { infos.push_back(adapter->get_info()); } return infos; }` | adapters: ) { std::vector<gpu_adapter_info> infos; auto = dx12_multi_gpu_enumerator::enumerate_adapters(); for (const auto& adapter : adapters) { infos.push_back(adapter->get_info() | `public: static std::vector<gpu_adapter_info>` | 未提供说明 |
| `auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters()` | 无 | `auto adapters =` | 未提供说明 |
| `infos.push_back(adapter->get_info())` | adapter->get_info(): adapter->get_info() | `infos.` | 未提供说明 |
| `static gpu_adapter_info get_gpu_info_by_index(uint32_t index) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); if (index < adapters.size()) { return adapters[index]->get_info(); } return gpu_adapter_info{}; }` | adapters: uint32_t index) { auto = dx12_multi_gpu_enumerator::enumerate_adapters(); if (index < adapters.size()) { return adapters[index]->get_info( | `gpu_adapter_info` | 未提供说明 |
| `return adapters[index]->get_info()` | 无 | `return adapters[index]->` | 未提供说明 |
| `static std::unique_ptr<gpu_adapter> get_adapter_by_luid(uint64_t luid) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (auto& adapter : adapters) { if (adapter->get_info().adapter_luid == luid) { return std::move(adapter); } } return nullptr; }` | uint64_t luid) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (auto& adapter : adapters) { if (adapter->get_info().adapter_luid =: uint64_t luid) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (auto& adapter : adapters) { if (adapter->get_info().adapter_luid = = luid) { return std::move(adapter | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `return std::move(adapter)` | adapter: adapter | `return` | 未提供说明 |
| `static std::unique_ptr<gpu_adapter> get_adapter_by_name(const std::string& name) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (auto& adapter : adapters) { if (adapter->get_info().name.find(name) != std::string::npos) { return std::move(adapter); } } return nullptr; }` | const std::string& name) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (auto& adapter : adapters) { if (adapter->get_info().name.find(name) !: const std::string& name) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); for (auto& adapter : adapters) { if (adapter->get_info().name.find(name) ! = std::string::npos) { return std::move(adapter | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `static std::unique_ptr<device> create_device_for_adapter(gpu_adapter* adapter) { if (!adapter) return nullptr; return adapter->create_device(); }` | gpu_adapter* adapter) { if (!adapter) return nullptr; return adapter->create_device(: gpu_adapter* adapter) { if (!adapter) return nullptr; return adapter->create_device( | `std::unique_ptr<device>` | 未提供说明 |
| `return adapter->create_device()` | 无 | `return adapter->` | 未提供说明 |
| `static std::unique_ptr<device> create_device_for_selected_gpu() { auto& manager = multi_gpu_manager::instance(); auto& selector = gpu_selector::instance(); if (!selector.is_gpu_selected()) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); auto result = selector.select_gpu(adapters); if (!result.success) { print(MES::_err, "<DX12_GPU_Selector> GPU选择失败"); return nullptr; } } auto* selected_adapter = manager.get_selected_adapter(); if (!selected_adapter) { print(MES::_err, "<DX12_GPU_Selector> 获取选中适配器失败"); return nullptr; } return selected_adapter->create_device(); }` | result: ) { auto& manager = multi_gpu_manager::instance(); auto& selector = gpu_selector::instance(); if (!selector.is_gpu_selected()) { auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters(); auto = selector.select_gpu(adapters); if (!result.success) { print(MES::_err, selected_adapter: "<DX12_GPU_Selector> GPU选择失败"); return nullptr; } } auto* = manager.get_selected_adapter(); if (!selected_adapter) { print(MES::_err, "<DX12_GPU_Selector> 获取选中适配器失败"); return nullptr; } return selected_adapter->create_device(: "<DX12_GPU_Selector> 获取选中适配器失败"); return nullptr; } return selected_adapter->create_device( | `std::unique_ptr<device>` | 未提供说明 |
| `auto& manager = multi_gpu_manager::instance()` | 无 | `auto& manager =` | 未提供说明 |
| `auto& selector = gpu_selector::instance()` | 无 | `auto& selector =` | 未提供说明 |
| `auto result = selector.select_gpu(adapters)` | adapters: adapters | `auto result = selector.` | 未提供说明 |
| `print(MES::_err, "<DX12_GPU_Selector> GPU选择失败")` | _err: MES::, "<DX12_GPU_Selector> GPU选择失败": "<DX12_GPU_Selector> GPU选择失败" | `构造` | 未提供说明 |
| `auto* selected_adapter = manager.get_selected_adapter()` | 无 | `auto* selected_adapter = manager.` | 未提供说明 |
| `print(MES::_err, "<DX12_GPU_Selector> 获取选中适配器失败")` | _err: MES::, "<DX12_GPU_Selector> 获取选中适配器失败": "<DX12_GPU_Selector> 获取选中适配器失败" | `构造` | 未提供说明 |
| `static void print_gpu_list() { auto infos = get_all_gpu_info(); print(MES::_inf, "<DX12_GPU_Selector> 可用GPU列表:"); for (size_t i = 0; i < infos.size(); ++i) { const auto& info = infos[i]; print(MES::_inf, " [" + std::to_string(i) + "] " + info.name); print(MES::_inf, " 显存: " + std::to_string(info.dedicated_video_memory / (1024 * 1024)) + " MB"); print(MES::_inf, " 厂商: " + vendor_to_string(info.vendor)); print(MES::_inf, " 光线追踪: " + std::string(info.supports_raytracing ? "支持" : "不支持")); print(MES::_inf, " 网格着色器: " + std::string(info.supports_mesh_shader ? "支持" : "不支持")); } }` | infos: ) { auto = get_all_gpu_info(); print(MES::_inf, info: "<DX12_GPU_Selector> 可用GPU列表:"); for (size_t i = 0; i < infos.size(); ++i) { const auto& = infos[i]; print(MES::_inf, " [" + std::to_string(i) + "] " + info.name); print(MES::_inf, " 显存: " + std::to_string(info.dedicated_video_memory / (1024 * 1024)) + " MB"); print(MES::_inf, " 厂商: " + vendor_to_string(info.vendor)); print(MES::_inf, " 光线追踪: " + std::string(info.supports_raytracing ? "支持" : "不支持")); print(MES::_inf, " 网格着色器: " + std::string(info.supports_mesh_shader ? "支持" : "不支持") | `void` | 未提供说明 |
| `auto infos = get_all_gpu_info()` | 无 | `auto infos =` | 未提供说明 |
| `print(MES::_inf, "<DX12_GPU_Selector> 可用GPU列表:")` | _inf: MES::, "<DX12_GPU_Selector> 可用GPU列表:": "<DX12_GPU_Selector> 可用GPU列表:" | `构造` | 未提供说明 |
| `i < infos.size()` | 无 | `i < infos.` | 未提供说明 |
| `print(MES::_inf, " [" + std::to_string(i) + "] " + info.name)` | _inf: MES::, name: " [" + std::to_string(i) + "] " + info. | `构造` | 未提供说明 |
| `print(MES::_inf, " 显存: " + std::to_string(info.dedicated_video_memory / (1024 * 1024)) + " MB")` | _inf: MES::, " 显存: " + std::to_string(info.dedicated_video_memory / (1024 * 1024)) + " MB": " 显存: " + std::to_string(info.dedicated_video_memory / (1024 * 1024)) + " MB" | `构造` | 未提供说明 |
| `print(MES::_inf, " 厂商: " + vendor_to_string(info.vendor))` | _inf: MES::, " 厂商: " + vendor_to_string(info.vendor): " 厂商: " + vendor_to_string(info.vendor) | `构造` | 未提供说明 |
| `print(MES::_inf, " 光线追踪: " + std::string(info.supports_raytracing ? "支持" : "不支持"))` | _inf: MES::, " 光线追踪: " + std::string(info.supports_raytracing ? "支持" : "不支持"): " 光线追踪: " + std::string(info.supports_raytracing ? "支持" : "不支持") | `构造` | 未提供说明 |
| `print(MES::_inf, " 网格着色器: " + std::string(info.supports_mesh_shader ? "支持" : "不支持"))` | _inf: MES::, " 网格着色器: " + std::string(info.supports_mesh_shader ? "支持" : "不支持"): " 网格着色器: " + std::string(info.supports_mesh_shader ? "支持" : "不支持") | `构造` | 未提供说明 |
| `private: static std::string vendor_to_string(gpu_vendor vendor) { switch (vendor) { case gpu_vendor::nvidia: return "NVIDIA"; case gpu_vendor::amd: return "AMD"; case gpu_vendor::intel: return "Intel"; case gpu_vendor::microsoft: return "Microsoft"; case gpu_vendor::qualcomm: return "Qualcomm"; case gpu_vendor::arm: return "ARM"; case gpu_vendor::broadcom: return "Broadcom"; default: return "Unknown"; } }` | vendor: gpu_vendor vendor) { switch ( | `private: static std::string` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void initialize_dx12_with_gpu_selection()` | 无 | `void` | 未提供说明 |
| `void initialize_dx12_for_crossfire()` | 无 | `void` | 未提供说明 |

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


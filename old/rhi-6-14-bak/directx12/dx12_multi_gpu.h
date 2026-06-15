#pragma once

#ifdef _WIN32

#include "../multi_gpu.h"
#include "dx12_context.h"
#include "dx12_device.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <vector>

#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace rhi {
namespace directx12 {

    class dx12_gpu_adapter : public gpu_adapter {
    public:
        dx12_gpu_adapter(ComPtr<IDXGIAdapter1> adapter, D3D_FEATURE_LEVEL feature_level)
            : m_adapter(adapter), m_feature_level(feature_level) {
            query_adapter_info();
        }

        const gpu_adapter_info& get_info() const override {
            return m_info;
        }

        std::unique_ptr<device> create_device() override {
            if (!m_adapter) return nullptr;

            ComPtr<ID3D12Device> device;
            HRESULT hr = D3D12CreateDevice(m_adapter.Get(), m_feature_level, 
                                           IID_PPV_ARGS(&device));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_GPU_Adapter> 创建设备失败");
                return nullptr;
            }

            auto context = std::make_unique<dx12_context>();
            if (!context->initialize_with_device(device)) {
                print(MES::_err, "<DX12_GPU_Adapter> 初始化上下文失败");
                return nullptr;
            }

            return context->get_device();
        }

        bool is_valid() const override {
            return m_adapter != nullptr;
        }

        backend_type get_backend_type() const override {
            return backend_type::directx12;
        }

        ComPtr<IDXGIAdapter1> get_dxgi_adapter() const {
            return m_adapter;
        }

    private:
        void query_adapter_info() {
            if (!m_adapter) return;

            DXGI_ADAPTER_DESC1 desc;
            HRESULT hr = m_adapter->GetDesc1(&desc);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_GPU_Adapter> 获取适配器描述失败");
                return;
            }

            char name[256];
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
            m_info.name = name;
            m_info.description = name;

            m_info.vendor_id = desc.VendorId;
            m_info.device_id = desc.DeviceId;
            m_info.dedicated_video_memory = desc.DedicatedVideoMemory;
            m_info.dedicated_system_memory = desc.DedicatedSystemMemory;
            m_info.shared_system_memory = desc.SharedSystemMemory;
            m_info.adapter_luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32) | 
                                  static_cast<uint64_t>(desc.AdapterLuid.LowPart);
            m_info.is_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;

            m_info.vendor = determine_vendor(desc.VendorId);

            query_compute_capabilities();
        }

        gpu_vendor determine_vendor(uint32_t vendor_id) {
            switch (vendor_id) {
                case 0x10DE: return gpu_vendor::nvidia;
                case 0x1002: 
                case 0x1022: return gpu_vendor::amd;
                case 0x8086: 
                case 0x8087: return gpu_vendor::intel;
                case 0x1414: return gpu_vendor::microsoft;
                case 0x5143: return gpu_vendor::qualcomm;
                case 0x13B5: return gpu_vendor::arm;
                case 0x14E4: return gpu_vendor::broadcom;
                default: return gpu_vendor::unknown;
            }
        }

        void query_compute_capabilities() {
            ComPtr<ID3D12Device> device;
            HRESULT hr = D3D12CreateDevice(m_adapter.Get(), m_feature_level, 
                                           IID_PPV_ARGS(&device));
            if (FAILED(hr)) return;

            D3D12_FEATURE_DATA_D3D12_OPTIONS options = {};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, 
                                                      &options, sizeof(options)))) {
                m_info.max_work_group_size = 1024;
            }

            D3D12_FEATURE_DATA_ARCHITECTURE1 arch = {};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1, 
                                                      &arch, sizeof(arch)))) {
                m_info.compute_units = 1;
            }

#if defined(D3D12_FEATURE_RAYTRACING_TIER)
            D3D12_FEATURE_DATA_RAYTRACING_TIER rt_tier = {};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_RAYTRACING_TIER, 
                                                      &rt_tier, sizeof(rt_tier)))) {
                m_info.supports_raytracing = rt_tier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
            }
#endif

#if defined(D3D12_FEATURE_MESH_SHADER_TIER)
            D3D12_FEATURE_DATA_MESH_SHADER_TIER ms_tier = {};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MESH_SHADER_TIER, 
                                                      &ms_tier, sizeof(ms_tier)))) {
                m_info.supports_mesh_shader = ms_tier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
            }
#endif
        }

        ComPtr<IDXGIAdapter1> m_adapter;
        D3D_FEATURE_LEVEL m_feature_level;
        gpu_adapter_info m_info;
    };

    class dx12_multi_gpu_enumerator {
    public:
        static std::vector<std::unique_ptr<gpu_adapter>> enumerate_adapters() {
            std::vector<std::unique_ptr<gpu_adapter>> adapters;

#ifdef _DEBUG
            ComPtr<ID3D12Debug> debug_controller;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) {
                debug_controller->EnableDebugLayer();
            }
#endif

            ComPtr<IDXGIFactory4> factory;
            HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_MultiGPU> 创建DXGI工厂失败");
                return adapters;
            }

            ComPtr<IDXGIAdapter1> adapter;
            for (UINT i = 0; DXGI_ERROR_NOT_FOUND != factory->EnumAdapters1(i, &adapter); ++i) {
                DXGI_ADAPTER_DESC1 desc;
                hr = adapter->GetDesc1(&desc);
                if (FAILED(hr)) continue;

                if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
                    continue;
                }

                D3D_FEATURE_LEVEL feature_levels[] = {
                    D3D_FEATURE_LEVEL_12_2,
                    D3D_FEATURE_LEVEL_12_1,
                    D3D_FEATURE_LEVEL_12_0,
                    D3D_FEATURE_LEVEL_11_1,
                    D3D_FEATURE_LEVEL_11_0
                };

                D3D_FEATURE_LEVEL supported_level = D3D_FEATURE_LEVEL_11_0;
                bool supports_d3d12 = false;

                for (auto level : feature_levels) {
                    hr = D3D12CreateDevice(adapter.Get(), level, _uuidof(ID3D12Device), nullptr);
                    if (SUCCEEDED(hr)) {
                        supported_level = level;
                        supports_d3d12 = true;
                        break;
                    }
                }

                if (supports_d3d12) {
                    auto dx12_adapter = std::make_unique<dx12_gpu_adapter>(adapter, supported_level);
                    adapters.push_back(std::move(dx12_adapter));

                    char name[256];
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                    print(MES::_inf, "<DX12_MultiGPU> 发现适配器: " + std::string(name));
                }
            }

            print(MES::_inf, "<DX12_MultiGPU> 枚举完成，找到 " + std::to_string(adapters.size()) + " 个适配器");
            return adapters;
        }

        static std::unique_ptr<gpu_adapter> get_warp_adapter() {
            ComPtr<IDXGIFactory4> factory;
            HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
            if (FAILED(hr)) return nullptr;

            ComPtr<IDXGIAdapter1> warp_adapter;
            hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_MultiGPU> 获取WARP适配器失败");
                return nullptr;
            }

            print(MES::_inf, "<DX12_MultiGPU> 使用WARP软件渲染器");
            return std::make_unique<dx12_gpu_adapter>(warp_adapter, D3D_FEATURE_LEVEL_11_0);
        }

        static std::unique_ptr<gpu_adapter> get_best_adapter() {
            auto adapters = enumerate_adapters();
            if (adapters.empty()) {
                return get_warp_adapter();
            }

            size_t best_idx = 0;
            size_t max_vram = 0;

            for (size_t i = 0; i < adapters.size(); ++i) {
                const auto& info = adapters[i]->get_info();
                if (info.dedicated_video_memory > max_vram) {
                    max_vram = info.dedicated_video_memory;
                    best_idx = i;
                }
            }

            print(MES::_inf, "<DX12_MultiGPU> 选择最佳适配器: " + adapters[best_idx]->get_info().name);
            return std::move(adapters[best_idx]);
        }
    };

    class dx12_explicit_multi_gpu {
    public:
        struct linked_gpu_group {
            std::vector<ComPtr<ID3D12Device>> devices;
            std::vector<ComPtr<ID3D12CommandQueue>> command_queues;
            uint32_t node_mask = 0;
            bool is_linked = false;
        };

        static bool check_cross_gpu_support(ID3D12Device* device1, ID3D12Device* device2) {
            if (!device1 || !device2) return false;

            LUID luid1 = device1->GetAdapterLuid();
            LUID luid2 = device2->GetAdapterLuid();

            return luid1.HighPart == luid2.HighPart && luid1.LowPart == luid2.LowPart;
        }

        static std::vector<linked_gpu_group> detect_linked_groups() {
            std::vector<linked_gpu_group> groups;

            auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();
            if (adapters.empty()) return groups;

            linked_gpu_group single_group;
            for (auto& adapter : adapters) {
                auto* dx12_adapter = dynamic_cast<dx12_gpu_adapter*>(adapter.get());
                if (dx12_adapter) {
                    ComPtr<ID3D12Device> device;
                    if (SUCCEEDED(D3D12CreateDevice(dx12_adapter->get_dxgi_adapter().Get(), 
                                                    D3D_FEATURE_LEVEL_11_0, 
                                                    IID_PPV_ARGS(&device)))) {
                        single_group.devices.push_back(device);
                    }
                }
            }

            if (!single_group.devices.empty()) {
                single_group.node_mask = 0x1;
                groups.push_back(std::move(single_group));
            }

            return groups;
        }

        static bool create_shared_resource(ID3D12Device* device, 
                                          const D3D12_RESOURCE_DESC& desc,
                                          ComPtr<ID3D12Resource>& resource,
                                          HANDLE& shared_handle) {
            if (!device) return false;

            D3D12_HEAP_PROPERTIES heap_props = {};
            heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap_props.CreationNodeMask = 1;
            heap_props.VisibleNodeMask = 1;

            D3D12_RESOURCE_ALLOCATION_INFO alloc_info = device->GetResourceAllocationInfo(0, 1, &desc);

            D3D12_HEAP_DESC heap_desc = {};
            heap_desc.SizeInBytes = alloc_info.SizeInBytes;
            heap_desc.Properties = heap_props;
            heap_desc.Alignment = alloc_info.Alignment;
            heap_desc.Flags = D3D12_HEAP_FLAG_SHARED;

            ComPtr<ID3D12Heap> heap;
            HRESULT hr = device->CreateHeap(&heap_desc, IID_PPV_ARGS(&heap));
            if (FAILED(hr)) return false;

            hr = device->CreatePlacedResource(heap.Get(), 0, &desc, 
                                              D3D12_RESOURCE_STATE_COMMON, nullptr,
                                              IID_PPV_ARGS(&resource));
            if (FAILED(hr)) return false;

            hr = device->CreateSharedHandle(resource.Get(), nullptr, 
                                           GENERIC_ALL, nullptr, &shared_handle);
            if (FAILED(hr)) return false;

            return true;
        }

        static bool open_shared_resource(ID3D12Device* device, 
                                        HANDLE shared_handle,
                                        ComPtr<ID3D12Resource>& resource) {
            if (!device) return false;

            HRESULT hr = device->OpenSharedHandle(shared_handle, 
                                                  IID_PPV_ARGS(&resource));
            return SUCCEEDED(hr);
        }
    };

    inline void initialize_dx12_multi_gpu() {
        auto& manager = multi_gpu_manager::instance();
        manager.initialize(backend_type::directx12);

        auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();
        for (auto& adapter : adapters) {
            manager.register_adapter(std::move(adapter));
        }

        if (manager.get_adapter_count() == 0) {
            auto warp = dx12_multi_gpu_enumerator::get_warp_adapter();
            if (warp) {
                manager.register_adapter(std::move(warp));
            }
        }

        manager.create_devices();
        manager.reset_statistics();

        print(MES::_inf, "<DX12_MultiGPU> 多GPU初始化完成，设备数量: " + 
                        std::to_string(manager.get_device_count()));
    }

    inline void initialize_dx12_with_gpu_selection() {
        auto& manager = multi_gpu_manager::instance();
        manager.initialize(backend_type::directx12);

        auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();
        for (auto& adapter : adapters) {
            manager.register_adapter(std::move(adapter));
        }

        if (manager.get_adapter_count() == 0) {
            auto warp = dx12_multi_gpu_enumerator::get_warp_adapter();
            if (warp) {
                manager.register_adapter(std::move(warp));
            }
        }

        manager.create_device_with_selection();
        manager.reset_statistics();

        print(MES::_inf, "<DX12_MultiGPU> GPU选择初始化完成，设备数量: " + 
                        std::to_string(manager.get_device_count()));
    }

    inline void initialize_dx12_for_crossfire() {
        auto& manager = multi_gpu_manager::instance();
        manager.initialize(backend_type::directx12);

        auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();
        for (auto& adapter : adapters) {
            manager.register_adapter(std::move(adapter));
        }

        if (manager.get_adapter_count() == 0) {
            auto warp = dx12_multi_gpu_enumerator::get_warp_adapter();
            if (warp) {
                manager.register_adapter(std::move(warp));
            }
        }

        manager.create_devices_for_crossfire();
        manager.reset_statistics();

        print(MES::_inf, "<DX12_MultiGPU> 交火模式初始化完成，设备数量: " + 
                        std::to_string(manager.get_device_count()));
    }

    class dx12_gpu_selector {
    public:
        static std::vector<gpu_adapter_info> get_all_gpu_info() {
            std::vector<gpu_adapter_info> infos;
            auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();

            for (const auto& adapter : adapters) {
                infos.push_back(adapter->get_info());
            }

            return infos;
        }

        static gpu_adapter_info get_gpu_info_by_index(uint32_t index) {
            auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();

            if (index < adapters.size()) {
                return adapters[index]->get_info();
            }

            return gpu_adapter_info{};
        }

        static std::unique_ptr<gpu_adapter> get_adapter_by_luid(uint64_t luid) {
            auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();

            for (auto& adapter : adapters) {
                if (adapter->get_info().adapter_luid == luid) {
                    return std::move(adapter);
                }
            }

            return nullptr;
        }

        static std::unique_ptr<gpu_adapter> get_adapter_by_name(const std::string& name) {
            auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();

            for (auto& adapter : adapters) {
                if (adapter->get_info().name.find(name) != std::string::npos) {
                    return std::move(adapter);
                }
            }

            return nullptr;
        }

        static std::unique_ptr<device> create_device_for_adapter(gpu_adapter* adapter) {
            if (!adapter) return nullptr;
            return adapter->create_device();
        }

        static std::unique_ptr<device> create_device_for_selected_gpu() {
            auto& manager = multi_gpu_manager::instance();
            auto& selector = gpu_selector::instance();

            if (!selector.is_gpu_selected()) {
                auto adapters = dx12_multi_gpu_enumerator::enumerate_adapters();
                auto result = selector.select_gpu(adapters);
                if (!result.success) {
                    print(MES::_err, "<DX12_GPU_Selector> GPU选择失败");
                    return nullptr;
                }
            }

            auto* selected_adapter = manager.get_selected_adapter();
            if (!selected_adapter) {
                print(MES::_err, "<DX12_GPU_Selector> 获取选中适配器失败");
                return nullptr;
            }

            return selected_adapter->create_device();
        }

        static void print_gpu_list() {
            auto infos = get_all_gpu_info();

            print(MES::_inf, "<DX12_GPU_Selector> 可用GPU列表:");
            for (size_t i = 0; i < infos.size(); ++i) {
                const auto& info = infos[i];
                print(MES::_inf, "  [" + std::to_string(i) + "] " + info.name);
                print(MES::_inf, "      显存: " + std::to_string(info.dedicated_video_memory / (1024 * 1024)) + " MB");
                print(MES::_inf, "      厂商: " + vendor_to_string(info.vendor));
                print(MES::_inf, "      光线追踪: " + std::string(info.supports_raytracing ? "支持" : "不支持"));
                print(MES::_inf, "      网格着色器: " + std::string(info.supports_mesh_shader ? "支持" : "不支持"));
            }
        }

    private:
        static std::string vendor_to_string(gpu_vendor vendor) {
            switch (vendor) {
                case gpu_vendor::nvidia: return "NVIDIA";
                case gpu_vendor::amd: return "AMD";
                case gpu_vendor::intel: return "Intel";
                case gpu_vendor::microsoft: return "Microsoft";
                case gpu_vendor::qualcomm: return "Qualcomm";
                case gpu_vendor::arm: return "ARM";
                case gpu_vendor::broadcom: return "Broadcom";
                default: return "Unknown";
            }
        }
    };

}
}

#endif

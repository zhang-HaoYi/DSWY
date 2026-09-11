#pragma once

#include "../context.h"
#include "../types.h"
#include "../multi_gpu.h"
#include "../window/rhi_utils.h"
#include "dx12_utils.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <string>
#include <atomic>

namespace rhi {
namespace directx12 {

    class dx12_device;

    class simple_gpu_adapter : public gpu_adapter {
    public:
        simple_gpu_adapter(ComPtr<IDXGIAdapter1> adapter, D3D_FEATURE_LEVEL feature_level, std::unique_ptr<gpu_adapter_info> info)
            : m_adapter(adapter), m_feature_level(feature_level), m_info(std::move(info)) {}

        const gpu_adapter_info& get_info() const override { return *m_info; }
        
        std::unique_ptr<device> create_device() override {
            return nullptr;
        }
        
        bool is_valid() const override { return m_adapter != nullptr; }
        backend_type get_backend_type() const override { return backend_type::directx12; }
        
        ComPtr<IDXGIAdapter1> get_dxgi_adapter() const { return m_adapter; }

    private:
        ComPtr<IDXGIAdapter1> m_adapter;
        D3D_FEATURE_LEVEL m_feature_level;
        std::unique_ptr<gpu_adapter_info> m_info;
    };

    class dx12_context : public context {
    public:
        dx12_context() : m_initialized(false), m_enable_debug_layer(false) {
            print(MES::_inf, "<DX12_Context> 创建DirectX 12上下文");
        }

        ~dx12_context() override {
            if (m_initialized) {
                shutdown();
            }
        }

        bool initialize() override {
            if (m_initialized) {
                print(MES::_war, "<DX12_Context> 上下文已经初始化");
                return true;
            }

            print(MES::_inf, "<DX12_Context> 开始初始化DirectX 12上下文...");

#ifdef _DEBUG
            m_enable_debug_layer = true;
            ComPtr<ID3D12Debug> debug_controller;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) {
                debug_controller->EnableDebugLayer();
                print(MES::_inf, "<DX12_Context> 已启用调试层");
            }
#endif

            HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&m_factory));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建DXGI工厂失败");
                return false;
            }

            // 枚举适配器，自动选择性能最优的 GPU
            {
                auto adapters = enumerate_adapters_internal();
                auto& selector = gpu_selector::instance();
                gpu_selection_config config;
                config.mode = gpu_selection_mode::best_performance;
                selector.set_config(config);
                auto result = selector.select_gpu(adapters);

                if (result.success && result.selected_index < adapters.size()) {
                    auto* selected_adapter = adapters[result.selected_index].get();
                    if (selected_adapter) {
                        ComPtr<IDXGIAdapter1> dxgi_adapter = get_dxgi_adapter_from_gpu_adapter(selected_adapter);
                        if (dxgi_adapter) {
                            hr = D3D12CreateDevice(dxgi_adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device));
                            if (SUCCEEDED(hr)) {
                                m_selected_gpu_name = result.selected_name;
                                print(MES::_inf, "<DX12_Context> 已选择GPU: " + result.selected_name);
                            }
                        }
                    }
                }
            }

            // 如果选择或创建设备失败，回退到默认设备
            if (!m_device) {
                print(MES::_war, "<DX12_Context> GPU选择失败，使用默认设备");
                if (!create_device()) {
                    print(MES::_err, "<DX12_Context> 创建设备失败");
                    return false;
                }
            }

            if (!create_command_queue()) {
                print(MES::_err, "<DX12_Context> 创建命令队列失败");
                return false;
            }

            m_initialized = true;
            print(MES::_inf, "<DX12_Context> DirectX 12上下文初始化成功");
            return true;
        }

        bool initialize_with_window(HWND hwnd, int width, int height) {
            m_hwnd = hwnd;
            m_width = width;
            m_height = height;

            if (!m_initialized) {
                if (!initialize()) {
                    return false;
                }
            }

            if (m_swap_chain) {
                print(MES::_inf, "<DX12_Context> 交换链已存在，跳过窗口绑定");
                return true;
            }

            if (!create_swap_chain()) {
                print(MES::_err, "<DX12_Context> 创建交换链失败");
                return false;
            }

            if (!create_descriptor_heaps()) {
                print(MES::_err, "<DX12_Context> 创建描述符堆失败");
                return false;
            }

            if (!create_render_targets()) {
                print(MES::_err, "<DX12_Context> 创建渲染目标失败");
                return false;
            }

            print(MES::_inf, "<DX12_Context> DirectX 12上下文窗口绑定成功");
            return true;
        }

        bool initialize_with_device(ComPtr<ID3D12Device> device) {
            if (m_initialized) {
                print(MES::_war, "<DX12_Context> 上下文已经初始化");
                return true;
            }

            m_device = device;
            m_initialized = true;

            if (!create_command_queue()) {
                print(MES::_err, "<DX12_Context> 创建命令队列失败");
                return false;
            }

            print(MES::_inf, "<DX12_Context> DirectX 12上下文设备绑定成功");
            return true;
        }

        bool initialize_with_adapter(ComPtr<IDXGIAdapter1> adapter, D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_11_0) {
            if (m_initialized) {
                print(MES::_war, "<DX12_Context> 上下文已经初始化");
                return true;
            }

            print(MES::_inf, "<DX12_Context> 开始使用指定适配器初始化...");

#ifdef _DEBUG
            m_enable_debug_layer = true;
            ComPtr<ID3D12Debug> debug_controller;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) {
                debug_controller->EnableDebugLayer();
                print(MES::_inf, "<DX12_Context> 已启用调试层");
            }
#endif

            HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&m_factory));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建DXGI工厂失败");
                return false;
            }

            hr = D3D12CreateDevice(adapter.Get(), feature_level, IID_PPV_ARGS(&m_device));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 使用指定适配器创建设备失败");
                return false;
            }

            if (!create_command_queue()) {
                print(MES::_err, "<DX12_Context> 创建命令队列失败");
                return false;
            }

            m_initialized = true;
            print(MES::_inf, "<DX12_Context> DirectX 12上下文使用指定适配器初始化成功");
            return true;
        }

        bool initialize_with_gpu_selection() {
            if (m_initialized) {
                print(MES::_war, "<DX12_Context> 上下文已经初始化");
                return true;
            }

            print(MES::_inf, "<DX12_Context> 开始使用GPU选择初始化...");

#ifdef _DEBUG
            m_enable_debug_layer = true;
            ComPtr<ID3D12Debug> debug_controller;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller)))) {
                debug_controller->EnableDebugLayer();
                print(MES::_inf, "<DX12_Context> 已启用调试层");
            }
#endif

            HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&m_factory));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建DXGI工厂失败");
                return false;
            }

            auto adapters = enumerate_adapters_internal();
            auto& selector = gpu_selector::instance();

            auto result = selector.select_gpu(adapters);
            if (!result.success) {
                print(MES::_err, "<DX12_Context> GPU选择失败: " + result.message);
                return create_device();
            }

            if (result.selected_index >= adapters.size()) {
                print(MES::_err, "<DX12_Context> 选择的GPU索引无效");
                return create_device();
            }

            auto* selected_adapter = adapters[result.selected_index].get();
            if (!selected_adapter) {
                print(MES::_err, "<DX12_Context> 获取选中适配器失败");
                return create_device();
            }

            ComPtr<IDXGIAdapter1> dxgi_adapter = get_dxgi_adapter_from_gpu_adapter(selected_adapter);
            if (!dxgi_adapter) {
                print(MES::_err, "<DX12_Context> 获取DXGI适配器失败");
                return create_device();
            }

            hr = D3D12CreateDevice(dxgi_adapter.Get(), 
                                   D3D_FEATURE_LEVEL_11_0, 
                                   IID_PPV_ARGS(&m_device));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建选中GPU设备失败，使用默认设备");
                return create_device();
            }

            if (!create_command_queue()) {
                print(MES::_err, "<DX12_Context> 创建命令队列失败");
                return false;
            }

            m_selected_gpu_name = result.selected_name;
            m_initialized = true;
            print(MES::_inf, "<DX12_Context> DirectX 12上下文GPU选择初始化成功: " + result.selected_name);
            return true;
        }

        void shutdown() override {
            if (!m_initialized) {
                return;
            }

            print(MES::_inf, "<DX12_Context> 关闭DirectX 12上下文...");

            wait_for_gpu();

            m_rtv_heap.Reset();
            m_dsv_heap.Reset();
            m_swap_chain.Reset();
            for (auto& buffer : m_render_targets) {
                buffer.Reset();
            }
            // L2-A：释放三队列及各自 fence（DIRECT / COMPUTE / COPY）
            m_command_queue.Reset();
            m_compute_queue.Reset();
            m_copy_queue.Reset();
            if (m_fence_event) { CloseHandle(m_fence_event); m_fence_event = nullptr; }
            if (m_fence_event_compute) { CloseHandle(m_fence_event_compute); m_fence_event_compute = nullptr; }
            if (m_fence_event_copy) { CloseHandle(m_fence_event_copy); m_fence_event_copy = nullptr; }
            m_fence.Reset();
            m_fence_compute.Reset();
            m_fence_copy.Reset();
            m_device.Reset();
            m_factory.Reset();

            m_initialized = false;
            print(MES::_inf, "<DX12_Context> DirectX 12上下文已关闭");
        }

        std::unique_ptr<device> get_device() override;

        backend_type get_backend_type() const override {
            return backend_type::directx12;
        }

        bool is_valid() const override {
            return m_initialized && m_device != nullptr;
        }

        ID3D12Device* get_dx12_device() const {
            return m_device.Get();
        }

        ID3D12CommandQueue* get_command_queue() const {
            return m_command_queue.Get();
        }

        // ===== L2-A 三硬件队列扩展 =====
        // DIRECT（graphics+compute，兼容既有调用）、COMPUTE（纯计算）、COPY（上传/读回）
        // 各配独立 fence。get_command_queue() 保持指向 DIRECT，现有调用零改动。
        ID3D12CommandQueue* get_compute_command_queue() const {
            return m_compute_queue.Get();
        }

        ID3D12CommandQueue* get_copy_command_queue() const {
            return m_copy_queue.Get();
        }

        IDXGISwapChain3* get_swap_chain() const {
            return m_swap_chain.Get();
        }

        ID3D12DescriptorHeap* get_rtv_heap() const {
            return m_rtv_heap.Get();
        }

        UINT get_rtv_descriptor_size() const {
            return m_rtv_descriptor_size;
        }

        void present() {
            if (m_swap_chain) {
                m_swap_chain->Present(1, 0);
                m_current_frame_index = m_swap_chain->GetCurrentBackBufferIndex();
            }
        }

        void resize(int width, int height) {
            if (!m_device || !m_swap_chain) return;

            wait_for_gpu();

            for (auto& buffer : m_render_targets) {
                buffer.Reset();
            }

            HRESULT hr = m_swap_chain->ResizeBuffers(
                m_frame_count,
                width, height,
                DXGI_FORMAT_R8G8B8A8_UNORM,
                0
            );

            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 调整交换链大小失败");
                return;
            }

            m_width = width;
            m_height = height;
            m_current_frame_index = m_swap_chain->GetCurrentBackBufferIndex();

            create_render_targets();
        }

        ID3D12Resource* get_current_render_target() const {
            return m_render_targets[m_current_frame_index].Get();
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_current_rtv_handle() const {
            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtv_heap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += m_current_frame_index * m_rtv_descriptor_size;
            return handle;
        }

        bool wait_for_gpu(DWORD timeout_ms = 5000) {
            return wait_for_queue(m_command_queue.Get(), m_fence.Get(), m_fence_value,
                                  m_fence_event, timeout_ms, "Direct");
        }

        // ===== L2-A：按队列等待（COMPUTE / COPY 硬件队列独立 fence） =====
        bool wait_for_compute_gpu(DWORD timeout_ms = 5000) {
            return wait_for_queue(m_compute_queue.Get(), m_fence_compute.Get(), m_fence_value_compute,
                                  m_fence_event_compute, timeout_ms, "Compute");
        }

        bool wait_for_copy_gpu(DWORD timeout_ms = 5000) {
            return wait_for_queue(m_copy_queue.Get(), m_fence_copy.Get(), m_fence_value_copy,
                                  m_fence_event_copy, timeout_ms, "Copy");
        }

        uint32_t get_current_frame_index() const {
            return m_current_frame_index;
        }

        int get_width() const { return m_width; }
        int get_height() const { return m_height; }

        const std::string& get_selected_gpu_name() const {
            return m_selected_gpu_name;
        }

    private:
        std::vector<std::unique_ptr<gpu_adapter>> enumerate_adapters_internal() {
            std::vector<std::unique_ptr<gpu_adapter>> adapters;

            if (!m_factory) {
                return adapters;
            }

            ComPtr<IDXGIAdapter1> adapter;
            for (UINT i = 0; DXGI_ERROR_NOT_FOUND != m_factory->EnumAdapters1(i, &adapter); ++i) {
                DXGI_ADAPTER_DESC1 desc;
                HRESULT hr = adapter->GetDesc1(&desc);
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
                    auto adapter_info = std::make_unique<gpu_adapter_info>();
                    char name[256];
                    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);
                    adapter_info->name = name;
                    adapter_info->description = name;
                    adapter_info->vendor_id = desc.VendorId;
                    adapter_info->device_id = desc.DeviceId;
                    adapter_info->dedicated_video_memory = desc.DedicatedVideoMemory;
                    adapter_info->dedicated_system_memory = desc.DedicatedSystemMemory;
                    adapter_info->shared_system_memory = desc.SharedSystemMemory;
                    adapter_info->adapter_luid = (static_cast<uint64_t>(desc.AdapterLuid.HighPart) << 32) | 
                                                  static_cast<uint64_t>(desc.AdapterLuid.LowPart);
                    adapter_info->is_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;

                    auto gpu_adapter = std::make_unique<simple_gpu_adapter>(adapter, supported_level, std::move(adapter_info));
                    adapters.push_back(std::move(gpu_adapter));
                }
            }

            return adapters;
        }

        ComPtr<IDXGIAdapter1> get_dxgi_adapter_from_gpu_adapter(gpu_adapter* adapter) {
            if (!adapter) return nullptr;

            auto* simple_adapter = dynamic_cast<simple_gpu_adapter*>(adapter);
            if (simple_adapter) {
                return simple_adapter->get_dxgi_adapter();
            }

            return nullptr;
        }
        bool create_device() {
            HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, 
                                           IID_PPV_ARGS(&m_device));
            if (FAILED(hr)) {
                ComPtr<IDXGIAdapter> warp_adapter;
                hr = m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter));
                if (FAILED(hr)) {
                    print(MES::_err, "<DX12_Context> 获取WARP适配器失败");
                    return false;
                }

                hr = D3D12CreateDevice(warp_adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                       IID_PPV_ARGS(&m_device));
                if (FAILED(hr)) {
                    print(MES::_err, "<DX12_Context> 创建WARP设备失败");
                    return false;
                }
                print(MES::_inf, "<DX12_Context> 使用WARP软件渲染器");
            }

            print(MES::_inf, "<DX12_Context> D3D12设备创建成功");
            return true;
        }

        bool create_command_queue() {
            if (!m_device) {
                print(MES::_err, "<DX12_Context> 设备不存在");
                return false;
            }

            // ===== L2-A：创建三硬件队列（DIRECT/COMPUTE/COPY）各配独立 fence =====
            if (!create_queue_and_fence(D3D12_COMMAND_LIST_TYPE_DIRECT, "直接队列",
                                        m_command_queue, m_fence, m_fence_value, m_fence_event)) {
                return false;
            }
            if (!create_queue_and_fence(D3D12_COMMAND_LIST_TYPE_COMPUTE, "计算队列",
                                        m_compute_queue, m_fence_compute, m_fence_value_compute, m_fence_event_compute)) {
                return false;
            }
            if (!create_queue_and_fence(D3D12_COMMAND_LIST_TYPE_COPY, "拷贝队列",
                                        m_copy_queue, m_fence_copy, m_fence_value_copy, m_fence_event_copy)) {
                return false;
            }

            return true;
        }

    private:

        // 泛化按队列等待：对指定硬件队列插入 Signal，再 CPU 等待其 fence 完成。
        // 用于 wait_for_gpu / wait_for_compute_gpu / wait_for_copy_gpu（三队列独立同步）。
        bool wait_for_queue(ID3D12CommandQueue* queue, ID3D12Fence* fence,
                            std::atomic<UINT64>& fence_value, HANDLE fence_event,
                            DWORD timeout_ms, const char* name) {
            if (!queue || !fence) {
                print(MES::_err, std::string("<DX12_Context> wait_for_") + name + ": 命令队列或fence为空");
                return false;
            }

            // 原子递增 fence 值，确保每个 Signal 调用使用唯一值（线程安全）
            const UINT64 fence_value_now = fence_value.fetch_add(1);
            HRESULT hr = queue->Signal(fence, fence_value_now);
            if (FAILED(hr)) {
                print(MES::_err, std::string("<DX12_Context> wait_for_") + name + ": Signal失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                return false;
            }

            // 检查 fence 是否已完成（快速路径：无需等待）
            if (fence->GetCompletedValue() >= fence_value_now) {
                return true;
            }

            // 重置事件状态，然后设置 fence 完成回调
            // 手动重置事件不会在 Wait 成功后自动清除，必须显式 Reset
            ResetEvent(fence_event);
            hr = fence->SetEventOnCompletion(fence_value_now, fence_event);
            if (FAILED(hr)) {
                print(MES::_err, std::string("<DX12_Context> wait_for_") + name + ": SetEventOnCompletion失败");
                return false;
            }

            DWORD ret = WaitForSingleObject(fence_event, timeout_ms);
            if (ret != WAIT_OBJECT_0) {
                if (FAILED(m_device->GetDeviceRemovedReason())) {
                    print(MES::_err, "<DX12_Context> GPU设备已被移除(TDR)，等待GPU超时");
                } else if (ret == WAIT_TIMEOUT) {
                    print(MES::_err, std::string("<DX12_Context> 等待") + name + " fence超时(" +
                          std::to_string(timeout_ms) + "ms), fence_value=" +
                          std::to_string(fence_value_now) + ", completed=" +
                          std::to_string(fence->GetCompletedValue()));
                } else {
                    print(MES::_err, "<DX12_Context> WaitForSingleObject失败, ret=" +
                          std::to_string(static_cast<unsigned long>(ret)));
                }
                return false;
            }
            return true;
        }

        // 创建指定类型的硬件队列 + 其独立 fence + 同步事件（三队列共用）
        bool create_queue_and_fence(D3D12_COMMAND_LIST_TYPE type, const char* name,
                                    ComPtr<ID3D12CommandQueue>& queue,
                                    ComPtr<ID3D12Fence>& fence,
                                    std::atomic<UINT64>& fence_value,
                                    HANDLE& fence_event) {
            D3D12_COMMAND_QUEUE_DESC queue_desc = {};
            queue_desc.Type = type;
            queue_desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
            queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
            queue_desc.NodeMask = 0;

            HRESULT hr = m_device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue));
            if (FAILED(hr)) {
                print(MES::_err, std::string("<DX12_Context> 创建") + name + "失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                return false;
            }

            fence_value = 1;
            hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
            if (FAILED(hr)) {
                return false;
            }

            // 使用手动重置事件（TRUE），避免 wait 中 SetEventOnCompletion 与 WaitForSingleObject 之间的竞态
            fence_event = CreateEvent(nullptr, TRUE, FALSE, nullptr);
            if (!fence_event) {
                return false;
            }

            print(MES::_inf, std::string("<DX12_Context> 已创建") + name);
            return true;
        }

        bool create_swap_chain() {
            DXGI_SWAP_CHAIN_DESC1 swap_chain_desc = {};
            swap_chain_desc.Width = m_width;
            swap_chain_desc.Height = m_height;
            swap_chain_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            swap_chain_desc.Stereo = FALSE;
            swap_chain_desc.SampleDesc.Count = 1;
            swap_chain_desc.SampleDesc.Quality = 0;
            swap_chain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            swap_chain_desc.BufferCount = m_frame_count;
            swap_chain_desc.Scaling = DXGI_SCALING_STRETCH;
            swap_chain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            swap_chain_desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
            swap_chain_desc.Flags = 0;

            ComPtr<IDXGISwapChain1> swap_chain;
            HRESULT hr = m_factory->CreateSwapChainForHwnd(
                m_command_queue.Get(),
                m_hwnd,
                &swap_chain_desc,
                nullptr,
                nullptr,
                &swap_chain
            );

            if (FAILED(hr)) {
                return false;
            }

            hr = swap_chain.As(&m_swap_chain);
            if (FAILED(hr)) {
                return false;
            }

            m_current_frame_index = m_swap_chain->GetCurrentBackBufferIndex();
            return true;
        }

        bool create_descriptor_heaps() {
            D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc = {};
            rtv_heap_desc.NumDescriptors = m_frame_count;
            rtv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rtv_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            HRESULT hr = m_device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&m_rtv_heap));
            if (FAILED(hr)) {
                return false;
            }

            m_rtv_descriptor_size = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

            D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc = {};
            dsv_heap_desc.NumDescriptors = 1;
            dsv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
            dsv_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

            hr = m_device->CreateDescriptorHeap(&dsv_heap_desc, IID_PPV_ARGS(&m_dsv_heap));
            if (FAILED(hr)) {
                return false;
            }

            return true;
        }

        bool create_render_targets() {
            m_render_targets.resize(m_frame_count);

            D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = m_rtv_heap->GetCPUDescriptorHandleForHeapStart();

            for (UINT i = 0; i < m_frame_count; i++) {
                HRESULT hr = m_swap_chain->GetBuffer(i, IID_PPV_ARGS(&m_render_targets[i]));
                if (FAILED(hr)) {
                    return false;
                }

                m_device->CreateRenderTargetView(m_render_targets[i].Get(), nullptr, rtv_handle);
                rtv_handle.ptr += m_rtv_descriptor_size;
            }

            // FLIP_DISCARD 回缓冲 GetBuffer 后初始状态为 COMMON；UI 渲染链路
            // （begin_ui_render_pass）按 PRESENT→RENDER_TARGET 建模，故此处一次性
            // 把全部回缓冲转到 PRESENT，建立与 Present 循环一致的状态机。
            {
                ComPtr<ID3D12CommandAllocator> allocator;
                ComPtr<ID3D12GraphicsCommandList> cmd_list;
                HRESULT hr = m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
                if (FAILED(hr)) return false;
                hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&cmd_list));
                if (FAILED(hr)) return false;

                for (UINT i = 0; i < m_frame_count; i++) {
                    D3D12_RESOURCE_BARRIER barrier = {};
                    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                    barrier.Transition.pResource = m_render_targets[i].Get();
                    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
                    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
                    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                    cmd_list->ResourceBarrier(1, &barrier);
                }
                cmd_list->Close();

                ID3D12CommandList* lists[] = { cmd_list.Get() };
                m_command_queue->ExecuteCommandLists(1, lists);
                if (!wait_for_gpu()) {
                    print(MES::_war, "<DX12_Context> create_render_targets: 回缓冲转 PRESENT 等待超时");
                }
            }

            return true;
        }

        bool m_initialized;
        bool m_enable_debug_layer;

        HWND m_hwnd = nullptr;
        int m_width = 800;
        int m_height = 600;

        static const UINT m_frame_count = 2;
        UINT m_current_frame_index = 0;

        ComPtr<IDXGIFactory4> m_factory;
        ComPtr<ID3D12Device> m_device;
        ComPtr<ID3D12CommandQueue> m_command_queue;
        // L2-A：三硬件队列扩展（COMPUTE / COPY 各配独立 fence）
        ComPtr<ID3D12CommandQueue> m_compute_queue;
        ComPtr<ID3D12CommandQueue> m_copy_queue;
        ComPtr<IDXGISwapChain3> m_swap_chain;
        ComPtr<ID3D12DescriptorHeap> m_rtv_heap;
        ComPtr<ID3D12DescriptorHeap> m_dsv_heap;
        std::vector<ComPtr<ID3D12Resource>> m_render_targets;

        UINT m_rtv_descriptor_size = 0;

        // L2-A：DIRECT / COMPUTE / COPY 各自独立 fence + 值 + 事件
        ComPtr<ID3D12Fence> m_fence;
        std::atomic<UINT64> m_fence_value{0};
        HANDLE m_fence_event = nullptr;
        ComPtr<ID3D12Fence> m_fence_compute;
        std::atomic<UINT64> m_fence_value_compute{0};
        HANDLE m_fence_event_compute = nullptr;
        ComPtr<ID3D12Fence> m_fence_copy;
        std::atomic<UINT64> m_fence_value_copy{0};
        HANDLE m_fence_event_copy = nullptr;
        std::string m_selected_gpu_name;
    };

}
}

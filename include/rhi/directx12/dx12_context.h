#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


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

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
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

    // ===== T5 R10：D3D12 调试层探测（进程级，头内联）=====
    // 探测方式（方案 §6 T5 质量门原文照做）：
    //   ① D3D12GetDebugInterface 拿 ID3D12Debug / ID3D12Debug1（调试层可查询）；
    //   ② 设备 QueryInterface(ID3D12InfoQueue) —— 调试层对该设备生效的实证
    //      （InfoQueue 属调试层，启用后才能从设备取到），由 dx12_context 建设备时
    //      写入进程级状态 dx12_debug_device_state()。
    //   仅①成功但进程内未建 DX12 设备 ⇒ 结论为「未知」（按 OFF 口径记录，见 label）。
    // 用途：DX12 初始化日志 + 基准 [BENCH-ENV]/逐臂状态打印；调试层带来 2–3 倍
    // 性能开销 ⇒ 基准按「同状态两臂」判定，ON 时两臂数字同时作废（R10/R11）。
    struct dx12_debug_layer_status {
        bool interface_present = false;    // ① ID3D12Debug 可查询
        bool interface1_present = false;   // ① ID3D12Debug1 可查询
        bool device_probed = false;        // 进程内已建 DX12 设备并完成 ② 探测
        bool device_info_queue = false;    // ② 设备侧 InfoQueue 可用（= 层对该设备 ON）
        enum class state { off, on, unknown };
        state value() const {
            if (device_probed) return device_info_queue ? state::on : state::off;
            if (!interface_present) return state::off;   // 接口都查不到 ⇒ 层不可能开
            return state::unknown;
        }
        bool enabled() const { return value() == state::on; }
        const char* label() const {
            switch (value()) {
                case state::on:      return "ON（带调试层，2–3 倍开销，测量无效）";
                case state::off:     return "OFF";
                default:             return "未知（按 OFF 口径记录）";
            }
        }
    };

    // 设备侧探测状态（-1 未知 / 0 OFF / 1 ON）：dx12_context 建设备后写入
    inline std::atomic<int>& dx12_debug_device_state() {
        static std::atomic<int> s{-1};
        return s;
    }

    // 探测调试层（① 接口层 + ② 设备侧结论读取；不创建设备、无副作用）
    inline dx12_debug_layer_status probe_dx12_debug_layer() {
        dx12_debug_layer_status st;
        ID3D12Debug* dbg = nullptr;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg))) && dbg) {
            st.interface_present = true;
            dbg->Release();
        }
        ID3D12Debug1* dbg1 = nullptr;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dbg1))) && dbg1) {
            st.interface1_present = true;
            dbg1->Release();
        }
        const int dev = dx12_debug_device_state().load(std::memory_order_relaxed);
        st.device_probed = (dev >= 0);
        st.device_info_queue = (dev == 1);
        return st;
    }

    // ===== T5：线程私有 fence CPU 等待事件 =====
    // 解除既有硬契约「同一时刻至多一次 DIRECT fence CPU 等待」（V2 多帧并发提交
    // 要求每队列 fence 多值在飞 + 按帧等待）：每次 CPU wait 使用调用线程私有的
    // 手动复位事件，ResetEvent / SetEventOnCompletion / WaitForSingleObject 全部落
    // 在同一私有句柄上——多线程并发等待同一 fence 的不同值互不干扰（fence 侧
    // SetEventOnCompletion 本就支持多事件、多值单调在飞）。私有性由 static thread_local
    // 存储保证（修复轮 P1：原先漏写 thread_local ⇒ 进程级共享单事件，多线程打同一
    // 句柄会互相提前唤醒/漏信号）；线程退出时 thread_local 对象析构 RAII CloseHandle；
    // 从不等待的线程不创建句柄。V1 / 训练路径（单线程等待）语义与次数不变。
    struct thread_fence_wait_event {
        HANDLE handle = nullptr;
        HANDLE get() {
            if (!handle) handle = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            return handle;
        }
        ~thread_fence_wait_event() {
            if (handle) CloseHandle(handle);
        }
    };
    inline HANDLE current_fence_wait_event() {
        // T5 修复轮 P1：必须 thread_local——否则本函数返回进程级共享单事件，
        // 多线程并发 ResetEvent/SetEventOnCompletion/WaitForSingleObject 打同一句柄
        // 会互相提前唤醒/漏信号（B-3 单等待契约并未真正解除）。thread_local 下每个
        // 调用线程独享一份，线程退出时本对象析构自动 CloseHandle。
        static thread_local thread_fence_wait_event ev;
        return ev.get();
    }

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
                                // GPU选择信息合并为多行块输出（格式对齐 <OpenGL_Context> 多行风格）
                                print(MES::_inf, "<DX12_Context> GPU选择信息:");
                                print(MES::_inf, "  - 模式: " + selector.selection_mode_to_string(config.mode));
                                print(MES::_inf, "  - GPU: " + result.selected_name + " (索引: " + std::to_string(result.selected_index) + ")");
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

            // T5 R10：探测并打印 D3D12 调试层状态（实证口径 = 设备 QI(ID3D12InfoQueue)，
            // 调试层开启有 2–3 倍性能开销 ⇒ 基准/性能结论必须带该字段，ON 时测量无效）
            {
                ComPtr<ID3D12InfoQueue> info_queue;
                const bool iq_ok = m_device &&
                    SUCCEEDED(m_device.As(&info_queue)) && info_queue;
                dx12_debug_device_state().store(iq_ok ? 1 : 0, std::memory_order_relaxed);
                const auto st = probe_dx12_debug_layer();
                if (st.enabled()) {
                    print(MES::_war, "<DX12_Context> D3D12 调试层: {}",
                          st.label());
                    print(MES::_war, "<DX12_Context> 提示：调试层按 dispatch 计开销，"
                          "本进程的性能断言须标注「测量无效（带调试层）」并跳过");
                } else {
                    print(MES::_inf, "<DX12_Context> D3D12 调试层: {}", st.label());
                }
            }

            // 对齐 OpenGL 后端格式，输出 Direct3D 12 硬件信息
            print_dx12_info();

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
            // T2b：共享 SRV 表堆随上下文释放（命令侧不得持有该堆的裸指针跨 shutdown）
            m_srv_table_heap.Reset();
            m_srv_table_descriptor_size = 0;
            m_sampler_table_heap.Reset();
            m_sampler_table_descriptor_size = 0;
            m_swap_chain.Reset();
            for (auto& buffer : m_render_targets) {
                buffer.Reset();
            }
            // T9：深度资源随上下文一同释放（状态复位为 COMMON，重建时再转）
            m_depth_stencil.Reset();
            m_depth_state = D3D12_RESOURCE_STATE_COMMON;
            m_depth_width = 0;
            m_depth_height = 0;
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
            m_transfer_fence.Reset();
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

        /// 关联原生窗口（context 抽象约定：native_window_handle 为 HWND）
        /// 创建 DX12 设备与窗口交换链，供上层只依赖 rhi::context 抽象接入
        bool attach_to_window(void* native_window_handle, uint32_t width, uint32_t height) override {
            if (!native_window_handle || width == 0 || height == 0) return false;
            return initialize_with_window(static_cast<HWND>(native_window_handle),
                                          static_cast<int>(width), static_cast<int>(height));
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

        // ===== T2b：设备级共享 shader-visible SRV 表堆（多贴图绑定）=====
        // 归属口径与 m_dsv_heap 同构：堆由本上下文持有、只建一次、shutdown 释放；
        // 命令侧只往槽位拷描述符，不新建堆、不持有堆。
        //
        // 容量 256（k_srv_table_capacity）：T2c-a 按 span 口径复算后由 64 扩到 256。
        // 复算依据（实测 PMX 资产，见 docs/rhi_dev_log.md 的 T2c-a 节）：三槽材质
        // 逐 draw 从 t0 起一次绑全 ⇒ 每次占 span = 3 槽；单段录制内需要的槽数
        // = 3 * 该段绘制材质数。实测最大单模型 34 材质（102 槽）、最大目录组
        // 80 材质（240 槽），故 64 会在 22 个材质后回绕，256 留出余量；
        // 命令侧另有「三元组缓存表槽」复用相同 (base, sphere, toon) 组合，
        // 实测最大唯一三元组 32（96 槽）⇒ 256 槽利用率不超过 37.5%。
        // 每 draw 只需拷 N <= 3 个描述符；256 仍远低于 D3D12 单堆 100 万上限。
        // 创建时机两处：create_descriptor_heaps()（有窗口路径，与 rtv/dsv 同批）
        // 与 ensure_srv_table_heap()（无窗口路径的按需懒建），二者幂等。
        static const UINT k_srv_table_capacity = 256;

        /// 确保共享 SRV 表堆已建好（幂等；无设备时返回 false）
        bool ensure_srv_table_heap() {
            if (m_srv_table_heap) return true;
            if (!m_device) return false;

            D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
            heap_desc.NumDescriptors = k_srv_table_capacity;
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            heap_desc.NodeMask = 0;

            HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_srv_table_heap));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建共享 SRV 表堆失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                m_srv_table_heap.Reset();
                return false;
            }
            m_srv_table_descriptor_size = m_device->GetDescriptorHandleIncrementSize(
                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            print(MES::_inf, "<DX12_Context> 共享 SRV 表堆已创建: " +
                  std::to_string(k_srv_table_capacity) + " 个描述符");
            return true;
        }

        /// 共享 SRV 表堆（未建好返回 nullptr）
        ID3D12DescriptorHeap* get_srv_table_heap() {
            if (!m_srv_table_heap) ensure_srv_table_heap();
            return m_srv_table_heap.Get();
        }

        /// 表堆第 slot 个描述符的 CPU 句柄（越界或未建堆返回空句柄）
        D3D12_CPU_DESCRIPTOR_HANDLE get_srv_table_cpu_handle(uint32_t slot) {
            if (!get_srv_table_heap() || slot >= k_srv_table_capacity) {
                return D3D12_CPU_DESCRIPTOR_HANDLE{};
            }
            D3D12_CPU_DESCRIPTOR_HANDLE handle =
                m_srv_table_heap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += static_cast<SIZE_T>(slot) * m_srv_table_descriptor_size;
            return handle;
        }

        /// 表堆起始的 GPU 句柄（供 SetGraphicsRootDescriptorTable）
        D3D12_GPU_DESCRIPTOR_HANDLE get_srv_table_gpu_handle() {
            if (!get_srv_table_heap()) {
                return D3D12_GPU_DESCRIPTOR_HANDLE{};
            }
            return m_srv_table_heap->GetGPUDescriptorHandleForHeapStart();
        }

        /// 表堆容量（描述符个数）
        UINT srv_table_capacity() const { return k_srv_table_capacity; }

        /// 表堆描述符步长（CBV_SRV_UAV；未建堆时为 0）
        UINT get_srv_table_descriptor_size() const { return m_srv_table_descriptor_size; }

        // T4 反哺：共享 shader-visible 采样器表堆（4 槽，slot 0 = 默认线性+CLAMP）
        static const UINT k_sampler_table_capacity = 4;

        bool ensure_sampler_table_heap() {
            if (m_sampler_table_heap) return true;
            if (!m_device) return false;
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
            heap_desc.NumDescriptors = k_sampler_table_capacity;
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            heap_desc.NodeMask = 0;
            HRESULT hr = m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_sampler_table_heap));
            if (FAILED(hr)) {
                m_sampler_table_heap.Reset();
                return false;
            }
            m_sampler_table_descriptor_size = m_device->GetDescriptorHandleIncrementSize(
                D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            D3D12_SAMPLER_DESC desc = {};
            desc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            desc.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
            desc.MinLOD = -D3D12_FLOAT32_MAX;
            desc.MaxLOD = D3D12_FLOAT32_MAX;
            m_device->CreateSampler(&desc, m_sampler_table_heap->GetCPUDescriptorHandleForHeapStart());
            return true;
        }

        ID3D12DescriptorHeap* get_sampler_table_heap() {
            if (!m_sampler_table_heap) ensure_sampler_table_heap();
            return m_sampler_table_heap.Get();
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_sampler_table_cpu_handle(UINT slot) {
            if (!get_sampler_table_heap() || slot >= k_sampler_table_capacity) {
                return D3D12_CPU_DESCRIPTOR_HANDLE{};
            }
            D3D12_CPU_DESCRIPTOR_HANDLE h = m_sampler_table_heap->GetCPUDescriptorHandleForHeapStart();
            h.ptr += static_cast<SIZE_T>(slot) * m_sampler_table_descriptor_size;
            return h;
        }

        D3D12_GPU_DESCRIPTOR_HANDLE get_sampler_table_gpu_handle(UINT slot = 0) {
            if (!get_sampler_table_heap()) return D3D12_GPU_DESCRIPTOR_HANDLE{};
            D3D12_GPU_DESCRIPTOR_HANDLE h = m_sampler_table_heap->GetGPUDescriptorHandleForHeapStart();
            h.ptr += static_cast<UINT64>(slot) * m_sampler_table_descriptor_size;
            return h;
        }

        void set_sampler_desc(UINT slot, const D3D12_SAMPLER_DESC& desc) {
            if (slot == 0 || slot >= k_sampler_table_capacity || !get_sampler_table_heap()) return;
            m_device->CreateSampler(&desc, get_sampler_table_cpu_handle(slot));
        }

        UINT sampler_table_capacity() const { return k_sampler_table_capacity; }

        // 诊断：从当前 back buffer 读回 (0,0) 像素，确认渲染是否真的写入 swapchain
        uint32_t readback_pixel_debug() {
            if (!m_device || !m_swap_chain) return 0xFFFFFFFF;
            ID3D12Resource* bb = get_current_render_target();
            if (!bb) return 0xFFFFFFFF;
            D3D12_RESOURCE_DESC td = bb->GetDesc();
            const UINT pitch = 4;
            D3D12_RESOURCE_DESC rd = {};
            rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rd.Width = pitch; rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
            rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_READBACK;
            hp.CreationNodeMask = 1; hp.VisibleNodeMask = 1;
            ComPtr<ID3D12Resource> rb;
            if (FAILED(m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb)))) return 0xFFFFFFFF;
            ComPtr<ID3D12CommandAllocator> alloc;
            ComPtr<ID3D12GraphicsCommandList> cmd;
            if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)))) return 0xFFFFFFFF;
            if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)))) return 0xFFFFFFFF;
            const UINT frame = get_current_frame_index();
            const D3D12_RESOURCE_STATES cur = get_backbuffer_state(frame);
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = bb; b.Transition.Subresource = 0;
            b.Transition.StateBefore = cur; b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd->ResourceBarrier(1, &b);
            D3D12_TEXTURE_COPY_LOCATION dst = {};
            dst.pResource = rb.Get(); dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint.Footprint.Width = 1; dst.PlacedFootprint.Footprint.Height = 1;
            dst.PlacedFootprint.Footprint.Depth = 1; dst.PlacedFootprint.Footprint.RowPitch = pitch;
            dst.PlacedFootprint.Footprint.Format = td.Format;
            D3D12_TEXTURE_COPY_LOCATION src = {};
            src.pResource = bb; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
            cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE; b.Transition.StateAfter = cur;
            cmd->ResourceBarrier(1, &b);
            cmd->Close();
            ID3D12CommandList* lists[] = { cmd.Get() };
            m_command_queue->ExecuteCommandLists(1, lists);
            wait_for_gpu();
            uint32_t px = 0xFFFFFFFF;
            void* p = nullptr;
            D3D12_RANGE rr = { 0, 4 };
            if (SUCCEEDED(rb->Map(0, &rr, &p))) { std::memcpy(&px, p, 4); rb->Unmap(0, nullptr); }
            return px;
        }

        // 诊断：用全新独立命令列表直接 clear 当前 back buffer（绕过 UI 命令录制链）
        void clear_back_buffer_test() {
            if (!m_device || !m_swap_chain) return;
            ID3D12Resource* bb = get_current_render_target();
            if (!bb) return;
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = get_current_rtv_handle();
            const UINT frame = get_current_frame_index();
            const D3D12_RESOURCE_STATES cur = get_backbuffer_state(frame);
            ComPtr<ID3D12CommandAllocator> alloc;
            ComPtr<ID3D12GraphicsCommandList> cmd;
            if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc)))) return;
            if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)))) return;
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = bb; b.Transition.Subresource = 0;
            b.Transition.StateBefore = cur; b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
            cmd->ResourceBarrier(1, &b);
            float red[4] = { 1, 0, 0, 1 };
            cmd->ClearRenderTargetView(rtv, red, 0, nullptr);
            cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET; b.Transition.StateAfter = cur;
            cmd->ResourceBarrier(1, &b);
            cmd->Close();
            ID3D12CommandList* lists[] = { cmd.Get() };
            m_command_queue->ExecuteCommandLists(1, lists);
            wait_for_gpu();
            set_backbuffer_state(frame, cur);
            print(MES::_inf, "<DX12_Context> 独立 clear 测试已提交");
        }

        void present() {
            if (m_swap_chain) {
                m_swap_chain->Present(1, 0);
                UINT old_idx = m_current_frame_index;
                m_current_frame_index = m_swap_chain->GetCurrentBackBufferIndex();
                // T9：深度附件在 Present 前后保持 DEPTH_WRITE（每帧只清不重建），
                // 跨帧复用同一张深度是合法的（D3D12 允许同一资源跨帧保持 DEPTH_WRITE，
                // 前提是每帧清深度）。此处不重置深度状态（重置会导致下一帧重复
                // 发起 COMMON→DEPTH_WRITE 转换而资源实际已是 DEPTH_WRITE = 非法屏障）。
                // 诊断：比较 m_render_targets[index] 与 swapchain GetBuffer 是否为同一资源
                ComPtr<ID3D12Resource> cur;
                if (SUCCEEDED(m_swap_chain->GetBuffer(m_current_frame_index, IID_PPV_ARGS(&cur)))) {
                    uintptr_t tracked = 0;
                    if (m_current_frame_index < m_render_targets.size() && m_render_targets[m_current_frame_index])
                        tracked = reinterpret_cast<uintptr_t>(m_render_targets[m_current_frame_index].Get());
                    /*print(MES::_inf, "<DX12_Context> present 后 idx=" +
                          std::to_string(m_current_frame_index) +
                          " tracked=" + std::to_string(static_cast<long long>(tracked)) +
                          " swapBuf=" + std::to_string(static_cast<long long>(reinterpret_cast<uintptr_t>(cur.Get()))));*/
                }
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
            
            // 验证重建结果
            print(MES::_inf, "<DX12_Context> 交换链重建完成: " + 
                  std::to_string(width) + "x" + std::to_string(height));
        }

        ID3D12Resource* get_current_render_target() const {
            if (m_render_targets.empty() || m_current_frame_index >= m_render_targets.size()) {
                return nullptr;
            }
            return m_render_targets[m_current_frame_index].Get();
        }

        // ===== 回缓冲资源状态跟踪（UI 出图链路，官方样例模式）=====
        // 记录驱动侧每个回缓冲的当前状态；begin/end_ui_render_pass 按此做
        // 「跟踪态→RENDER_TARGET→PRESENT」显式转换并更新，首帧（COMMON）与
        // 后续帧（PRESENT）自动适配，无需任何一次性预转换屏障。
        D3D12_RESOURCE_STATES get_backbuffer_state(UINT frame_index) const {
            if (frame_index < m_backbuffer_states.size()) return m_backbuffer_states[frame_index];
            return D3D12_RESOURCE_STATE_COMMON;
        }
        void set_backbuffer_state(UINT frame_index, D3D12_RESOURCE_STATES state) {
            if (frame_index < m_backbuffer_states.size()) m_backbuffer_states[frame_index] = state;
        }

        D3D12_CPU_DESCRIPTOR_HANDLE get_current_rtv_handle() const {
            if (!m_rtv_heap) return D3D12_CPU_DESCRIPTOR_HANDLE{};
            D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtv_heap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += m_current_frame_index * m_rtv_descriptor_size;
            return handle;
        }

        static const UINT k_min_frame_count = 1;
        // T5：帧数从硬编码 2 改为可配（默认 2 = 旧行为）。调用方（V2 引擎经
        // compute_context::request_frame_count）应传 ≥ 自身 max_inflight 的值；
        // 交换链已创建后拒绝修改（需 resize 重建，交 attach 路径处理）。
        bool set_frame_count(unsigned n) override {
            if (m_swap_chain) {
                print(MES::_war, "<DX12_Context> set_frame_count: 交换链已创建，忽略（需先释放窗口关联）");
                return false;
            }
            const UINT want = (n < k_min_frame_count) ? k_min_frame_count : static_cast<UINT>(n);
            if (want != m_frame_count) {
                print(MES::_log, "<DX12_Context> 帧数配置: {} -> {}（≥max_inflight 口径，T5）",
                      m_frame_count, want);
                m_frame_count = want;
            }
            return true;
        }

        unsigned frame_count() const override { return m_frame_count; }

        bool wait_for_gpu(DWORD timeout_ms = 5000) {
            return wait_for_queue(m_command_queue.Get(), m_fence.Get(), m_fence_value,
                                  timeout_ms, "Direct");
        }

        // ===== L2-A：按队列等待（COMPUTE / COPY 硬件队列独立 fence） =====
        bool wait_for_compute_gpu(DWORD timeout_ms = 5000) {
            return wait_for_queue(m_compute_queue.Get(), m_fence_compute.Get(), m_fence_value_compute,
                                  timeout_ms, "Compute");
        }

        bool wait_for_copy_gpu(DWORD timeout_ms = 5000) {
            return wait_for_queue(m_copy_queue.Get(), m_fence_copy.Get(), m_fence_value_copy,
                                  timeout_ms, "Copy");
        }

        // ===== T2-A：延迟提交的 Signal / 按值等待（批尾同步收窄 T5 / 亚批流水 T13 基建）=====
        // signal_direct_no_wait：提交后登记完成点，CPU 不阻塞；返回可等待 fence 值。
        // 与 wait_for_queue 共用 m_fence_value 单调计数 ⇒ 两路取值互不重复且全局单调，
        // 「等值 v」语义 = DIRECT 队列上所有 ≤v 信号时刻已提交的命令（提交时刻前缀，
        // 非 wait_for_gpu 那种「等调用时刻最新值」的全量等待）。
        UINT64 signal_direct_no_wait() {
            if (!m_command_queue || !m_fence) {
                print(MES::_err, "<DX12_Context> signal_direct_no_wait: 命令队列或fence为空");
                return 0;
            }
            const UINT64 fence_value_now = m_fence_value.fetch_add(1);
            HRESULT hr = m_command_queue->Signal(m_fence.Get(), fence_value_now);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> signal_direct_no_wait: Signal失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                return 0;
            }
            return fence_value_now;
        }

        // 等待 signal_direct_no_wait 返回的值（不新发 Signal；已完成值 ≥ 目标 → 快速路径）。
        // T5：等待事件改为调用线程私有（current_fence_wait_event），与 wait_for_queue
        // 共用的 m_fence_event 契约「同一时刻至多一次 DIRECT fence CPU 等待」已解除——
        // V2 多帧并发提交下多线程可同时按各自帧的 fence 值等待（多值在飞、互不干扰）。
        // 既有调用方（V1 逐算子批尾 / 训练批尾 / 测试 wait_deferred）语义不变。
        bool wait_for_direct_fence_value(UINT64 value, DWORD timeout_ms = 5000) {
            if (value == 0) return true;  // 无待等（调用方按 0 过滤后仍防御性放行）
            if (!m_fence) {
                print(MES::_err, "<DX12_Context> wait_for_direct_fence_value: fence为空");
                return false;
            }
            // N3 观测：与 wait_for_queue 对称记一次（实际等待路径；快速路径也计）
            // T1：DSWY_PERF_FENCE_STATS=0 时本段整段消失（见 rhi/types.h）
#if DSWY_PERF_FENCE_STATS
            note_fence_wait();
            // T5-R0：次数旁增加耗时累计（快速路径析构 ≈0；成功路径=SetEvent+Wait 阻塞段）
            fence_wait_elapsed waited;
#endif
            if (m_fence->GetCompletedValue() >= value) return true;
            HANDLE fence_event = current_fence_wait_event();
            ResetEvent(fence_event);
            HRESULT hr = m_fence->SetEventOnCompletion(value, fence_event);
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> wait_for_direct_fence_value: SetEventOnCompletion失败");
                return false;
            }
            DWORD ret = WaitForSingleObject(fence_event, timeout_ms);
            if (ret != WAIT_OBJECT_0) {
                if (FAILED(m_device->GetDeviceRemovedReason())) {
                    print(MES::_err, "<DX12_Context> GPU设备已被移除(TDR)，延迟等待GPU超时");
                } else if (ret == WAIT_TIMEOUT) {
                    print(MES::_err, "<DX12_Context> 等待延迟提交fence超时(" +
                          std::to_string(timeout_ms) + "ms), value=" + std::to_string(value) +
                          ", completed=" + std::to_string(m_fence->GetCompletedValue()));
                } else {
                    print(MES::_err, "<DX12_Context> wait_for_direct_fence_value WaitForSingleObject失败, ret=" +
                          std::to_string(static_cast<unsigned long>(ret)));
                }
                return false;
            }
            return true;
        }

        // ===== R1：传输衔接 fence（DIRECT↔COPY 跨队列 GPU 侧 Wait）=====
        // 仅供 upload/download 三段式传输做队列间衔接；CPU 不在此 fence 上中间阻塞，
        // 终点仍走 wait_for_gpu（DIRECT 队列 fence）。与三队列各自的 m_fence* 互不混用。
        bool ensure_transfer_fence() {
            if (m_transfer_fence) return true;
            if (!m_device) return false;
            HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_transfer_fence));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建传输衔接 fence 失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                m_transfer_fence.Reset();
                return false;
            }
            m_transfer_fence_value = 1;
            return true;
        }

        ID3D12Fence* get_transfer_fence() const {
            return m_transfer_fence.Get();
        }

        // 单调递增的衔接 fence 值（Signal/Wait 必须配对使用同一次分配值）
        UINT64 next_transfer_fence_value() {
            return m_transfer_fence_value.fetch_add(1);
        }

        uint32_t get_current_frame_index() const {
            return m_current_frame_index;
        }

        // ===== T9：回缓冲深度附件（交换链深度资源，rhi 侧持有）=====
        // 归属口径（E1）：GL 的深度由默认帧缓冲隐式持有、调用方从不管资源；
        // DX12 交换链不自带深度 ⇒ 由本上下文建一张与回缓冲同尺寸的
        // D32_FLOAT 深度 + 1 个 DSV 描述符（复用 m_dsv_heap 的 1 个槽位）。
        // 生命周期：create_render_targets() 内建（首建与 resize 共用同一条路径，
        // 天然跟随尺寸）→ resize() 经同路径重建 → shutdown() 内 Reset。
        // 状态纪律（D4）：初态 COMMON；开深度时按跟踪值发起 一次
        // COMMON→DEPTH_WRITE 转换，之后跨帧保持 DEPTH_WRITE（每帧只清不重建）；
        // resize 后资源重建 ⇒ 状态复位 COMMON。禁止每帧重复转换
        // （重复转换 = 非法屏障 ⇒ debug layer 报错甚至设备移除）。
        // 格式纪律（D2）：深度格式恒为 D32_FLOAT；PSO 的
        // rendering.depth_attachment_format 必须严格一致（不一致 ⇒ 校验层报错）。
        // 已知限制：m_dsv_heap 只有 1 个描述符（单张深度够用）；m_frame_count=2
        // 但本示例每帧 submit_and_wait ⇒ 单张深度安全（将来改异步双帧需每回缓冲一张）。

        /// 确保回缓冲深度附件已按当前尺寸建好（幂等；尺寸变化时重建）
        bool ensure_backbuffer_depth() {
            if (!m_device || !m_dsv_heap) return false;
            const UINT w = static_cast<UINT>(m_width);
            const UINT h = static_cast<UINT>(m_height);
            if (w == 0 || h == 0) return false;
            if (m_depth_stencil && m_depth_width == w && m_depth_height == h) {
                return true;   // 已存在且尺寸一致
            }
            return create_backbuffer_depth(w, h);
        }

        /// 深度资源（未建好返回 nullptr）
        ID3D12Resource* get_backbuffer_depth() const {
            return m_depth_stencil.Get();
        }

        /// 深度视图描述符（未建好返回空句柄）
        D3D12_CPU_DESCRIPTOR_HANDLE get_backbuffer_depth_dsv() const {
            if (!m_depth_stencil || !m_dsv_heap) return {};
            return m_dsv_heap->GetCPUDescriptorHandleForHeapStart();
        }

        /// 深度资源当前状态（供命令侧发起转换）
        D3D12_RESOURCE_STATES get_backbuffer_depth_state() const {
            return m_depth_state;
        }

        /// 更新深度资源状态跟踪（命令侧转换后回写）
        void set_backbuffer_depth_state(D3D12_RESOURCE_STATES state) {
            m_depth_state = state;
        }

        /// 深度附件是否已就绪
        bool has_backbuffer_depth() const {
            return m_depth_stencil != nullptr;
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
        // 输出 Direct3D 12 硬件信息（格式与 OpenGL 后端对齐）
        void print_dx12_info() {
            if (!m_device) return;

            // 通过设备反查其对应的 DXGI 适配器（覆盖 GPU 选择失败回退默认设备的场景）
            ComPtr<IDXGIDevice> dxgi_device;
            if (FAILED(m_device->QueryInterface(IID_PPV_ARGS(&dxgi_device)))) return;
            ComPtr<IDXGIAdapter1> adapter;
            // IDXGIDevice::GetAdapter 仅接受 IDXGIAdapter，先取基类接口再查询 IDXGIAdapter1
            ComPtr<IDXGIAdapter> base_adapter;
            if (FAILED(dxgi_device->GetAdapter(base_adapter.GetAddressOf()))) return;
            if (FAILED(base_adapter.As(&adapter))) return;
            DXGI_ADAPTER_DESC1 desc = {};
            if (FAILED(adapter->GetDesc1(&desc))) return;

            char name[256];
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name), nullptr, nullptr);

            // 查询设备支持的最高功能级别作为版本信息
            D3D_FEATURE_LEVEL levels[] = {
                D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1,
                D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_2
            };
            D3D12_FEATURE_DATA_FEATURE_LEVELS fl_data = {};
            fl_data.NumFeatureLevels = 5;
            fl_data.pFeatureLevelsRequested = levels;
            D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
            if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_FEATURE_LEVELS,
                                                        &fl_data, sizeof(fl_data)))) {
                fl = fl_data.MaxSupportedFeatureLevel;
            }

            print(MES::_inf, "<DX12_Context> DirectX 12信息:");
            print(MES::_inf, "  - 厂商: " + vendor_id_to_string(desc.VendorId));
            print(MES::_inf, "  - 渲染器: " + std::string(name));
            print(MES::_inf, "  - 版本: Direct3D 12 (功能级别 " + feature_level_to_string(fl) + ")");
            print(MES::_inf, "  - 显存: " + std::to_string(desc.DedicatedVideoMemory / (1024 * 1024)) + " MB");
        }

        // 将 PCI 厂商 ID 转换为可读名称
        static std::string vendor_id_to_string(uint32_t vendor_id) {
            switch (vendor_id) {
                case 0x10DE: return "NVIDIA Corporation";
                case 0x1002:
                case 0x1022: return "ATI Technologies Inc. (AMD)";
                case 0x8086:
                case 0x8087: return "Intel Corporation";
                case 0x1414: return "Microsoft Corporation";
                case 0x5143: return "Qualcomm";
                default: {
                    char buf[16];
                    snprintf(buf, sizeof(buf), "未知 (0x%04X)", static_cast<int>(vendor_id));
                    return std::string(buf);
                }
            }
        }

        // 将功能级别转换为可读字符串
        static std::string feature_level_to_string(D3D_FEATURE_LEVEL fl) {
            switch (fl) {
                case D3D_FEATURE_LEVEL_11_0: return "11.0";
                case D3D_FEATURE_LEVEL_11_1: return "11.1";
                case D3D_FEATURE_LEVEL_12_0: return "12.0";
                case D3D_FEATURE_LEVEL_12_1: return "12.1";
                case D3D_FEATURE_LEVEL_12_2: return "12.2";
                default: return "未知";
            }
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

            // 三队列全部创建成功后统一输出信息块（格式对齐 <OpenGL_Context> 多行风格）
            print(MES::_inf, "<DX12_Context> 队列创建信息:");
            print(MES::_inf, "  - 直接队列");
            print(MES::_inf, "  - 计算队列");
            print(MES::_inf, "  - 拷贝队列");

            return true;
        }

    private:

        // 泛化按队列等待：对指定硬件队列插入 Signal，再 CPU 等待其 fence 完成。
        // 用于 wait_for_gpu / wait_for_compute_gpu / wait_for_copy_gpu（三队列独立同步）。
        // T5：等待事件用调用线程私有的 current_fence_wait_event()（多线程并发等待
        // 同一/不同队列 fence 均安全；m_fence_*_event 成员保留创建但不再参与等待）。
        bool wait_for_queue(ID3D12CommandQueue* queue, ID3D12Fence* fence,
                            std::atomic<UINT64>& fence_value,
                            DWORD timeout_ms, const char* name) {
            if (!queue || !fence) {
                print(MES::_err, std::string("<DX12_Context> wait_for_") + name + ": 命令队列或fence为空");
                return false;
            }

            // N3 观测：每次进入 fence 等待路径记一次（含快速路径；纯计数）
            // T1：DSWY_PERF_FENCE_STATS=0 时本段整段消失（见 rhi/types.h）
#if DSWY_PERF_FENCE_STATS
            note_fence_wait();
            // T5-R0：次数旁增加耗时累计（成功路径=Signal+快速路径检查+Wait 阻塞段；
            // 失败路径含错误打印属罕见分支，观测用途可容忍）
            fence_wait_elapsed waited;
#endif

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

            // 线程私有事件：重置后再注册完成回调（手动复位；Wait 成功后不自动清除，
            // 同线程下次等待前显式 Reset）。多线程并发等待同一 fence 的不同值互不干扰。
            HANDLE fence_event = current_fence_wait_event();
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

            // 逐队列创建细节降级为 _log（默认过滤但写盘，控制台由"队列创建信息"块统一输出）
            print(MES::_log, std::string("<DX12_Context> 已创建") + name);
            return true;
        }

        bool create_swap_chain() {
            // r2 宿主：经 initialize_with_device 加入共享设备的逻辑上下文可能尚无
            // DXGI 工厂（该路径不建工厂），交换链创建依赖工厂——按需补齐。
            // 已有工厂时本分支不触发，既有调用方（UI 适配器等）零行为变化。
            if (!m_factory) {
                HRESULT factory_hr = CreateDXGIFactory1(IID_PPV_ARGS(&m_factory));
                if (FAILED(factory_hr)) {
                    print(MES::_err, "<DX12_Context> 创建DXGI工厂失败（交换链前置）, HR=" +
                          std::to_string(static_cast<unsigned long>(factory_hr)));
                    return false;
                }
            }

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

            // T2b：共享 shader-visible SRV 表堆（与 rtv/dsv 同批建；失败不阻断出图，
            // 由 ensure_srv_table_heap() 在命令侧按需重试，最坏退回单贴图旧路径）
            if (!ensure_srv_table_heap()) {
                print(MES::_war, "<DX12_Context> 共享 SRV 表堆创建失败，多贴图绑定将退回单贴图路径");
            }

            return true;
        }

        // ===== T9：回缓冲深度附件创建（内部）=====
        // 同尺寸 D32_FLOAT 深度纹理 + 1 个 DSV 描述符（复用 m_dsv_heap 唯一槽位）。
        // 资源状态初态 COMMON（与 D3D12 规范一致，命令侧按跟踪值发起唯一一次转换）。
        bool create_backbuffer_depth(UINT width, UINT height) {
            if (!m_device || !m_dsv_heap) return false;

            // 尺寸变化 ⇒ 先释放旧资源（描述符槽位复用，重建视图）
            m_depth_stencil.Reset();

            D3D12_HEAP_PROPERTIES heap_props = {};
            heap_props.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap_props.CreationNodeMask = 1;
            heap_props.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC desc = {};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Alignment = 0;
            desc.Width = width;
            desc.Height = height;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = DXGI_FORMAT_D32_FLOAT;      // 纯深度无模板（D2）
            desc.SampleDesc.Count = 1;
            desc.SampleDesc.Quality = 0;
            desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

            D3D12_CLEAR_VALUE clear_value = {};
            clear_value.Format = DXGI_FORMAT_D32_FLOAT;
            clear_value.DepthStencil.Depth = 1.0f;
            clear_value.DepthStencil.Stencil = 0;

            HRESULT hr = m_device->CreateCommittedResource(
                &heap_props, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COMMON, &clear_value,
                IID_PPV_ARGS(&m_depth_stencil));
            if (FAILED(hr)) {
                print(MES::_err, "<DX12_Context> 创建回缓冲深度资源失败, HR=" +
                      std::to_string(static_cast<unsigned long>(hr)));
                m_depth_stencil.Reset();
                return false;
            }

            // DSV 视图（m_dsv_heap 唯一描述符槽位 ⇒ 每次重建覆盖同一槽）
            m_device->CreateDepthStencilView(m_depth_stencil.Get(), nullptr,
                m_dsv_heap->GetCPUDescriptorHandleForHeapStart());

            m_depth_width = width;
            m_depth_height = height;
            m_depth_state = D3D12_RESOURCE_STATE_COMMON;   // 重建 ⇒ 状态复位
            m_depth_descriptor_size = m_device->GetDescriptorHandleIncrementSize(
                D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

            print(MES::_inf, "<DX12_Context> 回缓冲深度附件已创建: " +
                  std::to_string(width) + "x" + std::to_string(height) +
                  " D32_FLOAT");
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

            // FLIP_DISCARD 回缓冲 GetBuffer 后初始状态为 COMMON。
            // 不做任何显式屏障（显式转屏障曾在部分驱动上触发设备移除）；
            // 由渲染链路按「跟踪状态 → RENDER_TARGET → PRESENT」逐帧转换，
            // 状态记录在 m_backbuffer_states（初值 COMMON，与驱动实际状态一致）。
            m_backbuffer_states.assign(m_frame_count, D3D12_RESOURCE_STATE_COMMON);

            // T9：深度附件与回缓冲同尺寸（首建与 resize 共用本路径 ⇒ 天然跟随尺寸）。
            // 失败不阻断渲染（无深度降级不崩），由调用方按 has_backbuffer_depth() 判断。
            ensure_backbuffer_depth();

            return true;
        }

        bool m_initialized;
        bool m_enable_debug_layer;

        HWND m_hwnd = nullptr;
        int m_width = 800;
        int m_height = 600;

        // T5：可配帧数（原硬编码 static const 2；默认值保持 2 = 旧行为，见 set_frame_count）
        UINT m_frame_count = 2;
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
        // T2b：设备级共享 shader-visible SRV 表堆（多贴图绑定，容量 k_srv_table_capacity）
        ComPtr<ID3D12DescriptorHeap> m_srv_table_heap;
        UINT m_srv_table_descriptor_size = 0;   ///< 表堆描述符步长（CBV_SRV_UAV）
        ComPtr<ID3D12DescriptorHeap> m_sampler_table_heap;
        UINT m_sampler_table_descriptor_size = 0; ///< 表堆描述符步长（SAMPLER）
        std::vector<ComPtr<ID3D12Resource>> m_render_targets;
        // 回缓冲资源状态跟踪（与 m_render_targets 一一对应；UI 出图链路用）
        std::vector<D3D12_RESOURCE_STATES> m_backbuffer_states;

        UINT m_rtv_descriptor_size = 0;

        // ===== T9：回缓冲深度附件（rhi 侧持有；调用方零资源管理）=====
        ComPtr<ID3D12Resource> m_depth_stencil;   ///< D32_FLOAT 深度纹理（与回缓冲同尺寸）
        D3D12_RESOURCE_STATES m_depth_state = D3D12_RESOURCE_STATE_COMMON;  ///< 深度状态跟踪
        UINT m_depth_width = 0;                  ///< 已建深度的宽度（尺寸比对用）
        UINT m_depth_height = 0;                 ///< 已建深度的高度
        UINT m_depth_descriptor_size = 0;        ///< DSV 描述符步长（m_dsv_heap 复用）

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
        // R1：DIRECT↔COPY 传输衔接 fence（仅 GPU 侧 queue->Wait，CPU 不在中间 wait）
        ComPtr<ID3D12Fence> m_transfer_fence;
        std::atomic<UINT64> m_transfer_fence_value{1};
        std::string m_selected_gpu_name;
    };

}
}

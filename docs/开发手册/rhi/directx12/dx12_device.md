# dx12_device

> 模块文件：`include/rhi/directx12/dx12_device.h`（声明） / 无独立 `.cpp`
> 职责：定义 dx12_fence、dx12_semaphore、dx12_render_pass、dx12_framebuffer、dx12_swapchain 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/directx12/dx12_device.h` 的职责是：定义 dx12_fence、dx12_semaphore、dx12_render_pass、dx12_framebuffer、dx12_swapchain 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `dx12_fence` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_semaphore` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_render_pass` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_framebuffer` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_swapchain` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `dx12_swapchain_texture` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/directx12/dx12_device.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../device.h` | 由源码声明引入 |
| `#include` | `../descriptor_set.h` | 由源码声明引入 |
| `#include` | `../types.h` | 由源码声明引入 |
| `#include` | `dx12_context.h` | 由源码声明引入 |
| `#include` | `dx12_resources.h` | 由源码声明引入 |
| `#include` | `dx12_shader.h` | 由源码声明引入 |
| `#include` | `dx12_pipeline.h` | 由源码声明引入 |
| `#include` | `dx12_command.h` | 由源码声明引入 |
| `#include` | `dx12_descriptor_set.h` | 由源码声明引入 |
| `#include` | `dx12_staging_buffer.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `mutex` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `cstddef` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class dx12_fence`

无公开字段。

### `class dx12_semaphore`

无公开字段。

### `class dx12_render_pass`

无公开字段。

### `class dx12_framebuffer`

无公开字段。

### `class dx12_swapchain`

无公开字段。

### `class dx12_swapchain_texture`

无公开字段。

### `class dx12_device`

mip_level

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `max_compute_work_group_size` | `} info.` | `1024` | 未提供说明 |
| `max_compute_work_group_count` | `info.max_compute_work_group_count[0]` | `65535` | DX12 真实限制查询暂挂起，填保守默认（与 GL Y/Z 上限对齐） |
| `max_compute_work_group_count` | `info.max_compute_work_group_count[1]` | `65535` | DX12 真实限制查询暂挂起，填保守默认（与 GL Y/Z 上限对齐） |
| `max_compute_work_group_count` | `info.max_compute_work_group_count[2]` | `65535` | DX12 真实限制查询暂挂起，填保守默认（与 GL Y/Z 上限对齐） |
| `max_compute_shared_memory_size` | `uint32_t` | `0` | DX12 无用户可寻址的共享内存（LDS）上限概念：HLSL groupshared 由编译器与驱动自行映射到硬件 LDS，D3D12 不提供对应查询接口，故保持 0（未知） |
| `max_storage_buffer_size` | `info.` | `0` | 0 = 未知，调用方按兜底阈值处理 |
| `info` | `return` | `见定义` | 未提供说明 |

### `struct item`

解析为 dx12 缓冲 + 取齐 READBACK 暂存

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `src` | `dx12_staging_buffer*` | `nullptr` | 未提供说明 |
| `rb` | `dx12_transfer_staging_pool::staging*` | `nullptr` | 未提供说明 |
| `out` | `void*` | `nullptr` | 未提供说明 |
| `size` | `size_t` | `0` | 未提供说明 |

### `struct pending_upload_entry`

── DX1 批量上传：一条 pending = 目标 buffer + 已填好的 UPLOAD 暂存 ──

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `dst` | `dx12_staging_buffer*` | `nullptr` | 未提供说明 |
| `up` | `dx12_transfer_staging_pool::staging*` | `nullptr` | 未提供说明 |
| `size` | `size_t` | `0` | 未提供说明 |

### `struct transfer_submit_result`

反例实测：false → fence_wait=3092

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `phase1_ok` | `bool` | `false` | 未提供说明 |
| `phase2_ok` | `bool` | `false` | 未提供说明 |
| `phase3_ok` | `bool` | `false` | 未提供说明 |
| `phase3_ran` | `bool` | `false` | 阶段3是否实际提交（批量语义要求 phase1 成功后必跑） |

## 4. API 参考

### `dx12_fence`

继承关系：`public fence`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_fence() override` | 无 | `析构` | 未提供说明 |
| `bool is_signaled() override { return m_fence->GetCompletedValue() >= m_fence_value` | ) override { return m_fence->GetCompletedValue(: ) override { return m_fence->GetCompletedValue( | `bool` | 未提供说明 |
| `} ID3D12Fence* get_fence() const { return m_fence.Get()` | ) const { return m_fence.Get(: ) const { return m_fence.Get( | `} ID3D12Fence*` | 未提供说明 |
| `} UINT64 get_value() const { return m_fence_value` | 无 | `} UINT64` | 未提供说明 |
| `public: dx12_fence(ID3D12Device* device, bool signaled = false) : m_fence_value(signaled ? 1 : 0) { HRESULT hr = device->CreateFence(m_fence_value, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)); dx12_utils::check_hresult(hr, "创建栅栏"); m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr); if (!m_fence_event) { throw rhi_error("创建栅栏事件失败"); } print(MES::_log, "<DX12_Fence> 创建栅栏"); }` | device: ID3D12Device*, m_fence_event: bool signaled = false) : m_fence_value(signaled ? 1 : 0) { HRESULT hr = device->CreateFence(m_fence_value, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)); dx12_utils::check_hresult(hr, "创建栅栏"); = CreateEvent(nullptr, FALSE, FALSE, nullptr); if (!m_fence_event) { throw rhi_error("创建栅栏事件失败"); } print(MES::_log, "<DX12_Fence> 创建栅栏" | `public:` | 未提供说明 |
| `HRESULT hr = device->CreateFence(m_fence_value, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence))` | m_fence_value: m_fence_value, D3D12_FENCE_FLAG_NONE: D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence): IID_PPV_ARGS(&m_fence) | `HRESULT hr = device->` | 未提供说明 |
| `dx12_utils::check_hresult(hr, "创建栅栏")` | hr: hr, "创建栅栏": "创建栅栏" | `构造` | 未提供说明 |
| `m_fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr)` | nullptr: nullptr, FALSE: FALSE, FALSE: FALSE, nullptr: nullptr | `m_fence_event =` | 未提供说明 |
| `throw rhi_error("创建栅栏事件失败")` | "创建栅栏事件失败": "创建栅栏事件失败" | `throw` | 未提供说明 |
| `print(MES::_log, "<DX12_Fence> 创建栅栏")` | _log: MES::, "<DX12_Fence> 创建栅栏": "<DX12_Fence> 创建栅栏" | `构造` | 未提供说明 |
| `CloseHandle(m_fence_event)` | m_fence_event: m_fence_event | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Fence> 销毁栅栏")` | _log: MES::, "<DX12_Fence> 销毁栅栏": "<DX12_Fence> 销毁栅栏" | `构造` | 未提供说明 |
| `void wait() override { wait_for(INFINITE); }` | INFINITE: ) override { wait_for( | `void` | 未提供说明 |
| `wait_for(INFINITE)` | INFINITE: INFINITE | `构造` | 未提供说明 |
| `void wait_for(DWORD timeout_ms) { if (m_fence->GetCompletedValue() < m_fence_value) { m_fence->SetEventOnCompletion(m_fence_value, m_fence_event); DWORD ret = WaitForSingleObject(m_fence_event, timeout_ms); if (ret != WAIT_OBJECT_0) { print(MES::_err, "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)"); } } }` | DWORD timeout_ms) { if (m_fence->GetCompletedValue() < m_fence_value) { m_fence->SetEventOnCompletion(m_fence_value, m_fence_event); DWORD ret = WaitForSingleObject(m_fence_event, timeout_ms); if (ret !: DWORD timeout_ms) { if (m_fence->GetCompletedValue() < m_fence_value) { m_fence->SetEventOnCompletion(m_fence_value, m_fence_event); DWORD ret = WaitForSingleObject(m_fence_event, timeout_ms); if (ret ! = WAIT_OBJECT_0) { print(MES::_err, "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)" | `void` | 未提供说明 |
| `m_fence->SetEventOnCompletion(m_fence_value, m_fence_event)` | m_fence_value: m_fence_value, m_fence_event: m_fence_event | `m_fence->` | 未提供说明 |
| `DWORD ret = WaitForSingleObject(m_fence_event, timeout_ms)` | m_fence_event: m_fence_event, timeout_ms: timeout_ms | `DWORD ret =` | 未提供说明 |
| `print(MES::_err, "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)")` | _err: MES::, "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)": "<DX12_Fence> 等待栅栏超时(" + std::to_string(timeout_ms) + "ms)" | `构造` | 未提供说明 |
| `void reset() override { m_fence_value++; }` | 无 | `void` | 未提供说明 |
| `return m_fence.Get()` | 无 | `return m_fence.` | 未提供说明 |

### `dx12_semaphore`

继承关系：`public semaphore`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_semaphore() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_semaphore() { print(MES::_log, "<DX12_Semaphore> 创建信号量"); }` | _log: ) { print(MES::, "<DX12_Semaphore> 创建信号量": "<DX12_Semaphore> 创建信号量" | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Semaphore> 创建信号量")` | _log: MES::, "<DX12_Semaphore> 创建信号量": "<DX12_Semaphore> 创建信号量" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Semaphore> 销毁信号量")` | _log: MES::, "<DX12_Semaphore> 销毁信号量": "<DX12_Semaphore> 销毁信号量" | `构造` | 未提供说明 |

### `dx12_render_pass`

继承关系：`public render_pass`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_render_pass() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_render_pass(const render_pass_create_info& create_info = render_pass_create_info()) : m_create_info(create_info) { print(MES::_log, "<DX12_Render_Pass> 创建渲染通道"); }` | create_info: const render_pass_create_info& = render_pass_create_info()) : m_create_info(create_info) { print(MES::_log, "<DX12_Render_Pass> 创建渲染通道": "<DX12_Render_Pass> 创建渲染通道" | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Render_Pass> 创建渲染通道")` | _log: MES::, "<DX12_Render_Pass> 创建渲染通道": "<DX12_Render_Pass> 创建渲染通道" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Render_Pass> 销毁渲染通道")` | _log: MES::, "<DX12_Render_Pass> 销毁渲染通道": "<DX12_Render_Pass> 销毁渲染通道" | `构造` | 未提供说明 |
| `const render_pass_create_info& get_create_info() const { return m_create_info; }` | 无 | `const render_pass_create_info&` | 未提供说明 |

### `dx12_framebuffer`

继承关系：`public framebuffer`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_framebuffer() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_framebuffer([[maybe_unused]] render_pass* render_pass, extents2d extents) : m_extents(extents) { print(MES::_log, "<DX12_Framebuffer> 创建帧缓冲区: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height)); }` | render_pass: [[maybe_unused]] render_pass*, _log: extents2d extents) : m_extents(extents) { print(MES::, "<DX12_Framebuffer> 创建帧缓冲区: 大小: "<DX12_Framebuffer> 创建帧缓冲区: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Framebuffer> 创建帧缓冲区: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height))` | _log: MES::, "<DX12_Framebuffer> 创建帧缓冲区: 大小: "<DX12_Framebuffer> 创建帧缓冲区: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Framebuffer> 销毁帧缓冲区")` | _log: MES::, "<DX12_Framebuffer> 销毁帧缓冲区": "<DX12_Framebuffer> 销毁帧缓冲区" | `构造` | 未提供说明 |
| `extents2d get_extents() const override { return m_extents; }` | 无 | `extents2d` | 未提供说明 |

### `dx12_swapchain`

继承关系：`public swapchain`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_swapchain() override` | 无 | `析构` | 未提供说明 |
| `extents2d get_extents() const override` | 无 | `extents2d` | 未提供说明 |
| `public: dx12_swapchain(dx12_context* context, void* window_handle, extents2d extents) : m_context(context), m_window_handle(window_handle), m_extents(extents) { print(MES::_log, "<DX12_Swapchain> 创建交换链: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height)); }` | context: dx12_context*, window_handle: void*, _log: extents2d extents) : m_context(context), m_window_handle(window_handle), m_extents(extents) { print(MES::, "<DX12_Swapchain> 创建交换链: 大小: "<DX12_Swapchain> 创建交换链: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Swapchain> 创建交换链: 大小=" + std::to_string(extents.width) + "x" + std::to_string(extents.height))` | _log: MES::, "<DX12_Swapchain> 创建交换链: 大小: "<DX12_Swapchain> 创建交换链: 大小 = " + std::to_string(extents.width) + "x" + std::to_string(extents.height) | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Swapchain> 销毁交换链")` | _log: MES::, "<DX12_Swapchain> 销毁交换链": "<DX12_Swapchain> 销毁交换链" | `构造` | 未提供说明 |
| `uint32_t acquire_next_image() override { return m_context->get_current_frame_index(); }` | ) override { return m_context->get_current_frame_index(: ) override { return m_context->get_current_frame_index( | `uint32_t` | 未提供说明 |
| `return m_context->get_current_frame_index()` | 无 | `return m_context->` | 未提供说明 |
| `void present([[maybe_unused]] uint32_t image_index) override { m_context->present(); }` | [[maybe_unused]] uint32_t image_index) override { m_context->present(: [[maybe_unused]] uint32_t image_index) override { m_context->present( | `void` | 未提供说明 |
| `m_context->present()` | 无 | `m_context->` | 未提供说明 |
| `uint32_t get_image_count() const override { return 2; }` | 无 | `uint32_t` | 未提供说明 |
| `std::unique_ptr<texture> get_image(uint32_t index) override { class dx12_swapchain_texture : public texture { public: dx12_swapchain_texture(extents3d extents, uint32_t image_index) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), m_image_index(image_index) { print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + std::to_string(image_index)); } ~dx12_swapchain_texture() override { print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理"); } texture_type get_type() const override { return texture_type::texture_2d; } texture_format get_format() const override { return m_format; } extents3d get_extents() const override { return m_extents; } uint32_t get_mip_levels() const override { return 1; } uint32_t get_array_layers() const override { return 1; } void upload_data(const void* , uint32_t ) override {} void* get_native_handle() const override { return nullptr; } bool readback_pixels( void* , texture_format , uint32_t , uint32_t , uint32_t , uint32_t , [[maybe_unused]] uint32_t = 0 ) override { return false; } uint32_t get_image_index() const { return m_image_index; } bool is_swapchain_texture() const { return true; } private: extents3d m_extents; texture_format m_format; uint32_t m_image_index; }; return std::make_unique<dx12_swapchain_texture>( extents3d{m_extents.width, m_extents.height, 1}, index ); }` | extents: uint32_t index) override { class dx12_swapchain_texture : public texture { public: dx12_swapchain_texture(extents3d, _log: uint32_t image_index) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), m_image_index(image_index) { print(MES::, index: "<DX12_Swapchain_Texture> 创建交换链纹理代理: = " + std::to_string(image_index)); } ~dx12_swapchain_texture() override { print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理"); } texture_type get_type() const override { return texture_type::texture_2d; } texture_format get_format() const override { return m_format; } extents3d get_extents() const override { return m_extents; } uint32_t get_mip_levels() const override { return 1; } uint32_t get_array_layers() const override { return 1; } void upload_data(const void*: "<DX12_Swapchain_Texture> 销毁交换链纹理代理"); } texture_type get_type() const override { return texture_type::texture_2d; } texture_format get_format() const override { return m_format; } extents3d get_extents() const override { return m_extents; } uint32_t get_mip_levels() const override { return 1; } uint32_t get_array_layers() const override { return 1; } void upload_data(const void*, uint32_t ) override {} void* get_native_handle() const override { return nullptr; } bool readback_pixels( void*: uint32_t ) override {} void* get_native_handle() const override { return nullptr; } bool readback_pixels( void*, texture_format: texture_format, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: [[maybe_unused]] = 0 ) override { return false; } uint32_t get_image_index() const { return m_image_index; } bool is_swapchain_texture() const { return true; } private: extents3d m_extents; texture_format m_format; uint32_t m_image_index; }; return std::make_unique<dx12_swapchain_texture>( extents3d{m_extents.width, height: m_extents., 1}: 1}, index: index | `std::unique_ptr<texture>` | 未提供说明 |
| `public: dx12_swapchain_texture(extents3d extents, uint32_t image_index) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), m_image_index(image_index) { print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + std::to_string(image_index)); }` | extents: extents3d, _log: uint32_t image_index) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), m_image_index(image_index) { print(MES::, index: "<DX12_Swapchain_Texture> 创建交换链纹理代理: = " + std::to_string(image_index) | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + std::to_string(image_index))` | _log: MES::, index: "<DX12_Swapchain_Texture> 创建交换链纹理代理: = " + std::to_string(image_index) | `构造` | 未提供说明 |
| `~dx12_swapchain_texture() override { print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理"); }` | 无 | `析构` | 未提供说明 |
| `print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理")` | _log: MES::, "<DX12_Swapchain_Texture> 销毁交换链纹理代理": "<DX12_Swapchain_Texture> 销毁交换链纹理代理" | `构造` | 未提供说明 |
| `texture_type get_type() const override { return texture_type::texture_2d; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* , uint32_t ) override {}` | const void*: const void*, uint32_t: uint32_t | `void` | 交换链纹理代理不支持数据上传和原生句柄获取 |
| `void* get_native_handle() const override { return nullptr; }` | 无 | `void*` | 未提供说明 |
| `bool readback_pixels( void* , texture_format , uint32_t , uint32_t , uint32_t , uint32_t , [[maybe_unused]] uint32_t = 0 ) override { return false; }` | void*: void*, texture_format: texture_format, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: [[maybe_unused]] = 0 | `bool` | 交换链纹理 readback 不支持（需通过 swapchain present 后读回） |
| `uint32_t get_image_index() const { return m_image_index; }` | 无 | `uint32_t` | 未提供说明 |
| `bool is_swapchain_texture() const { return true; }` | 无 | `bool` | 未提供说明 |

### `dx12_swapchain_texture`

继承关系：`public texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_swapchain_texture() override` | 无 | `析构` | 未提供说明 |
| `public: dx12_swapchain_texture(extents3d extents, uint32_t image_index) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), m_image_index(image_index) { print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + std::to_string(image_index)); }` | extents: extents3d, _log: uint32_t image_index) : m_extents(extents), m_format(texture_format::b8g8r8a8_unorm), m_image_index(image_index) { print(MES::, index: "<DX12_Swapchain_Texture> 创建交换链纹理代理: = " + std::to_string(image_index) | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Swapchain_Texture> 创建交换链纹理代理: index=" + std::to_string(image_index))` | _log: MES::, index: "<DX12_Swapchain_Texture> 创建交换链纹理代理: = " + std::to_string(image_index) | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Swapchain_Texture> 销毁交换链纹理代理")` | _log: MES::, "<DX12_Swapchain_Texture> 销毁交换链纹理代理": "<DX12_Swapchain_Texture> 销毁交换链纹理代理" | `构造` | 未提供说明 |
| `texture_type get_type() const override { return texture_type::texture_2d; }` | 无 | `texture_type` | 未提供说明 |
| `texture_format get_format() const override { return m_format; }` | 无 | `texture_format` | 未提供说明 |
| `extents3d get_extents() const override { return m_extents; }` | 无 | `extents3d` | 未提供说明 |
| `uint32_t get_mip_levels() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `uint32_t get_array_layers() const override { return 1; }` | 无 | `uint32_t` | 未提供说明 |
| `void upload_data(const void* , uint32_t ) override {}` | const void*: const void*, uint32_t: uint32_t | `void` | 交换链纹理代理不支持数据上传和原生句柄获取 |
| `void* get_native_handle() const override { return nullptr; }` | 无 | `void*` | 未提供说明 |
| `bool readback_pixels( void* , texture_format , uint32_t , uint32_t , uint32_t , uint32_t , [[maybe_unused]] uint32_t = 0 ) override { return false; }` | void*: void*, texture_format: texture_format, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: uint32_t, uint32_t: [[maybe_unused]] = 0 | `bool` | 交换链纹理 readback 不支持（需通过 swapchain present 后读回） |
| `uint32_t get_image_index() const { return m_image_index; }` | 无 | `uint32_t` | 未提供说明 |
| `bool is_swapchain_texture() const { return true; }` | 无 | `bool` | 未提供说明 |

### `dx12_device`

继承关系：`public device`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~dx12_device() override` | 无 | `析构` | 未提供说明 |
| `std::unique_ptr<sampler> create_sampler( filter_mode mag_filter, filter_mode min_filter, address_mode address_u, address_mode address_v, address_mode address_w, compare_op compare_op = compare_op::never ) override` | mag_filter: filter_mode, min_filter: filter_mode, address_u: address_mode, address_v: address_mode, address_w: address_mode, compare_op: compare_op = compare_op::never | `std::unique_ptr<sampler>` | 未提供说明 |
| `std::unique_ptr<pipeline_layout> create_pipeline_layout() override` | 无 | `std::unique_ptr<pipeline_layout>` | 未提供说明 |
| `std::unique_ptr<compute_pipeline> create_compute_pipeline( shader* compute_shader, pipeline_layout* layout ) override` | compute_shader: shader*, layout: pipeline_layout* | `std::unique_ptr<compute_pipeline>` | 未提供说明 |
| `std::unique_ptr<descriptor_pool> create_descriptor_pool( const descriptor_pool_create_info& create_info ) override` | create_info: const descriptor_pool_create_info& | `std::unique_ptr<descriptor_pool>` | 未提供说明 |
| `std::unique_ptr<semaphore> create_semaphore() override` | 无 | `std::unique_ptr<semaphore>` | 未提供说明 |
| `} bool supports_texture_format(texture_format format) const override` | format: texture_format | `} bool` | ===== 新增：纹理格式支持查询 ===== |
| `public: dx12_device(dx12_context* context) : m_context(context) { print(MES::_log, "<DX12_Device> 创建设备"); }` | _log: dx12_context* context) : m_context(context) { print(MES::, "<DX12_Device> 创建设备": "<DX12_Device> 创建设备" | `public:` | 未提供说明 |
| `print(MES::_log, "<DX12_Device> 创建设备")` | _log: MES::, "<DX12_Device> 创建设备": "<DX12_Device> 创建设备" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Device> 销毁设备")` | _log: MES::, "<DX12_Device> 销毁设备": "<DX12_Device> 销毁设备" | `构造` | 未提供说明 |
| `std::unique_ptr<buffer> create_buffer( size_t size, buffer_type type, buffer_usage usage, memory_property properties ) override { return std::make_unique<dx12_buffer>(m_context->get_dx12_device(), size, type, usage, properties); }` | size: size_t, type: buffer_type, usage: buffer_usage, properties: memory_property properties ) override { return std::make_unique<dx12_buffer>(m_context->get_dx12_device(), size, type, usage, | `std::unique_ptr<buffer>` | 未提供说明 |
| `std::unique_ptr<texture> create_texture( texture_type type, texture_format format, extents3d extents, uint32_t mip_levels, uint32_t array_layers, texture_usage usage ) override { return std::make_unique<dx12_texture>(m_context->get_dx12_device(), type, format, extents, mip_levels, array_layers, usage, m_context); }` | type: texture_type, format: texture_format, extents: extents3d, mip_levels: uint32_t, array_layers: uint32_t, m_context: texture_usage usage ) override { return std::make_unique<dx12_texture>(m_context->get_dx12_device(), type, format, extents, mip_levels, array_layers, usage, | `std::unique_ptr<texture>` | 未提供说明 |
| `std::unique_ptr<shader> create_shader( const std::string& shader_code, const std::string& entry_point ) override { return std::make_unique<dx12_shader>(shader_code, entry_point); }` | shader_code: const std::string&, shader_code: const std::string& entry_point ) override { return std::make_unique<dx12_shader>(, entry_point: entry_point | `std::unique_ptr<shader>` | 未提供说明 |
| `std::unique_ptr<pipeline_layout> create_pipeline_layout() override { return std::make_unique<dx12_pipeline_layout>(m_context->get_dx12_device()); }` | ) override { return std::make_unique<dx12_pipeline_layout>(m_context->get_dx12_device(): ) override { return std::make_unique<dx12_pipeline_layout>(m_context->get_dx12_device() | `std::unique_ptr<pipeline_layout>` | 未提供说明 |
| `std::unique_ptr<graphics_pipeline> create_graphics_pipeline( const graphics_pipeline_create_info& create_info, shader* vertex_shader, shader* fragment_shader, pipeline_layout* layout, render_pass* render_pass ) override { auto* dx12_vert = dynamic_cast<dx12_shader*>(vertex_shader); auto* dx12_frag = dynamic_cast<dx12_shader*>(fragment_shader); return std::make_unique<dx12_graphics_pipeline>(m_context->get_dx12_device(), layout, render_pass, create_info, dx12_vert, dx12_frag); }` | create_info: const graphics_pipeline_create_info&, vertex_shader: shader*, fragment_shader: shader*, layout: pipeline_layout*, dx12_frag: render_pass* render_pass ) override { auto* dx12_vert = dynamic_cast<dx12_shader*>(vertex_shader); auto* = dynamic_cast<dx12_shader*>(fragment_shader); return std::make_unique<dx12_graphics_pipeline>(m_context->get_dx12_device(), layout, render_pass, create_info, dx12_vert, dx12_frag | `std::unique_ptr<graphics_pipeline>` | 未提供说明 |
| `std::unique_ptr<compute_pipeline> create_compute_pipeline( shader* compute_shader, pipeline_layout* layout ) override { print(MES::_log, "<DX12_Device> [DIAG] creating compute pipeline"); auto* dx12_comp = dynamic_cast<dx12_shader*>(compute_shader); print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}", dx12_comp ? "succeeded" : "FAILED (nullptr)"); auto* dx12_layout = dynamic_cast<dx12_pipeline_layout*>(layout); print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}", dx12_layout ? "succeeded" : "FAILED (nullptr)"); return std::make_unique<dx12_compute_pipeline>(m_context->get_dx12_device(), layout, dx12_comp); }` | compute_shader: shader*, _log: pipeline_layout* layout ) override { print(MES::, dx12_comp: "<DX12_Device> [DIAG] creating compute pipeline"); auto* = dynamic_cast<dx12_shader*>(compute_shader); print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}": "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}", dx12_layout: dx12_comp ? "succeeded" : "FAILED (nullptr)"); auto* = dynamic_cast<dx12_pipeline_layout*>(layout); print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}": "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}", dx12_comp: dx12_layout ? "succeeded" : "FAILED (nullptr)"); return std::make_unique<dx12_compute_pipeline>(m_context->get_dx12_device(), layout, | `std::unique_ptr<compute_pipeline>` | 未提供说明 |
| `print(MES::_log, "<DX12_Device> [DIAG] creating compute pipeline")` | _log: MES::, "<DX12_Device> [DIAG] creating compute pipeline": "<DX12_Device> [DIAG] creating compute pipeline" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}", dx12_comp ? "succeeded" : "FAILED (nullptr)")` | _log: MES::, "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}": "<DX12_Device> [DIAG] dynamic_cast<dx12_shader*>: {}", dx12_comp ? "succeeded" : "FAILED (nullptr)": dx12_comp ? "succeeded" : "FAILED (nullptr)" | `构造` | 未提供说明 |
| `print(MES::_log, "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}", dx12_layout ? "succeeded" : "FAILED (nullptr)")` | _log: MES::, "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}": "<DX12_Device> [DIAG] dynamic_cast<dx12_pipeline_layout*>: {}", dx12_layout ? "succeeded" : "FAILED (nullptr)": dx12_layout ? "succeeded" : "FAILED (nullptr)" | `构造` | 未提供说明 |
| `std::unique_ptr<command_pool> create_command_pool() override { return std::make_unique<dx12_command_pool>(m_context->get_dx12_device(), m_context); }` | m_context: ) override { return std::make_unique<dx12_command_pool>(m_context->get_dx12_device(), | `std::unique_ptr<command_pool>` | 未提供说明 |
| `std::unique_ptr<descriptor_pool> create_descriptor_pool( const descriptor_pool_create_info& create_info ) override { return std::make_unique<dx12_descriptor_pool>(m_context->get_dx12_device(), create_info); }` | create_info: const descriptor_pool_create_info& create_info ) override { return std::make_unique<dx12_descriptor_pool>(m_context->get_dx12_device(), | `std::unique_ptr<descriptor_pool>` | 未提供说明 |
| `std::unique_ptr<fence> create_fence(bool signaled = false) override { return std::make_unique<dx12_fence>(m_context->get_dx12_device(), signaled); }` | signaled: bool = false) override { return std::make_unique<dx12_fence>(m_context->get_dx12_device(), signaled | `std::unique_ptr<fence>` | 未提供说明 |
| `std::unique_ptr<semaphore> create_semaphore() override { return std::make_unique<dx12_semaphore>(); }` | ) override { return std::make_unique<dx12_semaphore>(: ) override { return std::make_unique<dx12_semaphore>( | `std::unique_ptr<semaphore>` | 未提供说明 |
| `std::unique_ptr<swapchain> create_swapchain( void* window_handle, extents2d extents ) override { return std::make_unique<dx12_swapchain>(m_context, window_handle, extents); }` | window_handle: void*, m_context: extents2d extents ) override { return std::make_unique<dx12_swapchain>(, window_handle: window_handle, extents: extents | `std::unique_ptr<swapchain>` | 未提供说明 |
| `std::unique_ptr<render_pass> create_render_pass( const render_pass_create_info& create_info ) override { return std::make_unique<dx12_render_pass>(create_info); }` | create_info: const render_pass_create_info& create_info ) override { return std::make_unique<dx12_render_pass>( | `std::unique_ptr<render_pass>` | 未提供说明 |
| `std::unique_ptr<framebuffer> create_framebuffer( render_pass* render_pass, extents2d extents ) override { return std::make_unique<dx12_framebuffer>(render_pass, extents); }` | render_pass: render_pass*, render_pass: extents2d extents ) override { return std::make_unique<dx12_framebuffer>(, extents: extents | `std::unique_ptr<framebuffer>` | 未提供说明 |
| `backend_type get_backend_type() const override { return backend_type::directx12; }` | 无 | `backend_type` | 未提供说明 |
| `bool supports_feature(const std::string& feature) const override { if (feature == "compute_shader") { return true; } if (feature == "tessellation") { return true; } if (feature == "geometry_shader") { return true; } if (feature == "raytracing") { return false; } if (feature == "mesh_shader") { return false; } if (feature == "variable_rate_shading") { return false; } if (feature == "sampler_feedback") { return false; } if (feature == "conservative_rasterization") { return true; } if (feature == "tiled_resources") { return true; } if (feature == "root_signature_version_1_1") { return true; } return false; }` | feature: const std::string& | `bool` | 与 dx12_features 特性表逐项一致（C14 诚实口径）：表内字段按表取值、表外一律 false；防漂移断言见 tests/rhi/test_rhi_dx12.cpp 的 supports_feature_matches_dx12_features_table |
| `device_info get_device_info() const override { device_info info; if (m_context && m_context->get_dx12_device()) { ComPtr<ID3D12Device> device = m_context->get_dx12_device(); D3D12_FEATURE_DATA_ARCHITECTURE arch = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch, sizeof(arch)))) { info.device_name = "DirectX 12 Device"; } } info.max_compute_work_group_size = 1024; info.max_compute_work_group_count[0] = 65535; info.max_compute_work_group_count[1] = 65535; info.max_compute_work_group_count[2] = 65535; info.max_storage_buffer_size = 0; return info; }` | arch: ) const override { device_info info; if (m_context && m_context->get_dx12_device()) { ComPtr<ID3D12Device> device = m_context->get_dx12_device(); D3D12_FEATURE_DATA_ARCHITECTURE = {}; if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch, sizeof(arch))) | `device_info` | ===== 新增：设备信息查询 ===== |
| `ComPtr<ID3D12Device> device = m_context->get_dx12_device()` | 无 | `ComPtr<ID3D12Device> device = m_context->` | 未提供说明 |
| `bool supports_texture_format(texture_format format) const override { if (!m_context \|\| !m_context->get_dx12_device()) return false; DXGI_FORMAT dxgi_format = dx12_utils::to_dxgi_format(format); if (dxgi_format == DXGI_FORMAT_UNKNOWN) return false; D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {}; support.Format = dxgi_format; if (SUCCEEDED(m_context->get_dx12_device()->CheckFeatureSupport( D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))) { return (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0; } return false; }` | Format: texture_format format) const override { if (!m_context \|\| !m_context->get_dx12_device()) return false; DXGI_FORMAT dxgi_format = dx12_utils::to_dxgi_format(format); if (dxgi_format == DXGI_FORMAT_UNKNOWN) return false; D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {}; support. = dxgi_format; if (SUCCEEDED(m_context->get_dx12_device()->CheckFeatureSupport( D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))) { return (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D | `bool` | ===== 新增：纹理格式支持查询 ===== |
| `DXGI_FORMAT dxgi_format = dx12_utils::to_dxgi_format(format)` | format: format | `DXGI_FORMAT dxgi_format =` | 未提供说明 |
| `std::unique_ptr<buffer> create_staging_buffer( size_t size, buffer_type type = buffer_type::storage, staging_direction direction = staging_direction::bidirectional ) override { staging_buffer_desc desc; desc.size = size; desc.type = type; desc.staging_type = static_cast<staging_buffer_type>(direction); auto staging = std::make_unique<dx12_staging_buffer>(m_context->get_dx12_device(), desc); return staging; }` | size: size_t, type: buffer_type = buffer_type::storage, staging: staging_direction direction = staging_direction::bidirectional ) override { staging_buffer_desc desc; desc.size = size; desc.type = type; desc.staging_type = static_cast<staging_buffer_type>(direction); auto = std::make_unique<dx12_staging_buffer>(m_context->get_dx12_device(), desc | `std::unique_ptr<buffer>` | ===== 新增：暂存缓冲区创建 ===== |
| `bool upload_buffer_to_gpu( buffer* staging, const void* data, size_t size ) override { if (!staging \|\| !data \|\| !m_context) return false; auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging); if (!dx12_staging) return false; ensure_staging_pools(); if (!m_upload_staging_pool) return false; if (m_upload_batch_active_) { return stage_upload_for_batch(dx12_staging, data, size); } auto* up = m_upload_staging_pool->acquire(size); if (!up) { print(MES::_err, "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size); return false; } std::memcpy(up->mapped, data, size); std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); auto direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (!dx12_direct) { m_upload_staging_pool->release(up); return false; } dx12_direct->begin(); dx12_staging->transition_upload(dx12_direct->get_command_list()); dx12_direct->end(); auto copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); ID3D12GraphicsCommandList* phase2_list = nullptr; if (dx12_copy) { dx12_copy->begin(); dx12_staging->copy_from_upload(dx12_copy->get_command_list(), up->res.Get()); dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } auto back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase2_list && dx12_back) { dx12_back->begin(); dx12_staging->transition_back_uav_from_copy_dest(dx12_back->get_command_list()); dx12_back->end(); phase3_list = dx12_back->get_command_list(); } const auto r = submit_transfer_three_phase( dx12_direct->get_command_list(), phase2_list, phase3_list, true); const bool ok = r.phase1_ok && r.phase2_ok && (!r.phase3_ran \|\| r.phase3_ok); m_upload_staging_pool->release(up); return ok; }` | staging: buffer*, data: const void*, dx12_staging: size_t size ) override { if (!staging \|\| !data \|\| !m_context) return false; auto* = dynamic_cast<dx12_staging_buffer*>(staging); if (!dx12_staging) return false; ensure_staging_pools(); if (!m_upload_staging_pool) return false; if (m_upload_batch_active_) { return stage_upload_for_batch(dx12_staging, data: data, ok: size); } auto* up = m_upload_staging_pool->acquire(size); if (!up) { print(MES::_err, "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size); return false; } std::memcpy(up->mapped, data, size); std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); auto direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (!dx12_direct) { m_upload_staging_pool->release(up); return false; } dx12_direct->begin(); dx12_staging->transition_upload(dx12_direct->get_command_list()); dx12_direct->end(); auto copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); ID3D12GraphicsCommandList* phase2_list = nullptr; if (dx12_copy) { dx12_copy->begin(); dx12_staging->copy_from_upload(dx12_copy->get_command_list(), up->res.Get()); dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } auto back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase2_list && dx12_back) { dx12_back->begin(); dx12_staging->transition_back_uav_from_copy_dest(dx12_back->get_command_list()); dx12_back->end(); phase3_list = dx12_back->get_command_list(); } const auto r = submit_transfer_three_phase( dx12_direct->get_command_list(), phase2_list, phase3_list, true); const bool = r.phase1_ok && r.phase2_ok && (!r.phase3_ran \|\| r.phase3_ok); m_upload_staging_pool->release(up | `bool` | 1. DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_DEST 2. COPY 队列仅 CopyBufferRegion（COPY 列表禁止 TRANSITION，见 dx12_staging_buffer.h） 3. DIRECT 队列把 m_gpu_buffer 转回 UNORDERED_ACCESS COPY 队列与计算派发（DIRECT/COMPUTE）分属不同硬件队列，具备与计算并行重叠机会 |
| `ensure_staging_pools()` | 无 | `构造` | 未提供说明 |
| `return stage_upload_for_batch(dx12_staging, data, size)` | dx12_staging: dx12_staging, data: data, size: size | `return` | 未提供说明 |
| `auto* up = m_upload_staging_pool->acquire(size)` | size: size | `auto* up = m_upload_staging_pool->` | 从独立有界上传池取一块 UPLOAD 暂存（常驻映射），用完归还 |
| `print(MES::_err, "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size)` | _err: MES::, "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B): "<DX12_Device> 上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败": 上传失败", size: size | `构造` | 未提供说明 |
| `std::memcpy(up->mapped, data, size)` | size: up->mapped, data, | `构造` | 未提供说明 |
| `std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex)` | m_xfer_cmd_mutex: m_xfer_cmd_mutex | `std::lock_guard<std::mutex>` | R4：常驻池取命令缓冲（互斥防并发 Reset 同一 allocator） |
| `auto direct_buf = xfer_cmd_buffer( false)` | false: false | `auto direct_buf =` | 阶段1：DIRECT 队列把 m_gpu_buffer 从 UNORDERED_ACCESS 转 COPY_DEST |
| `m_upload_staging_pool->release(up)` | up: up | `m_upload_staging_pool->` | 未提供说明 |
| `dx12_direct->begin()` | 无 | `dx12_direct->` | 未提供说明 |
| `dx12_staging->transition_upload(dx12_direct->get_command_list())` | dx12_direct->get_command_list(): dx12_direct->get_command_list() | `dx12_staging->` | 未提供说明 |
| `dx12_direct->end()` | 无 | `dx12_direct->` | 未提供说明 |
| `auto copy_buf = xfer_cmd_buffer( true)` | true: true | `auto copy_buf =` | 阶段2：COPY 队列仅搬数据（无 TRANSITION |
| `dx12_staging->copy_from_upload(dx12_copy->get_command_list(), up->res.Get())` | dx12_copy->get_command_list(), up->res.Get(): dx12_copy->get_command_list(), up->res.Get() | `dx12_staging->` | 未提供说明 |
| `phase2_list = dx12_copy->get_command_list()` | 无 | `phase2_list = dx12_copy->` | 未提供说明 |
| `dx12_staging->transition_back_uav_from_copy_dest(dx12_back->get_command_list())` | dx12_back->get_command_list(): dx12_back->get_command_list() | `dx12_staging->` | 未提供说明 |
| `const auto r = submit_transfer_three_phase( dx12_direct->get_command_list(), phase2_list, phase3_list, true)` | true: dx12_direct->get_command_list(), phase2_list, phase3_list, | `const auto r =` | 单路径 overall：phase1 && phase2 && (有阶段3则须成功 |
| `bool begin_upload_batch() override { if (m_upload_batch_active_) { if (!flush_pending_uploads()) return false; } m_upload_batch_active_ = true; return true; }` | ) override { if (m_upload_batch_active_) { if (!flush_pending_uploads(): ) override { if (m_upload_batch_active_) { if (!flush_pending_uploads() | `bool` | ===== DX1：Prologue 批量上传窗口 ===== begin 后 upload 只入队 |
| `bool end_upload_batch() override { if (!m_upload_batch_active_) return true; const bool ok = flush_pending_uploads(); m_upload_batch_active_ = false; return ok; }` | ok: ) override { if (!m_upload_batch_active_) return true; const bool = flush_pending_uploads( | `bool` | 未提供说明 |
| `const bool ok = flush_pending_uploads()` | 无 | `const bool ok =` | 未提供说明 |
| `bool is_upload_batch_active() const override { return m_upload_batch_active_; }` | 无 | `bool` | R3：暴露窗口状态供 upload_batch_scope 嵌套判定（外层已开则内层 no-op） |
| `bool download_buffer_from_gpu( buffer* staging, void* out_data, size_t size ) override { if (!staging \|\| !out_data \|\| !m_context) return false; auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging); if (!dx12_staging) return false; ensure_staging_pools(); if (!m_readback_staging_pool) return false; auto* rb = m_readback_staging_pool->acquire(size); if (!rb) { print(MES::_err, "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B), 读回失败", size); return false; } std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); auto direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (!dx12_direct) { m_readback_staging_pool->release(rb); return false; } dx12_direct->begin(); dx12_staging->transition_readback(dx12_direct->get_command_list()); dx12_direct->end(); auto copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); ID3D12GraphicsCommandList* phase2_list = nullptr; if (dx12_copy) { dx12_copy->begin(); dx12_staging->copy_to_readback(dx12_copy->get_command_list(), rb->res.Get()); dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } auto back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase2_list && dx12_back) { dx12_back->begin(); dx12_staging->transition_back_uav_from_copy_source(dx12_back->get_command_list()); dx12_back->end(); phase3_list = dx12_back->get_command_list(); } const auto r = submit_transfer_three_phase( dx12_direct->get_command_list(), phase2_list, phase3_list, true); const bool ok = r.phase1_ok && r.phase2_ok && (!r.phase3_ran \|\| r.phase3_ok); if (ok) { std::memcpy(out_data, rb->mapped, size); } m_readback_staging_pool->release(rb); return ok; }` | staging: buffer*, out_data: void*, ok: size_t size ) override { if (!staging \|\| !out_data \|\| !m_context) return false; auto* dx12_staging = dynamic_cast<dx12_staging_buffer*>(staging); if (!dx12_staging) return false; ensure_staging_pools(); if (!m_readback_staging_pool) return false; auto* rb = m_readback_staging_pool->acquire(size); if (!rb) { print(MES::_err, "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B), 读回失败", size); return false; } std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); auto direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (!dx12_direct) { m_readback_staging_pool->release(rb); return false; } dx12_direct->begin(); dx12_staging->transition_readback(dx12_direct->get_command_list()); dx12_direct->end(); auto copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); ID3D12GraphicsCommandList* phase2_list = nullptr; if (dx12_copy) { dx12_copy->begin(); dx12_staging->copy_to_readback(dx12_copy->get_command_list(), rb->res.Get()); dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } auto back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase2_list && dx12_back) { dx12_back->begin(); dx12_staging->transition_back_uav_from_copy_source(dx12_back->get_command_list()); dx12_back->end(); phase3_list = dx12_back->get_command_list(); } const auto r = submit_transfer_three_phase( dx12_direct->get_command_list(), phase2_list, phase3_list, true); const bool = r.phase1_ok && r.phase2_ok && (!r.phase3_ran \|\| r.phase3_ok); if (ok) { std::memcpy(out_data, rb->mapped, size); } m_readback_staging_pool->release(rb | `bool` | ===== 新增：从 GPU 读回数据（L2-A：改走 COPY 硬件队列，两段式） ===== |
| `print(MES::_err, "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B), 读回失败", size)` | _err: MES::, "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B): "<DX12_Device> 读回暂存池无可用 READBACK 暂存 ({}B), 读回失败": 读回失败", size: size | `构造` | 未提供说明 |
| `m_readback_staging_pool->release(rb)` | rb: rb | `m_readback_staging_pool->` | 未提供说明 |
| `dx12_staging->transition_readback(dx12_direct->get_command_list())` | dx12_direct->get_command_list(): dx12_direct->get_command_list() | `dx12_staging->` | 未提供说明 |
| `dx12_staging->copy_to_readback(dx12_copy->get_command_list(), rb->res.Get())` | dx12_copy->get_command_list(), rb->res.Get(): dx12_copy->get_command_list(), rb->res.Get() | `dx12_staging->` | 未提供说明 |
| `dx12_staging->transition_back_uav_from_copy_source(dx12_back->get_command_list())` | dx12_back->get_command_list(): dx12_back->get_command_list() | `dx12_staging->` | 未提供说明 |
| `std::memcpy(out_data, rb->mapped, size)` | out_data: out_data, size: rb->mapped, | `构造` | 未提供说明 |
| `bool download_buffers_from_gpu( const std::vector<download_request>& reqs ) override { if (reqs.empty()) return true; if (reqs.size() == 1) { return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data, reqs[0].size); } if (!m_context) return false; ensure_staging_pools(); if (!m_readback_staging_pool) return false; struct item { dx12_staging_buffer* src = nullptr; dx12_transfer_staging_pool::staging* rb = nullptr; void* out = nullptr; size_t size = 0; }; std::vector<item> items; items.reserve(reqs.size()); auto release_all = [&]() { for (auto& it : items) { if (it.rb) m_readback_staging_pool->release(it.rb); } }; for (const auto& r : reqs) { auto* dx = dynamic_cast<dx12_staging_buffer*>(r.staging); if (!dx \|\| !r.out_data \|\| r.size == 0) { release_all(); return false; } auto* rb = m_readback_staging_pool->acquire(r.size); if (!rb) { print(MES::_err, "<DX12_Device> 批量读回暂存池无可用 READBACK ({}B)", r.size); release_all(); return false; } items.push_back({dx, rb, r.out_data, r.size}); } std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); std::unique_ptr<command_buffer> direct_buf; ID3D12GraphicsCommandList* phase1_list = nullptr; { direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (dx12_direct) { dx12_direct->begin(); for (auto& it : items) { it.src->transition_readback(dx12_direct->get_command_list()); } dx12_direct->end(); phase1_list = dx12_direct->get_command_list(); } } std::unique_ptr<command_buffer> copy_buf; ID3D12GraphicsCommandList* phase2_list = nullptr; if (phase1_list) { copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); if (dx12_copy) { dx12_copy->begin(); for (auto& it : items) { it.src->copy_to_readback(dx12_copy->get_command_list(), it.rb->res.Get()); } dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } } std::unique_ptr<command_buffer> back_buf; ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase1_list) { back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); if (dx12_back) { dx12_back->begin(); for (auto& it : items) { it.src->transition_back_uav_from_copy_source(dx12_back->get_command_list()); } dx12_back->end(); phase3_list = dx12_back->get_command_list(); } } const auto r = submit_transfer_three_phase( phase1_list, phase2_list, phase3_list, false); const bool ok = r.phase1_ok && r.phase2_ok && r.phase3_ran && r.phase3_ok; if (ok) { for (auto& it : items) { std::memcpy(it.out, it.rb->mapped, it.size); } } release_all(); return ok; }` | const std::vector<download_request>& reqs ) override { if (reqs.empty()) return true; if (reqs.size() =: const std::vector<download_request>& reqs ) override { if (reqs.empty()) return true; if (reqs.size() = = 1) { return download_buffer_from_gpu(reqs[0].staging, out_data: reqs[0]., ok: reqs[0].size); } if (!m_context) return false; ensure_staging_pools(); if (!m_readback_staging_pool) return false; struct item { dx12_staging_buffer* src = nullptr; dx12_transfer_staging_pool::staging* rb = nullptr; void* out = nullptr; size_t size = 0; }; std::vector<item> items; items.reserve(reqs.size()); auto release_all = [&]() { for (auto& it : items) { if (it.rb) m_readback_staging_pool->release(it.rb); } }; for (const auto& r : reqs) { auto* dx = dynamic_cast<dx12_staging_buffer*>(r.staging); if (!dx \|\| !r.out_data \|\| r.size == 0) { release_all(); return false; } auto* rb = m_readback_staging_pool->acquire(r.size); if (!rb) { print(MES::_err, "<DX12_Device> 批量读回暂存池无可用 READBACK ({}B)", r.size); release_all(); return false; } items.push_back({dx, rb, r.out_data, r.size}); } std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); std::unique_ptr<command_buffer> direct_buf; ID3D12GraphicsCommandList* phase1_list = nullptr; { direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (dx12_direct) { dx12_direct->begin(); for (auto& it : items) { it.src->transition_readback(dx12_direct->get_command_list()); } dx12_direct->end(); phase1_list = dx12_direct->get_command_list(); } } std::unique_ptr<command_buffer> copy_buf; ID3D12GraphicsCommandList* phase2_list = nullptr; if (phase1_list) { copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); if (dx12_copy) { dx12_copy->begin(); for (auto& it : items) { it.src->copy_to_readback(dx12_copy->get_command_list(), it.rb->res.Get()); } dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } } std::unique_ptr<command_buffer> back_buf; ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase1_list) { back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); if (dx12_back) { dx12_back->begin(); for (auto& it : items) { it.src->transition_back_uav_from_copy_source(dx12_back->get_command_list()); } dx12_back->end(); phase3_list = dx12_back->get_command_list(); } } const auto r = submit_transfer_three_phase( phase1_list, phase2_list, phase3_list, false); const bool = r.phase1_ok && r.phase2_ok && r.phase3_ran && r.phase3_ok; if (ok) { for (auto& it : items) { std::memcpy(it.out, it.rb->mapped, it.size); } } release_all( | `bool` | ===== DX2：多缓冲合并读回 ===== 与 DX1 批量上传对称：三段各一次提交 |
| `return download_buffer_from_gpu(reqs[0].staging, reqs[0].out_data, reqs[0].size)` | staging: reqs[0]., out_data: reqs[0]., size: reqs[0]. | `return` | 未提供说明 |
| `items.reserve(reqs.size())` | reqs.size(): reqs.size() | `items.` | 未提供说明 |
| `if (it.rb) m_readback_staging_pool->release(it.rb)` | rb: it.rb) m_readback_staging_pool->release(it. | `构造` | 未提供说明 |
| `release_all()` | 无 | `构造` | 未提供说明 |
| `auto* rb = m_readback_staging_pool->acquire(r.size)` | size: r. | `auto* rb = m_readback_staging_pool->` | 未提供说明 |
| `print(MES::_err, "<DX12_Device> 批量读回暂存池无可用 READBACK ({}B)", r.size)` | _err: MES::, "<DX12_Device> 批量读回暂存池无可用 READBACK ({}B)": "<DX12_Device> 批量读回暂存池无可用 READBACK ({}B)", size: r. | `构造` | 未提供说明 |
| `items.push_back({dx, rb, r.out_data, r.size})` | dx: {, rb: rb, out_data: r., r.size}: r.size} | `items.` | 未提供说明 |
| `it.src->copy_to_readback(dx12_copy->get_command_list(), it.rb->res.Get())` | dx12_copy->get_command_list(), it.rb->res.Get(): dx12_copy->get_command_list(), it.rb->res.Get() | `it.src->` | 未提供说明 |
| `const auto r = submit_transfer_three_phase( phase1_list, phase2_list, phase3_list, false)` | phase1_list: phase1_list, phase2_list: phase2_list, phase3_list: phase3_list, false: false | `const auto r =` | 未提供说明 |
| `std::memcpy(it.out, it.rb->mapped, it.size)` | out: it., size: it.rb->mapped, it. | `构造` | 未提供说明 |
| `dx12_context* get_context() const { return m_context; }` | 无 | `dx12_context*` | 未提供说明 |
| `ID3D12Device* get_d3d12_device() const { return m_context ? m_context->get_dx12_device() : nullptr; }` | ) const { return m_context ? m_context->get_dx12_device(: ) const { return m_context ? m_context->get_dx12_device( | `ID3D12Device*` | 未提供说明 |
| `ID3D12Resource* get_back_buffer() const { return m_context ? m_context->get_current_render_target() : nullptr; }` | ) const { return m_context ? m_context->get_current_render_target(: ) const { return m_context ? m_context->get_current_render_target( | `ID3D12Resource*` | ===== UI 出图链路：暴露当前帧回缓冲（里程碑A）===== |
| `D3D12_CPU_DESCRIPTOR_HANDLE get_back_buffer_rtv() const { return m_context->get_current_rtv_handle(); }` | ) const { return m_context->get_current_rtv_handle(: ) const { return m_context->get_current_rtv_handle( | `D3D12_CPU_DESCRIPTOR_HANDLE` | 未提供说明 |
| `return m_context->get_current_rtv_handle()` | 无 | `return m_context->` | 未提供说明 |
| `bool enable_backbuffer_depth() const { return m_context ? m_context->ensure_backbuffer_depth() : false; }` | ) const { return m_context ? m_context->ensure_backbuffer_depth(: ) const { return m_context ? m_context->ensure_backbuffer_depth( | `bool` | 确保回缓冲深度附件就绪（幂等 |
| `D3D12_CPU_DESCRIPTOR_HANDLE get_back_buffer_dsv() const { return m_context ? m_context->get_backbuffer_depth_dsv() : D3D12_CPU_DESCRIPTOR_HANDLE{}; }` | ) const { return m_context ? m_context->get_backbuffer_depth_dsv(: ) const { return m_context ? m_context->get_backbuffer_depth_dsv( | `D3D12_CPU_DESCRIPTOR_HANDLE` | 深度视图描述符（未建好返回空句柄） |
| `bool has_back_buffer_depth() const { return m_context ? m_context->has_backbuffer_depth() : false; }` | ) const { return m_context ? m_context->has_backbuffer_depth(: ) const { return m_context ? m_context->has_backbuffer_depth( | `bool` | 深度附件是否已就绪 |
| `private: void ensure_staging_pools() { std::call_once(m_staging_pool_once, [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (dev) { m_upload_staging_pool = std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_UPLOAD); m_readback_staging_pool = std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_READBACK); } }); }` | m_staging_pool_once: ) { std::call_once(, m_upload_staging_pool: [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (dev) { = std::make_unique<dx12_transfer_staging_pool>(dev, m_readback_staging_pool: D3D12_HEAP_TYPE_UPLOAD); = std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_READBACK); } }: D3D12_HEAP_TYPE_READBACK); } } | `private: void` | 独立有界暂存池（上传/读回），惰性初始化一次：计算 buffer 只持 DEFAULT 显存， 上传/读回暂存不内建于 buffer，由这两个池按尺寸复接管 |
| `std::call_once(m_staging_pool_once, [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (dev) { m_upload_staging_pool = std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_UPLOAD); m_readback_staging_pool = std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_READBACK); } })` | m_staging_pool_once: m_staging_pool_once, m_upload_staging_pool: [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (dev) { = std::make_unique<dx12_transfer_staging_pool>(dev, m_readback_staging_pool: D3D12_HEAP_TYPE_UPLOAD); = std::make_unique<dx12_transfer_staging_pool>(dev, D3D12_HEAP_TYPE_READBACK); } }: D3D12_HEAP_TYPE_READBACK); } } | `构造` | 未提供说明 |
| `void ensure_xfer_cmd_pools() { std::call_once(m_xfer_cmd_once, [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (!dev) return; m_xfer_direct_pool = std::make_unique<dx12_command_pool>( dev, m_context, D3D12_COMMAND_LIST_TYPE_DIRECT); m_xfer_copy_pool = std::make_unique<dx12_command_pool>( dev, m_context, D3D12_COMMAND_LIST_TYPE_COPY); m_xfer_direct_pool->preallocate(2); m_xfer_copy_pool->preallocate(1); }); }` | m_xfer_cmd_once: ) { std::call_once(, m_xfer_direct_pool: [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (!dev) return; = std::make_unique<dx12_command_pool>( dev, m_context: m_context, m_xfer_copy_pool: D3D12_COMMAND_LIST_TYPE_DIRECT); = std::make_unique<dx12_command_pool>( dev, m_context: m_context, D3D12_COMMAND_LIST_TYPE_COPY); m_xfer_direct_pool->preallocate(2); m_xfer_copy_pool->preallocate(1); }: D3D12_COMMAND_LIST_TYPE_COPY); m_xfer_direct_pool->preallocate(2); m_xfer_copy_pool->preallocate(1); } | `void` | ── R4：传输路径常驻命令池（DIRECT + COPY），消除每次 CreateCommandPool/Allocator ── 单路径 upload/download/flush 此前每次临时 create_command_pool + 局部 copy_pool + 局部 back_pool（每个非空批尾/传输都要 Create 池对象与分配器） |
| `std::call_once(m_xfer_cmd_once, [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (!dev) return; m_xfer_direct_pool = std::make_unique<dx12_command_pool>( dev, m_context, D3D12_COMMAND_LIST_TYPE_DIRECT); m_xfer_copy_pool = std::make_unique<dx12_command_pool>( dev, m_context, D3D12_COMMAND_LIST_TYPE_COPY); m_xfer_direct_pool->preallocate(2); m_xfer_copy_pool->preallocate(1); })` | m_xfer_cmd_once: m_xfer_cmd_once, m_xfer_direct_pool: [this]() { auto* dev = m_context ? m_context->get_dx12_device() : nullptr; if (!dev) return; = std::make_unique<dx12_command_pool>( dev, m_context: m_context, m_xfer_copy_pool: D3D12_COMMAND_LIST_TYPE_DIRECT); = std::make_unique<dx12_command_pool>( dev, m_context: m_context, D3D12_COMMAND_LIST_TYPE_COPY); m_xfer_direct_pool->preallocate(2); m_xfer_copy_pool->preallocate(1); }: D3D12_COMMAND_LIST_TYPE_COPY); m_xfer_direct_pool->preallocate(2); m_xfer_copy_pool->preallocate(1); } | `构造` | 未提供说明 |
| `m_xfer_direct_pool->preallocate(2)` | 2: 2 | `m_xfer_direct_pool->` | 预分配：单路径 phase1+phase3 需 2 个 DIRECT allocator |
| `m_xfer_copy_pool->preallocate(1)` | 1: 1 | `m_xfer_copy_pool->` | 未提供说明 |
| `std::unique_ptr<command_buffer> xfer_cmd_buffer(bool copy_list) { ensure_xfer_cmd_pools(); auto* pool = copy_list ? m_xfer_copy_pool.get() : m_xfer_direct_pool.get(); if (!pool) return nullptr; return pool->create_command_buffer(); }` | pool: bool copy_list) { ensure_xfer_cmd_pools(); auto* = copy_list ? m_xfer_copy_pool.get() : m_xfer_direct_pool.get(); if (!pool) return nullptr; return pool->create_command_buffer( | `std::unique_ptr<command_buffer>` | R4：取常驻池上的命令缓冲（失败返回 nullptr） |
| `ensure_xfer_cmd_pools()` | 无 | `构造` | 未提供说明 |
| `auto* pool = copy_list ? m_xfer_copy_pool.get() : m_xfer_direct_pool.get()` | ) : m_xfer_direct_pool.get(: ) : m_xfer_direct_pool.get( | `auto* pool = copy_list ? m_xfer_copy_pool.` | 未提供说明 |
| `return pool->create_command_buffer()` | 无 | `return pool->` | 未提供说明 |
| `bool stage_upload_for_batch(dx12_staging_buffer* dst, const void* data, size_t size) { if (!m_upload_staging_pool) return false; if (!m_pending_uploads.empty() && (m_pending_uploads.size() >= k_max_pending_count \|\| m_pending_bytes_ + size > k_max_pending_bytes)) { if (!flush_pending_uploads()) return false; } auto* up = m_upload_staging_pool->acquire(size); if (!up) { if (!flush_pending_uploads()) return false; up = m_upload_staging_pool->acquire(size); if (!up) { print(MES::_err, "<DX12_Device> 批量上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size); return false; } } std::memcpy(up->mapped, data, size); m_pending_uploads.push_back(pending_upload_entry{dst, up, size}); m_pending_bytes_ += size; return true; }` | dst: dx12_staging_buffer*, data: const void*, up: size_t size) { if (!m_upload_staging_pool) return false; if (!m_pending_uploads.empty() && (m_pending_uploads.size() >= k_max_pending_count \|\| m_pending_bytes_ + size > k_max_pending_bytes)) { if (!flush_pending_uploads()) return false; } auto* up = m_upload_staging_pool->acquire(size); if (!up) { if (!flush_pending_uploads()) return false; = m_upload_staging_pool->acquire(size); if (!up) { print(MES::_err, "<DX12_Device> 批量上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size); return false; } } std::memcpy(up->mapped, data, size); m_pending_uploads.push_back(pending_upload_entry{dst, up, size} | `bool` | 批内入队：memcpy 进常驻映射暂存后挂起 |
| `print(MES::_err, "<DX12_Device> 批量上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败", size)` | _err: MES::, "<DX12_Device> 批量上传暂存池无可用 UPLOAD 暂存 ({}B): "<DX12_Device> 批量上传暂存池无可用 UPLOAD 暂存 ({}B), 上传失败": 上传失败", size: size | `构造` | 未提供说明 |
| `m_pending_uploads.push_back(pending_upload_entry{dst, up, size})` | dst: pending_upload_entry{, up: up, size}: size} | `m_pending_uploads.` | 未提供说明 |
| `bool flush_pending_uploads() { if (m_pending_uploads.empty()) return true; if (!m_context) { release_all_pending_uploads(); return false; } std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); std::unique_ptr<command_buffer> direct_buf; ID3D12GraphicsCommandList* phase1_list = nullptr; { direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (dx12_direct) { dx12_direct->begin(); for (auto& p : m_pending_uploads) { if (p.dst) p.dst->transition_upload(dx12_direct->get_command_list()); } dx12_direct->end(); phase1_list = dx12_direct->get_command_list(); } } std::unique_ptr<command_buffer> copy_buf; ID3D12GraphicsCommandList* phase2_list = nullptr; if (phase1_list) { copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); if (dx12_copy) { dx12_copy->begin(); for (auto& p : m_pending_uploads) { if (p.dst && p.up) { p.dst->copy_from_upload(dx12_copy->get_command_list(), p.up->res.Get()); } } dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } } std::unique_ptr<command_buffer> back_buf; ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase1_list) { back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); if (dx12_back) { dx12_back->begin(); for (auto& p : m_pending_uploads) { if (p.dst) { p.dst->transition_back_uav_from_copy_dest(dx12_back->get_command_list()); } } dx12_back->end(); phase3_list = dx12_back->get_command_list(); } } const auto r = submit_transfer_three_phase( phase1_list, phase2_list, phase3_list, false); const bool ok = r.phase1_ok && r.phase2_ok && r.phase3_ran && r.phase3_ok; release_all_pending_uploads(); return ok; }` | ok: ) { if (m_pending_uploads.empty()) return true; if (!m_context) { release_all_pending_uploads(); return false; } std::lock_guard<std::mutex> xfer_lk(m_xfer_cmd_mutex); std::unique_ptr<command_buffer> direct_buf; ID3D12GraphicsCommandList* phase1_list = nullptr; { direct_buf = xfer_cmd_buffer( false); auto* dx12_direct = dynamic_cast<dx12_command_buffer*>(direct_buf.get()); if (dx12_direct) { dx12_direct->begin(); for (auto& p : m_pending_uploads) { if (p.dst) p.dst->transition_upload(dx12_direct->get_command_list()); } dx12_direct->end(); phase1_list = dx12_direct->get_command_list(); } } std::unique_ptr<command_buffer> copy_buf; ID3D12GraphicsCommandList* phase2_list = nullptr; if (phase1_list) { copy_buf = xfer_cmd_buffer( true); auto* dx12_copy = dynamic_cast<dx12_command_buffer*>(copy_buf.get()); if (dx12_copy) { dx12_copy->begin(); for (auto& p : m_pending_uploads) { if (p.dst && p.up) { p.dst->copy_from_upload(dx12_copy->get_command_list(), p.up->res.Get()); } } dx12_copy->end(); phase2_list = dx12_copy->get_command_list(); } } std::unique_ptr<command_buffer> back_buf; ID3D12GraphicsCommandList* phase3_list = nullptr; if (phase1_list) { back_buf = xfer_cmd_buffer( false); auto* dx12_back = dynamic_cast<dx12_command_buffer*>(back_buf.get()); if (dx12_back) { dx12_back->begin(); for (auto& p : m_pending_uploads) { if (p.dst) { p.dst->transition_back_uav_from_copy_dest(dx12_back->get_command_list()); } } dx12_back->end(); phase3_list = dx12_back->get_command_list(); } } const auto r = submit_transfer_three_phase( phase1_list, phase2_list, phase3_list, false); const bool = r.phase1_ok && r.phase2_ok && r.phase3_ran && r.phase3_ok; release_all_pending_uploads( | `bool` | 把全部 pending 按「过渡→拷贝→回迁」三段提交 |
| `release_all_pending_uploads()` | 无 | `构造` | 未提供说明 |
| `if (p.dst) p.dst->transition_upload(dx12_direct->get_command_list())` | p.dst) p.dst->transition_upload(dx12_direct->get_command_list(): p.dst) p.dst->transition_upload(dx12_direct->get_command_list() | `构造` | 未提供说明 |
| `p.dst->copy_from_upload(dx12_copy->get_command_list(), p.up->res.Get())` | dx12_copy->get_command_list(), p.up->res.Get(): dx12_copy->get_command_list(), p.up->res.Get() | `p.dst->` | 未提供说明 |
| `void release_all_pending_uploads() { if (m_upload_staging_pool) { for (auto& p : m_pending_uploads) { m_upload_staging_pool->release(p.up); } } m_pending_uploads.clear(); m_pending_bytes_ = 0; }` | ) { if (m_upload_staging_pool) { for (auto& p : m_pending_uploads) { m_upload_staging_pool->release(p.up); } } m_pending_uploads.clear(: ) { if (m_upload_staging_pool) { for (auto& p : m_pending_uploads) { m_upload_staging_pool->release(p.up); } } m_pending_uploads.clear( | `void` | 未提供说明 |
| `m_upload_staging_pool->release(p.up)` | up: p. | `m_upload_staging_pool->` | 未提供说明 |
| `m_pending_uploads.clear()` | 无 | `m_pending_uploads.` | 未提供说明 |
| `transfer_submit_result submit_transfer_three_phase( ID3D12GraphicsCommandList* phase1_cmd, ID3D12GraphicsCommandList* phase2_cmd, ID3D12GraphicsCommandList* phase3_cmd, bool phase3_requires_phase2) { transfer_submit_result r; if (!phase1_cmd \|\| !m_context) return r; fence_wait_kind_guard transfer_fg(fence_wait_kind::transfer); auto* direct_q = m_context->get_command_queue(); auto* copy_q = m_context->get_copy_command_queue(); if (!direct_q \|\| !copy_q) return r; const bool use_chain = k_use_transfer_queue_wait && m_context->ensure_transfer_fence(); ID3D12Fence* xfer_fence = use_chain ? m_context->get_transfer_fence() : nullptr; if (k_use_transfer_queue_wait && !use_chain) { print(MES::_war, "<DX12_Device> 传输衔接 fence 不可用，回退旧三段阻塞路径"); } auto exec_on = [](ID3D12CommandQueue* q, ID3D12GraphicsCommandList* cmd) { ID3D12CommandList* lists[] = { cmd }; q->ExecuteCommandLists(1, lists); }; if (use_chain) { exec_on(direct_q, phase1_cmd); const UINT64 f1 = m_context->next_transfer_fence_value(); if (FAILED(direct_q->Signal(xfer_fence, f1))) { r.phase1_ok = m_context->wait_for_gpu(5000); return r; } copy_q->Wait(xfer_fence, f1); r.phase1_ok = true; } else { exec_on(direct_q, phase1_cmd); r.phase1_ok = m_context->wait_for_gpu(5000); } if (!r.phase1_ok) return r; bool phase2_chained = false; if (phase2_cmd) { if (use_chain) { exec_on(copy_q, phase2_cmd); const UINT64 f2 = m_context->next_transfer_fence_value(); if (SUCCEEDED(copy_q->Signal(xfer_fence, f2))) { direct_q->Wait(xfer_fence, f2); r.phase2_ok = true; phase2_chained = true; } else { r.phase2_ok = m_context->wait_for_copy_gpu(5000); } } else { exec_on(copy_q, phase2_cmd); r.phase2_ok = m_context->wait_for_copy_gpu(5000); } } const bool want_phase3 = phase3_cmd && r.phase1_ok && (!phase3_requires_phase2 \|\| r.phase2_ok); if (want_phase3) { exec_on(direct_q, phase3_cmd); r.phase3_ran = true; } if (use_chain) { const bool tail_ok = m_context->wait_for_gpu(5000); if (r.phase3_ran) r.phase3_ok = tail_ok; if (!tail_ok) { r.phase1_ok = false; if (phase2_chained) r.phase2_ok = false; } } else if (r.phase3_ran) { r.phase3_ok = m_context->wait_for_gpu(5000); } else if (phase2_cmd && r.phase2_ok && !phase3_requires_phase2) { } return r; }` | phase1_cmd: ID3D12GraphicsCommandList*, phase2_cmd: ID3D12GraphicsCommandList*, phase3_cmd: ID3D12GraphicsCommandList*, phase3_ok: bool phase3_requires_phase2) { transfer_submit_result r; if (!phase1_cmd \|\| !m_context) return r; fence_wait_kind_guard transfer_fg(fence_wait_kind::transfer); auto* direct_q = m_context->get_command_queue(); auto* copy_q = m_context->get_copy_command_queue(); if (!direct_q \|\| !copy_q) return r; const bool use_chain = k_use_transfer_queue_wait && m_context->ensure_transfer_fence(); ID3D12Fence* xfer_fence = use_chain ? m_context->get_transfer_fence() : nullptr; if (k_use_transfer_queue_wait && !use_chain) { print(MES::_war, "<DX12_Device> 传输衔接 fence 不可用，回退旧三段阻塞路径"); } auto exec_on = [](ID3D12CommandQueue* q, ID3D12GraphicsCommandList* cmd) { ID3D12CommandList* lists[] = { cmd }; q->ExecuteCommandLists(1, lists); }; if (use_chain) { exec_on(direct_q, phase1_cmd); const UINT64 f1 = m_context->next_transfer_fence_value(); if (FAILED(direct_q->Signal(xfer_fence, f1))) { r.phase1_ok = m_context->wait_for_gpu(5000); return r; } copy_q->Wait(xfer_fence, f1); r.phase1_ok = true; } else { exec_on(direct_q, phase1_cmd); r.phase1_ok = m_context->wait_for_gpu(5000); } if (!r.phase1_ok) return r; bool phase2_chained = false; if (phase2_cmd) { if (use_chain) { exec_on(copy_q, phase2_cmd); const UINT64 f2 = m_context->next_transfer_fence_value(); if (SUCCEEDED(copy_q->Signal(xfer_fence, f2))) { direct_q->Wait(xfer_fence, f2); r.phase2_ok = true; phase2_chained = true; } else { r.phase2_ok = m_context->wait_for_copy_gpu(5000); } } else { exec_on(copy_q, phase2_cmd); r.phase2_ok = m_context->wait_for_copy_gpu(5000); } } const bool want_phase3 = phase3_cmd && r.phase1_ok && (!phase3_requires_phase2 \|\| r.phase2_ok); if (want_phase3) { exec_on(direct_q, phase3_cmd); r.phase3_ran = true; } if (use_chain) { const bool tail_ok = m_context->wait_for_gpu(5000); if (r.phase3_ran) r.phase3_ok = tail_ok; if (!tail_ok) { r.phase1_ok = false; if (phase2_chained) r.phase2_ok = false; } } else if (r.phase3_ran) { r. = m_context->wait_for_gpu(5000); } else if (phase2_cmd && r.phase2_ok && !phase3_requires_phase2 | `transfer_submit_result` | 衔接（k_use_transfer_queue_wait=true 且 fence 就绪）： 阶段1 Execute → Signal(F1) → COPY.Wait(F1)【GPU 侧】 阶段2 Execute → Signal(F2) → DIRECT.Wait(F2)【GPU 侧】 阶段3 Execute → 终点 wait_for_gpu（唯一一次 CPU 阻塞，计入 fence_wait） 若阶段2未提交，阶段3 不得 Wait(F2)（避免 GPU 永久等待）—— 此时阶段1/3 同在 DIRECT 队列，靠队列 FIFO 保序即可 |
| `fence_wait_kind_guard transfer_fg(fence_wait_kind::transfer)` | transfer: fence_wait_kind:: | `fence_wait_kind_guard` | R5：三段式传输路径上的所有 wait_for_* 记 transfer（含链式终点与旧路径回退） |
| `auto* direct_q = m_context->get_command_queue()` | 无 | `auto* direct_q = m_context->` | 未提供说明 |
| `auto* copy_q = m_context->get_copy_command_queue()` | 无 | `auto* copy_q = m_context->` | 未提供说明 |
| `const bool use_chain = k_use_transfer_queue_wait && m_context->ensure_transfer_fence()` | 无 | `const bool use_chain = k_use_transfer_queue_wait && m_context->` | 衔接 fence 未就绪或开关关闭 → 回退旧三段阻塞路径 |
| `print(MES::_war, "<DX12_Device> 传输衔接 fence 不可用，回退旧三段阻塞路径")` | _war: MES::, "<DX12_Device> 传输衔接 fence 不可用，回退旧三段阻塞路径": "<DX12_Device> 传输衔接 fence 不可用，回退旧三段阻塞路径" | `构造` | 未提供说明 |
| `q->ExecuteCommandLists(1, lists)` | 1: 1, lists: lists | `q->` | 未提供说明 |
| `exec_on(direct_q, phase1_cmd)` | direct_q: direct_q, phase1_cmd: phase1_cmd | `构造` | 未提供说明 |
| `const UINT64 f1 = m_context->next_transfer_fence_value()` | 无 | `const UINT64 f1 = m_context->` | 未提供说明 |
| `r.phase1_ok = m_context->wait_for_gpu(5000)` | 5000: 5000 | `r.phase1_ok = m_context->` | Signal 失败：不能让 COPY 永久 Wait(F1)，回退为本段 CPU 等待 |
| `copy_q->Wait(xfer_fence, f1)` | xfer_fence: xfer_fence, f1: f1 | `copy_q->` | 未提供说明 |
| `exec_on(copy_q, phase2_cmd)` | copy_q: copy_q, phase2_cmd: phase2_cmd | `构造` | 未提供说明 |
| `direct_q->Wait(xfer_fence, f2)` | xfer_fence: xfer_fence, f2: f2 | `direct_q->` | 未提供说明 |
| `r.phase2_ok = m_context->wait_for_copy_gpu(5000)` | 5000: 5000 | `r.phase2_ok = m_context->` | Signal 失败：改为本段 CPU 等待 COPY，阶段3不得 Wait(F2) |
| `exec_on(direct_q, phase3_cmd)` | direct_q: direct_q, phase3_cmd: phase3_cmd | `构造` | 阶段2已衔接时 DIRECT 队列前部已挂 Wait(F2)，本 Execute 排其后 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

`supports_feature` 诚实口径（方案约束 C14）：返回值与 `include/rhi/directx12/dx12_backend.h` 的 `dx12_features` 特性表逐项一致——表内字段按表取值（`raytracing`/`mesh_shader`/`variable_rate_shading`/`sampler_feedback` 为 false，`compute_shader`/`tessellation`/`geometry_shader`/`conservative_rasterization`/`tiled_resources`/`root_signature_version_1_1` 为 true），表外字符串一律 false。原实现对前四项虚报 true、对后三项漏报，已修正；一致性由 `tests/rhi/test_rhi_dx12.cpp` 的 `supports_feature_matches_dx12_features_table` 用例以 `get_dx12_features()` 表值全量断言（两头文件互相包含，无法直接共享表结构，故以测试作防漂移守卫）。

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

## T16：SM 6.10 / LinAlg 能力查询

- 实现见 [dx12_toolchain](dx12_toolchain.md) §5；新增 `dx12_device::query_shader_capabilities()` 返回 `dx12_device_detail::shader_capability_report`（shader model、linear algebra tier、Wave matrix multiply 支持与 EMULATED 标志）。
- `supports_capability` 扩展键：`shader_model_6_10`、`linear_algebra`、`linear_algebra_tier_1_0`、`linear_algebra_matrix_wave_f16_f16_f32`、`linear_algebra_matrix_wave_f32_f32_f32`、`linear_algebra_matrix_emulated_inputs`、`linear_algebra_matrix_emulated_outputs`；`supports_feature` 固定 10 项与 `device_info` 结构不变。
- 查询需 Agility 1.621 头（`MYLIB_RHI_AGILITY_SDK`）；头缺失/查询失败/驱动不支持时返回 false/0，不虚报。
- 动态 LinAlg 能力实际可用需 NVIDIA 驱动 635.05，本机 621.40 下按 driver-gated 记录。


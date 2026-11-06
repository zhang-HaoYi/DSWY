# gl_multi_gpu

> 模块文件：`include/rhi/opengl/gl_multi_gpu.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_gpu_adapter、gl_multi_gpu_enumerator、gl_explicit_multi_gpu、gl_gpu_selector、gl_compute_pipeline_enhanced 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_multi_gpu.h` 的职责是：定义 gl_gpu_adapter、gl_multi_gpu_enumerator、gl_explicit_multi_gpu、gl_gpu_selector、gl_compute_pipeline_enhanced 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_gpu_adapter` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `gl_multi_gpu_enumerator` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `gl_explicit_multi_gpu` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `gl_gpu_selector` | 类型定义与接口 | 具体后端或调用方按接口使用 |
| `gl_compute_pipeline_enhanced` | 类型定义与接口 | 具体后端或调用方按接口使用 |

设计要点：


## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_multi_gpu.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../multi_gpu.h` | 由源码声明引入 |
| `#include` | `../opengl/gl_device.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class gl_gpu_adapter`

无公开字段。

### `class gl_multi_gpu_enumerator`

无公开字段。

### `class gl_explicit_multi_gpu`

无公开字段。

### `class gl_gpu_selector`

无公开字段。

### `class gl_compute_pipeline_enhanced`

无公开字段。

## 4. API 参考

### `gl_gpu_adapter`

继承关系：`public gpu_adapter`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `const gpu_adapter_info& get_info() const override` | 无 | `const gpu_adapter_info&` | 未提供说明 |
| `public: gl_gpu_adapter(const gpu_adapter_info& info) : m_info(info) { print(MES::_log, "<GL_GPU_Adapter> 创建OpenGL适配器: " + info.name); }` | _log: const gpu_adapter_info& info) : m_info(info) { print(MES::, name: "<GL_GPU_Adapter> 创建OpenGL适配器: " + info. | `public:` | 未提供说明 |
| `print(MES::_log, "<GL_GPU_Adapter> 创建OpenGL适配器: " + info.name)` | _log: MES::, name: "<GL_GPU_Adapter> 创建OpenGL适配器: " + info. | `构造` | 未提供说明 |
| `std::unique_ptr<device> create_device() override { print(MES::_war, "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备"); return nullptr; }` | _war: ) override { print(MES::, "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备": "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备" | `std::unique_ptr<device>` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备")` | _war: MES::, "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备": "<GL_GPU_Adapter> OpenGL不支持独立设备创建，请通过gl_context获取设备" | `构造` | 未提供说明 |
| `bool is_valid() const override { return true; }` | 无 | `bool` | 未提供说明 |
| `backend_type get_backend_type() const override { return backend_type::opengl; }` | 无 | `backend_type` | 未提供说明 |

### `gl_multi_gpu_enumerator`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `return 0; } static uint32_t get_max_work_group_size()` | 无 | `return 0; } static uint32_t` | 未提供说明 |
| `public: static std::vector<std::unique_ptr<gpu_adapter>> enumerate_adapters() { std::vector<std::unique_ptr<gpu_adapter>> adapters; gpu_adapter_info primary_info; primary_info.name = "OpenGL Primary GPU"; primary_info.description = "OpenGL Default Renderer"; primary_info.vendor = determine_vendor_from_gl(); primary_info.dedicated_video_memory = estimate_vram(); primary_info.supports_raytracing = false; primary_info.supports_mesh_shader = false; primary_info.max_work_group_size = get_max_work_group_size(); adapters.push_back(std::make_unique<gl_gpu_adapter>(primary_info)); print(MES::_inf, "<GL_MultiGPU> OpenGL适配器枚举完成"); return adapters; }` | max_work_group_size: ) { std::vector<std::unique_ptr<gpu_adapter>> adapters; gpu_adapter_info primary_info; primary_info.name = "OpenGL Primary GPU"; primary_info.description = "OpenGL Default Renderer"; primary_info.vendor = determine_vendor_from_gl(); primary_info.dedicated_video_memory = estimate_vram(); primary_info.supports_raytracing = false; primary_info.supports_mesh_shader = false; primary_info. = get_max_work_group_size(); adapters.push_back(std::make_unique<gl_gpu_adapter>(primary_info)); print(MES::_inf, "<GL_MultiGPU> OpenGL适配器枚举完成": "<GL_MultiGPU> OpenGL适配器枚举完成" | `public: static std::vector<std::unique_ptr<gpu_adapter>>` | 未提供说明 |
| `primary_info.vendor = determine_vendor_from_gl()` | 无 | `primary_info.vendor =` | 未提供说明 |
| `primary_info.dedicated_video_memory = estimate_vram()` | 无 | `primary_info.dedicated_video_memory =` | 未提供说明 |
| `adapters.push_back(std::make_unique<gl_gpu_adapter>(primary_info))` | std::make_unique<gl_gpu_adapter>(primary_info): std::make_unique<gl_gpu_adapter>(primary_info) | `adapters.` | 未提供说明 |
| `print(MES::_inf, "<GL_MultiGPU> OpenGL适配器枚举完成")` | _inf: MES::, "<GL_MultiGPU> OpenGL适配器枚举完成": "<GL_MultiGPU> OpenGL适配器枚举完成" | `构造` | 未提供说明 |
| `private: static gpu_vendor determine_vendor_from_gl() { const char* vendor_str = reinterpret_cast<const char*>(glGetString(GL_VENDOR)); if (!vendor_str) return gpu_vendor::unknown; std::string vendor(vendor_str); if (vendor.find("NVIDIA") != std::string::npos) { return gpu_vendor::nvidia; } else if (vendor.find("AMD") != std::string::npos \|\| vendor.find("ATI") != std::string::npos) { return gpu_vendor::amd; } else if (vendor.find("Intel") != std::string::npos) { return gpu_vendor::intel; } else if (vendor.find("Qualcomm") != std::string::npos) { return gpu_vendor::qualcomm; } else if (vendor.find("ARM") != std::string::npos) { return gpu_vendor::arm; } else if (vendor.find("Broadcom") != std::string::npos) { return gpu_vendor::broadcom; } return gpu_vendor::unknown; }` | ) { const char* vendor_str = reinterpret_cast<const char*>(glGetString(GL_VENDOR)); if (!vendor_str) return gpu_vendor::unknown; std::string vendor(vendor_str); if (vendor.find("NVIDIA") != std::string::npos) { return gpu_vendor::nvidia; } else if (vendor.find("AMD") != std::string::npos \|\| vendor.find("ATI") != std::string::npos) { return gpu_vendor::amd; } else if (vendor.find("Intel") != std::string::npos) { return gpu_vendor::intel; } else if (vendor.find("Qualcomm") != std::string::npos) { return gpu_vendor::qualcomm; } else if (vendor.find("ARM") != std::string::npos) { return gpu_vendor::arm; } else if (vendor.find("Broadcom") !: ) { const char* vendor_str = reinterpret_cast<const char*>(glGetString(GL_VENDOR)); if (!vendor_str) return gpu_vendor::unknown; std::string vendor(vendor_str); if (vendor.find("NVIDIA") != std::string::npos) { return gpu_vendor::nvidia; } else if (vendor.find("AMD") != std::string::npos \|\| vendor.find("ATI") != std::string::npos) { return gpu_vendor::amd; } else if (vendor.find("Intel") != std::string::npos) { return gpu_vendor::intel; } else if (vendor.find("Qualcomm") != std::string::npos) { return gpu_vendor::qualcomm; } else if (vendor.find("ARM") != std::string::npos) { return gpu_vendor::arm; } else if (vendor.find("Broadcom") ! = std::string::npos | `private: static gpu_vendor` | 未提供说明 |
| `std::string vendor(vendor_str)` | vendor_str: vendor_str | `std::string` | 未提供说明 |
| `static size_t estimate_vram() { GLint vram_kb = 0; glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, &vram_kb); if (vram_kb > 0) { return static_cast<size_t>(vram_kb) * 1024; } glGetIntegerv(GL_TEXTURE_FREE_MEMORY_ATI, &vram_kb); if (vram_kb > 0) { return static_cast<size_t>(vram_kb) * 1024; } return 0; }` | vram_kb: ) { GLint = 0; glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, vram_kb: &vram_kb); if (vram_kb > 0) { return static_cast<size_t>(vram_kb) * 1024; } glGetIntegerv(GL_TEXTURE_FREE_MEMORY_ATI, &vram_kb); if (vram_kb > 0) { return static_cast<size_t>( | `size_t` | 未提供说明 |
| `glGetIntegerv(GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, &vram_kb)` | GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX: GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, vram_kb: & | `构造` | 未提供说明 |
| `glGetIntegerv(GL_TEXTURE_FREE_MEMORY_ATI, &vram_kb)` | GL_TEXTURE_FREE_MEMORY_ATI: GL_TEXTURE_FREE_MEMORY_ATI, vram_kb: & | `构造` | 未提供说明 |
| `static uint32_t get_max_work_group_size() { GLint max_size = 0; glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &max_size); return static_cast<uint32_t>(max_size > 0 ? max_size : 1024); }` | max_size: ) { GLint = 0; glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &max_size); return static_cast<uint32_t>(max_size > 0 ? max_size : 1024: &max_size); return static_cast<uint32_t>(max_size > 0 ? max_size : 1024 | `uint32_t` | 未提供说明 |
| `glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &max_size)` | GL_MAX_COMPUTE_WORK_GROUP_SIZE: GL_MAX_COMPUTE_WORK_GROUP_SIZE, max_size: & | `构造` | 未提供说明 |

### `gl_explicit_multi_gpu`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static bool create_shared_resource([[maybe_unused]] void* device, [[maybe_unused]] size_t size, [[maybe_unused]] void** resource, [[maybe_unused]] void** shared_handle)` | device: [[maybe_unused]] void*, size: [[maybe_unused]] size_t, resource: [[maybe_unused]] void**, shared_handle: [[maybe_unused]] void** | `bool` | 未提供说明 |
| `public: static bool check_cross_gpu_support([[maybe_unused]] void* device1, [[maybe_unused]] void* device2) { print(MES::_war, "<GL_MultiGPU> OpenGL不支持跨GPU资源共享"); return false; }` | device1: [[maybe_unused]] void*, _war: [[maybe_unused]] void* device2) { print(MES::, "<GL_MultiGPU> OpenGL不支持跨GPU资源共享": "<GL_MultiGPU> OpenGL不支持跨GPU资源共享" | `public: static bool` | 未提供说明 |
| `print(MES::_war, "<GL_MultiGPU> OpenGL不支持跨GPU资源共享")` | _war: MES::, "<GL_MultiGPU> OpenGL不支持跨GPU资源共享": "<GL_MultiGPU> OpenGL不支持跨GPU资源共享" | `构造` | 未提供说明 |
| `static bool create_shared_resource([[maybe_unused]] void* device, [[maybe_unused]] size_t size, [[maybe_unused]] void** resource, [[maybe_unused]] void** shared_handle) { print(MES::_war, "<GL_MultiGPU> OpenGL不支持显式多GPU共享"); return false; }` | device: [[maybe_unused]] void*, size: [[maybe_unused]] size_t, resource: [[maybe_unused]] void**, _war: [[maybe_unused]] void** shared_handle) { print(MES::, "<GL_MultiGPU> OpenGL不支持显式多GPU共享": "<GL_MultiGPU> OpenGL不支持显式多GPU共享" | `bool` | 未提供说明 |
| `print(MES::_war, "<GL_MultiGPU> OpenGL不支持显式多GPU共享")` | _war: MES::, "<GL_MultiGPU> OpenGL不支持显式多GPU共享": "<GL_MultiGPU> OpenGL不支持显式多GPU共享" | `构造` | 未提供说明 |
| `static bool open_shared_resource([[maybe_unused]] void* device, [[maybe_unused]] void* shared_handle, [[maybe_unused]] void** resource) { print(MES::_war, "<GL_MultiGPU> OpenGL不支持打开共享资源"); return false; }` | device: [[maybe_unused]] void*, shared_handle: [[maybe_unused]] void*, _war: [[maybe_unused]] void** resource) { print(MES::, "<GL_MultiGPU> OpenGL不支持打开共享资源": "<GL_MultiGPU> OpenGL不支持打开共享资源" | `bool` | 未提供说明 |
| `print(MES::_war, "<GL_MultiGPU> OpenGL不支持打开共享资源")` | _war: MES::, "<GL_MultiGPU> OpenGL不支持打开共享资源": "<GL_MultiGPU> OpenGL不支持打开共享资源" | `构造` | 未提供说明 |

### `gl_gpu_selector`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `static gpu_adapter_info get_gpu_info_by_index([[maybe_unused]] uint32_t index)` | index: [[maybe_unused]] uint32_t | `gpu_adapter_info` | 未提供说明 |
| `public: static std::vector<gpu_adapter_info> get_all_gpu_info() { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU枚举，返回默认GPU信息"); std::vector<gpu_adapter_info> infos; gpu_adapter_info default_info; default_info.name = "OpenGL Default GPU"; default_info.description = "OpenGL Default Renderer"; default_info.vendor = gpu_vendor::unknown; infos.push_back(default_info); return infos; }` | _war: ) { print(MES::, vendor: "<GL_GPU_Selector> OpenGL不支持GPU枚举，返回默认GPU信息"); std::vector<gpu_adapter_info> infos; gpu_adapter_info default_info; default_info.name = "OpenGL Default GPU"; default_info.description = "OpenGL Default Renderer"; default_info. = gpu_vendor::unknown; infos.push_back(default_info | `public: static std::vector<gpu_adapter_info>` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU枚举，返回默认GPU信息")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持GPU枚举，返回默认GPU信息": "<GL_GPU_Selector> OpenGL不支持GPU枚举，返回默认GPU信息" | `构造` | 未提供说明 |
| `infos.push_back(default_info)` | default_info: default_info | `infos.` | 未提供说明 |
| `static gpu_adapter_info get_gpu_info_by_index([[maybe_unused]] uint32_t index) { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息"); gpu_adapter_info default_info; default_info.name = "OpenGL Default GPU"; return default_info; }` | _war: [[maybe_unused]] uint32_t index) { print(MES::, "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息": "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息" | `gpu_adapter_info` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息": "<GL_GPU_Selector> OpenGL不支持GPU索引选择，返回默认GPU信息" | `构造` | 未提供说明 |
| `static std::unique_ptr<gpu_adapter> get_adapter_by_luid([[maybe_unused]] uint64_t luid) { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU"); return nullptr; }` | _war: [[maybe_unused]] uint64_t luid) { print(MES::, "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU": "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU" | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU": "<GL_GPU_Selector> OpenGL不支持通过LUID选择GPU" | `构造` | 未提供说明 |
| `static std::unique_ptr<gpu_adapter> get_adapter_by_name([[maybe_unused]] const std::string& name) { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU"); return nullptr; }` | _war: [[maybe_unused]] const std::string& name) { print(MES::, "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU": "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU" | `std::unique_ptr<gpu_adapter>` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU": "<GL_GPU_Selector> OpenGL不支持通过名称选择GPU" | `构造` | 未提供说明 |
| `static std::unique_ptr<device> create_device_for_adapter([[maybe_unused]] gpu_adapter* adapter) { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()"); return nullptr; }` | _war: [[maybe_unused]] gpu_adapter* adapter) { print(MES::, "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()": "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()" | `std::unique_ptr<device>` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()": "<GL_GPU_Selector> OpenGL不支持通过适配器创建设备，请使用gl_context::get_device()" | `构造` | 未提供说明 |
| `static std::unique_ptr<device> create_device_for_selected_gpu() { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()"); return nullptr; }` | _war: ) { print(MES::, "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()": "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()" | `std::unique_ptr<device>` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()": "<GL_GPU_Selector> OpenGL不支持GPU选择设备创建，请使用gl_context::get_device()" | `构造` | 未提供说明 |
| `static void print_gpu_list() { print(MES::_inf, "<GL_GPU_Selector> OpenGL不支持GPU枚举"); print(MES::_inf, " OpenGL使用当前上下文的默认GPU"); }` | _inf: ) { print(MES::, _inf: "<GL_GPU_Selector> OpenGL不支持GPU枚举"); print(MES::, " OpenGL使用当前上下文的默认GPU": " OpenGL使用当前上下文的默认GPU" | `void` | 未提供说明 |
| `print(MES::_inf, "<GL_GPU_Selector> OpenGL不支持GPU枚举")` | _inf: MES::, "<GL_GPU_Selector> OpenGL不支持GPU枚举": "<GL_GPU_Selector> OpenGL不支持GPU枚举" | `构造` | 未提供说明 |
| `print(MES::_inf, " OpenGL使用当前上下文的默认GPU")` | _inf: MES::, " OpenGL使用当前上下文的默认GPU": " OpenGL使用当前上下文的默认GPU" | `构造` | 未提供说明 |
| `static void set_gpu_selection_config([[maybe_unused]] const gpu_selection_config& config) { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略"); }` | _war: [[maybe_unused]] const gpu_selection_config& config) { print(MES::, "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略": "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略" | `void` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略": "<GL_GPU_Selector> OpenGL不支持GPU选择配置，设置将被忽略" | `构造` | 未提供说明 |
| `static gpu_selection_result select_gpu([[maybe_unused]] const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果"); gpu_selection_result result; result.success = true; result.selected_index = 0; result.selected_name = "OpenGL Default GPU"; result.message = "OpenGL使用默认GPU"; return result; }` | _war: [[maybe_unused]] const std::vector<std::unique_ptr<gpu_adapter>>& adapters) { print(MES::, "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果": "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果" | `gpu_selection_result` | 未提供说明 |
| `print(MES::_war, "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果")` | _war: MES::, "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果": "<GL_GPU_Selector> OpenGL不支持GPU选择，返回默认结果" | `构造` | 未提供说明 |

### `gl_compute_pipeline_enhanced`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~gl_compute_pipeline_enhanced() = default` | 无 | `析构` | 未提供说明 |
| `bool initialize([[maybe_unused]] std::shared_ptr<device> dev)` | dev: [[maybe_unused]] std::shared_ptr<device> | `bool` | 未提供说明 |
| `void shutdown()` | 无 | `void` | 未提供说明 |
| `void set_uniform_3f(const std::string& name, float v0, float v1, float v2)` | name: const std::string&, v0: float, v1: float, v2: float | `void` | 未提供说明 |
| `void bind_storage_buffer(uint32_t binding, GLuint buffer)` | binding: uint32_t, buffer: GLuint | `void` | 未提供说明 |
| `public: gl_compute_pipeline_enhanced() = default` | 无 | `public:` | 未提供说明 |
| `bool initialize([[maybe_unused]] std::shared_ptr<device> dev) { GLint compute_supported = 0; glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &compute_supported); if (compute_supported == 0) { print(MES::_err, "<GL_ComputePipeline> 计算着色器不支持"); return false; } m_initialized = true; print(MES::_inf, "<GL_ComputePipeline> 计算管线初始化成功"); return true; }` | compute_supported: [[maybe_unused]] std::shared_ptr<device> dev) { GLint = 0; glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &compute_supported); if (compute_supported =: &compute_supported); if (compute_supported = = 0) { print(MES::_err, m_initialized: "<GL_ComputePipeline> 计算着色器不支持"); return false; } = true; print(MES::_inf, "<GL_ComputePipeline> 计算管线初始化成功": "<GL_ComputePipeline> 计算管线初始化成功" | `bool` | 未提供说明 |
| `glGetIntegerv(GL_MAX_COMPUTE_WORK_GROUP_SIZE, &compute_supported)` | GL_MAX_COMPUTE_WORK_GROUP_SIZE: GL_MAX_COMPUTE_WORK_GROUP_SIZE, compute_supported: & | `构造` | 未提供说明 |
| `print(MES::_err, "<GL_ComputePipeline> 计算着色器不支持")` | _err: MES::, "<GL_ComputePipeline> 计算着色器不支持": "<GL_ComputePipeline> 计算着色器不支持" | `构造` | 未提供说明 |
| `print(MES::_inf, "<GL_ComputePipeline> 计算管线初始化成功")` | _inf: MES::, "<GL_ComputePipeline> 计算管线初始化成功": "<GL_ComputePipeline> 计算管线初始化成功" | `构造` | 未提供说明 |
| `bool set_shader_source(const std::string& source, [[maybe_unused]] const std::string& entry_point = "main") { if (!m_initialized) return false; m_program = glCreateProgram(); GLuint shader = glCreateShader(GL_COMPUTE_SHADER); const char* src = source.c_str(); glShaderSource(shader, 1, &src, nullptr); glCompileShader(shader); GLint compiled = 0; glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled); if (!compiled) { GLint log_len = 0; glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_len); std::vector<char> log(log_len); glGetShaderInfoLog(shader, log_len, nullptr, log.data()); print(MES::_err, "<GL_ComputePipeline> 着色器编译失败: " + std::string(log.data())); glDeleteShader(shader); return false; } glAttachShader(m_program, shader); glLinkProgram(m_program); GLint linked = 0; glGetProgramiv(m_program, GL_LINK_STATUS, &linked); if (!linked) { GLint log_len = 0; glGetProgramiv(m_program, GL_INFO_LOG_LENGTH, &log_len); std::vector<char> log(log_len); glGetProgramInfoLog(m_program, log_len, nullptr, log.data()); print(MES::_err, "<GL_ComputePipeline> 程序链接失败: " + std::string(log.data())); glDeleteShader(shader); return false; } glDeleteShader(shader); print(MES::_inf, "<GL_ComputePipeline> 计算着色器设置成功"); return true; }` | source: const std::string&, src: [[maybe_unused]] const std::string& entry_point = "main") { if (!m_initialized) return false; m_program = glCreateProgram(); GLuint shader = glCreateShader(GL_COMPUTE_SHADER); const char* = source.c_str(); glShaderSource(shader, 1: 1, src: &, compiled: nullptr); glCompileShader(shader); GLint = 0; glGetShaderiv(shader, GL_COMPILE_STATUS: GL_COMPILE_STATUS, log_len: &compiled); if (!compiled) { GLint = 0; glGetShaderiv(shader, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, shader: &log_len); std::vector<char> log(log_len); glGetShaderInfoLog(, log_len: log_len, nullptr: nullptr, _err: log.data()); print(MES::, m_program: "<GL_ComputePipeline> 着色器编译失败: " + std::string(log.data())); glDeleteShader(shader); return false; } glAttachShader(, linked: shader); glLinkProgram(m_program); GLint = 0; glGetProgramiv(m_program, GL_LINK_STATUS: GL_LINK_STATUS, log_len: &linked); if (!linked) { GLint = 0; glGetProgramiv(m_program, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, m_program: &log_len); std::vector<char> log(log_len); glGetProgramInfoLog(, log_len: log_len, nullptr: nullptr, _err: log.data()); print(MES::, _inf: "<GL_ComputePipeline> 程序链接失败: " + std::string(log.data())); glDeleteShader(shader); return false; } glDeleteShader(shader); print(MES::, "<GL_ComputePipeline> 计算着色器设置成功": "<GL_ComputePipeline> 计算着色器设置成功" | `bool` | 未提供说明 |
| `m_program = glCreateProgram()` | 无 | `m_program =` | 未提供说明 |
| `GLuint shader = glCreateShader(GL_COMPUTE_SHADER)` | GL_COMPUTE_SHADER: GL_COMPUTE_SHADER | `GLuint shader =` | 未提供说明 |
| `const char* src = source.c_str()` | 无 | `const char* src = source.` | 未提供说明 |
| `glShaderSource(shader, 1, &src, nullptr)` | shader: shader, 1: 1, src: &, nullptr: nullptr | `构造` | 未提供说明 |
| `glCompileShader(shader)` | shader: shader | `构造` | 未提供说明 |
| `glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled)` | shader: shader, GL_COMPILE_STATUS: GL_COMPILE_STATUS, compiled: & | `构造` | 未提供说明 |
| `glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_len)` | shader: shader, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, log_len: & | `构造` | 未提供说明 |
| `std::vector<char> log(log_len)` | log_len: log_len | `std::vector<char>` | 未提供说明 |
| `glGetShaderInfoLog(shader, log_len, nullptr, log.data())` | shader: shader, log_len: log_len, nullptr: nullptr, log.data(): log.data() | `构造` | 未提供说明 |
| `print(MES::_err, "<GL_ComputePipeline> 着色器编译失败: " + std::string(log.data()))` | _err: MES::, "<GL_ComputePipeline> 着色器编译失败: " + std::string(log.data()): "<GL_ComputePipeline> 着色器编译失败: " + std::string(log.data()) | `构造` | 未提供说明 |
| `glDeleteShader(shader)` | shader: shader | `构造` | 未提供说明 |
| `glAttachShader(m_program, shader)` | m_program: m_program, shader: shader | `构造` | 未提供说明 |
| `glLinkProgram(m_program)` | m_program: m_program | `构造` | 未提供说明 |
| `glGetProgramiv(m_program, GL_LINK_STATUS, &linked)` | m_program: m_program, GL_LINK_STATUS: GL_LINK_STATUS, linked: & | `构造` | 未提供说明 |
| `glGetProgramiv(m_program, GL_INFO_LOG_LENGTH, &log_len)` | m_program: m_program, GL_INFO_LOG_LENGTH: GL_INFO_LOG_LENGTH, log_len: & | `构造` | 未提供说明 |
| `glGetProgramInfoLog(m_program, log_len, nullptr, log.data())` | m_program: m_program, log_len: log_len, nullptr: nullptr, log.data(): log.data() | `构造` | 未提供说明 |
| `print(MES::_err, "<GL_ComputePipeline> 程序链接失败: " + std::string(log.data()))` | _err: MES::, "<GL_ComputePipeline> 程序链接失败: " + std::string(log.data()): "<GL_ComputePipeline> 程序链接失败: " + std::string(log.data()) | `构造` | 未提供说明 |
| `print(MES::_inf, "<GL_ComputePipeline> 计算着色器设置成功")` | _inf: MES::, "<GL_ComputePipeline> 计算着色器设置成功": "<GL_ComputePipeline> 计算着色器设置成功" | `构造` | 未提供说明 |
| `void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1) { if (!m_initialized \|\| m_program == 0) return; glUseProgram(m_program); glDispatchCompute(x, y, z); glMemoryBarrier(GL_ALL_BARRIER_BITS); }` | x: uint32_t, y: uint32_t = 1, uint32_t z = 1) { if (!m_initialized \|\| m_program =: uint32_t z = 1) { if (!m_initialized \|\| m_program = = 0) return; glUseProgram(m_program); glDispatchCompute(x, y: y, GL_ALL_BARRIER_BITS: z); glMemoryBarrier( | `void` | 未提供说明 |
| `glUseProgram(m_program)` | m_program: m_program | `构造` | 未提供说明 |
| `glDispatchCompute(x, y, z)` | x: x, y: y, z: z | `构造` | 未提供说明 |
| `glMemoryBarrier(GL_ALL_BARRIER_BITS)` | GL_ALL_BARRIER_BITS: GL_ALL_BARRIER_BITS | `构造` | 未提供说明 |
| `void dispatch_indirect([[maybe_unused]] void* indirect_buffer, [[maybe_unused]] size_t offset) { print(MES::_war, "<GL_ComputePipeline> 间接调度暂未实现"); }` | indirect_buffer: [[maybe_unused]] void*, _war: [[maybe_unused]] size_t offset) { print(MES::, "<GL_ComputePipeline> 间接调度暂未实现": "<GL_ComputePipeline> 间接调度暂未实现" | `void` | 未提供说明 |
| `print(MES::_war, "<GL_ComputePipeline> 间接调度暂未实现")` | _war: MES::, "<GL_ComputePipeline> 间接调度暂未实现": "<GL_ComputePipeline> 间接调度暂未实现" | `构造` | 未提供说明 |
| `void set_uniform_1i(const std::string& name, int value) { if (m_program == 0) return; GLint loc = glGetUniformLocation(m_program, name.c_str()); if (loc >= 0) glUniform1i(loc, value); }` | name: const std::string&, loc: int value) { if (m_program == 0) return; GLint = glGetUniformLocation(m_program, name.c_str()); if (loc >: name.c_str()); if (loc > = 0) glUniform1i(loc, value | `void` | 未提供说明 |
| `GLint loc = glGetUniformLocation(m_program, name.c_str())` | m_program: m_program, name.c_str(): name.c_str() | `GLint loc =` | 未提供说明 |
| `if (loc >= 0) glUniform1i(loc, value)` | loc >: loc > = 0) glUniform1i(loc, value | `构造` | 未提供说明 |
| `void set_uniform_1f(const std::string& name, float value) { if (m_program == 0) return; GLint loc = glGetUniformLocation(m_program, name.c_str()); if (loc >= 0) glUniform1f(loc, value); }` | name: const std::string&, loc: float value) { if (m_program == 0) return; GLint = glGetUniformLocation(m_program, name.c_str()); if (loc >: name.c_str()); if (loc > = 0) glUniform1f(loc, value | `void` | 未提供说明 |
| `void set_uniform_3f(const std::string& name, float v0, float v1, float v2) { if (m_program == 0) return; GLint loc = glGetUniformLocation(m_program, name.c_str()); if (loc >= 0) glUniform3f(loc, v0, v1, v2); }` | name: const std::string&, v0: float, v1: float, loc: float v2) { if (m_program == 0) return; GLint = glGetUniformLocation(m_program, name.c_str()); if (loc >: name.c_str()); if (loc > = 0) glUniform3f(loc, v0, v1, v2 | `void` | 未提供说明 |
| `void set_uniform_4f(const std::string& name, float v0, float v1, float v2, float v3) { if (m_program == 0) return; GLint loc = glGetUniformLocation(m_program, name.c_str()); if (loc >= 0) glUniform4f(loc, v0, v1, v2, v3); }` | name: const std::string&, v0: float, v1: float, v2: float, loc: float v3) { if (m_program == 0) return; GLint = glGetUniformLocation(m_program, name.c_str()); if (loc >: name.c_str()); if (loc > = 0) glUniform4f(loc, v0, v1, v2, v3 | `void` | 未提供说明 |
| `void bind_storage_buffer(uint32_t binding, GLuint buffer) { glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buffer); }` | binding: uint32_t, GL_SHADER_STORAGE_BUFFER: GLuint buffer) { glBindBufferBase(, binding: binding, buffer: buffer | `void` | 未提供说明 |
| `glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding, buffer)` | GL_SHADER_STORAGE_BUFFER: GL_SHADER_STORAGE_BUFFER, binding: binding, buffer: buffer | `构造` | 未提供说明 |
| `void bind_image_texture(uint32_t unit, GLuint texture, GLenum access, GLenum format) { glBindImageTexture(unit, texture, 0, GL_FALSE, 0, access, format); }` | unit: uint32_t, texture: GLuint, access: GLenum, unit: GLenum format) { glBindImageTexture(, texture: texture, 0: 0, GL_FALSE: GL_FALSE, 0: 0, access: access, format: format | `void` | 未提供说明 |
| `glBindImageTexture(unit, texture, 0, GL_FALSE, 0, access, format)` | unit: unit, texture: texture, 0: 0, GL_FALSE: GL_FALSE, 0: 0, access: access, format: format | `构造` | 未提供说明 |
| `bool is_initialized() const { return m_initialized; }` | 无 | `bool` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void initialize_gl_multi_gpu()` | 无 | `void` | 未提供说明 |
| `void initialize_gl_with_gpu_selection()` | 无 | `void` | 未提供说明 |
| `void initialize_gl_for_crossfire()` | 无 | `void` | 未提供说明 |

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


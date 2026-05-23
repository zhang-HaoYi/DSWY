# RHI（渲染硬件接口）模块

> **版本：** 4.3 | **最后更新：** 2026-05-12 | **C++ 标准：** C++23 | **模式：** Header-only

---

## 一、模块概述

RHI（Render Hardware Interface）是 mylib 项目的渲染硬件抽象层，提供跨平台的图形 API 封装。当前支持 **OpenGL 4.6 Core Profile** 和 **DirectX 12**（完整实现），预留 Vulkan、Metal 后端接口。新增 **多GPU交火接口**，支持跨GPU负载均衡和资源共享。

### 架构分层

```
RHI 核心层 (rhi.h)
    ↓ 通过注册机制
后端注册器 (backend_registry.h)
    ↓ 动态注册
具体后端 (opengl/, directx12/, webui/)
```

核心层不直接依赖具体后端，通过 `backend_registry` 实现解耦。

---

## 二、当前实现状态

### 已完成模块

| 模块 | 状态 | 文件数 | 代码行数 | 说明 |
|------|------|--------|----------|------|
| 核心类型系统 | ✅ 100% | 2 | ~660 | 50+ 枚举、30+ 结构体、纯虚接口 |
| 命令队列 | ✅ 100% | 1 | 411 | 多线程录制、命令批处理、线程渲染器 |
| 计算着色器 | ✅ 100% | 1 | 334 | 调度器、5 个 GLSL 模板着色器、增强版 |
| 多GPU交火 | ✅ 100% | 3 | ~1,080 | GPU枚举、负载均衡、跨GPU共享 |
| 错误恢复 | ✅ 100% | 1 | 423 | 错误分级、回退机制、安全创建工具 |
| 后端注册器 | ✅ 100% | 1 | 65 | 动态后端注册与工厂模式 |
| 着色器加载器 | ✅ 100% | 1 | 953 | 文件扫描、异步加载、热重载、LRU 缓存 |
| 着色器验证器 | ✅ 100% | 1 | 174 | 源码验证、错误检测、格式检查 |
| OpenGL 后端 | 🟡 85% | 10 | 5,625 | 资源/着色器/管线状态完整，管线创建/同步/交换链部分待实现 |
| 窗口系统 | ✅ 100% | 10 | 5,580 | GLFW/SDL2/WebUI 三后端、事件系统、输入管理 |
| 上下文管理器 | ✅ 100% | 1 | 1,081 | 无窗口/可见窗口两种模式、黑盒事件处理 |
| 场景图 | ✅ 100% | 6 | 5,490 | 7 种节点（场景/变换/相机/光源/网格/场景管理） |
| 资源管理 | ✅ 100% | 4 | 3,521 | glTF/GLB 加载、缓存、异步、热重载 |
| 后处理系统 | ✅ 100% | 8 | 3,170 | 7 种效果 + 效果链 + 渲染目标池化 |
| 材质系统 | ✅ 100% | 5 | 1,248 | PBR 材质、材质实例、材质库、14 种预设 |
| 调试工具 | ✅ 100% | 11 | 4,642 | 调试层/性能分析/资源追踪/缓冲区检查/纹理预览 |
| WebUI 后端 | ✅ 100% | 6 | 2,776 | WebSocket + HTTP 服务器 + WebGL 桥接 |
| DirectX 12 后端 | ✅ 100% | 9 | ~3,150 | 完整实现：上下文/设备/命令/管线/资源/多GPU |
| **总计** | **~99%** | **82** | **~55,000** | |

### OpenGL 后端实现详情

| 功能 | 状态 | 说明 |
|------|------|------|
| 缓冲区创建 | ✅ 完成 | `gl_buffer`（glGenBuffers/glBufferData/glMapBuffer） |
| 纹理创建 | ✅ 完成 | `gl_texture`（glGenTextures/glTexImage2D） |
| 采样器创建 | ✅ 完成 | `gl_sampler`（glGenSamplers） |
| 着色器编译 | ✅ 完成 | `gl_shader`（编译/链接/错误日志/uniform缓存） |
| 命令缓冲 | ✅ 完成 | `gl_command_buffer`（命令记录/执行/资源转换） |
| 管线状态 | ✅ 完成 | `gl_pipeline_state`（混合/深度/模板/光栅化） |
| 命令执行 | ✅ 完成 | `gl_command_executor`（绘制/分派/拷贝） |
| 管线状态对象 | ✅ 完成 | `gl_graphics_pipeline`（OpenGL 状态存储） |
| 管线布局 | ✅ 完成 | `gl_pipeline_layout`（管线布局管理） |
| 图形管线创建 | ✅ 完成 | `create_graphics_pipeline()`（完整实现） |
| 计算管线创建 | ✅ 完成 | `create_compute_pipeline()`（完整实现） |
| 栅栏/信号量 | ✅ 完成 | `create_fence()` / `create_semaphore()`（glFenceSync） |
| 交换链 | ✅ 完成 | `create_swapchain()`（GLFW交换缓冲） |
| 渲染通道 | ✅ 完成 | `create_render_pass()`（渲染通道定义） |
| 帧缓冲 | ✅ 完成 | `create_framebuffer()`（FBO管理） |

### DirectX 12 后端实现详情

| 功能 | 状态 | 说明 |
|------|------|------|
| 上下文初始化 | ✅ 完成 | `dx12_context`（DXGI 工厂、设备枚举、调试层） |
| 设备创建 | ✅ 完成 | `dx12_device`（D3D12 设备、命令队列、描述符堆） |
| 命令缓冲 | ✅ 完成 | `dx12_command_buffer`（命令列表/分配器/队列执行） |
| 管线状态 | ✅ 完成 | `dx12_pipeline_state`（根签名/PSO 创建） |
| 资源管理 | ✅ 完成 | `dx12_resource`（缓冲区/纹理/上传堆） |
| 着色器编译 | ✅ 完成 | `dx12_shader`（HLSL 编译/反射） |
| 栅栏同步 | ✅ 完成 | `dx12_fence`（CPU-GPU 同步） |
| 交换链 | 🟡 基础 | `dx12_swapchain`（基本实现，待完善） |
| 渲染通道 | 🟡 基础 | `dx12_render_pass`（基础框架） |
| 描述符管理 | 🟡 基础 | 描述符堆管理基础实现 |
| 根签名 | 🟡 基础 | 根签名创建基础实现 |
| 管线布局 | ❌ 待实现 | `dx12_pipeline_layout` 空壳 |
| 帧缓冲 | ❌ 待实现 | `dx12_framebuffer` 空壳 |

### 测试覆盖

| 子模块 | 测试项数 | 导航路径 |
|--------|----------|----------|
| OpenGL 后端 | 4 | `rhi.opengl` |
| GLFW 窗口 | 3 | `rhi.glfw` |
| SDL2 窗口 | 3 | `rhi.sdl2` |
| 调试层 | 4 | `rhi.debug` |
| 窗口管理 | 5 | `rhi.window` |
| 渲染测试 | 3 | `rhi.render_test` |
| 场景图系统 | 5 | `rhi.scene_graph` |
| 资源管理 | 6 | `rhi.asset` |
| 后处理系统 | 14 | `rhi.postprocess` |
| 核心功能 | 35 | `rhi.core` |
| DirectX 12 后端 | 8 | `rhi.directx12` |
| **总计** | **90+** | |

---

## 三、API 使用方法

### 3.1 快速开始 - 上下文创建

```cpp
#include "rhi/rhi.h"
#include "rhi/window/rhi_context_manager.h"

// 无窗口模式（用于离屏渲染/单元测试）
::rhi::context_create_desc desc;
desc.mode = ::rhi::context_creation_mode::headless;
desc.width = 512;
desc.height = 512;

::rhi::rhi_context_manager ctx;
if (!ctx.initialize(desc)) {
    // 处理初始化失败
}

// 可见窗口模式
::rhi::context_create_desc win_desc;
win_desc.mode = ::rhi::context_creation_mode::visible;
win_desc.width = 800;
win_desc.height = 600;
win_desc.title = "My RHI App";

::rhi::rhi_context_manager win_ctx;
win_ctx.initialize(win_desc);

// 清理
ctx.shutdown();
```

### 3.2 黑盒事件处理

```cpp
ctx.set_event_callback([](const ::rhi::rhi_internal_event& ev) {
    switch (ev.type) {
        case ::rhi::rhi_internal_event_type::window_close:
            break;
        case ::rhi::rhi_internal_event_type::key_down:
            if (ev.key_code == GLFW_KEY_ESCAPE) {
                // 处理 ESC 键
            }
            break;
        case ::rhi::rhi_internal_event_type::mouse_move:
            // ev.mouse_x, ev.mouse_y
            break;
        case ::rhi::rhi_internal_event_type::framebuffer_resize:
            glViewport(0, 0, ev.width, ev.height);
            break;
        default:
            break;
    }
});

while (!ctx.should_close()) {
    ctx.poll_events();
    // ... 渲染逻辑 ...
    ctx.swap_buffers();
}
```

### 3.3 材质系统

```cpp
#include "rhi/material/material.h"

// 创建 PBR 材质
auto mat = std::make_shared<::rhi::pbr_material>("my_material");
mat->set_base_color(glm::vec4(0.8f, 0.2f, 0.1f, 1.0f));
mat->set_metallic(0.9f);
mat->set_roughness(0.3f);

// 使用预设材质
auto gold = ::rhi::pbr_material::create_metal();

// 注册到材质库
auto& lib = ::rhi::material_library::instance();
lib.register_material(gold, "Gold", "metals");

// 创建材质实例（覆盖参数）
auto instance = lib.create_instance("Gold");
instance->set_param_override<float>("roughness", 0.5f);
instance->set_texture_override("base_color", "rusty_gold.png");
```

### 3.4 多线程命令录制

```cpp
#include "rhi/command_queue.h"

::rhi::threaded_renderer renderer;
renderer.begin_frame_work(4);  // 4 个工作线程

// 各线程提交绘制命令
for (int i = 0; i < 4; i++) {
    auto* recorder = renderer.get_recorder(i);
    recorder->begin();
    recorder->record_draw(0, 3);
    recorder->record_draw_indexed(0, 6, 0);
    recorder->end();
}

// 主线程执行所有命令
renderer.execute_all();
```

### 3.5 着色器加载器

```cpp
auto dev = std::shared_ptr<::rhi::device>(std::move(
    ::rhi::context_factory::create(::rhi::backend_type::opengl)));

::rhi::shader_loader_config config;
config.shader_directory = "res/shader";
config.enable_hot_reload = true;
config.enable_async_load = true;
config.max_cache_size = 100;

auto& loader = ::rhi::shader_loader::get_instance();
loader.initialize(config, dev);

auto shader = loader.load_shader_sync("tone_mapping");

loader.load_shader_async("bloom", [](bool success, const std::string& name) {
    if (success) {
        print(MES::_inf, "着色器加载成功: " + name);
    }
});

auto stats = loader.get_statistics();
loader.shutdown();
```

### 3.6 后处理系统

```cpp
auto chain = ::rhi::postprocess::create_default_chain(1920, 1080);

GLuint scene_texture = /* 场景渲染结果 */;
chain->process(scene_texture, 0);

auto* tm = dynamic_cast<::rhi::postprocess::tone_mapping_effect*>(
    chain->get_effect("tone_mapping"));
if (tm) {
    tm->set_param("exposure", 1.5f);
    tm->set_mode(::rhi::postprocess::tone_map_mode::aces);
}

chain->shutdown();
```

### 3.7 计算着色器

```cpp
#include "rhi/compute_shader.h"

::rhi::compute_shader_dispatcher dispatcher;
dispatcher.initialize(device_ptr);

dispatcher.set_shader("add_shader.glsl");
dispatcher.dispatch_global(1024, 1, 1);
```

### 3.8 多GPU交火

```cpp
#include "rhi/multi_gpu.h"

#ifdef _WIN32
// DirectX 12 多GPU初始化
::rhi::directx12::initialize_dx12_multi_gpu();
#else
// OpenGL 多GPU模拟
::rhi::opengl::initialize_gl_multi_gpu();
#endif

auto& manager = ::rhi::multi_gpu_manager::instance();

// 获取适配器信息
for (uint32_t i = 0; i < manager.get_adapter_count(); ++i) {
    const auto* info = manager.get_adapter_info(i);
    std::cout << "GPU " << i << ": " << info->name << std::endl;
    std::cout << "  VRAM: " << info->dedicated_video_memory / (1024*1024) << " MB" << std::endl;
}

// 配置多GPU模式
::rhi::multi_gpu_config config;
config.mode = ::rhi::multi_gpu_mode::load_balancing;
config.enable_load_balancing = true;
manager.set_config(config);

// 使用增强版计算着色器
::rhi::compute_shader_advanced compute;
compute.initialize(device, 0);  // GPU索引0
compute.set_shader(source, "main");

// 多GPU调度
std::vector<::rhi::gpu_work_item> work_items;
work_items.push_back({256, 1, 1, 0, ::rhi::gpu_priority::high});
work_items.push_back({256, 1, 1, 1, ::rhi::gpu_priority::medium});
compute.dispatch_multi_gpu(work_items);
```

---

## 四、文件结构

```
mylib_h/rhi/
├── rhi.h                      # 主聚合头文件
├── types.h                    # 类型系统（50+ 枚举、30+ 结构体）
├── context.h                  # 抽象上下文接口
├── device.h                   # 抽象设备接口（13 个纯虚创建方法）
├── resources.h                # 抽象资源接口（14 个资源类）
├── command_queue.h            # 命令队列与多线程录制
├── compute_shader.h           # 计算着色器调度器
├── multi_gpu.h                # 多GPU交火接口（GPU枚举/负载均衡）
├── error_recovery.h           # 错误恢复管理器
├── backend_registry.h         # 后端注册器
├── shader_loader.h            # 着色器加载器（异步/热重载/LRU缓存）
├── shader_validator.h         # 窗口着色器源码验证器
├── event_test.h               # 事件系统交互测试
│
├── opengl/                    # OpenGL 4.6 后端
│   ├── glew_init.h            # GLEW 初始化
│   ├── gl_utils.h             # 工具函数（格式转换/错误检查/调试输出）
│   ├── gl_context.h           # OpenGL 上下文实现
│   ├── gl_device.h            # 设备实现（缓冲/纹理/采样器/着色器）
│   ├── gl_shader.h            # 着色器编译器
│   ├── gl_pipeline.h          # 管线状态管理（35+ 状态查询函数）
│   ├── gl_resources.h         # 资源实现（8 个 GL 资源类）
│   ├── gl_command.h           # 命令执行器
│   ├── gl_multi_gpu.h         # 多GPU模拟层（计算着色器增强）
│   └── opengl_backend.h       # 后端注册
│
├── window/                    # 窗口系统抽象
│   ├── window.h               # 窗口基类（1576 行，完整输入系统）
│   ├── rhi_utils.h            # 工具函数（设备信息/调试/性能查询）
│   ├── rhi_context_manager.h  # 独立上下文管理器（黑盒事件处理）
│   ├── event.h                # 事件类层次（31 种事件类型）
│   ├── event_handler.h        # 事件处理器适配器
│   ├── event_manager.h        # 全局事件管理器（单例）
│   └── input.h                # 键盘/鼠标输入工具
│
├── glfw/                      # GLFW 窗口后端
│   ├── window.h               # GLFW 窗口实现（7 个回调注册）
│   ├── event.h                # GLFW 事件分发器
│   └── init.h                 # GLFW RAII 初始化（引用计数）
│
├── sdl2/                      # SDL2 窗口后端
│   ├── window.h               # SDL2 窗口实现（OpenGL/Renderer 双模式）
│   ├── event.h                # SDL2 事件分发器（13 种事件映射）
│   └── init.h                 # SDL2/SDL_image RAII 初始化
│
├── webui/                     # Web 渲染后端
│   ├── init.h                 # WebUI 管理器（227 行）
│   ├── http_server.h          # HTTP 服务器（361 行）
│   ├── websocket_server.h     # WebSocket 服务器（595 行，含 SHA-1/Base64）
│   ├── web_rhi_bridge.h       # RHI→WebGL 命令桥接（30+ 种命令转换）
│   ├── webui_context.h        # WebUI 上下文与设备
│   ├── webui_resources.h      # 14 个 WebUI 资源类
│   └── README.md              # WebUI 模块文档
│
├── directx12/                 # DirectX 12 后端
│   ├── dx12_context.h         # DirectX 12 上下文（DXGI 工厂/设备枚举）
│   ├── dx12_device.h          # 设备实现（D3D12 设备/命令队列/描述符堆）
│   ├── dx12_command.h         # 命令缓冲（命令列表/分配器/队列执行）
│   ├── dx12_pipeline.h        # 管线状态（根签名/PSO 创建）
│   ├── dx12_resources.h       # 资源管理（缓冲区/纹理/上传堆）
│   ├── dx12_shader.h          # 着色器编译（HLSL 编译/反射）
│   ├── dx12_backend.h         # 后端注册
│   ├── dx12_utils.h           # 工具函数（HRESULT 检查/调试输出）
│   └── dx12_multi_gpu.h       # 多GPU支持（适配器枚举/跨GPU共享）
│
├── scene/                     # 场景图系统
│   ├── scene.h                # 场景管理器（灯光/网格/视锥体剔除）
│   ├── scene_node.h           # 场景节点基类（11 种节点类型）
│   ├── transform_node.h       # 变换节点（矩阵分解/look_at）
│   ├── camera_node.h          # 相机节点（透视/正交/视锥体）
│   ├── light_node.h           # 光源节点（4 种光源/4 种阴影类型）
│   └── mesh_node.h            # 网格节点（包围球+AABB两级剔除）
│
├── asset/                     # 资源管理
│   ├── asset_manager.h        # 统一资源管理器（缓存/异步/扫描）
│   ├── gltf_loader.h          # glTF 2.0/GLB 加载器
│   ├── mesh_data.h            # 网格数据（7 种基础几何体生成）
│   ├── material_data.h        # PBR 材质数据（JSON 序列化）
│   └── rhi_asset_tests.h      # 资源管理测试（7 个测试用例）
│
├── postprocess/               # 后处理系统
│   ├── postprocess.h          # 聚合头文件 + create_default_chain()
│   ├── post_effect.h          # 效果基类（参数系统/质量级别）
│   ├── effect_chain.h         # 效果链管理器（ping-pong 缓冲）
│   ├── render_target.h        # 渲染目标管理（FBO + 池化复用）
│   ├── fullscreen_quad.h      # 全屏四边形（默认着色器）
│   ├── tone_mapping.h         # 色调映射（5 种模式，内嵌 GLSL）
│   ├── bloom.h                # 泛光效果（三阶段管线）
│   └── color_correction.h     # 色彩校正（亮度/对比度/饱和度/伽马）
│
├── material/                  # 材质系统
│   ├── material.h             # 聚合头文件 + 工厂函数
│   ├── material_base.h        # 材质基类（参数系统/纹理管理/序列化）
│   ├── pbr_material.h         # PBR 材质（7 个工厂方法/14 项默认参数）
│   ├── material_instance.h    # 材质实例（三级覆盖优先级链）
│   └── material_library.h     # 材质库单例（14 种预设/引用计数/线程安全）
│
├── debug/                     # 调试工具集
│   ├── debug_layer.h          # 调试层主类
│   ├── debug_device.h         # 调试设备包装器（RAII 标记）
│   ├── debug_macros.h         # 调试宏（ASSERT/LOG/PROFILE/GL_CHECK）
│   ├── debug_resource.h       # 资源追踪器（泄漏检测/历史/导出）
│   ├── profiler.h             # 性能分析器（CPU 计时/UI 渲染）
│   ├── gpu_timer.h            # GPU 计时器（OpenGL Timer Query）
│   ├── frame_history.h        # 帧历史记录（FPS/帧时间统计）
│   ├── statistics.h           # 统计仪表板（GPU/CPU 通用收集器）
│   ├── resource_viewer.h      # 资源查看器（内存统计/格式分析）
│   ├── buffer_inspector.h     # 缓冲区检查器（十六进制查看/导出）
│   └── texture_preview.h      # 纹理预览器（格式转换/元数据）
│
├── RHI 开发方向.md            # 开发方向与路线图文档
├── RHI行业对比分析报告.md      # 行业对比分析详细报告
└── readme.md                  # 本文件
```

---

## 五、构建配置

### mylib_h（Header-only）

```cmake
add_library(mylib_h INTERFACE)
target_include_directories(mylib_h INTERFACE ${PROJECT_SOURCE_DIR}/mylib_h)
```

### mylib（标准构建）

```cmake
add_executable(mylib ${SOURCES})
target_link_libraries(mylib PRIVATE mylib_h ...)
```

新增源文件后需同步更新：
- `CMakeLists.txt` → `set(SOURCES ...)`
- `mylib/mylib.vcxproj` → `<ClCompile Include="..." />`

---

## 六、未来功能规划

### 短期（1-2 周）

- [ ] OpenGL 管线创建实现（`create_graphics_pipeline`）
- [ ] OpenGL 帧缓冲/渲染通道实现（`create_framebuffer`/`create_render_pass`）
- [ ] OpenGL 同步原语实现（`create_fence`/`create_semaphore`）
- [ ] glTF 动画支持（骨骼动画/变形动画）
- [ ] 高级后处理效果（SSAO、景深、运动模糊）

### 中期（2-4 周）

- [ ] DirectX 12 后端完善（交换链/渲染通道/描述符管理）
- [ ] 光照与阴影系统（Shadow Mapping、CSM、IBL）
- [ ] 多窗口资源共享
- [ ] 场景序列化（JSON 保存/加载场景）
- [ ] 着色器反射（Uniform 自动发现与缓存）

### 长期

- [ ] Vulkan 后端实现
- [ ] Metal 后端实现（macOS）
- [ ] 光线追踪（RTPSO）集成
- [ ] Bindless Resources 支持

---

## 七、代码规范

- **Header-only**：所有实现代码在 .h 文件中
- **中文注释**：关键逻辑、复杂算法必须中文注释
- **蛇形命名**：snake_case 贯穿所有标识符
- **成员变量**：尾下划线 `_` 结尾
- **RAII**：资源管理使用智能指针
- **#pragma once**：头文件守卫

---

## 八、依赖库

| 库 | 用途 | 安装方式 |
|----|------|----------|
| GLFW 3.x | 窗口创建/事件处理 | `vcpkg install glfw3:x64-windows` |
| GLEW | OpenGL 扩展加载 | `vcpkg install glew:x64-windows` |
| GLM | 数学运算 | header-only（内嵌） |
| nlohmann_json | glTF JSON 解析 | `vcpkg install nlohmann-json:x64-windows` |
| stb_image | 纹理加载 | header-only（内嵌） |
| DirectX 12 | Windows 图形 API | Windows SDK（自带） |
| DXGI | 显示驱动接口 | Windows SDK（自带） |

---

**负责人：** RHI 开发团队
**审核日期：** 2026-05-11

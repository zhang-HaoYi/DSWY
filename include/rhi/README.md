# RHI 渲染硬件接口模块

## 模块概述

RHI（Render Hardware Interface）模块是 DSWY 的渲染抽象层，提供跨平台的图形渲染接口。通过统一的抽象接口，应用程序可以在不修改渲染代码的情况下切换不同的图形后端（OpenGL、DirectX 12 等），实现"一次编写，多处运行"的渲染代码。

### 核心特性

- **后端抽象**：统一的渲染接口，支持 OpenGL 4.6 和 DirectX 12 后端
- **资源管理**：缓冲区、纹理、采样器等 GPU 资源的跨平台管理
- **管线状态**：图形管线和计算管线的统一配置
- **材质系统**：完整的 PBR 材质工作流支持
- **场景管理**：树形场景图、相机、光源系统
- **后处理效果**：色调映射、泛光、色彩校正等效果链
- **多 GPU 支持**：GPU 枚举与自动选择
- **调试工具**：性能分析、资源检查、统计信息

### 版本信息

- 版本：1.2.1
- C++ 标准：C++20
- 最后更新：2026-08-21

---

## 子模块导航

| 子模块 | 说明 | 文档链接 |
|--------|------|----------|
| **directx12** | DirectX 12 后端实现，Windows 平台高性能渲染 | [directx12 模块](./directx12/README.md) |
| **opengl** | OpenGL 4.6 后端实现，跨平台渲染支持 | [opengl 模块](./opengl/README.md) |
| **material** | PBR 材质系统，支持材质实例化和材质库管理 | [material 模块](./material/README.md) |
| **scene** | 场景图管理，相机/光源/网格节点系统 | [scene 模块](./scene/README.md) |
| **postprocess** | 后处理效果链，色调映射/泛光/色彩校正 | [postprocess 模块](./postprocess/README.md) |
| **asset** | 资源管理，GLTF 模型加载、材质/网格数据 | 无独立文档 |
| **debug** | 调试工具，性能分析、资源检查、统计信息 | 无独立文档 |
| **glfw** | GLFW 窗口集成 | 无独立文档 |
| **sdl2** | SDL2 窗口集成 | 无独立文档 |
| **webui** | Web UI 集成，HTTP/WebSocket 服务器，浏览器端渲染 | [webui 模块](./webui/README.md) |
| **window** | 窗口管理，事件系统、输入处理 | 无独立文档 |

---

## 文件结构

```
rhi/
├── directx12/              # DirectX 12 后端
│   ├── dx12_shader_reflection.h  # 着色器反射独立封装（对齐 gl_shader_reflector）
│   └── dx12_vram_monitor.h       # 显存监视器（DXGI，对齐 gl_vram_monitor）
├── opengl/                 # OpenGL 后端
├── material/               # 材质系统
├── scene/                  # 场景图
├── postprocess/            # 后处理效果
├── asset/                  # 资源管理
├── debug/                  # 调试工具
├── glfw/                   # GLFW 窗口
├── sdl2/                   # SDL2 窗口
├── webui/                  # Web UI
├── window/                 # 窗口管理
├── utils/                  # 工具函数
│   └── utf8.h              # UTF-8 编解码工具
├── rhi.h                   # 主接口（聚合头文件 + 架构注释 + 已知限制）
├── types.h                 # 类型定义
├── context.h               # 上下文抽象
├── device.h                # 设备抽象
├── resources.h             # 资源抽象
├── backend_registry.h      # 后端注册中心（instance() 首用防御 ensure_backends_registered）
├── force_register_all.h    # 后端显式注册唯一公开入口 force_register_all()
├── command_queue.h         # 命令队列
├── compute_shader.h        # 计算着色器
├── descriptor_set.h        # 描述符集
├── error_recovery.h        # 错误恢复
├── multi_gpu.h             # 多 GPU 支持
├── shader_loader.h         # 着色器加载
├── shader_reflection.h     # 着色器反射
├── shader_validator.h      # 着色器验证
└── shader_variant.h        # 着色器变体
```

---

## 快速开始

### 1. 初始化 RHI 并选择后端

```cpp
#include <rhi/rhi.h>

int main() {
    // 方式一：通过工厂方法创建指定后端
    auto ctx = rhi::create_context(rhi::backend_type::opengl);
    if (!ctx->initialize()) {
        std::cerr << "RHI 初始化失败" << std::endl;
        return -1;
    }

    // 获取设备接口
    auto device = ctx->get_device();

    // 方式二：使用特定后端的便捷函数
#ifdef _WIN32
    auto dx12_ctx = rhi::create_context(rhi::backend_type::directx12);
    dx12_ctx->initialize();
#endif

    return 0;
}
```

### 2. 创建缓冲区和纹理

```cpp
// 创建顶点缓冲区
auto vertex_buffer = device->create_buffer(
    sizeof(Vertex) * vertex_count,
    rhi::buffer_type::vertex,
    rhi::buffer_usage::vertex_buffer,
    rhi::memory_property::host_visible
);

// 上传数据
void* mapped = vertex_buffer->map();
std::memcpy(mapped, vertices.data(), sizeof(Vertex) * vertex_count);
vertex_buffer->unmap();

// 创建 2D 纹理
auto texture = device->create_texture(
    rhi::texture_type::texture_2d,
    rhi::texture_format::r8g8b8a8_unorm,
    rhi::extents3d{1024, 1024, 1},
    1,  // mip_levels
    1,  // array_layers
    rhi::texture_usage::sampled | rhi::texture_usage::color_attachment
);
```

### 3. 创建着色器和管线

```cpp
const char* shader_source = R"(
#version 450 core

#pragma vertex
layout(location = 0) in vec3 a_position;
out vec3 v_position;

void main() {
    gl_Position = vec4(a_position, 1.0);
    v_position = a_position;
}

#pragma fragment
in vec3 v_position;
out vec4 frag_color;

void main() {
    frag_color = vec4(v_position * 0.5 + 0.5, 1.0);
}
)";

auto shader = device->create_shader(shader_source, "main");

rhi::graphics_pipeline_create_info pipeline_info;
pipeline_info.name = "BasicPipeline";
pipeline_info.rasterization.cull_mode_ = rhi::cull_mode::back;
pipeline_info.depth_stencil.depth_test_enable = true;

auto layout = device->create_pipeline_layout();
auto render_pass = device->create_render_pass({});

auto pipeline = device->create_graphics_pipeline(
    pipeline_info,
    shader.get(),
    shader.get(),
    layout,
    render_pass
);
```

### 4. 渲染循环

```cpp
auto cmd_pool = device->create_command_pool();
auto cmd_buffer = cmd_pool->create_command_buffer();

cmd_buffer->begin();
cmd_buffer->set_viewport(0, 0, width, height);
cmd_buffer->clear_color(0.1f, 0.2f, 0.3f, 1.0f);
cmd_buffer->draw(3, 1);
cmd_buffer->end();

// 提交命令（具体方式取决于后端）
```

### 5. 使用后处理效果

```cpp
#include <rhi/postprocess/postprocess.h>

using namespace rhi::postprocess;

// 创建默认效果链
auto chain = create_default_chain(1920, 1080);

// 在渲染循环中应用
void render_frame(GLuint scene_texture) {
    chain->process(scene_texture, 0);
}
```

### 6. 使用材质系统

```cpp
#include <rhi/material/material.h>

using namespace rhi::material;

// 创建 PBR 材质
auto mat = pbr_material::create_metal(glm::vec3(0.95f), 0.3f);
mat->set_texture_path(texture_slot::base_color, "textures/metal.png");

// 使用材质库
auto& library = material_library::instance();
library.load_preset_materials();
library.register_material(mat, "custom", "自定义金属材质");
```

### 7. 场景管理

```cpp
#include <rhi/scene/scene.h>
#include <rhi/scene/camera_node.h>
#include <rhi/scene/light_node.h>

using namespace rhi::scene;

auto my_scene = std::make_shared<scene>("main_scene");

// 创建相机
auto camera = camera_node::create("main_camera");
camera->set_position(0.0f, 5.0f, 10.0f);
camera->look_at_target(glm::vec3(0.0f));
my_scene->add_node(camera);
my_scene->set_active_camera(camera);

// 创建平行光
auto sun = directional_light_node::create("sun");
sun->set_color(glm::vec3(1.0f));
sun->set_intensity(1.5f);
my_scene->add_node(sun);

// 更新场景
my_scene->update();
```

---

## 导出宏与变量命名

- 公共导出符号统一使用 DSWY_API（定义在 include/config.hpp，MYLIB_API 为兼容别名）。非 inline 的公开函数/类（shader_loader、WebRHIBridge、http_server、webui_context/webui_device、rhi::hook 的 capture_present_frame/install_default_hook/capture_frame_dx12/capture_frame_gl/make_dx12_hook/make_gl_hook、fence 等待统计接口、opengl/directx12/vulkan 的 register_backend 与 force_register、vk detail::create_vk_context_instance、event_manager 全局引用 g_event_manager 等）均标注 DSWY_API；header-only inline 模板按需处理。
- CMake 与 C++ 变量以 DSWY_* 为规范主名；旧名 MYLIB_* / RHI_* 只在变量别名向后兼容区集中映射（include/debug/debug_config.hpp 与各 CMakeLists 别名区）。
- 后端源码目录已收敛：src/rhi/dx12、src/rhi/opengl、src/rhi/vulkan（不再保留 src/rhi_dx12 等平行目录）。
- 调试/性能开关统合登记于 include/debug/debug_config.hpp，CMake 侧同步 cmake/DSWYDebugConfig.cmake；完整映射表见 docs/开发手册/rhi/debug/README.md。
- 测试聚合目标为 test_rhi，输出 build/tests/<Release|Debug>/rhi（hook 子分支输出 rhi/hook）；跨后端一致性测试以 test_rhi_backend_consistency 的 --backend 字段选择后端（directx12/opengl/vulkan），并断言本构建全部预期已构建后端都在运行时注册表中且真实初始化跑通，不使用 SKIP 掩盖。

---

## 后端注册机制

RHI 使用注册中心模式管理渲染后端，注册已收敛为**显式注册 + 首用防御兜底**（不再依赖静态自动注册对象的构造时机——静态实例曾被链接器剥离产生注册空洞，已根治）：

```cpp
#include <rhi/rhi.h>
#include <rhi/force_register_all.h>

// 方式一（推荐）：显式注册全部已构建后端——唯一公开入口，幂等可重复调用
int count = rhi::force_register_all();  // 内部显式调用各后端 register_backend() 纯函数

// 方式二：不调用也能用——backend_registry::instance() 首次使用时会经
// ensure_backends_registered() 防御性补齐本构建包含的全部后端（兜底口径）

// 查询已注册的后端
auto registered = rhi::backend_registry::instance().get_registered_types();

// 检查特定后端是否可用
bool has_opengl = rhi::backend_registry::instance().is_backend_registered(
    rhi::backend_type::opengl
);

// 创建上下文（等价 rhi::create_context）：链了已构建后端即注册可用
auto ctx = rhi::context_factory::create(rhi::backend_type::opengl);
```

要点：

- **后端注册纯函数**：`rhi::opengl::register_backend()` / `rhi::directx12::register_backend()`，实现分别位于 `src/rhi/opengl/gl_backend_register.cpp`、`src/rhi/dx12/dx12_backend_register.cpp`；`force_register_all()`（`include/rhi/force_register_all.h`）显式调用它们，**不依赖静态对象构造时机、不依赖 WHOLE_ARCHIVE**（符号引用本身把注册 TU 拉进最终链接）。
- **幂等**：`register_backend` 为 emplace——重复注册不重复插入、不告警刷屏，显式入口与防御路径可任意次序混用。
- **全局存在性宏**：`DSWY_RHI_HAS_OPENGL` / `DSWY_RHI_HAS_DX12` 由顶层 CMakeLists.txt 在 `add_subdirectory(src)` 前按「本构建是否包含该后端」全局定义（OpenGL+GLEW 找到 / WIN32），与后端目标存在条件一致；宏保证全部 TU 定义一致（无 ODR 分裂）。
- **符号面补链口径**：触达 `backend_registry::instance()` / `context_factory::create` 的 TU 会引用本构建全部已构建后端的 register_backend 符号 ⇒ 该 exe 须链接全部已构建后端（补链示例见 `tests/rhi/CMakeLists.txt` 注释段）。
- **未注册类型**：请求未构建/未注册的后端（如 metal / webui 等未接入注册面的类型）时 `create()` 抛出明确的 `rhi_error("未注册的渲染后端类型...")`，不静默返回空；当前本构建可注册后端为 directx12 / opengl / vulkan。
- **兼容**：`opengl::force_register()` / `directx12::force_register()` 保留为 `register_backend()` 的等价转发（旧调用方不受影响）；`backend_auto_register` 类保留但已标 `@deprecated`，勿在新代码使用。

---

## 支持的后端类型

| 后端 | 枚举值 | 平台 | 状态 |
|------|--------|------|------|
| OpenGL 4.6 | `backend_type::opengl` | 跨平台 | 完整支持（含显存缓冲池） |
| DirectX 12 | `backend_type::directx12` | Windows | 完整支持（含显存缓冲池） |
| Vulkan | `backend_type::vulkan` | 跨平台 | 部分支持：context/device/buffer pool 可用；command/pipeline/descriptor/swapchain 创建为规范空桩（返回空句柄） |
| Metal | `backend_type::metal` | macOS/iOS | 规划中（未注册） |
| WebUI | `backend_type::webui` | 浏览器侧桥接 | 仅为保留枚举，未接入统一注册面：遗留 webui_context 头与当前 network API 不同步，不参与一致性测试 |

---

## 依赖关系

### 外部依赖

| 库 | 用途 |
|----|------|
| **GLM** | 数学库（向量、矩阵、四元数） |
| **GLEW** | OpenGL 扩展加载（OpenGL 后端） |
| **GLFW** | 窗口和输入管理（可选） |
| **SDL2** | 窗口和输入管理（可选） |

### 内部模块依赖

```
rhi.h（主入口）
├── types.h（类型定义）
├── context.h（上下文抽象）
│   └── device.h（设备抽象）
│       ├── resources.h（资源抽象）
│       ├── descriptor_set.h（描述符集）
│       └── shader_loader.h（着色器加载）
├── backend_registry.h（后端注册）
├── directx12/（DirectX 12 实现）
│   └── 实现 context/device 虚接口
├── opengl/（OpenGL 实现）
│   └── 实现 context/device 虚接口
├── material/（材质系统）
│   └── 依赖 resources.h, asset/material_data.h
├── scene/（场景图）
│   └── 依赖 asset/mesh_data.h, asset/material_data.h
├── postprocess/（后处理）
│   └── 依赖 opengl/ 模块
└── asset/（资源管理）
    └── 依赖 resources.h
```

### 平台特定依赖

**Windows 平台（DirectX 12）：**
```cpp
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
```

---

## 核心类型定义

### 后端类型

```cpp
enum class backend_type {
    none,
    opengl,
    vulkan,
    directx12,
    metal,
    webui
};
```

### 资源类型

```cpp
enum class buffer_type { vertex, index, uniform, storage, staging };
enum class texture_type { texture_2d, texture_3d, texture_cube };
enum class texture_format { r8g8b8a8_unorm, d32_float, ... };
```

### 管线状态

```cpp
struct graphics_pipeline_create_info {
    std::string name;
    vertex_input_state vertex_input;
    rasterization_state rasterization;
    depth_stencil_state depth_stencil;
    color_blend_state color_blend;
    // ...
};
```

---

## 错误处理

RHI 使用 `rhi_error` 异常类报告错误：

```cpp
try {
    auto ctx = rhi::create_context(rhi::backend_type::opengl);
    ctx->initialize();
} catch (const rhi::rhi_error& e) {
    std::cerr << "RHI 错误: " << e.what() << std::endl;
}
```

---

## 已知限制

- **字体格式**：不支持 `.ttc` 字体集合（stb_truetype 限制）、WOFF/WOFF2 格式
- **UI 渲染器**：Phase 4 完成前，着色器和绘制命令仍直接使用 OpenGL API
- **窗口管理**：`rhi_context_manager` 仅支持 GLFW 窗口框架
- **HiDPI**：`get_scale_factor()` 始终返回 1.0，不支持高 DPI 缩放
- **纹理格式**：`rhi::texture_format` 枚举值与 UI 的 `texture_format` 命名不同（如 `r8g8b8a8_unorm` vs `rgba8`）
- **事件系统**：`remove_listener_by_type()` 使用 `target_type()` 可能不可靠，已注释说明限制

---

## 头文件依赖清理

RHI 模块持续推进头文件依赖瘦身，减少编译时间与模块耦合：

- **`shader_loader.h` Pimpl 化** — 私有实现（STL 容器、线程、文件系统、LRU 缓存、监视线程）已迁入 `src/rhi/shader_loader.cpp`，头文件仅保留公有接口
- **后续计划**：对 `asset_manager`、`command_queue`、`directx12/` 与 `opengl/` 后端核心类逐步实施 Pimpl 或前置声明，进一步降低后端头文件蛛网耦合

## 相关文档

- [DirectX 12 后端](./directx12/README.md)
- [OpenGL 后端](./opengl/README.md)
- [材质系统](./material/README.md)
- [场景管理](./scene/README.md)
- [后处理效果](./postprocess/README.md)

---

## 更新日志

### 未发布 (2026-10-10) — 后端注册机制显式化

- **唯一显式注册入口**：`force_register_all()`（`force_register_all.h`，签名不变）实现改为显式调用 `opengl::register_backend()` / `directx12::register_backend()` 纯函数（`src/rhi/opengl/gl_backend_register.cpp` / `src/rhi/dx12/dx12_backend_register.cpp`），不再依赖静态自动注册对象的构造时机（静态实例曾被链接器剥离——已知事故根治）；静态自动注册实例全部移除，`force_register()` 保留兼容转发，`backend_auto_register` 标 `@deprecated`
- **防御性兜底**：`backend_registry::instance()` 首用调用新增 `ensure_backends_registered()` 补齐本构建全部已含后端（atomic 快路径 + thread_local 重入放行 + mutex 串行 + RAII 异常复位）；`register_backend` 改 emplace 幂等
- **全局存在性宏**：顶层 CMakeLists.txt 定义 `DSWY_RHI_HAS_OPENGL` / `DSWY_RHI_HAS_DX12`（与后端目标存在条件一致，全部 TU 定义一致、无 ODR 分裂）；拓扑保持「声明在头、实现随库、最终 exe 解析」，dswy_rhi 不新增对后端库的链接依赖
- **符号面补链口径**：触达 `instance()` / `context_factory::create` 的 exe 须链接本构建全部已构建后端（已补链 tests/rhi、tests/cv stereo demo）；兜底验证测试 `tests/rhi/test_rhi_register_fallback.cpp`（普通链接无 WHOLE_ARCHIVE、不调 force_register_all 即 create 成功）
- **验收**：tests/rhi 19 目标构建过、CTest 16/17（唯一失败为存量 GLSL→HLSL X3000，范围外）；质量门两轮 PASS

### v1.3.0 (2026-08-22) — DX12 基础组件补齐 + 异构交火

- **`dx12_shader_reflection.h`（新增）**：独立着色器反射封装，对齐 `gl_shader_reflector`，用 D3DReflect + ID3D11ShaderReflection 反射 HLSL 字节码，产出统一 `shader_reflection_data`（cbuffer/Texture/RW*/签名/push_constant_size）；`dx12_shader` 接入 `get_reflection()`/`get_compute_reflection()`；新增 `shader_reflection` 测试用例
- **`dx12_vram_monitor.h`（新增）**：DXGI QueryVideoMemoryInfo 显存监视，对齐 `gl_vram_monitor` 接口
- **`dx12_command_pool` 多分配器改造**：命令池改为 `ID3D12CommandAllocator` 池化复用，每个 command_buffer 独占 allocator（消除多帧并行录制的 Reset 冲突），析构归还池内复用；新增 `preallocate()`/`free_allocator_count()`
- **DX12 异构交火增强**：`dx12_explicit_multi_gpu` 新增按「厂商+设备ID」分组检测、每设备 node mask/command_queue/共享 fence、跨设备共享资源与 fence 创建/打开、跨设备 wait/signal、按显存占比负载分配；GL 端维持单显卡占位
- **测试**：`test_rhi_dx12` 反射用例通过（既有 GLSL→HLSL 翻译器缺陷 2 例仍失败，已记录）；`test_dx12_buffer_pool` 4/4 通过

### v1.2.1 (2026-08-21) — DX12 显存缓冲池落地

- **`dx12_buffer_pool` 真实实现**（`directx12/dx12_staging_buffer.h`）：用 DX12 原生机制实现统一 `rhi::buffer_pool` 接口——**2 幂分桶**（同桶复用，消除精确尺寸分组的唯一尺寸桶）、pending 延迟退役（提交序号门控，GPU 完成确认由调用方 dispatcher 联动保证）、**LRU 驻留上限**（每桶 64MB 预算物理驱逐 + 空闲总数上限 2048 全局 LRU 补驱逐）、**OOM 跨桶紧急救援**（新建失败按全局 LRU 从全部桶驱逐至累计释放 ≥ 请求桶大小后重试）、**拷贝夹取**（copy 范围夹到两侧资源实际宽度，防 `CopyBufferRegion` 越界 DEVICE_REMOVED）、池纪元 generation（描述符缓存假命中防线）、gpu_tensor 自定义删除器自动回池、`stats_summary()` 统计摘要
- **gpu_backend 接入**：`src/ai_network_gpu/gpu_backend.cpp` directx12 分支创建池并 `set_pool_linkage`（与 GL 分支对称）
- **测试**：`tests/rhi/test_dx12_buffer_pool.cpp` 3/3 用例真实 GPU 通过（无窗口初始化，失败回退 WARP/SKIP）
- **已知**：DX12 GLSL→HLSL 自动翻译器不完善（`uniform`/`layout(std430...)` 行报 DXC X3000）——DX12 计算着色器测试直接写 HLSL

### v1.1.0 — RHI 架构优化 Phase 4b (2026-06-05)

**Phase 1 - 稳定性修复：**
- 修复 `shader_loader.h` 数据竞争（`load_shader_sync` 读锁下修改数据）
- 修复 `reload_all_shaders()` 读锁+写锁死锁问题
- 修复 LRU 缓存使用 `unordered_set` 导致的随机淘汰问题，改用 `list`+`unordered_map` 实现真正 LRU
- 修复 `window.h` 缺少虚析构函数导致的 UB
- 修复 `window.h` 成员变量未初始化
- 修复 `rhi_ui_device.h` 纹理/字体计数统计失效

**Phase 2 - API 简化：**
- `command_buffer` 接口：`std::unique_ptr<T>&` → 裸引用 (`texture&`, `buffer&` 等)
- `device` 接口：`create_graphics_pipeline` 等方法的 `unique_ptr` 参数 → 裸指针
- GLFW 解耦：抽取 `context_manager` 抽象接口，GLFW 实现移至 `glfw/` 子目录

**Phase 3 - 冗余清理：**
- 合并 `rhi_ui_texture` 和 `rhi_ui_texture_impl` 为统一纹理类，消除 `dynamic_cast` RTTI 依赖
- 移除死代码（`g_fallback_bitmap_font` 数组、未使用成员变量）
- 消除 `flush_batch()` 中重复的 GL 状态设置
- 字体发现逻辑去重：抽取共享的 `get_system_font_directories()`
- UTF-8 解码函数提取到独立工具头文件 `utils/utf8.h`

**Phase 4 - UI 渲染器 RHI 抽象化：**
- **Phase 4a**：`rhi_ui_renderer` 新增 `initialize(width, height, rhi::device*)` 重载，存储设备引用
- **Phase 4b**：纹理系统 RHI 化
  - `create_texture()` 改为通过 `device->create_texture()` 创建
  - 新增 `rhi_backed_ui_texture` 类包装 `rhi::texture` 对象
  - `get_gl_texture_id()` 通过 `texture->get_native_handle()` 获取
  - 所有 `texture` 子类补全 `upload_data()` / `get_native_handle()` 虚方法
- **Phase 4c/4d**：着色器与绘制命令 RHI 化（待推进）

**Phase 5 - 注释完善：**
- `rhi.h`：添加模块级架构说明和已知限制文档
- `context.h`：添加所有权链文档和使用示例
- `device.h`：所有 create 方法添加完整的 doxygen 注释
- `backend_registry.h`：添加自动注册机制说明和 `clear()` 危险性警告
- `rhi_backend.h`：从零注释到完整文档（注册机制、用途说明）
- `rhi_ui_font_impl.h`：字体加载流程和已知限制文档

**Step 10 - 字形图集 + 公有头 GL 泄漏修复：**
- 新增 `glyph_atlas.h/cpp`：shelf packing 算法，CPU 端像素缓冲 + 脏时上传 GPU
- 新增 `atlas_texture` 包装器：封装图集纹理为 `ui_texture` 接口
- `ui_glyph` 新增 `use_atlas_uv` / `uv_u0/v0/u1/v1` 字段
- `rhi_ui_font_impl` 集成图集：`rasterize_glyph()` 优先打包到图集
- `rhi_ui_renderer::draw_text()` 支持图集 UV 子区域绘制
- 公有头 GL 泄漏修复：`rhi_ui_font_impl.h` / `rhi_ui_texture_impl.h` 移除 `GL/glew.h` 和 `GLuint`
- `rhi_ui_texture_impl` 重构：GL 实现提取到 `.cpp`，头文件仅声明接口
- `rhi_ui_context::present()` 内联 `glFlush()` 移至 `.cpp`

**RHI 文本渲染增强（2026-06-30）：**
- **文本布局**：`text_metrics` 新增 `wrap_text()`（CJK 感知像素级换行）+ `align_x()`（左/中/右对齐）
- **字体回退**：`rhi_ui_font_impl` 新增 `m_fallback_fonts` 链，`get_glyph()` / `measure_text()` miss 时依次尝试备用字体
- **SDF 圆角矩形**：`rhi_ui_renderer` 新增 SDF 着色器（`sdRoundedBox` 距离场），`draw_rounded_rect()` 自动选择 SDF 路径（单 drawcall）或几何降级（9 drawcall）
- **SDF 文本渲染**：`rhi_ui_font_impl::set_sdf_mode()` 启用 SDF 字形纹理模式；`generate_sdf()` 从灰度位图生成有符号距离场（8-邻域距离传播）；SDF 文本着色器使用 `smoothstep` 抗锯齿，支持无损缩放
- **`rhi_ui_context`** 新增 `minimize()` 空实现（修复抽象类实例化）

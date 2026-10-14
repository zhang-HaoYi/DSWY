# OpenGL RHI 模块

## 模块概述

本模块是 RHI（渲染硬件接口）的 OpenGL 后端实现，提供了与平台无关的图形渲染抽象层。通过统一的 RHI 接口，应用程序可以在不修改渲染代码的情况下切换不同的图形后端（OpenGL、DirectX、Vulkan 等）。

### 核心特性

- **OpenGL 4.6 Core Profile**：使用现代 OpenGL 核心
- **完整资源管理**：缓冲区、纹理、采样器的创建与管理
- **图形管线状态**：光栅化、深度模板、混合状态配置
- **计算着色器支持**：GPGPU 计算能力
- **着色器反射**：自动提取着色器资源信息
- **着色器变体系统**：支持宏定义的着色器变体编译

## 文件说明

| 文件 | 功能描述 |
|------|----------|
| [gl_command.h](gl_command.h) | 命令缓冲区和命令池实现，用于录制渲染命令 |
| [gl_context.h](gl_context.h) | OpenGL 上下文管理，支持独立模式和窗口绑定模式。创建失败时经 `glfw_error_callback` 输出完整 GLFW 错误；65542/65550（无可用 OpenGL 驱动）时提示「如为虚拟屏，请切换至物理显示器使用」（远程/虚拟屏会话根因，详见 CONTEXT.md 已修条目） |
| [gl_descriptor_set.h](gl_descriptor_set.h) | 描述符集布局、描述符集和描述符池实现 |
| [gl_device.h](gl_device.h) | 设备抽象，包含帧缓冲区、渲染通道、交换链、同步对象 |
| [gl_multi_gpu.h](gl_multi_gpu.h) | 多 GPU 枚举和选择（OpenGL 模拟模式） |
| [gl_pipeline.h](gl_pipeline.h) | 图形管线和计算管线实现 |
| [gl_resources.h](gl_resources.h) | 缓冲区、纹理、采样器等 GPU 资源 |
| [gl_shader.h](gl_shader.h) | 着色器编译、链接和管理 |
| [gl_shader_reflection.h](gl_shader_reflection.h) | 着色器反射，提取 uniform、SSBO、顶点输入等信息 |
| [gl_shader_variant.h](gl_shader_variant.h) | 着色器变体系统，支持条件编译 |
| [gl_utils.h](gl_utils.h) | RHI 类型到 OpenGL 类型的转换工具 |
| [glew_init.h](glew_init.h) | GLEW 初始化管理（单例模式） |
| [opengl_backend.h](opengl_backend.h) | 后端特性查询 + 头文件场景内联注册入口 `register_opengl_backend()`（权威注册为 `rhi::opengl::register_backend()` 纯函数，实现随 `src/rhi_opengl/gl_backend_register.cpp`；无静态自动注册实例） |

## 快速开始

### 后端注册（显式注册 + 首用防御兜底）

OpenGL 后端**无静态自动注册实例**（静态对象可能被链接器剥离，且与「先调用后可用」语义冲突）。注册路径：

```cpp
#include <rhi/force_register_all.h>

// 推荐：显式注册全部已构建后端（幂等，重复调用不重复插入）
rhi::force_register_all();   // 内部调用 rhi::opengl::register_backend()

// 兜底：即使不调用，backend_registry::instance() 首次使用时也会经
// ensure_backends_registered() 防御性补齐本构建包含的全部后端

// 头文件场景的内联等价入口（register_opengl_backend，直接登记同一注册表）
rhi::opengl::register_opengl_backend();
```

- 权威注册实现：`rhi::opengl::register_backend()`（`src/rhi_opengl/gl_backend_register.cpp`），`force_register()` 保留为等价转发（兼容旧调用方）。
- `MYLIB_RHI_HAS_OPENGL` 为顶层 CMake 定义的全局存在性宏（OpenGL+GLEW 找到时）；触达 `backend_registry::instance()` 的 exe 须链接本构建全部已构建后端（符号面补链口径，见 `tests/rhi/CMakeLists.txt` 注释段）。

### 初始化 OpenGL 设备

```cpp
#include "rhi/opengl/opengl_backend.h"

// 创建 OpenGL 上下文
auto ctx = rhi::create_gl_context();
if (!ctx->initialize()) {
    // 初始化失败处理
    return -1;
}

// 获取设备
auto device = ctx->get_device();
```

### 绑定到现有窗口

```cpp
#include "rhi/opengl/gl_context.h"
#include "rhi/window/rhi_utils.h"

// 创建上下文并绑定到外部窗口
rhi::opengl::gl_context ctx;
rhi::window_attachment attachment;
attachment.window = my_window;  // 实现 window_interface 的窗口对象

if (!ctx.initialize_with_attachment(attachment)) {
    // 绑定失败处理
    return -1;
}
```

### 创建缓冲区

```cpp
// 创建顶点缓冲区
auto vertex_buffer = device->create_buffer(
    sizeof(Vertex) * vertex_count,    // 大小
    rhi::buffer_type::vertex,          // 类型
    rhi::buffer_usage::vertex_buffer,  // 用途
    rhi::memory_property::host_visible // 内存属性
);

// 上传数据
void* mapped = vertex_buffer->map();
std::memcpy(mapped, vertices.data(), sizeof(Vertex) * vertex_count);
vertex_buffer->unmap();
```

### 创建纹理

```cpp
// 创建 2D 纹理
auto texture = device->create_texture(
    rhi::texture_type::texture_2d,
    rhi::texture_format::r8g8b8a8_unorm,
    rhi::extents3d{width, height, 1},
    1,  // mip levels
    1,  // array layers
    rhi::texture_usage::sampled
);

// 上传纹理数据
auto* gl_tex = dynamic_cast<rhi::opengl::gl_texture*>(texture.get());
gl_tex->upload_data(pixel_data);
```

### 创建着色器

```cpp
// GLSL 着色器源码（支持多阶段组合）
const char* shader_source = R"(
#version 450 core

#pragma vertex
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec2 a_texcoord;

uniform mat4 u_mvp;
out vec2 v_texcoord;

void main() {
    gl_Position = u_mvp * vec4(a_position, 1.0);
    v_texcoord = a_texcoord;
}

#pragma fragment
in vec2 v_texcoord;
out vec4 frag_color;

uniform sampler2D u_texture;

void main() {
    frag_color = texture(u_texture, v_texcoord);
}
)";

auto shader = device->create_shader(shader_source, "main");
```

### 创建图形管线

```cpp
// 配置管线创建信息
rhi::graphics_pipeline_create_info pipeline_info;
pipeline_info.name = "MainPipeline";

// 配置顶点输入
pipeline_info.vertex_input.bindings = {
    {0, sizeof(Vertex), rhi::vertex_input_rate::vertex}
};
pipeline_info.vertex_input.attributes = {
    {0, 0, rhi::vertex_format::float32x3, 0},   // position
    {1, 0, rhi::vertex_format::float32x2, 12}   // texcoord
};

// 配置光栅化状态
pipeline_info.rasterization.cull_mode_ = rhi::cull_mode::back;
pipeline_info.rasterization.front_face_ = rhi::front_face::counter_clockwise;

// 配置深度模板状态
pipeline_info.depth_stencil.depth_test_enable = true;
pipeline_info.depth_stencil.depth_write_enable = true;
pipeline_info.depth_stencil.depth_compare_op = rhi::compare_op::less;

// 创建管线布局和渲染通道
auto layout = device->create_pipeline_layout();
auto render_pass = device->create_render_pass({});

// 创建图形管线
auto pipeline = device->create_graphics_pipeline(
    pipeline_info,
    shader.get(),
    shader.get(),  // 同一着色器对象包含顶点和片段着色器
    layout,
    render_pass
);
```

### 渲染循环

```cpp
// 创建命令缓冲区
auto cmd_pool = device->create_command_pool();
auto cmd_buffer = cmd_pool->create_command_buffer();

// 开始录制命令
cmd_buffer->begin();

// 设置视口
cmd_buffer->set_viewport(0, 0, width, height);

// 清除颜色缓冲区
cmd_buffer->clear_color(0.2f, 0.3f, 0.4f, 1.0f);

// 绑定管线和资源
auto* gl_pipeline = dynamic_cast<rhi::opengl::gl_graphics_pipeline*>(pipeline.get());
cmd_buffer->bind_graphics_pipeline(gl_pipeline);

// 绑定顶点缓冲区
auto* gl_vertex_buf = dynamic_cast<rhi::opengl::gl_buffer*>(vertex_buffer.get());
cmd_buffer->bind_vertex_buffer(0, gl_vertex_buf);

// 绑定索引缓冲区
auto* gl_index_buf = dynamic_cast<rhi::opengl::gl_buffer*>(index_buffer.get());
cmd_buffer->bind_index_buffer(gl_index_buf);

// 绘制
cmd_buffer->draw_indexed(index_count);

cmd_buffer->end();

// 呈现
swapchain->present(0);
```

### 计算着色器示例

```cpp
// 计算着色器源码
const char* compute_source = R"(
#version 450 core
layout(local_size_x = 256) in;

layout(std430, binding = 0) buffer InputBuffer {
    float input_data[];
};

layout(std430, binding = 1) buffer OutputBuffer {
    float output_data[];
};

void main() {
    uint idx = gl_GlobalInvocationID.x;
    output_data[idx] = input_data[idx] * 2.0;
}
)";

auto compute_shader = device->create_shader(compute_source, "main");
auto compute_layout = device->create_pipeline_layout();
auto compute_pipeline = device->create_compute_pipeline(compute_shader.get(), compute_layout);

// 分发计算任务
cmd_buffer->bind_compute_pipeline(compute_pipeline.get(), compute_layout.get());
cmd_buffer->dispatch(work_group_count_x, 1, 1);
cmd_buffer->submit_and_wait();
```

### 着色器反射

```cpp
// 获取着色器反射数据
auto* gl_shader = dynamic_cast<rhi::opengl::gl_shader*>(shader.get());
const auto& reflection = gl_shader->get_reflection();

// 访问 uniform 缓冲区信息
for (const auto& ubo : reflection.uniform_buffers) {
    std::cout << "UBO: " << ubo.name 
              << ", binding: " << ubo.binding 
              << ", size: " << ubo.size << std::endl;
}

// 访问纹理绑定信息
for (const auto& tex : reflection.textures) {
    std::cout << "Texture: " << tex.name 
              << ", binding: " << tex.binding << std::endl;
}
```

## 依赖关系

### 外部依赖

| 依赖库 | 版本要求 | 用途 |
|--------|----------|------|
| GLEW | 2.0+ | OpenGL 扩展加载 |
| GLFW | 3.0+ | 窗口和上下文管理 |

### 内部依赖

```
opengl_backend.h
    └── gl_context.h
        └── glew_init.h
        └── gl_device.h
            ├── gl_resources.h
            │   └── gl_utils.h
            ├── gl_shader.h
            │   └── gl_shader_reflection.h
            ├── gl_pipeline.h
            ├── gl_command.h
            └── gl_descriptor_set.h
```

### 上层接口依赖

本模块实现以下 RHI 抽象接口：

- `rhi::context` - 上下文抽象
- `rhi::device` - 设备抽象
- `rhi::buffer` / `rhi::texture` / `rhi::sampler` - 资源抽象
- `rhi::shader` - 着色器抽象
- `rhi::graphics_pipeline` / `rhi::compute_pipeline` - 管线抽象
- `rhi::command_buffer` / `rhi::command_pool` - 命令抽象
- `rhi::descriptor_set` / `rhi::descriptor_pool` - 描述符抽象

## 功能限制

由于 OpenGL 的架构特性，以下功能存在限制：

| 功能 | 状态 | 说明 |
|------|------|------|
| 光线追踪 | 不支持 | OpenGL 无原生光线追踪支持 |
| 网格着色器 | 不支持 | 需要特定扩展，未实现 |
| 可变速率着色 | 不支持 | OpenGL 无此功能 |
| 多 GPU | 模拟模式 | 仅枚举默认 GPU |
| 跨 GPU 共享 | 不支持 | OpenGL 不支持显式共享 |

## 类型转换参考

`gl_utils` 类提供了 RHI 类型到 OpenGL 类型的转换：

```cpp
// 纹理格式转换
GLenum internal_format = gl_utils::to_gl_internal_format(rhi::texture_format::r8g8b8a8_unorm);
GLenum format = gl_utils::to_gl_format(rhi::texture_format::r8g8b8a8_unorm);
GLenum type = gl_utils::to_gl_type(rhi::texture_format::r8g8b8a8_unorm);

// 图元类型转换
GLenum primitive = gl_utils::to_gl_primitive(rhi::primitive_topology::triangle_list);

// 混合因子转换
GLenum blend = gl_utils::to_gl_blend_factor(rhi::blend_factor::src_alpha);
```

## 错误处理

模块使用 `rhi_error` 异常类报告错误：

```cpp
try {
    auto buffer = device->create_buffer(size, type, usage, properties);
} catch (const rhi::rhi_error& e) {
    std::cerr << "RHI 错误: " << e.what() << std::endl;
}
```

## 版本信息

- 版本：1.0.0
- 要求 OpenGL 版本：4.6 Core Profile
- GLSL 版本：450 core
- 最后更新：2026-06-08

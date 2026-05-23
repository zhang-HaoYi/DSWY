# RHI 模块开发方向

**版本：** 6.5 | **更新：** 2026-05-14 | **状态：** 89文件/~68,000行

---

## 一、核心状态

| 维度 | 状态 | 说明 |
|------|------|------|
| OpenGL 后端 | ✅ 100% | 设备/命令/管线/着色器/资源/同步/交换链/变体 |
| DirectX 12 后端 | ✅ 100% | 设备/命令/管线/着色器/资源/多GPU/描述符集/变体/纹理暂存 |
| 跨后端接口 | ✅ 100% | 计算着色器资源绑定已实现 |
| 场景图 | ✅ 100% | 7种节点，视锥体剔除 |
| 材质系统 | ✅ 100% | PBR+实例+库+14种预设+变体支持 |
| 后处理 | ✅ 100% | 7种效果+效果链 |
| 多GPU交火 | ✅ 100% | GPU枚举/负载均衡/跨GPU共享 |
| 着色器变体 | ✅ 100% | 关键字系统/变体缓存/材质集成 |
| 纹理暂存 | ✅ 100% | DX12纹理上传/下载/UAV支持 |

---

## 二、阻断性问题（P0）

### 2.1 ~~计算着色器跨后端资源绑定缺失~~ ✅ 已解决

**修复完成：** 2026-05-13

| 缺失项 | 状态 | 实现文件 |
|--------|------|----------|
| 描述符集实现 | ✅ 完成 | `dx12_descriptor_set.h` / `gl_descriptor_set.h` |
| 资源绑定接口 | ✅ 完成 | `pipeline_layout::bind_descriptor_set()` |
| `compute_shader_dispatcher` | ✅ 完成 | `bind_descriptor_set()` / `bind_buffer()` / `bind_texture()` |
| `device` 接口 | ✅ 完成 | `create_descriptor_pool()` |

### 2.2 其他P0问题

| 问题 | 位置 | 状态 |
|------|------|------|
| glTF 动画未支持 | `asset/gltf_loader.h` | 🟡 待实现 |
| glTF JSON 解析不完整 | `asset/gltf_loader.h` | 🟡 部分完成 |

---

## 三、模块完成度

| 模块 | 状态 | 文件 | 行数 | 核心文件 |
|------|------|------|------|----------|
| 核心接口 | ✅ | 5 | ~800 | `types.h`, `context.h`, `device.h`, `resources.h`, `descriptor_set.h` |
| 命令队列 | ✅ | 1 | 411 | `command_queue.h` |
| 计算着色器 | ✅ | 1 | 450 | `compute_shader.h`（资源绑定已实现） |
| 多GPU交火 | ✅ | 3 | ~1,080 | `multi_gpu.h`, `dx12_multi_gpu.h`, `gl_multi_gpu.h` |
| 错误恢复 | ✅ | 1 | 423 | `error_recovery.h` |
| 后端注册 | ✅ | 1 | 65 | `backend_registry.h` |
| OpenGL 后端 | ✅ | 11 | 6,200 | `opengl/`（含描述符集） |
| DirectX 12 后端 | ✅ | 11 | 4,200 | `directx12/`（含描述符集+暂存缓冲区） |
| WebUI 后端 | ✅ | 6 | 2,776 | `webui/` |
| 窗口系统 | ✅ | 10 | 5,580 | `window/`, `glfw/`, `sdl2/` |
| 上下文管理器 | ✅ | 1 | 1,081 | `window/rhi_context_manager.h` |
| 着色器加载器 | ✅ | 1 | 953 | `shader_loader.h` |
| 调试工具 | ✅ | 11 | 4,642 | `debug/` |
| 场景图 | ✅ | 6 | 5,490 | `scene/` |
| 模型加载 | 🟡 | 1 | 1,045 | `asset/gltf_loader.h` |
| 资源管理 | ✅ | 4 | 3,521 | `asset/` |
| 后处理 | ✅ | 8 | 3,170 | `postprocess/` |
| 材质系统 | ✅ | 5 | 1,248 | `material/` |

---

## 四、已修复阻断问题

> 2026-05-13 完成DX12计算着色器缓冲区映射冲突修复

| 问题 | 修复方案 |
|------|----------|
| DX12 UAV与堆类型冲突 | 实现 `dx12_staging_buffer.h`，双缓冲区架构（DEFAULT+UPLOAD+READBACK） |
| 缺少暂存缓冲区上传/下载 | `dx12_command.h` 添加 `upload_staging_buffer()` / `download_staging_buffer()` |
| UAV屏障缺失 | 添加 `uav_barrier()` 方法支持计算着色器同步 |

> 2026-05-13 完成计算着色器跨后端资源绑定修复

| 问题 | 修复方案 |
|------|----------|
| DX12 描述符集缺失 | 实现 `dx12_descriptor_set.h`，包含布局/集/池/管理器 |
| `pipeline_layout` 无资源绑定 | 添加 `bind_descriptor_set()` / `get_descriptor_set()` 虚函数 |
| `compute_shader_dispatcher` 无资源绑定 | 添加 `bind_descriptor_set()` / `bind_buffer()` / `bind_texture()` |
| `device` 无描述符池创建 | 添加 `create_descriptor_pool()` 接口 |

> 2026-05-12 完成6个跨后端架构缺陷修复

| 问题 | 修复方案 |
|------|----------|
| `create_graphics_pipeline` 接口隔离 | 基类添加 `graphics_pipeline_create_info` + shader* 参数 |
| `create_render_pass` 接口隔离 | 基类添加 `render_pass_create_info` 参数 |
| GLSL-HLSL 转换器不完整 | 补充 SSBO/image2D/numthreads/uniform→cbuffer 转换 |
| `resource_barrier` 语义不匹配 | 基类添加 `transition_resource()` 虚函数 |
| `texture_format` 缺深度格式 | 补充 d16/d24/d32 + BC1-BC7 |
| `swapchain::get_image` 返回 nullptr | 两后端都创建纹理代理对象 |

---

## 五、中优先级问题（P1）

| 问题 | 影响 | 位置 | 状态 |
|------|------|------|------|
| ~~着色器变体未实现~~ | 无法运行时切换材质变体 | `material/` | ✅ 已完成 |
| 缺少着色器反射 | Uniform 需手动缓存 | `shader_loader.h` | 🟡 |
| 资源查看器缺预览 | 调试不直观 | `texture_preview.h` | 🟡 |
| 场景图 weak_ptr 悬空 | bad_weak_ptr 异常 | `scene/` | 🟡 |
| 旋转后前方向错误 | 相机朝向计算错误 | `transform_node.h` | 🟡 |

---

## 六、实施路线

### 阶段1：计算着色器跨后端修复 ✅ 已完成

```
✅ 描述符集
  - 实现 dx12_descriptor_set.h
  - pipeline_layout 添加 bind_descriptor_set()

✅ 资源绑定
  - compute_shader_dispatcher 补充 bind_buffer/bind_texture
  - 跨后端资源绑定测试
```

### 阶段1.5：着色器变体系统 ✅ 已完成

```
✅ 核心变体系统
  - shader_variant.h: 关键字定义/变体键/变体集合
  - shader_variant_manager: 全局变体管理器

✅ 后端支持
  - gl_shader_variant.h: OpenGL变体编译器
  - dx12_shader_variant.h: DX12变体编译器

✅ 材质集成
  - material_variant.h: 材质变体配置/管理器
  - material_with_variants: 支持变体的PBR材质
```

### 阶段2：场景集成（3-4周）

```
- glTF 动画加载
- 场景图 → RHI 命令缓冲完整链路
- Shadow Mapping / IBL
```

### 阶段3：高级功能（长期）

```
- 着色器变体系统
- 光线追踪集成
- Vulkan 后端探索
```

---

## 七、里程碑

| 里程碑 | 验收标准 | 状态 |
|--------|----------|------|
| M1: 核心上下文 | 独立上下文 + 黑盒事件 | ✅ |
| M2: 场景资源 | 1000+节点 + glTF/GLB | ✅ |
| M3: 后处理材质 | 效果链 + PBR材质 | ✅ |
| M3.6-3.9: 多GPU/跨后端 | GPU枚举 + 接口统一 | ✅ |
| M4: 计算着色器跨后端 | 描述符集 + 资源绑定 | ✅ |
| M4.5: 着色器变体系统 | 关键字 + 变体缓存 + 材质集成 | ✅ |
| M5: 场景集成 | 动画 + 光照 | 📋 |

---

## 八、架构要点

```
rhi.h（核心入口）
    │
    ├── backend_registry（后端注册）
    │       ├── opengl_backend
    │       └── directx12_backend
    │
    ├── device（设备抽象）
    │       ├── create_buffer / create_texture
    │       ├── create_shader
    │       ├── create_graphics_pipeline / create_compute_pipeline
    │       ├── create_command_pool
    │       └── create_descriptor_pool ✅
    │
    ├── command_buffer（命令录制）
    │       ├── draw / draw_indexed
    │       ├── dispatch（计算着色器）
    │       ├── transition_resource
    │       ├── upload_staging_buffer ✅
    │       ├── download_staging_buffer ✅
    │       └── uav_barrier ✅
    │
    ├── descriptor_set（描述符集）✅
    │       ├── write() - 写入资源
    │       ├── bind() - 绑定到着色器
    │       └── descriptor_pool - 分配管理
    │
    ├── staging_buffer（暂存缓冲区）✅
    │       ├── GPU缓冲区 (DEFAULT堆 + UAV)
    │       ├── 上传缓冲区 (UPLOAD堆)
    │       ├── 回读缓冲区 (READBACK堆)
    │       └── upload_to_gpu() / download_from_gpu()
    │
    ├── pipeline_layout（管线布局）
    │       └── bind_descriptor_set() ✅
    │
    ├── compute_shader_dispatcher（计算着色器调度）
    │       ├── set_shader()
    │       ├── dispatch() / dispatch_global()
    │       ├── bind_descriptor_set() ✅
    │       ├── bind_buffer() ✅
    │       └── bind_texture() ✅
    │
    └── shader_variant（着色器变体）✅
            ├── shader_keyword - 关键字定义
            ├── shader_variant_key - 变体键
            ├── shader_variant_definition - 变体定义
            ├── shader_variant_collection - 变体集合
            └── shader_variant_manager - 全局管理器
```

---

## 十、联合阻断性问题（RHI × AI Network）

> 本节记录RHI模块与AI Network模块联合开发时遇到的阻断性问题，供后续开发参考。

### 10.1 DirectX 12 计算着色器缓冲区映射冲突 ✅ 已解决

**问题描述：**
AI Network模块使用DX12后端进行GPU计算时，遇到UAV与堆类型的根本性冲突。

**技术细节：**

```
DX12资源创建约束：

┌─────────────────────────────────────────────────────────────────┐
│                     计算着色器需求                               │
│  ┌─────────────────┐     ┌─────────────────┐                   │
│  │   GPU写入数据    │     │   CPU读取结果    │                   │
│  │   (需要UAV)      │ ──► │   (需要Map)      │                   │
│  └─────────────────┘     └─────────────────┘                   │
│           │                      │                              │
│           ▼                      ▼                              │
│  ┌─────────────────┐     ┌─────────────────┐                   │
│  │  DEFAULT堆      │     │  UPLOAD/READBACK │                   │
│  │  ALLOW_UAV ✓    │     │  ALLOW_UAV ✗     │  ← 冲突！         │
│  └─────────────────┘     └─────────────────┘                   │
└─────────────────────────────────────────────────────────────────┘
```

**DX12堆类型兼容性矩阵：**

| 堆类型 | UAV支持 | CPU映射 | GPU写入 | 适用场景 |
|--------|---------|---------|---------|----------|
| DEFAULT | ✓ | ✗ | ✓ | 纯GPU资源 |
| UPLOAD | ✗ | 写入 | ✗ | CPU→GPU传输 |
| READBACK | ✗ | 读取 | ✓ | GPU→CPU传输 |

**解决方案：双缓冲区架构**

```
CPU数据 ──► UPLOAD堆(暂存) ──► CopyBufferRegion ──► DEFAULT堆(UAV) ──► 计算着色器
                                                                      │
                                                                      ▼
CPU数据 ◄── READBACK堆(暂存) ◄── CopyBufferRegion ◄── DEFAULT堆(UAV) ◄┘
```

**实现文件：**
- `dx12_staging_buffer.h` - 暂存缓冲区实现（DEFAULT + UPLOAD + READBACK）
- `dx12_command.h` - 添加 `upload_staging_buffer()` / `download_staging_buffer()` / `uav_barrier()`

**修复完成：** 2026-05-13

**影响范围：**
- `dx12_resources.h` - 缓冲区创建逻辑
- `dx12_command.h` - CopyBufferRegion命令
- `AI/network/gpu/gpu_backend.h` - GPU后端选择逻辑

### 10.2 描述符集资源绑定（已解决 ✅）

**问题描述：**
RHI层缺少统一的描述符集接口，导致计算着色器无法绑定SSBO/UAV资源。

**解决方案：**
- 实现 `dx12_descriptor_set.h`：DX12描述符堆管理
- 实现 `gl_descriptor_set.h`：OpenGL绑定点管理
- 添加 `compute_shader_dispatcher::bind_buffer()` 统一接口

**状态：** 已于2026-05-13完成

### 10.3 后续优化任务

| 优先级 | 任务 | 说明 |
|--------|------|------|
| P1 | AI Network集成DX12暂存缓冲区 | 更新 `gpu_backend.h` 使用 `dx12_staging_buffer` |
| P2 | 资源屏障优化 | 自动处理UAV屏障 |
| P2 | 暂存缓冲区池 | 实现缓冲区复用减少分配开销 |

---

## 十一、联合阻断性问题（RHI × CV-Frame）

> 本节记录RHI模块与CV-Frame模块联合开发时遇到的阻断性问题。

### 11.1 DX12 Storage Image 资源绑定缺失 ✅ 已解决

**修复完成：** 2026-05-14

**问题描述：**
CV-Frame模块的GPU加速功能在DX12后端无法正常工作，根本原因是RHI层缺少对 `storage_image`（UAV纹理）的完整支持链路。

**解决方案：**

| 组件 | 实现文件 | 说明 |
|------|----------|------|
| 纹理暂存缓冲区 | `dx12_texture_staging.h` | GPU纹理 + UPLOAD/READBACK缓冲区 |
| 纹理上传/下载 | `dx12_command.h` | `upload_texture_staging()` / `download_texture_staging()` |
| 资源状态转换 | `dx12_texture_staging.h` | `transition_to_uav()` / `transition_to_shader_resource()` |
| CV-Frame集成 | `CV_frame/gpu/gpu_backend.h` | `upscale_dx12()` 完整实现 |

**实现架构：**

```
dx12_texture_staging 组件结构：

┌─────────────────────────────────────────────────────────────────┐
│                    纹理上传/下载流程                              │
├─────────────────────────────────────────────────────────────────┤
│  CPU内存 ──► UPLOAD堆 ──► CopyTextureRegion ──► DEFAULT堆       │
│  (cv::Mat)   (缓冲区)         (命令)            (纹理+UAV)       │
│                                                                  │
│  DEFAULT堆 ──► CopyTextureRegion ──► READBACK堆 ──► CPU内存     │
│  (纹理)           (命令)            (缓冲区)       (cv::Mat)     │
└─────────────────────────────────────────────────────────────────┘
```

**新增测试：**
- `storage_image_tests.h` - 纹理暂存机制测试（创建/上传/下载/集成）

### 11.2 后续优化任务
└── 完整测试验证
```

**状态：** 🔴 开发暂停，待RHI层实现纹理暂存机制

**影响范围：**
- `CV_frame/gpu/gpu_backend.h` - GPU后端实现
- `rhi/directx12/dx12_command.h` - 命令缓冲区
- `rhi/directx12/dx12_resources.h` - 纹理资源

---

## 十二、关联文档

| 文档 | 路径 |
|------|------|
| 云杼引擎开发文档 | `../../云杼引擎开发文档.md` |
| 云杼引擎架构设计 | `../../云杼/引擎架构设计.md` |
| RHI行业对比分析 | `./RHI行业对比分析报告.md` |
| WindowUI开发方向 | `../../UI/Window/WindowUI开发方向.md` |

---

**负责人：** RHI 开发团队 | **审核：** 2026-05-14

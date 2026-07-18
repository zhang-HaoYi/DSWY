# RHI 材质模块 (Material)

## 模块概述

材质模块提供了一套完整的基于物理渲染（PBR）的材质系统，支持材质参数管理、纹理绑定、材质实例化、材质库管理以及着色器变体等功能。

## 文件结构

| 文件 | 说明 |
|------|------|
| `material.h` | 聚合头文件，包含所有材质相关定义 |
| `material_base.h` | 材质基类，定义核心接口和参数系统 |
| `pbr_material.h` | PBR 材质实现，支持金属度/粗糙度工作流 |
| `material_instance.h` | 材质实例，支持参数覆盖 |
| `material_library.h` | 材质库，单例模式管理材质资源 |
| `material_variant.h` | 材质变体系统，管理着色器变体 |

## 核心功能

### 1. 材质参数系统

材质支持多种参数类型和语义：

```cpp
// 参数语义类型
enum class material_param_semantic {
    base_color,             // 基础颜色（vec4）
    metallic,               // 金属度
    roughness,              // 粗糙度
    normal_scale,           // 法线强度
    emissive,               // 自发光颜色（vec3）
    alpha_cutoff,           // Alpha 裁剪阈值
    opacity,                // 不透明度
    clearcoat,              // 清漆强度
    sheen,                  // 光泽度
    subsurface,             // 次表面散射
    // ...
};

// 纹理槽位
enum class texture_slot {
    base_color,             // 基础颜色纹理
    metallic_roughness,     // 金属度/粗糙度纹理
    normal,                 // 法线纹理
    occlusion,              // 遮挡纹理
    emissive,               // 自发光纹理
    // ...
};
```

### 2. PBR 材质

支持完整的 PBR 工作流，包括：

- 金属度/粗糙度工作流
- 清漆效果（Clear Coat）
- 光泽效果（Sheen）
- 各向异性
- 次表面散射

### 3. 材质实例

材质实例允许基于源材质创建变体，支持：

- 参数覆盖（不影响源材质）
- 纹理覆盖
- 激活/停用覆盖

### 4. 材质库

单例模式的材质管理中心，提供：

- 材质注册与查找
- 分类管理
- 引用计数
- 预设材质加载

### 5. 材质变体

根据材质配置自动选择着色器变体：

- 自动检测纹理使用情况
- 支持 Alpha 模式切换
- 双面渲染支持

## 使用示例

### 创建 PBR 材质

```cpp
#include "rhi/material/material.h"

using namespace rhi::material;

// 方式一：使用工厂方法创建预设材质
auto default_mat = pbr_material::create_default();
auto metal_mat = pbr_material::create_metal(glm::vec3(0.95f), 0.3f);
auto plastic_mat = pbr_material::create_dielectric(glm::vec3(0.8f, 0.2f, 0.2f), 0.5f);
auto emissive_mat = pbr_material::create_emissive(glm::vec3(1.0f, 0.8f, 0.4f), 2.0f);
auto transparent_mat = pbr_material::create_transparent(glm::vec3(1.0f), 0.5f);

// 方式二：自定义创建
auto custom_mat = std::make_shared<pbr_material>("my_material");
custom_mat->set_base_color(glm::vec4(0.8f, 0.4f, 0.2f, 1.0f));
custom_mat->set_metallic(0.8f);
custom_mat->set_roughness(0.2f);
custom_mat->set_emissive(glm::vec3(0.1f, 0.05f, 0.0f));
```

### 设置材质纹理

```cpp
auto mat = std::make_shared<pbr_material>("textured_material");

// 设置纹理路径（延迟加载）
mat->set_texture_path(texture_slot::base_color, "textures/base_color.png");
mat->set_texture_path(texture_slot::normal, "textures/normal.png");
mat->set_texture_path(texture_slot::metallic_roughness, "textures/metallic_roughness.png");

// 或直接设置纹理对象
mat->set_texture(texture_slot::base_color, texture_ptr);
```

### 使用材质实例

```cpp
// 从源材质创建实例
auto source_mat = pbr_material::create_metal(glm::vec3(0.95f), 0.3f);
source_mat->set_name("gold_base");

auto instance = std::make_shared<material_instance>(source_mat, "gold_variant");

// 覆盖参数（不影响源材质）
instance->set_param_override("roughness_factor", 0.5f);
instance->set_param_override("metallic_factor", 0.9f);

// 覆盖纹理
instance->set_texture_slot_override(texture_slot::base_color, custom_texture);

// 获取最终值（实例覆盖 > 源材质值）
float roughness = instance->get_param<float>("roughness_factor");
```

### 使用材质库

```cpp
auto& library = material_library::instance();

// 加载预设材质
library.load_preset_materials();

// 注册自定义材质
auto my_mat = pbr_material::create_dielectric(glm::vec3(1.0f, 0.0f, 0.0f));
my_mat->set_name("red_material");
library.register_material(my_mat, "custom", "红色自定义材质");

// 获取材质
auto mat = library.get_material("red_material");

// 创建材质实例
auto instance = library.create_instance("red_material", "red_variant");

// 按分类查找
auto builtin_mats = library.get_materials_by_category("builtin");

// 获取统计信息
auto stats = library.get_stats();
```

### 从资源数据创建材质

```cpp
// 从 asset::material_data 列表创建材质集合
std::vector<asset::material_data> data_list = load_materials_from_gltf();
auto materials = create_materials_from_data(data_list);

// 或直接注册到材质库
register_materials_from_data(library, data_list, "imported");
```

### 使用材质变体

```cpp
// 初始化变体管理器
auto& variant_mgr = material_variant_manager::get_instance();
variant_mgr.initialize(device, shader_source);

// 创建带变体的材质
auto mat = std::make_shared<material_with_variants>("variant_material");
mat->set_base_color(glm::vec4(1.0f));
mat->set_texture_path(texture_slot::normal, "normal.png");
mat->initialize_with_variants(device);

// 获取当前着色器
shader* current_shader = mat->get_current_shader();
```

## 依赖关系

```
material.h
├── material_base.h
│   ├── ../types.h
│   ├── ../asset/material_data.h
│   ├── ../resources.h
│   └── ../../message/print.hpp
├── pbr_material.h
│   └── material_base.h
├── material_instance.h
│   ├── material_base.h
│   ├── pbr_material.h
│   └── ../../message/print.hpp
├── material_library.h
│   ├── material_base.h
│   ├── pbr_material.h
│   ├── material_instance.h
│   ├── ../asset/material_data.h
│   └── ../../message/print.hpp
└── material_variant.h
    ├── ../shader_variant.h
    ├── material_base.h
    ├── pbr_material.h
    ├── ../device.h
    ├── ../resources.h
    └── ../../message/print.hpp
```

### 外部依赖

- **GLM**：数学库（`glm/glm.hpp`）
- **STL**：`string`、`memory`、`vector`、`unordered_map`、`any`、`mutex`、`shared_mutex`

### 内部依赖

- `rhi::types`：RHI 类型定义
- `rhi::resources`：纹理等资源类型
- `rhi::asset::material_data`：材质资源数据
- `rhi::shader_variant`：着色器变体系统
- `rhi::device`：渲染设备接口
- `message::print`：日志输出

## 预设材质列表

材质库 `load_preset_materials()` 加载以下内置材质：

| 名称 | 类型 | 说明 |
|------|------|------|
| 默认灰色 | PBR | 默认灰色材质 |
| 银色金属 | 金属 | 银色金属材质 |
| 金色金属 | 金属 | 金色金属材质 |
| 铜色金属 | 金属 | 铜色金属材质 |
| 铁色金属 | 金属 | 铁色金属材质 |
| 红色塑料 | 非金属 | 红色塑料材质 |
| 绿色塑料 | 非金属 | 绿色塑料材质 |
| 蓝色塑料 | 非金属 | 蓝色塑料材质 |
| 白色塑料 | 非金属 | 白色塑料材质 |
| 黑色塑料 | 非金属 | 黑色塑料材质 |
| 暖色自发光 | 自发光 | 暖色自发光材质 |
| 冷色自发光 | 自发光 | 冷色自发光材质 |
| 红色自发光 | 自发光 | 红色自发光材质 |
| 半透明白色 | 透明 | 半透明白色材质 |

## 线程安全

- `material_library` 使用读写锁（`shared_mutex`）保证线程安全
- `material_variant_manager` 使用单例模式，需在主线程初始化

## 注意事项

1. 使用材质实例修改参数时，应使用 `set_param_override()` 而非 `set_param()`
2. 材质库中内置材质不可移除
3. 有引用计数的材质不可移除
4. 材质变体管理器需要在使用前调用 `initialize()`

---

## 版本信息

- 版本：1.0.0
- 最后更新：2026-06-08

# RHI Scene 模块

场景图（Scene Graph）管理模块，提供场景节点层级管理、变换计算、相机系统、光源系统和网格渲染等功能。

## 模块概述

本模块实现了一个完整的场景图系统，采用树形结构管理场景中的各类对象。核心设计理念：

- **层级管理**：通过父子关系组织场景对象，支持深度优先遍历
- **变换继承**：子节点自动继承父节点的世界变换
- **延迟更新**：使用脏标志（Dirty Flag）避免不必要的矩阵计算
- **类型安全**：使用智能指针管理节点生命周期，避免循环引用

## 文件结构

| 文件 | 说明 |
|------|------|
| `scene_node.h` | 场景节点基类，提供层级管理和变换矩阵功能 |
| `transform_node.h` | 变换节点，提供位置/旋转/缩放的便捷管理 |
| `camera_node.h` | 相机节点，提供视图/投影矩阵和视锥体剔除 |
| `light_node.h` | 光源节点，支持平行光/点光源/聚光灯 |
| `mesh_node.h` | 网格节点，管理网格数据和材质引用 |
| `scene.h` | 场景管理器，提供场景更新和渲染队列生成 |

## 类继承关系

```
scene_node (基类)
    │
    └── transform_node (变换节点)
            │
            ├── camera_node (相机节点)
            │
            ├── light_node (光源节点)
            │       ├── directional_light_node (平行光)
            │       ├── point_light_node (点光源)
            │       └── spot_light_node (聚光灯)
            │
            └── mesh_node (网格节点)
```

## 核心功能

### 场景节点基类 (scene_node)

- 层级管理：添加/移除子节点、查找节点
- 变换矩阵：本地变换和世界变换
- 可见性控制：支持层级可见性继承
- 遍历支持：前序/后序深度优先遍历

### 变换节点 (transform_node)

- 位置管理：本地位置和世界位置
- 旋转管理：四元数/欧拉角/轴角多种表示
- 缩放管理：支持非均匀缩放
- 方向向量：前/上/右方向向量

### 相机节点 (camera_node)

- 投影模式：透视投影和正交投影
- 视锥体剔除：点/球体/AABB 可见性测试
- 坐标转换：世界坐标与屏幕坐标互转
- 射线拾取：屏幕坐标转世界射线

### 光源节点 (light_node)

- 三种光源类型：平行光、点光源、聚光灯
- 光照衰减：距离衰减和聚光灯锥形衰减
- 阴影配置：阴影贴图分辨率、偏移、级联阴影

### 网格节点 (mesh_node)

- 网格数据引用：顶点、索引、子网格
- 材质管理：支持多材质（子网格材质）
- 包围盒：本地包围盒和世界包围盒
- 视锥体剔除：包围球和 AABB 两级剔除

### 场景管理器 (scene)

- 根节点管理：统一的场景入口点
- 场景更新：递归更新所有节点的世界变换
- 渲染队列：按距离排序，透明物体后渲染
- 统计信息：节点数量、相机/灯光数量、最大深度

## 使用示例

### 创建场景和添加节点

```cpp
#include <rhi/scene/scene.h>
#include <rhi/scene/camera_node.h>
#include <rhi/scene/light_node.h>
#include <rhi/scene/mesh_node.h>

using namespace rhi::scene;

// 创建场景
auto my_scene = std::make_shared<scene>("main_scene");

// 创建相机
auto camera = camera_node::create("main_camera");
camera->set_position(0.0f, 5.0f, 10.0f);
camera->look_at_target(glm::vec3(0.0f));
camera->set_fov(60.0f);
my_scene->add_node(camera);
my_scene->set_active_camera(camera);

// 创建平行光
auto sun_light = directional_light_node::create("sun");
sun_light->set_position(10.0f, 20.0f, 10.0f);
sun_light->look_at(glm::vec3(0.0f));
sun_light->set_color(glm::vec3(1.0f, 0.95f, 0.9f));
sun_light->set_intensity(1.5f);
my_scene->add_node(sun_light);

// 创建点光源
auto point_light = point_light_node::create("lamp");
point_light->set_position(0.0f, 3.0f, 0.0f);
point_light->set_color(glm::vec3(1.0f, 0.8f, 0.6f));
point_light->set_intensity(2.0f);
point_light->set_range(15.0f);
my_scene->add_node(point_light);

// 创建网格节点
auto mesh = mesh_node::create("cube");
mesh->set_position(0.0f, 0.0f, 0.0f);
// mesh->set_mesh(my_mesh_data);
// mesh->set_material(my_material_data);
my_scene->add_node(mesh);
```

### 场景更新和渲染

```cpp
// 每帧更新场景
my_scene->update();

// 生成渲染队列
auto render_queue = my_scene->generate_render_queue();

// 遍历渲染队列
for (const auto& item : render_queue) {
    if (auto mesh = std::dynamic_pointer_cast<mesh_node>(item.node)) {
        // 渲染网格...
    }
}
```

### 节点层级操作

```cpp
// 创建层级结构
auto parent = transform_node::create("parent");
parent->set_position(0.0f, 0.0f, 0.0f);

auto child = transform_node::create("child");
child->set_position(1.0f, 0.0f, 0.0f);

// 建立父子关系
parent->add_child(child);

// 添加到场景
my_scene->add_node(parent);

// 查找节点
auto found = my_scene->find_node("child");
if (found) {
    // 获取世界位置（继承父节点变换）
    glm::vec3 world_pos = found->get_world_position();
}
```

### 视锥体剔除

```cpp
// 获取相机视锥体
const auto& frustum = camera->get_frustum();

// 测试点可见性
bool point_visible = camera->is_point_visible(glm::vec3(0.0f, 0.0f, 0.0f));

// 测试球体可见性
bool sphere_visible = camera->is_sphere_visible(center, radius);

// 测试包围盒可见性
bool aabb_visible = camera->is_aabb_visible(min_corner, max_corner);
```

### 遍历场景节点

```cpp
// 遍历所有节点
my_scene->get_root()->traverse([](scene_node::ptr node) {
    // 处理节点...
});

// 查找所有相机
auto cameras = my_scene->get_all_cameras();

// 查找所有灯光
auto lights = my_scene->get_all_lights();

// 获取可见灯光
auto visible_lights = my_scene->get_visible_lights();
```

## 依赖关系

### 外部依赖

| 库 | 用途 |
|----|------|
| `glm` | 数学库（向量、矩阵、四元数） |

### 内部依赖

| 模块 | 依赖文件 |
|------|----------|
| `mesh_node.h` | `rhi/asset/mesh_data.h` |
| `mesh_node.h` | `rhi/asset/material_data.h` |

### 文件依赖图

```
scene.h
    └── scene_node.h
    └── camera_node.h
            └── transform_node.h
                    └── scene_node.h
    └── light_node.h
            └── transform_node.h
    └── mesh_node.h
            └── transform_node.h
            └── camera_node.h (frustum)
            └── asset/mesh_data.h
            └── asset/material_data.h
```

## 设计说明

### 智能指针管理

所有节点使用 `std::shared_ptr` 管理，通过 `weak_ptr` 存储父节点引用，避免循环引用导致的内存泄漏。

### 延迟计算

变换矩阵采用延迟计算策略：
1. 修改位置/旋转/缩放时设置脏标志
2. 访问世界变换时检查脏标志并更新
3. 子节点脏标志会递归传播

### 节点类型

```cpp
enum class node_type {
    empty,          // 空节点（用于分组）
    transform,      // 变换节点
    camera,         // 相机节点
    light,          // 灯光节点
    mesh,           // 网格节点
    bone            // 骨骼节点（预留）
};
```

### 渲染队列排序

渲染队列按以下规则排序：
1. 不透明物体优先于透明物体
2. 不透明物体：从近到远排序（减少过度绘制）
3. 透明物体：从远到近排序（保证正确混合）

## 注意事项

1. **线程安全**：本模块非线程安全，多线程访问需要外部同步
2. **内存管理**：使用智能指针自动管理，但需注意避免循环引用
3. **性能考虑**：频繁修改变换会产生性能开销，建议批量修改后统一更新

---

## 版本信息

- 版本：1.0.0
- 最后更新：2026-06-08

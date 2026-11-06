# descriptor_set

> 模块文件：`include/rhi/descriptor_set.h`（声明） / 无独立 `.cpp`
> 职责：定义 descriptor_binding、descriptor_set_layout_create_info、descriptor_set_layout、descriptor_write、descriptor_copy 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/descriptor_set.h` 的职责是：定义 descriptor_binding、descriptor_set_layout_create_info、descriptor_set_layout、descriptor_write、descriptor_copy 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `descriptor_binding` | descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层 | 具体后端或调用方按接口使用 |
| `descriptor_set_layout_create_info` | descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层 | 具体后端或调用方按接口使用 |
| `descriptor_set_layout` | descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层 | 具体后端或调用方按接口使用 |
| `descriptor_write` | descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层 | 具体后端或调用方按接口使用 |
| `descriptor_copy` | （SSBO 天然按字节寻址） | 具体后端或调用方按接口使用 |
| `descriptor_set` | （SSBO 天然按字节寻址） | 具体后端或调用方按接口使用 |

设计要点：

- `descriptor_binding`：descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层
- `descriptor_set_layout_create_info`：descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层
- `descriptor_set_layout`：descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层
- `descriptor_write`：descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/descriptor_set.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `types.h` | 由源码声明引入 |
| `#include` | `resources.h` | 由源码声明引入 |
| `#include` | `shader_reflection.h` | 由源码声明引入 |
| `#include` | `memory` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |
| `#include` | `variant` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `descriptor_type`

descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `uniform_buffer` | `0` | 未提供说明 |
| `storage_buffer` | `1` | 未提供说明 |
| `combined_image_sampler` | `2` | 未提供说明 |
| `sampled_image` | `3` | 未提供说明 |
| `storage_image` | `4` | 未提供说明 |
| `uniform_texel_buffer` | `5` | 未提供说明 |
| `storage_texel_buffer` | `6` | 未提供说明 |
| `input_attachment` | `7` | 未提供说明 |

### `struct descriptor_binding`

descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `descriptor_type` | `见定义` | 未提供说明 |
| `count` | `uint32_t` | `见定义` | 未提供说明 |
| `stage_flags` | `uint32_t` | `见定义` | 未提供说明 |

### `struct descriptor_set_layout_create_info`

descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `bindings` | `std::vector<descriptor_binding>` | `见定义` | 未提供说明 |
| `set_index` | `uint32_t` | `见定义` | 未提供说明 |

### `class descriptor_set_layout`

descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层

无公开字段。

### `struct descriptor_write`

descriptor_set.h * @brief 描述符集抽象层 * * 定义描述符集（Descriptor Set）的抽象接口，包括描述符类型、绑定信息、 * 描述符集布局、描述符池等核心概念，是着色器资源绑定的基础抽象层

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `type` | `descriptor_type` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `array_element` | `uint32_t` | `见定义` | 未提供说明 |
| `resource` | `std::variant< std::unique_ptr<buffer>*, std::shared_ptr<buffer>*, std::unique_ptr<texture>*, std::unique_ptr<sampler>*, std::nullptr_t >` | `见定义` | 未提供说明 |
| `raw` | `bool` | `false` | （SSBO 天然按字节寻址） |

### `struct descriptor_copy`

（SSBO 天然按字节寻址）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `src_binding` | `uint32_t` | `见定义` | 未提供说明 |
| `src_array_element` | `uint32_t` | `见定义` | 未提供说明 |
| `dst_binding` | `uint32_t` | `见定义` | 未提供说明 |
| `dst_array_element` | `uint32_t` | `见定义` | 未提供说明 |
| `count` | `uint32_t` | `见定义` | 未提供说明 |

### `class descriptor_set`

（SSBO 天然按字节寻址）

无公开字段。

### `struct descriptor_pool_create_info`

（SSBO 天然按字节寻址）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `max_sets` | `uint32_t` | `见定义` | 未提供说明 |
| `pool_sizes` | `std::vector<std::pair<descriptor_type, uint32_t>>` | `见定义` | 未提供说明 |

### `class descriptor_pool`

（SSBO 天然按字节寻址）

无公开字段。

### `struct descriptor_binding_info`

（SSBO 天然按字节寻址）

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `name` | `std::string` | `见定义` | 未提供说明 |
| `binding` | `uint32_t` | `见定义` | 未提供说明 |
| `type` | `descriptor_type` | `见定义` | 未提供说明 |
| `set` | `uint32_t` | `见定义` | 未提供说明 |
| `count` | `uint32_t` | `见定义` | 未提供说明 |

### `class descriptor_manager`

（SSBO 天然按字节寻址）

无公开字段。

## 4. API 参考

### `descriptor_set_layout`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~descriptor_set_layout() = default` | 无 | `析构` | 未提供说明 |
| `virtual const descriptor_set_layout_create_info& get_create_info() const = 0` | 无 | `const descriptor_set_layout_create_info&` | 未提供说明 |
| `public: descriptor_set_layout() = default` | 无 | `public:` | 未提供说明 |

### `descriptor_set`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~descriptor_set() = default` | 无 | `析构` | 未提供说明 |
| `virtual void write(const std::vector<descriptor_write>& writes) = 0` | writes: const std::vector<descriptor_write>& | `void` | 未提供说明 |
| `virtual void copy_from(const descriptor_set& src, const std::vector<descriptor_copy>& copies) = 0` | src: const descriptor_set&, copies: const std::vector<descriptor_copy>& | `void` | 未提供说明 |
| `virtual descriptor_set_layout* get_layout() const = 0` | 无 | `descriptor_set_layout*` | 未提供说明 |
| `public: descriptor_set() = default` | 无 | `public:` | 未提供说明 |

### `descriptor_pool`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~descriptor_pool() = default` | 无 | `析构` | 未提供说明 |
| `virtual std::unique_ptr<descriptor_set> allocate(descriptor_set_layout* layout) = 0` | layout: descriptor_set_layout* | `std::unique_ptr<descriptor_set>` | 未提供说明 |
| `virtual void reset() = 0` | 无 | `void` | 未提供说明 |
| `public: descriptor_pool() = default` | 无 | `public:` | 未提供说明 |

### `descriptor_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `virtual ~descriptor_manager() = default` | 无 | `析构` | 未提供说明 |
| `virtual void initialize(const shader_reflection_data& reflection)` | reflection: const shader_reflection_data& | `void` | 未提供说明 |
| `const descriptor_binding_info* get_binding(const std::string& name) const` | name: const std::string& | `const descriptor_binding_info*` | 未提供说明 |
| `const std::unordered_map<std::string, descriptor_binding_info>& get_all_bindings() const` | 无 | `const std::unordered_map<std::string, descriptor_binding_info>&` | 未提供说明 |
| `public: descriptor_manager() = default` | 无 | `public:` | 未提供说明 |
| `virtual void initialize(const shader_reflection_data& reflection) { m_bindings.clear(); for (const auto& ubo : reflection.uniform_buffers) { descriptor_binding_info info; info.name = ubo.name; info.binding = ubo.binding; info.type = descriptor_type::uniform_buffer; info.set = ubo.set; info.count = 1; m_bindings[ubo.name] = info; } for (const auto& tex : reflection.textures) { descriptor_binding_info info; info.name = tex.name; info.binding = tex.binding; info.type = descriptor_type::combined_image_sampler; info.set = tex.set; info.count = tex.array_size; m_bindings[tex.name] = info; } for (const auto& img : reflection.images) { descriptor_binding_info info; info.name = img.name; info.binding = img.binding; info.type = descriptor_type::storage_image; info.set = img.set; info.count = img.array_size; m_bindings[img.name] = info; } for (const auto& ssbo : reflection.storage_buffers) { descriptor_binding_info info; info.name = ssbo.name; info.binding = ssbo.binding; info.type = descriptor_type::storage_buffer; info.set = ssbo.set; info.count = 1; m_bindings[ssbo.name] = info; } }` | m_bindings: const shader_reflection_data& reflection) { m_bindings.clear(); for (const auto& ubo : reflection.uniform_buffers) { descriptor_binding_info info; info.name = ubo.name; info.binding = ubo.binding; info.type = descriptor_type::uniform_buffer; info.set = ubo.set; info.count = 1; m_bindings[ubo.name] = info; } for (const auto& tex : reflection.textures) { descriptor_binding_info info; info.name = tex.name; info.binding = tex.binding; info.type = descriptor_type::combined_image_sampler; info.set = tex.set; info.count = tex.array_size; m_bindings[tex.name] = info; } for (const auto& img : reflection.images) { descriptor_binding_info info; info.name = img.name; info.binding = img.binding; info.type = descriptor_type::storage_image; info.set = img.set; info.count = img.array_size; m_bindings[img.name] = info; } for (const auto& ssbo : reflection.storage_buffers | `void` | 未提供说明 |
| `m_bindings.clear()` | 无 | `m_bindings.` | 未提供说明 |
| `const descriptor_binding_info* get_binding(const std::string& name) const { auto it = m_bindings.find(name); if (it != m_bindings.end()) { return &it->second; } return nullptr; }` | const std::string& name) const { auto it = m_bindings.find(name); if (it !: const std::string& name) const { auto it = m_bindings.find(name); if (it ! = m_bindings.end() | `const descriptor_binding_info*` | 未提供说明 |
| `auto it = m_bindings.find(name)` | name: name | `auto it = m_bindings.` | 未提供说明 |
| `uint32_t get_binding_index(const std::string& name) const { auto* info = get_binding(name); return info ? info->binding : 0xFFFFFFFF; }` | info: const std::string& name) const { auto* = get_binding(name | `uint32_t` | 未提供说明 |
| `auto* info = get_binding(name)` | name: name | `auto* info =` | 未提供说明 |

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


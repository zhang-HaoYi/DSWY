# webui_texture

> 模块文件：`include/rhi/webui/resources/webui_texture.h`（声明） / 无独立 `.cpp`
> 职责：定义 webui_texture 等接口。
> 交叉链接：[rhi 分支总览](../../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/webui/resources/webui_texture.h` 的职责是：定义 webui_texture 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `webui_texture` | webui_texture.h * @brief WebUI 纹理资源 * * 实现 WebGL 纹理资源的本地存储和像素数据管理 | 具体后端或调用方按接口使用 |

设计要点：

- `webui_texture`：webui_texture.h * @brief WebUI 纹理资源 * * 实现 WebGL 纹理资源的本地存储和像素数据管理

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/webui/resources/webui_texture.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../core/webui_types.h` | 由源码声明引入 |
| `#include` | `vector` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `cstring` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class webui_texture`

webui_texture.h * @brief WebUI 纹理资源 * * 实现 WebGL 纹理资源的本地存储和像素数据管理

无公开字段。

## 4. API 参考

### `webui_texture`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `~webui_texture() = default; webui_texture(const webui_texture&) = delete; webui_texture& operator=(const webui_texture&) = delete; uint32_t get_id() const` | 无 | `析构` | 未提供说明 |
| `const std::vector<uint8_t>& get_data() const` | 无 | `const std::vector<uint8_t>&` | 未提供说明 |
| `public: webui_texture(uint32_t id, int width, int height, const std::string& format) : id_(id), width_(width), height_(height), format_(format) { size_t bytes_per_pixel = 4; data_.resize(width * height * bytes_per_pixel, 0); }` | id: uint32_t, width: int, height: int, bytes_per_pixel: const std::string& format) : id_(id), width_(width), height_(height), format_(format) { size_t = 4; data_.resize(width * height * bytes_per_pixel, 0: 0 | `public:` | 未提供说明 |
| `data_.resize(width * height * bytes_per_pixel, 0)` | bytes_per_pixel: width * height *, 0: 0 | `data_.` | 未提供说明 |
| `uint32_t get_id() const { return id_; }` | 无 | `uint32_t` | 未提供说明 |
| `int get_width() const { return width_; }` | 无 | `int` | 未提供说明 |
| `int get_height() const { return height_; }` | 无 | `int` | 未提供说明 |
| `const std::string& get_format() const { return format_; }` | 无 | `const std::string&` | 未提供说明 |
| `bool upload_data(const void* src, size_t size) { if (size > data_.size()) return false; std::memcpy(data_.data(), src, size); return true; }` | src: const void*, size: size_t size) { if (size > data_.size()) return false; std::memcpy(data_.data(), src, | `bool` | 未提供说明 |
| `std::memcpy(data_.data(), src, size)` | data_.data(): data_.data(), src: src, size: size | `构造` | 未提供说明 |
| `bool download_data(void* dst, size_t size) const { if (size > data_.size()) return false; std::memcpy(dst, data_.data(), size); return true; }` | dst: void*, size: size_t size) const { if (size > data_.size()) return false; std::memcpy(dst, data_.data(), | `bool` | 未提供说明 |
| `std::memcpy(dst, data_.data(), size)` | dst: dst, data_.data(): data_.data(), size: size | `构造` | 未提供说明 |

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


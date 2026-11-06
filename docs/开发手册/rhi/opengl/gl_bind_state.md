# gl_bind_state

> 模块文件：`include/rhi/opengl/gl_bind_state.h`（声明） / 无独立 `.cpp`
> 职责：定义 gl_bind_state 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/gl_bind_state.h` 的职责是：定义 gl_bind_state 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `gl_bind_state` | 绑定状态镜像表（进程级单例 | 具体后端或调用方按接口使用 |

设计要点：

- `gl_bind_state`：绑定状态镜像表（进程级单例

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/gl_bind_state.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `glew_init.h` | 由源码声明引入 |
| `#include` | `cstdint` | 由源码声明引入 |
| `#include` | `unordered_map` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `gl_bind_kind`

`gl_descriptor_set::bind` 这一分支当前**零生产调用者**（判定为潜伏而非无害）

| 枚举值 | 取值 | 含义或说明 |
|---|---:|---|
| `gl_bind_kind_uniform_buffer` | `0` | GL_UNIFORM_BUFFER 绑定点 |
| `gl_bind_kind_storage_buffer` | `1` | GL_SHADER_STORAGE_BUFFER 绑定点 |
| `gl_bind_kind_texture` | `2` | 纹理单元（key 额外编码 GL 纹理目标，2D/3D 同单元可并存） |
| `gl_bind_kind_sampler` | `3` | 采样器单元 |
| `gl_bind_kind_image` | `4` | 图像单元（glBindImageTexture） |

### `struct gl_bind_state`

绑定状态镜像表（进程级单例

字段：

| 字段 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `bound` | `std::unordered_map<uint64_t, GLuint>` | `见定义` | key = (kind << 56) | (detail << 32) | index |

## 4. API 参考

### `gl_bind_state`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void reset()` | 无 | `void` | 未提供说明 |
| `void reset() { bound.clear(); }` | ) { bound.clear(: ) { bound.clear( | `void` | 未提供说明 |
| `bound.clear()` | 无 | `bound.` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void reset_gl_bind_state()` | 无 | `void` | 清空绑定镜像：GL 上下文（重新）创建后调用，防止旧上下文句柄残留导致误跳 |
| `void gl_bind_state_erase_handle(GLuint handle)` | handle: GLuint | `void` | 按句柄清除绑定镜像：GL 对象（buffer/texture/sampler）被 glDelete* 真正销毁时， 在其析构中与 glDelete 调用相邻处调用，删除镜像中所有 value == handle 的条目 （不论 kind 与 index） |
| `uint64_t gl_bind_key(uint8_t kind, uint64_t index)` | kind: uint8_t, index: uint64_t | `uint64_t` | 组合镜像键：kind 占最高字节、index 占其余（纹理的 index 由调用方把 GL 纹理目标 编码进高 32 位） |
| `bool gl_bind_cached(uint8_t kind, uint64_t index, GLuint handle)` | kind: uint8_t, index: uint64_t, handle: GLuint | `bool` | 查询并登记绑定：镜像命中（该绑定点已绑同一句柄）返回 true，调用方跳过真正的 bind 调用 |
| `void gl_bind_state_set(uint8_t kind, uint64_t index, GLuint handle)` | kind: uint8_t, index: uint64_t, handle: GLuint | `void` | 直接写入镜像条目（不做命中判定） |
| `void gl_bind_state_erase_key(uint8_t kind, uint64_t index)` | kind: uint8_t, index: uint64_t | `void` | 按键擦除单个镜像条目：语义为"本绑定点当前状态**未知**（非镜像所记）"，后继 gl_bind_cached 必然未命中而多执行一次真 bind —— 只多绑、不误跳（安全方向） |
| `uint32_t gl_current_texture_unit()` | 无 | `uint32_t` | 读取当前活跃纹理单元编号（相对 GL_TEXTURE0 的偏移） |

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

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


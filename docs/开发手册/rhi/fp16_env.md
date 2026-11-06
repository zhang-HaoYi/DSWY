# fp16_env

> 模块文件：`include/rhi/fp16_env.h`（声明） / 无独立 `.cpp`
> 职责：定义 shader_name_hint_guard 等接口。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/fp16_env.h` 的职责是：定义 shader_name_hint_guard 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `shader_name_hint_guard` | thread_local：多线程各自独立、无共享竞争 | 具体后端或调用方按接口使用 |

设计要点：

- `shader_name_hint_guard`：thread_local：多线程各自独立、无共享竞争

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/fp16_env.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `atomic` | 由源码声明引入 |
| `#include` | `cstdlib` | 由源码声明引入 |
| `#include` | `string` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `struct shader_name_hint_guard`

thread_local：多线程各自独立、无共享竞争

无公开字段。

## 4. API 参考

### `shader_name_hint_guard`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `explicit shader_name_hint_guard(const std::string& name)` | name: const std::string& | `构造` | 未提供说明 |
| `~shader_name_hint_guard()` | 无 | `析构` | 未提供说明 |
| `explicit shader_name_hint_guard(const std::string& name) { pending_shader_name_hint() = name; }` | const std::string& name) { pending_shader_name_hint(: const std::string& name) { pending_shader_name_hint( | `构造` | 未提供说明 |
| `pending_shader_name_hint().clear()` | ).clear(: ).clear( | `构造` | 未提供说明 |

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool fp16_env_on(const char* name)` | name: const char* | `bool` | env 读取（模式同 opengl/gl_command.h:23-32 gl_env_on） |
| `bool name_is_fp16_native(const std::string& name)` | name: const std::string& | `bool` | name 标记：name 含 "_fp16_native" ⇒ 该变体走路线 B （DX12=DXC cs_6_2 -enable-16bit-types |
| `std::string& pending_shader_name_hint()` | 无 | `std::string&` | ===== name 提示（shader 创建链路小改：仅传 name 标记，不动公有虚接口）===== set_shader 在 create_shader 前写入 config.name，dx12_shader 构造时读取 |
| `bool gl_native_fp16_available()` | 无 | `bool` | 未提供说明 |
| `std::atomic<fp16_native_probe_fn>& gl_native_fp16_probe_hook()` | 无 | `std::atomic<fp16_native_probe_fn>&` | 未提供说明 |
| `std::atomic<fp16_native_probe_fn>& dx12_native_fp16_probe_hook()` | 无 | `std::atomic<fp16_native_probe_fn>&` | 未提供说明 |
| `bool gl_native_fp16_available_lazily()` | 无 | `bool` | ON 轨惰性查询（pick_shader 消费）：已探测即读缓存 |
| `bool dx12_native_fp16_available()` | 无 | `bool` | 查询（AI pick 层消费）：覆写优先 |
| `bool dx12_native_fp16_available_lazily()` | 无 | `bool` | 【P6-B R2】ON 轨惰性查询：覆写优先（同上） |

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


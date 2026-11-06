# active_device

> 模块文件：`include/rhi/active_device.h`（声明） / `src/rhi/active_device.cpp`
> 职责：提供 get_active_device、set_active_device、get_active_backend_type 等函数。
> 交叉链接：[rhi 分支总览](README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/active_device.h` 的职责是：提供 get_active_device、set_active_device、get_active_backend_type 等函数。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 类型 / 函数 | 声明、常量与轻量辅助逻辑 | 具体行为由实现文件或后端实现 |

设计要点：

- 以头文件声明为主，未引入额外运行时状态。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/active_device.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `device.h` | 由源码声明引入 |

实现文件：

- `src/rhi/active_device.cpp`

链接目标：`mylib_rhi`。

## 3. 类型定义

本文件未定义公开枚举、结构体或常量。

## 4. API 参考

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `device* get_active_device()` | 无 | `device*` | 全局活跃 RHI 设备指针 服务定位器模式：解决字体、纹理等内部组件无法通过构造函数接收 device* 的问题 设置时机：每个 RHI context 初始化完毕后调用 set_active_device() |
| `void set_active_device(device* dev)` | dev: device* | `void` | 未提供说明 |
| `backend_type get_active_backend_type()` | 无 | `backend_type` | 便捷查询当前后端类型 |

## 5. 行为详解

实现路径：

- `src/rhi/active_device.cpp`

实现函数清单：

| 函数 | 返回 | 实现文件 |
|---|---|---|
| `device* get_active_device()` | `device*` | `src/rhi/active_device.cpp` |
| `void set_active_device(device* dev)` | `void` | `src/rhi/active_device.cpp` |

实现未使用 `false` 或 `nullptr` 作为统一失败返回；读写接口按函数签名返回统计值、句柄或 `void`。

边界与并发约定：

| 项目 | 约定 |
|---|---|
| 线程 | 源码未声明跨线程安全；调用方按模块自己的生命周期使用 |
| 资源 | 指针或句柄的生命周期由创建方管理 |

## 6. 常见问题

**接口返回值如何理解？**  
按 API 表中的返回类型读取；源码未提供统一错误码。

## 待确认清单

当前模块未发现必须跨模块确认的事项。若后端实现与本手册的通用约定不一致，以对应后端实现为准。


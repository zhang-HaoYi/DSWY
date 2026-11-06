# rhi_asset_tests

> 模块文件：`include/rhi/asset/rhi_asset_tests.h`（声明） / 无独立 `.cpp`
> 职责：提供 test_scan_res_directory、test_gltf_loader、test_asset_cache、test_mesh_node、test_async_loading 等函数。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/asset/rhi_asset_tests.h` 的职责是：提供 test_scan_res_directory、test_gltf_loader、test_asset_cache、test_mesh_node、test_async_loading 等函数。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| 类型 / 函数 | 声明、常量与轻量辅助逻辑 | 具体行为由实现文件或后端实现 |

设计要点：

- 以头文件声明为主，未引入额外运行时状态。

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/asset/rhi_asset_tests.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `asset_manager.h` | 由源码声明引入 |
| `#include` | `gltf_loader.h` | 由源码声明引入 |
| `#include` | `../scene/mesh_node.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |
| `#include` | `iostream` | 由源码声明引入 |
| `#include` | `iomanip` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

本文件未定义公开枚举、结构体或常量。

## 4. API 参考

### 自由函数

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `void test_scan_res_directory()` | 无 | `void` | RHI 资源管理模块测试 |
| `void test_gltf_loader()` | 无 | `void` | RHI 资源管理模块测试 |
| `void test_asset_cache()` | 无 | `void` | RHI 资源管理模块测试 |
| `void test_mesh_node()` | 无 | `void` | RHI 资源管理模块测试 |
| `void test_async_loading()` | 无 | `void` | RHI 资源管理模块测试 |
| `void test_preload_all()` | 无 | `void` | RHI 资源管理模块测试 |
| `void run_all_tests()` | 无 | `void` | RHI 资源管理模块测试 |
| `void show_test_menu()` | 无 | `void` | RHI 资源管理模块测试 |
| `case 1: test_scan_res_directory()` | 无 | `case 1:` | RHI 资源管理模块测试 |
| `case 2: test_gltf_loader()` | 无 | `case 2:` | RHI 资源管理模块测试 |
| `case 3: test_asset_cache()` | 无 | `case 3:` | RHI 资源管理模块测试 |
| `case 4: test_mesh_node()` | 无 | `case 4:` | RHI 资源管理模块测试 |
| `case 5: test_async_loading()` | 无 | `case 5:` | RHI 资源管理模块测试 |
| `case 6: test_preload_all()` | 无 | `case 6:` | RHI 资源管理模块测试 |
| `case 7: run_all_tests()` | 无 | `case 7:` | RHI 资源管理模块测试 |
| `default: print(MES::_err, "无效选择")` | _err: MES::, "无效选择": "无效选择" | `default:` | RHI 资源管理模块测试 |

## 5. 行为详解

该模块没有独立实现文件。内联方法的行为以头文件定义为准，后端行为由各后端实现决定。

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


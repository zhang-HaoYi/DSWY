# init

> 模块文件：`include/rhi/glfw/init.h`（声明） / 无独立 `.cpp`
> 职责：定义 glfw_init 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/glfw/init.h` 的职责是：定义 glfw_init 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `glfw_init` | 内部使用静态引用计数，避免重复初始化和重复日志 | 具体后端或调用方按接口使用 |

设计要点：

- `glfw_init`：内部使用静态引用计数，避免重复初始化和重复日志

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/glfw/init.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `../opengl/glew_init.h` | 由源码声明引入 |
| `#include` | `GLFW/glfw3.h` | 由源码声明引入 |
| `#include` | `../../message/print.hpp` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class glfw_init`

内部使用静态引用计数，避免重复初始化和重复日志

无公开字段。

## 4. API 参考

### `glfw_init`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `inline ~glfw_init()` | 无 | `析构` | 未提供说明 |
| `static bool is_vulkan_supported()` | 无 | `bool` | 检查是否支持 Vulkan |
| `public: inline glfw_init() { if (s_ref_count == 0) { if (!glfwInit()) { print(MES::_err, "<GLFW> GLFW初始化失败"); throw std::runtime_error("Failed to initialize GLFW"); } print(MES::_inf, "<GLFW> GLFW初始化成功"); } s_ref_count++; }` | ) { if (s_ref_count =: ) { if (s_ref_count = = 0) { if (!glfwInit()) { print(MES::_err, _inf: "<GLFW> GLFW初始化失败"); throw std::runtime_error("Failed to initialize GLFW"); } print(MES::, "<GLFW> GLFW初始化成功": "<GLFW> GLFW初始化成功" | `public: inline` | 未提供说明 |
| `print(MES::_err, "<GLFW> GLFW初始化失败")` | _err: MES::, "<GLFW> GLFW初始化失败": "<GLFW> GLFW初始化失败" | `构造` | 未提供说明 |
| `throw std::runtime_error("Failed to initialize GLFW")` | "Failed to initialize GLFW": "Failed to initialize GLFW" | `throw` | 未提供说明 |
| `print(MES::_inf, "<GLFW> GLFW初始化成功")` | _inf: MES::, "<GLFW> GLFW初始化成功": "<GLFW> GLFW初始化成功" | `构造` | 未提供说明 |
| `glfwTerminate()` | 无 | `构造` | 未提供说明 |
| `print(MES::_inf, "<GLFW> GLFW关闭成功")` | _inf: MES::, "<GLFW> GLFW关闭成功": "<GLFW> GLFW关闭成功" | `构造` | 未提供说明 |
| `bool is_initialized() const { return s_ref_count > 0; }` | 无 | `bool` | 检查是否初始化成功 |
| `static void get_version(int* major, int* minor, int* rev) { glfwGetVersion(major, minor, rev); }` | major: int*, minor: int*, major: int* rev) { glfwGetVersion(, minor: minor, rev: rev | `void` | 获取 GLFW 版本信息 |
| `glfwGetVersion(major, minor, rev)` | major: major, minor: minor, rev: rev | `构造` | 未提供说明 |
| `static bool is_vulkan_supported() { return glfwVulkanSupported(); }` | ) { return glfwVulkanSupported(: ) { return glfwVulkanSupported( | `bool` | 检查是否支持 Vulkan |
| `return glfwVulkanSupported()` | 无 | `return` | 未提供说明 |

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


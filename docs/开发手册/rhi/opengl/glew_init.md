# glew_init

> 模块文件：`include/rhi/opengl/glew_init.h`（声明） / 无独立 `.cpp`
> 职责：定义 glew_manager 等接口。
> 交叉链接：[rhi 分支总览](../README.md)

## 目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [常见问题](#6-常见问题)

## 1. 模块定位

`include/rhi/opengl/glew_init.h` 的职责是：定义 glew_manager 等接口。

| 边界对象 | 本模块负责 | 与相邻模块的关系 |
|---|---|---|
| `glew_manager` | 使用单例模式确保GLEW只初始化一次 | 具体后端或调用方按接口使用 |

设计要点：

- `glew_manager`：使用单例模式确保GLEW只初始化一次

## 2. 引入方式与依赖

引入路径：

```cpp
#include <rhi/opengl/glew_init.h>
```

头文件直接依赖：

| 类型 | 依赖 | 用途 |
|---|---|---|
| `#include` | `GL/glew.h` | 由源码声明引入 |

该模块为头文件声明，当前 `src/rhi` 中没有同名实现文件；链接目标由包含它的后端或 `mylib_rhi` 决定。

## 3. 类型定义

### `class glew_manager`

使用单例模式确保GLEW只初始化一次

无公开字段。

## 4. API 参考

### `glew_manager`

| API | 参数 | 返回 | 说明 |
|---|---|---|---|
| `bool initialize()` | 无 | `bool` | 初始化GLEW 返回true表示成功，false表示失败 |
| `public: static glew_manager& get_instance() { static glew_manager instance; return instance; }` | 无 | `public: static glew_manager&` | 获取单例实例 |
| `bool initialize() { if (m_initialized) { return true; } glewExperimental = GL_TRUE; GLenum result = glewInit(); if (result != GLEW_OK) { m_last_error = reinterpret_cast<const char*>(glewGetErrorString(result)); return false; } glGetError(); m_initialized = true; return true; }` | m_last_error: ) { if (m_initialized) { return true; } glewExperimental = GL_TRUE; GLenum result = glewInit(); if (result != GLEW_OK) { = reinterpret_cast<const char*>(glewGetErrorString(result)); return false; } glGetError( | `bool` | 初始化GLEW 返回true表示成功，false表示失败 |
| `GLenum result = glewInit()` | 无 | `GLenum result =` | 初始化GLEW |
| `glGetError()` | 无 | `构造` | 清除GLEW初始化可能产生的错误 |
| `bool is_initialized() const { return m_initialized; }` | 无 | `bool` | 检查是否已初始化 |
| `const std::string& get_last_error() const { return m_last_error; }` | 无 | `const std::string&` | 获取最后的错误信息 |
| `bool is_extension_supported(const char* extension) const { return glewIsSupported(extension) == GL_TRUE; }` | extension: const char* extension) const { return glewIsSupported( | `bool` | 检查OpenGL扩展是否支持 |
| `bool is_version_supported(int major, int minor) const { return GLEW_VERSION_4_6 \|\| (major < 4 \|\| (major == 4 && minor <= 6)); }` | major: int, int minor) const { return GLEW_VERSION_4_6 \|\| (major < 4 \|\| (major == 4 && minor <: int minor) const { return GLEW_VERSION_4_6 \|\| (major < 4 \|\| (major == 4 && minor < = 6) | `bool` | 检查OpenGL版本是否支持 |
| `static const char* get_opengl_version() { return reinterpret_cast<const char*>(glGetString(GL_VERSION)); }` | ) { return reinterpret_cast<const char*>(glGetString(GL_VERSION): ) { return reinterpret_cast<const char*>(glGetString(GL_VERSION) | `const char*` | 获取OpenGL版本字符串 |
| `static const char* get_opengl_vendor() { return reinterpret_cast<const char*>(glGetString(GL_VENDOR)); }` | ) { return reinterpret_cast<const char*>(glGetString(GL_VENDOR): ) { return reinterpret_cast<const char*>(glGetString(GL_VENDOR) | `const char*` | 获取OpenGL厂商字符串 |
| `static const char* get_opengl_renderer() { return reinterpret_cast<const char*>(glGetString(GL_RENDERER)); }` | ) { return reinterpret_cast<const char*>(glGetString(GL_RENDERER): ) { return reinterpret_cast<const char*>(glGetString(GL_RENDERER) | `const char*` | 获取OpenGL渲染器字符串 |
| `static const char* get_glsl_version() { return reinterpret_cast<const char*>(glGetString(GL_SHADING_LANGUAGE_VERSION)); }` | ) { return reinterpret_cast<const char*>(glGetString(GL_SHADING_LANGUAGE_VERSION): ) { return reinterpret_cast<const char*>(glGetString(GL_SHADING_LANGUAGE_VERSION) | `const char*` | 获取GLSL版本字符串 |
| `private: glew_manager() : m_initialized(false) {}` | false: ) : m_initialized( | `private:` | 未提供说明 |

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


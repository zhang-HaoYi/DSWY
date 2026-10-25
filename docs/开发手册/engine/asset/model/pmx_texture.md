# pmx_texture 开发手册

> 模块文件：`src/engine/asset/model/pmx_texture.cpp`（纯实现 TU，无独立头文件；公开声明在 `include/engine/asset/model/pmx_model.h`）
> 职责：实现 PMX 主贴图的路径解析与图像解码，产出 `engine::asset::pmxImage`（RGBA8，top-first），不负责 GPU 上传、绑定、采样或缓存。
> 交叉链接：[./pmx_model.md](./pmx_model.md)（`pmxImage` 与 API 声明、PMX 解析语义）、[../README.md](../../README.md)（engine 分支总览）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型与 API 归属](#3-类型与-api-归属)
4. [实现流程](#4-实现流程)
5. [行为详解](#5-行为详解)
6. [完整示例](#6-完整示例)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻部分 | 分工 | 与本 TU 的关系 |
|---|---|---|
| `pmx_model.h` | 类型与公开声明 | `pmxImage`、`resolve_pmx_texture_path`、`load_pmx_texture` 在此声明 |
| `pmx_model.cpp` | PMX 二进制解析 | 产出 `pmxDocument.textures`；本 TU 只消费该路径表 |
| `file/file.hpp` | 宽路径字节读取 | 负责中文、日文路径可读 |
| 调用方 / example | GPU 上传与采样 | 接收 `pmxImage.rgba8` 后自行处理 |

设计要点：

1. 路径解析和图像解码归 engine 的 PMX 加载器，公开 API 不暴露 rhi 类型。
2. `stbi_load(filename)` 不使用。文件先由 `file::read_bytes` 读入内存，再交给 `stbi_load_from_memory`。
3. `STB_IMAGE_STATIC` 与 `STB_IMAGE_IMPLEMENTATION` 同时在本 TU 定义，stb 符号保持 TU 内私有，避免与其他 stb 实现发生重复符号。
4. 解码输出固定为 RGBA8 四通道，像素首行是图像顶行，不做上下翻转。

## 2. 引入方式与依赖

调用方仍只包含 PMX 头：

```cpp
#include <engine/asset/model/pmx_model.h>
```

本 TU 的内部依赖：

```text
pmx_texture.cpp
├── stb_image.h       → stbi_load_from_memory / stbi_failure_reason / stbi_image_free
├── engine/asset/model/pmx_model.h → pmxImage 与三个公开声明
├── file/file.hpp     → file::read_bytes（宽路径读取）
└── <cstdint> / <cstring> / <string> / <vector>
```

链接目标为 `mylib_engine`。模型层不新增 `mylib_CV` 或其他图像库依赖。

## 3. 类型与 API 归属

| 名称 | 声明位置 | 实现位置 | 说明 |
|---|---|---|---|
| `pmxImage` | `pmx_model.h` | 无（POD 数据容器） | `width`、`height`、`rgba8`；`rgba8.size() == width * height * 4` |
| `texture_base_dir()` | `pmx_model.h` | `pmx_model.cpp` | 只返回 PMX 父目录，不属于本 TU |
| `resolve_pmx_texture_path` | `pmx_model.h` | 本 TU | 路径归一、拼接、UTF-8 校验；不读文件 |
| `load_pmx_texture` | `pmx_model.h` | 本 TU | 路径解析、读字节、图像解码三合一 |

完整签名与参数表见 [./pmx_model.md §4.8](./pmx_model.md) 与 [./pmx_model.md §4.9](./pmx_model.md)。

## 4. 实现流程

### 4.1 `resolve_pmx_texture_path`

1. 校验 `index` 位于 `doc.textures` 范围内。
2. 校验 `doc.textures[index]` 非空且是合法 UTF-8。
3. 把路径中的 `\` 全部替换为 `/`。
4. 从 `model_path` 截取最后一个 `/` 之前的父目录。
5. 相对路径与父目录拼接；Windows 盘符路径或前导 `/` 的路径原样返回。
6. 再次校验拼接结果是合法 UTF-8，成功返回。

### 4.2 `load_pmx_texture`

1. 调用 `resolve_pmx_texture_path`，失败时原样传递错误码与 message。
2. 把 UTF-8 路径转为 `file::sf::path`，经 `file::read_bytes` 读取。
3. 文件字节为空时返回 `parse_error`。
4. 调用 `stbi_load_from_memory`，强制解码为 4 通道。
5. 把像素复制到 `pmxImage.rgba8`，随后 `stbi_image_free` 释放 stb 缓冲区。

## 5. 行为详解

| 失败点 | `resolve_pmx_texture_path` | `load_pmx_texture` |
|---|---|---|
| `index` 越界 | `invalid_argument` | 透传 `invalid_argument` |
| 贴图路径为空 | `invalid_argument` | 透传 `invalid_argument` |
| 贴图路径非 UTF-8 | `invalid_argument` | 透传 `invalid_argument` |
| 拼接结果非 UTF-8 | `invalid_argument` | 透传 `invalid_argument` |
| 路径无法转宽路径 | 不涉及 | `io_error` |
| 读取失败或文件不存在 | 不涉及 | `io_error` |
| 文件为空 | 不涉及 | `parse_error` |
| stb 解码失败 | 不涉及 | `parse_error`，附 `stbi_failure_reason()` |

路径口径：

| 输入 | 输出 |
|---|---|
| `tex/a.png` | `<model_path 父目录>/tex/a.png` |
| `tex\a.png` | `<model_path 父目录>/tex/a.png` |
| `C:/abs/a.png` | `C:/abs/a.png` |
| `/abs/a.png` | `/abs/a.png` |
| `model.pmx` 无父目录 | 相对路径原样返回 |

像素方向：

| 项 | 口径 |
|---|---|
| 通道 | 恒定 RGBA8，即使源图是灰度或 RGB |
| 排列 | 紧密打包，无行对齐填充 |
| 首行 | 图像顶行（top-first） |
| 翻转 | 不翻转。PMX 的 `v=0` 对应图像顶，DX12 与 GL 上传首 texel 都对应左上 |
| 责任边界 | 本 TU 不生成 mipmap，不处理色彩空间，不上传 GPU |

> ⚠️ 不要改用 `stbi_load(filename)`。它内部使用窄路径文件打开，在 MSVC 下遇到中文或日文贴图路径会失败。

> ⚠️ `resolve_pmx_texture_path` 不检查文件是否存在。只做路径推导时可以单独调用；需要像素时直接调用 `load_pmx_texture`。

## 6. 完整示例

```cpp
#include <engine/asset/model/pmx_model.h>

#include <iostream>

int main() {
    engine::asset::pmxDocument doc;
    doc.textures.push_back("tex\\base.png");

    auto resolved = engine::asset::resolve_pmx_texture_path(
        doc, "models/chara/body.pmx", 0);
    if (!resolved.ok()) {
        std::cout << resolved.message() << "\n";
        return 1;
    }
    std::cout << resolved.value() << "\n";

    auto image = engine::asset::load_pmx_texture(
        doc, "models/chara/body.pmx", 0);
    if (!image.ok()) {
        std::cout << image.message() << "\n";
        return 1;
    }
    std::cout << image.value().width << "x" << image.value().height
              << " " << image.value().rgba8.size() << " bytes\n";
}
```

预期输出（贴图存在且可解码时，第二行的宽高与字节数取决于实际图片）：

```text
models/chara/tex/base.png
<width>x<height> <width*height*4> bytes
```

## 7. 常见问题

**为什么贴图路径能解析成功，`load_pmx_texture` 仍返回 `io_error`？**
路径解析不访问文件系统。文件不存在、无权限或路径转宽失败都在读取阶段返回 `io_error`。

**为什么输出始终是 RGBA8？**
渲染侧需要稳定格式。源图的灰度、RGB、带 alpha 等差异由 stb 在解码时统一扩展为四通道。

**多个 stb 实现会不会冲突？**
不会。本 TU 用 `STB_IMAGE_STATIC` 把实现符号限制在自身编译单元内。仍应避免在同一个 TU 重复定义 `STB_IMAGE_IMPLEMENTATION`。

**贴图需要缓存在 `pmxDocument` 里吗？**
不需要。`load_pmx_texture` 每次返回独立像素，缓存策略和生命周期由调用方决定。

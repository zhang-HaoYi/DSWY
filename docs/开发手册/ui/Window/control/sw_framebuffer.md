# sw_framebuffer 开发手册

> 模块文件：`include/UI/Window/control/sw_framebuffer.h`（声明 + 全部实现内联在该头文件中，无对应 `.cpp`）
> 职责：纯 CPU RGBA 像素缓冲与基础绘图原语（清屏、alpha/加色混合、直线、圆盘、圆环）。
> 交叉链接：[README.md](../README.md)、[canvas.md](./canvas.md)

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类型定义](#3-类型定义)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [旧版兼容接口](#6-旧版兼容接口)
7. [完整示例](#7-完整示例)
8. [常见问题](#8-常见问题)

## 1. 模块定位

| 模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [canvas.md](./canvas.md) | 画布控件 | 模式 B 用本类做绘制目标，负责上屏 |
| [../core/ui_renderer.md](../core/ui_renderer.md) | GPU/后端渲染 | 本类纯 CPU，上屏由 `draw_texture` 完成 |

设计要点：

1. 纯 CPU、后端无关：SDL2 / GL / DX 上屏统一走 `ui_renderer::draw_texture`。
2. 像素布局 RGBA，小端内存 `0xAABBGGRR`，对齐 `SDL_PIXELFORMAT_RGBA32`。
3. 默认填充不透明黑，可直接 `clear` / `blend` / `add` 开始绘制。

## 2. 引入方式与依赖

```cpp
#include "UI/Window/control/sw_framebuffer.h"
```

标准库依赖：`<algorithm>`、`<array>`、`<cmath>`、`<cstdint>`、`<vector>`。链接目标：无独立编译单元，不依赖任何后端。

## 3. 类型定义

### 3.1 class sw_framebuffer

| 成员 | 类型 | 说明 |
|---|---|---|
| `m_w` / `m_h` | `int` | 缓冲尺寸（像素） |
| `m_px` | `std::vector<uint32_t>` | 像素数据，`0xAABBGGRR` 布局 |

## 4. API 参考

```cpp
int width() const;   int height() const;
const uint32_t* data() const;
void resize(int w, int h);
void clear(uint8_t r, uint8_t g, uint8_t b);
void blend(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void add(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void line(int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b, uint8_t a, int width = 1);
void line_add(int x0, int y0, int x1, int y1, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void disc(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void disc_add(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void ring(int cx, int cy, int radius, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
```

| 方法 | 行为（与实现一致） |
|---|---|
| `resize` | 宽高 <= 0 或尺寸未变时不做事；否则重新分配并整块填不透明黑 `0xFF000000` |
| `clear` | 整块填不透明色（alpha 固定 255） |
| `blend` | 源 alpha 混合画点 |
| `add` | 加色混合画点（光晕、天雷效果） |
| `line` | Bresenham 直线，宽度沿垂直方向铺开；`width <= 1` 退化为单像素线 |
| `line_add` | 加色版直线 |
| `disc` | alpha 混合实心圆（无衰减） |
| `disc_add` | 加色实心圆，边缘按距圆心距离衰减，衰减下限 40 |
| `ring` | 中点圆算法画圆环（描边），用 `add` 加色 |

## 5. 行为详解

- 坐标是像素坐标（逻辑像素 1:1），与 `ui_renderer` 的对齐由使用方（canvas）负责。
- `blend` / `add` / `line` 等函数在坐标越界时由 `blend`/`add` 内部丢弃写入，不崩溃。

> ⚠️ `line` 的宽度偏移最多 9 条（`half = min(width/2, 4)`，偏移范围 `-half..half`）。传入宽度大于 9 时视觉上等效宽度 9，需要更粗的线用多次调用或改画圆盘。

## 6. 旧版兼容接口

无。

## 7. 完整示例

```cpp
#include "UI/Window/control/sw_framebuffer.h"
#include <iostream>

using namespace ui;

int main() {
    sw_framebuffer fb;
    fb.resize(120, 90);
    fb.clear(20, 20, 30);
    fb.disc(60, 45, 20, 255, 200, 0, 255);
    fb.ring(60, 45, 30, 120, 160, 255, 180);
    fb.line(10, 10, 110, 80, 255, 255, 255, 255, 3);

    std::cout << fb.width() << "x" << fb.height() << "\n";  // 120x90
    std::cout << (fb.data() != nullptr) << "\n";            // 1
    return 0;
}
```

预期输出：

```text
120x90
1
```

> 示例未编译运行。

## 8. 常见问题

**`data()` 的像素怎么解？** 每个 `uint32_t` 是 `0xAABBGGRR`（小端内存序 R,G,B,A），对齐 `SDL_PIXELFORMAT_RGBA32`，可直接喂给支持该格式的纹理上传接口。

**`ring` 为什么是加色？** 实现用 `add` 画点，适合光圈、法阵这类发光描边。要普通 alpha 描边圆，用 `blend` 手动画或多次 `disc` 叠加。

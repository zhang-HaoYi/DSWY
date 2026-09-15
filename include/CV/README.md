## 模块概述

CV（计算机视觉）模块，提供图像处理、特征检测、帧插值、图像哈希、屏幕捕获等功能。

## 子模块

| 子模块 | 说明 |
|--------|------|
| `concepts/` | 图像 Concept 定义（ReadableImage/ContiguousImage/GpuImage） |
| `scaling/` | 图像缩放（Lanczos/CAS锐化/双三次插值） |
| `interpolation/` | 光流法帧插值 + 场景切换检测 |
| `hash/` | 图像哈希（aHash/dHash/pHash/颜色直方图）+ 数据库 CRUD |
| `algo/` | 算法（ORB 特征检测、Felzenszwalb 图像分割） |
| `gpu/` | GPU 加速后端（RHI OpenGL/DX12 compute shader） |
| `camera/` | 相机采集（OpenCV VideoCapture 封装） |
| `capture/` | 屏幕捕获（DXGI Desktop Duplication）+ 窗口管理 |
| `io/` | stb_image 图像加载/保存 |

## 依赖

- OpenCV 4.x（图像处理核心）
- RHI（GPU 后端）
- stb_image（IO）
- nlohmann/json（hash_library 序列化）
- DXGI/D3D11（Windows 屏幕捕获）

## 快速使用

```cpp
#include "CV/cv.h"  // 聚合入口，引入所有子模块

// 图像缩放
auto r = CV::scaling::scale(mat, 1920, 1080);

// ORB 特征检测
auto orb = CV::algo::orb_detect_and_compute(image);

// 帧插值
auto frames = CV::interpolation::interpolate(prev, curr, 2);
```

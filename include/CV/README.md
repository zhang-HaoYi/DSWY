## 模块概述

CV（计算机视觉）模块，提供图像处理、特征检测、帧插值、图像哈希、屏幕捕获等功能。

## 子模块

| 子模块 | 说明 |
|--------|------|
| `concepts/` | 图像 Concept 定义（ReadableImage/ContiguousImage/GpuImage） |
| `scaling/` | 图像缩放（Lanczos/CAS锐化/双三次插值） |
| `interpolation/` | 光流法帧插值 + 场景切换检测 |
| `hash/` | 图像哈希（aHash/dHash/pHash/颜色直方图）+ 数据库 CRUD |
| `algo/` | 算法（ORB 特征检测 OrbDetector、BF/Good/FLANN 匹配、Felzenszwalb 图像分割） |
| `gpu/` | GPU 加速后端（RHI OpenGL/DX12 compute shader）；着色器按文件拆分于 `gpu/shaders/`（每着色器 GLSL+HLSL 双变体，`namespace CV::gpu::shaders`），`compute_shaders.h` 保留为门面转发 |
| `camera/` | 相机采集（OpenCV VideoCapture 封装；RgbCamera 单目 / StereoCamera 双目拼接 + 深度图） |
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

// ORB 特征检测（OrbDetector 复用实例，适合逐帧调用）
CV::algo::OrbDetector det;              // OrbConfig 可选 CLAHE / LSD / 均匀网格
auto r = det.detect_and_compute(image); // 或 orb_detect_and_compute(image) 单次便捷调用
// r.value(): key_points / descriptors / line_segments（enable_lsd 时）

// 匹配：BF / Good(Lowe ratio) / FLANN+LSH（大规模特征更快）
auto m1 = CV::algo::orb_match(desc1, desc2);
auto m2 = CV::algo::orb_match_good(desc1, desc2);
auto m3 = CV::algo::orb_match_flann(desc1, desc2);

// 帧插值
auto frames = CV::interpolation::interpolate(prev, curr, 2);

// 双目相机（StereoCamera：拼接帧自动拆分左右目 + 深度图）
CV::StereoCamera stereo;
stereo.init(0, CV::StereoCamera::stereo_layout::automatic, cv::Size(640, 480)); // 布局自动判定（显式指定则强制校验）
stereo.start();
cv::Mat left, right, depth;
stereo.get_left_image(left);            // 左目帧
stereo.get_right_image(right);          // 右目帧
stereo.get_depth_image(depth);          // 深度视差图：GPU compute（SAD 块匹配），GL 不可用自动回退 cv::StereoSGBM
stereo.stop();
```

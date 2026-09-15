# CV 模块开发手册

## 模块概述

CV（计算机视觉）模块提供图像处理、特征检测、帧插值、图像哈希、屏幕捕获等功能。模块从 `CV_frame` 重构而来，统一命名规范、错误处理和头源分离。

## 架构

```
include/CV/
├── cv.h                     # 模块入口（聚合所有子模块）
├── error.h                  # cv_error 错误码枚举
├── concepts/                # 图像 Concept 定义
│   ├── image_concepts.h     # ReadableImage / ContiguousImage
│   ├── gpu_image.h          # GpuImage<T> 容器
│   ├── cv_mat_adapter.h     # cv::Mat 适配器
│   └── rhi_allocator.h      # RHI Buffer 零拷贝绑定
├── scaling/                 # 图像缩放
│   ├── scaling_config.h     # 缩放配置
│   ├── lanczos.h/.cpp       # Lanczos 插值
│   ├── cas_sharpen.h/.cpp   # CAS 锐化
│   └── image_scaling.h/.cpp # 缩放 API（Mat层+Concept泛型层）
├── interpolation/           # 帧插值
│   ├── interpolation_config.h
│   ├── scene_change_detect.h # 场景切换检测（inline）
│   └── frame_interpolation.h/.cpp
├── hash/                    # 图像哈希
│   ├── hash_types.h         # 类型定义
│   ├── hash_utils.h         # 汉明距离等工具
│   ├── hash_algorithms.h/.cpp # aHash/dHash/pHash/颜色直方图
│   ├── hash_database.h/.cpp # 哈希数据库 CRUD
│   └── hash_library.h/.cpp  # 素材库管理
├── algo/                    # 算法
│   ├── felzenszwalb.h/.cpp  # Felzenszwalb 图像分割
│   └── orb.h/.cpp           # ORB 特征检测与匹配
├── gpu/                     # GPU 加速后端
│   ├── compute_shaders.h    # Shader 源码
│   ├── gpu_backend.h/.cpp   # GpuBackend 类
│   ├── gpu_backend_decl.h   # 编译库模式声明
│   └── gpu.h                # 便捷入口
├── camera/                  # 相机采集
│   ├── camera_base.h        # CameraBase 基类
│   └── rgb_camera.h         # RgbCamera（OpenCV VideoCapture）
├── capture/                 # 屏幕捕获
│   ├── com_ptr.h            # RAII COM 智能指针
│   ├── screen_capture.h/.cpp # ScreenCapture（DXGI Desktop Duplication）
│   └── window_manager.h     # WindowManager（窗口枚举）
└── io/                      # 图像 IO
    └── stb_image.h/.cpp     # load_image / save_image
```

## 设计原则

### 双层 API

每个子模块提供两层 API：

| 层级 | 入参 | 返回值 | 说明 |
|------|------|--------|------|
| Mat 层 | `cv::Mat` | `mylib::result<T, cv_error>` | 声明在 .h，实现在 .cpp |
| Concept 泛型层 | `ReadableImage` | `mylib::result<Dst, cv_error>` | template inline 在 .h |

```cpp
// Mat 层
auto r = CV::scaling::scale(mat, 1920, 1080);

// Concept 泛型层
auto r = CV::scaling::scale(my_custom_image, 1920, 1080);
```

### 错误处理

公共 API 统一返回 `mylib::result<T, cv_error>`，不抛异常：

```cpp
auto r = CV::scaling::scale(empty_mat, 100, 100);
if (!r.ok()) {
    // r.error() == cv_error::empty_input
    // r.message() == "输入图像为空"
}
```

### 命名规范

| 类型 | 规范 | 示例 |
|------|------|------|
| 类名 | CamelCase | `GpuBackend`, `RgbCamera`, `ScreenCapture` |
| 函数名 | snake_case | `scale()`, `orb_detect()` |
| 成员变量 | m_ 前缀 | `m_buffer`, `m_is_initialized` |
| 命名空间 | CV::子模块 | `CV::scaling`, `CV::algo` |

## 子模块 API 速查

### Scaling（图像缩放）

```cpp
#include "CV/scaling/image_scaling.h"

auto r = CV::scaling::scale(src, 200, 200);           // 按目标尺寸
auto r = CV::scaling::scale_by_ratio(src, 2.0f);      // 按比例
auto r = CV::scaling::downscale(src, 0.5f);            // 下采样
auto r = CV::scaling::lanczos(src, 200, 200);          // Lanczos
auto r = CV::scaling::cas_sharpen(img, 0.5f, 0.3f);   // CAS 锐化
```

### ORB（特征检测）

```cpp
#include "CV/algo/orb.h"

CV::algo::OrbConfig cfg;
cfg.n_features = 500;
cfg.nms_threshold = 4.0f;  // NMS 距离阈值

auto r = CV::algo::orb_detect_and_compute(image, cfg);
// r.value().key_points, r.value().descriptors, r.value().detected_count

auto matches = CV::algo::orb_match_good(desc1, desc2, 0.75f);
```

### Interpolation（帧插值）

```cpp
#include "CV/interpolation/frame_interpolation.h"

auto frames = CV::interpolation::interpolate(prev, curr, 2);  // 2x 插帧
auto [frames, ratios] = CV::interpolation::interpolate_adaptive(prev, curr, 2, 4);
```

### Hash（图像哈希）

```cpp
#include "CV/hash/hash_database.h"

CV::hash::HashDatabase db("my_lib");
uid::UID id = db.add(image);
auto results = db.find_similar(query_image, 5);
```

### Camera（相机）

```cpp
#include "CV/camera/rgb_camera.h"

CV::RgbCamera cam;
cam.init(0, 30, false);
cam.start();
cv::Mat frame;
cam.get_color_image(frame);
cam.stop();
```

## 编译与测试

```bash
# 编译 CV 模块
cmake --build build --target mylib_CV

# 编译并运行全部 CV 测试
cmake --build build --target test_cv_scaling test_cv_hash test_cv_interpolation test_cv_algo test_cv_orb test_cv_io
ctest -C Debug -R test_cv_

# ORB 实时摄像头演示
cmake --build build --target test_cv_orb
build/tests/Debug/cv/test_cv_orb.exe
```

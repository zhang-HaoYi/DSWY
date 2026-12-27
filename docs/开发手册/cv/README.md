# cv 分支开发手册

> 适用范围：`My_lib/include/CV/` 与 `My_lib/src/CV/`
> 职责分工：CV 分支提供图像处理（缩放/锐化）、光流帧插值、图像哈希检索、特征检测与匹配、图像分割、图表绘制、图像 IO、相机采集与深度伪彩渲染、屏幕捕获与 GPU 加速计算后端，共 10 个子模块群、49 个公共头文件、20 个实现 .cpp（计数按 include/CV 与 src/CV 实际文件核对）。
> 手册拆分方案：每个 `.h` 模块对应一本手册，目录与源码树同构（`capture/screenshot.md` 同时覆盖 `screenshot.h` 与 `screenshot_scheme.h`）。根级入口见 [cv.md](./cv.md) 与 [error.md](./error.md)；`concepts/` 类型约束、`scaling/` 缩放、`interpolation/` 插帧、`hash/` 哈希、`algo/` 算法、`io/` 读写、`plot/` 绘图、`camera/` 相机、`capture/` 捕获、`gpu/`（含 `gpu/shaders/`）GPU 后端各成子目录。

## 1. 这个分支是什么

CV 分支解决以下几件事：

1. **图像尺寸变换**：Lanczos 上采样、CAS 自适应锐化、INTER_AREA 下采样，全程带亮度保持（`scaling/`）。
2. **帧率提升**：Farneback 光流（CPU）与块匹配光流（GPU）驱动的中间帧插值，含场景切换检测与快速运动回退（`interpolation/`、`gpu/`）。
3. **以图搜图**：aHash/dHash/pHash/颜色直方图四种感知哈希 + 汉明距离检索 + 二进制持久化数据库与 JSON 素材库（`hash/`）。
4. **特征与分割**：ORB 特征检测/描述/匹配（BF、Good、FLANN-LSH）与 Felzenszwalb 图像分割（`algo/`）。
5. **图像采集**：单目 / 双目 / 深度相机（单目与双目走 USB 后端候选 + 实测帧率验收 + 兜底回退；深度相机走 Intel RealSense SDK 四路硬件同步流，深度直出公制米）、系统截图（GDI / GDI+ / BitBlt 三方案、scheme 统一 API、全屏/指定窗口抓取）、窗口枚举（`camera/`、`capture/`）。
6. **深度伪彩渲染**：深度图 → 伪彩图的百分位裁剪（1%/99%）+ 固定量程钳制 + 近暖远冷色表 + 无效像素置黑，并把本次实际使用的区间交回调用方（`camera/depth_colormap.h`，header-only）。
7. **辅助能力**：不依赖 highgui 的 stb_image 读写、基于 OpenCV 绘图原语的轻量图表（`io/`、`plot/`）、图像容器 concept 与 RHI 零拷贝桥接（`concepts/`）。

各模块共同遵守的硬约定：

| 约定 | 说明 |
|---|---|
| 命名空间 | 全部包在 `namespace CV` 下，子模块逐级嵌套（`CV::scaling`、`CV::gpu::shaders` 等） |
| 返回值 | 除 GPU 后端与相机采集类外，处理函数一律返回 `dswy::result<T, cv_error>`（见 [error.md](./error.md)），不抛异常 |
| 错误枚举 | 统一使用 `CV::cv_error`，描述文本由 `cv_error_message()` 提供 |
| 图像容器 | 8 位 `cv::Mat` 是默认载体；泛型接口经 `ReadableImage`/`ContiguousImage` concept 约束（见 [concepts/image_concepts.md](./concepts/image_concepts.md)） |
| 颜色约定 | `cv::Mat` 按 OpenCV BGR/BGRA 语义；仅 `io/stb_image` 边界做 RGB↔BGR 转换（stb 内部是 RGB） |
| 线程池 | 相机采集（`CameraBase::start`）、哈希并行计算/检索依赖 `thread::get_pool()`，使用前必须已初始化 |
| GPU 回退 | GPU 路径失败一律可回退 CPU（`cas_sharpen` 例外：无 CPU 回退，失败返回空 Mat） |
| 路径写法 | 本手册路径一律自仓库根，如 `include/CV/scaling/lanczos.h` |

## 2. 文件清单与归属

### 对外头文件（include/CV/）

| 相对路径 | 归属模块 | 作用 |
|---|---|---|
| `include/CV/cv.h` | 聚合入口 | 引入全部常用子模块；提供 `set_num_threads`、`cuda_device_count` |
| `include/CV/error.h` | 公共错误 | `cv_error` 枚举与 `cv_error_message()` |
| `include/CV/README.md` | —（历史遗留） | 源码内模块级 README，内容较新但与实现细节存在出入，**以本手册为准**，不单独成册 |
| `include/CV/concepts/image_concepts.h` | concepts | `ReadableImage`/`ContiguousImage` concept 定义 |
| `include/CV/concepts/gpu_image.h` | concepts | `GpuImage<Pixel>`：持有 `rhi::buffer` 的图像容器 |
| `include/CV/concepts/cv_mat_adapter.h` | concepts | `CvMatAdapter` 适配器 + cv::Mat 的 static_assert 验证 |
| `include/CV/concepts/rhi_allocator.h` | concepts | `RHIBufferAllocator`（cv::MatAllocator 派生）与 `gpu_image_to_mat` |
| `include/CV/scaling/scaling_config.h` | scaling | 缩放配置 `CV::scaling::config` |
| `include/CV/scaling/lanczos.h` | scaling | Lanczos 核函数 / 上采样 / 亮度保持 |
| `include/CV/scaling/cas_sharpen.h` | scaling | CAS 锐化（CPU） |
| `include/CV/scaling/image_scaling.h` | scaling | `scale`/`scale_by_ratio`/`downscale` 的 Mat 层与模板层 |
| `include/CV/interpolation/interpolation_config.h` | interpolation | 插帧配置 `CV::interpolation::config`（10 字段） |
| `include/CV/interpolation/scene_change_detect.h` | interpolation | 场景切换检测（直方图/像素差分，header-only） |
| `include/CV/interpolation/frame_interpolation.h` | interpolation | 光流/补偿/混合/生成中间帧/插帧的 Mat 层 + 模板层 |
| `include/CV/hash/hash_types.h` | hash | `hash_value`、`hash_type`、`HashEntry`、`CombinedHash` 等 |
| `include/CV/hash/hash_algorithms.h` | hash | 四种哈希算法与 `compute_all` |
| `include/CV/hash/hash_utils.h` | hash | 汉明距离/相似度（header-only） |
| `include/CV/hash/image_hash.h` | hash | 门面头（仅聚合 include，header-only） |
| `include/CV/hash/hash_database.h` | hash | `HashDatabase`：内存索引 + 二进制持久化 |
| `include/CV/hash/hash_library.h` | hash | `HashLibrary`：素材库（JSON 元数据 + 图片归档） |
| `include/CV/algo/orb.h` | algo | `OrbDetector`、ORB 便捷函数与三种匹配 |
| `include/CV/algo/felzenszwalb.h` | algo | Felzenszwalb 图像分割与区域裁剪 |
| `include/CV/io/stb_image.h` | io | `load_image` / `save_image`（stb，不依赖 highgui） |
| `include/CV/plot/plot.h` | plot | 折线图/混淆矩阵/分布图/多图拼版数据结构与接口 |
| `include/CV/camera/camera_base.h` | camera | `CameraBase` 采集框架 + `enumerate_cameras` 设备枚举 |
| `include/CV/camera/camera_backend_utils.h` | camera | `CV::camera_backend` 打开提速/帧率验收/兜底（header-only inline） |
| `include/CV/camera/rgb_camera.h` | camera | `RgbCamera`（`Camera` 为其别名） |
| `include/CV/camera/stereo_camera.h` | camera | `StereoCamera`：拼接帧拆分 + GPU/CPU 深度 + 标定换算公制米 |
| `include/CV/camera/realsense_camera.h` | camera | `RealSenseCamera`：Intel RealSense 四路硬件同步流 + `enumerate_realsense_devices` |
| `include/CV/camera/depth_colormap.h` | camera | 深度图 → 伪彩图：百分位裁剪 + 固定量程钳制 + 近暖远冷 + 无效置黑（header-only） |
| `include/CV/camera/stereo_depth_filter.h` | camera | 视差域无效哨兵 `CV::kDisparityInvalid` 与归一化 `CV::normalize_disparity_sentinel`（header-only） |
| `include/CV/capture/com_ptr.h` | capture | RAII COM 指针（仅 `_WIN32`） |
| `include/CV/capture/screen_capture.h` | capture（历史页） | 旧 `ScreenCapture` 手册历史留档；源码头已删除，仅手册 `capture/screen_capture.md` 保留作历史参考 |
| `include/CV/capture/screenshot/screenshot_scheme.h` | capture/screenshot | `capture_scheme` 六值枚举与 `capture_scope` 抓取范围 |
| `include/CV/capture/screenshot/screenshot.h` | capture/screenshot | 统一截图 API `grab_screenshot` / `grab_screenshot_async` / `strategy_registry` |
| `include/CV/capture/screenshot_hook/screenshot_hook.h` | capture/screenshot_hook | 联合聚合统一入口：六 scheme 切换 + `grab_screenshot_with_context` + context 注入槽 |
| `include/CV/capture/window_manager.h` | capture | `WindowManager` 静态窗口枚举/查找（Win32） |
| `include/CV/gpu/compute_shaders.h` | gpu | 着色器门面：`gpu_backend_type` 枚举 + 11 个后端选择器 |
| `include/CV/gpu/gpu_backend_decl.h` | gpu | `GpuBackend`/`ComputeManager` 声明（库模式） |
| `include/CV/gpu/gpu_backend.h` | gpu | 双模式头：定义 `CV_FRAME_GPU_COMPILATION` 走 decl，否则 header-only |
| `include/CV/gpu/gpu.h` | gpu | 便捷入口（header-only inline 转发 + CPU 回退） |
| `include/CV/gpu/shaders/lanczos_upscale_shader.h` | gpu/shaders | Lanczos 放大着色器（GLSL+HLSL） |
| `include/CV/gpu/shaders/cas_sharpen_shader.h` | gpu/shaders | CAS 锐化着色器（GLSL+HLSL） |
| `include/CV/gpu/shaders/optical_flow_shader.h` | gpu/shaders | 块匹配光流：full-search + refine 两对着色器 |
| `include/CV/gpu/shaders/flow_upsample_shader.h` | gpu/shaders | 光流初值上采样：2× 版 + 倍率自适应版 |
| `include/CV/gpu/shaders/flow_median_shader.h` | gpu/shaders | rg16f 向量场 3×3 中值滤波 |
| `include/CV/gpu/shaders/flow_consistency_shader.h` | gpu/shaders | 前后向流一致性可见性图 |
| `include/CV/gpu/shaders/motion_compensate_shader.h` | gpu/shaders | 光流扭曲（含软有效性 alpha 标记） |
| `include/CV/gpu/shaders/frame_blend_shader.h` | gpu/shaders | 固定权重帧混合（含空洞填充分支） |
| `include/CV/gpu/shaders/frame_blend_occlusion_shader.h` | gpu/shaders | 遮挡感知帧混合 |
| `include/CV/gpu/shaders/stereo_depth_shader.h` | gpu/shaders | 双目 SAD 视差 + combine（仅 GLSL） |

### 实现与构建（src/CV/）

| 相对路径 | 归属模块 | 说明 |
|---|---|---|
| `src/CV/CMakeLists.txt` | 构建 | 库目标 `dswy_CV`（STATIC），列出全部参与编译的 .cpp |
| `src/CV/cv.cpp` | cv.md | `set_num_threads` 实现（转调 `cv::setNumThreads`） |
| `src/CV/scaling/lanczos.cpp` | scaling/lanczos.md | `lanczos`、`preserve_luminance` |
| `src/CV/scaling/cas_sharpen.cpp` | scaling/cas_sharpen.md | CPU CAS 实现 |
| `src/CV/scaling/image_scaling.cpp` | scaling/image_scaling.md | Mat 层 `scale`/`scale_by_ratio`/`downscale` |
| `src/CV/interpolation/frame_interpolation.cpp` | interpolation/frame_interpolation.md | Mat 层六个函数 |
| `src/CV/hash/hash_algorithms.cpp` | hash/hash_algorithms.md | 四哈希与 `compute_all` |
| `src/CV/hash/hash_database.cpp` | hash/hash_database.md | CRUD、并行检索、二进制存取 |
| `src/CV/hash/hash_library.cpp` | hash/hash_library.md | 素材库、JSON 序列化 |
| `src/CV/algo/orb.cpp` | algo/orb.md | 检测、网格筛选、三种匹配 |
| `src/CV/algo/felzenszwalb.cpp` | algo/felzenszwalb.md | 分割与区域裁剪 |
| `src/CV/io/stb_image.cpp` | io/stb_image.md | stb 实现展开单元（唯一一份 IMPLEMENTATION 宏） |
| `src/CV/plot/plot.cpp` | plot/plot.md | 渲染核心与公开接口 |
| `src/CV/camera/stereo_camera.cpp` | camera/stereo_camera.md | 双目初始化、深度线程、GPU/CPU 深度管线、标定换算 |
| `src/CV/camera/realsense_camera.cpp` | camera/realsense_camera.md | RealSense 实装 TU（找到 `realsense2` 时编入） |
| `src/CV/camera/realsense_camera_stub.cpp` | camera/realsense_camera.md | RealSense 降级 TU（未找到 `realsense2` 时编入） |
| `src/CV/capture/screen_capture.cpp` | capture/screen_capture.md（历史页） | 旧 DXGI 捕获实现已删除，手册历史页保留，源码不再引用 |
| `src/CV/capture/screenshot/screenshot_scheme.cpp` | capture/screenshot.md | 六值枚举字符串与注册表键映射 |
| `src/CV/capture/screenshot/screenshot_windows.cpp` | capture/screenshot.md | GDI / GDI+ / BitBlt 三方案实现（仅 `_WIN32`） |
| `src/CV/capture/screenshot/screenshot_unsupported.cpp` | capture/screenshot.md | 非 WIN32 软失败实现（不引 X11） |
| `src/CV/capture/screenshot_hook/screenshot_hook.cpp` | capture/screenshot_hook.md | 联合聚合入口：rhi 三值覆盖工厂 + context 注入 + 软失败门控 |
| `src/CV/gpu/gpu_backend.cpp` | gpu/gpu_backend.md | GL/DX12 两后端全部 impl、缓存、tile、push constants |

以下模块**无配套 .cpp**（header-only，手册内注明）：`error.h`、`concepts/*` 全部、`scaling/scaling_config.h`、`scaling/image_scaling.h` 模板层（Mat 层在 cpp）、`interpolation/interpolation_config.h`、`interpolation/scene_change_detect.h`、`hash/hash_types.h`、`hash/hash_utils.h`、`hash/image_hash.h`、`camera/camera_base.h`、`camera/camera_backend_utils.h`、`camera/rgb_camera.h`、`camera/depth_colormap.h`、`capture/com_ptr.h`、`capture/window_manager.h`、`gpu/compute_shaders.h`、`gpu/gpu.h`、`gpu/gpu_backend_decl.h`、`gpu/shaders/*` 全部 10 本。其中 `gpu/gpu_backend.h` 的 header-only 分支内联了 `ComputeManager`，声明的库实现由 `gpu_backend_decl.h` + `gpu_backend.cpp` 承担。

### 本手册文件

| 相对链接 | 内容 |
|---|---|
| [cv.md](./cv.md) | 聚合入口与全局函数 |
| [error.md](./error.md) | `cv_error` 全枚举 + `cv_error_message` |
| [concepts/image_concepts.md](./concepts/image_concepts.md) | 两层 concept 定义与用法 |
| [concepts/gpu_image.md](./concepts/gpu_image.md) | `GpuImage` 容器 |
| [concepts/cv_mat_adapter.md](./concepts/cv_mat_adapter.md) | `CvMatAdapter` 与 static_assert |
| [concepts/rhi_allocator.md](./concepts/rhi_allocator.md) | `RHIBufferAllocator`、`gpu_image_to_mat` |
| [scaling/scaling_config.md](./scaling/scaling_config.md) | 缩放配置字段 |
| [scaling/lanczos.md](./scaling/lanczos.md) | Lanczos 核/上采样/亮度保持 |
| [scaling/cas_sharpen.md](./scaling/cas_sharpen.md) | CPU CAS 锐化 |
| [scaling/image_scaling.md](./scaling/image_scaling.md) | scale/scale_by_ratio/downscale 双层 API |
| [interpolation/interpolation_config.md](./interpolation/interpolation_config.md) | 插帧配置 10 字段 |
| [interpolation/scene_change_detect.md](./interpolation/scene_change_detect.md) | 两个场景切换检测 |
| [interpolation/frame_interpolation.md](./interpolation/frame_interpolation.md) | 光流插帧 Mat 层 + 模板层 |
| [hash/hash_types.md](./hash/hash_types.md) | 哈希类型与读写辅助 |
| [hash/hash_algorithms.md](./hash/hash_algorithms.md) | 四种哈希算法 |
| [hash/hash_utils.md](./hash/hash_utils.md) | 距离与相似度 |
| [hash/image_hash.md](./hash/image_hash.md) | 门面头 |
| [hash/hash_database.md](./hash/hash_database.md) | `HashDatabase` |
| [hash/hash_library.md](./hash/hash_library.md) | `HashLibrary` |
| [algo/orb.md](./algo/orb.md) | `OrbDetector` 与匹配 |
| [algo/felzenszwalb.md](./algo/felzenszwalb.md) | 图像分割 |
| [io/stb_image.md](./io/stb_image.md) | 图像读写 |
| [plot/plot.md](./plot/plot.md) | 图表绘制 |
| [camera/camera_base.md](./camera/camera_base.md) | `CameraBase` + `enumerate_cameras` |
| [camera/camera_backend_utils.md](./camera/camera_backend_utils.md) | 后端打开工具 |
| [camera/rgb_camera.md](./camera/rgb_camera.md) | `RgbCamera` |
| [camera/stereo_camera.md](./camera/stereo_camera.md) | `StereoCamera` + 标定换算公制米 |
| [camera/realsense_camera.md](./camera/realsense_camera.md) | `RealSenseCamera` + 四路流与对齐 |
| [camera/depth_colormap.md](./camera/depth_colormap.md) | 深度伪彩渲染：百分位裁剪 + 近暖远冷 |
| [camera/stereo_depth_filter.md](./camera/stereo_depth_filter.md) | 视差域无效哨兵与归一化 |
| [capture/com_ptr.md](./capture/com_ptr.md) | `ComPtr` |
| [capture/screen_capture.md](./capture/screen_capture.md) | 旧 `ScreenCapture`（历史页，源码已删，仅作参考） |
| [capture/screenshot.md](./capture/screenshot.md) | 系统截图统一 API（GDI / GDI+ / BitBlt、scheme、全屏/窗口抓取） |
| [capture/screenshot_hook.md](./capture/screenshot_hook.md) | 联合聚合统一入口（六 scheme 切换、rhi present 抓帧、context 注入） |
| [capture/window_manager.md](./capture/window_manager.md) | `WindowManager` |
| [gpu/compute_shaders.md](./gpu/compute_shaders.md) | 后端枚举与着色器选择器 |
| [gpu/gpu_backend_decl.md](./gpu/gpu_backend_decl.md) | 两各类声明（库模式） |
| [gpu/gpu_backend.md](./gpu/gpu_backend.md) | 编译模式双身份头 + 后端实现要点 |
| [gpu/gpu.md](./gpu/gpu.md) | 便捷入口 |
| [gpu/shaders/lanczos_upscale_shader.md](./gpu/shaders/lanczos_upscale_shader.md) | 放大着色器 |
| [gpu/shaders/cas_sharpen_shader.md](./gpu/shaders/cas_sharpen_shader.md) | 锐化着色器 |
| [gpu/shaders/optical_flow_shader.md](./gpu/shaders/optical_flow_shader.md) | 光流着色器对 |
| [gpu/shaders/flow_upsample_shader.md](./gpu/shaders/flow_upsample_shader.md) | 光流上采样着色器对 |
| [gpu/shaders/flow_median_shader.md](./gpu/shaders/flow_median_shader.md) | 中值滤波着色器 |
| [gpu/shaders/flow_consistency_shader.md](./gpu/shaders/flow_consistency_shader.md) | 一致性可见性着色器 |
| [gpu/shaders/motion_compensate_shader.md](./gpu/shaders/motion_compensate_shader.md) | 扭曲着色器 |
| [gpu/shaders/frame_blend_shader.md](./gpu/shaders/frame_blend_shader.md) | 混合着色器 |
| [gpu/shaders/frame_blend_occlusion_shader.md](./gpu/shaders/frame_blend_occlusion_shader.md) | 遮挡混合着色器 |
| [gpu/shaders/stereo_depth_shader.md](./gpu/shaders/stereo_depth_shader.md) | 双目深度着色器 |

## 3. 文件引入方式

聚合入口 `cv.h` 的内部引入树（只列一级）：

```text
include/CV/cv.h
├── #include "concepts/image_concepts.h"    → include/CV/concepts/image_concepts.h（concept 定义）
├── #include "scaling/image_scaling.h"      → include/CV/scaling/image_scaling.h
│   ├── #include "CV/scaling/scaling_config.h"
│   ├── #include "CV/scaling/lanczos.h"
│   ├── #include "CV/scaling/cas_sharpen.h"
│   └── #include "CV/concepts/image_concepts.h"
├── #include "interpolation/frame_interpolation.h" → include/CV/interpolation/frame_interpolation.h
│   ├── #include "../../dswy/result.hpp"   → include/dswy/result.hpp（返回值包装）
│   ├── #include "../error.h"               → include/CV/error.h
│   ├── #include "../concepts/image_concepts.h"
│   ├── #include "interpolation_config.h"
│   └── #include "scene_change_detect.h"
├── #include "interpolation/scene_change_detect.h"
├── #include "hash/hash_types.h"            → include/CV/hash/hash_types.h（依赖 ../../id/uid.hpp）
├── #include "hash/hash_database.h"
├── #include "hash/hash_library.h"          → 依赖 <nlohmann/json.hpp>
├── #include "algo/felzenszwalb.h"
├── #include "io/stb_image.h"
├── #include "plot/plot.h"
├── #include "camera/rgb_camera.h"          → 经 camera_base.h 传递 camera_backend_utils.h
└── #include "error.h"
```

`cv.h` **不引入** `gpu/*`、`capture/*` 与 `camera/depth_colormap.h`：GPU 便捷入口、屏幕捕获与深度伪彩需显式包含。

用户侧引入：

```cpp
#include "CV/cv.h"                       // 缩放 / 插帧 / 哈希 / Felzenszwalb / IO / plot / RgbCamera

#include "CV/gpu/gpu.h"                  // GPU 便捷入口（upscale / cas_sharpen / interpolate_frame(s)）
#include "CV/algo/orb.h"                 // cv.h 未含 orb.h，用 ORB 需单独引入
#include "CV/camera/stereo_camera.h"     // cv.h 未含 stereo_camera.h，用双目需单独引入
#include "CV/camera/realsense_camera.h"  // cv.h 未含 realsense_camera.h，用 RealSense 需单独引入
#include "CV/camera/depth_colormap.h"    // cv.h 未含 depth_colormap.h，做深度伪彩需单独引入（header-only）
#include "CV/capture/screenshot/screenshot.h"  // 系统截图统一 API（GDI/GDI+/BitBlt，scheme 驱动）
#include "CV/capture/window_manager.h"         // 窗口枚举（Windows）
```

## 4. 公共约定

| 项 | 定义位置 | 说明 |
|---|---|---|
| 返回值包装 | `include/dswy/result.hpp` | `dswy::result<T, E>`：`result::success(v)` / `result::failure(e, msg)`；查询 `ok()`、`explicit operator bool`、`value()`、`value_or(d)`、`error()`、`message()`。`result<void, E>` 无 value 侧 |
| 错误枚举 | `include/CV/error.h` | `CV::cv_error`：`success=0`、`empty_input`、`invalid_param`、`gpu_failure`、`device_not_found`、`io_failure`、`not_initialized`、`already_initialized`、`platform_unsupported`；描述函数 `CV::cv_error_message(cv_error)` 返回中文 `const char*`。全表见 [error.md](./error.md) |
| 未使用的枚举值 | `include/CV/error.h` | `device_not_found`、`not_initialized`、`already_initialized` 在当前 CV 源码中由 API 声明但不作为返回值出现（相机类失败返回 `bool`），检索到时应按"平台/状态类错误"理解 |
| 日志 | `include/message/print.hpp` | 各模块经 `print(MES::_err/_war/_log/_inf, ...)` 输出；失败路径普遍带日志，返回值不重复承载文本（`result::message()` 为准） |
| 线程池 | `include/thread/pool.hpp` | `thread::get_pool()`；`hash` 的 `compute_all`/相似检索、`CameraBase::start` 依赖。使用前必须已初始化（`init()` / `shut_down()`） |
| 相机内参 | `include/CV/camera/camera_base.h` | `CV::CameraIntrinsics`（`fx`/`fy`/`cx`/`cy`/`width`/`height` + `valid()`），针孔模型、像素单位。`StereoCamera` 与 `RealSenseCamera` 共用。与 engine 侧 `engine::core::camera_intrinsics` 由 `include/engine/core/depth_backproject_cv.h` 的具名函数 `to_engine_intrinsics` / `to_cv_intrinsics` 互转，改一侧必须同步另一侧 |
| 深度单位 | `include/CV/camera/camera_base.h` | `CV::DepthUnit`（`disparity` / `meters`）。双目默认内置名义标定返 `meters`（无效 `0.0f`，判据 `z > 0`），`set_calibration` 传全 0 退回 `disparity`（无效 `-1000.0f`）；RealSense 恒 `meters`。消费方**必须先读 `depth_unit()` 再解释像素值**，不要硬编码哨兵 |
| 相机预览扩展点 | `include/CV/camera/camera_base.h` | protected virtual `on_preview()`，每帧在缓存交换之后调用。默认实现逐字等于改造前的单窗 imshow 块（含 ESC 关窗）。覆写方需自行加锁读缓存；单通道图贴 `CV_8UC3` 画布前须转三通道 |
| 线程数 | `include/CV/cv.h` + `src/CV/cv.cpp` | `CV::set_num_threads(n)` 转调 OpenCV；`n<=0` 或 `n>=CPU 数` 时取满 CPU 数 |
| CUDA 设备数 | `include/CV/cv.h` | `CV::cuda_device_count()` 当前恒返回 `0`（未接入 CUDA） |
| UID | `include/id/uid.hpp` | `uid::UID`，`hash` 模块的条目主键；持久化时按 `long long` 落盘 |
| RHI | `include/rhi/*` | GPU 后端与零拷贝桥接的底座；`rhi::buffer`、`rhi::texture`、`rhi::compute_shader_dispatcher`、`rhi::backend_registry` |
| 平台隔离 | 各头文件 | `capture/com_ptr.h`、`capture/screenshot/screenshot_windows.cpp`、`camera` 的 MF 预筛、`gpu` 的 DX12 路径全部包在 `_WIN32` 门禁；非 WIN32 编入 `screenshot_unsupported.cpp`（接口存在、返回 unsupported、不引 X11） |
| GPU 着色器常量约定 | `include/CV/gpu/shaders/*` | GLSL uniform 命名 `push_constant_1_N`，全 int（float 以 uint32 位表示），N 与 HLSL cbuffer b0 字段顺序严格一致，GL/DX12 共用同一套 `make_xxx_push_constants` |

## 5. 最小开始

构建与链接（`src/CV/CMakeLists.txt`）：

```cmake
# 库目标：三段结构（变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区）
# 规范入口 dswy_add_library(NAME CV TYPE STATIC SOURCES ... DEPENDS message rhi)
# 产出 dswy_CV 目标与 mylib_CV 兼容别名；依赖统一走 dswy_* 目标名。
dswy_add_library(NAME CV TYPE STATIC SOURCES ${DSWY_CV_SOURCES} DEPENDS message rhi)
# OpenCV 与 nlohmann_json 均 QUIET 探测：找到时 DSWY_CV_HAS_OPENCV=1，
# 未找到时 DSWY_CV_HAS_OPENCV=0（截图库以 PUBLIC 编译定义下发，
# MYLIB_CV_HAS_OPENCV 旧名同步兼容）。
if(DSWY_CV_HAS_OPENCV)
    target_link_libraries(dswy_CV PUBLIC ${OpenCV_LIBS})
endif()
# RealSense：CONFIG QUIET 探测，找到则 DSWY_HAS_REALSENSE=ON 并链 realsense2::realsense2，
# 编入 camera/realsense_camera.cpp；未找到则 DSWY_HAS_REALSENSE=OFF，编入
# camera/realsense_camera_stub.cpp（方法返回 false）。两个 TU 互斥，绝不同时编入。
# DSWY_HAS_REALSENSE=1 与旧名 MYLIB_HAS_REALSENSE=1 同时下发。
if(DSWY_HAS_REALSENSE)
    target_link_libraries(dswy_CV PUBLIC realsense2::realsense2)
endif()
# Windows 额外链接：d3d11 dxgi mfplat mfuuid mf（相机枚举与屏幕捕获）
```

最小可运行示例（缩放 + 哈希检索）：

```cpp
#include "CV/cv.h"                 // ① 聚合入口
#include <opencv2/imgproc.hpp>     // 仅测试用：造一张输入图
#include <cstdio>

int main() {
    CV::set_num_threads(4);                                   // ② 可选：限制 OpenCV 线程数

    cv::Mat img = cv::Mat::zeros(480, 640, CV_8UC3);          // ③ 构造输入（演示用）
    cv::rectangle(img, {50, 50}, {300, 250}, {0, 255, 0}, -1);

    auto scaled = CV::scaling::scale(img, 1280, 720);         // ④ Lanczos 放大 + 亮度保持
    if (!scaled.ok()) {
        std::printf("缩放失败: %s\n", CV::cv_error_message(scaled.error()));
        return 1;
    }
    std::printf("放大后: %dx%d\n",                           // ⑤ 预期输出
                scaled.value().cols, scaled.value().rows);    //    放大后: 1280x720

    CV::hash::HashDatabase db("demo");                        // ⑥ 建库（落盘 res/hash_data/demo）
    auto id = db.add(scaled.value());
    auto hits = db.find_similar(img, 5, CV::hash::hash_type::perceptual);
    std::printf("检索命中 %zu 条\n", hits.size());            // ⑦ 预期输出：检索命中 1 条

    db.save();                                                 // ⑧ 持久化 entries.dat
    return 0;
}
```

易错点：

> ⚠️ `CV::scaling::scale` 有两个重载：`cv::Mat` 层（`src/CV/scaling/image_scaling.cpp`）和 concept 模板层（`image_scaling.h` 内联）。传 `cv::Mat` 时走 Mat 层，**空 Mat 返回 `empty_input`**；模板层不校验 `channels()`，非 3/4 通道元素类型会在 `image_to_mat` 处按 `cv::Vec3b` 分支强转。

> ⚠️ GPU 便捷入口 `CV::gpu::cas_sharpen` **没有 CPU 回退**，失败返回空 `cv::Mat`；`upscale` / `upscale_by_ratio` / `interpolate_frames` 才有回退（见 [gpu/gpu.md](./gpu/gpu.md)）。

> ⚠️ `HashDatabase` / `HashLibrary` 的构造会立即读盘并 `fs::create_directories`，落盘根目录取 `file::get_executable_path().parent_path()/res/hash_data/<name>`，不是当前工作目录。

> ⚠️ `CameraBase::start()` 与 `compute_all` 依赖线程池已初始化；未初始化时 `start()` 返回 false 并打错误日志。

最小可运行示例（RealSense 取深度）：

```cpp
#include "CV/camera/realsense_camera.h"
#include "thread/pool.hpp"
#include <opencv2/imgproc.hpp>
#include <cstdio>

int main() {
    thread::get_pool().init(4);                                   // ① 采集循环依赖线程池

    const auto serials = CV::enumerate_realsense_devices();       // ② 索引口径的权威来源
    if (serials.empty()) {
        std::puts("无 RealSense 设备（或本构建降级为 stub）");
        thread::get_pool().shut_down();
        return 0;
    }

    CV::RealSenseCamera cam;
    if (!cam.init(serials.front(), 30, false)) {                  // ③ 序列号打开（索引不稳定）
        std::puts("初始化失败（日志会点名失败流）");
        thread::get_pool().shut_down();
        return 1;
    }
    cam.start();                                                  // ④ 提交采集循环

    cv::Mat depth;
    for (int i = 0; i < 60 && !cam.get_depth_image(depth); ++i)   // ⑤ 等首帧深度
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    if (!depth.empty()) {
        std::printf("深度 %dx%d 单位米 深度比例 %.6f\n",           // ⑥ 预期输出
                    depth.cols, depth.rows, cam.depth_scale());    //    深度 640x480 单位米 深度比例 0.001000
    }

    cam.stop();
    thread::get_pool().shut_down();
    return 0;
}
```

最小可运行示例（双目取公制深度）：

```cpp
#include "CV/camera/stereo_camera.h"
#include "thread/pool.hpp"
#include <opencv2/imgproc.hpp>
#include <cstdio>

int main() {
    thread::get_pool().init(4);

    CV::StereoCamera cam;
    if (!cam.init(0)) {                                           // ① 默认单目 640×480 + 自动布局
        std::puts("双目初始化失败");
        thread::get_pool().shut_down();
        return 1;
    }
    cam.start();

    cv::Mat depth;
    for (int i = 0; i < 60 && !cam.get_depth_image(depth); ++i)   // ② 深度异步产出，前几帧为空
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    if (!depth.empty()) {
        // ③ 判据随 depth_unit() 切换：默认内置名义标定 → 米制，用 z > 0
        const bool meters = (cam.depth_unit() == CV::DepthUnit::meters);
        const cv::Mat valid = meters ? (depth > 0.0f) : (depth > -999.f);
        double lo = 0.0, hi = 0.0;
        cv::minMaxLoc(depth, &lo, &hi, nullptr, nullptr, valid);
        std::printf("深度范围 %.2f..%.2f %s\n", lo, hi, meters ? "m" : "px");
    }

    cam.stop();
    thread::get_pool().shut_down();
    return 0;
}
```

易错点：

> ⚠️ **highgui 窗口标题的中文显示（Windows）**：`cv::namedWindow` / `cv::imshow` / `cv::createTrackbar` 的标题字符串在 Win32 后端直接传给 `CreateWindowA`（OpenCV 4.12 `modules/highgui/src/window_w32.cpp` L1066，工程未定义 `UNICODE`），按**系统 ANSI 代码页**解释——简中 Windows 即 GBK/CP936。本仓库统一 `/utf-8` 编译（根 `CMakeLists.txt`），字面量字节是 UTF-8，直接传中文标题会**乱码**。正确做法：传入 HighGUI 前把 UTF-8 转成本地代码页（`MultiByteToWideChar(CP_UTF8,…) → WideCharToMultiByte(CP_ACP,…)`），且同一窗口的 `namedWindow`/`imshow`/`destroyWindow` 必须使用**同一个转换后字符串**（窗口身份键一致，否则窗口重复创建/销毁失败）；`createTrackbar` 标题同理。Linux GTK 后端原生 UTF-8，无需转换。参考实现：`examples/yolov8_demo/run_yolov8.cpp` 的 `win_title_to_ansi`。注意与 `cv::putText` 中文绘制（Hershey 不支持非 ASCII，见 §7 plot 行）区分——那是另一问题，需 FreeType/自绘。

## 6. 模块分工速查

| 能力 | 模块 | 入口 API | 详见 |
|---|---|---|---|
| 按尺寸/比例放大 + 锐化 | scaling | `CV::scaling::scale`、`scale_by_ratio` | [scaling/image_scaling.md](./scaling/image_scaling.md) |
| 下采样（INTER_AREA） | scaling | `CV::scaling::downscale` | 同上 |
| 纯锐化 | scaling | `CV::scaling::cas_sharpen` | [scaling/cas_sharpen.md](./scaling/cas_sharpen.md) |
| 插帧（CPU） | interpolation | `CV::interpolation::interpolate`、`generate_intermediate` | [interpolation/frame_interpolation.md](./interpolation/frame_interpolation.md) |
| 自适应倍率插帧 | interpolation | `CV::interpolation::interpolate_adaptive` | 同上 |
| 场景切换判定 | interpolation | `detect_scene_change` / `detect_scene_change_fast` | [interpolation/scene_change_detect.md](./interpolation/scene_change_detect.md) |
| 以图搜图 | hash | `HashDatabase::find_similar/find_combined`、`HashLibrary::search` | [hash/hash_database.md](./hash/hash_database.md)、[hash/hash_library.md](./hash/hash_library.md) |
| 算一张图的所有哈希 | hash | `CV::hash::compute_all` | [hash/hash_algorithms.md](./hash/hash_algorithms.md) |
| ORB 特征与匹配 | algo | `OrbDetector::detect_and_compute`、`orb_match_good` | [algo/orb.md](./algo/orb.md) |
| 图像分割（超像素） | algo | `CV::algo::felzenszwalb` | [algo/felzenszwalb.md](./algo/felzenszwalb.md) |
| 图像读写（免 highgui） | io | `CV::io::load_image` / `save_image` | [io/stb_image.md](./io/stb_image.md) |
| 训练图表 | plot | `draw_line_chart` / `draw_confusion_matrix` / `draw_dataset_distribution` / `draw_charts` | [plot/plot.md](./plot/plot.md) |
| 单目采集 | camera | `CV::RgbCamera`（别名 `CV::Camera`） | [camera/rgb_camera.md](./camera/rgb_camera.md) |
| 双目 + 深度 | camera | `CV::StereoCamera`（标定换算公制米） | [camera/stereo_camera.md](./camera/stereo_camera.md) |
| 深度相机 RealSense | camera | `CV::RealSenseCamera`、`CV::enumerate_realsense_devices` | [camera/realsense_camera.md](./camera/realsense_camera.md) |
| 枚举相机 | camera | `CV::enumerate_cameras` | [camera/camera_base.md](./camera/camera_base.md) |
| 深度伪彩渲染 | camera | `CV::depth_to_colormap`、`CV::depth_range_percentile` | [camera/depth_colormap.md](./camera/depth_colormap.md) |
| 系统截图（GDI/GDI+/BitBlt） | capture/screenshot | `CV::capture::screenshot::grab_screenshot` | [capture/screenshot.md](./capture/screenshot.md) |
| 联合截图（六 scheme 切换） | capture/screenshot_hook | `CV::capture::screenshot_hook::grab_screenshot` / `grab_screenshot_with_context` | [capture/screenshot_hook.md](./capture/screenshot_hook.md) |
| 屏幕捕获（旧，已删实现） | capture | `CV::capture::ScreenCapture` | [capture/screen_capture.md](./capture/screen_capture.md)（历史页） |
| 窗口查找 | capture | `CV::capture::WindowManager` | [capture/window_manager.md](./capture/window_manager.md) |
| GPU 加速放大/锐化/插帧 | gpu | `CV::gpu::initialize` + `upscale`/`cas_sharpen`/`interpolate_frames` | [gpu/gpu.md](./gpu/gpu.md)、[gpu/gpu_backend.md](./gpu/gpu_backend.md) |
| GPU 光流（中间表示，非公开入口） | gpu | `GpuBackend::compute_optical_flow` | [gpu/gpu_backend.md](./gpu/gpu_backend.md) §4.4 |
| GPU 图像容器 | concepts | `CV::GpuImage<Pixel>` | [concepts/gpu_image.md](./concepts/gpu_image.md) |

## 7. 依赖与平台

```text
dswy_CV (STATIC)
├── dswy_message        （日志 print）
├── dswy_rhi            （GPU 后端、纹理/缓冲、DX12 staging）
├── OpenCV 4.x           （QUIET 探测；核心依赖：core/imgproc/features2d/videoio/highgui）
├── realsense2           （CONFIG QUIET 探测；仅 RealSenseCamera。未找到时编入 stub TU，类符号照常存在但所有方法返回 false）
├── nlohmann_json        （QUIET 探测；仅 hash/hash_library 需要）
├── thread::pool         （include/thread/pool.hpp，来自 DSWY 其他分支）
├── file::path           （include/file/path.hpp，hash 落盘定位可执行目录）
├── id::uid              （include/id/uid.hpp，hash 主键）
├── runtime::memory      （buffer_pool.hpp，StereoCamera 中间缓冲池）
├── dswy_cv_screenshot （独立 STATIC 库：GDI/GDI+/BitBlt 系统截图，显式链 runtime/runtime_memory/runtime_registry）
├── dswy_rhi_hook （T2 独立 STATIC 库：present 抓帧钩子，显式链 runtime/runtime_memory/runtime_registry）
├── dswy_cv_screenshot_hook （T3 联合聚合 STATIC 库：聚合 cv_screenshot + rhi_hook + runtime 三库，覆盖 rhi 三值工厂）
├── stb_image / stb_image_write （include/stb_image.h，仅 io/stb_image.cpp 展开实现）
└── Windows 系统库：d3d11、dxgi、mfplat、mfuuid、mf、gdiplus、user32、gdi32
```

| 平台 | 模块 | 实现方式 / 限制 |
|---|---|---|
| Windows | capture 系统截图 | `dswy_cv_screenshot`：GDI/GDI+/BitBlt 三方案 + scheme 统一 API；全屏/指定窗口抓取，窗口路径 PrintWindow/窗口 DC 直取（黑屏软失败） |
| Windows | capture 联合截图 | `dswy_cv_screenshot_hook`：同一 API 六 scheme 切换，dx12/opengl/vk 经 rhi present 钩子抓帧转 BGR；关闭态 rhi 三值软失败 |
| Windows | camera 枚举 | MF 预筛（`MFEnumDeviceSources`）+ DSHOW 优先 + CAP_ANY 兜底；`enumerate_cameras` 单索引 3s 超时保险 |
| Windows | camera 打开 | MSMF 提速：`_putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0")`，须在任何 `VideoCapture` 前 |
| Windows | camera RealSense | 四路流（彩色 BGR8 / 深度 Z16 / IR1 Y8 / IR2 Y8）走 librealsense2。`realsense2` 是 **SHARED** 库，`realsense2.dll` 需随 exe 部署（本仓库 vcpkg AppLocal 已生效）。需 USB3 才可能四路同开 640×480@30 |
| 全平台 | camera RealSense | 无平台分支，SDK 支持处即可用；未找到 SDK 时 `src/CV/CMakeLists.txt` 自动降级为 `realsense_camera_stub.cpp`，消费方无需 `#if`。真机行为（四路协商、align 后 IR 帧是否保留、depth_scale 实测值）已于 2026-12-05 在 D435i（序列号 109622072395，固件 5.15.1）实测通过，见 [camera/realsense_camera.md](./camera/realsense_camera.md) §8 |
| 全平台 | camera 深度单位 | 双目默认内置 HBVCAM-W2280U3-2 V22 规格推算的**名义标定**（非实测），默认输出公制米；生产前须实测覆盖。米制值域无上界，伪彩需百分位裁剪（`include/CV/camera/depth_colormap.h`，见 [camera/depth_colormap.md](./camera/depth_colormap.md)） |
| Windows | capture（旧） | 旧 DXGI Desktop Duplication 实现已删除；`WindowManager` 仍依赖 Win32 `EnumWindows`/`FindWindowA`（头文件无条件 include `<windows.h>`） |
| Windows | gpu | DX12 优先（`select_backend`），`TypedUAVLoadAdditionalFormats` 不支持时金字塔层数强制为 1、遮挡混合与中值批跳过 |
| Windows | highgui 窗口标题 | 中文标题须先 UTF-8→ACP 转码（`CreateWindowA` 按 CP_ACP 解释），见 §5 易错点 |
| Linux/macOS | camera | 后端候选仅 `CAP_ANY`；无 MF 预筛（`count_video_inputs_win_mf()` 返回 0，不收缩探测上界） |
| Linux/macOS | capture | `com_ptr.h` 整体被 `#ifdef _WIN32` 排除；`screenshot_unsupported.cpp` 提供接口软失败（不引 X11）；`window_manager.h` 无平台保护，在非 Windows 下不可编译 |
| Linux/macOS | gpu | 仅 OpenGL 后端可用（`is_dx12_available()` 恒 false）；`occlusion_aware` 被 GL 路径忽略 |
| 全平台 | plot | Hershey 字体不支持非 ASCII，中文标题/标签被忽略或以序号代替（带警告） |
| 全平台 | hash | 无平台分支；`color_hist_hash` 的位打包方式在 64 位内循环写入（实现细节见其手册） |

## 8. 手册使用建议

1. **快速上手**：先读本文件 §5 最小开始，再按能力跳读对应模块手册的 §1 模块定位 + §5/§7 示例（`scaling/image_scaling.md`、`hash/hash_database.md`、`algo/orb.md`、`camera/rgb_camera.md`）。
2. **查 API 与参数**：直接看各模块手册 §3 类型定义与 §4 API 参考；跨模块共享的配置结构在 `scaling/scaling_config.md` 与 `interpolation/interpolation_config.md`，两份配置的字段被 GPU 后端完全消费。
3. **排错**：先看 [error.md](./error.md) 的错误码全表与"典型触发场景"列；GPU 问题查 [gpu/gpu_backend.md](./gpu/gpu_backend.md) §5（后端选择、`TypedUAVLoadAdditionalFormats` 门控、tile 与缓存）；相机问题查 [camera/camera_backend_utils.md](./camera/camera_backend_utils.md) §5（帧率验收、MJPG、MSMF 提速）与 [camera/camera_base.md](./camera/camera_base.md) §5（枚举超时与预筛）。
4. **着色器参数改动**：任何 shader push constant 变更须同步三处——`gpu/shaders/*.h` 的 GLSL `push_constant_1_N` 与 HLSL cbuffer 字段顺序、`gpu_backend.cpp` 的 `make_xxx_push_constants`、调用点参数；GL/DX12 共用同一构造，序号错位不会报错只会静默取错值。

## 9. 兼容宏、导出宏与调试环境键

所有公共头统一为三段结构（头文件声明区 -> 变量别名向后兼容区 -> 正文要求合规区），声明区包含 `include/config.hpp` 并取得 `DSWY_API`；非 inline 公开函数与公开类补 `DSWY_API`，header-only inline/模板按导出需要处理。`MYLIB_API` 旧别名保留在 `include/config.hpp` 与各头别名区。

| 项 | 规范名 | 旧名兼容 | 说明 |
|---|---|---|---|
| 导出宏 | `DSWY_API`（`include/config.hpp`） | `MYLIB_API` | 静态构建为空；动态库按 `DSWY_EXPORTS` / 平台决定 |
| OpenCV 存在性 | `DSWY_CV_HAS_OPENCV`（0/1） | `MYLIB_CV_HAS_OPENCV` | CMake 以 PUBLIC 编译定义下发；`screenshot.h` 声明区归一化旧输入 |
| RealSense 存在性 | `DSWY_HAS_REALSENSE`（找到 SDK 时 =1） | `MYLIB_HAS_REALSENSE` | CMake 同时下发两个宏；`realsense_camera.h` 别名区互通 |
| Census 诊断开关 | 环境键 `DSWY_CENSUS_DIAG` | `MYLIB_CENSUS_DIAG` | 首个字符为 1 打开；规范键未设置或为空时回退旧键 |
| Census 打点间隔 | 环境键 `DSWY_CENSUS_DIAG_EVERY` | `MYLIB_CENSUS_DIAG_EVERY` | 正整数 N，默认 30 |
| 截图测试输出目录 | 环境键 `DSWY_SCREENSHOT_TEST_OUTPUT` | `MYLIB_SCREENSHOT_TEST_OUTPUT` | CTest 下发；测试经 `dswy::debug::env_on` 读取 |
| 调试层开关 | `DSWY_DEBUG_LAYER` | `MYLIB_DEBUG_LAYER` | 见 debug 手册；`RHI_HOOK_ENABLE` 由其派生 |

三个环境键统合登记在 `include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake`，运行期由 `include/debug/env.hpp` 的 `dswy::debug::env_on` 读取（优先 `DSWY_` 键，未设置或空值时显式回退同名 `MYLIB_` 键）。错误返回类型统一为 `dswy::result<T, cv_error>`（`include/dswy/result.hpp`），`mylib::result` / `mylib::error_code` 仅作旧调用方别名保留。

## 10. 测试与回归

- 聚合目标：`test_cv` 覆盖 `tests/cv` 下全部（含条件）测试目标；`cmake --build build --config <cfg> --target test_cv`。
- 测试框架：全部为 `debug::test`（`DEBUG_TEST` / `DEBUG_EXPECT_*` / `DEBUG_ASSERT_*` + `init` / `run_all_tests`），每文件一个目标并注册 CTest。
- 输出路径：根级测试落 `build/tests/<Release|Debug>/cv/`；`capture/` 源落 `build/tests/<Release|Debug>/cv/capture/`；`camera/` 源落 `build/tests/<Release|Debug>/cv/camera/`。
- CTest 示例：`ctest --test-dir build -C <cfg> -R "test_cv_|test_camera_base_loop" --output-on-failure`。
- 手动真机探针 `realsense_probe` 位于 `tests/manual/`，不注册 CTest，输出 `build/tests/<cfg>/cv/realsense_probe.exe`。

| 测试目标 | 源 | 覆盖 | 输出目录 |
|---|---|---|---|
| `test_cv_scaling` | `tests/cv/test_cv_scaling.cpp` | 缩放 / Lanczos / CAS | cv |
| `test_cv_hash` | `tests/cv/test_cv_hash.cpp` | 哈希算法 / 数据库 CRUD | cv |
| `test_cv_interpolation` | `tests/cv/test_cv_interpolation.cpp` | 场景切换 / 空输入 | cv |
| `test_cv_algo` | `tests/cv/test_cv_algo.cpp` | Felzenszwalb 分割 | cv |
| `test_cv_orb` | `tests/cv/test_cv_orb.cpp` | ORB 检测 / 匹配 / 实例复用 / 错误路径 | cv |
| `test_cv_io` | `tests/cv/test_cv_io.cpp` | stb_image IO | cv |
| `test_cv_plot` | `tests/cv/test_cv_plot.cpp` | 图表绘制 / 落盘 | cv |
| `test_cv_depth_colormap` | `tests/cv/test_cv_depth_colormap.cpp` | 深度伪彩 / 裁剪 | cv |
| `test_cv_stereo_depth` | `tests/cv/test_cv_stereo_depth.cpp` | 视差无效哨兵 / 归一化 | cv |
| `test_cv_realsense_camera` | `tests/cv/test_cv_realsense_camera.cpp` | RealSense 纯函数 / 枚举 / 无设备软跳过 | cv |
| `test_cv_stereo_calibration` | `tests/cv/test_cv_stereo_calibration.cpp` | 标定结构与米制换算 | cv |
| `test_cv_stereo_rectify` | `tests/cv/test_cv_stereo_rectify.cpp` | 极线校正 / remap | cv |
| `test_cv_stereo_census` | `tests/cv/test_cv_stereo_census.cpp` | Census GPU/CPU 对拍（需 GL 上下文） | cv |
| `test_cv_stereo_depth_census` | `tests/cv/test_cv_stereo_depth_census.cpp` | Census + Hamming 对拍（需 GL 上下文） | cv |
| `test_cv_stereo_depth_mapping` | `tests/cv/test_cv_stereo_depth_mapping.cpp` | 深度参数兼容映射 | cv |
| `test_cv_stereo_c2_fallback` | `tests/cv/test_cv_stereo_c2_fallback.cpp` | SAD 回退路径对拍（需 GL 上下文） | cv |
| `test_cv_config` | `tests/cv/test_cv_config.cpp` | 宏别名 / result 类型别名 / 环境键优先级与回退 / CV/gpu/gpu.h 转发层 | cv |
| `test_cv_gpu_header` | `tests/cv/test_cv_gpu_header.cpp` | CV/gpu/gpu_backend.h 默认 header-only 分支类型与成员签名编译覆盖 | cv |
| `test_camera_base_loop` | `tests/cv/camera/test_camera_base_loop.cpp` | CameraBase 采集线程异常与 stop 超时 | cv/camera |
| `test_cv_screenshot` | `tests/cv/capture/test_cv_screenshot.cpp` | 系统截图统一 API / 软失败 / 异步守卫 | cv/capture |
| `test_cv_screenshot_hook` | `tests/cv/capture/test_cv_screenshot_hook.cpp` | 联合聚合库六 scheme / context 注入 | cv/capture |

腐化测试处置：删除 `tests/cv/test_cv_camera_upscale.cpp`、`tests/cv/test_cv_camera_interpolation.cpp`、`tests/cv/test_cv_stereo_camera.cpp` 及 `tests/cv/camera_probe.h`——三者是需本地摄像头与人工按 ESC 退出的交互式 GUI demo，已以 DISABLED 摘出 CTest 但仍污染聚合构建，按 STANDARDS §4.2 / §4.6 摘除源文件、目标、CTest 与文档引用；`test_cv_orb.cpp` 从交互式摄像头演示改写为确定性 `debug::test` 用例。

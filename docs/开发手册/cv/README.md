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
│   └── orb.h/.cpp           # ORB 特征检测（OrbDetector）与匹配（BF/Good/FLANN）
├── gpu/                     # GPU 加速后端
│   ├── shaders/             # 着色器按文件拆分（namespace CV::gpu::shaders，k_ 前缀常量，AI 神经网络风格文档头）
│   │   ├── lanczos_upscale_shader.h   # Lanczos 放大（GLSL+HLSL）
│   │   ├── cas_sharpen_shader.h       # CAS 锐化（GLSL+HLSL）
│   │   ├── optical_flow_shader.h      # 光流法（GLSL+HLSL）
│   │   ├── motion_compensate_shader.h # 运动补偿（GLSL+HLSL）
│   │   ├── frame_blend_shader.h       # 帧混合（GLSL+HLSL）
│   │   └── stereo_depth_shader.h      # 双目深度 SAD 块匹配（GL，tile 16×16 + 共享内存）
│   ├── compute_shaders.h    # 门面：gpu_backend_type 枚举 + get_xxx_shader 选择器转发（对外路径不变）
│   ├── gpu_backend.h/.cpp   # GpuBackend 类
│   ├── gpu_backend_decl.h   # 编译库模式声明
│   └── gpu.h                # 便捷入口
├── camera/                  # 相机采集
│   ├── camera_base.h        # CameraBase 基类
│   ├── rgb_camera.h         # RgbCamera（OpenCV VideoCapture）
│   └── stereo_camera.h      # StereoCamera（双目拼接布局自动判定 + 深度图，实现 src/CV/camera/stereo_camera.cpp）
├── capture/                 # 屏幕捕获
│   ├── com_ptr.h            # RAII COM 智能指针
│   ├── screen_capture.h/.cpp # ScreenCapture（DXGI Desktop Duplication）
│   └── window_manager.h     # WindowManager（窗口枚举）
├── io/                      # 图像 IO
│   └── stb_image.h/.cpp     # load_image / save_image（png/jpg/bmp 落盘）
└── plot/                    # 绘图
    └── plot.h/.cpp          # 折线图/混淆矩阵/分布图/多图拼版（纯函数）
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

// ── 推荐：OrbDetector 复用实例（内部复用 cv::ORB 与灰度缓冲，逐帧调用零重复构建） ──
CV::algo::OrbConfig cfg;
cfg.n_features = 500;
cfg.fast_threshold = 10;      // 低纹理场景降低 FAST 阈值（默认 10）
cfg.score_type = cv::ORB::HARRIS_SCORE;
cfg.uniform_grid = true;      // 网格分桶均匀筛选，特征点不扎堆（默认开）
cfg.uniform_grid_cell = 32;   // 网格尺寸（像素）
// cfg.clahe_clip = 2.0f;     // >0 启用 CLAHE 预处理（低纹理增益，默认关闭）
// cfg.enable_lsd = true;     // 启用 LSD 线特征（OpenCV 4.5.4+，默认关闭）

CV::algo::OrbDetector det(cfg);
auto r = det.detect_and_compute(image);   // 第二参数 mask 默认空 = 全图有效
// r.value().key_points / descriptors / detected_count
// r.value().line_segments  // enable_lsd 时输出 (x1,y1,x2,y2)

auto kps = det.detect(image);             // 仅关键点（不计算描述子）

// ── 便捷自由函数（内部转发 OrbDetector，每次独立实例，原签名向后兼容） ──
auto r2 = CV::algo::orb_detect_and_compute(image, cfg);
auto r3 = CV::algo::orb_detect(image);

// ── 匹配 ──
auto m_bf    = CV::algo::orb_match(desc1, desc2);              // BFMatcher（Hamming + 交叉检查）
auto m_good  = CV::algo::orb_match_good(desc1, desc2, 0.75f);  // KNN + Lowe ratio test
auto m_flann = CV::algo::orb_match_flann(desc1, desc2);        // FLANN+LSH（要求 CV_8U，大规模特征更快）
```

**OrbConfig 关键配置**：

| 配置项 | 默认值 | 说明 |
|--------|--------|------|
| `fast_threshold` | 10 | FAST 角点阈值（原 20，面向低纹理调优） |
| `score_type` | HARRIS_SCORE | 打分方式（HARRIS / FAST） |
| `uniform_grid` / `uniform_grid_cell` | true / 32 | 网格分桶均匀筛选（桶内 response 降序 + 贪心 NMS），避免特征扎堆 |
| `clahe_clip` / `clahe_tile` | 0 / 8 | `clahe_clip > 0` 启用 CLAHE 预处理 |
| `enable_lsd` | false | LSD 线特征，结果写入 `OrbResult.line_segments` |
| `nms_threshold` | 4.0f | 网格内 NMS 距离阈值（像素），<=0 禁用 |

- `OrbDetector` 复用 `cv::ORB` 实例与灰度 Mat 缓冲；检出数量变化时才打印日志（逐帧调用不刷屏）
- 大规模特征匹配优先 `orb_match_flann`（LSH 索引近似最近邻，KNN k=2 + Lowe ratio test），小规模用 `orb_match` / `orb_match_good`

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

### Camera — StereoCamera（双目相机）

`include/CV/camera/stereo_camera.h` + `src/CV/camera/stereo_camera.cpp`（登记于 `src/CV/CMakeLists.txt`），`StereoCamera : public CV::CameraBase`。

```cpp
#include "CV/camera/stereo_camera.h"

CV::StereoCamera stereo;
stereo.init(0, CV::StereoCamera::stereo_layout::automatic, cv::Size(640, 480));  // 按单目分辨率 2 倍请求，读回实际值自动判定方向
// stereo.init(0, CV::StereoCamera::stereo_layout::top_bottom, cv::Size(640, 480));  // 显式布局则 init 时强制校验，不符即失败
stereo.start();

cv::Mat left, right, depth;
stereo.get_left_image(left);      // 左目帧
stereo.get_right_image(right);    // 右目帧
stereo.get_depth_image(depth);    // 深度视差图（CV_32FC1，像素值 = 视差）

CV::StereoCamera::stereo_depth_params p;  // 深度参数可运行中动态调整（加锁快照，下一次计算生效）
p.block_size = 9;                 // 奇数且 >=3（<3 钳到 3，偶数自动 +1）；GPU 路径 ≤16
stereo.set_depth_params(p);

stereo.stop();
```

**拼接布局**（`stereo_layout`，init 第二参指定）：`automatic`（默认）/ `top_bottom` / `left_right` / `dual_device`（仅预留接口，对应 `init_dual`）。`automatic` 先按单目分辨率的宽×2 请求、失败再试高×2，读回实际分辨率自动判定拼接方向；显式布局则强制校验，实际分辨率与预期不符即失败。

**架构说明**（三条线程 + 一个内存池）：

| 组件 | 职责 |
|------|------|
| 采集线程 | 沿用 `CameraBase` 采集循环，将拼接帧拆分为左右目——成对缓存由**单 mutex** 保护，保证左右帧成对无撕裂 |
| 深度线程 | 自持专用线程（条件变量唤醒，GL 上下文线程独占）：异步消费最新左右帧对计算深度图，不阻塞取图 |
| 内存池 | runtime `BufferPool` + `MemoryToken` 承载左右拆分与深度中间缓冲，减少逐帧分配；对外交付 `cv::Mat` 拷贝 |
| RHI 回退链 | GPU 路径为 RHI OpenGL compute（着色器 `gpu/shaders/stereo_depth_shader.h`，SAD 块匹配，tile 16×16 + 共享内存，`push_constant_1_N` 全 int，block_size≤16、视差范围≤96）→ GL 不可用或 dispatch 失败自动回退 `cv::StereoSGBM`（CPU）→ 失败日志仅首次打印；DX12 路径预留分支待实现 |

### Plot（绘图）

纯面向过程的轻量图表绘制（基于 OpenCV 绘图原语，不依赖第三方绘图库）。用户只传数据，其余（轴范围/刻度/颜色/图例/计数）自动推导。注意：Hershey 字体无法渲染中文，遇到中文标签会 `_war` 提示并以序号降级。

```cpp
#include "CV/plot/plot.h"

// ── POD 配置 ──
struct line_series            { std::string name; std::vector<double> x, y; };            // name 可空；x 空 -> 0..n-1
struct line_chart             { std::string title, x_label, y_label; std::vector<line_series> series; };
struct confusion_matrix_chart { std::string title; std::vector<std::vector<int>> matrix; std::vector<std::string> class_names; };
struct distribution_chart     { std::string title, x_label, y_label; std::vector<int> labels; std::vector<std::string> class_names; };
struct plot_config            { int width = 800; int height = 600; int margin = 60; };

// ── 4 个自由函数，均返回 mylib::result<cv::Mat, cv_error> ──
auto r1 = CV::plot::draw_line_chart(chart, config);                 // 单张折线图（多条 series 叠加）
auto r2 = CV::plot::draw_confusion_matrix(cm_chart, config);        // 单张混淆矩阵（蓝白渐变）
auto r3 = CV::plot::draw_dataset_distribution(dist_chart, config);  // 单张标签分布柱状图
auto r4 = CV::plot::draw_charts(charts, cols, config);              // 多图拼版（std::variant 混合三种图表；cols<=0 自动 ceil(sqrt(n)) 网格）

// ── 落盘（CV::io::save_image，返回 mylib::result<bool, cv_error>） ──
CV::io::save_image(r4.value(), "out/report.png");   // 按扩展名分发 png/jpg/jpeg/bmp（jpg 质量 95）；自动建父目录
```

**自动推导规则**：

| 规则 | 行为 |
|------|------|
| 轴范围 | 数据范围外扩 5% padding；`min==max` 时 ±1 |
| 刻度 | nice 刻度 `{1,2,5}×10^n`，取 4~8 个 |
| 颜色 | 10 色调色板，按子图内序列序号取色 |
| 图例 | ≥2 序列时自动绘制（取非空 `name`） |
| 折线 | 点数 ≤50 时叠加数据点标记 |
| 混淆矩阵 | 蓝白单色渐变，强度 >0.5 文字反白 |
| 分布图 | 自动统计 `labels` 计数，柱顶标注数值 |

- 错误处理遵循模块统一约定：公共 API 返回 `mylib::result<T, cv_error>`，不抛异常
- 测试：`tests/cv/test_cv_plot.cpp`（19 用例，含 save_image 落盘与错误分支）

## 编译与测试

```bash
# 编译 CV 模块
cmake --build build --target mylib_CV

# 编译并运行全部 CV 测试
cmake --build build --target test_cv_scaling test_cv_hash test_cv_interpolation test_cv_algo test_cv_orb test_cv_io test_cv_plot
ctest -C Debug -R test_cv_

# ORB 实时摄像头演示
cmake --build build --target test_cv_orb
build/tests/Debug/cv/test_cv_orb.exe
```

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
├── gpu/                     # GPU 加速后端（GL/DX12 双后端 5 算子全支持）
│   ├── shaders/             # 着色器按文件拆分（namespace CV::gpu::shaders，k_ 前缀常量，AI 神经网络风格文档头）
│   │   ├── lanczos_upscale_shader.h   # Lanczos 放大（GLSL+HLSL，tile_offset/tile_end 切分）
│   │   ├── cas_sharpen_shader.h       # CAS 锐化（GLSL+HLSL，tile_offset/tile_end 切分）
│   │   ├── optical_flow_shader.h      # 光流法（GLSL+HLSL；含 k_optical_flow_refine_* 金字塔细化变体）
│   │   ├── flow_upsample_shader.h     # 光流初值上采样（GLSL+HLSL，双线性×2 + 倍率自适应变体 k_flow_upsample_scale_*，R5 新增 / R14 扩展）
│   │   ├── flow_consistency_shader.h  # 前后向流一致性检测（GLSL+HLSL，软坡度可靠度，单 dispatch 产出正反两张 r32_float 可见性图，遮挡感知混合 R10 新增）
│   │   ├── frame_blend_occlusion_shader.h # 遮挡感知帧混合（GLSL+HLSL，5 绑定，按可见性自适应 blend 权重，R10 新增）
│   │   ├── motion_compensate_shader.h # 运动补偿（GLSL+HLSL，tile_offset/tile_end 切分）
│   │   ├── frame_blend_shader.h       # 帧混合（GLSL+HLSL，tile_offset/tile_end 切分）
│   │   └── stereo_depth_shader.h      # 双目深度四段管线（GLSL）：主匹配 SAD 块匹配（tile 16×16 + 共享内存，Pass A/B 滚动 1-2-1 视差轴平滑 + 亚像素）+ k_stereo_combine_glsl 左右一致性合成 + k_stereo_ema_glsl 时域 EMA 平滑（α=0.6/跳变 4.0 固化着色器内）
│   ├── compute_shaders.h    # 门面：gpu_backend_type 枚举 + get_xxx_shader 选择器转发（对外路径不变）
│   ├── gpu_backend.h/.cpp   # GpuBackend 类（实现 src/CV/gpu/gpu_backend.cpp：Dx12ComputeFramework 三段式提交 / tile 切分 / gpu_texture_cache 双 LRU / 金字塔光流 / 插帧合并提交——RHI 批模式分组合并 + view_keepalive 保活 / 遮挡感知混合——流一致性批 + blend 分支）
│   ├── gpu_backend_decl.h   # 编译库模式声明（API 面：GpuBackend / ComputeManager）
│   └── gpu.h                # 便捷入口（initialize / upscale / upscale_by_ratio / cas_sharpen / interpolate_frame(s)），2026-10-02 修复陈旧引用并经 demo 目标验证可编译
├── camera/                  # 相机采集
│   ├── camera_base.h        # CameraBase 基类 + enumerate_cameras 相机探测提速实现（2026-10-14：MSMF 提速补调 + MF 预筛 + DSHOW 优先候选 + detach 线程 3s 超时保险 + 全程 cv::Exception 捕获 + 回滚开关 k_use_fast_probe，详见下方「Camera — enumerate_cameras 探测提速」节）
│   ├── camera_backend_utils.h # 打开提速/验收/兜底权威实现（CV::camera_backend，header-only inline：MSMF 提速 env（须含 HW_ 且在任何 VideoCapture 前）/ 候选序列 DSHOW→CAP_ANY / DSHOW MJPG 唯一 set / 探测+验收帧 cv::Exception 捕获 / 6帧丢2实测 fps / 0.8×验收门 / 兜底重开 / 全败 reset+false；RgbCamera 消费，stereo_camera.cpp 保留本地同源实现——两处语义须保持一致）
│   ├── rgb_camera.h         # RgbCamera（OpenCV VideoCapture；init 走 camera_backend 候选+验收+兜底，仍不 set 分辨率/帧率，成功日志含后端名+实测 fps）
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

### Camera — enumerate_cameras 探测提速（2026-10-14，真机验证「快多了」）

`include/CV/camera/camera_base.h`（纯头 inline，无 .cpp）：`CV::enumerate_cameras(max_probe=10, refresh=false)` 返回可用相机索引列表（static 缓存，mutex 保护）。原实现三缺陷：

| 缺陷 | 后果 |
|------|------|
| 逐索引 `VideoCapture(index, CAP_ANY)` 串行探测且**漏调 `ensure_msmf_fast_open()`** | 每个索引走 MSMF 21s/设备级慢路径（`camera_backend_utils.h` 早有权威提速方案，探测函数漏了） |
| 读帧 `cap.read(frame)` 未接 `cv::Exception` | 流死掉时 OpenCV 抛断言异常，直接 `std::terminate` 崩进程 |
| 无超时控制 | 单索引卡死（设备被占用/驱动挂起）无限阻塞整个枚举 |

**四层提速（接口与语义完全不变）**：

| 层 | 机制 | 说明 |
|----|------|------|
| ① MSMF 提速 | 探测循环前调用 `camera_backend::ensure_msmf_fast_open()` | 幂等，进程内首次 VideoCapture 创建前生效（真机教训：变量名必须含 `HW_`） |
| ② MF 预筛 | `count_video_inputs_win_mf()`（`MFEnumDeviceSources`，毫秒级无句柄打开）数出系统视频输入设备数 n，探测上界收缩为 `min(max_probe, n+1)`（n>0 时才收缩，+1 余量防 MF/DSHOW 计数差异） | 不存在的索引不再逐个走 MSMF 秒级枚举路径；非 Windows/失败时返回 0，保守不收缩 |
| ③ 后端候选 | 复用 `camera_backend::backend_candidates()`（Windows 下 `{CAP_DSHOW, CAP_ANY}`，DSHOW 打开数百 ms 优先）；探测**不再 set 分辨率**（stereo 真机教训：分辨率 set 触发流重协商，FOURCC 被重置回 YUY2 掉档甚至 initStream 失败） | 每索引探测限一次打开尝试链 |
| ④ 超时保险 | 单索引探测包 detach 线程 + shared promise，`k_probe_timeout_ms=3000` 超时即 `_war` 告警并跳过该索引 | **禁用 `std::async`**——其 future 析构会阻塞等待任务完成，超时保护完全失效；detach 线程超时后自主完成并释放资源 |

**异常安全**：`VideoCapture` 构造/打开与读帧全程接 `cv::Exception`（构造抛异常视同"该后端打开失败"继续下一候选）；`probe_index_with_timeout` 的 lambda 主体整体 `try{...}catch(...){}` 兜底，杜绝异常逃逸出线程入口触发 `std::terminate`（`std::thread` 入口函数未捕获异常直接 terminate，项目真机已证实 OpenCV 构造与读帧均可抛）。

**回滚开关**：`inline bool k_use_fast_probe = true`（namespace CV 下，非 constexpr，可运行时/调试器翻转）——置 false 仅关闭 MF 预筛（探测上界回到 `max_probe`），MSMF 提速/异常接/超时保险仍生效（预筛误漏设备时的兜底手段）。

**语义不变**：打开成功即记录索引、读不出帧仍记录并 `_war`、失败索引静默不刷屏、static 缓存 + mutex、`refresh=true` 强制重探、返回引用语义，全部保留。每索引 `_log` 探测结果+耗时、完成时 `_inf` 总耗时（`camera_backend::elapsed_ms` 打点）。

**配套**：`src/CV/CMakeLists.txt` WIN32 补链 `mfplat mfuuid mf`（`MFEnumDeviceSources` 实测在 `mf.lib`，SDK 10.0.26100 无 `mfidl.lib`；`camera_base.h` 内同步 `#pragma comment` 双保险）；include `windows.h` 前加 `NOMINMAX`/`WIN32_LEAN_AND_MEAN` 守卫（public header，外部使用方未定义时 `std::min` 会被宏破坏）。

**调用方**：`tests/cv/camera_probe.h`（`probe_available_cameras` 薄转发，按值拷贝消费），两个实时相机 demo 经此探测；质量门审查发现 1 阻断项（VideoCapture 构造与 lambda 主体未接异常 → terminate）已修复复验。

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
| RHI 回退链 | GPU 路径为 RHI OpenGL compute（着色器 `gpu/shaders/stereo_depth_shader.h`，SAD 块匹配，tile 16×16 + 共享内存，`push_constant_1_N` 全 int，block_size≤16、视差范围≤96，四段管线见下表）→ GL 不可用或 dispatch 失败自动回退 `cv::StereoSGBM`（CPU）→ 失败日志仅首次打印；DX12 路径预留分支待实现 |

**启动提速（R1）**：Windows 下后端候选序列 `{CAP_DSHOW, CAP_ANY}`，逐候选走「打开 → 分辨率协商 → 探测帧验证 → **实测帧率验收**」完整流程，第一个通过者胜出，全败回退最后一个协商成功的候选（CAP_ANY 兜底 = 旧基线行为）。帧率验收门：共读 6 帧、前 2 帧曝光/自动参数预热丢弃，实测 fps ≥ 0.8×请求帧率才通过（`k_fps_probe_frames=6` / `k_fps_warmup_frames=2` / `k_fps_accept_ratio=0.8`）——DSHOW 打开快（数百 ms）但高分辨率拼接流常协商到低帧率模式，故以实测帧率把关而非「能否打开」。配套：MJPG 请求 + FOURCC 出局诊断日志、单维度 set 优先（省一次流重启）、MSMF 提速环境变量 `OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0`（须在任何 VideoCapture 创建前设置）、GPU 管线预热移出深度线程锁外、初始化异常转 CPU 回退（修 `std::terminate`）。

**FOURCC 时机（fix `418619ec`）**：先 FOURCC 后 `set(W/H)` 会被分辨率协商重置回 YUY2（5fps）——MJPG 请求必须放在分辨率协商之后并保证是最后一次 `set`；切格式若重置分辨率则重协商 + 再切一次。生效后 DSHOW 秒级启动 + 满帧率胜出，跳过 MSMF 慢路径（打开常需 1~3 秒）。

**打开提速推广到 RgbCamera（`84b2e1a3`）**：上述「MSMF 提速 env + 候选序列 + 帧率验收 + 兜底」的权威实现收敛到 **`camera/camera_backend_utils.h`**（命名空间 `CV::camera_backend`，header-only inline，入口 `open_with_backend_fallback` / `ensure_msmf_fast_open`）；`RgbCamera::init` 消费该工具——原 `VideoCapture(device_id)` CAP_ANY 裸开（MSMF 慢路径 ~21s）改为与双目同源的候选+验收+兜底，**仍不 set 分辨率/帧率（行为兼容）**，成功日志含后端名 + 实测 fps，并修 `m_frame_interval` 除零（fps<=0 按 30）。`stereo_camera.cpp` / `camera_base.h` **零改动**（真机三轮回归稳定代码），stereo 本地同源实现保留——**两处语义（候选序列/验收门参数/MJPG 时机/兜底策略/MSMF env）须保持一致，改任一处须同步另一处对照复查**。

**GPU 深度四段管线（R2.1/R2.2/R2.3 + EMA）**：

| 段 | 内容 |
|----|------|
| ① 正向匹配 | 主着色器（`stereo_depth_shader.h` 主体）：SAD 块匹配 tile 16×16 + 共享内存；raw SAD 曲线沿视差轴滚动三元组 **1-2-1 平滑**（每步只新算 1 次 SAD，Pass A/B 总量仍 2N，端点半窗 0.75/0.25 显式评估）；**两遍法唯一性**——Pass A 求平滑最优、Pass B 排除最优邻域（\|d−best_d\|≤1）取次优，次优 < 最优×(1+ratio/100) 判歧义输出无效，判定全在平滑域（`ratio<=0` 时 Pass B 整遍跳过）；亚像素=平滑曲线 d−1/d/d+1 三点二次拟合（delta clamp ±0.5，best 落域端点退化整数）；无效哨兵 **-1000**（原 -1 会与 `min_disparity≤-1` 合法视差撞值） |
| ② 反向匹配 | 同一着色器第二遍，交换左右目、视差域取负（CPU 侧传参控制），产出 `rwd_disp` |
| ③ 左右一致性 | `k_stereo_combine_glsl`：逐像素把 df 映射到右图坐标取 dr，\|dr+df\| 超容差 / 任一侧无效 / 映射出界（遮挡）则输出无效哨兵；容差 `k_lr_tol` 固化着色器内（R2.3 由 1.5→2.0）；`lr_check=false` 时跳过反向匹配与本段、直接输出正向视差 |
| ④ EMA 时域平滑 | `k_stereo_ema_glsl`：`final = 0.6·cur + 0.4·hist`，ping-pong 双 r32f 纹理轮换历史；cur/hist 任一无效（-999 阈值）直接取 cur（不拿旧值填洞）；\|Δ\|>4.0 直接采纳 cur 防运动拖影；**α=0.6（`k_ema_alpha`）与跳变阈值 4.0（`k_ema_max_jump`）固化着色器内，无新增公有参数** |

**资源与调度器结构**：`ensure_depth_textures(w,h)` 常驻 **7 张深度纹理**（r8 左右灰度×2 每帧 upload、r32f 正向/反向/合成视差×3、r32f EMA ping-pong×2），尺寸不变时零 `create_texture`——消除原「每帧建/销 5 张纹理」的 GL 对象开销（主循环 14FPS 的瓶颈项）；整批重建时 ema_a/b 上传 **-1000 哨兵**，EMA 首帧按「无历史」分支正确起步。一个 dispatcher 只绑一个着色器 ⇒ **三 dispatcher**：`m_depth_dispatcher`（段①②共用主着色器）+ `m_combine_dispatcher`（段③）+ `m_ema_dispatcher`（段④）；`ensure_gpu_pipeline` 六步进度日志 **1/6~6/6**（步 6 = EMA 调度器编译）；`shutdown_gpu_pipeline` 按 dispatcher → 纹理 → device → context 顺序释放。**readback 源为 EMA 输出，readback 成功后才翻转 flip**——失败帧历史保持有效，不被未验证输出污染。

**参数与调试（demo `tests/cv/test_cv_stereo_camera.cpp`）**：

| 项 | 说明 |
|----|------|
| demo 启动默认参数（`3b718119`） | demo init 后**显式 `set_depth_params` 覆盖库默认**为 **uniqueness=0 / speckle=100 / lr_check=1**（启动即真机 A/B 最佳视觉状态：关唯一性检验、散斑过滤开、左右一致性开）；注意**库默认仍为 u=5**（下表），仅 demo 覆盖 |
| `uniqueness_ratio` | 库默认 **5**（R2.3 由 10 下调——真机 A/B：raw 曲线噪声使唯一性过严，u=10 过度剔除；平滑后 5% 已足够；demo 启动覆盖为 0） |
| `lr_check` | 库默认 true；诊断开关，关闭即跳过段②③（仅 GPU 路径消费；demo 启动显式置 1） |
| 热键（画布左下 OSD 实时显示四项状态） | `1` 唯一性 5↔0（`3b718119` 后 demo 启动即 0，首按切到 5）、`2` 散斑过滤 100↔0、`3` lr_check 开关、`4` GPU↔CPU SGBM 对照；ESC 退出。热键以本帧 `depth_params()` 快照为基底改单字段后整体写回（`set_depth_params` 是整结构覆盖） |
| 匹配窗口 | 闭区间 `[-half, half]`（half=block_size/2）——奇数块恰为 block×block 点；R2.3 修复了原「声明 9×9 实际 8×8」的开区间偏差 |
| 遗留待办 | 见根 CONTEXT.md「CV 双目深度」节：真机重测 S:100/LR:1 在新参数环境下的收益、公制深度/Q 矩阵、DX12 深度路径预留 |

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

### GPU 加速后端（GpuBackend / ComputeManager）

`include/CV/gpu/gpu_backend_decl.h`（API 面）+ `src/CV/gpu/gpu_backend.cpp`（实现），RHI OpenGL/DX12 双后端 compute 加速；便捷入口 `CV/gpu/gpu.h`。实现细节（`Dx12ComputeFramework`、tile 规划、缓存、金字塔）均在实现编译单元内，公有头仅前置声明。

```cpp
#include "CV/gpu/gpu.h"

CV::gpu::initialize();                        // 后端自动选择（可显式 CV::gpu::gpu_backend_type::directx12/opengl）
CV::gpu::get_current_backend();               // 查询当前后端
CV::gpu::get_backend_info();                  // 设备摘要

CV::gpu::upscale(input, 1920, 1080, cfg);     // Lanczos 放大（GPU 失败自动回退 CPU）
CV::gpu::cas_sharpen(input, cfg);             // CAS 锐化（cfg.sharpness∈[0,2]、contrast∈[0,1]，GPU 内夹取对齐 CPU；无 CPU 回退，失败返回空 Mat）
CV::gpu::interpolate_frame(prev, curr, 0.5f); // 单帧插值：光流 → 双向 warp → 帧混合
CV::gpu::interpolate_frames(prev, curr, 2);   // 2x 插帧（GPU 全败回退 CPU CV::interpolation::interpolate）

// 类接口（compute_optical_flow / motion_compensate / blend_frames 仅在 GpuBackend 上）
auto& backend = CV::gpu::ComputeManager::instance().get_backend();
backend.compute_optical_flow(prev, curr);   // CV_32FC2 光流
backend.motion_compensate(frame, flow, t);  // 按光流扭曲
backend.blend_frames(f1, f2, t);            // 帧混合
```

**DX12 支持矩阵**：5 个算子（upscale / compute_optical_flow / motion_compensate / blend_frames / cas_sharpen）GL 与 DX12 双路径全支持；`generate_interpolated_frame` 插帧链路 DX12 首次可用（R1 前 DX12 仅 upscale 可用）。DX12 侧公共脚手架 `Dx12ComputeFramework`（RAII，命令缓冲经 GpuBackend 成员级 command pool 复用创建）。

**DX12 三段式提交**（为何不分一段）：`dispatch_global` 非批模式内部自建命令缓冲立即执行，若与上传/读回混录同一段，GPU 上 dispatch 将先于上传执行（读回垃圾）。故固定三段——① 上传 staging 拷贝 + UAV 过渡 → 提交等待（输入就绪）；② dispatch；③ 输入 staging 归位 COMMON（缓存复用前提）+ 读回拷贝 → 提交等待后 map 读回。输入纹理契约：storage_image 在 DX12 按 UAV 语义绑定（HLSL `RWTexture2D`），上传后保持 UAV 状态而非 SRV。

**大图 tile 切分**：5 个着色器 GLSL+HLSL 均带 `tile_offset`/`tile_end` 尾部参数，整图纹理常驻（避免按 tile 创建纹理），按 tile 多次 dispatch：

| 参数 | 值 | 说明 |
|------|-----|------|
| 保守 tile 边长上限 | 2048 | 16×16 本地组下单 tile 仅 128 组，设备组数上限未知（0）时亦安全 |
| 设备收紧 | `max_compute_work_group_count` 非零时取 min(上限, 组数×本地组) | X/Y 两轴都检查 |
| 纹理尺寸硬上限 | `GL_MAX_TEXTURE_SIZE`（GL 实时查询）/ 16384（共用兜底） | **tile 切分不解决纹理创建上限**，超限硬拒绝返回空 Mat（upscale 类调用方回退 CPU） |

**资源缓存 `gpu_texture_cache`**（R3）：双 LRU——GL 侧缓存 RHI `texture`（`create_texture` storage 用途），DX12 侧缓存 `dx12_texture_staging`（upload/readback），各容量 8；键 `w(20位)|h(20位)|format(8位)|slot(4位)` 64 位编码。槽位区分同一次调用内并存的资源：GL 槽位=绑定点（0/1 通用输入/输出，光流 refine 另用 2/3）；DX12 槽位=绑定点<<1|读回位。跨调用/跨算子同槽位复用安全（输出已读回、输入重新上传覆盖；DX12 upload staging 复用前提是上次已归位 COMMON）。当前单线程使用不加锁。

**插帧合并提交与批模式（R5/R6）**：GL 路径 warp×2 两次 dispatch 录入 `begin_batch`/`end_batch_submit` 一次提交，同步次数 5→4；DX12 插帧链路（`generate_interpolated_frame_dx12_impl`，R5）同样走 RHI 批模式，但**只合批无 image 依赖的 dispatch 组**——正/反向光流互不依赖合批、warp×2 合批，同一纹理跨 dispatch 读写（upsample→refine 等）以 `end_batch_submit` 批间全同步为界（RHI 批内 image 级 UAV barrier 仍缺，批内不跨 dispatch 读写同一纹理），levels==2 同步 21→7 次、levels==3 共 9 次。

**批模式 view 保活（关键维护陷阱，P0 教训）**：批内多 pass 的 texture view 若为局部对象，pass1 析构后 pass2 新建恰好同地址（`make_unique` 堆 LIFO），而 RHI 描述符缓存指纹用 view 对象指针 ⇒ pass2 错误复用 pass1 的描述符集（反向纹理永不写入，静默垃圾输出，无任何报错）。约束：**批内多 pass 的 view 创建即入 `view_keepalive` 容器保活至批尾**（`run_batch` 内，析构晚于 `end_batch_submit` 的 `submit_and_wait`）；同理插帧中间纹理 8 个局部持有不走 `gpu_texture_cache`（容量 8 不够并存，避免驱逐悬垂）。

**遮挡感知混合（R10，R10b 勘误）**：DX12 合并多帧插帧新增遮挡感知 blend，消除运动边缘拖尾伪影（面条）。原理：运动边缘处像素在一帧可见、在另一帧被遮挡，固定 (1−t, t) 权重混合会把不该出现的补偿内容拉进边缘形成拖尾——流一致性检测以「沿前向流投影 → 沿后向流折返」的往返误差计算可靠度 vis=clamp((k_vis_err_high−err)/(k_vis_err_high−k_vis_err_low),0,1)（`k_vis_err_low`=0.5、`k_vis_err_high`=2.0：err<0.5 全可靠、>2.0 全不可靠、中间线性过渡；R10b 由二值硬阈值 1.0 像素改为软坡度——二值 vis 在边缘逐帧 0/1 跳变产生果冻感），单 dispatch 一次产出正反两张可见性图（新着色器 `shaders/flow_consistency_shader.h`）；遮挡 blend（新着色器 `shaders/frame_blend_occlusion_shader.h`，5 绑定：双补偿帧 + 双 vis + 输出，R10b 起不读光流场）按 w1=(1−t)·vis1、w2=t·vis2 归一化加权（sum<1e-4 回退固定权重；vis 在 coord 直读——warp 用的就是 coord 处的流，可靠度同定义于 coord 像素上，R10b 弃用经 warp 目标点的间接采样：边缘错位 1~2px 致门控与内容错配 → 碎片化）。**R12 确认根因为 warp 方向**：上述面条/碎片化最终根因是 warp 符号方向（前向流 gather 须传负 ratio，见下「warp 符号方向修复」节），R8~R11 各轮属症状缓解。

| 项 | 说明 |
|----|------|
| 管线位置 | ⑦½ 一致性批插在 median 批（R8）后、warp 批前——levels==3 全开批次序列：①上传 → ②full-search(L2 正反) → ③~⑥[upsample 批+refine 批]×2 → ⑦median 批 → ⑦½一致性批 → ⑧warp 批 → ⑨blend 批（R10 分支化）→ ⑩读回；一致性批读 ⑦/⑥流、写正反 vis，批内无写读依赖，blend 读 vis 为跨批依赖（批间 end 同步保障） |
| 同步次数 | levels==3 合并路径 10→11 次（`occlusion_aware=true` 再 +1）；`apply_median=false` 或遮挡关闭时逐项减 1 |
| blend 分支 | `config.occlusion_aware` 为真走 `m_blend_occlusion_dispatcher`（每时刻 1 dispatch，5 view/pass——R10b 起绑定 7→5，不读光流场，C++ 侧 `bindings_5`、reserve=5×帧数）；为假走原 `m_blend_dispatcher`（3 view/pass，与 R9 完全一致）；新增 dispatcher `m_flow_consistency_dispatcher` / `m_blend_occlusion_dispatcher` |
| 门控 | `occlusion_aware`（`interpolation_config.h` 新增字段，默认 true）&& DX12 `m_dx12_uav_load_additional_formats`——关闭或设备不支持时一致性批/遮挡 blend 整体跳过，**零新增开销**；GL 路径忽略该字段、行为不变 |
| vis 图格式 | r32_float——DX12 typed UAV load 仅保证 R32_*（单通道）与 R32G32B32A32_*，不用 rg8/rg32f（非保证行为，老设备静默返 0） |
| 缓存槽位 | `make_layer_slot` 的 kind 位段（4 位段 × 2 位）已满（kind=4 与 direction 碰撞），新增独立可见性段 `make_vis_slot(dir)` = 160（正向）/161（反向）；levels==3 + N 帧最大并存键 32 < LRU 容量 64 |

**金字塔光流**（R4，`k_optical_flow_refine_glsl/hlsl`）：粗到细金字塔，顶层（最粗层）全搜索块匹配，其余各层以「上层 flow ×2 上采样」为初值、±2 像素局部搜索取 SAD 最小（`m_flow_refine_dispatcher` 与顶层 `m_flow_dispatcher` 配对；R5 起上采样由 GPU `flow_upsample_shader.h`（rg32f 双线性）完成，不再回 CPU resize）。配置 `CV::interpolation::config::pyramid_levels`：默认 2，clamp[1,4]，最粗层任一维 <32px 自动减层；`pyramid_levels==1` 行为与旧版纯全搜索完全一致；R6 合并提交泛化支持 levels==3（顶层 160×120，较 levels=2 顶层 320×240 全搜索 ±16 穷举 ≈540 亿次 SAD 运算量降 30 倍；实时相机 demo 显式 `pyramid_levels=3`，库默认仍 2；levels≤2/1 回归不变）。DX12 检测 `TypedUAVLoadAdditionalFormats`（initialize 时检测一次并缓存），不支持时 refine 层对 initial_flow 的 R32G32_FLOAT UAV load 非保证行为（老设备静默返 0）⇒ 自动回退 levels=1 并 `_war` 告警。R14 起反向流可整体降采样（`low_res_backward`，默认 true，仅 DX12 合并插帧 multi_level 生效）：反向流只在金字塔最粗层做 full-search，再经 1 个整图倍率自适应 upsample 批（`k_flow_upsample_scale_*`，新槽位 164/165）上采样到全分辨率，省掉反向链 (levels−1) 个 upsample 批 + (levels−1) 个 refine 批；apply_median 时反向整图流复用 median 算子，一致性/warp 反向分支输入随之切换。

**亚像素光流**（R11，`flow_subpixel`）：整数格点光流使双向 warp 边缘错位 ±0.5px，遮挡门控切换时运动边缘碎片化（当时归因于流精度，**R12 确认根因为 warp 方向**，见下节）→ `optical_flow_shader.h` 四个着色器（full-search/refine × GLSL/HLSL）在 argmin 后对 x/y 两轴独立抛物线拟合，输出流=(整数 argmin+delta)：

| 项 | 说明 |
|----|------|
| 拟合公式 | `denom=sad_m−2·sad0+sad_p`，`denom > k_sad_parabola_epsilon`（1e-3，着色器内部常量）时 `delta=clamp(0.5·(sad_m−sad_p)/denom,−0.5,0.5)`，否则 delta=0（denom 过小 = 邻域无曲率信息，保留整数解） |
| 边界策略 | ±1 邻域越界先 clamp 回搜索范围再算 SAD——边界处退化为有界单侧外推，无 NaN、不丢弃边界像素 |
| SAD 重构 | 内联 SAD 循环提取为共享 `block_sad()`（主搜索与邻域拟合共用，语义逐位一致） |
| 参数传递 | push constant 新增第 9 个 int：GLSL `push_constant_1_8` / HLSL cbuffer 末位 `flow_subpixel`（0/1），GL/DX12 共用构造函数，字段序严格一致 |
| 开关与等价性 | `interpolation_config.h` 新增 `flow_subpixel`（默认 true）；关闭时跳过 4 次额外 SAD、行为与 R10 完全一致 |
| 调用点 | 6 处全部传 `config.flow_subpixel`（GL 单帧×2、DX12 单帧×2、DX12 合并×2），GL/DX12 行为一致 |
| 下游兼容 | 零改动——flow_upsample 双线性、flow_median 分数中值、R10 一致性软坡度对分数流天然兼容 |

**warp 符号方向修复**（R12，Fixed · P0 语义缺陷，根因级）：R8~R11 各轮边缘伪影修复（中值滤波/相邻对/遮挡门控/亚像素）均为症状治疗，根因在 warp 符号方向——光流为**前向流**（GPU block_sad 与 CPU Farneback 均满足 flow(x)≈curr(x+f(x))），插帧的 gather（读取式）反向重构正确采样点为 s=x−t·F_fwd(x)；而公共 warp 原语（`motion_compensate_shader.h`）实现为 `target=coord+flow·ratio`（加号），插帧调用点传正 ratio ⇒ warp(prev) 内容沿运动反向偏移 2t·d、warp(curr) 偏移 2(1−t)·d，t=0.5 时两副本相距 2d 且随 t 发散 → 面条/碎片化。

| 项 | 说明 |
|----|------|
| 为何长期未被发现 | 静态区域位移 d=0，warp 恒等不受影响 ⇒ 画面整体可用、仅运动内容出鬼影；编译与静态对拍均无法暴露 |
| 修复方式 | **调用点传负 ratio，公共 warp 原语语义不动**——原语另有非插帧调用者，改原语符号会破坏其语义契约 |
| 受影响调用点 | GPU 侧 7 处：DX12 合并插帧 2 处（−t / −(1−t)）、GL 单帧插帧 1 处、levels==4 回退与其他后端路径 4 处；CPU 侧 2 处（`frame_interpolation.cpp` 正反向分支）；DX12 单帧 API 转发合并 impl 自动修复 |
| 验证方式 | 质量门 PASS；CPU 流方向核实——`cv::calcOpticalFlowFarneback(prev, curr)` 为前向约定（flow(x)≈curr(x+f(x))），取负正确（frame_interpolation.cpp:41-50） |
| 维护约束 | 新增/修改 warp 类调用时，必须以「内容从哪帧的哪个坐标来」推一遍符号；任何静态验证手段均无法暴露此错误，只有运动内容可见（ADR 已登记） |

**levels==4 泛化 + vis 空间中值**（R13）：R12 修符号后慢动作已好，快速移动仍有边缘碎片化——两机制：①levels=3 全分辨率有效搜索仅 ±64px（顶层 1/4 分辨率 ±16），快速位移撞上限；②遮挡带加宽时 vis 图逐像素跳变，blend 权重沿遮挡边界碎片切换。两条线收尾：

| 项 | 说明 |
|----|------|
| levels==4 泛化 | `generate_interpolated_frames_dx12_impl` 数组/循环/拒绝阈值泛化到 4 层——顶层 1/8 分辨率 full-search ±16 ⇒ **全分辨率有效 ±128px**；单帧入口门控同步 ≤4；`make_pyramid_levels` 既有 clamp[1,4] 与小图降层保护（`k_flow_min_level_dim`=32）复用；批序列基准 12 段（levels==4 occlusion=false）+ occlusion ⑦½⑦¾ 共 14 段（全同步次数 levels==4 为 12/14） |
| vis 空间稳定 | `flow_consistency_shader` 输出由两张 r32f 合并为**单张 rg32f**（x=vis_fwd/y=vis_bwd）；新增 ⑦¾ vis 中值批——复用 `flow_median` 着色器（rg32f 二维向量场语义泛化，x/y 分量独立 3×3 中值）对 vis 图做空间中值，消除遮挡边界逐像素权重碎片切换 |
| blend 流转 | 遮挡 blend 读 ⑦¾ 中值后 vis（绑定 5→4，每 pass 4 view，reserve=4×帧数）；vis 状态闭环：⑦½ 写原始（槽位 160）→ ⑦¾ 读写（160→161）→ ⑨ blend 读 161 |
| 槽位语义（R13 更新） | `make_vis_slot` 160=**visMap 原始**（⑦½ 一致性批写）/ 161=**visMap 中值**（⑦¾ vis 中值批写、遮挡 blend 读）；levels==4 + N=4 最坏并存键 38 < LRU 容量 64 |
| demo 配置 | `test_cv_camera_interpolation.cpp` `k_pyramid_levels` 3→**4**（库默认 2 不动） |
| 验证 | 质量门 PASS（批数 12/14 注释自洽、槽位 160/161 无碰撞、vis 状态闭环 ✓）；编译 0 error |

> 注：R10/R11/R12 各节中「同步次数 10→11」「并存键 32<64」「两张 r32f 正反 vis」等表述为 R13 之前的状态，以本节为准（levels==3 时为 10/11 段、R13 起 levels==4 为 12/14 段；vis 自 R13 起为单张 rg32f 打包正反两分量）。

**减计算量**（R14，DX12 合并插帧 + 全路径 shader 优化）：`interpolation_config.h` 新增三字段 + shader 两处优化：

| 项 | 说明 |
|----|------|
| `block_size` | 默认 8，clamp [4,16] 偶数——GL/DX12 单算与合并路径 6 处硬编码调用点全部下传 |
| `refine_static_skip` | 默认 true——refine shader 追加 push constant（GLSL 1_9 / cbuffer 末位），\|init.x\|+\|init.y\|<0.25 时直接输出初值，跳过 25 次块 SAD 与拟合 |
| `low_res_backward` | 默认 true，仅 DX12 合并插帧 multi_level 生效——反向流只在金字塔最粗层 full-search + 1 个整图倍率自适应 upsample 批（新槽位 164/165），省掉反向链 (levels−1) 个 upsample 批 + (levels−1) 个 refine 批；apply_median 时反向整图流复用 median 算子，一致性/warp 反向分支输入随之切换 |
| SAD 早退 | 四份 shader（full-search/refine × GLSL/HLSL）`block_sad()` 增加 `sad_limit` 参数，累加中 `sad>=limit` 立即返回（返回值 ≥ 当前 min_sad，严格 `<` 比较下 argmin 逐位等价）；主循环传当前 min_sad，亚像素拟合段传 1e10 不早退 |
| 倍率自适应 upsample | `flow_upsample_shader.h` 新增 `k_flow_upsample_scale_glsl/_hlsl`（采样 `s=(coord+0.5)·src/dst−0.5` 中心对齐双线性、幅值 ×(dst/src) 逐维缩放），专供反向整图批（levels≥3 时 4×/8× 正确）；原 2× 算子逐位不变；新增 dispatcher `m_flow_upsample_scale_dispatcher` |
| 验证 | 质量门 1 个 P0（levels≥3 反向 upsample 复用 2× 算子坐标/幅值错倍）→ 修复轮（独立倍率算子）→ 复审 PASS；两测试目标 Release 编译 0 error |

**光流链 FP16 化 + DX12 单算路径 GPU 内金字塔**（R15，减内存/带宽/同步）：

| 项 | 说明 |
|----|------|
| RHI 格式补齐 | `rhi` types/gl_utils/dx12_utils/dx12_texture_staging 新增 `r16g16_float` 映射（GL_RG16F/GL_RG/GL_HALF_FLOAT、DXGI_FORMAT_R16G16_FLOAT、format_bytes=4） |
| 全链切换 | 着色器 14 处 GLSL 声明（refine 初值、upsample 2×/scale、median、consistency、blend_occlusion vis）+ gpu_backend.cpp 21 处 staging 格式；**shader 内累加（SAD/中值/一致性 err）保持 FP32**——半精度尾数 10bit 对 ±128px 位移误差 <0.01px |
| UAV load 门控 | R16G16_FLOAT UAV load 与原 rg32f 同属 `TypedUAVLoadAdditionalFormats` 门控，零新增回归面 |
| CPU 边界转换 | bit 级 half↔float 工具（RNE，denormal/inf/NaN 全处理）+ 转换点配对（GL/DX12 上传 half ×5、读回 float ×2）；合并插帧路径流全程 GPU 内零转换；公共 API 语义不变（CV_32FC2） |
| DX12 单算路径 GPU 内金字塔 | `compute_optical_flow_dx12_impl` 重构四段结构（顶层 full-search → 逐层 upsample+refine 批 GPU 内流转 → L0 一次回读），消除 2×(levels−1) 次 CPU 回读+resize+上传；新槽位 44/48+l/52+l（16..63 空闲带），LRU 总键 55<64；GL 单算路径保持 CPU 上采样 |
| 验证 | 质量门 1 个 P0（float→half denormal 分支移位数错，5e-6→NaN / 3e-5→-3167px 垃圾值污染 warp）→ 修复轮（shift=14−e + RNE 进位边界 + isContinuous 防御）→ 复审 PASS（独立重推公式 + round-trip 实测表）；两测试目标 Release 编译 0 error |

**插帧质量补偿**（R16，warp 空洞标记 + 空洞填充归一混合 + 边缘感知软切换）：

| 项 | 说明 |
|----|------|
| warp 软有效性标记 | `motion_compensate_shader.h`（GLSL+HLSL，**恒开启**）：双线性 4 邻域 clamp 前在图内计数 n，输出 alpha=n·255/4——遮挡/出界区软空洞标记（rgb 仍为 clamp 后插值，rgba8 通道语义扩展） |
| `hole_filling`（默认 true） | frame_blend / frame_blend_occlusion 追加 push constant，混合权重乘采样有效性后归一化——单侧空洞自动由另一侧填充，双侧空洞（sum<1e-3）回退原样混合；顺带修复 occlusion 分支 vis 全零时 w 归一 NaN 隐患 |
| `edge_aware_blend`（默认 true，仅遮挡 blend） | 两补偿帧色差 `d=\|c1−c2\|/255` 经 smoothstep(0.10, 0.25) 得 conf，`color=mix(dominant, mixed, conf)`——平滑区归一混合、跨物体边缘区（色差大）偏向 vis 胜者避免混色、中间过渡 |
| 红线 | 两开关关闭时输出与改动前逐位一致（frame_blend 关闭分支不读 alpha、occlusion 关闭分支运算顺序回退旧序）；独立 blend_frames/motion_compensate API 传 false 行为不变；生效范围=合并插帧 GL/DX12 |
| 验证 | 质量门 PASS（warp alpha 下游消费点全核、push constant 四方一致、红线逐 token 对照）；两测试目标 Release 编译 0 error |

**Push constant 约定**：GLSL uniform 一律命名 `push_constant_1_N`（全 int，N 与 HLSL cbuffer b0 字段顺序严格一致；float 参数以 uint32 位表示传入，着色器侧按位还原）。GL/DX12 共用同一套 `make_xxx_push_constants` 构造（与 AI 模块约定一致）——新增着色器参数时两份着色器文本与构造函数三处须同步。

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

# 实时相机 GPU demo ×2（交互式 GUI，需摄像头硬件；无摄像头时打印提示后正常退出）
# 经 CV/gpu/gpu.h 真实 include 编译（gpu.h 修复后的可编译性验证载体），链接补 GLEW::GLEW + OpenGL::GL
cmake --build build --target test_cv_camera_interpolation test_cv_camera_upscale
build/tests/Debug/cv/test_cv_camera_interpolation.exe   # 3x 插帧对比（argv[1] 可指定相机 id，ESC 退出）
build/tests/Debug/cv/test_cv_camera_upscale.exe         # 2x 超分对比（argv[1] 可指定相机 id，退出打印 FPS 统计）
```

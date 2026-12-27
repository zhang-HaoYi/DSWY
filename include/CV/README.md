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
| `gpu/` | GPU 加速后端（RHI OpenGL/DX12 compute shader，5 算子双后端全支持）；着色器按文件拆分于 `gpu/shaders/`（每着色器 GLSL+HLSL 双变体，`namespace CV::gpu::shaders`），`compute_shaders.h` 保留为门面转发；大图 tile 切分保护 + 纹理/staging LRU 缓存 + 金字塔光流 + 插帧合并提交（RHI 批模式）+ 遮挡感知混合 + 低分辨率反向流 + FP16（rg16f）光流链路 + 插帧质量补偿（详见下方「GPU 加速后端」节） |
| `camera/` | 相机采集（OpenCV VideoCapture 封装；RgbCamera 单目 / StereoCamera 双目拼接 + 深度图 / RealSenseCamera 深度相机——打开提速/验收/兜底共享同源实现 `camera_backend_utils.h`（`CV::camera_backend`，header-only inline）：MSMF 提速 env（`_putenv` 关 HW_TRANSFORMS，须在任何 VideoCapture 前）+ 启动后端候选 DSHOW→CAP_ANY + DSHOW 请求 MJPG（唯一一次 set，失败由验收把关）+ 探测/验收帧 `cv::Exception` 捕获防 terminate + 6帧丢2预热实测 fps + 0.8×请求帧率验收门 + 协商成功记兜底重开 + 全败 reset 返回 false；RgbCamera 消费该工具且仍不 set 分辨率/帧率（行为兼容，成功日志含后端名+实测 fps）；GPU 深度四段管线：匹配→左右一致性→EMA 时域平滑，7 张常驻纹理复用；stereo_camera.cpp 保留本地同源实现（真机回归稳定，两处语义须保持一致）；**深度单位**：`CameraBase` 定义公共类型 `CameraIntrinsics`（针孔内参 POD）与 `DepthUnit`（disparity/meters），双目默认内置 HBVCAM-W2280U3-2 V22 规格推算的名义标定（fx=fy=1000、基线 0.06m）把视差按 `Z = fx*B/d` 换算成公制米（无效 0.0f），`set_calibration` 传全 0 退回视差（无效 -1000.0f），`depth_unit()` 可查；**RealSenseCamera**（`realsense_camera.h`）走 librealsense2 的 `rs2::pipeline` 拉彩色 BGR8 + 深度 Z16 + IR1/IR2 Y8 四路 640×480@30 硬件同步流，深度直出米（无效 0.0f，`depth_unit()` 恒 meters），`align_to_color` 默认开（深度重投影到彩色坐标系，尺寸=彩色分辨率；红外无法对齐，三图尺寸可能不一致），`depth_scale()`/`get_depth_intrinsics()`/`get_color_intrinsics()` 可查，`set_option`/`get_option` 透传 SDK 选项，`enumerate_realsense_devices()` 给索引口径；公有头 PIMPL 零 SDK 泄漏，`src/CV/CMakeLists.txt` 用 `find_package(realsense2 CONFIG QUIET)` 条件编入实装 TU 或 stub TU（互斥），无 SDK 时类仍存在但所有方法返回 false；`on_preview()` 虚钩子覆写为 RGB/深度伪彩/IR1/IR2 四面板（单通道 IR 贴画布前须转三通道）；**`enumerate_cameras` 提速（2026-10-14）**：探测前补调 `ensure_msmf_fast_open()` + MF 预筛（`count_video_inputs_win_mf` 毫秒级计数收缩上界 `min(max_probe, n+1)`）+ 后端候选 DSHOW 优先 + 单索引 detach 线程 3s 超时保险（禁用 std::async）+ 构造/读帧全程接 cv::Exception，回滚开关 `CV::k_use_fast_probe`） |
| `capture/` | 系统截图（GDI / GDI+ / BitBlt 三方案，scheme 统一 API，支持全屏/指定窗口抓取）+ 窗口管理 |
| `capture/screenshot_hook/` | 联合聚合统一入口（`dswy_cv_screenshot_hook`：六 scheme 切换，dx12/opengl/vk 经 rhi present 钩子抓帧转 cv::Mat，context 注入） |
| `io/` | stb_image 图像加载/保存 |

## 依赖

- OpenCV 4.x（图像处理核心）
- RHI（GPU 后端）
- librealsense2（RealSense 深度相机；CONFIG QUIET 探测，未找到时降级 stub，需随 exe 部署 realsense2.dll）
- stb_image（IO）
- nlohmann/json（hash_library 序列化）
- GDI / GDI+ / BitBlt（Windows 系统截图，三方案独立实现，输出 cv::Mat BGR）
- runtime（线程池异步抓取 / MemoryToken+BufferPool 帧缓冲 / TypeRegistry scheme 分派）
- rhi hook（`dswy_rhi_hook`：联合聚合库 `dswy_cv_screenshot_hook` 经 rhi present 钩子抓 dx12/opengl/vk 帧，rhi 不反向依赖 CV）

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

// 系统截图（GDI，全屏）：scheme 与抓取范围正交
#include "CV/capture/screenshot/screenshot.h"
auto shot = CV::capture::screenshot::grab_screenshot(
    CV::capture::screenshot::capture_scheme::gdi,
    CV::capture::screenshot::capture_scope::full());
if (shot.ok()) cv::imwrite("shot.png", shot.value()); // BGR cv::Mat

// 联合聚合库（链接 dswy_cv_screenshot_hook）：同一 API 六 scheme 切换
#include "CV/capture/screenshot_hook/screenshot_hook.h"
// rhi::context* ctx = ...;  // 宿主创建并 initialize()
// auto frame = CV::capture::screenshot_hook::grab_screenshot_with_context(
//     CV::capture::screenshot::capture_scheme::dx12,
//     CV::capture::screenshot::capture_scope::full(), ctx);

// 双目相机（StereoCamera：拼接帧自动拆分左右目 + 深度图）
// 启动：后端候选 DSHOW→CAP_ANY 逐个「打开→分辨率协商→探测帧→实测帧率验收」
//       （读 6 帧丢 2 帧预热、实测 ≥0.8×请求帧率才通过），MJPG 请求置于协商之后
CV::StereoCamera stereo;
stereo.init(0, CV::StereoCamera::stereo_layout::automatic, cv::Size(640, 480)); // 布局自动判定（显式指定则强制校验）
stereo.start();
cv::Mat left, right, depth;
stereo.get_left_image(left);            // 左目帧
stereo.get_right_image(right);          // 右目帧
stereo.get_depth_image(depth);          // 深度视差图：GPU 四段管线（匹配→左右一致性→EMA 时域平滑，7 张常驻纹理复用），GL 不可用自动回退 cv::StereoSGBM
stereo.stop();
// 参数可运行中调整（加锁快照，下一次计算生效）：uniqueness_ratio 默认 5（R2.3 视差轴平滑后下调）、
// lr_check 左右一致性开关（仅 GPU 路径）；Census 诊断经 DSWY_CENSUS_DIAG /
// DSWY_CENSUS_DIAG_EVERY 环境键开启（旧 MYLIB_ 键兼容回退，见 camera/stereo_camera.md）
```

## GPU 加速后端（gpu/）

`GpuBackend`（经 `ComputeManager` 单例）提供 RHI OpenGL/DX12 双后端 compute 加速，便捷入口 `CV/gpu/gpu.h`（header-only inline 转发层；2026-10-02 已修复陈旧引用——include 改指 `gpu_backend_decl.h` 防 header-only 分支与库内 gpu_backend.obj 重复定义（LNK2005）、`interpolate_fixed` 陈旧名更新为 `interpolate`、`cas_sharpen` 转发恢复）。原先的交互式相机 demo 已按 STANDARDS §4.2/§4.6 摘除；当前 `CV/gpu/gpu.h` 由 `tests/cv/test_cv_config.cpp` 真实 include 覆盖，`CV/gpu/gpu_backend.h` 的默认 header-only 分支由 `tests/cv/test_cv_gpu_header.cpp` 真实 include 覆盖。

```cpp
#include "CV/gpu/gpu.h"

CV::gpu::initialize();                     // 后端自动选择（可显式指定 directx12/opengl）
CV::gpu::get_current_backend();            // 查询当前后端

CV::gpu::upscale(input, 1920, 1080);       // Lanczos 放大（GPU 失败自动回退 CPU）
CV::gpu::cas_sharpen(input, cfg);          // CAS 锐化（R3 新增；cfg.sharpness∈[0,2]、contrast∈[0,1] 夹取对齐 CPU；无 CPU 回退，失败返回空 Mat）
CV::gpu::interpolate_frame(prev, curr, 0.5f);   // 单帧插值（光流→warp→blend 链路）
CV::gpu::interpolate_frames(prev, curr, 2);     // 2x 插帧（GPU 全败回退 CPU）
```

**DX12 支持矩阵**：5 个算子（upscale / compute_optical_flow / motion_compensate / blend_frames / cas_sharpen）GL 与 DX12 双路径全支持，`generate_interpolated_frame` 插帧链路（光流→双向 warp→混合）DX12 首次可用。DX12 侧公共脚手架 `Dx12ComputeFramework`（RAII，三段式提交：上传+UAV 过渡 → dispatch → 归位+读回拷贝，段间提交等待）。

**大图 tile 切分**：5 个着色器 GLSL+HLSL 均带 `tile_offset`/`tile_end` 参数，整图纹理常驻 + 按 tile（保守上限 2048，按设备 `max_compute_work_group_count` 收紧）多次 dispatch；超纹理上限（`GL_MAX_TEXTURE_SIZE` / 16384）仍硬拒绝回退 CPU。

**资源缓存**：`gpu_texture_cache` 双 LRU（GL 纹理 + DX12 staging，各容量 8），键 `w|h|format|slot`；同尺寸同格式跨调用复用，消除逐帧创建/销毁开销。

**插帧合并提交（R5/R6）**：`generate_interpolated_frame_dx12_impl` 将插帧链路合并为最少同步次数的提交序列——新增 `gpu/shaders/flow_upsample_shader.h`（GLSL+HLSL，rg32f 双线性×2 上采样光流初值，层间不再回 CPU resize），RHI 批模式只合批**无 image 依赖**的 dispatch 组（正/反向光流合批、warp×2 合批），批间以 `end_batch_submit` 全同步为界：levels==2 同步 21→7 次；levels==3 共 9 次（上传→full-search(L2 正反)→[upsample 批+refine 批]×2→warp→blend→读回）。**批模式 view 保活约束（关键维护陷阱）**：批内多 pass 的 texture view 若为局部对象，pass1 析构后 pass2 新建恰好同地址（`make_unique` 堆 LIFO），而 RHI 描述符缓存指纹用 view 对象指针 ⇒ pass2 错误复用 pass1 的描述符集（反向纹理永不写入、静默垃圾）——批内多 pass view 必须创建即入 `view_keepalive` 容器保活至批尾（析构晚于 `end_batch_submit` 的 `submit_and_wait`）；插帧中间纹理 8 个局部持有不走缓存（LRU 容量 8 不够，避免驱逐悬垂）。

**遮挡感知混合（R10）**：DX12 合并多帧插帧新增遮挡感知 blend，消除运动边缘拖尾伪影（面条）——新增 `gpu/shaders/flow_consistency_shader.h`（前后向流一致性检测：沿前向流投影再沿后向流折返得往返误差，经软坡度线性衰减得可靠度 `vis=clamp((k_vis_err_high−err)/(k_vis_err_high−k_vis_err_low),0,1)`（k_vis_err_low=0.5、k_vis_err_high=2.0），单 dispatch 一次产出正反两张 r32_float 可见性图）与 `gpu/shaders/frame_blend_occlusion_shader.h`（5 绑定：双补偿帧 + 双 vis + 输出，不读光流场；权重 w1=(1−t)·vis1、w2=t·vis2 归一化，sum<1e-4 回退固定权重 (1−t, t)，vis 在 coord 直读——warp 用 coord 处的流，可靠度同定义于 coord，间接采样会边缘错位致门控与内容错配）；管线 ⑦½ 一致性批插在 median 批后、warp 批前（levels==3 合并路径同步次数 10→11），blend 批按 `config.occlusion_aware` 分支；门控 `occlusion_aware`（`interpolation_config.h` 新增字段，默认 true）&& DX12 `TypedUAVLoadAdditionalFormats`——关闭或设备不支持时与既有行为完全一致（零新增开销），GL 路径忽略该字段、行为不变。

**金字塔光流**：`CV::interpolation::config::pyramid_levels`（默认 2，clamp[1,4]，最粗层 <32px 自动减层）——顶层全搜索，其余各层以「上层 flow ×2 上采样（R5 起 GPU `flow_upsample_shader` 完成，不回 CPU）」为初值 ±2 像素局部细化；levels==3 顶层 160×120，较 levels=2（顶层 320×240 全搜索 ±16 穷举 ≈ 540 亿次 SAD）运算量降 30 倍，实时相机 demo 显式 `pyramid_levels=3`（库默认 2 不动）；`pyramid_levels==1` 与旧版纯全搜索行为一致；DX12 不支持 `TypedUAVLoadAdditionalFormats` 时自动回退单层并告警。R14 起反向流可整体降采样：`low_res_backward`（默认 true，仅 DX12 合并插帧 multi_level 生效）——反向流只在金字塔最粗层做 full-search，再经 1 个整图倍率自适应 upsample 批（`k_flow_upsample_scale_*`）上采样到全分辨率，省掉反向链 (levels−1) 个 upsample 批 + (levels−1) 个 refine 批；apply_median 时反向整图流复用 median 算子，一致性/warp 反向分支输入随之切换。

**亚像素光流（R11）**：`optical_flow_shader.h` 四个着色器（full-search/refine × GLSL/HLSL）在整数 argmin 后对 x/y 两轴独立抛物线拟合 `delta=clamp(0.5·(sad_m−sad_p)/(sad_m−2·sad0+sad_p),−0.5,0.5)`（denom≤1e-3 时取 0；±1 邻域越界先 clamp 回搜索范围——边界退化为有界单侧外推），输出流=整数 argmin+delta，消除整数格点 warp 边缘 ±0.5px 错位；配置 `flow_subpixel`（默认 true）关闭时与 R10 行为完全一致，下游（上采样/中值滤波/遮挡一致性）对分数流天然兼容零改动。R12 修正 warp 采样方向：光流为前向流、gather 重构采样点应为 `coord−ratio·flow`（减号），插帧各调用点已改传负 ratio（公共 warp 原语语义不动）——此前传正 ratio 使 warp 内容沿运动反向偏移（面条/碎片化的根因）。R13 收尾快速移动碎片化：合并插帧泛化 levels==4（顶层 1/8 分辨率 full-search ±16 ⇒ 全分辨率有效 ±128px，demo 配 4 层）；vis 图改单张 rg32f 并新增 ⑦¾ 空间中值批（复用 `flow_median` 算子，x/y 分量独立 3×3 中值），遮挡 blend 读中值后 vis（绑定 5→4），消除遮挡边界逐像素权重碎片切换。

**减计算量（R14）**：`interpolation_config.h` 新增三字段——`block_size`（默认 8，clamp [4,16] 偶数，GL/DX12 单算与合并路径 6 处硬编码调用点全部下传）；`refine_static_skip`（默认 true，refine 着色器 |init.x|+|init.y|<0.25 时直接输出初值，跳过 25 次块 SAD 与拟合）；`low_res_backward`（默认 true，仅 DX12 合并插帧 multi_level 生效，见「金字塔光流」节）。四份光流 shader 的 `block_sad()` 增加 `sad_limit` 参数，累加中 `sad>=limit` 立即返回（返回值 ≥ 当前 min_sad，严格 `<` 比较下 argmin 逐位等价）；`flow_upsample_shader.h` 新增倍率自适应变体 `k_flow_upsample_scale_glsl/_hlsl`（采样 `s=(coord+0.5)·src/dst−0.5` 中心对齐双线性、幅值 ×(dst/src) 逐维缩放，专供反向整图批，levels≥3 时 4×/8× 正确；原 2× 算子逐位不变）。

**光流链 FP16 化（R15）**：RHI 层新增 `r16g16_float` 格式映射（`rhi` types/gl_utils/dx12_utils/dx12_texture_staging：GL_RG16F/GL_RG/GL_HALF_FLOAT、DXGI_FORMAT_R16G16_FLOAT、format_bytes=4）；光流链 rg32f→rg16f 全链切换（着色器 14 处 GLSL 声明 + gpu_backend.cpp 21 处 staging 格式；shader 内 SAD/中值/一致性累加保持 FP32，半精度尾数 10bit 对 ±128px 位移误差 <0.01px；R16G16_FLOAT UAV load 与 rg32f 同属 `TypedUAVLoadAdditionalFormats` 门控，零新增回归面）；CPU 边界 half↔float 转换工具（bit 级 RNE，denormal/inf/NaN 全处理）+ 转换点配对（GL/DX12 上传 half ×5、读回 float ×2），合并插帧路径流全程 GPU 内零转换；公共 API 语义不变（CV_32FC2）。DX12 单算路径层间改 GPU 上采样（消除 2×(levels−1) 次 CPU 回读+resize+上传，新槽位 44/48+l/52+l）。

**插帧质量补偿（R16）**：warp 着色器（`motion_compensate_shader.h`，恒开启）双线性 4 邻域 clamp 前在图内计数 n，输出 alpha=n·255/4 软空洞标记（rgb 仍为 clamp 后插值，rgba8 通道语义扩展）；`hole_filling`（默认 true）——frame_blend/frame_blend_occlusion 混合权重乘采样有效性后归一化，单侧空洞自动由另一侧填充，双侧空洞（sum<1e-3）回退原样混合；`edge_aware_blend`（默认 true，仅遮挡 blend）——两补偿帧色差 `d=|c1−c2|/255` 经 smoothstep(0.10,0.25) 得 conf，`color=mix(dominant, mixed, conf)`：平滑区归一混合、跨物体边缘区偏向 vis 胜者避免混色。两开关关闭时输出与改动前逐位一致（frame_blend 关闭分支不读 alpha）；独立 blend_frames/motion_compensate API 传 false 行为不变；生效范围=合并插帧 GL/DX12。

**Push constant 约定**：GLSL uniform 一律命名 `push_constant_1_N`（全 int，float 参数以 uint32 位表示），N 与 HLSL cbuffer b0 字段顺序严格一致，GL/DX12 共用同一套 `make_xxx_push_constants` 构造（与 AI 模块约定一致）。

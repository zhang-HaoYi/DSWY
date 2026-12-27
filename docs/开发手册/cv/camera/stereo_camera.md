# stereo_camera 模块手册

> 模块文件：`include/CV/camera/stereo_camera.h` + `src/CV/camera/stereo_camera.cpp`
> 职责：`StereoCamera` —— 双目相机。用单个 `cv::VideoCapture` 读取宽×2 或高×2 拼接帧，拆分左右目，在专用深度线程上算深度图（RHI OpenGL 计算着色器优先，失败回退 CPU `cv::StereoSGBM`）。默认内置目标设备标定，把视差换算成公制米输出；标定置无效时退回视差。
> 交叉链接：[camera_base.md](./camera_base.md)（`CameraIntrinsics` / `DepthUnit`）、[camera_backend_utils.md](./camera_backend_utils.md)、[rgb_camera.md](./rgb_camera.md)、[realsense_camera.md](./realsense_camera.md)（同族深度相机，深度口径对照）、[depth_colormap.md](./depth_colormap.md)（米制深度 → 伪彩：百分位裁剪，本模块深度图的下游消费方）、[../gpu/shaders/stereo_depth_shader.md](../gpu/shaders/stereo_depth_shader.md)、[../gpu/gpu.md](../gpu/gpu.md)

目录：
1. [模块定位](#1)
2. [引入方式与依赖](#2)
3. [类型定义](#3)
4. [API 参考](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)
8. [待确认](#8)

<a id="1"></a>
## 1. 模块定位

| 项 | 说明 |
|---|---|
| 职责边界 | 打开双目设备、拼接帧拆左右目、算视差、按标定把视差换算成公制米；库内接好极线校正（rectify/remap）通路，但不做点云、不做真机标定/采集工具、不做 Q 重投影换算（Q 仅随标定保存） |
| 与 `RgbCamera` 的差异 | 多三件事：拼接几何协商、独立深度线程、内存池中间缓冲。采集循环与缓存机制仍由 `CameraBase` 承担 |
| 与 `RealSenseCamera` 的差异 | 深度是自己算的（GPU 四段 dispatch / CPU SGBM），因此有深度线程、内存池、标定结构与单位切换；RealSense 的深度是设备直出米，无这些设施。两者对外 API 形状一致，深度判据统一为 `z > 0` |
| 与 `camera_backend_utils` 的关系 | 不复用它。本模块自带一套更严的候选选择流程（多了 MJPG 切换、拼接尺寸校验、帧率验收、兜底重开），因为双目拼接流的后端行为与单目差异大 |
| 关键设计 1 | GL 上下文与创建线程亲和。所有 GL 调用（建管线、dispatch、销毁前解绑）独占专用深度线程，采集线程与用户线程一律不可触碰 |
| 关键设计 2 | `cap_ture_frame` 只写左右目成对缓存并唤醒深度线程，绝不写 `depth`。深度是异步产物，取不到属正常 |
| 关键设计 3 | 左右目在同一把锁内成对替换，保证两个 getter 拿到的是同一帧的两半 |
| 关键设计 4 | 中间缓冲来自 `runtime::memory::BufferPool`，对外交付的 `cv::Mat` 一律 `clone()` 出池 |
| 关键设计 5 | 后端选择以实测帧率为准，不以 `CAP_PROP_FPS` 为准。打开速度和帧率冲突时帧率优先 |
| 关键设计 6 | **视差→米的换算在深度线程写缓存之前完成**（`depth_compute_once` 内），使缓存内容与 `depth_unit()` 恒一致，不存在"声明米而缓存是视差"的窗口期，`get_depth_image` 只 `clone` |
| 关键设计 7 | 标定与视差参数用**两把独立的锁**（`m_calibration_mutex` / `m_depth_params_mutex`）。共用一把会让用户的标定查询被每帧参数快照阻塞 |

<a id="2"></a>
## 2. 引入方式与依赖

```cpp
#include "CV/camera/stereo_camera.h"    // 必须直接包含：CV/cv.h 不含本头
```

> ⚠️ `include/CV/cv.h` 只聚合了 12 个子头，`camera/stereo_camera.h` 不在其中（`rgb_camera.h` 在）。只用 `cv.h` 的代码看不到 `StereoCamera`。

```text
stereo_camera.h
├── #include "camera_base.h"            → 传递引入 camera_backend_utils.h、opencv2/videoio、
│                                          message/print.hpp、thread/pool.hpp、(Windows) MF 头
├── #include <memory> / <mutex> / <thread> / <condition_variable>
├── #include "runtime/memory/buffer_pool.hpp"   → MemoryToken、BufferPool
└── namespace rhi 前向声明：context、device、compute_shader_dispatcher、texture
     （成员是 unique_ptr，完整类型只在 .cpp 可见，公有头不暴露 RHI 依赖）

stereo_camera.cpp 额外引入
├── <opencv2/calib3d.hpp>     StereoSGBM、filterSpeckles
├── <opencv2/imgproc.hpp>     cvtColor
├── <opencv2/videoio.hpp>     VideoWriter::fourcc
├── "CV/gpu/shaders/stereo_depth_shader.h"   三段 GLSL 源串
├── <rhi/rhi.h>、<rhi/compute_shader.h>      create_context、backend_registry、dispatcher、descriptor_binding
├── <rhi/opengl/gl_context.h>                gl_context::done_current（深度线程退出前解绑）
├── <rhi/opengl/gl_resources.h>              gl_texture 的 upload_data / readback_pixels
└── "thread/pool.hpp"         仅用于 init 时检查线程池是否已初始化
```

链接：`dswy_CV` 静态库已含本 `.cpp`，PUBLIC 依赖 `dswy_message`、`dswy_rhi`；`runtime::memory::BufferPool` 由 `dswy_runtime` 提供（随工程既有链接关系），OpenCV 与 RHI 后端注册由上层负责。

<a id="3"></a>
## 3. 类型定义

### 3.1 `enum class StereoCamera::stereo_layout`

| 枚举值 | 语义 | 设备请求尺寸 | 备注 |
|---|---|---|---|
| `automatic` | 自动探测 | 先试宽×2，不中再试高×2 | 探测成功后 `m_layout` 仍保持 `automatic`，实际方向存 `m_resolved_layout` |
| `top_bottom` | 上下拼接 | 高×2 | 显式指定时强制校验，方向不符则 `init` 失败 |
| `left_right` | 左右拼接 | 宽×2 | 同上 |
| `dual_device` | 双独立设备 | 不适用 | 预留未实现。传入 `init` 会告警并返回 `false` |

`layout()` 返回的是 `m_layout`（构造入参），不是判定结果。要拿实际方向请用 `layout()` 前先确认传入的不是 `automatic`，否则判定值不在此接口暴露（`m_resolved_layout` 是私有成员且无 getter）。

> 💡 后果：`init(device_id, stereo_layout::automatic, ...)` 成功后，`layout()` 恒返回 `automatic`。需要知道实际拼接方向时，只能自己按 `get_left_image` / `get_right_image` 能否同时取到来判断，或在 `init` 时显式指定方向。

### 3.2 `struct StereoCamera::stereo_depth_params`

| 字段 | 类型 | 默认值 | 约束 | CPU 路径用法 | GPU 路径用法 |
|---|---|---|---|---|---|
| `min_disparity` | int | 0 | 可为负 | 直接传 `StereoSGBM::create` | push_constant[3]，[4] = `min + num` |
| `num_disparities` | int | 96 | CPU 要求 >0 且 16 倍数 | `<=0` 时改 96，再向上取整到 16 倍数 | `<=0` 或 `>96` 直接判失败回退 CPU；不取整 |
| `block_size` | int | 9 | 奇数且 `>=3` | `<3` 钳 3；偶数 `+1` | `<3` 或 `>16` 判失败回退 CPU；不钳正 |
| `p1` | int | 200 | `p2 > p1` | 不满足时 `p2 = p1 + 1` | 不消费 |
| `p2` | int | 800 | 同上 | 同上 | 不消费 |
| `uniqueness_ratio` | int | 5 | 百分比，负值 GPU 钳 0 | 原样传 SGBM（不校验负值） | 作用于视差轴平滑后的代价曲线；`<0` 钳 0 表示关检验 |
| `speckle_window_size` | int | 100 | `<=0` 关闭 | 原样传 SGBM | 由 CPU 侧 `cv::filterSpeckles` 执行（GPU 路径也算完再过滤） |
| `speckle_range` | int | 32 | `<=0` 时按 `maxDiff=0` 过滤而非跳过 | 原样传 SGBM | 乘 `DISP_SCALE=16` 后传 `filterSpeckles` |
| `prefer_gpu` | bool | true | 无 | 决定是否先试 GPU | 同 |
| `lr_check` | bool | true | 仅 GPU 消费 | 不消费 | `false` 时跳过反向匹配与 combine 段，输出正向视差 |
| `census_enabled` | bool | true | 仅 GPU 消费 | 不消费 | `true` 用 `k_stereo_depth_census_glsl` + 左/右两次 census 预计算；`false` 走原 SAD 路径 `k_stereo_depth_glsl`，输出与旧版逐像素一致（T5 C2 实跑钉死） |
| `census_uniqueness_ratio` | int | 20 | 仅 census 路径消费；绝对余量 ×10，单位 Hamming 位，`<0` 钳 0 | 不消费 | 着色器按 `push_constant_1_5 / 10.0` 作绝对余量；默认 20 对应 2 位，与 SAD 路径的百分比默认 5 分开给 |
| `census_uniqueness_explicit` | bool | false | 哨兵：census 阈值是否由用户显式钉住；由 `set_depth_params` 按入参 `census_uniqueness_ratio` 是否等于库默认 20 自动推断（非默认值置 true，等于默认值保留入参） | 不消费 | `true` 时兼容映射让位，census 阈值原样生效（「显式设 20 钉住 20」的逃生通道） |

默认值口径差异要点：CPU 与 GPU 对非法值的处理策略不同。CPU 走"清洗"（钳正、取整、凑奇数），GPU 走"拒绝"（直接 `return false` 让上层回退 CPU）。因此同一份参数（例如 `num_disparities = 48`）在 CPU 会被取整成 64，在 GPU 会按 48 执行；`num_disparities = 112` 在 CPU 取整成 112 正常跑，在 GPU 超过 96 直接回退 CPU，两路结果宽度不同。

#### 3.2.1 Census 唯一性阈值的库侧兼容映射（T5 修复）

背景：SAD 路径与 Census 路径的唯一性阈值是两个独立字段（默认值分开给：SAD 5 / Census 20，用户裁定）。调用方用 `uniqueness_ratio = 0` 表达"关闭唯一性检验"时，Census 路径此前完全忽略该意图，仍按 `census_uniqueness_ratio = 20`（margin = 2 位）逐像素剔除；真实低纹理场景中描述子大面积并列，导致有效像素被清空（T5 质量轮阻断项）。修复在不改对外两字段默认值、不改判据方向的前提下，于 `stereo_depth_gpu` 取值处做兼容映射。

映射规则（按优先级从上到下命中即止）：

| 条件 | 生效的 census 阈值 | 说明 |
|---|---|---|
| `census_uniqueness_explicit == true` | `census_uniqueness_ratio`（负数钳 0） | 用户显式钉住，映射完全让位 |
| `census_uniqueness_ratio != 20`（库默认） | `census_uniqueness_ratio`（负数钳 0） | 非默认值即视为用户显式设置 |
| `census_uniqueness_ratio == 20` 且 `uniqueness_ratio == 0` | 0 | SAD 侧显式关检验 → Census 侧同样关闭 |
| 其余（`census_uniqueness_ratio == 20`，`uniqueness_ratio != 0`） | 20（库默认，margin = 2 位） | 保持原默认行为 |

边界与不变量：

- 哨兵 `census_uniqueness_explicit` 由 `set_depth_params` 按"入参 `census_uniqueness_ratio` 是否等于库默认 20"自动推断：不等于 20 时置 `true`（非默认值一定是用户显式设置的，因为结构体默认成员就是库默认），等于 20 时保留调用方传入的 `explicit`（默认 `false` = 未显式，参与映射）。故「显式设 20 且不参与映射」须同时置 `explicit = true`（逃生通道，已由 `tests/cv/test_cv_stereo_depth_mapping.cpp` 的 `explicit_twenty_escape_hatch_is_reachable` 用例钉住）。映射值**不写回** `m_depth_params`，故 `depth_params()` 快照往返不会把隐式映射固化成显式值（demo 热键把 `uniqueness_ratio` 在 0↔5 间切换时，未显式的 census 侧随之在 0↔20 间切换）。
- 映射只作用于 Census 路径；SAD 路径始终用 `uniqueness_ratio`，口径不变。
- 阈值 0 = 关闭唯一性检验（着色器判据短路），负数钳 0；判据方向（`second < best + margin` 判歧义）不变。
- 库常量 `CV::k_default_census_uniqueness_ratio = 20` 是唯一的默认值来源，头文件默认成员与映射判定共用它，避免两处硬编码漂移。
- 真机扫值结论见 3.2.2；本映射解决的是"关检验意图丢失"，不替代默认值合理性（若需改默认值应真机扫值后另行裁定）。

#### 3.2.2 Census 诊断开关与真机扫值（T5 修复）

诊断日志默认关闭、零开销零行为变化，用环境变量门控：

| 环境变量 | 取值 | 作用 |
|---|---|---|
| `DSWY_CENSUS_DIAG` | `1` 打开，其余/未设置关闭 | 打开后在 Census 路径每 N 帧打两条 `[census-diag]`：左目 48 位全 0 描述子占比（低纹理塌缩代理指标）与最终有效率、当前 margin |
| `DSWY_CENSUS_DIAG_EVERY` | 正整数 N，默认 30 | 打点间隔帧数 |

规范键未设置或为空值时，`dswy::debug::env_on` 自动回退同名 `MYLIB_CENSUS_DIAG` / `MYLIB_CENSUS_DIAG_EVERY` 旧键（旧脚本行为逐位不变）；三个诊断键统合登记在 `include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake`。

一条诊断日志形如：`[census-diag] 帧=30 左目零描述子率=9.21% (84870/921600像素) margin=0.0位` 与 `[census-diag] 帧=30 最终有效率=5.36% (49368/921600) margin=0.0位`。真正的"代价并列率"需在 match 着色器内统计，本轮不改着色器，故以零描述子率 + 有效率两条读数替代。诊断含一次同步纹理回读，仅在开关打开时执行，生产默认路径不触碰。

真机扫值（2026-12-10，USB 双目设备 0，2560×720 拼接，同一场景，每档稳定 ≥3.5 s；伪彩用 `depth_to_colormap` + 1%/99% 百分位）：

| `census_uniqueness_ratio`（margin） | 有效率 | 深度伪彩 |
|---|---|---|
| 0（0 位，关检验） | 约 5.3%~5.7% | 边缘稀疏有效，黑底为主 |
| 5（0.5 位） | 约 4.4%~4.5% | 同上，略稀 |
| 10（1.0 位） | 约 3.6%~3.7% | 明显更稀 |
| 20（2.0 位，原默认） | 约 2.5%~2.9% | 最稀，近全黑 |

零描述子率约 9%~10%，与有效率随 margin 单调下降共同印证"低纹理描述子退化 + margin 剔除"的塌缩链。该场景整体有效率低（即使 margin=0 也只有约 5%），主因是 LR + speckle 二次过滤（见下）与场景本身纹理有限，并非单一 margin 造成。默认值建议：保持库默认 20 不变（本轮不改对外默认值，遵守"默认值真机扫值后定"的裁定；若后续要下调须另开真机多场景标定并改默认值常量）。

speckle / LR 联动 A/B（margin=0，同一场景）：

| 配置 | 有效率 |
|---|---|
| `speckle=0, lr=0` | 约 92.5% |
| `speckle=0, lr=1` | 约 29.3% |
| `speckle=100, lr=0` | 约 88.7% |
| `speckle=100, lr=1`（默认） | 约 5.8% |

结论：两层过滤的归因必须分开看（修复审查轮补了 SAD 对照臂才看清）。LR 一致性是**共模压制**——Census 从 92.5%→29.3%（×0.315）、同场 SAD 从 54.8%→28.8%（×0.526），两者都被压到约 29%，LR 之后 Census 与 SAD 已无差别；**speckle=100 才是差异项**——Census 29.3%→6.2%（×0.214），同场 SAD 28.8%→22.9%（×0.795）。故「Census 比 SAD 差」的那段差额主因是 speckle 的 `area <= 100` 门槛，而不是 LR。

据实修正的验收结论：margin 映射修复后 demo 场景有效率约 5.9%，相对方案 §2 的现状基线 13.8% 只有 0.43 倍、相对同场 SAD 22.9% 只有 0.26 倍——**这仍然构成有效像素塌缩，不是「未出现塌缩」**。用户「深度都剔除没了」的观感只从「全黑」改善为「很稀」，方案 §2「不低于现状」的验收口径未达成。

因此本轮不把「不改 speckle/LR 默认值」当作结论，而是明确处置方向：Census 输出经不起 `area <= 100` 的结构性原因是 3×3 代价聚合窗太小，低纹理区代价面大量并列、LR 后残留呈碎片化孤立点。修复轮已按用户 2026-12-10 裁定采用方向 B：把着色器代价聚合窗从 3×3 提到 5×5（`k_census_half` 1→2，LDS 由 21536 B 升到 23680 B），实测读数见 §3.2.3；speckle 门槛下调（方向 A，本审查实测 sp25 可达 15.62%）作为备选组合一并真机对照。

#### 3.2.3 5×5 聚合窗真机功能验收（T5 修复轮方向 B）

环境：USB 双目设备 0（2560×720 拼接，单目 1280×720），同一场景，每臂稳定 3.5 s。
**当前 dGPU（RTX 5060，LDS=49152 B），性能数据未取，留待明日核显基线**——本表全部是有效率与空间连贯性读数，与算力无关。

三臂对照（验收线：Census 有效率 ≥ 方案 §2 现状基线 13.8%）：

| 臂 | 配置 | 有效率（z>0） | `<=8m` 同基线口径 | 判定 |
|---|---|---|---|---|
| ① SAD 基线 | `uniqueness_ratio=5`、`speckle=100`、`lr=1` | 22.218% | 21.568% | 对照臂（同场实测） |
| ② Census 5×5 | `margin=0`、`speckle=100`、`lr=1` | **12.634%** | 12.119% | **0.92× 基线，未越线** |
| ③ Census 5×5 + speckle 25 | `margin=0`、`speckle=25`、`lr=1` | **22.853%** | 21.547% | **1.66× 基线，达标** |
| ④ Census 5×5 + speckle 0 | `margin=0`、`speckle=0`、`lr=1` | 32.474% | 30.551% | 2.35× 基线，但形态为散点 |

空间连贯性（对有效像素做 8 连通域标记；这是「散点 vs 成片」的可复现判据，只报百分比不够）：

| 臂 | 连通块数 | 最大块面积 | 面积中位数 | 面积>100 像素占全图 | 占有效像素 |
|---|---|---|---|---|---|
| ① SAD 基线 | 374 | **32562** | 111 | 22.034% | 99.2% |
| ② Census 5×5 | 482 | **2554** | 148 | 12.407% | 98.2% |
| ③ Census 5×5 + sp25 | 1875 | 4587 | 48 | 16.468% | 72.1% |
| ④ Census 5×5 + sp0 | 10651 | 7427 | **3** | 22.334% | 68.8% |

层级隔离（对照 3×3 版实测 93.105 / 29.323 / 88.655 / 5.840）：

| 层 | Census 5×5 | 3×3 版 | 逐层增益 |
|---|---|---|---|
| `speckle=0, lr=0`（匹配层） | 93.413% | 93.105% | +0.31 点 |
| `speckle=0, lr=1`（过 LR） | 32.589% | 29.323% | +3.27 点 |
| `speckle=100, lr=0`（过 speckle） | 90.812% | 88.655% | +2.16 点 |
| `speckle=100, lr=1`（默认） | 12.618% | 5.840% | **+6.78 点（2.16 倍）** |

同场 SAD 对照臂（归因必需）：`sp0/lr0` 54.804%、`sp0/lr1` 28.566%、`sp100/lr0` 49.161%、`sp100/lr1` 22.482%。

判读（据实，不迎合裁定）：

- **5×5 聚合窗判「部分有效」，未根治碎片化。** 有效率相对 3×3 版 2.16 倍改善（5.840%→12.618%，两轮 12.618/12.634 可复现），但空间连贯性仍是 Census 的结构性短板：同臂同场下最大连通块 SAD 32562 vs Census 2554（只有 SAD 的 1/12.7）。SAD 是「一个巨大主区域 + 少量碎片」，Census 是「大量中等碎块」——这正是用户截图上「沿轮廓/边缘的零碎红斑、成片区域全黑」的成因。
- **散点确实是 speckle 造成的（用户推断成立）。** 臂④（`speckle=0`）有效率 32.474% vs 臂②（`speckle=100`）12.634%，门槛单独吃掉 19.84 个百分点；但臂④ 连通块数高达 10651、面积中位数只有 3 像素——关掉 speckle 只是把大量微小碎片原样放出来，并不让像素连成面。故「关 speckle 换取有效率」是以形态为代价，不可直接采用。
- **层级归因与 3×3 轮同形态。** 匹配层 Census 本就优于 SAD（93.413% vs 54.804%）；LR 是共模压制（Census 93.4→32.6、SAD 54.8→28.6，都掉到约 30%）；speckle 是差异项（Census 32.6→12.6，×0.386；SAD 28.6→22.5，×0.787）。5×5 把 Census 的 speckle 衰减比从 ×0.214 改善到 ×0.386，这就是它起作用的机制证据：碎片变大后过门槛的比例提高，但没到 SAD 的 ×0.787。
- **验收结论：** 臂② 12.634% 为基线 13.78% 的 0.92 倍，**未越过 13.8%**；臂③ 22.853% 为 1.66 倍，**达标**。故 5×5 单独不足以达标，必须叠加 speckle 门槛调整（臂③）才越线——这是当前唯一同时满足「越线」与「形态可接受（面积>100 占有效 72.1%）」的组合。
- **下一步方向（未在本轮实施）：** ① 采纳「5×5 + Census 路径 speckle 25」组合（需多场景标定后改默认值）；② 继续加大聚合窗（7×7/9×9）或改加权聚合，但 LDS 与寄存器同步上涨（7×7 窗即 `lc_block[49]` = 98 个 uint 寄存器，spill 风险显著上升），须先做性能与 LDS 核算；③ 在 `filterSpeckles` 前加 3×3 形态学闭运算把邻近碎块连起来再过 area 门槛——等价于降门槛但保留去孤立点能力，属 CPU 后处理、不改着色器，可作并行方案。

### 3.3 输出格式约定

深度图的单位**不是恒定的**，由 `depth_unit()` 给出。两套口径并存：

| 输出 | 类型 | 值域与哨兵 |
|---|---|---|
| `get_left_image` / `get_right_image` | 与设备探测帧同 `type`（多为 `CV_8UC3`），尺寸 = `m_mono_size` | 无特殊约定 |
| `get_depth_image`（标定有效，**默认**） | `CV_32FC1`，尺寸 = `m_mono_size` | 像素值 = **公制米**（`Z = fx × baseline_m / d`）。无效像素为 `0.0f`，有效判据 `z > 0` |
| `get_depth_image`（标定无效） | `CV_32FC1`，尺寸 = `m_mono_size` | 像素值 = **视差**（像素单位，非定点）。无效像素为 `-1000.0`，有效判据 `> -999.f` |
| 内部左右灰度 | `CV_8UC1` | 由 `convert_to_gray` 生成，池缓冲 |

分单位说明（**这是本模块最容易踩的坑**，单位变了无效哨兵就变了）：

| 口径 | `depth_unit()` | 有效判据 | 无效哨兵 | 哨兵来源 |
|---|---|---|---|---|
| 米制（标定有效） | `DepthUnit::meters` | `z > 0.0f` | `0.0f` | `depth_compute_once` 换算时把 `d <= 0` 的像素写成 `0.0f` |
| 视差（标定无效） | `DepthUnit::disparity` | `> -999.f` | `-1000.0f` | 着色器 `k_disp_invalid` 与散斑过滤共同写入 |

> ⚠️ 视差哨兵为什么是 `-1000.0` 而不是 `-1`：旧约定 `-1.0` 已废弃——视差允许为负（`min_disparity` 可负），`-1` 会与合法视差混淆。左右一致性检验层以"视差 `<= -999`"判无效。

> ⚠️ **视差域唯一哨兵是 `-1000.0f`，CPU 与 GPU 两路同口径**。GPU 侧由着色器 `k_disp_invalid`（`include/CV/gpu/shaders/stereo_depth_shader.h`）写入；CPU 侧原先直接沿用 `cv::StereoSGBM::compute` 的原生无效约定 `minDisparity - 1`（默认 `min_disparity = 0` 时即 `-1.0f`，`convertTo` 后仍是 `-1.0f`），会被消费方误判成合法视差 `-1 px`。现由 `include/CV/camera/stereo_depth_filter.h` 的 `kDisparityInvalid` 与 `normalize_disparity_sentinel(disparity, min_disparity)` 统一改写：判据是 `<= min_disparity - 1`（**不是** `<= 0`，因为 `min_disparity` 允许为负），命中即写 `kDisparityInvalid`。该函数是幂等的，重复调用不改变已归一化的图。米制模式下此改动无可见影响（`disparity_to_meters` 的 `d <= 0` 判据本就吃掉 `-1.0f`），但视差模式下它把 `-1.0` 的真错判消除。

> ⚠️ **米制下判据是 `z > 0`，不是 `> -999.f`**。米制没有负值，用 `> -999.f` 过滤会把无效像素（`0.0f`）当有效值统计，深度最小值恒为 0、均值被拉低。消费方必须先读 `depth_unit()` 再决定过滤条件，**不要硬编码任何哨兵值**。

### 3.4 `struct StereoCamera::stereo_calibration`

双目标定（单目内参 + 基线），决定 `get_depth_image` 输出视差还是公制米。定义在 `include/CV/camera/stereo_camera.h`，`StereoCamera` 类内。

| 字段 | 类型 | 默认值 | 单位 | 语义 |
|---|---|---|---|---|
| `intrinsics` | `CameraIntrinsics` | 见下 | 像素 / 无 | 单目内参（`fx` / `fy` / `cx` / `cy` / `width` / `height`）；左右目共用同一组 K |
| `baseline_m` | `float` | 见下 | 米 | 双目基线 |
| `left_distortion` | `cv::Vec<float,5>` | `{0,0,0,0,0}` | 无量纲 | 左目畸变系数，顺序 `[k1,k2,p1,p2,k3]`：`k1/k2/k3` 径向、`p1/p2` 切向；全零 = 无畸变 |
| `right_distortion` | `cv::Vec<float,5>` | `{0,0,0,0,0}` | 无量纲 | 右目畸变系数，顺序同上；左右真机可能不同，共享一组时调用方把同值拷两份 |
| `R` | `cv::Matx33f` | `cv::Matx33f::eye()` | 无量纲 | 右目相对左目的 3×3 旋转矩阵（行优先），默认单位阵 |
| `T` | `cv::Vec3f` | `{baseline_m,0,0}` | 米 | 右目相对左目的平移向量，默认仅 x 正向平移一个基线；成员初始化引用同结构先声明的 `baseline_m`，聚合初始化传自定义基线时 x 同步 |
| `R1` | `cv::Matx33f` | `cv::Matx33f::eye()` | 无量纲 | 左目校正旋转（`cv::stereoRectify` 输出），未校正时为单位阵 |
| `R2` | `cv::Matx33f` | `cv::Matx33f::eye()` | 无量纲 | 右目校正旋转（`cv::stereoRectify` 输出），未校正时为单位阵 |
| `P1` | `cv::Matx<float,3,4>` | 全零 | 像素 | 左目校正投影矩阵（`cv::stereoRectify` 输出），未填时全零 |
| `P2` | `cv::Matx<float,3,4>` | 全零 | 像素 | 右目校正投影矩阵（`cv::stereoRectify` 输出），未填时全零 |
| `Q` | `cv::Matx44f` | 全零 | 米 | 重投影矩阵（`cv::stereoRectify` 输出）；由 `set_calibration` 成功校正时填入，本模块仅保存、不做 Q 重投影换算（见 Q17） |
| `rectified` | `bool` | `false` | 无 | 校正输出是否就绪的显式标记；`stereoRectify` 成功并填好 R1/R2/P1/P2/Q 后置 `true`，失败/默认 `false` |

> ⚠️ 字段顺序即 `cv::calibrateCamera` / `cv::stereoCalibrate` 的畸变输出顺序 `[k1,k2,p1,p2,k3]`（OpenCV 默认 5 参数模型）；不要按 `[k1,k2,k3,p1,p2]` 填。`R` / `T` 与 `Q` 的平移口径同为米，与 `baseline_m` 一致。

成员函数：

```cpp
bool valid() const;         // intrinsics.valid() && baseline_m > 0.0f，语义原样，不检查畸变/外参/校正输出
bool valid_rectify() const; // valid() && rectified，是否已具备可用极线校正
```

`valid()` 语义保持原样（只查内参与基线），因此默认标定与缺参行为逐像素不变；`valid_rectify()` 才是「标定有效且校正输出已就绪」的判据，`depth_compute_once` 据此决定是否 remap。`CameraIntrinsics` 是 `include/CV/camera/camera_base.h` 里的公共类型（字段表见 [camera_base.md](./camera_base.md) §3.4），`valid()` 判据为 `width > 0 && height > 0 && fx > 0 && fy > 0`。

**默认值来自规格推算，不是实测标定**：

| 字段 | 默认值 | 来源 |
|---|---|---|
| `fx` / `fy` | `1000.0f` | EFL 3.0mm ÷ 像素尺寸 3μm = 1000 px |
| `cx` / `cy` | `640.0f` / `360.0f` | 1280×720 的图像中心 |
| `width` / `height` | `1280` / `720` | 目标设备 HBVCAM-W2280U3-2 V22 的输出分辨率 |
| `baseline_m` | `0.06f` | 60mm，用户实测两相机中心间距 |

换算公式：

```text
Z(m) = fx × baseline_m / d        默认值下即 Z = 1000 × 0.06 / d = 60 / d
```

> ⚠️ **这是名义值不是实测标定**。EFL 3.0mm / 像素 3μm 得 `fx = fy = 1000` 是理想值，实际镜头畸变、装配误差与真实基线都会带来系统偏差。生产使用前必须实测标定后用 `set_calibration` 覆盖。默认值的作用是"开箱即出米"，不是"开箱即准"。

> 💡 命名沿用本模块既有蛇形（`stereo_depth_params` / `stereo_layout`），按 STANDARDS §1.4 存量容忍与同模块一致性优先，不改成大驼峰；内部字段类型 `CameraIntrinsics` 是新建公共类型，按规范用大驼峰。

**负视差语义张力**（`min_disparity` 可负，但米制下负视差无意义）：

| 视差取值 | 视差模式输出 | 米制输出 |
|---|---|---|
| `d > 0` | `d` 原值 | `fx × baseline_m / d` |
| `d == 0` | `0.0` | `0.0f`（无物理意义：`Z → ∞`） |
| `-999 < d < 0`（负视差调试区间） | 原值（合法视差） | `0.0f`（**被写成无效**） |
| `d <= -999` | `-1000.0`（哨兵） | `0.0f` |

> ⚠️ 用户把 `min_disparity` 设为负值做调试时，米制下会看到大面积 `0.0f`——负视差算不出正距离（`Z` 为负无物理意义），这是**有意取舍**，不是 bug。需要观察负视差区间时把标定置无效退回视差模式（`set_calibration` 传全 0）。

**米制值域无上界**：`d → 0+` 时 `Z → +∞`，代码不做任何钳制。一个噪声像素视差 `0.06` 就是 `1000 m`。因此：

| 场景 | 后果 | 应对 |
|---|---|---|
| 全图 min-max 线性归一化做伪彩 | 一个 `600 m` 离群像素把量程撑到 600，真实 2m 场景全挤到色表低端（全蓝） | 用 `include/CV/camera/depth_colormap.h` 的百分位裁剪 + 固定量程钳制（见 [depth_colormap.md](./depth_colormap.md)） |
| 点云反投影 | 离群点把点云包围盒撑爆 | 反投影时传 `max_range`，或用百分位区间裁剪 |
| 统计/告警阈值 | 均值被极值主导 | 用中位数或先裁剪 |

视差模式没有这个问题：视差有天然上界（`num_disparities` 通常 96），离群值拉不动量程。

<a id="4"></a>
## 4. API 参考

### 4.1 `bool init(int device_id, stereo_layout layout, cv::Size mono_size, int fps = 30, bool show = false)`

完整初始化接口。流程见 §5.1。

| 参数 | 说明 |
|---|---|
| `device_id` | 设备索引，与 `CameraBase::probe_camera_index` 探测到的索引同一口径 |
| `layout` | `automatic` 自动探测；显式方向则强制校验；`dual_device` 直接失败 |
| `mono_size` | 单目分辨率。设备按 2 倍请求（宽×2 或高×2），最终以读回值和探测帧实际尺寸为准 |
| `fps` | 请求帧率。`<=0` 按 30 处理，同时决定帧率验收阈值 `0.8 × fps` |
| `show` | 传给基类采集循环，预览窗标题 `Stereo Camera <device_id>`，显示的是 `color`（左目） |

返回 `bool`。返回 `false` 的所有出口：

| 位置 | 日志级别 | 原因 |
|---|---|---|
| 入口 | err | 已初始化 |
| 入口 | war | `layout == dual_device` |
| 入口 | err | `mono_size.width <= 0` 或 `height <= 0` |
| 入口 | err | 线程池未初始化（`thread::get_pool().is_initialized()` 为假） |
| 候选循环后 | err | 所有后端连拼接分辨率协商都没通过 |
| 兜底重开后 | err | 兜底后端重开失败 |
| 显式校验 | err | 实际拼接方向与请求的 `left_right` / `top_bottom` 不符 |
| 交叉校验 | err | 探测帧实际尺寸换算的单目与读回值推导的单目不一致 |

副作用：成功时置 `m_is_initialized = true` 并启动深度线程；本函数不调 `start()`，采集循环仍由 `CameraBase::start()` 显式启动。

### 4.2 `bool init(int device_id, int fps = 30, bool show = false) override`

基类纯虚 `CameraBase::init(int, int, bool)` 的适配重载，内联转发：

```cpp
return init(device_id, stereo_layout::automatic, cv::Size(640, 480), fps, show);
```

存在理由：`CameraBase::init` 是纯虚，`StereoCamera` 原先只有签名不同的完整 `init`，导致本类是抽象类无法实例化。此重载补上覆写关系，默认单目 640×480 加自动布局。需要指定布局或分辨率时走 §4.1。

### 4.3 `bool init_dual(int left_device_id, int right_device_id, int fps = 30, bool show = false)`

预留接口，四个参数全部 `(void)` 忽略，打一条 `<StereoCamera> init_dual 未实现` 告警并返回 `false`。成员 `m_cap_right` 与 `m_is_dual` 已声明但未使用。

### 4.4 `bool get_left_image(cv::Mat& output)` / `bool get_right_image(cv::Mat& output)`

| 步骤 | 行为 |
|---|---|
| 1 | 锁 `m_pair_mutex` |
| 2 | 对应缓存 `empty()` 则返回 `false`（`output` 不被修改，保持原值） |
| 3 | `output = 缓存.clone()`，深拷贝出池后返回 `true` |

两个 getter 分别取锁，因此不保证跨调用同帧：先取左、期间采集线程替换缓存、再取右，会得到相邻两帧。要求严格同帧时不适用。

### 4.5 `bool get_depth_image(cv::Mat& output) override`

覆写基类。锁 `m_depth_mutex`（基类成员），`m_depth_image.empty()` 返回 `false`，否则 `clone()` 返回 `true`。

返回的是**深度图**，单位由 `depth_unit()` 给出：标定有效（默认）时是公制米（`CV_32FC1`，无效 `0.0f`），标定无效时是视差（`CV_32FC1`，无效 `-1000.0f`）。两种情况都不是 `CV_16S` 定点格式。

本函数**只 clone 缓存，不做单位换算**——换算已在深度线程的 `depth_compute_once` 写缓存之前完成，故返回值的单位恒等于 `depth_unit()` 的返回值，不存在"声明米而缓存仍是视差"的中间窗口期。

> ⚠️ 消费方必须按 `depth_unit()` 分单位处理：米制按 `z > 0` 过滤，视差按 `> -999.f` 过滤。硬编码任一哨兵都会在另一种口径下静默出错（详见 §3.3）。

### 4.6 `stereo_layout layout() const`

返回 `m_layout`，即构造入参值（内联，无锁）。见 §3.1 的 `automatic` 陷阱说明。

### 4.7 `stereo_depth_params depth_params() const`

内联。锁 `m_depth_params_mutex` 后拷贝返回快照。

### 4.8 `void set_depth_params(const stereo_depth_params& params)`

内联。锁内整体赋值，随后校验 `block_size`：

| 条件 | 处理 | 日志 |
|---|---|---|
| `block_size < 3` | 钳到 3 | war：`block_size={} 非法（须 >=3 且奇数，1 时 SAD 恒 0），已钳到 3` |
| `block_size % 2 == 0` | `+1` | war：`block_size 须为奇数，已调整为 {}` |
| 其余 | 原样保留 | 无 |

只钳 `block_size`，不钳 `num_disparities`、`uniqueness_ratio`、`p1/p2`。这些字段的清洗推迟到实际计算时（CPU 清洗，GPU 拒绝）。

> 💡 运行中修改在下一次深度计算生效。深度线程每帧开始取一次快照，一次计算内参数一致，不会出现半套新半套旧。

### 4.9 `void set_calibration(const stereo_calibration& calib)`

非内联（实现在 `src/CV/camera/stereo_camera.cpp`）。在同一把 `m_calibration_mutex` 临界区内完成「算 map + 整体替换标定与 map」，保证深度线程取到的快照与 map 永远同属一次 `set_calibration`；日志放到锁外打（深度线程每帧要持本锁取快照，持锁打印会把两条不相关的锁串起来）。

| 传入 | 处理 | 日志 |
|---|---|---|
| `calib.valid()` 为真且内参尺寸 == `m_mono_size` | `build_rectify_maps` 成功则存下标定、`R1/R2/P1/P2/Q` 与 map，`rectified=true`；深度单位切米 | inf：`标定已设置：fx=… fy=… cx=… cy=… WxH 基线=… m，深度单位切换为米（Z = fx * B / d）` |
| 有效标定但 `stereoRectify` 或 map 生成失败 | 强制 `rectified=false` 并释放 map；维持米制换算、深度走未校正灰度 | war：`极线校正计算失败（stereoRectify 或 initUndistortRectifyMap 异常/空输出），本次标定保持未校正（rectified=false）` |
| 有效标定但内参尺寸 != `m_mono_size` | 跳过校正（保持恒等，视差尺寸不变），`rectified=false` | war：`标定内参 WxH 与单目分辨率 WxH 不一致，跳过极线校正（保持恒等，视差尺寸不变）` |
| 内参全 0 或 `baseline_m <= 0` | 存下，`rectified=false`、map 释放，深度单位退回视差 | inf：`标定无效（内参未设或基线非正），深度单位退回视差` |

下一次深度计算生效。**只影响换算与前置的极线校正通路，不改视差计算管线本身**——GPU 四段 dispatch / CPU SGBM / EMA / 散斑过滤全部不动；`Q` 仅被保存，不做 Q 重投影换算（见 Q17）。

> 💡 传全 0（或 `baseline_m <= 0`）即退回视差模式：深度缓存恢复原始视差与 `-1000.0f` 哨兵，`depth_unit()` 返回 `DepthUnit::disparity`。这是"可退回旧语义"的官方开关。

> ⚠️ 与 `set_depth_params` 用**独立互斥锁**（`m_calibration_mutex` vs `m_depth_params_mutex`）。标定与视差参数的生命周期无关，共用一把锁会让用户的标定查询被每帧参数快照阻塞。

### 4.10 `stereo_calibration calibration() const`

非内联。锁 `m_calibration_mutex` 后拷贝返回快照。构造后未调 `set_calibration` 时返回内置默认标定（HBVCAM 规格推算名义值，见 §3.4）。

### 4.11 `DepthUnit depth_unit() const`

非内联。锁 `m_calibration_mutex`，`m_calibration.valid()` 为真返回 `DepthUnit::meters`，否则 `DepthUnit::disparity`。

判据与深度线程换算用的是**同一个** `valid()`，保证"声明的单位"与"缓存里实际写的内容"同源。

> 💡 这里刻意不缓存成成员变量：缓存会在 `set_calibration` 与深度线程之间产生一段"声明已切米而缓存仍是视差"的窗口期。

> 💡 `CameraBase` 只有 `DepthUnit` **枚举类型**，没有同名虚函数。因此本函数不是覆写、不加 `override` 与 `virtual`：双目是唯一需要按标定切换单位的相机，在基类放虚函数会把 `RealSenseCamera` 也拖进"可变单位"的语义里（它的 `depth_unit()` 恒返 `meters`，见 [realsense_camera.md](./realsense_camera.md) §4.12）。

### 4.12 私有成员函数（行为在 §5 描述，此处只给签名与职责）

| 签名 | 职责 |
|---|---|
| `bool cap_ture_frame(cv::Mat& color, cv::Mat& depth) override` | 读拼接帧、拆左右目、成对入缓存、唤醒深度线程 |
| `void depth_thread_func()` | 深度线程主体：预热 GPU 管线、等待唤醒、退出前解绑 GL 上下文 |
| `void depth_compute_once()` | 单次深度计算：取参数快照、成对快照灰度、GPU 优先 CPU 回退、**按标定换算米**、写缓存 |
| `void shutdown_depth_compute()` | 置退出标志并无超时 `join` |
| `bool stereo_depth_cpu(...)` | `cv::StereoSGBM` 路径 |
| `bool stereo_depth_gpu(...)` | RHI OpenGL 四段 dispatch 路径 |
| `bool ensure_gpu_pipeline()` | 六步懒建 RHI 管线（仅深度线程可调） |
| `bool ensure_depth_textures(int w, int h)` | 7 张常驻纹理的懒建与复用 |
| `void shutdown_gpu_pipeline()` | 释放 dispatcher、纹理、device、context |

### 4.13 `bool StereoCamera::build_rectify_maps(...)`（static）

库侧极线校正 map 的唯一实现，公开为 static 便于单测直接钉住退化恒等 / 畸变外参非恒等 / 尺寸不匹配三种口径，不必构造 `StereoCamera`、开相机或建 GL 上下文。签名与参数：

```cpp
static bool build_rectify_maps(const stereo_calibration& calib, cv::Size image_size,
                               cv::Mat& left_map_x, cv::Mat& left_map_y,
                               cv::Mat& right_map_x, cv::Mat& right_map_y,
                               stereo_calibration* out);
// 五参数便利重载：只产出左目 map，右目 map 丢弃（内部委托上面的七参数实现）
static bool build_rectify_maps(const stereo_calibration& calib, cv::Size image_size,
                               cv::Mat& map_x, cv::Mat& map_y,
                               stereo_calibration* out);
```

| 参数 | 类型 | 说明 |
|---|---|---|
| `calib` | `const stereo_calibration&` | 只读标定快照；本函数不修改它 |
| `image_size` | `cv::Size` | 目标灰度图尺寸，必须与 `calib.intrinsics.width/height` 严格相等 |
| `left_map_x/y`、`right_map_x/y` | `cv::Mat&` | 输出左右目重映射图（`CV_32FC1`，尺寸 `image_size`） |
| `out` | `stereo_calibration*` | 非空时整体拷入 `calib`，再填 `R1/R2/P1/P2/Q` 并置 `rectified=true`；失败保持原样 |

流程：尺寸一致性硬门（`intrinsics.width/height` 必须等于 `image_size`，否则直接 `false`）→ 由 `fx/fy/cx/cy` 构 `K1=K2` → `cv::stereoRectify`（D1/D2 取左右畸变、R/T 取外参，不传 flags 即 `CV_CALIB_ZERO_DISPARITY` 关闭、alpha=0，保留水平视差自由度）→ `cv::initUndistortRectifyMap`（用 `stereoRectify` 输出的 `R1/R2` 与新 `P1/P2` 生成 map；P 只用 3×3 投影部分，其平移列不影响像素坐标）。`OpenCV` 抛异常或输出为空 / 尺寸不符均返回 `false`。

> 💡 默认退化：无畸变 + `R=I` + 同内参 + `T=(B,0,0)` 时 `stereoRectify` 产出 `R1=R2=I`、`P1=[fx 0 cx 0]`（P2 含 `fx*B` 平移列，符号随 OpenCV 版本），`initUndistortRectifyMap` 得到逐像素恒等 map，remap 后与未校正逐像素一致（容差 0）。

### 4.14 `stereo_calibration::valid_rectify() const`

见 §3.4。返回 `valid() && rectified`：标定有效且 `set_calibration` 已成功填入校正输出时为真。`depth_compute_once` 在灰度后据此决定是否为 CPU/GPU 前置一次 remap（见 §5.3）。只读、无副作用。

<a id="5"></a>
## 5. 行为详解

### 5.1 `init` 全流程

按源码顺序，共 8 个阶段。

阶段 1，入口检查（4 项，任一失败直接返回，见 §4.1 表）。

阶段 2，成员预设：

```cpp
m_device_id = device_id;
m_layout = layout;
m_frame_interval = std::chrono::milliseconds(1000 / (fps > 0 ? fps : 30));
m_show_flag = show;
m_window_name = "Stereo Camera " + std::to_string(device_id);
```

`1000 / fps` 是整数除法：`fps = 30` 得 33ms，`fps = 60` 得 16ms（实际 16.67ms 被截断），`fps > 1000` 得 0ms。

阶段 3，后端候选与环境变量：

```cpp
#ifdef _WIN32
    backend_candidates = {cv::CAP_DSHOW, cv::CAP_ANY};
#else
    backend_candidates = {cv::CAP_ANY};
#endif
ensure_msmf_fast_open();
```

候选顺序的根据：Windows 下 `CAP_ANY` 默认落 MSMF，打开常需 1 到 3 秒；DSHOW 打开仅数百 ms，但对高分辨率拼接流常协商到低帧率模式（真机记录：用户实测从 21fps 掉到 17fps，MSMF 反而更高）。两者不可兼得时按帧率择优，故 DSHOW 先试、靠实测帧率把关。

`ensure_msmf_fast_open()` 用函数内 `static bool done` 保证只执行一次，`_putenv("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0")` 必须早于任何 `VideoCapture` 创建。该变量在 OpenCV 4.12 是 `getDefaultSourceConfig` 的函数局部 `const`，每次打开时经 `getenv` 实时读取，无缓存，所以进程内 `putenv` 有效。

> ⚠️ 源码注释记录了一次修复：旧代码写的变量名是 `OPENCV_VIDEOIO_MSMF_ENABLE_TRANSFORMATIONS`（不存在的名字），提速从未生效，真机二轮 MSMF 打开仍耗 21 秒。改动或迁移这段时注意变量名必须含 `HW_`。非 Windows 分支是空实现。

阶段 4，候选循环。对每个 `backend_id` 调 `try_backend(..., enforce_fps = true)`：

| 分支 | 处理 |
|---|---|
| 返回 `true` | 记为胜出后端，`fps_accepted = true`，跳出循环 |
| 返回 `false` 且 `cand_cls != 0` | 协商成功但帧率不过，记为兜底候选（`cls`/`probe`/`measured_fps`/`chosen_backend` 全部覆盖），继续下一候选 |
| 返回 `false` 且 `cand_cls == 0` | 该候选连尺寸都谈不下来，不记兜底，继续下一候选 |

`cap_matches_chosen` 每轮循环开头先置 `false`（因为本轮会重开设备，旧的 `m_cap` 必被覆盖），只有本轮胜出才置 `true`。这个标志的含义是"当前 `m_cap` 仍指向 `chosen_backend`"。

由此可得一个非直观结果：候选 A 协商成功但帧率不过（`chosen_backend = A`，`cap_matches_chosen = true`），随后候选 B 连打开都失败（B 内部把 `m_cap` 重开成 B 后早退），此时 `cap_matches_chosen = false` 而 `chosen_backend` 仍是 A，`m_cap` 实际指向 B。于是走兜底重开，用 A 完整再走一遍 `try_backend(enforce_fps = false)`，`cls`、`probe`、`measured_fps`、`m_frame_type` 全由这次重开重新赋值，不残留 B 的状态。

阶段 5，`try_backend` 内部 7 步：

| 步 | 动作 | 失败处理 |
|---|---|---|
| 1 | `m_cap = make_unique<cv::VideoCapture>(device_id, backend_id)` | `!isOpened()` 打 war 后返回 `false`（`cand_cls` 保持 0） |
| 2 | 布局协商（见下） | `cls_local == 0` 打 war 后返回 `false` |
| 3 | 仅 Windows 且 `backend_id == CAP_DSHOW`：`set(CAP_PROP_FOURCC, fourcc('M','J','P','G'))` | 见下方两步说明 |
| 4 | 探测帧 `m_cap->read(probe)` | `read` 假或 `probe.empty()` 打 war 返回 `false`；`catch (const cv::Exception& e)` 打 war 返回 `false` |
| 5 | `m_frame_type = probe.type()` | 无失败路径 |
| 6 | 填 `out_cls`、`out_probe`（在帧率验收之前） | 目的是帧率出局时调用方仍能记兜底 |
| 7 | 帧率实测验收 | 见下 |

布局协商顺序：`automatic` 先 `request_and_check(true)`（宽×2），返回 0 再 `request_and_check(false)`（高×2）；`left_right` 只试 `true`；`top_bottom` 只试 `false`。

`request_and_check(wide)` 是"单 set 优先两段式"：

| 段 | 动作 | 判定 |
|---|---|---|
| 第一段 | 只 set 主维度（`wide` 时宽，否则高）为期望值 | `read_matches(ew, eh)` 命中即返回 1 或 2 |
| 第二段 | 整体未命中才补 set 副维度 | 再验一次，不匹配返回 0 |

每次 `set` 都是一次流重协商（数百 ms 到秒级，真机 MSMF 单次实测约 30 秒），所以少一次 `set` 就省约 30 秒。旧逻辑对已处于目标分辨率的设备也连做两次 `set`，副维度那次纯属浪费。

`read_matches(ew, eh)` 容差：`tol_w = max(4, ew / 8)`、`tol_h = max(4, eh / 8)`，`fw <= 0 || fh <= 0` 直接判不匹配。

> ⚠️ 源码注释记录了历史 bug：旧判据是 `fw ≈ 2*fh` 判左右、`fh ≈ 2*fw` 判上下，只对正方形单目成立。16:9 单目（1280×720）拼成 2560×720 是 32:9，按旧判据既不像左右也不像上下，会被误判"无法判定"而拒绝。现改为按请求方向的期望拼接尺寸直接比对。

`automatic` 为什么放弃"用探测帧几何反推方向"的单次协商优化：真机回归教训。R1 曾把探测帧读取提前到协商之前，MSMF 在已启动的流上 `set` 重协商会报 `Failed to select stream 0` 把流弄死。先协商后读帧是正确顺序，代价是最多两次尝试。推断优化省下的时间抵不上流被破坏的代价。

DSHOW 的 MJPG 请求必须是分辨率协商之后的操作，且是对该流的最后一次 `set`。原因（真机记录）：先 FOURCC 后 `set(W/H)` 时，分辨率 `set` 会把像素格式重置回设备默认 YUY2，2560×720 未压缩超 USB 带宽，实测仅 5fps。顺序为：协商定尺寸 → 切 MJPG → 读回校验，若格式切换把分辨率打回默认则按已定方向重协商一次再切 FOURCC（最终操作仍是 FOURCC）。重协商一次仍拿不回目标尺寸则本候选出局。`set(FOURCC)` 本身失败无害，是否生效由日志打印的实际 FOURCC 与帧率实测把关。

帧率实测（探测帧之后）：

```cpp
constexpr double k_fps_accept_ratio = 0.8;
constexpr int k_fps_probe_frames = 6;
constexpr int k_fps_warmup_frames = 2;
```

连续读 6 帧，`i == 1`（第 2 帧读完）记 `t1`，`i == 5`（第 6 帧读完）记 `t5`，其间恰 4 次 `read` 即 4 个帧间隔，`measured_fps = (6 - 2) / (t5 - t1)`。前 2 帧为曝光与自动参数预热，丢弃。验收帧读后即弃，正式采集由基类循环开始。任一次 `read` 失败或抛 `cv::Exception` 则本候选出局。

阈值判定：`enforce_fps` 为真时，`measured_fps < 0.8 × request_fps` 打 war（日志带 FOURCC 字符串，用于确认 MJPG 是否被设备接受）并返回 `false`。`enforce_fps` 为假（兜底重开）时照常实测并写回 `out_measured_fps`，但不据此出局，设备可用优先。

> 💡 源码注释给出的三条与单目一致的结论：`CAP_PROP_FPS` 常返回协商模式的标称值（标 30 实跑 17），不可信；`set` 失败后 `get(FRAME_WIDTH/HEIGHT)` 返回的恰是刚请求的值，所以 `read_matches` 单靠读回值必然命中，必须靠真实读帧说话；探测帧是唯一可信的像素格式来源，流重协商只改宽高不改格式，池块 `elemSize` 可复用探测帧的值。

阶段 6，验收后的方向确认：

| 条件 | 处理 |
|---|---|
| `!fps_accepted && chosen_backend == -1` | err（提示确认设备 id 有效、未被占用、支持拼接分辨率），`m_cap.reset()`，返回 `false` |
| `!fps_accepted && !cap_matches_chosen` | 用 `chosen_backend` 重开走完整流程（`enforce_fps = false`），失败则 err 加 `m_cap.reset()` 返回 `false` |
| `!fps_accepted`（其余情况） | 打 war：所有后端实测帧率均低于阈值，回退到当前后端并附实测值 |
| `layout == left_right && cls != 1` | err：实际为上下拼接，`m_cap.reset()`，返回 `false` |
| `layout == top_bottom && cls != 2` | err：实际为左右拼接，`m_cap.reset()`，返回 `false` |

阶段 7，单目尺寸推导与双重校验：

```cpp
m_resolved_layout = (cls == 1) ? stereo_layout::left_right : stereo_layout::top_bottom;
m_layout_resolved = true;
const int fw = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_WIDTH));
const int fh = static_cast<int>(m_cap->get(cv::CAP_PROP_FRAME_HEIGHT));
m_mono_size = (cls == 1) ? cv::Size(fw / 2, fh) : cv::Size(fw, fh / 2);
```

| 检查 | 条件 | 处理 |
|---|---|---|
| 与请求值比对 | `m_mono_size != mono_size` | war：按实际值处理，不失败 |
| 探测帧交叉校验 | `probe.cols / 2` 或 `probe.rows / 2` 换算结果与 `m_mono_size` 不符 | err，`m_cap.reset()`，返回 `false` |

交叉校验的理由：读回值在真机上被证实不可信，协商假通过时宁可失败也不静默无图。

阶段 8，建池、置标志、起线程：

```cpp
const size_t mono_bytes = static_cast<size_t>(m_mono_size.area()) * static_cast<size_t>(probe.elemSize());
const size_t needed_budget = mono_bytes * 10;
if (m_mem_token.budget() < needed_budget) m_mem_token.expand_budget(needed_budget - m_mem_token.budget());
m_pool = std::make_unique<runtime::memory::BufferPool>(m_mem_token, mono_bytes, 8);
m_is_initialized = true;
m_depth_thread = std::thread(&StereoCamera::depth_thread_func, this);
```

注释给出的预算构成：拆分缓存 2 块、拆分在途 2 块、深度中间 2 块，余量共 10 倍单目字节数。构造函数建的 `MemoryToken m_mem_token("StereoCamera", 64 * 1024 * 1024)` 预算 64MB，池块数上限 8。

> 💡 池按单目图字节数切块，灰度图也占用同样大小的块。2560×1440 拼接（单目 1280×1440，BGR）时 `mono_bytes ≈ 5.5MB`，10 倍预算 `≈55MB`，仍在 64MB 内；单目更大时 `expand_budget` 会向上扩。

### 5.2 `depth_thread_func`

| 步 | 行为 |
|---|---|
| 1 | `m_depth_thread_id = std::this_thread::get_id()`，供 `ensure_gpu_pipeline` 做线程亲和校验 |
| 2 | 锁 `m_depth_params_mutex` 只取 `prefer_gpu` 一个布尔快照，随后解锁 |
| 3 | `prefer_gpu` 为真时调 `ensure_gpu_pipeline()`，在首帧采集前预建管线，与用户取首帧并行，消除首张深度图的管线创建延迟 |
| 4 | 进入等待循环：`cv.wait(lock, []{ return m_depth_quit \|\| m_depth_has_work; })`，读两个标志后立刻把 `m_depth_has_work` 置 `false` 并解锁 |
| 5 | `quit` 为真则 `break`；否则 `work` 为真时执行 `depth_compute_once()` |
| 6 | 退出前若 `m_gpu_context` 存在，`dynamic_cast<rhi::opengl::gl_context*>` 后调 `done_current()` 解除当前线程绑定 |

第 3 步的锁范围是刻意的：GL 初始化耗时数百 ms，若在锁内执行会阻塞用户线程的 `set_depth_params` 与 `depth_params`。

第 5 步的 `has_work` 合并语义：`m_depth_has_work` 是布尔而非队列。计算慢于采集时，多次唤醒合并成一次，`depth_compute_once` 总是取最新一对左右目（缓存被采集线程原地替换），过期帧自动丢弃。这是有意设计，代价是深度帧率低于彩色帧率。

第 6 步的顺序保证：GL 上下文与线程亲和，必须在本线程解绑后才能由析构线程销毁 `context`。`shutdown_gpu_pipeline()` 里的 `m_gpu_context.reset()` 发生在 `join` 之后，正是依赖这一步。

### 5.3 `depth_compute_once`

| 步 | 行为 |
|---|---|
| 1 | `!m_is_initialized` 或单目宽高 `<= 0` 直接返回 |
| 2 | 锁内拷贝 `m_depth_params` 得本帧快照 `p` |
| 3 | 从池取两块做 `CV_8UC1` 灰度缓冲，池耗尽时 `create()` 走堆 |
| 4 | 锁 `m_pair_mutex`：任一为空或 `size() != m_mono_size` 则返回；否则 `convert_to_gray` 左右各一次 |
| 5 | 灰度后单点极线校正：在该锁外另锁 `m_calibration_mutex` 取标定快照与缓存 map，`valid_rectify()` 且 map 非空且尺寸匹配时各做一次 `cv::remap`（`INTER_LINEAR`）到**局部** `cv::Mat`；否则完全跳过。匹配入口 `match_left/right` 指向校正图或原灰度图（见下） |
| 6 | `p.prefer_gpu` 为真先调 `stereo_depth_gpu`，失败且未打过则打一次 war 回退告警 |
| 7 | `ok` 为假时调 `stereo_depth_cpu` |
| 8 | `ok && !disparity.empty()` 时取 `calibration()` 快照；标定有效且 `disparity.type() == CV_32FC1` 时**逐像素换算成米**（见下） |
| 9 | 锁 `m_depth_mutex` 后 `std::swap(m_depth_image, disparity)` |

第 5 步的极线校正（T-C2）：**单点 remap，CPU/GPU 共用**。标定快照与四个 map 在 `m_calibration_mutex` 下与 `set_calibration` 的写入原子对应；map 只在 `set_calibration` 时由 `build_rectify_maps` 重算并整体替换（不在每帧生成，`initUndistortRectifyMap` 无逐帧调用）。`cv::remap` 不支持原地，目标为局部 `Mat`（不取内存池块，析构即释放）；`cv::Mat` 引用计数保证锁外使用期间置换缓存不悬空。

| 条件 | 行为 |
|---|---|
| `calib.valid_rectify()` 为真且四个 map 非空、尺寸 == `m_mono_size` | 左右灰度各 `cv::remap` 一次，`match_left/right` 指向校正图；CPU/GPU 收到同一对校正图 |
| 默认状态（`rectified=false`）或任一条件不满足 | 完全跳过 remap，不建临时缓冲、不改灰度内容，`match_left/right` 指向原灰度图，逐像素零开销 |

> 💡 `remap` 归准备段，不新增 `[depth-timing]` 字段；`t_match_start` 打点位置在其后，计时口径不变。默认无畸变 + `R=I` 时 map 逐像素恒等，remap 输出与未校正逐像素一致（容差 0），既有两种 ctest 不受影响。

第 8 步的换算（`src/CV/camera/stereo_camera.cpp` 内联在 `depth_compute_once` 里）：

```cpp
const stereo_calibration calib = calibration();
if (calib.valid() && disparity.type() == CV_32FC1) {
    const float fx = calib.intrinsics.fx;
    const float baseline_m = calib.baseline_m;
    for (int y = 0; y < disparity.rows; ++y) {
        float* row = disparity.ptr<float>(y);
        for (int x = 0; x < disparity.cols; ++x) {
            row[x] = disparity_to_meters(fx, baseline_m, row[x]);
        }
    }
}
```

换算公式与无效判据都收在 `CV::disparity_to_meters`（`include/CV/camera/camera_base.h`）里，本循环只负责遍历。生产侧与单元测试共用同一份实现，公式写错会被测试直接抓到。

判定要点：

| 条件 | 结果 | 说明 |
|---|---|---|
| `calib.valid()` 为假 | 整块不动，保持视差原值（含 `-1000.0f` 哨兵） | `depth_unit()` 同时返 `disparity`，两者同源 |
| `disparity.type() != CV_32FC1` | 整块不动 | 防御性判断（两条计算路径都产 `CV_32FC1`，实际不会命中） |
| `d > 0` | `fx × baseline_m / d` | 唯一产正距离的分支 |
| `d <= 0` | `0.0f` | `Z` 为负或无穷，无物理意义；`disparity_to_meters` 的唯一判据即 `d > 0` |

无效值口径按单位区分：视差模式下哨兵是 `-1000.0f`，米制模式下哨兵是 `0.0f`。`d <= 0` 的判据天然覆盖 `-1000.0f` 哨兵，不需要额外的显式比较。

第 9 步用 `swap` 避免拷贝，`disparity` 出作用域时带走旧缓存的引用计数。深度缓存因此是"整块替换"，不存在半帧状态。

> 💡 换算位置是刻意的：在**写缓存之前**换算，使缓存内容与 `depth_unit()` 恒一致。若改在 `get_depth_image` 里换算，缓存是视差而 `depth_unit()` 声明米，会产生不一致窗口期，且每次读都白算一遍全图。

> 💡 换算是一遍全图 O(n) 读写（1280×720 约 92 万像素），在深度线程上执行，不阻塞采集线程与用户线程。

`convert_to_gray(src, dst)`（匿名命名空间）：`src.type() == CV_8UC1` 时 `copyTo`；`src.channels() == 3` 时 `COLOR_BGR2GRAY`；其余按 4 通道走 `COLOR_BGRA2GRAY`。`dst` 已在第 3 步预分配同尺寸，`cvtColor` 不触发重分配。非 1/3/4 通道的 `src` 会走 `BGRA2GRAY` 分支导致 OpenCV 侧断言异常。

### 5.4 `stereo_depth_cpu`

| 步 | 行为 |
|---|---|
| 1 | 输入空或左右尺寸不等返回 `false` |
| 2 | 参数清洗到局部副本 `q`：`num<=0` 改 96；`num = ((num+15)/16)*16`；`block<3` 改 3；偶数 `block` 加 1；`p2 <= p1` 改 `p1+1` |
| 3 | `cv::StereoSGBM::create(q.min_disparity, q.num_disparities, q.block_size, q.p1, q.p2, disp12MaxDiff=1, preFilterCap=63, q.uniqueness_ratio, q.speckle_window_size, q.speckle_range, MODE_SGBM)` |
| 4 | `compute(left_gray, right_gray, disp16)`，`disp16.empty()` 返回 `false` |
| 5 | `disparity.create(size, CV_32FC1)` 后 `convertTo(disparity, CV_32F, 1.0/16.0)` |
| 6 | `normalize_disparity_sentinel(disparity, q.min_disparity)`：把 SGBM 原生无效像素（`<= min_disparity - 1`）统一改写成 `CV::kDisparityInvalid`（`-1000.0f`），与 GPU 路径同口径。见 `include/CV/camera/stereo_depth_filter.h` 与 §3.3 |

两条路径的输出格式统一为 `CV_32FC1` 浮点视差（SGBM 的定点 `CV_16S` 已除 16）。`disp12MaxDiff` 与 `preFilterCap` 是硬编码常量，不通过 `stereo_depth_params` 暴露。`MODE_SGBM` 不含左右一致性检验分支（要 LR 需 `MODE_SGBM_3WAY` 及以上），所以 `lr_check` 在 CPU 路径无效果。

第 6 步的哨兵归一是**有意为之的行为修复**（不是滤波的一部分）：SGBM 的原生无效约定 `minDisparity - 1` 与 GPU 的 `k_disp_invalid = -1000.0f` 不一致，CPU 回退时 `-1.0f` 会被当成合法视差 `-1 px`。归一是幂等的，且判据用 `<= min_disparity - 1` 而非 `<= 0`，以便 `min_disparity` 为负时仍然正确。

`min_disparity`、`uniqueness_ratio`、`speckle_window_size`、`speckle_range` 在本路径不做合法性钳制，直接传 `create`。

### 5.5 `stereo_depth_gpu`（四段 dispatch）

前置拒绝（注意是拒绝而非清洗，任一命中即回退 CPU）：

| 条件 | 结果 |
|---|---|
| 输入空或左右尺寸不等 | `false` |
| `num_disparities <= 0 \|\| > 96` | `false`，注释说明越界受着色器共享内存上限约束 |
| `block_size < 3 \|\| > 16` | `false`（着色器块内遍历 `[-half, half]`，`half <= 8`） |
| `uniqueness_ratio < 0` | 不拒绝，钳到 0 继续走 GPU（比回退 CPU 友好） |
| `ensure_gpu_pipeline()` 返回假 | `false` |
| `ensure_depth_textures(w, h)` 返回假 | `false` |

描述符集布局（四段共用）：

```cpp
const std::vector<rhi::descriptor_binding> bindings = {
    {0, rhi::descriptor_type::storage_image, 1, 0},
    {1, rhi::descriptor_type::storage_image, 1, 0},
    {2, rhi::descriptor_type::storage_image, 1, 0}
};
```

三段着色器各绑 3 个 `image2D`，binding 0/1/2。每段 dispatch 前都必须 `create_and_bind_descriptor_set(bindings)` 再逐个 `bind_storage_image`，因为单算子路径每次 dispatch 后描述符集缓存被清空。

四段明细：

| 段 | dispatcher | binding 0 / 1 / 2 | push_constants | dispatch | 段后同步 |
|---|---|---|---|---|---|
| 1 正向 | `m_depth_dispatcher` | `left` / `right` / `fwd_disp` | `[w, h, block_size, min_disparity, min_disparity+num_disparities, uniqueness_ratio]` | `(w, h)` | `glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT)` |
| 2 反向 | `m_depth_dispatcher` | `right` / `left` / `rwd_disp` | `[w, h, block_size, min_rev, max_rev, uniqueness_ratio]` | `(w, h)` | 同上 |
| 3 combine | `m_combine_dispatcher` | `fwd_disp` / `rwd_disp` / `final_disp` | `[w, h]` | `(w, h)` | 同上 |
| 4 EMA | `m_ema_dispatcher` | `ema_in` / `hist` / `out` | `[w, h]` | `(w, h)` | 同上 |

`push_constant_1_N` 约定：GLSL 侧按 `int` 解读，位模式经 `uint32_t` 上传，负数按补码上传即被正确还原，无需特殊处理。段 1 与段 2 的 6 个字段顺序与 HLSL 侧 `cbuffer b0` 字段顺序严格一致（当前仅 GL 后端）。

T5 接线补充（上表描述的是 `census_enabled=false` 的 SAD 路径，即原版行为）：

| 项 | `census_enabled=false` | `census_enabled=true` |
|---|---|---|
| 主着色器 | `k_stereo_depth_glsl`，3 binding（0=left / 1=right / 2=disp），上表逐字不变 | `k_stereo_depth_census_glsl`，4 binding：正向 0=left / 1=right / 2=right_census / 3=disp，反向 0=right / 1=left / 2=left_census / 3=disp |
| 前置 dispatch | 无 | `k_stereo_census_glsl` 两次（左、右各一次），binding 0=src(r8) / 1=census(rg32ui)，push=[w,h]，产物供主匹配读 |
| 唯一性阈值 | `uniqueness_ratio`（默认 5，百分比语义） | `census_uniqueness_ratio`（默认 20，绝对余量 ×10，即 2 位 Hamming） |
| 纹理 | 9 张常驻（含两张 census，off 时也创建但不 dispatch） | 同左，两张 census 每帧由前置 dispatch 覆盖写 |
| 运行期切换 | `ensure_gpu_pipeline` 就地重编译主着色器，不重建上下文/纹理 | 同左 |

LDS 降级判定（`ensure_gpu_pipeline` 步2.5/7）：查询 `device_info::max_compute_shared_memory_size`（T1 通道）。Census 7×7 描述子 + 5×5 代价聚合窗实测占用 23680 B（3×3 聚合窗时期为 21536 B，方案原设计 25888 B 是未做聚合前口径）：`>=23680` 正常；`[16384,23680)` 记 SSBO 降级待办（T8 前提供降级着色器）并让 Census 路径回退 CPU；`<16384`（低于 GL 4.3 下限）直接禁用 Census。SAD 路径不受影响。查询返回 0（未知）时按保守值 32768 B 判定。

`[depth-timing]` 日志自 T5 起新增 `census=` 字段，与原有 `match=`（现仅含主匹配段，2026-12-13 性能专项 P3 由中文「匹配=」改名）分离；off 模式 `census=0.00ms`。

反向视差域推导（`max_fwd = min_disparity + num_disparities`）：

```cpp
const int min_rev = -(max_fwd - 1);
const int max_rev = 1 - p.min_disparity;
```

左右一致性检验要求反向视差 `d' = -d`，故反向搜索域取正向域的取负镜像，覆盖 `d' ∈ [-max+1, -min]`。域宽 `max_rev - min_rev = num_disparities <= 96`，与正向共用同一共享内存上限。默认参数 `min = 0`、`num = 96` 时反向域为 `[-95, 1)`。

共享内存边界（注释按着色器视角 `min_disparity = min_rev`、`max_disparity = max_rev` 手推，结论对任意 `num <= 96` 成立）：访问线性索引 `idx = (ly+8+dy)*RIGHT_W + lx+8+max_rev-d+dx`，其中 `max_rev - d ∈ [1, num]`，列向落在 `[1, 31+num] ⊆ [1, 127]`，行向落在 `[0, 31]`，故 `idx ∈ [1, 4095] < RIGHT_SIZE = 4096`；默认参数数值复核 `idx_min = 1`、`idx_max = 4095`，与正向段窗口恰为镜像。装载阶段源坐标经 clamp 边缘复制，全局内存读恒安全。

`lr_check` 诊断开关的用途（注释原文口径）：真机杂乱纹理场景出现过度剔除、深度图大面积无效时，把 `lr_check` 设 `false` 可跳过段 2 与段 3，输出仍经唯一性、亚像素、散斑层处理。画面恢复大面积有效即说明问题在左右一致性检验层（反向匹配或容差），配合 demo 热键 `'3'` 可运行期切换对比。此参数与 `uniqueness_ratio` 是两个不同层的旋钮，排查时逐个关。

EMA 段输入按 `need_lr` 分流：

```cpp
auto& ema_in = need_lr ? m_final_disp_tex : m_fwd_disp_tex;
auto& hist_tex = m_ema_flip ? m_ema_tex_b : m_ema_tex_a;
auto& out_tex = m_ema_flip ? m_ema_tex_a : m_ema_tex_b;
```

ping-pong 双纹理使"上一帧输出"可作本帧输入读，避开同一纹理读写冲突。段 1 之后的 image barrier 已保证 `fwd_disp` 就绪，`lr_check` 关闭时不需要额外同步。

读回与翻转顺序：`disparity.create(h, w, CV_32FC1)` 后 `out_tex->readback_pixels(disparity.data, rhi::texture_format::r32_float, 0, 0, w, h)`，失败返回 `false`（此时不翻转，历史保持上一帧有效值）。只在 `readback` 成功后才 `m_ema_flip = !m_ema_flip`，避免失败帧的半成品污染下一帧的 `hist` 输入。

散斑过滤（`speckle_window_size > 0` 时执行，两路径都在 CPU 做）：

```cpp
cv::Mat disp16;
disparity.convertTo(disp16, CV_16S, 16.0);
cv::filterSpeckles(disp16, -1000.0 * cv::StereoMatcher::DISP_SCALE,  // 量化域 -16000
                   p.speckle_window_size,
                   static_cast<double>(p.speckle_range) * cv::StereoMatcher::DISP_SCALE);
disp16.convertTo(disparity, CV_32F, 1.0 / 16.0);
```

绕弯的原因：OpenCV 4.12 的 `filterSpeckles` 只接受 `CV_8UC1` 与 `CV_16SC1`，直接传 `CV_32F` 触发 `CV_Assert` 抛异常。先乘 16 量化到 `CV_16S` 过滤再转回，亚像素精度保留 1/16，哨兵 `-1000.0 × 16 = -16000` 往返无损。`maxDiff` 与 SGBM 内部一致乘 `DISP_SCALE = 16`；门槛只判 `window > 0`（SGBM 内部亦然），`speckle_range <= 0` 时按 `maxDiff = 0` 执行过滤，即仅严格等值像素连通，而不是跳过过滤。

错误日志抑制：`static bool gpu_error_logged` 使 GPU 路径错误只打一次，避免逐帧刷屏。它不区分失败种类，第一条错误之后同类日志全部静默，现场排查时若只看到一条日志，实际可能每帧都在失败。

异常路径：`catch (const std::exception& e)` 打一条 err（同样受 `gpu_error_logged` 抑制）后返回 `false`，`cv::Exception` 派生自 `std::Exception` 家族，也在此被兜住。

当前实现直接调用 `glMemoryBarrier`，因此只有 OpenGL 后端可用，DX12 后端为后续实现（头注释与 `m_cap_right` 等预留项一致）。

### 5.6 `ensure_gpu_pipeline`

| 步 | 检查或动作 | 失败处理 |
|---|---|---|
| 0a | `std::this_thread::get_id() != m_depth_thread_id` | 直接返回 `false`（GL 线程亲和，非深度线程调用一律拒绝） |
| 0b | `m_gpu_ready` | 返回 `true` |
| 0c | `m_gpu_failed` | 返回 `false`，已判定不可用，不再每帧重试 |
| 0d | `rhi::backend_registry::instance().is_backend_registered(opengl)` 为假 | war 加 `m_gpu_failed = true`，返回 `false` |
| 1 | `rhi::create_context(rhi::backend_type::opengl)` | 空指针：war 加 `m_gpu_failed = true`，返回 `false`（不调 `shutdown`） |
| 2 | `m_gpu_context->initialize()` | 假：war 加 `shutdown_gpu_pipeline()` 加 `m_gpu_failed = true` |
| 3 | `m_gpu_device = m_gpu_context->get_device()` | 空：同上清理模式 |
| 4 | `m_depth_dispatcher = make_unique<compute_shader_dispatcher>()` 后 `initialize(m_gpu_device)` | 同上 |
| 5 | `set_shader(config)`，`shader_source = k_stereo_depth_glsl`、`local_size = 16×16`、`name = "stereo_depth"` | 同上 |
| 6 | `m_combine_dispatcher` 的 `initialize` 与 `set_shader(k_stereo_combine_glsl, name = "stereo_depth_combine")` | 同上 |
| 7 | `m_ema_dispatcher` 的 `initialize` 与 `set_shader(k_stereo_ema_glsl, name = "stereo_depth_ema")` | 同上 |
| 完成 | `m_gpu_ready = true`，inf 打印"RHI OpenGL 深度计算管线就绪" | 返回 `true` |

一个 `dispatcher` 只绑一个着色器，所以三段需要三个 `dispatcher` 实例。源码注释记录了排查结论：`compute_shader_dispatcher` 是纯实例状态，`initialize` 与 `set_shader` 无静态或单例冲突，同一 `device` 上建多实例安全。

整个创建链包在 `try { } catch (const std::exception& e) { }` 内，并用 `const char* step` 记录当前步描述。这是真机崩溃修复：`gl_shader` 构造在着色器编译或链接失败时 `throw rhi_error`（派生自 `std::runtime_error`），此前 `set_shader`、本函数、深度线程入口均无捕获，异常从 `std::thread` 入口逃逸即 `std::terminate` 崩进程。现统一转成"清理加置失败标记加回退 CPU"，异常日志带步号与每步 `inf` 进度，下次真机异常可按步号定位。清理对各成员空指针安全。

### 5.7 `ensure_depth_textures`

| 步 | 行为 |
|---|---|
| 1 快路径 | 7 张指针全部非空且 `m_gpu_tex_w == uw && m_gpu_tex_h == uh` 时直接返回 `true` |
| 2 慢路径 | 先把 7 张 `reset()` 并把尺寸缓存清 0（避免新旧尺寸混用导致读写越界；失败时缓存保持 0，下一帧必然重入本分支） |
| 3 创建 | 2 张 `r8_unorm`（左右灰度）加 5 张 `r32_float`（`fwd`/`rwd`/`final`/`ema_a`/`ema_b`），均为 `texture_2d`、`mipLevels = 1`、`samples = 1`、`texture_usage::storage`，由 `m_depth_dispatcher->create_texture` 创建 |
| 4 EMA 初始化 | `ema_a`/`ema_b` 都建成功时上传 `-1000.f` 全图哨兵，首帧与重建后 EMA 走"无历史"分支直接取当前帧，不需要额外首帧标志 |
| 5 校验 | 7 张任一为空则 `err`（受 `static tex_error_logged` 抑制，只打一次）并返回 `false` |
| 6 记账 | 写 `m_gpu_tex_w/h`，返回 `true` |

改造前的行为是每帧 `create_texture` 5 次、帧末随 `unique_ptr` 析构销毁，注释判定为纯浪费的 GL 对象开销，故改为常驻复用。

### 5.8 停止与析构

`~StereoCamera()` 顺序固定，三步不可换：

| 步 | 动作 | 理由 |
|---|---|---|
| 1 | `stop()`（基类） | 停采集循环并等待退出，此后深度线程不再被唤醒 |
| 2 | `shutdown_depth_compute()` | 锁内置 `m_depth_quit = true`，`notify_all()`，`joinable()` 则 `join()` |
| 3 | `shutdown_gpu_pipeline()` | 见下表 |

`shutdown_depth_compute` 无超时路径：`stop()` 返回后没有新投递，单次深度计算有界必然结束，所以无限等待 `join` 不会卡死，目的是防析构后线程访问悬空 `this`（UAF）。

`shutdown_gpu_pipeline` 释放顺序：`m_gpu_ready = false` → 三个 dispatcher `reset()` → 7 张纹理 `reset()` → 尺寸缓存清 0 → `m_gpu_device.reset()` → `m_gpu_context.reset()`。GL 资源的实际释放由 `context` 析构完成，前提是深度线程已在自身退出路径调过 `done_current()` 并已被 `join`。

> ⚠️ `shutdown_gpu_pipeline` 不清 `m_gpu_failed`。管线一旦因异常或创建失败置位，本对象生命周期内不会重试 GPU，改 `prefer_gpu` 也无法恢复，需要重建 `StereoCamera` 实例。

<a id="6"></a>
## 6. 完整示例

以下示例含全部所需 `#include`，可直接编译（需工程已配置 OpenCV 与 RHI，并初始化线程池）。运行结果依赖真实双目设备，未在本环境运行验证。

```cpp
#include "CV/camera/stereo_camera.h"
#include "thread/pool.hpp"
#include "message/print.hpp"
#include <opencv2/highgui.hpp>
#include <chrono>
#include <thread>

int main() {
    thread::get_pool().init(4);

    CV::StereoCamera cam;

    CV::StereoCamera::stereo_depth_params p;
    p.min_disparity = 0;
    p.num_disparities = 64;      // CPU 路径按 16 倍数，GPU 路径不取整
    p.block_size = 5;            // GPU 上限 16，CPU 会钳成奇数 >=3
    p.uniqueness_ratio = 5;      // 深度大面积无效时先降到 0 判定是否唯一性层问题
    p.speckle_window_size = 100;
    p.speckle_range = 32;
    p.prefer_gpu = true;
    p.lr_check = true;           // 置 false 可跳过反向匹配与一致性合成，用于分层定位
    cam.set_depth_params(p);

    // 标定：不调 set_calibration 时用内置 HBVCAM 名义值（fx=fy=1000、基线 0.06m），
    // 默认就出米。要退回视差模式请传全 0。
    const CV::StereoCamera::stereo_calibration calib = cam.calibration();
    print(MES::_inf, "标定 {}：fx={:.1f} 基线={:.4f}m",
          calib.valid() ? "有效" : "无效（视差模式）", calib.intrinsics.fx, calib.baseline_m);

    if (!cam.init(0, CV::StereoCamera::stereo_layout::automatic, cv::Size(640, 480), 30)) {
        print(MES::_err, "双目初始化失败");
        thread::get_pool().shut_down();
        return 1;
    }
    print(MES::_inf, "实测单目尺寸与后端见 init 日志；layout() 在 automatic 下恒返回 automatic");

    if (!cam.start()) {
        print(MES::_err, "采集循环启动失败");
        cam.stop();
        thread::get_pool().shut_down();
        return 1;
    }

    cv::Mat left, right, depth;
    for (int i = 0; i < 300; ++i) {
        bool has_l = cam.get_left_image(left);
        bool has_r = cam.get_right_image(right);
        bool has_d = cam.get_depth_image(depth);      // 前几帧可能为 false

        if (has_d) {
            // 单位由 depth_unit() 决定，判据随之切换：米制 z > 0，视差 > -999.f。
            // 硬编码任一哨兵都会在另一种口径下静默出错。
            const CV::DepthUnit unit = cam.depth_unit();
            const bool meters = (unit == CV::DepthUnit::meters);
            const cv::Mat valid = meters ? (depth > 0.0f) : (depth > -999.f);
            double minv = 0.0, maxv = 0.0;
            cv::minMaxLoc(depth, &minv, &maxv, nullptr, nullptr, valid);
            print(MES::_inf, "第 {} 帧深度范围 {:.2f} ~ {:.2f} {}，有效率 {:.1f}%",
                  i, minv, maxv, meters ? "m" : "px",
                  100.0 * cv::countNonZero(valid) / static_cast<double>(valid.total()));
        } else {
            print(MES::_inf, "第 {} 帧深度未就绪（左 {:d} 右 {:d}）", i, has_l ? 1 : 0, has_r ? 1 : 0);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    cam.stop();
    thread::get_pool().shut_down();
    return 0;      // 析构在此前未发生；如需自动析构请在作用域内调用 cam.stop()
}
```

预期输出（默认标定有效，即米制）：

```text
[INF] 标定 有效：fx=1000.0 基线=0.0600m
[INF] 第 0 帧深度未就绪（左 0 右 0）
[INF] 第 3 帧深度范围 0.62 ~ 8.40 m，有效率 71.3%
```

要点：

| 要点 | 说明 |
|---|---|
| 必须先 `init()` 线程池 | `init` 入口检查线程池，未初始化直接失败（注意是 `init` / `shut_down`，不是 `initialize` / `shutdown`） |
| `set_depth_params` / `set_calibration` 在 `init` 前调用也安全 | 两者各自与深度线程以独立互斥锁互斥，`init` 前无竞争 |
| `get_depth_image` 前几帧返回 `false` 属正常 | 深度线程需要先被唤醒并完成一次计算 |
| **有效像素判据随 `depth_unit()` 切换** | 米制（默认）`z > 0`；视差 `> -999.f`。不要硬编码，见 §3.3 |
| 默认就出米，不是视差 | 内置 HBVCAM 名义标定，`depth_unit()` 返回 `meters`。要退回视差请 `set_calibration` 传全 0 |
| 米制值域无上界 | 伪彩/统计前需百分位裁剪，见 §3.4 末段与 `include/CV/camera/depth_colormap.h`（手册 [depth_colormap.md](./depth_colormap.md)） |
| 结束前显式 `stop()` | 析构会调 `stop()`，但显式停止可确保循环在预期时刻退出 |

<a id="7"></a>
## 7. 常见问题

**Q1：`init` 返回 `false`，日志出现"不支持双目拼接分辨率"。**
设备不提供该拼接模式，或分辨率被其他程序占用。检查顺序：用系统相机应用确认设备能提供 1280×480（单目 640×480 左右拼接）这类模式；换 `mono_size`；`automatic` 会两种方向都试，失败说明两方向都谈不下来。此路径不会走帧率验收，因此与帧率无关。

**Q2：日志出现"所有后端实测帧率均低于验收阈值"，但仍初始化成功。**
这是兜底行为，注释明确"设备可用优先"。初始化成功，只是帧率不达标。想避免该情况，降低请求 `fps`（阈值 `0.8 × fps` 随之下降），或接受低帧率。

**Q3：DSHOW 下实测只有 5fps，MSMF 正常。**
真机记录过的典型现象：分辨率 `set` 把像素格式打回 YUY2，2560×720 未压缩超 USB 带宽。代码已按"协商定尺寸后切 MJPG"处理并打印实际 FOURCC。若日志里 FOURCC 不是 `MJPG`，说明设备或驱动未接受该请求，此时 DSHOW 候选会因帧率不过而出局，由 `CAP_ANY` 兜住。

**Q4：`MSMF` 打开要 20 秒以上。**
`OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0` 未生效。该 `_putenv` 必须早于任何 `VideoCapture` 创建。如果本模块之外有代码更早创建了 `VideoCapture`（例如同一进程里先用了 `RgbCamera` 且其打开流程未调用此函数），环境变量对该次打开无效。确认变量名含 `HW_`，历史写法 `..._ENABLE_TRANSFORMATIONS` 是错名。

**Q5：深度图大面积无效。**
按层定位：先 `set_depth_params` 把 `lr_check` 置 `false`，画面恢复则问题在左右一致性层；仍无效则降 `uniqueness_ratio`（GPU 路径作用于视差轴平滑后的代价曲线，默认 5 已是从 10 放宽的结果，10 在杂乱场景过度剔除）；再无效查场景纹理与基线（均匀白墙、无纹理物体本身算不出视差）。散斑层查 `speckle_window_size`（过大误杀小物体）。

**Q6：深度比彩色"慢"，看起来滞后。**
设计如此。`m_depth_has_work` 是布尔合并标志，计算慢于采集时中间帧被丢弃，深度总是对应"最近一次取到的那对左右目"，不是逐帧配对。对时间一致性敏感时不要用帧号对应，改用"取到深度即消费"的方式。

**Q7：`get_left_image` 和 `get_right_image` 拿到的不是同一帧。**
两个 getter 各自加锁，中间可能被采集线程替换。要求同帧时用一次 `get_left_image` 加随后自行处理；本模块未提供"一次返回一对"的接口。

**Q8：`layout()` 返回 `automatic`，拿不到实际方向。**
`m_resolved_layout` 是私有且无 getter（`m_layout_resolved` 同样未暴露）。要么 `init` 时显式指定方向，要么用 `get_depth_image` 的尺寸加 `get_left_image` 尺寸自行推，或按拆分结果验证（左右拼接与上下拼接的 `get_left_image` 尺寸相同，无法区分，需要外部约定）。

**Q9：第一次 GPU 失败后再也没有 GPU 加速。**
`m_gpu_failed` 一旦置位不再重试，`m_depth_params.prefer_gpu` 改值也不清该标志。日志特征是只出现过一条 GPU 相关告警或错误（三个 `static` 抑制变量 `gpu_error_logged`、`tex_error_logged`、`gpu_fallback_logged` 各只打一次）。需要重建 `StereoCamera` 对象。

**Q10：把 `num_disparities` 设为 112 后深度回退 CPU。**
`stereo_depth_gpu` 对 `num_disparities > 96` 直接拒绝（共享内存上限），随后 `depth_compute_cpu` 按取整后的 112 正常跑。两路耗时与结果不同，想留在 GPU 需 `<= 96`。`48` 这类非 16 倍数在 GPU 按 48 执行，在 CPU 被取整为 48（向上 16 倍数即 48），恰好一致；`100` 在 GPU 拒绝，在 CPU 取整为 112。

**Q11：`show = true` 的预览窗显示什么。**
显示 `color`，即 `cap_ture_frame` 里 `left_buf.clone()` 的左目彩色图，标题 `Stereo Camera <device_id>`。不显示深度。

**Q12：内存池块取用失败会怎样。**
`get_buffer()` 返回 `nullptr` 时 `create()` 走堆分配，功能不受影响，只是那次多一次堆分配。池块数 8，预算 10 倍单目字节数，正常帧率下同时存活的块数在 6 以内。

**Q13：能否在回调线程或 UI 线程调 `get_depth_image` 同时调 `set_depth_params`。**
可以，锁互相独立：`m_depth_mutex`（深度缓存）、`m_depth_params_mutex`（视差参数）、`m_calibration_mutex`（标定）。不可触碰的是 RHI 资源，全部私有且只在深度线程访问。

**Q14：`dual_device` 与 `init_dual`。**
均为预留未实现，返回值恒 `false`。需要两台独立相机时，当前只能各起一个 `RgbCamera` 自行做时间同步与立体匹配（`stereo_depth_cpu` 的匹配逻辑可参考，但它不是公开接口）。

**Q15：深度图看起来"全 0"或大面积 0，是不是算坏了？**
先读 `depth_unit()` 分情况：① 返回 `meters`（默认）时 `0.0f` 是**无效像素哨兵**，不是算错。有效判据是 `z > 0`，请先统计有效率；② 若你刚把 `min_disparity` 设成负值做调试，米制下负视差像素被有意写成 `0.0f`（负视差算不出正距离），这是设计取舍——要观察负视差请 `set_calibration` 传全 0 退回视差模式；③ 若 `depth_unit()` 返回 `disparity` 而你按 `z > 0` 过滤，`-1000.0f` 哨兵会被漏掉。详见 §3.3 与 §3.4 末段。

**Q16：深度数值量级不对（例如整幅图都是几米到几百米乱跳）。**
米制值域**无上界**：`Z = fx × baseline_m / d`，`d → 0+` 时 `Z → +∞`，代码不钳制。一个视差 `0.06` 的噪声像素就是 `1000 m`。因此：① 伪彩渲染不要用全图 min-max，改用 `include/CV/camera/depth_colormap.h` 的百分位裁剪（默认 1%/99%）+ 固定量程钳制，用法见 [depth_colormap.md](./depth_colormap.md)；② 点云反投影传 `max_range`；③ 统计用中位数而非均值。

**Q17：能不能直接用 `cv::reprojectImageTo3D` 出点云？**
本模块**不做 Q 重投影换算，也不提供点云**。现状更正：`stereo_calibration` 已增 `Q` 字段（4×4，米制），`set_calibration` 在极线校正成功时由 `cv::stereoRectify` 算出并填入 `calibration().Q`；未校正时 `Q` 全零。`cv::reprojectImageTo3D` 所需的 Q 现在可从标定快照取，但库内**不消费它**——旋转外参下的 Q 重投影换算明确不做（另立专项，见方案 §9.1 compat 裁定）。米制深度可直接反投影：`X = (u - cx) × Z / fx`、`Y = (v - cy) × Z / fy`，内参取自 `calibration().intrinsics`。库内现成的反投影实现在 `include/engine/core/depth_backproject.h`，用 CV 内参的便捷重载在 `include/engine/core/depth_backproject_cv.h`（见 [depth_backproject_cv.md](../../engine/core/depth_backproject_cv.md)）。

**Q18：默认标定准不准？能不能直接上生产？**
默认值是**规格推算的名义值，不是实测标定**（`fx = fy = 1000` 来自 EFL 3.0mm ÷ 像素 3μm，基线 60mm 来自用户实测中心间距）。镜头畸变、装配误差与真实基线都会带来系统偏差，默认值的作用是"开箱即出米"，不是"开箱即准"。生产使用前必须实测标定后 `set_calibration` 覆盖，见 §3.4。

**Q19：改了标定，已缓存的深度图会立刻变吗？**
不会。`set_calibration` 只改标定，下一次深度计算才生效（深度线程每帧开始取一次快照）。`depth_unit()` 会**立刻**反映新单位，因此在"已切单位、缓存还是旧口径"之间有一个极短窗口。取深度图时不必担心：缓存内容与写入时的单位始终一致，只是它可能还是旧标定算出来的那一帧。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| **极线校正未真机达标验证** | rectify/remap 通路已接好（默认无畸变 `R=I` 时退化为恒等、逐像素容差 0），但**真机 dy < 0.5 px 未达标验证**：本轮按用户裁定不写采集/标定工具、不做真机 dy 验证（挂账）。实测 dy 中位数 +6.967 px（0.5 px 判据的 14 倍，见方案 §9.2），根因是极线校正此前完全缺失；`set_calibration` 传入真标定后是否能把 dy 压到判据内待现场采集验证 |
| **Q 重投影换算未做** | `stereo_calibration::Q` 已由 `set_calibration` 在校正成功时填入（4×4，米制），但库内不消费它；旋转外参下的 Q 重投影点云换算另立专项，本模块仍走 `include/engine/core/depth_backproject.h` 的米制深度反投影（见 Q17） |
| **默认标定值是名义值，未实测** | `fx = fy = 1000`、`cx/cy = 640/360`、`1280×720`、`baseline_m = 0.06` 全部来自 HBVCAM-W2280U3-2 V22 规格书推算 + 用户实测基线，**不是实测标定结果**。米制深度的系统偏差未量化，畸变系数与真实外参未建模。生产前必须实测覆盖 |
| 米制换算的判据未经真机验证 | `d > 0` 才换算、其余写 `0.0f` 的规则在真机上的实际有效率与近距表现未测（近距 `d` 大 → `Z` 小，属正常；远距 `d → 0` 时大量像素被判无效，具体阈值行为未测） |
| 米制值域无上界，离群值处理只在消费侧 | 库内 `get_depth_image` 不做任何钳制或裁剪。伪彩渲染的百分位裁剪在 `include/CV/camera/depth_colormap.h`（T10 落地，见 [depth_colormap.md](./depth_colormap.md)），反投影的截断在 engine 侧 `max_range`。默认消费路径（未做裁剪的裸 min-max）会产生"全蓝"伪彩，这一点在真机上的实际严重程度未评估 |
| 负视差与米制的交互未真机验证 | `min_disparity` 为负时负视差像素在米制下被写成 `0.0f`，是有意取舍；真机上用户开启负视差调试时的观感与可用性未验证 |
| `stereo_depth_cpu` 不校验 `uniqueness_ratio` 为负 | GPU 路径钳 0，CPU 原样传给 `cv::StereoSGBM::create`。OpenCV 侧对该值的取值域未在本仓库代码中确认 |
| `p1`/`p2` 仅在 CPU 清洗 | `p2 <= p1` 时 CPU 改 `p2 = p1 + 1`；GPU 完全不消费这两项 |
| 池块大小取 `probe.elemSize()`，读写按 `m_frame_type` | 两者由同一探测帧赋值，理论一致；若上层在 `init` 之后改变流格式（外部持有同一设备的其他代码），可能出现尺寸与实际数据不符 |
| 未做全量构建与真机验证 | 本手册的行为描述均来自源码与源码内注释（含真机记录），未在本环境运行验证 |

> 📌 T1 已实测（深度单帧打点 + 哨兵统一，2026-12-06），T5 增字段：`depth_compute_once` 每 30 帧打一条 `<StereoCamera> [depth-timing] 帧=N census=X.XXms match=Y.YYms 滤波=Z.ZZms 合计=W.WWms`（`MES::_inf`，走 stdout；`census=` 为 T5 新增，off 模式恒 0；`match=` 字段 2026-12-13 性能专项 P3 由中文「匹配=」改名，纯日志字段变更不动算法）。真机基线见 `examples/Robot Control/logs/run4_t1_05_probe_150s.log` 等 `run4_t1_*` 证据；实测 Release 单帧匹配约 880–1110 ms（GPU 路径，1280×720，`num_disparities=96`），与同 run 采集 fps 27.1 严重失配（约 27 倍），是后续 A/B 的对照基准。上表各条本轮不删除，留待 T4 统一处理。

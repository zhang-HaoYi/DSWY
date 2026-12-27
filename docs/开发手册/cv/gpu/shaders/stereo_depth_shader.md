# stereo_depth_shader 手册

> 模块文件：`include/CV/gpu/shaders/stereo_depth_shader.h`（header-only，纯常量定义，无对应 `.cpp`）
> 职责：双目视差计算着色器（**仅 GLSL，无 HLSL**）。单文件含五个着色器：Census 变换预计算、SAD 主匹配、Census+Hamming 主匹配、左右一致性合成（combine）、时域指数平滑（EMA）。
> 交叉链接：[../../camera/stereo_camera.md](../../camera/stereo_camera.md)、[../compute_shaders.md](../compute_shaders.md)、[optical_flow_shader.md](./optical_flow_shader.md)

> ⚠️ 本头**不在** [../compute_shaders.md](../compute_shaders.md) 的门面聚合列表中，也没有 `get_xxx_shader` 选择器。它由 `src/CV/camera/stereo_camera.cpp` 直接 `#include` 并使用，服务于 `StereoCamera` 的专用管线。与 `CV::gpu` 的通用算子不在同一抽象层。

> ⚠️ 只有 GLSL（`k_stereo_depth_glsl` 等五个），没有 `k_stereo_depth_hlsl`。DX12 后端无法使用本管线（`stereo_camera.cpp` 的 GPU 深度路径是 OpenGL 专用）。

目录：
1. [职责](#1)
2. [binding 布局](#2)
3. [push constant 布局](#3)
4. [线程映射](#4)
5. [行为详解](#5)
6. [完整示例](#6)
7. [常见问题](#7)

<a id="1"></a>
## 1. 职责

单文件含五个着色器。①②③ 构成主链路，④ 是主链路之前的可选预计算，⑤ 是 ① 的 Census 度量替代实现（编号沿用既有 ①②③ 以免打乱全篇交叉引用）：

| 序 | 常量 | 职责 |
|---|---|---|
| ① | `k_stereo_depth_glsl` | 双目 SAD 块匹配：在 `[min_disparity, max_disparity)` 视差范围穷举，右目按 `(x-d, y)` 采样。库提供 rectify 通路（默认关闭，`stereo_calibration::valid_rectify()` 为真时由 `depth_compute_once` 在灰度后前置一次 `cv::remap`，CPU/GPU 共用同一对校正图）；**着色器本身不感知校正**，它只是对送进来的左右灰度图做匹配 |
| ② | `k_stereo_combine_glsl` | 左右一致性检验（R2.2）：用反向匹配剔除遮挡/误匹配假视差 |
| ③ | `k_stereo_ema_glsl` | 时域指数平滑：平滑逐帧抖动，防拖影 |
| ④ | `k_stereo_census_glsl` | Census 变换预计算：把灰度图逐像素转成 7×7 邻域比较位串（48 位，`uvec2` 承载），供匹配阶段以 Hamming 距离取代 SAD 度量 |
| ⑤ | `k_stereo_depth_census_glsl` | Census + Hamming 主匹配：与 ① 同构的三段式结构（Pass A 平滑最优 / Pass B 次优 / 亚像素精化），但代价度量换成 48 位描述子的 Hamming 距离并在 3×3 窗内聚合；亚像素仍走 SAD 域 |

> ① 与 ⑤ 是**并存的两种实现**，不是替代关系。CPU 侧按 `census_enabled` 开关决定上传哪一份源码，`census_enabled = false` 时逐字节回退到 ①。① 因此保持一字未改，回退是"换一个字符串"，不依赖任何运行期分支。

### 1.0 Census 着色器（④）的语义

| 项 | 说明 |
|---|---|
| 窗口 | 7×7 固定，去中心 48 位，恰好压进 `uvec2`（`x` 装 bit 0..31，`y` 装 bit 32..47） |
| 比较语义 | 严格大于：邻域像素 > 中心像素置 1，相等一律置 0。平坦区描述子全 0，Hamming 恒等，歧义交由匹配阶段的最小代价余量判定 |
| 边界语义 | 邻域坐标 clamp 到 `[0, width-1] × [0, height-1]`（复制边缘）。**绝不能用 0 填充**——图外填 0 会让边框像素的邻域凭空出现强梯度，左边 7 列描述子系统性失真，直接导致左边界 7 列视差系统性偏小 |
| 位序 | 原始窗内序号 `raw = (dy+3)*7 + (dx+3)`，中心 `raw = 24` 剔除；有效位 `bit = raw < 24 ? raw : raw - 1`（取值 0..47） |
| 窗口为何固定 | 窗口一变位宽就变（7×7→48 bit 刚好装 `uvec2`），故为编译期常量，不做运行期可调 |
| 调用方式 | 左目、右目各独立 dispatch 一次，产出两张 `rg32ui` 描述子图；本段不参与视差求解，也不读写视差图 |
| 现状 | 着色器段与 CPU 参考实现对拍测试已就位（`tests/cv/test_cv_stereo_census.cpp`，7001 像素逐位一致）；主匹配侧的消费方是 ⑤（`k_stereo_depth_census_glsl`），已由 `tests/cv/test_cv_stereo_depth_census.cpp` 覆盖，接入 `stereo_camera.cpp` 属于后续任务 |

### 1.1 主着色器（①）的关键设计

| 项 | 说明 |
|---|---|
| SAD 曲线平滑 | raw SAD 曲线沿视差轴做 `[0.25, 0.5, 0.25]` 三点卷积平滑（滚动窗口实现，每步只新算 1 次 SAD） |
| 平滑的作用 | 最优/次优选取与唯一性检验均在平滑曲线上进行，等价于给每个候选汇入左右邻视差的证据，抑制逐视差独立噪声。真机 A/B 结论：raw 曲线噪声使唯一性检验过严，`u=10` 过度剔除 |
| 唯一性检验 | 两遍法精确实现。Pass A 滚动窗口求平滑最优；Pass B 同构遍历对排除最优邻域（`\|d - best_d\| <= 1`）的候选取最小平滑值作次优代价；`次优 < 最优 * (1 + uniqueness_ratio/100)` 判歧义，输出无效值 |
| ratio 关闭 | `ratio <= 0` 时 Pass B 整遍跳过（次优无消费者，白算一遍 SAD） |
| 亚像素插值 | 不依赖 Pass B（`ratio=0` 仍保留细化）。最优视差落在搜索区间内部时，用平滑曲线上 `d-1/d/d+1` 三点做二次曲线顶点拟合，`delta` clamp 到 `[-0.5, 0.5]` |
| 亚像素的中心点 | 复用 Pass A 的平滑最优值，两邻点局部重算（去重后约 3~5 次 SAD，仅 best 邻域） |
| 端点退化 | `best_d` 落在域端点时缺一侧邻域候选，退化为整数视差（`delta = 0`） |

### 1.1.1 主着色器（⑤，Census 度量）与 ① 的差异

⑤ 与 ① 的三段式骨架完全相同（Pass A 滚动平滑求最优、Pass B 排除邻域求次优、亚像素三点拟合），差异只在**度量**与**代价聚合方式**：

| 项 | ①（SAD） | ⑤（Census + Hamming） |
|---|---|---|
| 代价度量 | `sum(abs(l - r))`，量纲随图像增益漂移 | `bitCount(lc ^ rc)` 两路相加，48 位固定量纲 |
| 代价聚合 | `block_size × block_size` 窗内求和，代价随 `block_size²` 增长 | 固定 `3×3` 窗内 Hamming 求和，与 `block_size` 无关 |
| 单视差代价 | `block²` 次减法加绝对值 | 9 次异或加 18 次位计数 |
| 唯一性判据 | `次优 < 最优 * (1 + ratio/100)`（相对百分比） | `次优 < 最优 + ratio/10`（绝对余量，单位 Hamming 位） |
| 亚像素 | SAD 域三点拟合 | 仍走 SAD 域三点拟合（`binding = 1` 的右目灰度只为此保留） |
| binding | 3 个（0/1/2） | 4 个（0/1/2/3，多一个右目描述子图） |

> 聚合窗为什么固定 3×3 而不跟随 `block_size`：7×7 描述子本身已是 48 次邻域比较的聚合，单像素 Hamming 在噪声纹理下相邻视差经常打平（实测约 30% 像素选错），必须像 SAD 那样在空间窗内聚合；但聚合窗若跟随 `block_size` 取到 16，每视差要做 289 次异或加位计数，比 SAD 版 `block=16` 的 256 次减法加绝对值还贵，性能收益直接消失。固定 3×3 后每视差恒为 9 次异或加 18 次位计数。实测 `3×3` 聚合下已知答案用例 1166 像素全部命中（最大误差 0.21 像素，来自亚像素拟合）。

### 1.2 输出约定

| 情况 | 输出 |
|---|---|
| 有效像素 | `float(best_d) + delta`（亚像素视差） |
| 无效像素 | `k_disp_invalid = -1000.0` |

哨兵值选择理由（源码注释）："远离合法视差范围 `\|d\| <= 96`；旧约定 `-1.0` 会在 `min_disparity <= -1` 时与合法视差 `-1` 撞值，故改 `-1000`。"

展示层与 CPU 侧散斑过滤均按哨兵值识别无效（展示层已按 `disparity <= 0` 掩除，行为不变）。

> ⚠️ **GPU 路径假设**：`min_disparity > -999` 且 `min_disparity + num_disparities < 999`（合法视差远离哨兵）。combine 着色器以"视差 `<= -999`"判无效哨兵，合法视差若逼近 `-999` 会被误判为无效。默认参数（`min=0, num=96`）下 `|d| <= 96`，余量充足。

### 1.3 主链路的调用顺序（R2.2）

```text
Census 预计算（④，左目、右目各一次）→ 两张描述子图（仅 ⑤ 路径需要）
正向匹配（① 或 ⑤）→ fwd_disp
反向匹配（① 或 ⑤，交换左右目、视差域取负）→ rwd_disp
一致性合成（②）→ out_disp
时域平滑（③）→ final_disp
```

反向匹配由 CPU 侧传参控制（`min_rev = -(max_fwd-1)`、`max_rev = 1-min`，详见 [../../camera/stereo_camera.md](../../camera/stereo_camera.md) §5.5）。

Census（④）不在上述序列内：它是主链路之前的独立预计算。⑤ 路径下左目、右目各 dispatch 一次产出两张描述子图，其中右目那张作为 ⑤ 的 `binding = 2` 输入；① 路径不使用描述子，跳过 ④。

> ⚠️ 反向 pass 的锚点必须与正向逐字相同（`tile_x - HALF_MAX - max_disparity` 与 `tile_x - k_census_half - max_disparity`），因为 CPU 侧只是把视差域取负（`max_disparity` 变负），锚点公式依赖的是 `max_disparity` 的**代数值**而非绝对值。任何"按 `abs(max_disparity)` 或按 `disp_range` 重写锚点"的改动都会让反向 pass 静默错位——输出仍是非空视差图，只是整体平移若干像素。`tests/cv/test_cv_stereo_depth_census.cpp` 同时用文本护栏钉死公式写法、用实跑护栏断言反向 pass 全无效率低于 90%。

<a id="2"></a>
## 2. binding 布局

### 2.1 主着色器（①）

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `left_image` | r8 | readonly | 左目灰度（归一化 `[0,1]`） |
| `binding = 1` | `right_image` | r8 | readonly | 右目灰度 |
| `binding = 2` | `disparity_image` | r32f | writeonly | 输出视差图（单通道浮点） |

### 2.2 combine（②）

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `fwd_disp` | r32f | readonly | 正向视差图（① 的输出） |
| `binding = 1` | `rwd_disp` | r32f | readonly | 反向视差图（① 交换左右目后的输出） |
| `binding = 2` | `out_disp` | r32f | writeonly | 一致性检验后的最终视差图 |

一致性容差在着色器内固化（不加公有参数），无效输出沿用 `-1000.0` 哨兵。

### 2.3 EMA（③）

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `cur_disp` | r32f | readonly | 本帧视差（`lr` 开时 combine 输出 / `lr` 关时正向输出） |
| `binding = 1` | `hist_disp` | r32f | readonly | 历史视差（上一帧 EMA 输出，ping-pong 之一） |
| `binding = 2` | `out_disp` | r32f | writeonly | EMA 输出（下一帧的历史） |

`α`/防拖影跳变阈值在着色器内固化（不加公有参数），逐像素分支语义见 §5.3。

### 2.4 Census（④）

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `src_image` | r8 | readonly | 灰度源图（归一化 `[0,1]`，左右目各调一次） |
| `binding = 1` | `census_image` | rg32ui | writeonly | 输出描述子图，`x` = bit 0..31，`y` = bit 32..47 |

> ⚠️ 输出必须是整数格式（`r32g32_uint`），不能用 `r32g32_float` 或 `r16g16b16a16_float` 承载位串：浮点格式的线性过滤与 NaN/规格化处理会破坏位模式，且 `uvec2` 到 `vec4` 的隐式转换会丢精度。RHI 侧对整数格式已强制 `GL_NEAREST`（[../../../../../include/rhi/opengl/gl_resources.h](../../../../../include/rhi/opengl/gl_resources.h) 的纹理构造分支），采样不会被插值破坏。

### 2.5 Census 主匹配（⑤）

| 绑定 | 名称 | 格式 | 读写 | 语义 |
|---|---|---|---|---|
| `binding = 0` | `left_image` | r8 | readonly | 左目灰度（Census 源，线程内现算描述子） |
| `binding = 1` | `right_image` | r8 | readonly | 右目灰度（只供亚像素的 SAD 域精化） |
| `binding = 2` | `right_census_image` | rg32ui | readonly | 右目 48 位描述子（由 ④ 以右目为源图预计算一次） |
| `binding = 3` | `disparity_image` | r32f | writeonly | 输出视差图（单通道浮点） |

> ⚠️ ⑤ 比 ① 多一个 binding，且索引 3 才是输出。CPU 侧换绑定时必须同步改描述子集，不能沿用 ① 的 `{0, 1, 2}` 布局。
>
> 左目描述子不进共享内存：它只被本线程使用，逐线程在寄存器里现算 3×3 共 9 个（每个 7×7 光圈最远 ±4，`HALF_MAX = 8` 的光圈足够覆盖）。右目描述子必须进共享内存：同一个右像素会被左侧 96 列内所有视差的匹配读到，不预载会带来 96 倍的重复 `imageLoad`。

<a id="3"></a>
## 3. push constant 布局

沿用 `push_constant_1_N` 命名铁律，全部 `int`，经 `set_push_constants` 以 `uint32` 位模式上传、着色器内按 `int` 解读（与 [../compute_shaders.md](../compute_shaders.md) §5.1 的通用约定一致）。

### 3.1 主着色器（①）：6 个

| 序号 | 字段 | 类型 | 约束 |
|---|---|---|---|
| `1_0` | `width` | int | 图像宽（像素，`> 0`） |
| `1_1` | `height` | int | 图像高（像素，`> 0`） |
| `1_2` | `block_size` | int | 匹配块边长（`1~16`，偶数按 `half = block_size/2` 处理） |
| `1_3` | `min_disparity` | int | 最小视差（可为负，按位模式经 uint 传入） |
| `1_4` | `max_disparity` | int | 最大视差（遍历上界，`> min_disparity`） |
| `1_5` | `uniqueness_ratio` | int | 唯一性检验阈值（`> 0` 启用，`<= 0` 关闭）。① 与 ⑤ 的语义不同：① 是相对百分比（`次优 < 最优 * (1 + ratio/100)`），⑤ 是绝对余量 × 10（`次优 < 最优 + ratio/10`，单位 Hamming 位）。字段名保留以兼容既有调用方 |

> ⚠️ `1_5` 在两个主匹配实现里语义不同，切换 `census_enabled` 时必须同时调整取值：`ratio = 10` 在 ① 下是"次优允许比最优差 10%"，在 ⑤ 下是"次优允许只比最优差 1 个 Hamming 位"。⑤ 下常用值 20（即 2 位）。
>
> ⑤ 的 push constant 数量与 ① 完全相同（6 个，顺序一致），CPU 侧无需改上传代码，只改绑定的源码串与描述子集。

> ⚠️ `block_size` 的奇偶语义与 [optical_flow_shader.md](./optical_flow_shader.md) 不同。本 shader 块内遍历 `[-half, half]` **闭区间**，采 `2*half+1` 点。奇数 block（如 9 → `half=4`）恰为 `block*block` 点，与"边长"语义一致；偶数 block 在此语义下采 `block+1` 点。CPU 侧 `set_depth_params` 已钳为奇数（[../../camera/stereo_camera.md](../../camera/stereo_camera.md) §4.8），着色器不再二次钳正。

> ⚠️ `max_disparity - min_disparity <= 96`（`DISP_MAX_RANGE`，共享内存容量上限）。`block_size <= 16`（`HALF_MAX = 8`，共享内存光圈上限）。

### 3.2 combine（②）：2 个

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 图像宽 |
| `1_1` | `height` | int | 图像高 |

### 3.3 EMA（③）：2 个

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 图像宽 |
| `1_1` | `height` | int | 图像高 |

### 3.4 Census（④）：2 个

| 序号 | 字段 | 类型 | 说明 |
|---|---|---|---|
| `1_0` | `width` | int | 图像宽（像素，`> 0`） |
| `1_1` | `height` | int | 图像高（像素，`> 0`） |

窗口大小、比较语义、边界语义、位序全部在着色器内固化为编译期常量，不经 push constant 传递：窗口一变位宽就变（7×7 → 48 bit 恰好装进 `uvec2`），做成运行期可调会破坏描述子格式。

<a id="4"></a>
## 4. 线程映射

五个着色器一致：

| 项 | 值 |
|---|---|
| `local_size` | 16×16（`layout(local_size_x = 16, local_size_y = 16)`） |
| 全局 ID | 每输出像素一个 |
| 早退 | 坐标 `>= width/height` 直接返回 |
| 共享内存装载 | 按 `gl_LocalInvocationIndex` 跨步分工，装载后 `barrier()` 同步 |

Census（④）不使用共享内存：7×7 窗口逐像素 49 次 `imageLoad`，相邻线程的窗口高度重叠、纹理缓存命中率高，实测无需 LDS 中转；且它不参与 tile 协作，越界线程可在装载前直接早退（与主着色器不同，见下方警告）。

主着色器的共享内存布局（编译期定长）。① 与 ⑤ 是两份独立的源码串，各自的布局互不共存——CPU 侧只上传其中一份，故单次 dispatch 的占用取两者较大值 23680 B，而不是相加：

① SAD 路径（`k_stereo_depth_glsl`）：

| 数组 | 尺寸 | 内容 |
|---|---|---|
| `s_left` | 32×32 float | tile ± `HALF_MAX` 光圈 |
| `s_right` | 128×32 float | tile ± `HALF_MAX` 光圈 + x 方向扩展 `DISP_MAX_RANGE` |
| 合计 | 5120 float = 20480 B | |

⑤ Census 路径（`k_stereo_depth_census_glsl`，5×5 代价聚合窗口径）：

| 数组 | 尺寸 | 内容 |
|---|---|---|
| `s_left_raw` | 256 uint | 32×32 灰度原值，4 像素打包 1 字 |
| `s_right_raw` | 1024 uint | 128×32 灰度原值，4 像素打包 1 字 |
| `s_right_census` | 2320 uvec2 | 20×116 右目描述子瓦片 |
| 合计 | 1024 + 4096 + 2320×8 = 23680 B | |

> ⚠️ 共享内存容量不能假定"32KB 保底"。GL 4.3 规范对 `GL_MAX_COMPUTE_SHARED_MEMORY_SIZE` 的下限只有 **16384 B**，两份布局都超出该下限，在只满足规范下限的实现上会分配失败并报 `C5041 cannot locate suitable resource to bind variable`。真机实测：NVIDIA RTX 5060 Laptop = 49152 B（21536 B、23680 B 与 25888 B 均可分配，65536 B 申请失败），AMD Radeon 610M = 65536 B。换机器或换驱动时须按实测上限复核。
>
> ⑤ 的右目瓦片只有 20×116 而不是 32×128：瓦片只需按**代价聚合窗**半径（`k_census_half = 2`）扩边，不需要再留描述子半径 3 的余量——描述子已在 `rg32ui` 图里按像素预计算好，瓦片只是搬运。列向覆盖复核：列下标 `= lx + bx + max_disparity - d ∈ [1, 19 + disp_range] ⊆ [1, 115] < 116`；行下标 `= ly + by ∈ [0, 19] < 20`（瓦片锚点的 `-k_census_half` 与装载原点的 `-k_census_half` 相消，取用式不再带 `k_census_half`）。
>
> 3×3 聚合窗时期该瓦片是 18×114 = 16416 B、合计 21536 B；提到 5×5 后 LDS 增加 2144 B，仍在 RTX 5060 的 49152 B 与 AMD 610M 的 65536 B 之内。`src/CV/camera/stereo_camera.cpp` 的 `k_census_lds_bytes` 已同步为 23680。

闭区间光圈边界复核（①，源码注释，最坏 `half_block = HALF_MAX = 8`，即 `block_size = 16`）：`s_left` 行索引 `ly+8+dy` 最大 `15+8+8 = 31 < LEFT_H=32` ✓，列 `lx+8±8 ∈ [0,31]` ✓；`s_right` 列向 `dx` 仍在 ±8 内，`lx+8+(max-d)+dx ∈ [1,127] < RIGHT_W=128` ✓。

> ⚠️ 越界的输出线程也参与共享内存装载（tile halo 依赖全组协作），仅跳过最终写入。这是主着色器与 [optical_flow_shader.md](./optical_flow_shader.md) 等逐像素着色器的关键差异：不能在装载前就 `return`，否则同组其他线程的 halo 数据缺失。

<a id="5"></a>
## 5. 行为详解

### 5.1 SAD 曲线平滑

raw SAD 曲线沿视差轴做 `[0.25, 0.5, 0.25]` 三点卷积平滑，滚动窗口实现（每步只新算 1 次 SAD）。平滑后曲线用于最优/次优选取与唯一性检验。

真机 A/B 结论（源码注释）：raw 曲线噪声使唯一性检验过严，`u=10` 过度剔除。平滑等价于给每个候选汇入左右邻视差的证据。

### 5.2 两遍法唯一性检验

| Pass | 内容 |
|---|---|
| A | 滚动窗口求平滑最优（`best_d`、`best_cost`） |
| B | 同构遍历，对排除最优邻域（`\|d - best_d\| <= 1`）的候选取最小平滑值作次优代价 |

判定（①）：`次优 < 最优 * (1 + uniqueness_ratio/100)` 时判歧义，输出 `k_disp_invalid`。

判定（⑤）：`次优 < 最优 + uniqueness_ratio/10` 时判歧义，输出 `k_disp_invalid`。改用绝对余量的理由是量纲：① 比的是灰度绝对差，随图像增益漂移，只有比值可比；⑤ 的 Hamming 距离是位计数，量纲固定（0..48 位，5×5 聚合后 0..1200，3×3 时期为 0..432），"次优比最优差多少位"本身就是可移植的绝对量。

`ratio <= 0` 时 Pass B 整遍跳过（省一遍代价遍历）。

### 5.3 EMA 的四分支

`k_ema_alpha = 0.6`（新值占 60%）、`k_ema_max_jump = 4.0`（像素）都在着色器内固化。

| 条件 | 输出 | 理由 |
|---|---|---|
| `cur <= -999`（本帧无效） | `cur` | 不用旧值填洞（否则冻结上一帧有效值，产生"幽灵深度"），历史不被无效值污染 |
| `hist <= -999`（无历史） | `cur` | 首帧/纹理重建后起步 |
| `\|cur - hist\| > 4.0`（大跳变） | `cur` | 运动/遮挡边界/深度突变，混合会把新旧两层视差搅出拖影（ghosting） |
| 其余 | `0.6*cur + 0.4*hist` | 正常 EMA 混合，平滑正常抖动 |

响应时间约 `1/(1-α) ≈ 2.5` 帧。

> ⚠️ GLSL 铁律（源码注释，真机 NVIDIA C1115 教训）：局部变量名不得与 image uniform 同名或遮蔽。内层同名声明会把 `imageStore` 第一参变成 `float`。EMA 着色器因此用 `cur/hist/out_v` 而非 `cur_disp/hist_disp/out_disp`。改造时保持该命名。

### 5.4 共享内存约束

| 常量 | 值 | 说明 |
|---|---|---|
| `TILE` | 16 | 与 `local_size` 一致 |
| `HALF_MAX` | 8 | `block_size` 上限 16 对应的最大半块 |
| `DISP_MAX_RANGE` | 96 | 视差搜索范围上限 |
| `LEFT_W` / `LEFT_H` | 32 | tile + 2×光圈 |
| `RIGHT_W` | 128 | tile + 2×光圈 + 视差扩展 |
| `RIGHT_H` | 32 | 同 `LEFT_H` |
| `LOCAL_THREADS` | 256 | 16×16 |
| `k_census_window` | 7 | Census 描述子窗边长（⑤ 与 ④ 共用） |
| `k_census_radius` | 3 | 描述子半径（⑤ 与 ④ 共用） |
| `k_census_half` | 2 | 代价聚合窗半径，固定 2 即 5×5 |
| `k_census_agg` | 5 | 代价聚合窗边长（`2*k_census_half+1`；窗内描述子总数 = 边长² = 25） |
| `k_rc_w` | 116 | 右目描述子瓦片宽（`TILE + 2*k_census_half + DISP_MAX_RANGE`） |
| `k_rc_h` | 20 | 右目描述子瓦片高（`TILE + 2*k_census_half`） |
| `k_rc_size` | 2320 | 右目描述子瓦片元素数（`116*20`） |

运行期参数（`block_size`、`max_disparity - min_disparity`）不得超过上限，否则共享内存越界。

> ⚠️ ⑤ 的代价聚合窗 `k_census_half` 与 ① 的 `block_size` 解耦：`block_size` 在 ⑤ 里只决定**亚像素 SAD 精化窗**的边长（沿用 ① 的 `half_block = block_size/2` 闭区间语义），不参与 Hamming 代价的聚合。理由见 §1.1.1。`block_size` 的上下限校验（`1 ~ 2*HALF_MAX`）在 ⑤ 中照旧执行。

> ⚠️ 聚合窗为什么是 5×5 而不是 3×3（T5 修复轮方向 B，用户 2026-12-10 裁定）：3×3 窗在真实低纹理场景下代价面空间连贯性不足，LR 一致性检验后残留呈**碎片化孤立点**，面积普遍 `<= 100`，被 `filterSpeckles(area <= 100)` 整片清空——这是「深度都剔除没了」的结构性根因。5×5 把每点代价由 9 个描述子扩到 25 个，等效于把代价面做了 2 倍半径的空间积分，残留连通面积随之变大。
>
> 代价与陷阱：每视差异或加从 9 增至 25（2.78 倍）；更关键的是 `uvec2 lc_block[25]` 占 **50 个 uint 寄存器/线程**，若驱动把它降级到 local memory（spill），每视差 25 次取用会变成 25 次私有内存读，耗时会明显劣化。真机耗时对比留待核显基线轮次，届时若劣化明显，取舍方向是改成两层循环不预存全部 25 个描述子，或按行复用（每行 5 个滚动）。

### 5.5 Census 的位编码与验证

位序定义（CPU 参考实现必须逐位一致）：

| 量 | 定义 |
|---|---|
| 窗内原始序号 | `raw = (dy + 3) * 7 + (dx + 3)`，`dx, dy ∈ [-3, 3]`，取值 `0..48` |
| 中心序号 | `raw = 24`（`dy = 0, dx = 0`），不参与比较，直接剔除 |
| 有效位序号 | `bit = raw < 24 ? raw : raw - 1`，取值 `0..47` |
| 存储位置 | `bit 0..31` → `census_image.x` 的对应位；`bit 32..47` → `census_image.y` 的 `bit-32` 位 |

判据：`neighbor > center` 置 1，否则置 0（**相等取 0**，严格大于）。比较在 `[0, 255]` 整数域进行，着色器内用 `int(imageLoad(...).r * 255.0 + 0.5)` 还原（r8 归一化采样值乘 255 再四舍五入，避免浮点比较引入抖动）。

对拍验证（`tests/cv/test_cv_stereo_census.cpp`）：

| 用例类型 | 覆盖 |
|---|---|
| 纯 CPU | 位序映射（48 个偏移逐一置位）、严格大于语义（相等/大 1/小 1 三态）、边界 clamp（3×3 图全 1 而非 0 填充的 8 位）、手推斜坡掩码 |
| GPU 对拍 | 平坦区、渐变、棋盘、硬边缘、噪声、极小图（3×3，窗口大于图像）、奇数尺寸（37×23），共 7001 像素逐位比对，断言不一致位为 0 |

> ⚠️ 边界语义反证：若用 0 填充，3×3 图中心像素的 48 个邻域里只有 8 个在图内，另外 40 个填 0 必然小于中心值 10 而取 0 位，描述子只剩 8 位；clamp 语义下这 40 个位置复制边缘像素 200 > 10，全部置 1，得 48 位全 1。测试用例 `boundary_clamps_edges_not_zero_fill` 断言的正是 `lo == 0xFFFFFFFF && hi == 0xFFFF`。

<a id="6"></a>
## 6. 完整示例

经 `StereoCamera` 的 GPU 深度路径自动调用（`prefer_gpu = true` 且 OpenGL 后端可用），门面不直接暴露。单独取源码串的写法（含全部所需 `#include`，可直接编译，未在本环境运行验证）：

```cpp
#include "CV/gpu/shaders/stereo_depth_shader.h"   // 直接包含，不在 compute_shaders.h 聚合列表
#include <cstdio>
#include <cstring>

int main() {
    // 五个 GLSL 常量（无 HLSL 对应）
    const char* census = CV::gpu::shaders::k_stereo_census_glsl;
    const char* depth  = CV::gpu::shaders::k_stereo_depth_glsl;
    const char* depth_census = CV::gpu::shaders::k_stereo_depth_census_glsl;
    const char* comb   = CV::gpu::shaders::k_stereo_combine_glsl;
    const char* ema    = CV::gpu::shaders::k_stereo_ema_glsl;

    std::printf("census head: %.12s\n", census);
    std::printf("depth head: %.12s\n", depth);
    std::printf("depth_census head: %.12s\n", depth_census);
    std::printf("has -1000 sentinel: %d\n",
                std::strstr(depth, "-1000") != nullptr ? 1 : 0);
    std::printf("depth_census binds rg32ui: %d\n",
                std::strstr(depth_census, "rg32ui") != nullptr ? 1 : 0);
    std::printf("ema has alpha 0.6: %d\n",
                std::strstr(ema, "0.6") != nullptr ? 1 : 0);

    // 主着色器 push constant：6 个全 int（① 与 ⑤ 数量、顺序完全一致）
    int pc_main[6] = {
        1280, 720,            // width, height
        9,                    // block_size（奇数，见 §3.1；⑤ 里只决定亚像素 SAD 精化窗）
        0, 96,                // min_disparity, max_disparity（max-min = 96 <= DISP_MAX_RANGE）
        20                    // uniqueness_ratio（⑤ 下表示 2 个 Hamming 位的绝对余量）
    };
    // Census / combine / EMA 的 push constant：2 个（width, height）
    int pc_two[2] = { 1280, 720 };
    std::printf("main pc=%d ints, census/combine/ema pc=%d ints\n", 6, 2);
    return 0;
}
```

<a id="7"></a>
## 7. 常见问题

**Q1：为什么没有 HLSL 版本？**
本管线是 `StereoCamera` 专用，当前只在 OpenGL 后端实现（[../../camera/stereo_camera.md](../../camera/stereo_camera.md) §5.5 注明 DX12 后端为后续实现）。`k_stereo_*_glsl` 是唯一变体。

**Q2：`min_disparity` 传负值会被哨兵误判吗？**
GPU 路径假设 `min_disparity > -999` 且 `min_disparity + num_disparities < 999`（§1.2）。默认参数下 `|d| <= 96`，余量充足。要接近 `-999` 需改哨兵值或约束范围。

**Q3：`block_size` 传偶数会怎样？**
块内遍历 `[-half, half]` 闭区间，采 `2*half+1` 点（§3.1）。偶数 block（如 8 → `half=4`）采 9 点，与"边长 8"语义不一致。CPU 侧 `set_depth_params` 已钳为奇数，着色器不再二次钳正。

**Q4：`uniqueness_ratio` 传 0。**
Pass B 整遍跳过，无唯一性检验（§5.2）。亚像素插值仍保留。注意 ① 与 ⑤ 下该字段的量纲不同（百分比 vs 绝对余量 × 10），切换实现时须同步改值（§3.1）。

**Q5：为什么越界线程要参与共享内存装载？**
tile halo 依赖全组协作（§4）。跳过装载会让同组其他线程的 halo 数据缺失。这是本 shader 与逐像素着色器的关键差异。

**Q6：输出 `-1000.0` 是什么意思？**
无效像素哨兵（§1.2）。合法视差 `|d| <= 96`，远离 `-1000`。展示层与 CPU 散斑过滤按此识别。

**Q7：`alpha = 0.6` 能调吗？**
不能。着色器内固化（§5.3）。要调整需改造着色器。

**Q8：为什么用 `-1000.0` 而不是 `-1.0`？**
旧约定 `-1.0` 会在 `min_disparity <= -1` 时与合法视差 `-1` 撞值（§1.2）。`-1000` 远离合法范围。

**Q9：五个着色器必须都调吗？**
`lr_check = false` 时跳过 combine（②），直接用正向视差进 EMA（③）。EMA 是可选的时域平滑，不调则逐帧抖动无平滑。Census（④）只在走 ⑤ 路径时需要：左右目各 dispatch 一次产出两张描述子图，其中右目那张作为 ⑤ 的 `binding = 2` 输入。走 ① 路径时不调 ④。

**Q10：与 [optical_flow_shader.md](./optical_flow_shader.md) 的块匹配有什么区别？**
本 shader 是双目视差（左右目 SAD 匹配，输出单通道视差），[optical_flow_shader.md](./optical_flow_shader.md) 是帧间光流（前后帧块匹配，输出 rg16f 位移向量）。两者共享"块匹配 + SAD + 亚像素拟合"的思路，但输出语义、binding、push constant 布局都不同，不可混用。

**Q11：Census 的窗口为什么固定 7×7，不能像 `block_size` 那样调？**
位宽决定的。7×7 去中心 48 位，恰好压进一个 `uvec2`（两个 32 位）。窗口一变位宽就变：5×5 只剩 24 位判别力不足，9×9 要 80 位得占 3 个 32 位、输出格式与内存翻倍。所以窗口是编译期常量，不走 push constant（§3.4）。

**Q12：Census 边界为什么必须 clamp，不能填 0？**
填 0 会在图边框造出虚假的强梯度：图内像素通常远大于 0，边框像素的邻域一旦越界就被判成"邻域远小于中心"，48 位里图外那部分全取 0。这会让左边界 7 列的描述子系统性失真，直接导致左边 7 列视差系统性偏小。clamp 复制边缘像素则保持邻域统计特性与图内一致（§5.5 有反证用例）。

**Q13：⑤ 与 ① 怎么选？**
⑤ 把每视差的代价从 `block_size²` 次减法加绝对值降到 9 次异或加 18 次位计数，且与 `block_size` 无关，是性能跃迁的来源；代价是多一次 Census 预计算 dispatch（左右目各一次）和一份 `rg32ui` 中间图。当前 CPU 侧尚未接入开关（`stereo_camera.cpp` 仍只调 ①②③），两份源码并存、⑤ 由 `tests/cv/test_cv_stereo_depth_census.cpp` 独立覆盖。接入方式：`census_enabled = true` 时先调 ④ 两次产出描述子图，再把 ⑤ 作为主匹配源码串、按 §2.5 的四 binding 布局绑定；`false` 时一字不改地回到 ① 的三 binding 布局。回退之所以能做到逐字节等价，是因为 ① 的源码串在本次改造中完全未被触碰（由测试的 FNV-1a 指纹断言钉死）。

**Q14：⑤ 的代价聚合窗为什么固定 3×3，不跟随 `block_size`？**
两个原因。其一，7×7 描述子本身已经是 48 次邻域比较的聚合，再叠一层空间窗只是压残余噪声，实测 3×3 已足够（已知答案用例 1166 像素全部命中，最大误差 0.21 像素，来自亚像素拟合）。其二，聚合窗若跟随 `block_size` 取到 16，每视差要做 289 次异或加位计数，比 ① 在 `block=16` 时的 256 次减法加绝对值还贵，性能收益归零。固定 3×3 后每视差恒为 9 次异或加 18 次位计数，与 `block_size` 解耦（§1.1.1、§5.4）。

**Q15：⑤ 的亚像素为什么还读 `binding = 1` 的右目灰度？**
Hamming 距离是整数位计数，沿视差轴是阶梯函数，三点二次拟合会把 `delta` 钉在 0 或跳到端点，等于放弃亚像素。所以 ⑤ 只用 Census 把 `best_d` 找对，再在 `±1` 邻域内用 SAD 做连续曲线拟合——`binding = 1` 的右目灰度只为这一步保留。中心点不能复用 Pass A 的 `best_sm`（那是 Hamming 域，与两侧 SAD 域不同量纲），必须按同一 SAD 平滑公式局部重算（§1.1.1）。

<a id="8"></a>
## 8. 待确认

| 项 | 说明 |
|---|---|
| 未做全量构建与真机验证 | 行为描述来自 shader 头注释与 `stereo_camera.cpp` 调用点；Census（④）段有 CPU 对拍测试（`tests/cv/test_cv_stereo_census.cpp`，7001 像素逐位一致），⑤ 段有独立的已知答案与 CPU 对拍测试（`tests/cv/test_cv_stereo_depth_census.cpp`，8 用例全过、真空跑 0），但整条管线未做真机 A/B 与端到端耗时实测 |
| 无 HLSL 版本 | DX12 后端无法使用本管线，`StereoCamera` 的 GPU 深度路径是 OpenGL 专用 |
| 哨兵值 `-1000.0` 与合法范围的耦合 | GPU 路径假设 `min_disparity > -999`（§1.2），极端参数下会被误判 |
| `block_size` 偶数的语义偏离 | §3.1，CPU 侧已钳正但着色器不二次校验 |
| `alpha`/`k_ema_max_jump`/一致性容差均固化 | 不可调，需改造着色器 |
| 共享内存上限硬约束 | `block_size <= 16`、`max_disparity - min_disparity <= 96`，超限越界；两份布局各 20480 B / 23680 B，均超出 GL 4.3 规范下限 16384 B（§4） |
| ⑤ 尚未接入 `stereo_camera.cpp` | ⑤ 段、CPU 参考实现、对拍与已知答案测试均已就位，但 `stereo_camera.cpp` 仍只调 ①②③；接入（含 `census_enabled` 开关）属于后续任务 |
| ⑤ 与 ① 的 `uniqueness_ratio` 量纲不同 | ① 是百分比、⑤ 是绝对余量 × 10（§3.1）。接入开关时必须同步改默认值，否则唯一性检验的严格程度会差一个数量级 |
| Census 平坦区判别力为零 | 整块同色时 48 位全 0，任意两像素 Hamming 恒为 0，度量完全失效；须由匹配阶段的最小代价余量判定兜底 |

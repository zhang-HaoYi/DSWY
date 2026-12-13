# 双目深度 GPU 匹配算法重写（Census + Hamming + SAD 精化）

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-06T09:37:05.371Z
> 会话：s-387df643e8（session-fc8e9070-e6fd-4af0-ae1f-04acf84312b5）
> 路线裁定：严格串行：T1 → T2 → T3 → T4 → T5 → T6 → T7 → T8。T1 与 T2 可并行（T1 是只读测量，T2 是 RHI 枚举扩展，无文件交集），但 T3 必须等 T2 完成。T4 是关键路径瓶颈，T5/T6 依赖 T4 的着色器接口定型。T7 真机标定需 T5+T6 完成。T8 文档在 T7 后统一同步。

---

## 0. 目标与范围

把双目深度 GPU 匹配从「每像素每视差重算 9×9 窗口 SAD」改为「Census 变换 + 整数 Hamming 粗匹配 + 5×5 SAD 亚像素精化」，消除约 324 倍的算法冗余，使单帧 GPU 匹配从实测中位 920.57ms 降到 ≤14ms、端到端 ≤25ms，同时保持最近可测距离 0.632m 与有效视差质量不降。同时补齐 RHI 缺失的整数纹理格式（r32g32_uint，GL/VK/DX12 三后端）。不改标定、不加滤波、不强制切换 GPU——换独显只能把 920ms 暴力压到 50-80ms，解决不了根因。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 不改公式与标定语义：disparity_to_meters 公式、stereo_calibration::valid() 语义、DepthUnit 枚举一律不动** |  | git diff 中 camera_base.h / stereo_calibration.h 零改动，既有 6 条 disparity_to_meters 断言全过 |
| **C2 灰度回退：census_enabled=false 时逐字节回退到现有 SAD 着色器行为，不得有行为漂移** |  | off 模式与 HEAD 输出视差逐像素比对（容差 0），新增测试钉住 |
| **C3 不引入新依赖：不用 ximgproc、不开 OpenCV contrib、不新增第三方库** |  | vcpkg.json 零改动，CMake 无新增 find_package COMPONENTS，include 只增 opencv2/core.hpp 级别 |
| **C4 端到端 ≤25ms：真机实测单帧深度合计（匹配+回读+散斑+换算）不超过 25ms** |  | 真机 [depth-timing] 合计字段 ≤25ms，连续 3 轮采集 |
| **C5 不动标定值：内参与基线保持库内默认（fx=1000 fy=1000 cx=640 cy=360 baseline=0.06）** |  | [calib] 日志内参与基线值与现状逐位相同 |
| **C6 RHI 三后端齐备：整数纹理格式必须在 GL/VK/DX12 五处映射表（to_gl_internal_format/to_gl_format/to_gl_type/to_vk_format/to_dxgi_format）同时补齐** | 原文写「四张」漏列 to_gl_internal_format，缺它纹理根本无法创建；T2 质量轮裁定实质要求为五处，实现已补五处 | 三个 utils 头与 types.h 的 diff 覆盖全部五类映射；留空处不得出现 throw rhi_error 路径 |
| **C7 不触碰用户并行未提交改动：R12 白名单（docs/开发手册/cv/README.md、realsense_camera.md、include/CV 与 src/CV 中非本任务文件）只读不改** |  | git status 前后对比，用户并行文件零触碰；新文件仅限本任务白名单 |
| **C8 产品代码不做 GPU 强制切换：不添加 NvOptimusEnablement / AmdPowerXpressRequestHighPerformance 导出，不改任何 GPU 首选项的持久化状态——算法问题用算法解决** | 用户 m00220 原话：「记录环境改变：当前显示为5060，所以深度会变快，但不是问题解决。建议：运行时，用临时变量挂在核显上，以测试算法改进的成果」；m00281 裁定「其实方案二是原话」，即**允许测试期临时改注册表、测完恢复**。据此把原「不改注册表」放宽为「可临时改、必须恢复、必须留证」 | ① 全仓 grep NvOptimusEnablement / AmdPowerXpressRequestHighPerformance 仍为零命中（产品代码侧不放宽）；② 每次临时改注册表前必须先导出原值到 `examples/Robot Control/logs/` 证据文件，测后逐键恢复并复读校验与导出值逐字节相同；③ 临时条目只允许指向本专项被测 exe，不得残留 |
| **C9 combine 与 EMA 着色器零改动** |  | stereo_depth_shader.h 的 combine 段与 EMA 段 diff 为零 |
| **C10 测试覆盖：新算法必须有 CPU 参考实现对拍测试；既有 12 项 CV ctest 与 engine 反投影 31 点断言不得破坏** |  | mylib_add_simple_test 注册新测试；全量 ctest -R ^test_cv_ 与 test_depth_backproject_cv 复跑 exit 0 |
| **C11 性能基线必须在核显下取：用户 2026-12-10 原话「取基线时需要使用临时环境变量设定适配器为核显，否则在独显的暴力计算下，改动基线不对」；但同日实测证伪环境变量路线（14 种组合全无效），根因是显示器物理挂在 NVIDIA 上、AMD 610M 无显示输出（Availability=8），WGL 上下文恒由 nvoglv64.dll 提供，AMD 的 atio6axx.dll 永不被加载；WGL_AMD_gpu_association 未暴露。用户二次裁定原话「明天切吧，现在写eco也白带，今天是物理限制，这个总线只有独显。明天跑性能验收，今天先功能」** | 分两段执行：①**今天（2026-12-10）只做功能验收**（有效率、C2 容差 0、ctest、构建、伪彩图），不取任何性能基线，不得因缺性能读数阻塞；②**明天切核显后做性能验收**（T7 端到端 ≤25ms、耗时对比、滤波速度红线），切法由用户改显示拓扑（Armoury Crate Eco / BIOS MUX / 外接屏接核显口）并重启，取基线前必须跑 %TEMP%\igpu_shim_verify\probe.exe 贴出 GL_RENDERER + LDS + ICD 三行自检；③任何性能数字必须标注 GPU 名与 LDS，禁止裸报；dGPU 基线（RTX 5060/LDS=49152）与 T1 的 AMD 基线（LDS=65536）不可混比；④作废旧认知「不导出 NvOptimusEnablement 即落核显」——run7_t1_lds_probe.log:101 的 AMD 结果是当时显示器接在 AMD 上所致，不得再作证据；⑤rocore.exe 的 GpuPreference=2 是用户有意设置不得改动 | 功能验收日志不含任何未标注 GPU 的性能数字；性能验收日志含 GL_RENDERER + LDS + ICD 三行取证且 GL_RENDERER 为 AMD Radeon(TM) 610M |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| GPU 单帧匹配耗时 | GPU 匹配单帧中位 920.57ms / P95 1103.41ms（150 帧真机 run4_t1_05/07） | ≤14ms |
| 单帧深度端到端合计（[depth-timing] 合计字段） | 921.79ms | ≤25ms |
| 深度流帧率 | 约 1.0 帧/秒（采集 27.1 fps，失配 27 倍） | ≥25 帧/秒，不再拖采集后腿 |
| valid 有效像素比例（同场景 A/B） | 13.8%（q02 stride=8）/ 21.6%（q06 baseline 65） | 不低于现状，目标持平或提升 |
| 最近可测距离 / 有效值域 | z_min=0.632m z_max=8.000m | 不变（num_disparities 保持 96） |
| 既有测试通过率 | 12 项 CV ctest 全过（test_cv_* 9 项 + interactive 3 项 DISABLED） | 12/12 全过，engine 反投影 31 点断言不破 |
| RHI 整数纹理格式 | 无整数纹理格式，无 Census，无共享内存上限查询 | GL/VK/DX12 三后端齐备 r32g32_uint |
| 着色器编译与 LDS 占用 | 920ms 时被完全掩盖，实测 readback 同步 + filterSpeckles 已存在 | LDS ≤30KB 可编译，25.3KB 设计通过 |

## 3. 明确不做

- 不做任何滤波（导向滤波/双边/形态学/填孔）——属既有滤波专项方案，Census 完成后回归
- 不改标定流程、不做相机标定、不动内参与基线值
- 不引入 PBO 异步回读（挂账；Census 完成后回读会暴露成 6-11ms 新瓶颈，届时单独处理）
- 不改 CPU SGBM 路径的参数语义与 p1/p2 清洗逻辑
- 不做 GPU 侧散斑滤波（连通域在 GPU 上很难）
- 不强制切换 GPU（不加 NvOptimusEnablement、不改注册表 GPU 首选项）
- 不改 combine 与 EMA 两段着色器
- 不改 depth_backproject / depth_colormap 的消费侧语义
- 不调整 num_disparities（保持 96，最近可测距离不变）

### 3.1 重大更正（2026-12-10 实测）：极线校正整段缺失，标定升为最高优先级

原文「不改标定流程、不做相机标定」的前提是「标定已可信」。2026-12-10 用 ORB/SIFT 特征匹配实测证伪该前提，用户裁定「标定升为最高优先级，暂停调参」：

- **实测 dy 中位数 = +6.967 px**（SIFT n=2025，MAD 剔除 4.9%），是用户判据 0.5 px 的 14 倍；|dy|<0.5 / <1.0 / <2.0 占比均为 **0.00%**。直方图无一箱落在 0 附近，是整体平移而非噪声。
- 四法交叉验证一致：SIFT +6.97 / ORB 25 帧 +7.00~7.20 / 相位相关 −7.65 / 行投影互相关 −7（相关 0.9981）；25 帧逐帧中位数全部 +7.166~+7.200，非单帧偶然。
- dx 中位数 +27.462 px（正值、0~96 内，反推 Z≈2.17 m 合理）→ **水平匹配正确，缺陷只在垂直方向**。
- dy 分解：恒定垂直偏移 c=+9.3 px（主导，装配错位约 15 mm）、fy 失配 b=−0.57%、**极线斜率 s≈0.084°（roll 贡献 <0.25 px）**。整机相对房间歪 +8.02° 与 dy 无关（极线是相机坐标系内部几何，E'=Q·E·Qᵀ 在左目系不变），子代理已定量证伪「摆正相机可改善 dy」。
- **根因排序**：E 完全未做极线校正（根因）> A 垂直装配错位 > B fy 失配 > D 镜头畸变 > C roll。
- **全仓 `stereoRectify` / `initUndistortRectifyMap` / `undistort` 零命中**，`stereo_depth_cpu` 把原始灰度直接喂 SGBM。现有标定值 fx=fy=1000、cx/cy=640/360 为规格推算（代码注释自述「这是规格推算值，不是实测标定结果」），仅 baseline=0.06 为卡尺实测。
- **单应校正只能把 dy 压到 −0.008~−0.210 px，但 |dy|<0.5 占比仅 43~64%**（非刚性畸变单应救不回）→ 必须做含畸变系数的真标定。

**据此的优先级变更**：①先补 `stereoRectify` + `remap`（现有 `stereo_calibration` 只有 intrinsics+baseline，装不下 R/T/D/Q，需扩展）与真标定（棋盘格采集）；②在此之前 **Census 聚合窗、speckle、margin 等任何参数调整一律暂停**——在未校正的数据上调参无意义；③原 §3「不改标定」条款在本专项内**作废**，改为「先修标定，再继续调参」。证据：%TEMP%\epipolar_check\REPORT.md 等 20 个文件。


## 4. 关键决策

- 匹配代价换 Census 变换 + Hamming 距离：把每像素 196 次 81-tap SAD（约 2.93e10 次绝对值累加/帧）降为整数异或+popcount，工作量降 81 倍，且抗光照变化优于 SAD
- Census 必须独立预计算 dispatch（左右各一次），不能在 match 内现场算：左目 census 与视差无关、右目与视差强相关，现场算每个 (px,d) 要 49 次比较只赚 40%
- 亚像素精化用 SAD 域而非 Census 域：Census 负责把 best_d 找对（抗噪抗光照），SAD 只负责在 ±1 内给连续曲线（保亚像素）。5×5 窗（9×9 的 31% 成本），现有亚像素段 :322-410 结构完全不动只换数据源
- Census 窗 7×7（48 bit，uvec2）：5×5 判别力不足，9×9 在 32KB LDS 下放不下（需 12B/px，右目瓦片 31KB 顶满）
- 新增纹理格式 r32g32_uint，三后端映射一并补齐（texture_format 是全局枚举，留空未来切后端会抛 rhi_error）
- uniqueness_ratio 保留字段名、语义改为绝对余量×10（用户裁定）：整数 Hamming 域下原百分比判据会崩——best=0 时恒真，best 很小（1-3）时 +5% 容差小于一个量化步，退化成严格相等
- 唯一性改绝对余量 min_cost_margin（单位=Hamming 位），初值 2，真机扫 1/2/3/4 四档；0 = 关闭检验
- census_enabled 灰度开关默认 true：false 时回退现有 SAD 着色器，为此保留 k_stereo_depth_glsl 不删
- 共享内存从 float 改 r8 打包：源图本身就是 r8_unorm，存 float 是 4 倍浪费，精度零损失——这是把 25.3KB 压进 30KB 红线的关键杠杆
- 右目 Census 用独立瓦片 halo 3（22×118 而非 32×128），省 11KB；反向 pass 必须照抄正向的锚点公式 tile_x - HALF_MAX - max_disparity，否则静默错位不报错
- Census 边界用 clamp 复制边缘，不能用 0 填充：0 填充会在边框造虚假强梯度，导致左边界 7 列视差系统性偏小
- PBO 异步回读本轮不做（用户裁定挂账）：主链 T1-T6 做完先回滤波专项

## 5. 风险

- R1 LDS 上限未知：Windows AMD OpenGL 驱动可能报 32768，若实测更小则 7×7 方案不成立，需降级到 5×5（24 bit，15.4KB）——必须先测再动手
- R2 反向 pass 的 Census 瓦片锚点写错会静默错位（索引仍在数组内不越界不报错），需要「反向 pass 全无效率 >90% 报警」护栏
- R3 亚像素质量回退：Census 粗匹配若 best_d 偏差 ≥1，SAD 精化窗救不回来，z 误差在 d=26 时 1px=8.9cm
- R4 低纹理区 Census 判别力不足：整块同色时 48 bit 全 0，Hamming 恒等 → 需靠 min_cost_margin 判歧义
- R5 RHI 整数纹理必须强制 GL_NEAREST：gl_resources.h:230-289 无条件设 GL_LINEAR，漏改会导致整数纹理被插值成垃圾
- R6 新瓶颈转移：回读+散斑 6-11ms 在 20ms 匹配后暴露，端到端可能落在 26-31ms 而非 25ms 以内
- R7 无自动化质量护栏：现有测试零消费 GPU 视差数值，质量回退只能靠真机 A/B 与人工看图
- R8 显存增加 14.7MB（两张 rg32ui 全图）
- R9 与滤波专项 C3/C9 冲突：两者都改 match 着色器，必须严格串行
- R10 GL 上下文与 rocore 的 3D 渲染共用同一 GPU，会互相抢算力，实测数据需在 rocore 未跑 3D 时采集才稳定

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · LDS 上限实测与降级判定

**路线：** 路线 1
**改动意图：** 设计报告最大的阻断项：Windows AMD OpenGL 驱动可能只报 32768，若更小则 25.3KB 的 7×7 方案不成立。必须先拿到真机实测值再决定 census_window 默认值。同时给 gl_device.h 的 get_device_info() 补 GL_MAX_COMPUTE_SHARED_MEMORY_SIZE 查询（当前完全没有），让运行时可自检。
**涉及范围：** 临时探针程序（不落仓库）+ include/rhi/opengl/gl_device.h + include/rhi/types.h 的 device_info 结构

**质量门：**

- [ ] 在真机 GL 设备上实测 GL_MAX_COMPUTE_SHARED_MEMORY_SIZE 并记录到日志
- [ ] 确认 7×7 方案（25888 B）是否可行，不可行则给出 5×5 降级路径的判定条件
- [ ] 测量结果写入证据日志，不改任何生产代码

### T2 · RHI 整数纹理格式三后端补齐

**路线：** 路线 1
**改动意图：** texture_format 是全局枚举，只补 GL 会让未来切后端时抛 rhi_error。约 35 行 / 9 文件。坑：gl_resources.h:230-289 无条件设 GL_LINEAR，整数纹理必须强制 GL_NEAREST；to_gl_format 对整数须返回 GL_RG_INTEGER、to_gl_type 返回 GL_UNSIGNED_INT。
**涉及范围：** include/rhi/types.h、include/rhi/opengl/gl_utils.h、include/rhi/vulkan/vk_utils.h、include/rhi/directx12/dx12_utils.h、include/rhi/opengl/gl_device.h、include/rhi/opengl/gl_resources.h、include/rhi/debug/texture_preview.h、include/rhi/directx12/dx12_texture_staging.h、src/rhi/web_rhi_bridge.cpp

**质量门：**

- [ ] 四张映射表（to_gl_format/to_gl_type/to_vk_format/to_dxgi_format）同时补齐
- [ ] supports_texture_format 白名单加入新格式
- [ ] 整数格式强制 GL_NEAREST（gl_resources.h）
- [ ] 既有 rhi 测试全过，无 rhi_error 回归

### T3 · Census 预计算着色器 + CPU 参考对拍测试

**路线：** 路线 1
**改动意图：** 新建 k_stereo_census_glsl（约 60 行）：layout(local_size_x=16, local_size_y=16)，读 r8 源图写 rg32ui。严格大于比较（b = pixel > center），边界 clamp 复制边缘（0 填充会在边框造虚假强梯度致左边界 7 列视差系统性偏小）。必须配 CPU 参考实现测试——现有测试零消费 GPU 视差数值，无护栏。
**涉及范围：** include/CV/gpu/shaders/stereo_depth_shader.h（新增段）+ 新建 tests/cv/test_cv_stereo_census.cpp + tests/cv/CMakeLists.txt

**质量门：**

- [ ] CPU 参考实现对拍 7×7 人工图案，48 位编码逐位一致
- [ ] 边界 clamp 语义有测试（不能用 0 填充）
- [ ] 严格大于比较语义有测试（相等取 0）
- [ ] **独立位序等价类测试**：断言从 GLSL 定义出发的位序结构性质（邻位差恒 1、行差恒 7、位号集合恰为 {0..47} 双射、随 raw_index 单调递增、bit31/bit32 分界位置），**不得以 CPU 参考实现为推导来源**；并须自证「两侧位序同时转置时该用例会失败」。补测理由见偏差台账 m00281 条（T3 质量轮实证：两侧同构，同时转置后 4 个纯 CPU 用例仍全绿）
- [ ] ctest -R test_cv_stereo_census exit 0

### T4 · match 着色器改造（Hamming 粗匹配 + SAD 精化）

**路线：** 路线 1
**改动意图：** 关键路径瓶颈，约 +250/-230 行。Pass A 滚动平滑保留（同时服务最优选取/Pass B 次优/亚像素三点拟合），只把 s_cur += abs(...) 换成 s_cur = float(hamming(lc, rc_at(d)))，float() 强转必须保留。唯一性判据从百分比改为绝对余量。共享内存布局 25.3KB（s_left_raw 1024B + s_right_raw 4096B + s_right_census 20768B + 左目 census 走寄存器）。
**涉及范围：** include/CV/gpu/shaders/stereo_depth_shader.h 的 match 段（Pass A/Pass B/唯一性/亚像素精化）

**质量门：**

- [ ] 正向与反向 pass 锚点公式一致，反向全无效率 <90% 护栏生效
- [ ] 亚像素段 :322-410 结构不动，仅换数据源
- [ ] 合成视差图已知答案用例 |d_out - d_true| < 0.5
- [ ] census_enabled=false 时逐字节回退

### T5 · CPU 侧接线（纹理/管线/调度/计时）

**路线：** 路线 1
**改动意图：** ensure_depth_textures 从 7 张扩到 9 张（+18 行）、ensure_gpu_pipeline 加第七步与 LDS 降级判定（+28）、stereo_depth_gpu 加两次 census dispatch（+45）、shutdown_gpu_pipeline 释放（+3）、计时区加字段（+6）。行号已漂移约 44 行，实际以工作树为准。
**涉及范围：** include/CV/camera/stereo_camera.h、src/CV/camera/stereo_camera.cpp

**质量门：**

- [ ] bindings 正反向正确（正向 {0,1,2,3,4}，反向 {1,0,3,2,4}）
- [ ] 纹理快路径从 7 张扩到 9 张，尺寸匹配时零 create_texture
- [ ] shutdown 全路径释放新资源
- [ ] [depth-timing] 增 census= 与 match= 两个字段

### T6 · 参数结构与灰度开关

**路线：** 路线 1
**改动意图：** stereo_depth_params 新增 census_enabled/census_window/refine_window/min_cost_margin。uniqueness_ratio 同名不同义是最大踩坑点：min_cost_margin = uniqueness_ratio / 10，必须在头文件注释、手册参数表、CLI --help 三处都写清楚。
**涉及范围：** include/CV/camera/stereo_camera.h、src/CV/camera/stereo_camera.cpp 的 set_depth_params、examples/Robot Control/stereo_camera_node.cpp 的 CLI

**质量门：**

- [ ] census_window 只接受 {5,7,9}，非法值打 MES::_war 并钳正
- [ ] refine_window > block_size 钳到 block_size
- [ ] uniqueness_ratio 语义变更在三处（头注释/手册参数表/CLI --help）均有说明
- [ ] 默认值使 census_enabled=true 时行为等于新算法、false 时等于现状

### T7 · 真机 A/B 标定与质量取证

**路线：** 路线 1
**改动意图：** 平面靶 + 纹理靶两个场景，min_cost_margin 扫 1/2/3/4，refine_window 扫 5/7。产出伪彩图供人眼判断（用 depth_to_colormap + depth_range_percentile）。注意 GL 与 rocore 3D 渲染共用 GPU，采集时须 rocore 未跑 3D。
**涉及范围：** examples/Robot Control/logs/run7_* 证据 + 对比图

**质量门：**

- [ ] min_cost_margin × refine_window 网格真机跑完，记录 valid 比例/耗时/z 误差
- [ ] 同场景滤波前后三联对比图（原图/视差伪彩/点云）
- [ ] 给出默认值建议并写入手册
- [ ] 端到端 [depth-timing] 合计 ≤25ms 连续 3 轮

### T8 · 文档同步与性能注记

**路线：** 路线 1
**改动意图：** 手册全篇无 Census/Hamming 记载，需新增。同时改掉 stereo_depth_shader.h:267 与 :426 两句「GPU 余量充足可接受」的误导注释（用户已裁定改），并在手册记「SAD 窗口未分离化，核显上约 1 fps」的性能注记。
**涉及范围：** docs/开发手册/cv/camera/stereo_camera.md、docs/开发手册/cv/gpu/shaders/stereo_depth_shader.md、docs/开发手册/cv/README.md、CHANGELOG.md、CONTEXT.md

**质量门：**

- [ ] stereo_camera.md 参数表/§3.3/§5.4/§7/§8 同步
- [ ] stereo_depth_shader.md 补 Census 段
- [ ] CHANGELOG 新增节
- [ ] §7 自查九项全过

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

- 2026-12-06 m00281 · **C8 放宽**：用户裁定「其实方案二是原话」（指「放宽：允许测试期临时改注册表，测完恢复」）。原文 C8 为「不改注册表 GPU 首选项」。据此把 C8 从「禁止改注册表」改为「允许测试期临时改、测后必须恢复并留证；产品代码侧仍禁 NvOptimusEnablement / AmdPowerXpressRequestHighPerformance」。约束条件（导出原值、逐键恢复、复读校验、临时条目只指向被测 exe）已写入 C8 落地检查。理由：用户要验证的是「算法改进的成果」，需要在同一算法版本下对比核显与独显，不叠加硬件红利。
- 2026-12-06 m00281 · **T3 门2 补测**：用户裁定「补，然后进 T4」。T3 追加一个不依赖 CPU 参考实现的位序等价类用例（右邻位号 = 左邻位号 + 2），以消除质量轮实证的「两侧同犯位序错仍全绿」盲区。
- 2026-12-06 m00281 · **RHI 对齐缺陷挂账**：用户裁定「挂账，T8 后单独立项」。`include/rhi/opengl/gl_resources.h:328-352` upload_data 缺 GL_UNPACK_ALIGNMENT、`:355-370` readback_pixels 缺 GL_PACK_ALIGNMENT，本专项内不修，T8 完成后新开任务，须配 r8 奇数宽往返测试并把 `src/CV/camera/stereo_camera.cpp:835-836` 纳入验收。
- 2026-12-06 m00281 · **非功能债务延后**：用户裁定「T4 之后统一还」。T1/T2 遗留的手册 §6.3 同步、test main 接 runner_config、types.h 4 行 `**`（L541/L543/L548/L624，属 T1 块）、方案 C6「四张」计数更正、`include/rhi/opengl/gl_device.h:389` 写死 65536 的注释，集中到 T8 一并清理。
- 2026-12-06 m00290 · **方案 C6 计数更正（按 T2 质量轮裁定）**：原文「四张映射表（to_gl_format/to_gl_type/to_vk_format/to_dxgi_format）」漏列 `to_gl_internal_format`（缺它纹理无法创建）。实质要求为 GL 三张 + VK 一张 + DXGI 一张共五处，实现轮补五处更严格，不构成偏离。C6 文本已在本轮更正。
- 2026-12-10 · **C11 核显基线硬约束**：用户裁定「取基线时需要使用临时环境变量设定适配器为核显，否则在独显的暴力计算下，改动基线不对」。查证：Windows/OpenGL 无环境变量选卡机制（include/rhi/opengl/gl_multi_gpu.h:165 `initialize_gl_with_gpu_selection` 与 :177-232 `gl_gpu_selector` 全是「OpenGL 不支持 GPU 选择」占位；src/CV、src/rhi 全仓零 GetEnvironmentVariable 选卡开关），经用户确认（ask_user_question id=igpu_method，选「临时改注册表 GpuPreference=1（推荐）」）改用注册表方案。新增 C11 约束：所有性能基线/真机 A/B/C4 端到端/滤波速度红线必须在核显 GpuPreference=1 下取，严格遵守 C8 的导出原值→只改被测 exe→测后逐键恢复→复读校验协议；rocore.exe 的 GpuPreference=2 是用户有意设置不得改。理由：用户要验证的是算法改进成果，不能叠加独显硬件红利。
- 2026-12-10 · **C11 重大更正：环境变量/注册表路线全部证伪，性能验收推迟到明天**。专职子代理 igpu-shim-verify 实测 14 种组合（SHIM_MCCOMPAT 八个取值、SHIM_MCCOMPAT_ENABLE、NvOptimusEnablement 导出与否、AmdPowerXpressRequestHighPerformance、DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1、GLOBAL_GFX_OPTIMUS）全部无效，GL_RENDERER 恒为 NVIDIA GeForce RTX 5060 Laptop GPU、LDS 恒 49152。硬证据：进程内加载的 GL ICD 恒为 nvoglv64.dll，AMD 的 atio6axx.dll 虽在磁盘上（64MB，GL 4.6 能力完整）永不被加载；Win32_VideoController 显示 AMD 610M Availability=8（无显示输出）、无 DISPLAY 子设备，NVIDIA 独占唯一面板 DISPLAY\SKG1501。根因是**显示器物理挂在 NVIDIA 上**，WGL 上下文跟随窗口像素格式所属适配器，与任何环境变量无关；WGL_AMD_gpu_association 未暴露，连 AMD 专用建上下文 API 都不可用。同时**作废旧认知**「不导出 NvOptimusEnablement 即落核显」——run7_t1_lds_probe.log:101 的 AMD/LDS=65536 是当时显示器接在 AMD 上所致，该日志不得再作证据。用户二次裁定原话：「明天切吧，现在写eco也白带，今天是物理限制，这个总线只有独显。明天跑性能验收，今天先功能」。据此 C11 改为两段式：今天只做功能验收不取性能基线，明天由用户改显示拓扑并重启后做性能验收，取前必须跑探针贴 GL_RENDERER + LDS + ICD 三行自检。证据：%TEMP%\igpu_shim_verify\shim_verify.log（327 行）、EVIDENCE_PROTOCOL.txt（96 行）。
- [2026-12-13T10:10:33.469Z] 用户已授权收尾（ask_user_question finalize「授权收尾（推荐）」+ commit_scope「整文件提交（推荐）」）。finalize 已执行完毕，流程最后一步是按 SKILL.md §四「提交 git（只暂存基线之外的本次路径，message 概述全部变更）」执行 git add+commit。这一步是纯 git 暂存/提交操作（不改任何文件内容），必须在父会话直接执行：它是收尾终局动作，子代理不掌握谱系归属判定（哪些文件是本次任务路径 vs 用户并行脏改），拆给子代理反而增加误提交风险；且用户已对提交范围逐项裁决。预算重置后执行一次 git add -- <12 路径> + git commit，不触碰其余 570+ 并行脏改路径。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-387df643e8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-387df643e8（本次 7 个文件，载体共 7 个）
- [s-bcdc0356df] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-387df643e8（本次 6 个文件，载体共 13 个）
- [s-bcdc0356df] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-387df643e8（本次 7 个文件，载体共 14 个）
- [s-6958ffe04b] T-C1-实现轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C1-calib-data-struct-实现轮.md
- [s-6958ffe04b] T-C1-质量轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C1-calib-data-struct-质量轮.md（通过）
- [s-6958ffe04b] T-C2-实现轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C2-rectify-remap-integrate-实现轮.md
- [s-6958ffe04b] T-C2-质量轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C2-rectify-remap-integrate-质量轮.md（新文件质量轮翻案后通过）
- [s-6958ffe04b] T-C2-修复轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C2-rectify-remap-integrate-修复轮.md
- [s-6958ffe04b] T-C2-修复审查轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C2-rectify-remap-integrate-修复审查轮.md
- [s-6958ffe04b] T-C2-新文件质量轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C2-rectify-remap-final-qa-质量轮.md
- [s-6958ffe04b] T-C3-实现轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C3-manual-sync-实现轮.md
- [s-6958ffe04b] T-C3-质量轮 → %TEMP%\dsh-checkpoints\s-6958ffe04b\T-C3-manual-sync-质量轮.md（通过）

---
- [s-6958ffe04b] T-P0 质量轮结论：通过
- [s-6958ffe04b] T-P1-gpu-dispatch-gl-error-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-6958ffe04b\T-P1-gpu-dispatch-gl-error-实现轮.md
- [s-6958ffe04b] T-P1 质量轮结论：通过
- [s-6958ffe04b] T-P2 质量轮结论：通过
- [s-6958ffe04b] T-P3 质量轮结论：通过
- [s-6958ffe04b] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-387df643e8（本次 20 个文件，载体共 34 个）

## 9. 标定最高优先级专项（接续会话 s-6958ffe04b 定稿）

> 用户 2026-12-10 实测裁定原话（权威，逐字保留）：「标定升为最高优先级，暂停调参」。判据原话：「用 ORB/SIFT 做左右图特征匹配，统计匹配点的 |y_L - y_R| 分布。理想情况中位数 < 0.5 px，如果中位数 > 1 px，先修标定，别的都白调。」
> 实测四法交叉验证：dy 中位数 +6.967 px（SIFT n=2025，是 0.5px 判据的 14 倍），|dy|<0.5/<1.0/<2.0 占比均 0.00%；ORB 25 帧 +7.00~7.20、相位相关 −7.65、行投影互相关 −7（相关 0.9981）；dx 中位数 +27.462 px（水平正确）。dy 分解 c=+9.3px 主导 + fy 失配 −0.57% + roll<0.25px。根因：全仓 stereoRectify/initUndistortRectifyMap/undistort/remap 零命中，原始灰度直接喂 SGBM；现有 fx=fy=1000,cx/cy=640/360 是规格推算（代码注释自述），仅 baseline=0.06 卡尺实测。
> 单应校正实验只能把 dy 压到 −0.008~−0.210px，但 |dy|<0.5 占比仅 43~64%（非刚性畸变救不回）→ 必须真标定。
> 本节是 §3.1「先修标定，再继续调参」的本轮的落地条目；Census 聚合窗/speckle/margin 等调参继续暂停。

### 9.1 用户裁定（本轮范围，ask_user_question 原话选项，权威）

- 2026-12-13 scope 裁定：「仅数据结构+校正集成」——本轮只扩展 stereo_calibration 数据结构并在库内接好 rectify/remap 通路；采集/标定工具下一轮写；真机 dy<0.5 挂账。
- 2026-12-13 physical 裁定：「工具优先，采集挂账」→ 经二次澄清 tool_scope 裁定「本轮不写工具（推荐）」：本轮不写采集/标定工具，dy<0.5 真机验证挂账待现场采集。
- 2026-12-13 compat 裁定：「保持公式不变（推荐）」——Z=fx*B/d 公式与 disparity_to_meters 不动；真外参下若需要 Q 重投影另立专项。

### 9.2 调研结论（本轮三只读子代理，均已 git status 复核零改动）

- stereo_calibration 是 StereoCamera 类内嵌套 struct（stereo_camera.h:105-113），无独立头文件；只有 intrinsics + baseline_m，无畸变系数、无 R/T/D/Q。CameraIntrinsics（camera_base.h:50-62）只有 fx/fy/cx/cy/width/height。
- 全仓 calibrateCamera/stereoCalibrate/findChessboardCorners/cornerSubPix/stereoRectify/initUndistortRectifyMap/undistort/warpPerspective 零命中；src/CV/camera/stereo_camera.cpp:21 已 include <opencv2/calib3d.hpp>，cv::stereoRectify/remap 声明现成可用，无需新增依赖（C3）。
- CPU 与 GPU 匹配共用 depth_compute_once() 灰度转换后的左右灰度图（stereo_camera.cpp:754-756），唯一最佳 remap 插入点是 :756 与匹配分叉 :765 之间；map 必须缓存（标定变更时重算），不能每帧 initUndistortRectifyMap。
- 唯一 cv::remap 用例在 frame_interpolation.cpp:86（光流 warp，语义不同，不可复用）；%TEMP%\epipolar_check\ 已从磁盘消失，旧 dy 探针证据不可恢复；仓库无任何棋盘格图片。
- tests/cv/test_cv_stereo_camera.cpp 在 tests/cv/ 下（用户明令不得改动），本轮零触碰。

### 9.3 任务分解（路线 1：串行，A 段整体跑完；本专项独立于 T1-T8）

| 任务 | 改动意图 | 涉及范围 | 质量门 |
|---|---|---|---|
| T-C1 标定数据结构扩展 | stereo_calibration 增畸变系数（k1/k2/p1/p2/k3）、左右外参 R/T、rectify 映射与 Q；默认值保持「无畸变 + R=I + T=(B,0,0)」使旧行为逐像素不变；valid() 语义兼容默认 | include/CV/camera/stereo_camera.h、include/CV/camera/camera_base.h（仅当畸变并入内参时）、tests/cv/test_cv_realsense_camera.cpp（边界用例） | 默认标定下 valid()/disparity_to_meters 既有 6 条断言全过；新增字段的默认值与退化语义有测试钉住；C1 零改动 camera_base.h 的 disparity_to_meters 函数体 |
| T-C2 库内 rectify/remap 集成 | 扩展 set_calibration：标定变化时重算 stereoRectify + initUndistortRectifyMap 并缓存 map_x/map_y；depth_compute_once 灰度后单点 cv::remap 同时喂 CPU/GPU；校正后尺寸与 ROI 同步；无畸变默认退化为恒等 map | src/CV/camera/stereo_camera.cpp（:583-602 set_calibration、:722-774 depth_compute_once）、include/CV/camera/stereo_camera.h（map 缓存成员与私有入口声明） | 默认标定（无畸变 R=I）下 remap 输出与未校正逐像素一致（合成恒等图测试容差 0）；含畸变/外参的合成图用例验证极线对齐（已知棋盘格角点映射 |y_L-y_R|<0.5px）；CPU/GPU 共用同一对校正图有测试/代码证据；写缓存前米制换算仍走 disparity_to_meters 不重复 |
| T-C3 手册同步 | 按 STANDARDS §6.3 同步 stereo_camera.md（§3.4 结构、§5.3 数据流、Q17/Q18）、stereo_depth_shader.md:27（「已校正」表述据实记录为「可通过 rectify 通路」）、CHANGELOG/CONTEXT | docs/开发手册/cv/camera/stereo_camera.md、docs/开发手册/cv/gpu/shaders/stereo_depth_shader.md、CHANGELOG.md、CONTEXT.md | §7 自查九项全过；手册无「已校正」虚假陈述；与代码同轮同步 |

### 9.4 硬约束（本专项补充，与 §1 不冲突处叠加）

- C-C1 默认退化：无畸变 + R=I + T=(B,0,0) 时 rectify map 退化为恒等，CPU/GPU 输出与现状逐像素一致（容差 0）——现有 12 项 CV ctest 与 engine 31 点断言不得破坏。
- C-C2 换算口径不动：disparity_to_meters 函数体、valid() 语义、DepthUnit 枚举零改动（C1）；旋转外参下的 Q 重投影换算明确不做，另立专项。
- C-C3 单点 remap：只在 depth_compute_once 灰度后做一次，CPU/GPU 共用；禁止在 stereo_depth_cpu/gpu 内各自 remap。
- C-C4 缓存 map：initUndistortRectifyMap 只在 set_calibration（或首次有效标定）时重算，禁止每帧调用；map 尺寸随标定内参尺寸同步。
- C-C5 不碰受保护文件：tests/cv/test_cv_stereo_camera.cpp 与 examples/Robot Control/logs 零写入；证据写 %TEMP%\dsh-checkpoints\s-6958ffe04b\evidence\ 或本会话正式目录。
- C-C6 本轮不做采集/标定工具、不做真机 dy 验证（用户 tool_scope 裁定），dy<0.5px 挂账待现场采集。

### 9.5 非目标（本轮）

- 不写棋盘格采集/标定工具（下一轮）。
- 不做真机 dy<0.5px 达标验证（挂账，待现场采集）。
- 不改 Census 聚合窗/speckle/margin 等任何调参（继续暂停）。
- 不改 disparity_to_meters 公式、不引入 Q 重投影换算。
- 不碰 tests/cv/test_cv_stereo_camera.cpp，不改 examples/Robot Control/logs。

### 9.6 基线

- 接续时 HEAD 50610ad9bae077e8f12c483d709c1f9406175a2c（移交提示词记 729ef158，HEAD 已前移；工作区为用户并行脏改，严禁回滚/checkout/restore/reset），582 条脏路径，git status hash d49d9b82a1f4ce75f579070412c0b2e34e9228a6edf3b2c1ff8270066441c7ad。

---

## 10. 核显性能基线与效果取证专项（接续会话 s-6958ffe04b 定稿）

> 用户 2026-12-13 追加需求原话：「性能呢？当前gl挂载在核显上，性能与效果现在还是挂账。」据此新建本专项，把 C4/C11 挂账的性能与效果验收落地。Census 参数调参仍暂停（标定 dy 未达标），本专项只取基线/取证，不调参。

### 10.1 用户裁定（ask_user_question 原话选项，权威）

- 2026-12-13 gpu_conflict 裁定：「已切核显，先跑三行自检实证（推荐）」——第一动作写一次性探针贴 GL_RENDERER+LDS+ICD 三行；若仍落 5060 则停下上报，绝不拿独显数字当基线。
- 2026-12-13 scope_perf 裁定：「完整工具链+基线（推荐）」——P0 三行自检（含 ICD 检测）→ P1 Release 构建与 300 帧采集 → P2 贴 GPU/LDS 标注的 [depth-timing] 基线（含 census/match）→ P3 效果取证（ORB dy 基线、valid 比例、伪彩图）；真机 dy<0.5 仍挂账（无真标定）。
- 2026-12-13 match_field 裁定：「改为 match=（推荐）」——把「匹配=」改为「match=」，同步手册 stereo_camera.md:735/1005；纯日志字段改名，不动算法。
- 2026-12-13 崩溃归因裁定（用户原话，权威）：「额，gl退出时会崩溃，但这是库的历史包袱了，出现在程序退出阶段gl资源销毁处，与这个问题应该无关，不要错误归因。」据此：程序退出阶段 GL 资源销毁处的崩溃属库历史包袱，不纳入 dispatch GL error（0x1280/0x0500）的根因分析、不作为性能采集的阻塞项、不为其单独改代码；本专项只处理 dispatch 失败（它导致回退 CPU SGBM、拿不到 GPU 性能基线）。此前把 exit -1073740791 当作「新回归/性能阻塞」的归因作废。
- 2026-12-13 Census abort 动态回退裁定（用户原话，权威）：「新开吧，暂时不管了，太多细节需要考虑。」即「子进程探针动态捕获 abort→动态回退」方案本会话不实现，新开会话另议；当前保留按 device_name 预检永久降级 SAD 的既有实现（注释见 stereo_camera.cpp:1594-1609）。本专项不因此改动。

### 10.2 调研结论（三只读子代理，git status 复核零改动，hash 21d89290）

- **[depth-timing] 现状**：src/CV/camera/stereo_camera.cpp:829/893/906/929 四点打点，每 30 帧一条，用 duration<double,milli>（:937-942），累加器无锁（:944-951），日志 :956「帧={} census={:.2f}ms 匹配={:.2f}ms 滤波={:.2f}ms 合计={:.2f}ms」。census= 已落地（值由 stereo_depth_gpu:1107 回填），match= 未落地（仍是中文「匹配=」，手册 :735/:1005 同）。滤波段当前实为米制换算全图遍历（:927-928），非真滤波。
- **采集入口**：examples/Robot Control/stereo_camera_node.cpp 目标 stereo_camera_node（CMakeLists.txt:427），Release 输出 build/bin/Release/Robot Control/package/stereo_camera_node/。CLI 有 --device/--fps/--stride/--duration(秒)/--quiet 等（:79-163），**无帧数控制**；--ready-ms failfast 在 launcher main.cpp（:606-608/723-725/842-843），非节点自身。
- **历史基线**：run4_t1_05_probe_150s.log 五条 [depth-timing]（匹配中位 920.57/P95 1103.41、合计中位 921.79，:180/300/401/509/606），run4_t1_07_baseline_stats.log 统计（:37-56，采集 27.1fps、深度约 1.0fps）；**均为 2026-12-06 旧代码 Release**。历史数字有 GPU 名（靠上下文行）、无 LDS 同处标注、无 ICD；且仅 150 帧未达 ≥300 帧门槛。
- **三行自检能力**：GL_RENDERER 有（gl_device.h:371 / glew_init.h:77），LDS 有（gl_device.h:391，test_gl_device_lds.cpp:45 裸查真值），但**ICD（进程实际加载的 opengl32/nvoglv64/atio6axx）全仓零检测代码**，且无任何「一次打三行」的现成入口。
- **落点冲突**：用户称已切核显；但 run7_q1_01_t1_lds_verdict.log 实测落 5060/LDS=49152、run7_env 显示接屏者为 5060、AMD 610M 曾 Availability=8。唯一 AMD 610M/LDS=65536 是 12-06 旧证据（已作废，不得再用）。**必须用探针实证，不凭假设取数**。
- **效果能力**：ORB 封装现成（include/CV/algo/orb.h:87-102，orb_match_good=KNN+Lowe，无 SIFT）；depth_to_colormap/depth_range_percentile 现成（depth_colormap.h:162/323，header-only）；node 有 valid_px 统计（:586-589，日志 valid 字段 :632-634）。现成能力足以做 ORB dy 基线 + valid 比例 + 伪彩图；但 dy<0.5 达标被「无真标定输入 + rectify 默认恒等 + 无校正图出口」三项堵死。get_left/right_image 返回未校正原图，rectify 只在深度内部灰度生效。

### 10.3 任务分解（路线 1 严格串行；P0 是硬门，不过则全任务阻塞）

| 任务 | 改动意图 | 涉及范围 | 质量门 |
|---|---|---|---|
| **P0 三行自检（硬门）** | 在 %TEMP% 写一次性最小探针（不改工作区），建 GL 上下文贴 GL_RENDERER + LDS + ICD 三行；ICD 用进程模块枚举（EnumProcessModules/GetModuleFileNameEx）取实际加载的 opengl32/nvoglv64/atio6axx。**若 GL_RENDERER 非 AMD Radeon 610M → 停下上报，全任务阻塞，不取任何性能数字** | %TEMP% 下探针源码 + 证据日志（禁写工作区） | 三行自检日志存在且 GL_RENDERER=AMD Radeon(TM) 610M；LDS 为实测值并标注；ICD 行为实际加载 dll；若落 5060 则 gate=FAIL 并停止 |
| **P1 工具链与采集** | 若 P0 通过：落地可复现的三行自检工具（ICD 检测为新增能力）+ Release 构建 stereo_camera_node + 采集脚本（≥300 帧 / --duration 足够长） | 工具实现位置待 P0 后定（优先 %TEMP% 一次性，需常驻则 examples/Robot Control/tools/ 参照 camera_fps_probe.cpp）；不改产品算法代码 | Release 目标构建成功；三行自检可一次产出；采集脚本产出 ≥300 帧 [depth-timing] 日志，证据只写 %TEMP% |
| **P2 性能基线** | Release 真机采集 ≥300 帧，统计 [depth-timing] 的 census/match/合计中位与 P95，贴 GPU 名 + LDS + ICD；对照目标（GPU 单帧≤14ms、合计≤25ms、深度流≥25fps）给结论 | 证据日志（%TEMP%） | 每个性能数字均标 GPU 名与 LDS（禁裸报）；三行自检与基线同日志；连续 3 轮合计读数；未达标如实记录不粉饰 |
| **P3 字段名与效果取证** | 把「匹配=」改为「match=」并同步 stereo_camera.md:735/1005；用现成 ORB + depth_to_colormap + valid_px 做效果取证（ORB dy 基线、valid 比例、伪彩图） | src/CV/camera/stereo_camera.cpp:956、docs/开发手册/cv/camera/stereo_camera.md:735/1005、%TEMP% 取证工具与日志 | match= 字段落地且手册同步；ORB dy 基线数字（原始图口径，非达标宣称）；valid 比例 + 伪彩图产出；ctest 回归绿 |

### 10.4 硬约束（叠加 §1，不冲突处从严）

- C-P1 先自检后取数：P0 三行自检未过（非 AMD 610M）前，禁止取任何性能数字、禁止宣称基线。
- C-P2 三行齐全：GL_RENDERER + LDS + ICD 必须同时出现；GL_RENDERER 须为 AMD Radeon(TM) 610M；ICD 为实际加载 dll。
- C-P3 标注口径：任何性能数字标 GPU 名与 LDS，禁裸报；49152（5060）与 65536（610M）不可混比；12-06 旧 AMD 证据作废不得作基线。
- C-P4 落点由用户切：用户已改显示拓扑/Eco 并重启；禁止重试 14 种环境变量/导出切卡（已证伪）；rocore.exe GpuPreference=2 不得改。
- C-P5 Release 基线：本专项所有性能数字必须 Release 构建取；Debug 数字无性能意义。
- C-P6 ≥300 帧：中位/P95 样本量 ≥300 帧（历史 150 帧不达标）；节点无帧数 CLI，用 --duration 足够长保证。
- C-P7 证据隔离：所有日志/截图/探针产物写 %TEMP%，严禁写 examples/Robot Control/logs 或工作区任何路径；不改 tests/cv/test_cv_stereo_camera.cpp。
- C-P8 不调参：Census 聚合窗/speckle/margin 继续暂停（标定 dy 未达标）；本专项只取基线与取证。
- C-P9 不改标定值：内参与基线保持现状（C5）；真机 dy<0.5 仍挂账，不用当前数据宣称达标。

### 10.5 非目标（本轮）

- 真机 dy<0.5px 达标验证（无真标定输入，挂账）。
- 棋盘格采集/标定工具（下一轮）。
- 改 Census 任何参数（调参继续暂停）。
- 改 disparity_to_meters / 标定值 / 对焦专项文件。
- 拿 5060 或历史旧代码的数字充当核显基线。

### 10.6 基线

- HEAD 50610ad9bae077e8f12c483d709c1f9406175a2c，587 条脏路径，git status hash 21d892902984478417f0dd84b9f337a2701ea437c70d7a3ab2585de77539236a（T-C1/T-C2/T-C3 已落盘，用户并行脏改不回滚）。


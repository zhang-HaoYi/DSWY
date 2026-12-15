# 2026-12-06-cv-stereo-depth-edge-preserving-filter

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-06T08:20:42.240Z
> 会话：s-387df643e8（session-fc8e9070-e6fd-4af0-ae1f-04acf84312b5）
> 路线裁定：严格串行 T1→T2→T3→T4（路线 1）。四个任务共用 src/CV/camera/stereo_camera.cpp 与 include/CV/camera/stereo_camera.h，且 T1 的基线数据是 T3 参数裁定与 C4 预算判定的前置，不可并行、不可跳序。T1 未产出基线前不得对任何滤波参数作性能承诺。

---

## 0. 目标与范围

为 StereoCamera 深度链路补上库内后处理：在视差域（米制化之前）、CPU 侧、GPU/CPU 共用一份实现，加入以导向滤波为主力的边缘保持滤波（bilateralFilter 作可选模式）、条件中值去尖（默认关）、带平坦度门槛的小孔填充，并把 speckle_range 从 32 收到 2（当前 maxDiff=512 定点导致 filterSpeckles 实际失效），同时把 CPU 路径的无效哨兵 -1.0 统一到 GPU/文档口径 -1000.0。硬红线是相对改动前单帧深度耗时的速度衰退 ≤20%，T1 必须先补打点与基线测量，参数由实测确定而非提前写死。验收用 valid 像素比例、孤立噪点数、边缘梯度保持率三项同场景 A/B，并产出人眼可判的三联伪彩对比图。本轮同时挂账 uv 自动发现缺陷，不修。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 不改 disparity_to_meters 公式与 stereo_calibration::valid() 语义** |  | tests/cv/test_cv_realsense_camera.cpp:98-137 六条公式断言 + 五条边界断言保持绿；git diff 中这两个函数零改动 |
| **C2 mode_==off 时字节级直通，输出与改动前逐字节相同（哨兵归一作为独立修复除外，且必须在 CHANGELOG 与手册显式记录）** |  | 新用例 off_is_bytewise_passthrough：cv::norm(src, original, NORM_INF) == 0 |
| **C3 滤波只在 CPU 侧、视差域、米制化之前执行，GPU 与 CPU 两条匹配路径共用同一份实现；不新增 compute shader、不新增 readback** |  | stereo_depth_shader.h 零改动；src/CV/camera/stereo_camera.cpp 中 stereo_depth_gpu 无新增 readback 调用；滤波调用点位于 :701 分支开头且在 :712-717 米制换算之前 |
| **C4 速度衰退 ≤20%，以改动前单帧深度耗时为基线** |  | [depth-timing] 日志给出 off 基线与新默认的同口径中位/P95；真机 A/B 两轮各 ≥300 帧；增幅 = (新中位 - off 中位)/off 中位 ≤ 0.20 |
| **C5 不动标定值（内参/基线），只新增「内参尺寸≠单目实际分辨率」告警** |  | m_calibration 默认值零改动；stereo_camera.cpp 在 m_mono_size 与 intrinsics 宽高不一致时打 MES::_war；真机日志可见该告警行或确认不触发 |
| **C6 填孔只填面积 ≤ fill_max_area_ 的小孔，且必须过平坦度门槛（局部视差标准差 ≤ 阈值），边缘处不填** |  | 用例 hole_fill_respects_area_limit（3×3 填、8×8 不填）+ hole_fill_blocked_by_edge（骑边缘不填）；fill_max_area_=0 时两孔都不填 |
| **C7 不引入新依赖，不使用 ximgproc / DisparityWLSFilter（vcpkg 无 contrib）** |  | vcpkg.json 零改动；CMakeLists 中 find_package(OpenCV) 不新增 COMPONENTS；grep 全仓 ximgproc 仅出现在注释说明不可用 |
| **C8 用户并行 R12 未提交改动遍布 include/CV、src/CV、tests/cv、docs/开发手册/cv：本轮允许改这些文件，但必须逐 hunk 只加不改，绝不回滚或覆盖用户既有未提交内容；提交按路径白名单只暂存本方案改动** |  | 开工前把 git diff（CV 四目录）全量落盘为基线；收尾时逐 hunk 比对，用户既有 hunk 零改动；git status 中本方案改动可逐路径归因 |
| **C9 不改 EMA 参数（k_ema_alpha=0.6、k_ema_max_jump=4.0），不改 GPU 着色器四段** |  | stereo_depth_shader.h 与 EMA 相关常量零改动 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 深度单帧耗时可见性 | 零打点（depth_compute_once/stereo_depth_cpu/stereo_depth_gpu 内部无计时，elapsed_ms 只用于 init 且仅到整毫秒） | [depth-timing] 每 30 帧一条，含匹配/滤波/合计，duration<double,milli>；off 模式基线中位/P95 落盘 |
| valid 像素比例 | 真机 13.8%（q02，stride=8 的 160×90 统计）/ 21.6%（q06） | 同场景 A/B 上升，且日志区分「匹配贡献」与「填孔贡献」两个数，防止全填满刷分 |
| 孤立噪点数（有效掩码 8 连通域中面积 ≤4 像素的个数） | 未测 | 同场景 A/B 下降 |
| 边缘梯度保持率（引导图强边缘处 |∇d| 滤波后/滤波前） | 未测 | ≥ 0.70 |
| 速度衰退 | 无基线，不可测 | ≤ 20%（相对 off 中位耗时） |
| speckle_range | 32（两条路径 ×DISP_SCALE=16 → maxDiff=512 定点 = 32 视差像素，任意两像素几乎必连通，filterSpeckles 实际不删任何东西） | 2（maxDiff=2 视差像素），备选 3-4 由 A/B 定 |
| CPU 路径无效哨兵 | -1.0（StereoSGBM 的 minDisparity-1），与 GPU 的 -1000.0 及手册 §3.3 判据 >-999 不一致 | -1000.0，与 GPU/文档统一 |
| 滤波实现 | 无（全库仅 filterSpeckles，无任何空间域边缘保持滤波） | DisparityFilter 独立类：guided（默认）/ bilateral（可选）/ off（直通） |

## 3. 明确不做

- 不做相机标定流程，不标定内参/基线，深度绝对精度不作质量门（沿用 3 期方案 R3 口径）
- 不引入 ximgproc / DisparityWLSFilter：vcpkg 无 contrib、无二进制缓存，开 contrib 需全量重编 OpenCV 并重链接全部消费方
- 不改 GPU 着色器（正向 SAD / 反向 SAD / combine / EMA 四段），不新增第 5 个 compute shader，不新增纹理与 dispatcher
- 不改 disparity_to_meters 公式与 stereo_calibration::valid() 语义
- 不改 EMA 的 k_ema_alpha / k_ema_max_jump
- 不做畸变校正
- 不修 uv 自动发现与 rocore 找不到 uv 的问题（本轮挂账，另行处理）
- 不改 3 期已收尾的 --run / --cmd / --help 语义
- 不为 StereoCamera 新增公开的「喂一对图像」接口（离线 bench 走 DisparityFilter 纯函数）

## 4. 关键决策

- 主力滤波算子用导向滤波（boxFilter 实现，引导图=左目灰度归一化到 [0,1]），cv::bilateralFilter 作为可选模式（同属双边家族但 O(r²)，慢 3-10 倍）——用户 m00234 裁定
- 20% 速度预算与全分辨率边缘保持冲突时，优先保 20% 硬预算，允许 subsample=2/4 降分辨率或降 radius——用户 m00234 裁定
- 滤波落点选 src/CV/camera/stereo_camera.cpp:701 分支开头（视差域、米制化前、不持 m_depth_mutex、left_gray 仍存活），而非两条匹配函数内部或米制化之后
- 哨兵统一走「CPU 对齐 GPU」（-1.0 → -1000.0），不动 GPU 着色器：反向做法要让 -1×16=-16 与合法负视差定点值撞车，且会动摇 EMA 历史槽的无效标记语义
- 哨兵归一抽成 normalize_disparity_sentinel(cv::Mat&, int min_disparity) 纯函数，便于无设备单测
- 填孔只填 ≤N 小孔且必须过平坦度门槛，一个判据同时满足「平坦区填回被删毛刺」与「边缘保留空洞」——用户 m00158 裁定
- 滤波参数并入 stereo_depth_params 而非独立 setter：depth_compute_once 每帧在 m_depth_params_mutex 内取一次快照，独立锁会造成单帧内匹配参数与滤波参数撕裂，A/B 读数不可信
- 新建 DisparityFilter 独立类（复用 ~37MB 跨帧缓冲 + 可离线 bench/单测），而非写成 StereoCamera 私有函数
- 滤波走 .h 声明 + .cpp 实现，不用 header-only（depth_colormap.h 是历史例外，新文件按 STANDARDS §0 全套合规）
- 验收用 valid 像素比例 + 孤立噪点数 + 边缘梯度保持率三项同场景 A/B——用户 m00151 裁定
- 不动标定，只加内参尺寸≠单目分辨率告警——用户 m00151 裁定
- 条件中值去尖默认关闭：speckle_range 修复后毛刺可能已消失，medianBlur 对 CV_32F 无 SIMD 是最贵一步，由 T3 实测决定是否开启

## 5. 风险

- 20% 预算可能根本装不下全分辨率导向滤波：现状零打点、基线未知；q02 fps 11.8 与 q06 fps 31.4 差 2.7 倍成因未定。缓解：T1 先测基线并多轮采样排除偶发，T3 按降档顺序（关 despike → subsample 2→4 → 填孔降频 → radius 8→4）执行
- subsample=2 时 a/b 在低分辨率网格上算，上采样后边缘软 2px；虽 q=a·I+b 用全分辨率引导图钉住边缘位置，a 的过渡带仍会让边缘半透明。缓解：指标3 ≥0.7 量化把关，s=1 作对照
- 无效像素 -1000 若不做加权归一化会污染 boxFilter 均值并扩散到有效区边界。缓解：全程 /box(W) 归一化 + 用例 invalid_not_spread 硬钉
- 填孔会重新填上 filterSpeckles 刚删掉的孤立点，等于白删。缓解：平坦度门槛 + 用例 hole_fill_blocked_by_edge
- EMA 时域平滑（α=0.6）叠加导向空域平滑可能致细结构进一步消失，而「细结构丢失」正是用户报告的既有症状。缓解：A/B 把 EMA α 作对照维度；若过糊，后续把 k_ema_alpha 提为可配参数（需改着色器 push constant，本轮不做）
- 真机 valid 仅 13.8%，无效 86% 时填孔会被「无效比例 >60% 跳过」保护整个关掉——最需要填孔的场景恰恰填不了。需先确认 13.8% 是 stride=8 降采样统计还是全分辨率
- speckle_range 32→2 是 16 倍收紧，可能把小物体（远处的人、细杆）当散斑删掉。缓解：A/B 实测有效像素保留率，备选 3-4
- connectedComponentsWithStats 在 86% 无效的图上连通域数量爆炸，可能远超 2.5ms 估值；60% 比例阈值是猜的，需实测
- 每帧 ~37MB 临时缓冲常驻内存：用 DisparityFilter 复用工作区解决分配开销，但常驻内存需评估（StereoCamera 通常单实例，可接受）
- medianBlur 对 CV_32F 走通用排序网络无 SIMD，可能 >3ms。缓解：实测超标则关 despike 或改手写 3×3 中值（9 次 min/max）
- 用户并行 R12 未提交改动遍布 include/CV、src/CV、tests/cv、docs/开发手册/cv，且用户会持续并行写入：必须开工前落盘 diff 基线、逐 hunk 只加不改、提交按路径白名单
- examples/Robot Control 的 valid 基线、drop_rate 基线、README 记录数字都会因滤波与填孔而变化，需明确区分「匹配变好」与「填孔补上」
- image 话题在默认 image-rate 5Hz 下节点侧永远 reassembled=0（2022 片 × 500ms 库侧超时），后续任何 image RX 计数验收不加降速都会看到 0，易误判为实现缺陷

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · 深度单帧打点 + 无效哨兵统一 + 基线采集

**路线：** 路线 1
**改动意图：** 目的：让 C4 的 20% 预算从「不可验证」变成「可验证」。depth_compute_once / stereo_depth_cpu / stereo_depth_gpu 内部当前零计时，elapsed_ms 只用于 init 且仅到整毫秒，真机日志里深度单帧耗时完全不可见，采集 fps 也不能反推（深度线程与采集解耦，m_depth_has_work 布尔合并）。做法：在 depth_compute_once 用 steady_clock 打四个点（帧开始 / 匹配前 / 匹配后 / 滤波后），累积到成员变量，每 30 帧打一条 MES::_inf，用 duration<double,milli> 避免整毫秒截断。同时新建 include/CV/camera/stereo_depth_filter.h 放 kDisparityInvalid=-1000.0f 与 normalize_disparity_sentinel(cv::Mat&, int)，在 stereo_depth_cpu 的 convertTo 之后调用，把 SGBM 的 minDisparity-1 统一成 -1000.0f（这是独立的行为修复，须在 CHANGELOG 与手册显式记录，不能混在滤波名下）。最后用真机采集 off 模式基线（≥300 帧），落盘 run4_t1_*。
**涉及范围：** src/CV/camera/stereo_camera.cpp（打点 + 哨兵归一调用）、include/CV/camera/stereo_depth_filter.h（新建）、tests/cv/test_cv_stereo_depth.cpp（新建）、tests/cv/CMakeLists.txt、docs/开发手册/cv/camera/stereo_camera.md（§3.3 哨兵口径）

**质量门：**

- [ ] cmake --build build --config Debug --target mylib_CV test_cv_stereo_depth 与 --config Release 同目标均 exit 0
- [ ] 新用例 sentinel_unified：kDisparityInvalid == -1000.0f，且 normalize_disparity_sentinel 把 min_disparity-1 及以下全部写成 -1000.0f、不误伤合法负视差
- [ ] 新用例 off_is_bytewise_passthrough：mode_==off 时 cv::norm(src, original, NORM_INF) == 0
- [ ] 真机日志出现 [depth-timing] 行，含匹配/滤波/合计毫秒与帧号，每 30 帧一条
- [ ] 真机 off 模式采集 ≥300 帧，给出深度单帧耗时中位与 P95，落盘 examples/Robot Control/logs/run4_t1_*
- [ ] CPU 路径（prefer_gpu=false 或 GPU 失败回退）输出的无效像素为 -1000.0f，不再出现 -1.0

### T2 · DisparityFilter 实现（guided 主力 / bilateral 可选 / off 直通 / 条件中值 / 小孔填充）

**路线：** 路线 1
**改动意图：** 目的：把滤波做成可单测、可离线 bench 的独立类，而不是塞进 StereoCamera 私有函数。做法：新建 include/CV/camera/stereo_depth_filter.h 与 src/CV/camera/stereo_depth_filter.cpp，实现 DisparityFilterMode{off,guided,bilateral} 与 DisparityFilterParams（大驼峰类型 + 蛇形尾下划线字段，符合 STANDARDS §1.1/§1.4 对新建代码的要求）。guided 走 fast guided filter：降采样 I/P/有效掩码（INTER_AREA，掩码不二值化保留部分覆盖），在低分辨率网格上做 7 次 boxFilter，两段都按 /box(W) 加权归一化（否则 w==0 处 a=0 会把均值拉向 0，无效区边界出现暗带），上采样 a/b 后用全分辨率引导图合成 q = a·I_full + b，只在原本有效的像素写回。bilateral 模式直接用 cv::bilateralFilter 作对照。off 模式字节级直通。条件中值去尖：medianBlur 3×3 后只在 |disp-med| > denoise_threshold_ 处替换，默认关闭。填孔：connectedComponentsWithStats 找无效连通域，只处理面积 ≤ fill_max_area_，用归一化卷积插值填值，且必须过平坦度门槛；先用 countNonZero 判无效比例，>60% 直接跳过填孔。类内复用全部临时 Mat，避免每帧 ~37MB 分配。滤波参数作为新字段并入 stereo_depth_params 并在 set_depth_params 内钳正告警。
**涉及范围：** include/CV/camera/stereo_depth_filter.h、src/CV/camera/stereo_depth_filter.cpp（新建）、src/CV/CMakeLists.txt、include/CV/camera/stereo_camera.h（stereo_depth_params 增加滤波字段、新增 DisparityFilter m_filter 成员）、src/CV/camera/stereo_camera.cpp（:701 分支接入）、tests/cv/test_cv_stereo_depth.cpp、tests/cv/bench_stereo_depth_filter.cpp（新建）

**质量门：**

- [ ] 用例 A off_is_bytewise_passthrough / B guided_preserves_step_edge / C invalid_not_spread / D hole_fill_respects_area_limit / E hole_fill_blocked_by_edge / F invalid_params_clamped / G empty_or_wrong_type_returns_false 全绿
- [ ] 用例 B 含对照断言：同样的输入用 boxFilter 平滑，边缘过渡宽度必然 >8px（证明断言有区分力，不是任何平滑都能过）
- [ ] 用例 C 钉死 invalid_not_spread：左半有效、右半全 -1000，滤波后右半仍全 -1000，零像素被写成有效值
- [ ] bench_stereo_depth_filter 输出 off / guided(s=1) / guided(s=2) / guided(s=4) 四组耗时（中位 + P95 + 相对 off 增幅），只打印读数不做硬断言，不注册 ctest
- [ ] 合成数据上：平坦区噪声标准差下降 ≥50%、边缘两侧均值误差 <1.0px、边缘过渡宽度 ≤3px
- [ ] set_depth_params 对非法值（radius 越界、subsample 非 {1,2,4}、denoise_kernel 非 {0,3,5}、fill_max_area 负数、eps<=0）钳正并打 MES::_war
- [ ] Debug + Release 双配置构建 exit 0

### T3 · speckle_range 修复 + 参数调优 + 真机 A/B + 人眼可判证据

**路线：** 路线 1
**改动意图：** 目的：把参数从文献值调到真机最优，并产出用户能人眼判断的证据。核心修复：stereo_camera.h 的 speckle_range 默认 32 → 2。当前 32 经两条路径 ×DISP_SCALE=16 变成 maxDiff=512 定点（32 视差像素），而搜索范围只有 96 视差，等于任意两像素几乎必连通，filterSpeckles 退化成什么都不删——这是「边缘飞点/毛刺去不掉」的头号真凶，且修复零耗时。同时给 stereo_camera_node 加 --filter / --filter-radius / --filter-subsample / --dump-depth / --dump-every，并每 20 帧打一条 [filter] 日志把三项指标 + 耗时串起来。三联对比图用现成 CV::depth_to_colormap，视差域必须设 valid_requires_positive_=false（否则近处染蓝）且固定量程 0..96（用百分位自适应会让两轮量程不同，颜色变化掩盖真实差异）。A/B 靠跑两轮节点进程（--filter off 与 --filter guided），两轮间隔 <5 分钟且设备静止。
**涉及范围：** include/CV/camera/stereo_camera.h（speckle_range 默认值）、examples/Robot Control/stereo_camera_node.cpp（新 CLI + [filter] 日志 + dump）、examples/Robot Control/README.md（CLI 表）、docs/开发手册/cv/camera/stereo_camera.md（§3.2 参数表 / §5.3-5.5 / §7 Q5）

**质量门：**

- [ ] stereo_camera.h 中 speckle_range 默认为 2，两条路径的 filterSpeckles 均按 maxDiff=2 生效（日志或测试可见）
- [ ] 真机 A/B 同场景各 ≥300 帧，三项指标齐备：valid 比例（区分匹配贡献与填孔贡献）、孤立噪点数、边缘梯度保持率
- [ ] 边缘梯度保持率 ≥ 0.70
- [ ] 速度增幅 ≤ 20%（相对 T1 落盘的 off 基线中位耗时）；若超预算，按降档顺序（关 despike → subsample 2→4 → 填孔降频 → radius 8→4）执行并在检查点记录降档理由与降档后的实测值
- [ ] [filter] 日志行含 mode/subsample/radius/eps/valid before→after/filled/noise before→after/edge_keep/ms
- [ ] 三联对比图 PNG 产出（引导图 + 滤波前伪彩 + 滤波后伪彩，1280×720 三幅横向拼接，固定量程 0..96，左上角 putText 打标签与读数），落盘 examples/Robot Control/logs/run4_t3_*
- [ ] 若 speckle_range=2 过度剔除（有效像素保留率显著下降），改用 3-4 并在检查点记录依据
- [ ] Debug + Release 双配置构建 exit 0

### T4 · 文档同步 + 全量回归 + 最终质量轮

**路线：** 路线 1
**改动意图：** 目的：把库行为变更完整同步到手册/CHANGELOG/示例 README，并做一次独立质量轮验收。必须同步的点：新参数表字段与默认值、视差域无效哨兵从 -1.0 改成 -1000.0（这是行为变更，不是滤波的一部分）、滤波链顺序与各自开关、CPU 路径新增的散斑行为、手册 §8 待确认项里已被实测解决的条目要删、§7 Q5 排查顺序要加「先确认 speckle_range 不是 32」、以及 EMA 历史未过散斑过滤这个既有不一致（R2.3 遗留，本轮不改，仅记录）。回归要覆盖 tests/cv 全量与 3 期已收尾的示例验收不破。
**涉及范围：** docs/开发手册/cv/camera/stereo_camera.md、docs/开发手册/cv/README.md、include/CV/README.md、CHANGELOG.md、CONTEXT.md（遗留项）、examples/Robot Control/README.md

**质量门：**

- [ ] STANDARDS §7 九项逐条勾选通过
- [ ] 手册 §3.2 参数表含全部新字段与默认值；§3.3 输出口径明确 -1000.0 为视差域唯一无效哨兵；§5.3-5.5 记录滤波链顺序与开关；§7 Q5 排查顺序更新；§8 已实测解决的待确认项删除
- [ ] CHANGELOG 新增第 4 期小节，含哨兵变更、speckle_range 修复、导向滤波、填孔、三项指标实测数字
- [ ] Debug + Release 双配置构建 exit 0
- [ ] ctest -C Debug -R ^test_cv_ -LE interactive 全绿（含新建 test_cv_stereo_depth），无回归
- [ ] 既有断言零破坏：test_cv_realsense_camera 的公式与边界断言、test_cv_depth_colormap 的 empty_input 与百分位断言、engine/test_depth_backproject_cv 的 31 点断言全部保持绿
- [ ] 独立质量轮子代理验收通过（逐门裁定表 + 证据），检查点写入本会话正式目录
- [ ] git status 中本方案改动可逐路径归因，用户并行 R12 既有 hunk 零改动

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）

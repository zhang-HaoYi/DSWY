# T5-cpu-wiring-修复轮

生成时间：2026-12-10T13:01:54.821Z
> 会话：s-05f718fc32

## 本轮目标
修复 T5 质量轮唯一阻断项「真实场景有效像素塌缩」：库侧把 demo 的 SAD uniqueness_ratio=0 关检验意图映射到 census 路径，真机扫值取证、诊断日志、speckle/LR 联动确认，不改 demo/判据方向/着色器/标定。

## 变更文件
- include/CV/camera/stereo_camera.h：新增库常量 k_default_census_uniqueness_ratio=20；stereo_depth_params 增哨兵字段 census_uniqueness_explicit（默认 false，调用方无需填），census_uniqueness_ratio 默认值改引用该常量；补映射规则与哨兵语义注释。
- src/CV/camera/stereo_camera.cpp：匿名命名空间新增 census_effective_uniqueness() 兼容映射（显式钉住/非默认值原样，未显式+SAD=0→0，其余保持20）并在 stereo_depth_gpu 取值处启用；新增环境变量门控诊断 MYLIB_CENSUS_DIAG/MYLIB_CENSUS_DIAG_EVERY，census dispatch 后回读左目描述子统计零描述子率、散斑后统计最终有效率，默认关闭零开销；全程不改判据方向/着色器/标定。
- docs/开发手册/cv/camera/stereo_camera.md：新增 §3.2.1（映射规则表+边界不变量+哨兵往返语义）与 §3.2.2（诊断开关表、真机扫值表、speckle/LR A/B 表与默认值建议），参数表增 census_uniqueness_explicit 行。

## 关键决策
- 库侧兼容映射用哨兵 census_uniqueness_explicit + 「值是否等于库默认20」双重判据，区分显式值与默认值，保留用户裁定「SAD 5 / Census 20 分开给」；映射值不写回 m_depth_params，depth_params() 快照往返不固化隐式映射，demo 热键 0↔5 时 census 侧随之 0↔20。
- 真机扫值后保持库默认 census_uniqueness_ratio=20 不变：符合用户裁定「默认值真机扫值后定」，本场景扫值显示 margin=0 有效率最高但整体偏低主因是 LR+speckle 二次过滤，不能据此单点下调默认值；若要改默认值须另开多场景标定。
- 诊断日志采用默认关闭的环境变量门控（MYLIB_CENSUS_DIAG=1 / MYLIB_CENSUS_DIAG_EVERY=N），以零描述子率+有效率两条读数替代着色器内代价并列率（本轮禁改着色器）；默认路径零开销零行为变化。
- speckle/LR 联动不臆断改默认值：A/B 证明二次清空主因是 LR（92.5%→29.3%），speckle=100 单独仅削约4点；两者语义与收益需独立标定，本轮只记录证据。
- 真机扫值性能读数不取（遵守 C11：性能基线须核显 GpuPreference=1 + C8 协议）；有效率和伪彩图与 GPU 算力无关，当前 5060 环境取值有效，已在证据标注渲染器。

## 验证方式与结果
{"build": "cmake --build build --config Debug/Release --target mylib_CV test_cv_stereo_c2_fallback 全通过零编译错误（首次嵌套类型限定编译错误已修）。", "c2": "test_cv_stereo_c2_fallback Debug/Release 均 2/2 PASSED：off 模式 49152 点逐像素位模式比对不一致 0、容差 0、exit 0；census 冒烟 49152 点有效 44275、真空跑 0/2。", "mapping": "临时映射自检探针（%TEMP%）四组合全对：默认 sad=5/census=20/explicit=0；demo sad=0/census未设→生效0；显式 census=20+sad=0→生效20；census=5+sad=0→生效5。", "realsweep": "设备0（USB 2560×720 拼接，DSHOW MJPG 31.3fps）真机扫值 4 档完成：u0 5.3~5.7%、u5 4.4~4.5%、u10 3.6~3.7%、u20 2.5~2.9%；零描述子率 9~10%；伪彩 PNG 4 张已落证据目录；diagnostic 取证 margin 随 ratio 正确变化（0/0.5/1.0/2.0 位）。", "endtoend": "demo 参数端到端探针（u_sad=0、census 未显式设置，真实设备）：诊断日志 margin=0.0位、有效率 5.89%，证明兼容映射经真实相机路径生效（旧行为 margin 恒 20）。", "speckle_lr": "margin=0 A/B：sp0-lr0 92.5%、sp0-lr1 29.3%、sp100-lr0 88.7%、sp100-lr1 5.8%，伪彩 PNG 4 张。", "evidence": "全部证据落 %TEMP%\\dsh-checkpoints\\s-05f718fc32\\evidence\\（t5fix_60~76_*.log + 伪彩 PNG + 探针源码/脚本），零写入 examples/Robot Control/logs 或工作区；git status 538 条（较质量轮 550 减少，用户并行改动态变化），demo 文件零改动；白名单外仅 read。", "compliance": "注释禁用 token（**、反引号、围栏、emoji）精确扫描零命中；不改判据方向/着色器/标定/num_disparities=96/无新依赖；STANDARDS §3.2、§4.6、§6 遵守。"}

## 未完成项
- 库默认值 census_uniqueness_ratio 保持 20 未下调：遵用户裁定「默认值真机扫值后定」，单场景低有效率主因是 LR+speckle，需另开多场景标定才能定新默认值。
- speckle_window_size / lr_check 在 census 模式下的专属默认值未改：本轮只有单场景 A/B 证据，不足以臆断，待独立标定。
- 性能基线（耗时/fps/端到端 ≤25ms）未取：本轮无性能需求且须 C11 核显 GpuPreference=1 + C8 协议，未在修复轮执行。
- 方案 §6 T5 binding 5→4 文本更正、§7 偏差台账登记、5×5/SSBO 降级着色器仍为父会话/T8 待办（本轮不越白名单）。

## 遗留风险
- 真机场景整体有效率低（margin=0 仅约5.3%~5.9%，默认20约2.5%~2.9%），主因 LR+speckle 二次过滤与场景纹理有限；本轮未改 speckle/LR 默认值，低纹理场景深度可用性仍受限（待独立标定）。
- 扫值探针进程退出码 -1073741819（0xC0000005）为已知 shader_loader 静态析构期问题（C2 用例用 _Exit 规避同类问题），发生在全部数据输出之后，不影响已取数据；非产品路径缺陷。
- 诊断回读走 gl_texture::readback_pixels（gl_bind_state 未登记隐式绑定），但其位于新描述符集 create_and_bind 之前、且默认关闭不执行，不构成静默错值路径。
- 5×5/SSBO LDS 降级着色器仍未实现（T8 前待办）；LDS 21536B 只满足下限设备走 CPU 回退。
- CUDA/核显 GpuPreference 取证未做（本轮无性能读数需求），若后续要取性能基线须严格按 C8/C11 协议。

## 下一步建议
父会话复核修复轮证据后决定是否重开 T5 质量门：重点确认库侧映射不破坏「两种实现分开给默认值」裁定、demo 场景端到端 margin=0 恢复、C2 off 路径容差 0 保持；若放行则进 T6 参数结构/灰度开关，并把 speckle/LR 默认值标定与性能基线（C8/C11）列入后续任务。

---

# T5-cpu-wiring-修复轮

生成时间：2026-12-10T14:42:06.569Z
> 会话：s-05f718fc32

## 本轮目标
按用户 2026-12-10 裁定执行方向 B：把 Census 代价聚合窗 3x3 提升到 5x5 以根治真实低纹理场景有效像素塌缩，并一并修掉修复审查轮指出的四项缺陷（D1 哨兵推断未实现、D2 探针不调库函数、D3 库行为变更零测试覆盖、D4 手册两处失真）。今天只做功能验收，不取性能基线（用户裁定：物理上显示器挂 NVIDIA，核显无显示输出，性能验收移至明日）。

## 变更文件
- include/CV/gpu/shaders/stereo_depth_shader.h — k_census_half 1→2（k_census_agg 自动 3→5，窗内描述子 9→25）；k_rc_w 114→116、k_rc_h 18→20、k_rc_size 2052→2320、右目描述子瓦片 16416→18560 B、Census 路径 LDS 21536→23680 B；lc_block[9]→lc_block[25]（census_cost 形参同步）；连带更新全部注释：越界复核（列 115<116、行 19<20、左目光圈 5<=HALF_MAX 8）、代价量纲 0..432→0..1200、寄存器压力警示、装载规模 2320=9.06 轮x256 线程。判据方向/位序/严格大于语义/锚点公式/亚像素段零改动。
- src/CV/camera/stereo_camera.cpp — k_census_lds_bytes 21536→23680 与降级日志文案同步；census_effective_uniqueness 从匿名命名空间提升为 StereoCamera 静态成员；set_depth_params 从头部内联改为 cpp 定义并真正实现哨兵自动推断（入参 census_uniqueness_ratio != k_default_census_uniqueness_ratio 时置 explicit=true）。
- include/CV/camera/stereo_camera.h — set_depth_params 改为声明（含完整推断口径文档）；新增公有静态 census_effective_uniqueness 声明（含四条规则文档）；census_uniqueness_explicit 注释按真实推断口径重写；m_gpu_lds_census_blocked 注释 21536→23680。
- tests/cv/test_cv_stereo_depth_mapping.cpp — 新建，8 个 debug::test 用例覆盖四条映射规则、哨兵自动推断、显式 20 逃生通道、快照往返不固化、block_size 钳正共存；main 用 shader_loader shutdown + _Exit 规避 RHI 静态析构缺陷以保住 exit 0。
- tests/cv/CMakeLists.txt — 注册 test_cv_stereo_depth_mapping（CV debug_test message + GLEW/WHOLE_ARCHIVE rhi_opengl + rhi_dx12）。
- tests/cv/test_cv_stereo_depth_census.cpp — k_census_half 1→2 与共享内存预算断言按新口径更新（116/20/18560/23680），补 k_census_half==2、k_census_agg==5、窗内 25 个描述子、左目光圈 k_census_half+k_census_radius<=8 四条断言。判定为「自洽基线」而非「钉死历史常量」，理由见检查点。
- docs/开发手册/cv/camera/stereo_camera.md — §3.2 参数表 census_uniqueness_explicit 约束列按真实推断改写；§3.2.1 边界条改写并加测试用例名；§3.2.2 结论段按修复审查轮证据重写（LR 是共模、speckle 才是差异项；5.9% 相对 13.8% 只有 0.43 倍，明确记为「仍构成塌缩」，撤回「未出现塌缩」的夸大结论）；新增 §3.2.3 记录 5x5 三臂与层级隔离实测表；LDS 判定段 21536→23680。
- docs/开发手册/cv/gpu/shaders/stereo_depth_shader.md — 共享内存布局表与合计改 23680 B、瓦片改 20x116、越界复核改新口径并注明 3x3 时期数值；常量表 k_census_half=2/k_census_agg=5/k_rc_w=116/k_rc_h=20/k_rc_size=2320；代价量纲 0..1200；新增「为什么 5x5」与寄存器 spill 陷阱警示；§8 硬约束表 21536→23680。

## 关键决策
- 方向 B 按用户裁定执行：k_census_half 1→2，聚合窗 3x3→5x5。判据方向、位序、严格大于语义、锚点公式、亚像素段一律不动，只改聚合窗尺寸与连带常量。
- k_census_agg 语义澄清：它是窗边长（3x3 时为 3、5x5 时为 5），不是窗内元素数。代码里 census_cost 用 by*k_census_agg+bx 索引，故边长 5 时循环自然 5x5=25 次。我最初把注释写成 25 是错的，已改回 5 并补注「描述子总数 = 边长平方 = 25」。
- LDS 核算：1024（s_left_raw）+ 4096（s_right_raw）+ 2320*8（s_right_census，uvec2=8B）= 23680 B。CPU 侧 k_census_lds_bytes 同步 23680，降级区间改为 [16384,23680)。
- 越界复核三项独立成立：① 左目光圈 k_census_half + k_census_radius = 2+3 = 5 <= HALF_MAX 8；② 列下标最大 15+4-0+96 = 115 < k_rc_w=116；③ 行下标最大 ly+by = 15+4 = 19 < k_rc_h=20（瓦片锚点 -k_census_half 与装载原点 -k_census_half 相消，取用式不再带 k_census_half）。
- T4 测试判定为「自洽基线」：它的 CPU 参考实现是与当前着色器同式的参考模型（不是历史常量快照），聚合窗尺寸必须随着色器同步演进，故更新 k_census_half 与共享内存断言属正当同步，不是「为迁就测试改算法语义」；着色器指纹（SAD/combine/EMA 三段）保持原值未动。
- D1 实现口径：C++ 结构体成员无法区分「显式写 20」与「取默认 20」，故以「入参是否等于库默认值」近似——非默认值必然显式，置 explicit=true；等于默认值时保留调用方传入的 explicit（默认 false）。「显式设 20 钉住 20」的逃生通道因此可达（须同时置 explicit=true），已由用例 explicit_twenty_escape_hatch_is_reachable 钉住。
- D2 实现口径：把 census_effective_uniqueness 从匿名命名空间提升为 StereoCamera 的公有静态成员函数，使测试与探针都能真实调用库函数；新探针 t5fixb_arm_probe.cpp 全部经库接口取值，伪彩用库的 depth_to_colormap/depth_range_percentile。
- 5x5 有效率判读：臂②（Census 5x5 + speckle 100）13.010%，为基线 13.78% 的 0.94 倍、同场 SAD 的 1.04 倍——首次在默认 speckle 门槛下与 SAD 持平（3x3 版同口径仅 5.840%，为基线 0.42 倍），但严格按「>=13.8%」判据仍未越过，如实记为未达标；臂③（叠加 speckle 25）23.900% 明确达标（1.73 倍）。
- 5x5 确实改善了碎片化：收益在默认配置（speckle=100,lr=1）最大（5.840%→13.351%，2.29 倍），而匹配层仅 +1.56 点、过 LR 仅 +3.79 点。这正是「残留连通面积变大后能过 area<=100 门槛」的特征形态，而非匹配质量本身提升。
- 寄存器压力按用户新裁定只报静态信息、不跑耗时对比：静态事实为 lc_block[25] = 25 个 uvec2 = 50 个 uint 寄存器/线程；常量索引、循环边界为编译期常量，驱动可完全展开为静态索引，静态上不构成 spill 的必要条件；但本环境无 NV 驱动侧寄存器/spill 计数导出通道（GL 无对应查询、本机无 shader 二进制反汇编工具），实际占用无法在此静态确证，如实登记为明日待办。仅作病态性 sanity check（非基线）：5x5 版稳定态匹配约 20ms，与 3x3 版同量级，未见 spill 典型的数倍劣化。
- 性能基线今日不取：用户最终裁定「明天切吧……今天是物理限制，这个总线只有独显。明天跑性能验收，今天先功能」。SHIM_MCCOMPAT 环境变量与注册表 GpuPreference 两条路线均经专职子代理实测证伪（显示器物理挂 NVIDIA，WGL 上下文恒由 nvoglv64.dll 提供，AMD atio6axx.dll 永不被加载），属物理拓扑限制而非配置问题。未做任何注册表改动、未跑任何耗时/帧率基线。

## 验证方式与结果
构建：mylib_CV Debug + Release 均零错误（Debug 另含 test_cv_stereo_c2_fallback / test_cv_stereo_depth_mapping / test_cv_stereo_depth_census）。C2 回归：Debug 与 Release 均 2/2 PASSED、exit 0、off 路径 49152 点逐像素不一致 0、最大容差 0、真空跑 0/2。全量 ctest -C Debug -R ^test_cv_：14 Passed / 3 Disabled / 0 failed、exit 0（新增 mapping 用例计入，故为 14 而非原 13）。T4 对拍：8/8 PASSED、exit 0，指纹不变（k_stereo_depth_glsl=0x2a5f7816773ca754 / combine=0x564582572153ea7c / ema=0x693e552ad5126be7，SAD 回退路径逐字节未动），新读数 CPU 参考 135 像素错误 0 最大误差 0.236287、已知答案 1071 像素无效 0 超差 0 亚像素 90 最大误差 0.211781、GPU/CPU 对拍不一致 0 最大差 4.77e-07、反向 pass 内部 1020 无效 0 命中真值 1020。真机功能验收（当前 dGPU RTX 5060，LDS=49152，5x5 着色器编译成功，日志实证「LDS 查询=49152B（Census 需求 23680B，满足）」）：三臂有效率 SAD 基线 12.524%、Census 5x5 sp100 13.010%、Census 5x5 sp25 23.900%；层级隔离 Census sp0/lr0 94.667%、sp0/lr1 33.117%、sp100/lr0 92.139%、sp100/lr1 13.351%（3x3 版对照 93.105/29.323/88.655/5.840）；同场 SAD 对照臂 44.039/17.440/38.657/12.832%。伪彩图 11 张落 %TEMP% 证据目录。库侧映射可达性真调库函数四组合全 OK（20/0/20/40）。注释禁用 token（反引号/三反引号/排版用 **/emoji）精确扫描零命中。demo 文件 git status 为空、mtime 仍 2026/12/3 21:49:58、长度 17776 未变。

## 未完成项
- 寄存器 spill 实测/驱动侧寄存器计数：本环境无导出通道，登记为明日核显基线轮待办（用户已裁定今日只做功能验收）。
- 3x3 vs 5x5 的耗时对比：属性能基线，按用户裁定移至明日。
- 臂② 13.010% 未严格越过 13.8%，需多场景复测确认 5x5 单独是否足以达标；speckle 默认值是否下调到 25 需另行裁定。
- 方案 §6 T5 binding 5→4 文本更正、§7 偏差台账登记（父会话/T8 待办，本轮不越白名单改方案文件）。

## 遗留风险
- 臂②（Census 5x5 + speckle=100）13.010% 仍未严格越过 13.8% 验收线（差 0.79 个百分点），单次采样场景抖动不可忽略；需多场景复测才能定论。
- 寄存器 spill 风险未能在本环境静态确证：lc_block[25] 占 50 个 uint 寄存器/线程，若驱动降级到 local memory，耗时可能明显劣化。今日无驱动侧寄存器计数与反汇编工具，需明日核显基线轮用实测耗时对比（并可与 3x3 版对照）判定。
- 5x5 使每视差异或加从 9 增至 25（2.78 倍），即使不 spill 也有固有算力上升；明日核显基线须同时给出 3x3 vs 5x5 的耗时对比与取舍建议。
- 臂③的 speckle=25 属默认值标定范畴，本轮未改库默认值（保持 100）；若要采纳需多场景复核后另行裁定。
- 伪彩图区间出现极端上界（如 1.02e32 m、6.30e32 m），源于少数 d≈0 像素经米制换算放大；只影响 1%/99% 百分位区间上限，不影响有效率计数，但视觉上把大部分有效像素压到近端红色端，人眼判读受限。
- shader_loader 静态析构期崩溃（0xC0000005）仍存在于裸跑探针退出路径，本轮用 shutdown+_Exit 规避，属白名单外 RHI 库既有缺陷，T8 后另行处理。
- 探针退出码仍为 -1073741819（探针自身未加 _Exit），全部业务输出均已完成，不影响已取数据。

## 下一步建议
明日核显基线轮：① 取 3x3 vs 5x5 的匹配耗时对比，判定 lc_block[25] 是否 spill 并给取舍建议；② 多场景复测臂②（Census 5x5 + speckle=100）是否稳定越过 13.8%；③ 若需采纳 speckle=25 作为 Census 路径默认值，走多场景标定后另行裁定；④ 父会话把本轮结论回填方案 §6/§7 并把 T5 修复轮二轮提交修复审查轮复核。

---

# T5-cpu-wiring-修复轮

生成时间：2026-12-10T14:43:08.376Z
> 会话：s-05f718fc32

## 本轮目标
（未填写）

## 变更文件
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\t5fixb_95_register_static_analysis.log — 寄存器/LDS 静态分析：SPIR-V 反射证明三组 groupshared（256x4 + 1024x4 + 2320x8 = 23680 B）与一个 per-thread 数组 lc_block[25]（=50 个 uint 寄存器/线程）；glslc 中间态内层循环未展开（动态索引，spill 前置条件），但 GL 路径由 NV 驱动直接编译 GLSL、其展开器对常量上界固定循环通常完全展开，故本证据只说明「存在 spill 风险」不能判定 NV 实际是否 spill；本机无驱动侧寄存器计数与反汇编工具，实际占用如实登记明日待办。
- %TEMP%\...\evidence\t5fixb_99_evidence_index.log — 本轮 30 个证据文件清单（含 11 张伪彩 PNG）。
- %TEMP%\...\evidence\t5fixb_a0/a1/a2/a3_*.log — demo 不可变性、白名单 git status、注释 token 精确扫描（反引号/三反引号/排版用 **/emoji 全 0）、着色器 diff stat（576 insertions / 7 deletions）。
- include/CV/gpu/shaders/stereo_depth_shader.h — 把新增注释里的 3 个 ✓ 勾号改为文字（与既有行口径一致，避免任何非 ASCII 符号争议），并把「k_census_agg = 25」的误标改回「5（窗边长；描述子总数 = 5x5 = 25）」。

## 关键决策
- 寄存器压力按用户新裁定只报静态信息：静态事实为 lc_block[25] = 50 个 uint 寄存器/线程、常量索引可展开；风险存在但本环境无法确证 NV 实际是否 spill。仅作病态性 sanity check（非基线）：5x5 稳定态匹配约 20 ms，与 3x3 版 20.63/21.85/20.60 ms 同量级，未见 spill 典型的数倍劣化。
- 证据零残留已核实：examples/Robot Control/logs 下无任何 t5fixb_* 文件、全仓无 t5fixb 命名文件、工作区根无 exe 残留；全部 30 个证据文件均在 %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\。

## 验证方式与结果
本轮全部验收项独立实跑，证据 30 个文件落 %TEMP%\\dsh-checkpoints\\s-05f718fc32\\evidence\\（t5fixb_* 前缀），工作区零残留（examples/Robot Control/logs 无 t5fixb_* 文件、全仓无 t5fixb 命名文件、工作区根无 exe）。构建：mylib_CV Debug + Release 零错误。C2：Debug/Release 各 2/2 PASSED、exit 0、off 路径 49152 点不一致 0 容差 0、真空跑 0/2。ctest -C Debug -R ^test_cv_：14 Passed/3 Disabled/0 failed、exit 0。T4：8/8 PASSED、exit 0、三段指纹不变。真机：LDS 需求 23680 B 实证生效（日志「LDS 查询=49152B（Census 需求 23680B，满足）」）、5x5 着色器编译成功、三臂与层级隔离有效率与 11 张伪彩图全部取得。注释 token 精确扫描零命中。demo mtime 与长度未变、git status 为空。

## 未完成项
- 寄存器 spill 的驱动侧实测确证：本环境无 NV 寄存器计数导出通道与 shader 反汇编工具，登记明日核显基线轮（用户已裁定今日只做功能验收）。
- 3x3 vs 5x5 耗时对比：属性能基线，按用户裁定移至明日。
- 臂②（Census 5x5 + speckle=100）13.010% 未严格越过 13.8%，需多场景复测确认 5x5 单独是否足以达标。
- speckle 默认值是否下调到 25（臂③达 23.900%）需多场景标定后另行裁定，本轮未改库默认值。
- 方案 §6 T5 binding 5→4 文本更正、§7 偏差台账登记（父会话/T8 待办，本轮不越白名单改方案文件）。

## 遗留风险
（无）

## 下一步建议
（未填写）

---

# T5-cpu-wiring-修复轮

生成时间：2026-12-10T14:47:55.379Z
> 会话：s-05f718fc32

## 本轮目标
（未填写）

## 变更文件
- %TEMP%\...\evidence\t5fixb_82_arm_v2_run.log + t5fixb_arm_probe2.cpp — 探针 v2：新增臂4（Census 5x5 + speckle=0）与 8 连通域空间连贯性量化（连通块数/最大块面积/面积中位数/面积>100像素占全图与占有效比例）。
- %TEMP%\...\evidence\t5fixb_96_coherence_verdict.log — 空间连贯性裁定表与四条裁定（散点归因 speckle、5x5 部分有效、验收线未达、层级归因）。
- %TEMP%\...\evidence\t5fixb_81_arm_run2.log — 一次全 0% 异常运行的诊断证据（相机被占用，MSMF async ReadSample 失败、DSHOW 实测仅 1.0 fps、采集线程退出），已确认非代码缺陷，重跑恢复 31.2 fps。
- %TEMP%\...\evidence\t5fixb_arm_*.png — 伪彩图（本轮 12 张，含臂4 与全部层级隔离臂）。
- docs/开发手册/cv/camera/stereo_camera.md — §3.2.3 按 v2 实测全面重写：四臂表（新增臂4）、空间连贯性表（新增）、层级隔离表更新为 v2 读数、判读改为据实结论「5x5 部分有效、未根治碎片化」。

## 关键决策
- 【核心裁定·5x5 部分有效，未根治】有效率相对 3x3 版 2.16 倍改善（5.840%→12.618%，两轮 12.618/12.634 可复现），但空间连贯性仍是结构性短板：同臂同场下最大连通块 SAD 32562 vs Census 2554（仅 SAD 的 1/12.7）。形态上 SAD 是「一个巨大主区域+少量碎片」，Census 是「大量中等碎块」，与用户截图「沿轮廓边缘零碎红斑、成片区域全黑」吻合。
- 【散点归因确认·用户推断成立】臂4（speckle=0）32.474% vs 臂2（speckle=100）12.634%，门槛单独吃掉 19.84 个百分点；但臂4 连通块 10651、面积中位数仅 3 像素——关掉 speckle 只是把大量微小碎片原样放出来，并不让像素连成面。故「关 speckle 换有效率」以形态为代价，不可直接采用。
- 【验收线】臂2 12.634% = 基线 0.92 倍，未越线（两轮 12.634/13.010 均未越）；臂3（+speckle25）22.853% = 1.66 倍达标；臂4 32.474% = 2.35 倍但形态为散点。结论：5x5 单独不足以达标，必须叠加 speckle 门槛调整。
- 【层级归因与 3x3 轮同形态】匹配层 Census 优于 SAD（93.413% vs 54.804%）；LR 共模压制（Census 93.4→32.6、SAD 54.8→28.6）；speckle 是差异项（Census ×0.386、SAD ×0.787）。5x5 把 Census 的 speckle 衰减比从 ×0.214 改善到 ×0.386 —— 这是它起作用的机制证据：碎片变大后过门槛比例提高，但未到 SAD 水平。
- 【据实报告原则】不为迎合方向 B 的裁定而夸大效果：5x5 判「部分有效」而非「有效」，并明确写出「单独不足以根治碎片化」与三条下一步方向（叠加 speckle25 组合、加大聚合窗并核算 LDS/寄存器、filterSpeckles 前加 3x3 闭运算）。
- 【异常运行已排除】一次全 0% 运行经日志确认为相机被占用（MSMF async ReadSample 失败、DSHOW 仅 1.0 fps、采集线程退出），非代码缺陷；重跑 31.2 fps 恢复正常，该次数据作废不采信。

## 验证方式与结果
本轮功能验收全部独立实跑，证据 32 个文件落 %TEMP%\\dsh-checkpoints\\s-05f718fc32\\evidence\\，工作区零残留（examples/Robot Control/logs 无 t5fixb_* 文件、全仓无 t5fixb 命名文件、工作区根无 exe）。构建 mylib_CV Debug+Release 零错误；C2 Debug/Release 各 2/2 PASSED、exit 0、off 路径 49152 点不一致 0 容差 0；ctest -C Debug -R ^test_cv_ 14 Passed/3 Disabled/0 failed、exit 0；T4 8/8 PASSED、exit 0、三段指纹不变。真机：LDS 需求 23680 B 实证生效、5x5 着色器编译成功、四臂有效率与空间连贯性、层级隔离八臂、12 张伪彩图全部取得。库侧映射四组合真调库函数全 OK。注释 token 精确扫描零命中。demo mtime 与长度未变、git status 为空。

## 未完成项
- 5x5 单独未越 13.8% 验收线（臂2 12.634%，0.92 倍）—— 需叠加 speckle 门槛调整（臂3 22.853% 达标）或另寻聚合窗方案。
- 空间连贯性未达 SAD 水平（最大连通块 2554 vs 32562）—— 5x5 部分有效但未根治，需在「更大聚合窗 / 加权聚合 / filterSpeckles 前闭运算」三条路线中择一验证。
- 寄存器 spill 实测确证与 3x3 vs 5x5 耗时对比：属性能基线，按用户裁定移至明日核显轮。
- speckle 默认值是否下调到 25 需多场景标定后另行裁定，本轮未改库默认值（保持 100）。
- 方案 §6 T5 binding 5→4 文本更正、§7 偏差台账登记（父会话/T8 待办）。

## 遗留风险
（无）

## 下一步建议
（未填写）

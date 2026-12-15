# T5-cpu-wiring-修复审查轮

生成时间：2026-12-10T14:12:44.195Z
> 会话：s-05f718fc32

## 本轮目标
独立审查 T5 修复轮是否闭环：以「有效像素是否真正回到方案 §2 基线 13.8%」为第一优先判据，回读 t5fix_65/66/69/75 原始日志并自建同场 A/B 与层级隔离探针独立复算；核实库侧映射规则 4 条与边界、哨兵推断、demo/着色器零改动、诊断开关门控、speckle/LR 归因、C2 Debug+Release 独立复跑、全量 ctest、手册 §3.2.1/§3.2.2、STANDARDS §7 九项、基线快照与退出码影响。只读轮：不改生产代码/测试源码/手册/方案。

## 变更文件
- 无生产代码/测试源码/手册/方案改动（只读轮）
- %TEMP%\dsh-checkpoints\s-05f718fc32\evidence\t5fixrev_00_prologue.log / 10_status_current.log / 11_shader_immutability.log / 12_sentinel_inference.log — 开工快照、着色器与 demo 不可变性、哨兵推断缺口取证
- %TEMP%\...\evidence\t5fixrev_20_c2_debug_run.log / 21_c2_release_run.log — 本审查轮自行重建并实跑的 C2 Debug/Release 原始输出
- %TEMP%\...\evidence\t5fixrev_30_ctest_cv_debug.log — 全量 ctest -C Debug -R ^test_cv_ 原始输出（13 Passed/3 Disabled/0 failed/28.25s）
- %TEMP%\...\evidence\t5fixrev_40_baseline_arithmetic.log — 基线 13.78%/21.62% 由 run3_t3_q02/q06 原始发布日志独立复算
- %TEMP%\...\evidence\t5fixrev_50/51/52_ab_*.log + t5fixrev_ab_probe.cpp — 自建同机同场 A/B 探针（SAD 臂 vs Census 臂，raw 与 <=8m 双口径）
- %TEMP%\...\evidence\t5fixrev_53_hist_run.log + t5fixrev_hist_probe.cpp — 有效像素直方图拆分（d<1 退化并列 vs d>=2 真视差）
- %TEMP%\...\evidence\t5fixrev_54_layer_run.log + t5fixrev_layer_probe.cpp — 层级隔离（补 SAD 对照臂，这是修复轮缺的关键一格）
- %TEMP%\...\evidence\t5fixrev_55_speckle_sweep.log + t5fixrev_speckle_sweep_probe.cpp — speckle 门槛扫值（最小可行改进方向的实测依据）
- %TEMP%\...\evidence\t5fixrev_60_forbidden_tokens.log / 70_exit_code_analysis.log / 80_manual_vs_source.log / 90_verdict_table.log / 98_workspace_write_audit.log / 99_status_end.log — 规范扫描、退出码裁定、手册逐条核对、汇总裁定表、写入审计、收尾快照

## 关键决策
- 【第一优先裁定】5.89% 相对基线 13.8% 仍构成「有效像素塌缩」：达成率仅 0.39~0.50 倍（5.89/13.8=0.43；本审查同场实测最高 6.93%=0.50）。口径差异不能解释——修复轮用全分辨率不截断口径（range 上限读到 24.99m）比基线口径更宽松，按基线同口径（<=8m）换算只会更低（实测 6.67% vs 6.93%）。用户「深度都剔除没了」只从「全黑」改善为「很稀」。
- 【基线复算】方案 §2 的 13.8%/21.6% 由 examples/Robot Control/logs/run3_t3_q02/q06 原始发布日志独立复算得 13.78%/21.62%，与方案记载吻合；口径为 depth 话题 160x90（stride=8）+ max_range=8.0m 截断后的 valid 计数。
- 【根因层级裁定】不是单一参数问题：① 匹配层 Census 反而优于 SAD（m0/sp0/lr0 93.105% vs 54.803%），R4「描述子判别力不足」在匹配层不成立；② LR 一致性是共模压制（Census 93.1→29.3 x0.315，SAD 54.8→28.8 x0.526），LR 后两者已无差别（29.3 vs 28.8）；③ speckle 是差异项（Census 29.3→6.2 x0.214，SAD 28.8→22.9 x0.795）。故决定「Census 比 SAD 差」的主因是 speckle=100 的 area<=100 门槛 + 3x3 聚合窗导致 LR 后残留碎片化孤立点，不是 LR。
- 【归因纠正】修复轮「主因是 LR」方向错：它只测了 Census 单臂，未设 SAD 对照臂；补上对照后可见 LR 对两算法同幅生效（共模），真正的差异项是 speckle。据此，「不改 speckle/LR 默认值」的裁定建立在错误归因上，不合理——该动的就是 speckle。
- 【最小可行改进方向】方向 A（最小、不改着色器、一轮可验）：下调 Census 路径 speckle 门槛或 filterSpeckles 前加 3x3 形态学闭运算。本审查同场实测 census m0 lr1：sp100=6.284% / sp50=10.591% / sp25=15.622% / sp10=21.566% / sp0=29.491%，sp25 已达 15.62% > 基线 13.8%（1.13 倍）。方向 B（根治、需动着色器）：k_census_agg 3x3→5x5 提升低纹理代价面空间连贯性，代价是异或加 2.78 倍、需重算 LDS 与真机性能复核，属 T4 范围须另开轮次。方向 C（次要）：margin 从 2 位降到 0 只从 3.84%→6.93%，不是主因，不能作为唯一修复手段。
- 【映射规则裁定】4 条规则（explicit→原样 / !=20→原样 / ==20 且 SAD==0→0 / 其余→20）与 src/CV/camera/stereo_camera.cpp:64-71 逐条一致，通过；「映射值不写回 m_depth_params、快照往返不固化」成立（该函数只读 p 返回 int，stereo_depth_gpu:871-873 只把返回值送 push_constant）；「未破坏 SAD 5 / Census 20 分开给」成立。
- 【缺陷 D1·中】手册 §3.2.1:116 与头文件:85-87 均称哨兵「由 set_depth_params 按入参是否等于库默认 20 自动推断」，但 set_depth_params（头:173-183）只有 block_size 钳正、对该字段零赋值；全仓 grep 仅 3 处（声明:84/注释:56/读取:65）无写入点。=> 自动推断未实现、文档失真；「显式设 20 钉住 20」逃生通道实际不可达（会被映射成 0），必须绕过文档手工置 explicit=true（修复轮自己的 t5fix_speckle_probe.cpp:29 就这么写，自证矛盾）。
- 【缺陷 D2·低】t5fix_map_probe.cpp 并未调用库函数（匿名命名空间不可达），:18/:26/:33 是探针内联重写的等价表达式，故 t5fix_72 只证明探针自身自洽，不构成对库函数的验证；真正的库侧验证只有 t5fix_75 端到端（真实相机 + diag margin=0.0 位），该条有效。
- 【缺陷 D3·中】手册 §3.2.2:153「demo 场景有效率从旧行为 2.5% 恢复到约 5.9%，未出现稀疏红噪点级塌缩」与方案 §2「不低于现状」验收口径不符（5.9% 仅基线 0.43 倍、同场 SAD 0.26 倍），属结论夸大。数字本身（5.3~5.7/4.4~4.5/3.6~3.7/2.5~2.9、零描述子率 9~10%、92.5/29.3/88.7/5.8、5.89）与原始日志逐条一致，无造假。
- 【§7 第 6 项不通过】兼容映射是库行为变更，但全仓测试零覆盖（tests/ 下 grep census_uniqueness / census_effective / MYLIB_CENSUS_DIAG 全部零命中）；C2 两用例都不走映射路径（off 用例 census_enabled=false；census 用例 uniqueness_ratio = census_uniqueness_ratio = 20，也不覆盖「!=20」推断分支）。与 STANDARDS §4.1「变更库行为必须补/改测试钉住新口径」同源。
- 【退出码裁定】-1073741819（0xC0000005）可接受、不登记为放行条件：只在进程退出期触发（全部业务输出与「采集线程退出」之后），定位在 include/rhi/shader_loader.h:170-172 Meyers 单例析构期，日志末行恒为 <ShaderLoader> 已关闭；产品路径退出前显式 stop()+join 并释放 RHI 资源，退出码不参与产品判定；C2 用例用 std::_Exit(final_rc)（test_cv_stereo_c2_fallback.cpp:407-408）跳过 atexit 链故 exit 0，CTest 判据不受污染；该头文件本轮零改动。
- 【工作区残留】工作区根 t5fix_sweep_probe.exe（965120 B, 2026/12/10 20:54:07）为修复轮遗留，被 .gitignore 的 *.exe 命中故不进 git status，但落在工作区根，违反「证据一律写 %TEMP%」用户明令。本审查轮只读未删除，登记待父会话处理。
- 【最终裁定】修复【未闭环】、T5【不放行】、有效像素【未达基线】。决定性判据为方案 §2「valid 有效像素比例不低于现状」未达成；另有三项各自独立足以挂条件的不放行理由：库行为变更无测试覆盖、哨兵自动推断未实现而文档声称已实现、根因归因错误致默认值裁定建立在错误前提上。

## 验证方式与结果
独立复跑（不引用修复轮数字）：① 由当前源码重建 Debug+Release mylib_CV 与 test_cv_stereo_c2_fallback，两配置各 2/2 PASSED、exit 0、off 路径 49152 点不一致 0 容差 0、census 冒烟 44275/49152、真空跑 0/2。② ctest -C Debug -R ^test_cv_ 13 Passed / 3 Disabled / 0 failed、exit 0、28.25s（orb 22.41s）。③ 自建同机同场 A/B 探针（%TEMP%）实测：SAD u5 sp100 lr1 = 16.42%/12.29%（两次），Census m0 sp100 lr1 = 6.93%/5.35%，Census m2 sp100 lr1 = 3.84%；Census m0 sp0 lr0 = 93.11% vs SAD u5 sp0 lr0 = 54.80%。④ 层级隔离：LR 关→开 Census 93.1→29.3 / SAD 54.8→28.8（共模）；speckle 0→100 Census 29.3→6.2 / SAD 28.8→22.9（差异项）。⑤ speckle 扫值：sp100=6.28% / sp50=10.59% / sp25=15.62% / sp10=21.57% / sp0=29.49%。⑥ 基线独立复算：q02 84 帧均值 1983.9/14400=13.78%、q06 175 帧均值 3113.4/14400=21.62%。⑦ 不可变性：demo 文件 git status 为空、mtime 仍 2026/12/3 21:49:58；着色器头 mtime 仍 2026/12/6 23:05:23、diff stat 仍 551/7、sha256=5ED1D3D9…87B5。⑧ 快照：539→545，新增 6 条全为用户并行改动（mtime 21:23~22:11），本审查轮工作区零写入；examples/Robot Control/logs 的 run7_t5*/run7_t4q* 零残留。⑨ 注释 token：**/反引号/三反引号/emoji 在白名单两 .h/.cpp 全部 0 命中（src:1059/1060 的 ✓ 属 HEAD 既有行，git diff 无 + 号）。

## 未完成项
- 有效像素未回到基线（5.89% vs 13.8%，0.39~0.50 倍）—— 阻断项，需修复轮二轮
- 根因归因错误（主因是 speckle 门槛 + 3x3 聚合窗，不是 LR）—— 修复轮需重做归因并据此改 Census 路径 speckle 默认值
- 库行为变更零测试覆盖（§4.1 / §7 第 6 项）—— 需补 debug::test 用例覆盖 4 条映射规则 + 快照往返不固化
- 哨兵 census_uniqueness_explicit「由 set_depth_params 自动推断」未实现，手册 §3.2.1:116 与头文件 :85-87 文档失真（缺陷 D1）
- 手册 §3.2.2:153 结论句夸大（「未出现塌缩」与方案 §2 口径不符）、speckle/LR 归因表述需更正（缺陷 D3）
- 工作区根 t5fix_sweep_probe.exe 残留待父会话删除（本审查轮只读未动）
- k_census_agg 3x3→5x5 着色器改进（方向 B）未做 —— 属 T4 范围，建议 T5 放行后另开质量专项
- 方案 §6 T5 binding 5→4 文本更正、§7 偏差台账登记仍为父会话/T8 待办（本审查轮只读未动）

## 遗留风险
- Census 路径真实低纹理场景有效率仅 5.3~6.9%（基线 13.8%），默认配置下深度可用性仍受限，用户「深度都剔除没了」的观感未真正解决
- 根因归因错误已写入手册 §3.2.2 并作为「不改默认值」裁定的依据，若不更正会误导后续标定
- 库行为变更（兼容映射）零测试覆盖，后续重构可能静默破坏 4 条规则
- 哨兵 census_uniqueness_explicit 无写入点，文档声称的「显式设 20 钉住 20」路径实际不可达，调用方按文档使用会得到相反结果
- 方向 A（降 speckle 门槛）会放走部分孤立假视差：本审查直方图显示 sp100 时有效像素 98.6% 是 d>=2 的真视差、sp0 时 97.9%，降门槛后绝大多数仍为真视差，但仍需多场景复核
- 方向 B（k_census_agg 3x3→5x5）会使异或加增至 2.78 倍并抬高 LDS，当前 21536B / 20ms 有余量但需重算与真机性能复核
- 探针退出码 -1073741819 属白名单外 RHI 库既有缺陷（shader_loader 静态析构），虽不影响产品路径但会污染裸跑退出码判定
- 用户 550+ 条并行脏改持续变动（本轮 539→545），基线快照只能相对比对，无法做绝对等值校验

## 下一步建议
父会话裁定不放行后转 T5 修复轮二轮，按优先级：① 改 Census 路径 speckle 默认值（或 filterSpeckles 前加 3x3 闭运算），目标 >=13.8%，本审查已实测 sp25→15.62% 可一轮验证且不改着色器；② 为兼容映射补 debug::test 用例（4 条规则 + 快照往返不固化）补 §4.1/§7-6 缺口；③ 二选一修 D1（真在 set_depth_params 里实现哨兵推断，或改文档为「由调用方显式填写」）；④ 更正手册 §3.2.2:153 结论句与 speckle/LR 归因；⑤ 删除工作区根 t5fix_sweep_probe.exe；⑥ 放行后再排 k_census_agg 3x3→5x5 质量专项（动着色器，重算 LDS 与耗时）。修复审查通过后重开 T5 质量门。

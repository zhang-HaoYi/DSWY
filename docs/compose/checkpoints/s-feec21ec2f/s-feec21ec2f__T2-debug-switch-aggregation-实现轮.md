# T2-debug-switch-aggregation-实现轮

生成时间：2026-12-17T10:11:40.833Z
> 会话：s-feec21ec2f

## 本轮目标
T2 开关聚合：封死 rhi_debug_config.h 的 #ifndef RHI_DEBUG_ENABLE 覆盖口（外部 -D 改编译期 #error 提示走统一入口）；cmake/Variables.cmake 新增唯一入口 option MYLIB_DEBUG_LAYER（ON⇒全局 -DMYLIB_V3_PROFILE=1，接通 RHI_DEBUG_ENABLE==MYLIB_DEBUG_PROFILE==MYLIB_V3_PROFILE 派生链）；DEBUG_BUILD_TESTING 定义点上移；移除三处目标级 COMPILE_DEFS MYLIB_V3_PROFILE（ODR 清零，探针改走统一入口）；MYLIB_PERF_FENCE_STATS(1)/MYLIB_V3_E2E_PROFILE(0) 缺省口径统一登记；旁路开关统一映射表入手册；顺手修 debug 手册 Release/NDEBUG 基线表述。

## 变更文件
- cmake/Variables.cmake — 新增 option(MYLIB_DEBUG_LAYER OFF) 并在 ON 时 add_compile_definitions(MYLIB_V3_PROFILE=1) 全局下发（唯一入口，含 C3 纪律注释）；option(DEBUG_BUILD_TESTING) 定义点自 src/debug/CMakeLists.txt 上移至此；新增「调试/性能旁路开关缺省登记」节：set(MYLIB_PERF_FENCE_STATS "1" CACHE STRING)、set(MYLIB_V3_E2E_PROFILE "0" CACHE STRING)，规则=等于头文件缺省不下发、非缺省才 add_compile_definitions（避免与 examples run_yolov8_e2e 目标级 =1 重定义冲突），指向统一映射表
- CMakeLists.txt（根）— 配置日志增 mylib_log_config("调试层 MYLIB_DEBUG_LAYER" ...)（入口消费可见性证据）
- src/debug/CMakeLists.txt — 删除 option(DEBUG_BUILD_TESTING) 定义行（「定义点上移」的必要配套，范围清单外最小 1 处编辑，注释注明定义点已上移 Variables.cmake，消费逻辑不变）
- include/rhi/debug/rhi_debug_config.h — 删除 #ifndef RHI_DEBUG_ENABLE 覆盖口，改为 #ifdef RHI_DEBUG_ENABLE → #error「禁止外部覆盖：请走统一 cmake 入口 -DMYLIB_DEBUG_LAYER=ON…派生链严格相等」+ 无条件 #define RHI_DEBUG_ENABLE MYLIB_DEBUG_PROFILE（实际行 74-77）；头部注释同步为「覆盖口已封死（T2，C2）」
- include/mylib/debug_profile.h — 注释口径更新：删除「顶层 CMakeLists.txt 与 cmake/ 是禁区」过时表述，写明统一 CMake 通道=MYLIB_DEBUG_LAYER 经本头 MYLIB_V3_PROFILE 的 #ifndef 通道下发；入口 ON 时 FORCE=0 强制关不生效（二选一）；RHI_DEBUG_ENABLE 改为「无条件取自、外部 -D 已封死 #error」
- tests/ai/neural_network/CMakeLists.txt — 移除 test_v3_train_profile 的 COMPILE_DEFS MYLIB_V3_PROFILE=1（实际行 3388，块 3360-3395），注释块重写：开态改由统一入口提供、两 target 宏值恒同、#if 两态分支保证编译与断言
- tests/ai/neural_network/v3/probe/CMakeLists.txt — 移除 t10_pose_prof（原行 100）与 train_profile_probe（原行 251）两处 COMPILE_DEFS MYLIB_V3_PROFILE=1，两处注释改为「T2 起开态取证先 cmake -DMYLIB_DEBUG_LAYER=ON 配置再定向构建」；用户在途新增的 T8 探针块其余内容零触碰
- include/rhi/types.h — MYLIB_PERF_FENCE_STATS 注释补「缺省值已在 cmake/Variables.cmake 统一登记（口径唯一），旁路映射表见 docs/开发手册/rhi/debug/README.md」
- include/rhi/compute_shader.h — enable_debug_log（行 224）注释补「实例级、恒 false 起步、无环境变量通道、运行期赋 true；旁路登记见映射表」
- include/rhi/opengl/gl_command.h — RHI_GL_DISPATCH_DEBUG_LOG/RHI_GL_FULL_ERROR_CHECK/RHI_GL_LEGACY_ALL_BARRIERS 环境变量块注释补「不带 MYLIB 前缀的 RHI_* 旁路，全集登记见映射表」
- docs/开发手册/rhi/debug/README.md（新建，未跟踪）— rhi/debug 分支总览页（engine 样式）：分支职责、最小开始（两态 cmake 命令+预期日志）、派生链与覆盖口（含 #error 说明）、旁路开关统一映射表（17 行：入口/4 编译宏/FORCE/perf_timeline/PERF_PROFILE/FENCE_STATS/E2E_PROFILE/enable_debug_log/3 个 RHI_GL_* env/2 个 RHI_DESC_CACHE_* env/DEBUG_BUILD_TESTING/MYLIB_ENABLE_ASAN）、易错点 5 条、15 本分册索引
- docs/开发手册/rhi/debug/rhi_debug_config.md — §3 派生链改为「入口→#ifndef MYLIB_V3_PROFILE→严格派生→#ifdef/#error→无条件派生」并写明覆盖口封死；§8 新增 FAQ「外部 -DRHI_DEBUG_ENABLE 会怎样→编译期 #error」；页首交叉链接补映射表
- docs/开发手册/debug/README.md — §2.2 补 DEBUG_BUILD_TESTING 定义点上移说明 + 链接统一映射表；§2.4（原行 78）顺手修：「已知基线：Release（NDEBUG）下必失败」改为条件式「仅显式定义 NDEBUG（如 /DNDEBUG）时必失败；本仓 Release 不定义 NDEBUG，2026-12-17 实测 Release 7/7 通过」

## 关键决策
（无）

## 验证方式与结果
质量门逐条（均本轮实测）：① 覆盖口：grep rhi_debug_config.h 无 #ifndef RHI_DEBUG_ENABLE（仅 #ifdef 行 74 + #define 行 77）；探针 cl /std:c++20 /Zs /I include /DRHI_DEBUG_ENABLE=1 probe.cpp → fatal error C1189: #error: "RHI_DEBUG_ENABLE 禁止外部覆盖：请走统一 cmake 入口 -DMYLIB_DEBUG_LAYER=ON（cmake/Variables.cmake）；派生链 RHI_DEBUG_ENABLE == MYLIB_DEBUG_PROFILE == MYLIB_V3_PROFILE 必须严格相等"（exit 1，即预期报错）。② ODR：grep tests/**/CMakeLists.txt target_compile_definitions.*MYLIB_V3_PROFILE = 0 命中；宽口径 COMPILE_DEFS.*MYLIB_V3_PROFILE 仅剩 2 处说明性注释（tests/ai/neural_network/CMakeLists.txt:3367、v3/probe/CMakeLists.txt:237，均为「已按 T2 移除」表述）。③ 入口：build/CMakeCache.txt MYLIB_DEBUG_LAYER:BOOL=OFF、build/t2-on/CMakeCache.txt =ON；ON 树 build/t2-on/tests/rhi/test_rhi_debug_layer.vcxproj 的 PreprocessorDefinitions 实测含 MYLIB_V3_PROFILE=1；两态配置日志各打印「调试层 MYLIB_DEBUG_LAYER: OFF / ON」。④ 映射表：docs/开发手册/rhi/debug/README.md §4 共 17 行开关（enable_debug_log 恒 false、3 个 RHI_GL_* 无前缀 env 旁路、2 个 RHI_DESC_CACHE_* env 均在列）。⑤ 两态构建+ctest：OFF 态（build/，VS18 2026，Release）：cmake -S . -B build → exit 0；cmake --build build --config Release --target test_rhi test_debug → exit 0（29+4 目标全出）；ctest 同集合（-E test_rhi_buffer_pool，rhi 聚合 29 + debug 4 + misc 3）→ 34/35 passed，唯一失败 test_rhi_dx12 = 既有基线红（vector_add/grayscale_conversion X3000 (3,34)/(3,37)，CHANGELOG.md:560 红名单留档不修 + docs/rhi_dev_log.md:431-434 2026-08-24 裁定，签名逐字一致，与 T2 无关）。ON 态（build/t2-on，新树 + vcpkg 工具链首跑 + CMAKE_CXX_FLAGS* 清空与 build/ 对齐后）：cmake -S . -B build/t2-on -DCMAKE_TOOLCHAIN_FILE=E:/Environment/c++/vcpkg/scripts/buildsystems/vcpkg.cmake -DMYLIB_DEBUG_LAYER=ON -DMYLIB_BUILD_TESTS=ON → exit 0；cmake --build … --target test_rhi test_debug → exit 0；ctest 同集合 → 31/32 passed，唯一失败同 test_rhi_dx12 基线红；test_rhi_debug_layer（开态分支）、test_debug_test_sample/test_assert/test_stacktrace/test_symbol 全绿。附：ON 态首跑曾因新树默认 /DNDEBUG 使 test_debug_test_sample 死亡测试失败，对齐 flags 重建后转绿——恰为手册顺手修的条件式表述的实证。C1：git status 盘点，本轮改动=范围清单 12 文件 + src/debug/CMakeLists.txt（定义点上移配套）；未 git add/commit；examples/、src/AI/、include/parser/、docs/开发手册/ai/** 零触碰（其中 ai 手册与 tests/ai 多文件为用户基线在途改动，原样保留）。

## 未完成项
- tests/ai 聚合（test_ai 构建+ctest）未做：用户在途改动（src/AI operators/train_session/trainer、tests/ai 多文件）会污染归因，按派发口径跳过；直接影响面 test_v3_train_profile / test_v3_train_profile_off（本轮删除其 COMPILE_DEFS）未编译未跑，其两态 #if 分支设计上应两态皆绿，建议质量轮构建验证
- examples 聚合目标未在 T2 改动后重建（T1 质量轮 17:12 曾绿；T2 对 examples 相关头 compute_shader.h/gl_command.h/types.h 仅注释级改动），建议质量轮补构建
- Debug 配型两态未跑：本轮两态选 Release（Debug 缺省即开态，OFF/ON 同值测不出差异；且 t2-on 若做 Debug 属第三变量），debug 测试 Debug 态由 T1 轮已覆盖
- test_v3_train_profile 开/关差分覆盖弱化未专门验证：删目标级宏后单配置下两 target 宏值恒同（原「同配置内镜像开 vs 生产关」差分消失，差分转为跨配置），是否需补显式差分用例留 T4/质量轮裁定
- 「三宏相等」断言 CTest 用例未新增（方案归属 T4 不变量测试，非本轮质量门）
- 新配置树经验未入手册：ON 态建树必须首跑传 vcpkg 工具链且需清 CMAKE_CXX_FLAGS*（默认带 /DNDEBUG），本轮只记录在本检查点
- MYLIB_PERF_FENCE_STATS/MYLIB_V3_E2E_PROFILE 的 cmake 缓存缺省与头文件 #ifndef 缺省仅靠注释约定一致，无断言/grep 门钉住（质量轮可补 grep 核对）

## 遗留风险
- 并行竞争：用户 50 条基线改动持续在途，本轮全程未 add/commit/还原任何基线文件；build/（用户常用树）被重新配置装载新入口（缓存新增 MYLIB_DEBUG_LAYER:BOOL=OFF 与两个 STRING 缓存项，行为无变化），若用户并行构建会看到新缓存项
- build/t2-on 为本轮新建第二配置树（位于 build/ 下，被 .gitignore 的 build/ 忽略，不入库），占磁盘数 GB，留删由父会话裁定
- test_rhi_dx12 基线红在 OFF/ON 两态均复现（同签名 X3000）：质量轮若按「全绿」口径读会误判，须按 CHANGELOG 红名单口径（留档不修）解读
- ON 态全量开（MYLIB_V3_PROFILE=1 影响 src/AI 全部 v3 TU）本轮只由 test_rhi/test_debug 依赖面编译验证，AI 库本体在 ON 态未编译（test_ai 未建），存在 ON 态 AI TU 编译盲区
- t2-on 与 build/ 的唯一受控差异是 MYLIB_DEBUG_LAYER，但两树由不同次 configure 生成，依赖探测结果（Vulkan：两树均未找到并跳过，一致）如后续环境变化可能出现差异

## 下一步建议
T2 实现轮完成，建议质量轮：1) 独立复跑两态（build/ OFF、build/t2-on ON）构建+ctest，test_rhi_dx12 按红名单口径核对；2) 补 test_ai 与 examples 聚合构建（用户在途改动归因污染时只构建不跑并注明）；3) 按 T2 五条质量门+STANDARDS §7 逐条复核（含注释禁令 grep）；4) 裁定 test_v3_train_profile 差分覆盖是否在 T4 补用例；5) 确认 build/t2-on 去留。

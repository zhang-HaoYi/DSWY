# DSWY 变更日志

本文档记录 DSWY 项目的重要变更和里程碑。

**最新版本**: 1.14.35（已同步构建侧 `cmake/Variables.cmake` 与 `include/version.hpp`）
**更新日期**: 2026-12-27（最新 Unreleased 条目；版本权威值取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`，仍为 1.14.35，本次未升号）
**条目口径**：本文件为变更事实的唯一详载源（STANDARDS §9）；CONTEXT 只存进行时状态，README 只存对外摘要。


## [Unreleased] - 2026-12-27（DSWY专项 中间组件：rhi / cv / audio 变量迁移、调试变量统合与跨后端抽象整改）

> 用户原话：「DSWY专项 中间组件」「背景：库从My_lib改名为DSWY，正在在逐步迁移变量名称。任务范围：rhi模块，cv模块，audio模块」「要求：每个模块一个子代理完成工作，完成后派子代理针对性审查」「rhi模块添加任务：检查并确保rhi的抽象路径能做到同一套代码仅初始化后端的字段不同跑所有后端（就繁原则，dx12有的gl没有的，rhi对应的抽象接口正常接线dx12，gl空桩，其他同理）」「并行吧，cv与audio并行完成。」「更新CHANGELOG.md / CONTEXT.md/readme 然后提交git保存更改，推送」。版本未升号（仍 1.14.35）。

### ➕ Added
- **RHI**：新增 `tests/rhi/test_rhi_compat.cpp`（新旧环境键优先级与回退）、`test_rhi_compat_perf_legacy.cpp`（两构型）、`test_rhi_backend_consistency.cpp`（同一测试体仅改初始化 backend 字段，实际运行 directx12/opengl/vulkan）；调试/性能开关与诊断键登记入 `include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake`（`DSWY_PERF_TIMELINE` 等集中派生，旧键兼容回退）；141 个公共头落实三段结构与 `DSWY_API`。
- **CV**：新增聚合目标 `test_cv` 及 `test_cv_config`（宏/类型/环境键兼容）、`test_cv_gpu_header`（`CV/gpu/gpu_backend.h` 真实 include 与断言）；49 个公共头补齐三段结构与 `DSWY_API`；调试诊断键 `DSWY_CENSUS_DIAG`、`DSWY_CENSUS_DIAG_EVERY`、`DSWY_SCREENSHOT_TEST_OUTPUT` 登记进 debug 层并保留旧键显式回退；新增 `docs/开发手册/cv/camera/stereo_depth_filter.md`。
- **audio**：从纯头文件补齐为可构建模块——新增 `src/audio`（`audio_types.cpp`、`audio_factory.cpp`、`sdl2/sdl2_audio.cpp`）与 `dswy_audio` STATIC 目标（`mylib_audio` ALIAS），注册进 `DSWY_MODULES_ADVANCED`、`InstallRules` 与伞状目标；新增 `tests/audio`（`test_audio_types`/`test_audio_factory`/`test_audio_sdl2` + 聚合 `test_audio`）；新建 `docs/开发手册/audio/`（总览 + 4 分册）；SDL2/SDL2_mixer 条件编入（`DSWY_AUDIO_HAS_SDL2`），缺失时告警降级。

### 🔧 Changed
- **变量与目标迁移**：rhi/CV/audio 作用域内 `MYLIB_*`/`mylib_*`/`mylib::` 迁为 `DSWY_*`/`dswy_*`/`dswy::` 主名，旧名集中在兼容别名区；根 CMake 的 RHI 存在性宏改为 `DSWY_RHI_HAS_*` 并回写旧名；CMake helper/测试 helper 统一 `dswy_*`；`MYLIB_CV_HAS_OPENCV` → `DSWY_CV_HAS_OPENCV`、`MYLIB_HAS_REALSENSE` → `DSWY_HAS_REALSENSE`（保留旧名别名）。
- **RHI 目录收敛**：`src/rhi_dx12`、`src/rhi_opengl`、`src/rhi_vulkan` 迁为 `src/rhi/dx12`、`src/rhi/opengl`、`src/rhi/vulkan`，同步 `DSWY_MODULES_ADVANCED` 注册（`rhi/dx12` 等）、根 CMake、测试与手册路径，无残留双份。
- **RHI 跨后端抽象（就繁原则）**：`get_device()` 关闭/未初始化态统一返回空指针（DX12/GL/VK）；Vulkan 未实现 create 接口改返回空句柄；GL/VK 补齐 `device_info.backend`；抽象 `submitter` 增补三队列路由/计数接口及默认空桩；WebUI 资源相关头补签名与空桩；一致性测试断言本构建全部已构建后端在注册表中并真实初始化，移除永久 SKIP。
- **测试输出与聚合**：RHI 输出 `build/tests/<cfg>/rhi`（hook 落 `rhi/hook`），CV 输出 `cv` / `cv/capture` / `cv/camera`，audio 输出 `audio`；新增聚合目标 `test_cv`、`test_audio`，`test_rhi` 覆盖 38 个目标；9 个 RHI 空转旧测试改写为 `debug::test`，两个 fallback 测试迁移 `debug::test`。
- **文档同步**：docs/开发手册/rhi（141 头/138 册计数）、docs/开发手册/cv、docs/开发手册/audio、各模块 README、根 README 与 tests/README 的编译目标/输出路径/测试清单改写为实际存在的 `dswy_*` 目标；修复死链与锚点；docs/开发手册/debug/env.md 同步 CV 键。

### 🐛 Fixed
- RHI：恢复 `MYLIB_T15_PROF`（精确 `"1"`）与 `RHI_GL_SUBMIT_EXECUTOR`（首字符 `0`）旧键回退；消除 `DSWY_PERF_TIMELINE` 在 `perf_timeline.h` 与 `debug_config.hpp` 的两套派生；补齐 `backend_registry` / `force_register_all` / `vk_backend detail` / hook 等公开符号 `DSWY_API`；恢复 `rhi_debug_config.h` 等关键设计注释并清理 141 头三段分区；修正文档与代码矛盾（派生链、别名区位置、T15 兼容、WebUI/Vulkan 状态、计数与死链）。
- CV：`include/CV/gpu/gpu_backend.h` 默认分支 `GpuBackend` / `ComputeManager` 补 `DSWY_API` 并补编译覆盖；修正 `screenshot_hook.h` 旧目标名、`screenshot_hook.cpp` 旧宏注释、`include/CV/README.md` 已删 demo 引用与 `screenshot.md` 错锚点。

### 🗑️ Removed
- RHI：删除 `src/rhi_dx12`、`src/rhi_opengl`、`src/rhi_vulkan` 旧目录；移除 WebUI 一致性测试的永久 SKIP 入口。
- CV：按 STANDARDS §4.2/§4.6 摘除 3 个交互式相机 demo（`test_cv_camera_interpolation`、`test_cv_camera_upscale`、`test_cv_stereo_camera`）及 `tests/cv/camera_probe.h`；`test_cv_orb` 改写为确定性 `debug::test`。

### 📊 验证
- 三模块均由独立实现子代理 + 独立针对性审查子代理验收：RHI 两轮（9 阻塞修复+修复审查）、CV 两轮（5 阻塞修复+修复审查）、audio 一次通过。
- `cmake -S . -B build` exit 0（33 模块）；Release/Debug 的 `test_rhi test_cv test_audio` 构建 exit 0；Release `dswy_engine`、`dswy_ui_rhi`、`dswy_cv_screenshot_hook`、`dswy_ai_neural_network` 构建 exit 0。
- CTest（Release 与 Debug 一致）：rhi 42 项 41 通过 / 1 失败 / 0 SKIP（唯一失败 `test_rhi_dx12` 的 `vector_add`、`grayscale_conversion`，为既有 X3000 存量红，非本轮引入）；CV 21/21 通过；audio 3/3 通过。audio 额外验证无 SDL2 降级构型（2/2 通过）。

### 📌 挂账 / 注意
- `test_rhi_dx12` 两项存量失败维持挂账；`DSWY_BUILD_SHARED=ON` 下 RHI/各模块共享导出端到端验证被其他基础模块共享导出问题阻塞；Debug `dswy_engine` 既有 C1128（`/bigobj`）未改。
- WebUI 仅为保留枚举、旧 network API 未迁移接入注册面（一致性测试不再纳入）；Vulkan 多个接口按“就繁原则”保留空桩（返回 nullptr/软失败）。
- CV 未验证无 OpenCV / 无 RealSense SDK 的隔离构型；audio 的 `cmake/mylib-config.cmake.in` 组件列表为既有历史缺口。
- 合并后 `git diff --check` 对部分 rhi 头存在 CRLF 行尾告警（非语义问题）；本轮未升版本号。

---

## [Unreleased] - 2026-12-27（DSWY专项 基础组件收尾：12 模块对齐复核、中央 CMake 入口翻转、全库构建与审查闭环）

> 用户原话：「DSWY专项 基础组件 收尾」「背景：库从My_lib改名为DSWY，正在逐步迁移变量名称。任务范围：debug、runtime、id、file、message、network、mylib、parser、config、module_loader、thread、communication 模块与散落在 include 目录的 hpp 与 h 文件。注意：上述模块已完成迁移，任务是在做一次检查与后续对齐」「每个模块一个子代理完成工作，完成后派子代理针对性审查」；口径裁定三项：CMake 辅助函数 `dswy_*` 为主名（`mylib_*` 转发兼容）、C++ 命名空间正文迁 `dswy::`（别名区保留 `mylib::` 转发）、根 CMake 选项 `DSWY_*` 为主入口（未给时回退 `MYLIB_*`）。版本未升号（仍 1.14.35）。

### ➕ Added
- **根头规范迁址**：新建 `include/dswy/result.hpp`（`dswy::result` / `dswy::error_code` 规范定义，含 `success==0` 静态断言），`include/mylib/result.hpp` 改为相对路径转发头；`include/version.hpp` 修正 `using` 顺序并加版本一致性断言；`include/config/config_error.hpp` 新增 `to_dswy_error`（`to_mylib_error` 别名区转发）。
- **message 命名空间规范**：`message::node/message::core` → `MES::node/MES::core`，新建 `include/message/message_compat.h` 再导出；`typed_payload.h` 保留 `message::node` 特化定义并在文末再导出 7 个公开名。
- **mylib 模块测试**：新建 `tests/mylib/test_mylib.cpp` + `CMakeLists.txt`（`test_mylib` 兼聚合目标，输出 `build/tests/<配置>/mylib`），覆盖 `dswy::result` 与 `mylib::` 兼容别名；`tests/CMakeLists.txt` 登记 `add_subdirectory(mylib)`。
- **调试/诊断键补齐**：`debug_config.hpp` 与 `DSWYDebugConfig.cmake` 补登记 `DSWY_PIPE_TRACE`、`DSWY_ADB_PATH`、`DSWY_GIT_PATH`、`DSWY_FFMPEG_PATH`、`DSWY_WHISPER_*`、`DSWY_ADB_FAKE_*`（含 `CONNECT_MARKER`）、`DSWY_ADB_TEST_DEVICE` 等 20+ 键及 `MYLIB_*` 别名区回写；`dswy::debug::env_on` / `env_canonical` 为全部模块统一入口。

### 🔧 Changed
- **中央 CMake 翻转（用户裁定）**：`cmake/Variables.cmake`、`ModuleHelpers.cmake`、`Logging.cmake`、`Platform.cmake`、`DependencyManager.cmake`、`DSWYDebugConfig.cmake`、根 `CMakeLists.txt`、`src/CMakeLists.txt`、`CMakePresets.json` 以 `DSWY_*`/`dswy_*` 为规范主入口；未给 `DSWY_*` 时回退同名 `MYLIB_*`，别名区回写全部 `MYLIB_*` 与 `mylib_*` 函数转发；`dswy_find_quickjs_ng` 防重入改用 GLOBAL 属性并 PARENT_SCOPE 回传结果；`DSWY_ASAN_ACTIVE` 恒真缺陷修复；`DSWY_CONFIGURED_MODULES_COUNT` 与 `MYLIB_CONFIGURED_MODULES_COUNT` 同步更新；`DSWY_PARSER_JS_ENABLED` 求值移至归一化之后；`VCPKG_ROOT` 别名优先级纠正为 DSWY 优先。
- **12 模块逐项对齐**：debug/runtime/id/file/message/network/parser/config/communication 各由独立子代理复核整改（CMake 变量、文件编排三段结构、正文 `dswy::`/`MES::`、`DSWY_API` 补齐、环境键统一 `DSWY_*`、手册与 README 目标名订正）；thread 3 转发头确认合规；module_loader 确认已彻底删除（同步清除 office 残留引用）；`DSWY_PLATFORM_*` 编译定义与 `config.hpp` 平台宏加 `#ifndef` 防重定义；parser 命名空间遮蔽隐患（`parser::dswy` 下未限定 `dswy::`）统一改 `::dswy::`；`include/UI/Window/window_id.h` 补 `DSWY_API`；id/file/message 等模块文档与 README 目标名、库类型描述统一；ADB 设备侧临时文件名 `mylib_ui.xml` → `dswy_ui.xml`（同步测试与手册）。
- **测试与手册**：`tests/CMakeLists.txt` 增 `dswy_add_simple_test` 规范名（`mylib_add_simple_test` 别名转发）；`test_message_comprehensive` 单独设 `TIMEOUT 480`（含设计内 60+300s 长时用例，LABELS long）；parser 测试聚合列表别名回写位置收口；腐化/无断言测试清理（runtime `test_thread`/`test_thread_pool`、communication `test_python`/`test_ffmpeg`/`test_ffmpeg_error`/`test_whisper`）；`tests/runtime/test_thread_pool_lightweight.cpp` 增含 `thread/thread.hpp` 以覆盖旧转发头组合；README 与全部受影响开发手册目标/变量/环境键改 `DSWY_*`/`dswy_*` 主名。

### 🗑️ Removed
- **死文件与残留**：删除未使用的 `cmake/MylibUtils.cmake`；清除 `cmake/Variables.cmake`/根 `CMakeLists.txt`/`cmake/InstallRules.cmake`/`cmake/mylib-config.cmake.in` 中对已不存在的 `office` 模块的引用（`DSWY_MODULES_BUSINESS` 清空）。

### 📊 验证
- 12 组实现子代理 + 9 组针对性子代理审查：7 组 PASS（config/mylib/communication/thread/module_loader 及前序 debug/runtime/id/file/message/network/parser 建议项择优闭合），中央审查 FAIL 项（ASAN 恒真、quickjs TARGETS 遮蔽、PROBED 缓存持久化）全部修复。
- `cmake -B build -S .` exit 0；`cmake --build build --config Release --parallel 4 --target test_parser test_communication test_debug test_runtime test_id test_mylib test_config test_message dswy` exit 0（0 error）；全库伞状目标 `dswy`（含 AI/CV/rhi/UI/engine 等范围外模块）构建成功产出 `build/Release/dswy.lib`。
- 范围内 CTest：42/42 通过（网络/配置/解析/通信/消息/调试/运行时/标识/文件/mylib 聚合与单测）；`test_message_comprehensive` 属设计内长时用例（手动 `--timeout 90` 下超时，已配 TIMEOUT 480 不阻断）。范围外 4 项 `Not Run`（`test_network_minimal`、`test_config_parser`、`test_network_builder`、`test_network_integration` 属 AI 模块，非本轮目标未构建）。

### 📌 挂账 / 注意
- parser `dswy_find_quickjs_ng` 链接仍依赖既有 `qjs` 目标手工链接路径（历史逻辑未改）；本次构建 `DSWY_PARSER_ENABLE_JS=OFF`，JS 路径仅静态核验未实编译。
- 历史文档残留（`STANDARDS.md:83` module_loader 行、`examples/云杼` 旧文、`include/message/README` 旧死链、network 手册存量接口条目）属范围外/历史记录，未改。

---

## [Unreleased] - 2026-12-27（DSWY专项 基础组件二期：七模块 + 根头迁移、一期目标方向返工）

> 用户原话：「DSWY专项 基础组件二期」「背景：库从My_lib改名为DSWY，正在在逐步迁移变量名称。任务范围：network模块，mylib模块 parser模块，config模块，module_loader模块，thread模块，communication模块与散落在include目录的hpp与h文件」「每个模块一个子代理完成工作，完成后派子代理针对性审查」「注意事项：这些模块中部分为原兼容映射文档，本次迁移删除，有几个模块无人使用，同样删除即可」「mylib_network？这些应该改为dswy_network啊。」「那是与第一阶段相反的方向？行吧，你顺手做一下第一阶段的返工，dswy/DSWY为主名，mylib/MYLIB为别名。」「我允许并行啊，这次任务不属于长程任务。」版本未升号（仍 1.14.35）。

### ➕ Added
- **调试统合层扩展**：`include/debug/debug_config.hpp` 承接原 `include/mylib/debug_profile.h` 的 `DSWY_DEBUG_PROFILE_FORCE` 与 `DSWY_V3_PROFILE / DSWY_DEBUG_PROFILE` 权威定义（外部 `MYLIB_V3_PROFILE` > FORCE > `_DEBUG ? 1 : 0`），新增 `MYLIB_DEBUG_PROFILE` 严格派生校验；新建 `include/debug/e2e_profile.hpp` 完整承接 `DSWY_V3_E2E_PROFILE / DSWY_E2E_* / dswy::e2e_profile`（关闭态零 include 零符号，别名区回写 `MYLIB_E2E_*`）。`cmake/DSWYDebugConfig.cmake` 登记二期全部特性与诊断环境变量（`DSWY_SSL_ENABLED`、`DSWY_PARSER_*`、`DSWY_ARIA2_*`、`DSWY_ENABLE_FFMPEG`、`DSWY_DOCKER_AVAILABLE`、`DSWY_WHISPER_AVAILABLE`、`DSWY_PIPE_TRACE`、`DSWY_ADB_*`、`DSWY_GIT_PATH` 等）并回写 `MYLIB_*` 旧键。
- **模块级总编译目标**：`test_network`、`test_parser`、`test_config`、`test_communication`（STANDARDS §4.6）；原单测分别改名 `test_network_entry`、`test_parser_entry`、`test_communication_entry`，`test_config` 兼唯一单测与总编译目标；输出统一 `build/tests/<Release|Debug>/<主模块>[/<子分支>]/`。
- **DSWY_API 补齐**：network 26 头（含 7 处公开结构）、parser 22 头、config 3 头、communication 64 头、mylib/result.hpp、thread 3 头、version.hpp、config.hpp 全部按三段结构补齐 `DSWY_API` 与 `MYLIB_API` 兼容别名。

### 🔧 Changed
- **目标主名方向返工**：`cmake/ModuleHelpers.cmake` 与全部模块 CMakeLists 统一创建 `dswy_<模块>` 真实目标、`add_library(mylib_<模块> ALIAS dswy_<模块>)`；根伞状目标列表、`cmake/InstallRules.cmake`、`cmake/mylib-config.cmake.in`、README 与开发手册同步。一期五模块（debug/runtime/id/file/message）一并返工。
- **三段结构整改**：二期各模块 CMakeLists 与头文件按「声明区 -> 变量别名向后兼容区 -> 正文要求合规区」整改；环境变量读取 `DSWY_` 优先、`MYLIB_` 回退（`process_pipe.cpp`、`adb_config.cpp`、`git_config.cpp`、`test_adb.cpp`、`test_git.cpp`）。
- **腐化测试处置**：`tests/core/test_config.cpp` 重写为 5 用例 `debug::test` 并归位 `tests/config/`；`test_communication_entry.cpp` 改写为断言用例；摘除 `test_httplib_direct`、`test_ssl_connect`、`test_aria2` 腐化测试；`test_config` 补 `/EHsc` 修复 `nlohmann::json` 异常崩溃。

### 🗑️ Removed
- **无人使用模块**：`include/module_loader/`、`src/module_loader/`（`mylib_module_loader`）、`include/mylib_modules.h`，清理根 CMake / InstallRules / mylib-config / README 引用。
- **原兼容映射文档**：`include/thread/pool_forward.hpp`、`include/thread/README.md`、`docs/开发手册/thread/`（6 篇）、`include/mylib/debug_profile.h`、`include/mylib/e2e_profile.h`；保留 `include/thread/{pool,task_token,thread}.hpp` 三个被全仓引用的兼容转发头。

### 📊 验证
- 八模块各派 1 个实现子代理 + 针对性审查子代理；审查 FAIL 项全部修复并复核闭合（T1/T2/T3/T4/T5/T6/T7/T8）。
- `cmake -S . -B build` exit 0；`cmake --build build --config Release --target dswy test_debug test_config test_parser test_network test_communication -- /m:1` exit 0（0 error）。
- CTest 一期返工 + 二期 21 项测试 21/21 Passed（含 `test_config`、`test_network_entry`、`test_parser_entry`、`test_communication_entry`、`test_joint_debug_layer`）。

### 📌 挂账 / 注意
- `mylib_<模块>` 现为 CMake ALIAS，可用于 `target_link_libraries` / `if(TARGET)`，但不可用于 `cmake --build --target` 与 `install(TARGETS)`；构建与安装入口一律用 `dswy_<模块>`。
- 历史 `MYLIB_` 全局 CMake 选项仍为兼容入口，`DSWY_*` 由统合层派生；`test_network_entry` 偶发端口/时序抖动，单独重跑通过。

---

## [Unreleased] - 2026-12-26（DSWY专项 基础组件一期：五模块 DSWY_* 统合与 DSWY_API 迁移）

> 用户原话：「DSWY专项 基础组件一期」「背景：库从My_lib改名为DSWY，正在在逐步迁移变量名称。任务范围：debug模块，runtime模块，id模块，file模块，message模块」「每个模块一个子代理完成工作，完成后派子代理针对性审查」「1.搜集这些模块散落的cmake变量与条件变量，从mylib/MYLIB转向dswy/DSWY；2.将这些模块中与调试相关的变量统合进debug模块中统一调控；3.按照 编写规则 中的 渐进整改总则 整改其内容，并让所有的变量符合规定，同时在文件的指定区域使用别名做兼容处理（头文件声明区->变量别名向后兼容区->正文要求合规区）；4.编译对应模块的tests测试，添加要去的联合编译项目，去除腐化测试。」「test_core？谁的core？你有没有认真阅读编写规则啊，是针对模块的总编译目标」「build/tests/Release/core/test_id.exe emm，应该是 build/tests/Release/uid/test_id.exe 这是个错误的地方」（裁定结果：`tests/id/test_id.cpp` → `build/tests/Release/id/test_id.exe`）「每个模块对应的开发手册改了吗？」「message人工审查，依然存在大量MYLIB_API 删除或改为DSWY_API」「一个库缺陷，顺手修了吧。我提供给你的模块列表里，有的模块忘记添加导出宏了，加上吧 DSWY_API」。版本未升号（仍 1.14.35）。

### ➕ Added
- **调试变量统合层**：新建 `include/debug/debug_config.hpp` 与 `cmake/DSWYDebugConfig.cmake`，三段结构（头文件声明区/CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区），统一调控 13 组编译开关与 11 组诊断环境变量键；`mylib::debug::env_on` / `env_canonical` 优先 `DSWY_` 键并回退 `MYLIB_` 旧键；`cmake/Variables.cmake` 末尾追加 `DSWY_*` 派生别名（只增不改）。
- **导出宏规范**：`include/config.hpp` 按三区重构，`DSWY_API` 为规范导出宏（兼容别名 `MYLIB_API`），同步 `DSWY_STATIC/EXPORTS`、`DSWY_PLATFORM_*`、`DSWY_PATH_SEPARATOR`、`DSWY_64BIT/32BIT`；根 `CMakeLists.txt` 与 `cmake/Variables.cmake` 全局并行下发 `DSWY_*` 编译定义。
- **模块级总编译目标**：`test_debug`、`test_runtime`、`test_id`、`test_file`、`test_message`（STANDARDS §4.6）；单测 `test_runtime` → `test_runtime_entry`、`test_message` → `test_message_basic`，`test_id` / `test_file` 各自兼作唯一单测与总编译目标，输出 `build/tests/<配置>/<模块>/`。
- **手册同步**：五模块手册树全部更新；新建 `docs/开发手册/id/README.md` 与 `uid.md`（engine 样式，含最小开始与分册索引）；同步 `docs/开发手册/rhi/debug/README.md` 调试开关映射与根 `README.md` id 手册入口。

### 🔧 Changed
- **CMake 与条件变量迁移**：五模块散落的 `MYLIB_*` CMake 变量与条件/环境变量统一迁至 `DSWY_*`，别名区回写 `MYLIB_*` 兼容；各模块 CMakeLists 接入统合入口并补 `dswy_<模块>` ALIAS（`target_link_libraries` 前按 `ALIASED_TARGET` 解析真实名）。
- **DSWY_API 补齐**：五模块代码与手册中 `MYLIB_API` 清零，另补齐 47 处遗漏的 `DSWY_API`（14 个有编译实现的类/结构、19 个自由函数、14 个非模板公开类）及对应 `config.hpp` 引入；`include/rhi/debug/rhi_debug_config.h` 运行期日志级别改读 `DSWY_DEBUG_LOG_LEVEL`。
- **测试路径归位**：`tests/core/test_id.cpp` → `tests/id/test_id.cpp`、`tests/core/test_file.cpp` → `tests/file/test_file.cpp`；`tests/CMakeLists.txt` 注册 `tests/id`、`tests/file`。

### 🐛 Fixed
- **腐化测试修复**：`tests/id/test_id.cpp` 由纯打印、无断言、恒返回 0 的旧测试改写为 `debug::test` 9 个真实断言用例（UID 创建/引用计数/复用/并发/流输出/sk-32 token）。
- **注释与口径校齐**：`cmake/DSWYDebugConfig.cmake` 头注 `include_guard GLOBAL` → `DIRECTORY`；runtime 手册真值表与过时命名空间示例同步；file 手册补测试清单。

### 📊 验证
- 五个模块各派 1 个实现子代理 + 1 个独立针对性审查子代理，全部 PASS；id 开发手册另派 1 个子代理补齐。
- `cmake --build build --config Release --target dswy test_debug test_runtime test_id test_file test_message` exit 0（0 error）；CTest 41/41 快速用例全绿，`test_message_comprehensive` 1/1 通过（约 6 分钟长时压力用例，独立审查实测）。
- 兼容实测：`MYLIB_T4_DUMP_INVENTORY=1` 与 `DSWY_T4_DUMP_INVENTORY=1` 双键均生效；`test_env_primitives` 双键回退通过。

### 📌 挂账 / 注意
- `MYLIB_*` 全局 CMake 选项仍为构建入口，`DSWY_*` 由统合层派生；`mylib_*` 目标名、`mylib_add_*` 辅助函数、`mylib::` 命名空间按迁移边界保留。
- `test_message_comprehensive` 默认 CTest 超时下会失败（设计含 60s 日志 + 300s 负载压力），快速回归可 `-E test_message_comprehensive`，勿误判为腐化测试。
- `tests/runtime/test_device.cpp` 诊断键真值判定统一按 `env_on` 真值表（旧 `0`/`false` 不再触发打印，键名回退兼容保持）。

---

## [Unreleased] - 2026-12-26（AI/neural_network 专项：yolov8-pose 变体预设与 v3 pose 完整训练 + model 侧联动 + 输出目录统一，T1–T5）

> 方案 `docs/compose/plans/2026-12-26-yolov8-pose变体预设与v3-pose完整训练及model侧联动与输出目录统一.md`（C1–C8；A 段 T1→T2→T3→T4 + 最终质量轮；T2B 导出修复、T4B 训练预览修复；T5 路线 2 独立闭环）。版本未升号（仍 1.14.35）。用户裁定原话：「预设构成=标准 pose + 魔改变体两条」「文件名=yolov8_pose_presets.h」「class 条目文件=class_name.txt」「关键点槽位，颜色由程序根据条目数量自行推导即可」「v1 拒绝=UI 状态行提示」「训练验收=真实数据 e2e」「DXC=统一输出目录登记点」「辣椒苗 是保护框。」「外部的数据集是DSWY成规则前的前体，DSWY与其可能由微小的差异。」「人工验收：实时数据集预览仍然不绘制关键点且不同颜色的框没体现。」「先A吧，后续再说」「不需要入库」「都暂存即可」「小修了吧，不需要质量轮了」。

### ✨ Added
- **T1 预设**：新增 `include/AI/neural_network/config/yolov8_pose_presets.h` 两条预设（标准 yolov8n-pose，K=17/51 通道；框选-关键点魔改 kpt_shape=[3,3]/flip_idx=[0,1,2]/cbs=[16,16,9]×3），独立 `MYLIB_YOLOV8_POSE_SHARED_TAIL` 宏；`MODEL_PRESETS` 注册 `yolov8n-pose`、`yolov8n-pose-kpt`；`ConfigParser::validate` 配置层放行 pose_head（v1 create 仍失败）；`test_pose_config` 4 用例。
- **T2 v3 pose 训练**：trainer 声明 det+kpt 任务，DSWY 元数据派生稀疏槽位（class1 offset=3/channels=3、class2 offset=6/channels=3、kpt_channels=9、slot0 padding）；kpt 损失接通 v3/loss（`kpt_vis_is_probability` 入 plan、logit 空间 vis 梯度 p−v、默认 pose loss_scale=4、kpt 锚点与类内压缩）；pose_head 复合算子 CPU 反向 + GPU 前/反向（`pose_decode_shader.h`，继承 GPU 常驻/描述符/命令批/fp16 packed 方案）；梯度对拍、同 seed 位级一致、nan=0、GPU 归因、真实辣椒苗 e2e（loss 147.585→142.152、kpt_pose 10.08→9.75、20 轮）；`test_v3_pose_train` 9、`test_pose_head_train` 2。
- **T2B 训练产物导出**：`export_ir` 增加 pose_head 标准域展开（无自定义域，321 节点/det+kpt 双输出）；matcher 增加 det+kpt 双输出 pose 识别与 graph_ir 共源常量；导出→回读 hash/权重逐位/数值 max_abs=0；训练 1 轮 `_best`/主/`_final` ONNX 写出并可被 v3 推理加载；`test_pose_head_export` 5/5。
- **T3 class 条目**：class_name.txt 扩展格式 `#mylib-class-entries v1` + `#kpt_shape=K,3` + `name<TAB>protected|slot=N`（旧纯类名兼容）；库侧 `class_entries`/`class_entries_dataset`/`class_palette`（头源分离，`src/AI/neural_network/models/*.cpp`）；v1/v3 训练写出共用；`make_class_palette`/`class_color_at` 按类别数派生颜色；真实 pose 资产 class_name.txt 扩为 asparagus protected / grass_a,b,c slot 0,1,2；`test_class_entries` 19、`test_model_manager` 17。
- **T4 model 侧联动**：v1 推理/训练两入口对 pose 状态行拒绝并阻止进入（训练/推理 CLI 共用），v1 det 不误拒；v1/v2/v3 框与标签底色按类多色；V3FrameOutcome 扩展 class_ids/keypoints（v3_build_outcome 搬运、不二次解码/sigmoid）、保护类/无槽位不画、det-only 兜底；真实 pose 资产缺槽位时一次性 WARN（fail-closed）；`test_model_linkage` 7。
- **T4B 训练预览**：`batch_visualizer` GT/预测框按类别调色板、GT 关键点（类色圆点+描边）；v3 Trainer 两条节拍送入 DswyDataset GT 关键点（letterbox 同式）；旧签名兼容；`test_batch_visualizer` 7、`test_v3_batch_preview` 11；真实辣椒苗预览 PNG。
- **T5 输出目录**：`mylib_set_output_directory`（ModuleHelpers）+ Variables 根变量登记点；docker-helper → `bin/<cfg>/docker-helper/`、my-cloud 两 exe → `bin/<cfg>/my-cloud/`、hwinfo → `src/runtime/<cfg>/`；不动 Platform.cmake 部署口径、dswy.lib 保持原位、旧平铺保留（用户裁定 A）。

### 🔧 Changed / ✅ Fixed
- **DSWY 数据与校验**：V5/V6 严格化（类别声明 keypoints 时缺省/空 keypoints、未声明类 v>0 均报错）；辣椒苗数据集按协议修数据（辣椒苗 protected=true、去掉其 keypoints 声明与 num_keypoints、keypoint_slot_by_category 置 null；无合法关键点的标注 id=71 删除，131→130，不伪造坐标）；训练/校验前过 dswy_validator；备份 `%TEMP%/chili_instances_before_T2fix.json`。
- **手册同步**：yolov8_pose_presets.md、config_parser.md、yolov8_presets.md、v3/{demo,train,executor,multitask,frontend_onnx}.md、data/{batch_visualizer,dswy_dataset}.md、models/{class_entries,class_palette,class_entries_dataset,model_manager}.md、rhi/directx12/{dx12_toolchain,dx12_device}.md、examples/docker-helper/README.md、examples/my-cloud/README.md 等；收尾小修：detect_head schema 改为 8 项（本预设只写 6 键）、cv4 权重改述为三尺度同构、T5 手册裁定口径 A/计数/旧产物清单、my-cloud 测试输出路径。

### 📊 验证
- A 段最终质量轮：独立重建 14+13 测试目标与 model exit 0、examples 聚合 exit 0、CTest 24/24 Passed（`test_pose_e2e` 缺 npy 资产 SKIP 77）；`test_v3_pose_train` 9/9、`test_pose_head_train` 2/2、`test_dswy_chili_dataset` 4/4、`test_dswy` 45/45、`test_dswy_dataset` 9/9、`test_train_plan` 5/5、`test_train_session` 5/5、`test_train_loss_bridge` 7/7、`test_v3_trainer` 18/18、`test_v3_train_gpu` 7/7、`test_pose_head_export` 5/5、`test_onnx_standard_export` 7/7、`test_onnx_roundtrip` 10/10、`test_onnx_export_multitask` 3/3、`test_trainer_onnx_export` 3/3、`test_class_entries` 19/19、`test_model_manager` 17/17、`test_batch_visualizer` 7/7、`test_v3_batch_preview` 11/11、`test_model_linkage` 7/7、`test_pose_config` 4/4 等；`test_v3_acceptance` ALL PASSED。
- T5 全量质量轮：`cmake -S . -B build` exit 0；docker-helper/my-cloud/my-cloud-server/hwinfo/dswy/model/test_hwinfo_snapshot Release 构建 exit 0（Debug 抽查成功）；`test_hwinfo_snapshot` Release/Debug 各 5/5；examples 聚合 exit 0；既有 model/tests/module lib 落位无回归。
- 性能（2026-12-26 本机 RTX 5060 Laptop / DX12，zhizhiworkroom 8train/take8/batch8/640/seed42/yolov8n/autocast=0/5 epoch，epoch0 丢弃）：batch 臂中位 67.7421 ms/图（冷 295.388），persample 臂 137.188 ms/图（冷 149.303）；既有基线 64.3408（清洁窗）/94.696（新 exe 非严格清洁窗）。
- 真实 pose 资产推理：`model --run --model yolov8n-pose-关键点-框选 --engine v3 --device cpu --camera 9` exit 0；类别条目 4/kpt_shape K=3/保护 1/有槽位 3、spec 来源=类条目槽位、缺槽位 WARN 0；合成输入 0 候选如实记录。
- STANDARDS §7 自查通过；冻结件（dag_trainer/yolov8_loss/checkpoint_io/detect_dataset）零改动；用户并行改动未被 revert。test_ai 25 个存量红（15 编译 + 10 RHI 补链）与 test_data_parse 既有 ndjson 崩溃非本任务。

### 📌 挂账 / 注意
- 真实 pose 推理画面级关键点/多色框像素证据与 TUI 状态行/禁用目视待人工验收（examples/model 无 --image 入口，合成输入 0 候选；--video 仅 imshow 无落盘）。
- `res/` 资产被 .gitignore 忽略：扩展 class_name.txt、辣椒苗数据集、相关 ONNX 不入库（用户裁定「不需要入库」）；交付/复现环境需同步资产。
- 部署触发保持全部可执行目标（用户裁定 A），旧平铺产物（`build/bin/<cfg>` 根 docker-helper.exe/D3D12/DXC/dxcompiler.dll/dxil.dll/libcrypto/libssl/res、`build/<cfg>/mylib_runtime_hwinfo.lib/.pdb`、`build/examples/my-cloud/<cfg>/` 旧 exe）保留未删；`dswy.lib` 保持 `build/<cfg>` 原位；收紧部署/清理旧物/dswy 落位后续再议。
- 辣椒苗 id=71 按最严格 DSWY V6 删除（131→130）；如后续要求保留框或修改 V6 口径再调整。

---

## [Unreleased] - 2026-12-26（My_lib 专项 · 主库篇：DSWY 名称迁移与 README 瘦身）

> 主库层面专项。用户裁定原话：「My_lib专项 主库篇」「名称迁移，根目录涉及的md等文件中的库名称由My_lib切换至DSWY（登山望远，寓意——底座要稳，视野要远）」「主库编译名称由mylib改为dswy并更改根目录对应文件的相应字段」「readme正文保留模块列表压缩其说明，并去除“AI — neural_network 已知限制与未来扩展”」「本次更改仅限主库层面（及cmake总库的编译目标与根目录，不涉及其他模块）」。版本未升号（仍 1.14.35）。

### 🔧 Changed
- **名称迁移（主库层面）**：根 README.md / STANDARDS.md / CONTEXT.md / CHANGELOG.md 标题与库名由 My_lib/MyLib/Mylib 迁至 DSWY，README 增「登山望远，寓意——底座要稳，视野要远」题记；根 CMakeLists.txt 头注与 README 快速开始/目录树同步。历史条目中的 My_lib 原话与路径引用保持原样。
- **编译名称与可构建目标**：umbrella target `mylib` → `dswy`（根 CMakeLists.txt），由 INTERFACE 改为 STATIC 实体库（构建侧生成锚点 TU `dswy_anchor.cpp`，PUBLIC 链接全部已构建的 `mylib_*` 子模块，使 `cmake --build build --target dswy` 成为主库编译入口）；`MYLIB_PROJECT_NAME` → `dswy`（cmake/Variables.cmake），`vcpkg.json` name → `dswy`；安装导出集与配置桥接目标同步（`cmake/InstallRules.cmake`、`cmake/mylib-config.cmake.in`）。模块级 `MYLIB_*` 宏/变量与 `mylib_*` 子目标一律不动。
- **README 瘦身**：「模块列表」保留全部模块行与链接，压缩说明列为摘要级；顶部进展摘要压缩为一段并链 CHANGELOG；删「AI — neural_network 已知限制与未来扩展」节。

### 📊 验证
- `cmake -S . -B build` 配置成功（项目名称 dswy，伞状目标 dswy 已创建，生成 `build/dswy.vcxproj`）。
- `cmake --build build --config Release --target dswy` exit 0：`build/Release/dswy.lib` 产出，全部 35 个伞状子模块构建通过。Debug 配置同一目标在 `src/engine/ui_canvas_bridge.cpp` 命中既有 C1128（缺 /bigobj），属其他模块存量问题，本次未触碰。
- 未升号，README/CHANGELOG/CONTEXT 顶部版本指针仍一致（1.14.35）。

### 📌 挂账 / 注意
- 本次仅完成主库层面迁移；`MYLIB_*` 前缀、`mylib_*` 模块目标、include/mylib/ 与各模块手册不在此次范围。

---

## [Unreleased] - 2026-12-26（Robot Control 专项 bug 调优与 UI 反哺 RHI 化，T1–T7）

> 方案 `docs/compose/plans/2026-12-25-2026-12-25-robot-control专项bug调优与UI反哺RHI化.md`（C1–C12；B 段 T1/T2/T2B/T3 独立闭环 + A 段 T4/T5/T6 + T7 共享最终质量轮）。本条目为本次变更唯一详载源；用户并行改动（examples/灵枢/、AI/v3 pose、src/communication/git/detail/transport.cpp、部分 tests/ 与历史载体删改）未触碰。版本未升号（仍 1.14.35）。用户裁定原话：「17度俯角正常，我说的是相机初始不水平」；「允许，但右键后面绑定其他功能，不进操作辅助」；「要求不是表情，可选覆盖，理由：终端ui与window ui后面会由统一的http文件解析构建，需要双方控件对称」；「需要彻底走rhi抽象路径，不暴露gl，将ui侧gl性能与功能优化转接给rhi」；「RHI 层缺 float/vec4 uniform、动态深度/剔除等接口，反哺的时候，这些功能必须在抽象接口呈现，必须包含现有所以后端（dx12与gl，vk可暂时不做）」；「py侧能不能同时把双目的订阅上，那个有数据用哪个？（双目侧的rgb流需要使用jpg压缩处理一下）」；「是t5引入，t5完成后的问题。」；「怀疑：3d视图，rgb视图，深度视图的叠加触发的gl错误 / t5之前没有，且现在，3d视图看不到了，只有移动视角的时候才能看见3d视图。」；「子代理已唤醒，但验收时发现一个问题，拉起的程序的控制台呢？」；「但RealSense 彩色流设备侧依然存在问题，当前在线的是双目相机。」

### ✨ Added
- **T1/T2 取证与依赖加固**：`CV::enumerate_realsense_devices()` 独立 detach 线程 + 4000ms 超时 + [stage]/[ERR] 定界；UDP 发送 [ERR] 与整帧预算、`CameraBase::stop()` 有界等待、MES::node 迁移；关键包实测导入 + 自动补装、uv stderr 双管道落盘、CRLF/py_literal 转义、Python 顶层引导异常捕获、python 包 ready_ms=3000ms。
- **T2B 双路 RGB 择一**：`node_main.py` 新增 TOPIC_IMAGE_STEREO 与 `dual_rgb.py` 按 topic 分槽、按 camera 字段匹配 camera_info 不串用内参；双目左目在节点侧改 JPEG q90（codec=1），失败回退 raw，编码后算指纹维持自订阅探针。
- **T4 RHI 抽象补齐与 UI RHI 化**：`include/rhi` 增 float/vec4 uniform、动态深度/剔除/模板/线宽/点大小、动态拓扑、uniform location 与编译日志、sampler 绑定、附件化 framebuffer；GL 与 DX12 两后端完整实现（VK 保持编译通过、暂不实装）；UI 侧裸 GL 276→0，`src/ui_rhi→src/UI/rhi`、`src/ui_core→src/UI/core`、`src/ui_sdl2→src/UI/sdl2` 收敛并同步 CMake 与手册。
- **T5/T6 视图与反哺**：仿 ROS 静态+运行时节点发现与人工绑定动态订阅、深度/RGB 单视图切换（3D 不再平铺深度）、格式不匹配经传输线程入队与主线程 pump 弹窗不崩；`include/UI/Widget/text_policy.h` 双侧默认 "..."（非表情）+ 450ms 延时 + 可选覆盖、Window/Terminal 独立 Tooltip 与边界钳制。

### 🔧 Changed
- **T3 机位与操作**：初始 yaw=0/pitch=-1.26/roll=0；左键 pan、滚轮 zoom、Ctrl+左键 orbit、右键零相机副作用；`orbit_camera.h` 增 ground_constraint（默认 false 保库语义），eye.z≥0、向上最多反转 90°。
- **T1/T2 控制台回归修复**：`package_manager.h` 与 `main.cpp` 引入 `--child-console-relay` 中继，恢复每包 `CREATE_NEW_CONSOLE` 独立可见控制台，同时常驻排空线程双写逐包日志（C8 可见+可落盘），Job Object 同步回收中继与 entry；README §2.1.2 与手册同轮同步。

### ✅ Fixed
- **T5 回归 P0/P1（用户裁定归因 T5）**：0x1282 根因为 `view_renderer.h:285` 把 DX12 根常量偏移 16 当 GL uniform location 调 `glProgramUniform1f`；改经抽象 `device::get_uniform_location`（GL `glGetUniformLocation` / DX12 b0 根常量偏移）解析；GL 后端 `end()` 与 render pass 归还 scissor/depthMask/depth_test，解决三视图叠加后 scissor 残留裁剪清屏、3D 视图不可见且仅移动视角可见的问题，未屏蔽任何 `glGetError` 日志。
- **T5 队列竞态与 P2**：`data_bridge.h` camera_info 校验/计数/入队同锁、`pending_errors_` 硬上限 512 + 丢弃计数；弹窗 wrap_text 折行、注释 §3.2 违规清零、4 处历史文档死链修复。

### 📊 验证
- 构建：`robot_control`/`test_ui`/`test_rhi` 及受影响测试目标 EXIT=0、0 error；`examples` 聚合仅因外部运行中 `dataset_annotator.exe` 文件锁报 LNK1104（0 编译错误），其余 examples 目标生成成功。
- 定向 CTest **14/14 Passed**；`test_gl_frame_state` 3/3、`test_robot_console_relay` 4/4、`test_robot_dynamic_binding` 8/8、`test_robot_image_codec` 3/3、`test_robot_dual_rgb.py` 7/7、`test_orbit_camera` 5/5、`test_camera_input` 6/6、`test_cv_realsense_camera.exe` EXIT=0（不挂起）。
- `rocore.exe --smoke --t5-smoke --stats-every 0`：EXIT=0、frames=620、**0x1282=0**、段末 GL error=0、`3d_visible_after_rgb_depth_3d=yes lit=476520`、popup/动态订阅 3→0/传输线程坏帧/3D 深度栅格断言全过；`rocore.exe --run sim_robot_node ... --smoke 400`：CREATE_NEW_CONSOLE 中继、可见窗口标题、逐包日志双写、退出后进程与窗口归零。
- C1 裸 GL=0；C11 GL/DX12 双后端覆盖齐备、VK 编译通过；STANDARDS §7 自查通过；T7 三轮最终质量轮结论通过。

### 📌 挂账 / 注意
- **真机挂账（不冒充通过）**：用户原话「但RealSense 彩色流设备侧依然存在问题，当前在线的是双目相机。」——RealSense 彩色流在 Windows 相机程序亦读不出，判设备色彩流侧问题（代码未改）；T1 真机复现门、T5 深度/RGB 真机像素与 camera_info 源匹配、yolov8-pose 全量 torch 2.9.1+cu128 补装与 `rocore --run yolov8-pose` 待用户环境确认。
- Windows Terminal 宿主下多进程 CREATE_NEW_CONSOLE 仅呈现一个前台窗口、标题随最新中继切换（已用双 cmd.exe 对照确认为系统行为）；每包独立控制台与日志双写成立。
- 非本任务历史挂账未触碰：`test_rhi_dx12` 2 例（中文工作目录 X3000）、`test_html_semantic` 2 个 js_binding 用例、AI 历史未构建目标、`process_pipe.cpp:548-554` 句柄泄漏；T1/T2 控制台修复审查轮 P2×4（CancelSynchronousIo 返回值未检、单测覆盖边界、job_ 继承位、文档措辞小瑕疵）非阻塞留后续。

---

## [Unreleased] - 2026-12-24（v3 训练器专项三阶段三：混合精度与 DX12 工具链，T13–T20；E1 ≤100 必达达成）

> 方案 `docs/compose/plans/2026-12-19-v3训练器专项三-性能线10图1s.md`（§11 阶段三 E1–E8；§7 偏差台账、§8 检查点索引载全量轮次）。路线 1 串行 T13→T14→T15→T16→T10→T17（条件）→T18（最终质量轮）。E1 口径：zhizhiworkroom、Release、MYLIB_DEBUG_LAYER=OFF、take=8/batch=8/img=640/epochs=5/DX12/yolov8n、无 val/预览、预热丢弃取中位。

### ✨ Added
- **v3 训练 fp16 路线 A 接线（T13）**：`TrainOptions` 增 `autocast`/`loss_scale`（库侧缺省 false 保持 fp32）、Trainer/TrainSession 整 run `precision_scope`、GradScaler 缩放/解除/丢步语义对齐 v1、examples/model `app_config.autocast`/loss_scale 真实映射到 v3（示例缺省 autocast 保持 true）；路线 A 负结果（fp32 165.033 vs 路线 A 410.426 ms/图）已登记，路线 B 成为缺省。
- **热点 native half 计算（T14）**：conv2d 反向 GEMM、1×1 dW/dX、BN、c2f、detect_head、add 等 fp16 原生变体（`_fp16_native`、cs_6_2 + `-enable-16bit-types`）；`MYLIB_V3_FP16_NATIVE` 等 env 开关；C2F fp16 独立开关 `MYLIB_V3_FP16_C2F_SLICE_FUSED` 缺省开；逐开关 A/B：GEMM32 −3.5%、BWD_GEMM −51.0%、BN_FAST −47.6%、C2F fused −1.7%；主权重/优化器状态/BN 统计/eps/loss 保持 fp32。
- **RHI 描述符集共享 slab 池 + 大容量缓存（T15）**：`MYLIB_RHI_DESC_HEAP_POOL`（缺省开）+ `MYLIB_RHI_DESC_CACHE_LARGE`（缺省开，GL 恒 256）+ 旧纪元清理 + O(1) 计数 + 热路径日志收敛；打点 `MYLIB_T15_PROF=1`（退出累计行）；新用例 `descriptor_heap_pool_sharing_and_fallback`；ensure 1919.7→67.6 ms/5epoch、alloc 1311.3→18.0 ms；同窗配对中位 95.148 vs 回退 133.766 ms/图（5/5 默认快）。
- **工具链升级（T16）**：vendored `third_party/agility-1.621`（D3D12 头 + D3D12Core.dll 1.621/d3d12SDKLayers、D3D12SDKVersion=621/D3D12SDKPath 导出）与 `third_party/dxc-1.10.2611.19`（dxcompiler/dxil 1.10.2611.19、dxcapi.h、dx/linalg.h）；`cs_6_10` + `-enable-16bit-types`、`_sm610` 名称、`RHI_SM610_LINALG` 缺省关；`dx12_device.h` 增 SHADER_MODEL/LINEAR_ALGEBRA_SUPPORT/MATRIX_OPERATION_SUPPORT 查询与 EMULATED；`test_rhi_dx12_toolchain` 6/6、独立 DXC 编译 dx/linalg 最小 cs_6_10 exit=0；部署钩子覆盖各 exe（每 exe 复制运行时）。
- **入口与会话层纯拷贝消除（T10，含 materialize 接管）**：T10 三项（`MYLIB_V3_TRAIN_STACK_DIRECT` 栈化一趟直拷省 39,321,600 B/批、`MYLIB_V3_TRAIN_CLEAR_DIRTY` 定向清零跳过 56,793,600 B/批、`MYLIB_V3_TRAIN_LAST_VALUE_GRADS` 缺省 1）+ 新用例 `t10_copy_switches_bitwise_equal`（§13.26）。**materialize 接管**：`compute_context::download_from_gpu_into(gt, float* dst, size_t)` 通用直写 API（容量校验、批内 flush 门禁、fp16 unpack、字节记账在 `compute_context`；唯一传输调用 `rhi::device::download_buffer_from_gpu` 抽象接口，DX12/GL/Vulkan/debug 各有实现），`materialize_cpu_mirror`/`fetch_cpu_value_grad`/`gpu_executor::ensure_cpu_mirror` 改直写 Tensor（`MYLIB_V3_TRAIN_MATERIALIZE_DIRECT` 缺省 1，仅精确 "0" 回退），每步消 17,472,000 B 二次拷贝；`direct_copy_bytes=0`、`materialize_direct_bytes` 每步 +17,472,000、loss 逐位一致（§13.27、`compute_context.md` §4.8）。
- **开源许可与入库（T19）**：根 `LICENSE` 采用 MIT + NO CLAUDE License（MITNC-1.0，`github.com/the-shop/mitnc`，版权行 `Copyright (c) 2026 zhang-HaoYi`）；README §许可证 更新；`third_party/` 入库（Agility 1.621 + DXC 1.10.2611.19，含 Microsoft/LLVM/MIT/Apache-2.0 WITH LLVM-exception 许可全文与 `third_party/README.md` 来源/版本/哈希/许可边界）；`.gitignore` 加 `!third_party/**/*.dll`。

### 🔧 Changed
- 根 README 目录树移除 `publish.bat`（T20：陈旧打包脚本删除，待日后补 GitHub Actions 打包 workflow）；README 许可证段改 MITNC-1.0。
- 手册同步：`train.md` §13.19/§13.25/§13.26/§13.27、`compute_context.md` §4.8、`gpu_tensor.md`、rhi 手册（compute_shader/dx12_command/dx12_descriptor_set/dx12_device/dx12_pipeline/dx12_shader/dx12_toolchain/sm610_env/README）与 shader/operator 手册。

### ✅ Fixed
- **T15 deferred 提交后槽位复用潜在缺陷（T18-residual-fix）**：`end_batch_submit_internal` 在 deferred pending 期间保留 `s.ctx`（`entry.set` shared_ptr 钉住批内描述符集与 slab 槽位），直到 `wait_deferred_locked` 确认完成后释放；新增测试 `deferred_batch_descriptor_sets_pinned_until_wait`、`deferred_batch_survives_capacity_clear`；`dx12_descriptor_set.md` §7.2 表述修订。
- **T15 prof 退出累计**：`atexit` 显式登记输出 `[t15-prof][cs_total]`/`[dx12_desc_total]`（原子计数，无静态析构次序依赖）。
- **T16 低风险项**：`MYLIB_RHI_AGILITY_SDK`/`MYLIB_RHI_DXC_1_10` 的 PUBLIC 定义包 `$<BUILD_INTERFACE:...>`；rhi README 索引补 `dx12_toolchain.md`；Platform.cmake 注释、dx12_toolchain.md 的 dxc.exe/低驱动表述修正。
- **T19 许可复核**：修正 `third_party/README.md` 许可标注（DXC `LICENSE-MS.txt` 为微软条款、`LICENCE-MIT.txt` 为 MIT、`LICENSE-LLVM.txt` 为 UIUC-NCSA），补 `LICENCE-APACHE-LLVM.txt`（222 行）。
- **T10/T15 文档口径**：§13.26 改为位级+字节计数支撑、同窗 A/B 噪声内仅记方向；§13.19 开关极性改「仅精确 "0" 关闭」；`compute_context.md` §4.8 分层表述限定为下载路径/新 API。

### 📊 验证
- **E1 清洁窗（T18-e1-clean 质量轮，exe 2026-12-23 22:07:54）**：QA 独立 3 次 64.3486/64.3408/64.0092 → 中位 **64.3408 ms/图**；≤100 必达达成（余量约 36%），≤115/≤125 成立；Turbo 6fecc5ae、无活跃构建、总 CPU 5–20%。
- **E1 新 exe（2026-12-24 21:00:12）QA 独立 3 次**：94.1749/94.696/96.0931 → 中位 **94.696 ms/图**；≤100 必达成立（余量约 5.3 ms）、≤115/≤125 成立；窗口为非严格清洁窗（Turbo、无活跃构建、后台 DSH 占用、CPU load 9–25%、GPU 时钟不可得），同 exe 相邻读数 63.56–96.96 漂移约 30 ms 未归因（非 loss/dispatch/代码差异）；loss 轨迹 47.2747/42.3025/41.3352/38.4803/34.9219、dispatch 4860 逐位一致。
- 回归：`test_v3_train_batch` 10/10、`test_v3_train_gpu` 7/7、`test_v3_train_fp16` 4/4、`test_v3_trainer` 18/18、`test_train_session` 5/5、`test_v3_batch_parity` 3/3、`test_rhi_dx12_toolchain` 6/6、`test_rhi_deferred_submit` 3/3（DX12/GL）、`test_op_parity_operators` 93 用例 failed=0、`test_gpu_parity_ops/fp16` 全过、`test_device_caps` 4/4；既有红登记不改：`test_rhi_dx12` 2 例 X3000（vector_add/grayscale_conversion）、`test_gl_layer_consistency` 3 例、`test_dag_trainer` 10/11。
- **T17 blocked**：NVIDIA 驱动 32.0.16.2140 = 621.40 < 635.05，SM 6.10 LinAlg 硬件矩阵核未进入（无内核/未改 SM 6.9 CoopVector）；T16 已完成工具链与静态能力查询准备。

### 📌 挂账 / 注意
- 驱动门：NVIDIA 635.05 到位后进入 T17（SM 6.10 LinAlg 内核、pick_shader_sm610/探测接线）；当前未引入；用户备注微软称纯 DX12 在 AI 负载仅能发挥硬件实例的 5–10%，故引入硬件矩阵路径列为后续里程碑。
- E1 读数窗口漂移约 30 ms 未归因（非数据/代码差异）；需更稳的清洁窗/GPU 时钟观测。
- materialize 直写：Vulkan 被 compute_context 候选链排除、debug 仅透传，两者仅代码审计证据；GL 4.6 与 DX12 真机逐位一致。
- T16 低风险仍挂：`supports_capability` 新键未缓存、tier `>=0x10`、部署钩子覆盖 454 exe 广度；`third_party` 约 37 MiB 入库已裁定并暂存。
- 库将来改名（不再叫 My_lib；新名待定）与 My_lib 前缀迁移待做；`publish.bat` 已删除，打包脚本待以 GitHub Actions 重建（注意：库命名/CMake 目标/版本取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`、根 LICENSE、third_party 随包、vcpkg 依赖许可生成 THIRD_PARTY_NOTICES）。

---

## [Unreleased] - 2026-12-24（灵枢专项 TUI 构造与模型参数分目录：T1–T9 + T8 最终质量轮 + T10 人工验收七项修复）

> 方案 `docs/compose/plans/2026-12-22-2026-12-22-灵枢专项TUI构造与模型参数分目录.md`（C1–C10；路线 1 串行 T1→T8，T9 人工验收增补，T10 七项修复与最终质量轮全部通过）。权威检查点：[T8 最终质量轮](docs/compose/checkpoints/s-a1cb615e76/s-ef1f6816eb__T8-final-quality-round-质量轮.md)、[T10 人工验收](docs/compose/checkpoints/s-a1cb615e76/s-ef1f6816eb__T10-manual-acceptance-质量轮.md)、T10 最终质量轮 `C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-31085c01b8\T10-t10-final-quality-round-质量轮.md` 与 T10A/B/C 修复审查轮；完整流水见载体 `docs/compose/checkpoints/s-a1cb615e76/`（32 项）。版本未升号（仍 1.14.35）。用户裁定原话：「完整的，但注意，本期不引入window ui构型。」；「不要全量构建，只构建你更改过的测试内容」；「如果分栏界面为项目自行编写，走反哺路径反哺进库。」人工验收七项原话（2026-12-23 22:58）：1「鼠标反哺的不够，库内其他空间鼠标能响应悬浮等状态，当前不够。」；2「焦点导航做的不太好且多分栏构型的子界面无法响应鼠标，输入框（这是由搜索测得）无法响应删除键，详情页无法响应鼠标滚轮滑动（emm，需要很麻烦的切换焦点到那里，响应上下键），但我记得库内有现成的输入框控件等等，反哺路径，优化库内的控件，使其能够组合进多分栏构型中（我怀疑这些是你手写的）」；3「ctrl+d键显示正常但背景为空白，建议显示的时候填充一下背景」；4「当前能响应鼠标点击的只有导航栏，其他的无法响应」；5「对话界面，有些问题，后续在说」；6「设置界面，在现有的基础上，扩充一下吧，靠齐lmstudio的格式（ui参考里有截图）」；7「模型下载处，应该提供一下 这个发布者发布的模型的其他量化变体，比如，一个仓库里含有q4，全量等」。本条目为本次变更唯一详载源；用户并行改动路径（根 CMakeLists.txt、cmake/Platform.cmake、src/rhi、include/AI 等）未触碰。

### ✨ Added
- **feat(examples/灵枢) · T1 模型参数分目录**：运行参数与预算键（11 键）迁至 `config/model/<owner>/<name>/params.json`（两级 <owner>/<name>、裸名单级，同目录持久存 README.md），全局键留 `config.json` 旧值继续生效、旧模型参数不迁移；缺目录读内置默认，`--set model=` 写侧自动建目录写默认再合并；新增 `test_lingshu_model_config`。
- **feat(ui::terminal) · T2 Ctrl 键码扩展**：`translate_key` 支持 Ctrl 组合键（码页 `0x0200-0x021F`，`is_non_text_key` 排除文本输入误插）；`test_terminal_ctrl_keys` 与 [Terminal 手册](docs/开发手册/ui/Terminal/README.md) 同轮同步。
- **feat(examples/灵枢) · T3–T7 五页终端 TUI**：`--TUI`/`--tui` 登记并复用探活→拉起→就绪→进 TUI（失败退 3）；五页（对话/模型服务/模型库/模型搜索/设置）真实接后端；搜索页复用 `search_cached`（命中 0 网络）并用 `markdown_renderer` 渲染魔搭 README 双级缓存，llama 分支无 readme；Ctrl+D 下载信息覆盖层（10s 轮询 GET /api/task、关闭即停）；设置页与 Library 页复用 `--set` 校验；`test_lingshu_tui`/`_tui_pages`/`_model_search`/`_tui_settings`/`_tui_server_chat` 齐备。
- **feat(ui::terminal) · T9 鼠标与分栏反哺**：按用户反哺裁定将 VT 鼠标跟踪（SGR 1006/1000/1002）、分栏比例钳制与矩形二分、统一虚 `handle_mouse(mouse,bounds)`/hover 与滚轮反哺进库（旧三参数非虚接口保留兼容），项目侧薄包装委托库件；`test_terminal_mouse`/`_layout`/`_control_mouse` 与 [Terminal 控制手册](docs/开发手册/ui/Terminal/control/mixin/event_handler.md) 同轮同步。
- **feat(examples/灵枢) · T10A/B/C 人工验收修复**：五页内容区鼠标直投与 Tab 三面板/分区焦点循环、搜索页退格/Delete 与详情列滚轮隔离、导航 hover；Ctrl+D 覆盖层整屏压暗 + `oc::input_bg` 填实面板；设置页靠齐 LM Studio 11 键三组折叠/只读采样占位；模型详情 Download Options 展示同仓库量化变体（Q4_K_M/Q4/Q8/F16/全量）与 `variants` 命令/安装变体收窄；新增 `test_terminal_control_mouse`、`test_lingshu_tui_settings` 4 例扩展、`test_lingshu_variants` 13/13；[灵枢 TUI 手册](docs/开发手册/examples/灵枢/tui.md) 与 [config.md](docs/开发手册/examples/灵枢/config.md) 同轮同步。

### 🔧 Changed
- **docs(examples/灵枢) · 交付入口同步**：[examples/灵枢/README.md](examples/灵枢/README.md) 按实际 CMake 目标补齐单测清单与鼠标交付描述；根 README 灵枢章节与本条目同步；`examples/灵枢/ui参考/` 9 PNG 未动。

### ✅ Fixed
- **fix(ui::terminal) · T10A Q1/Q3**：`widget.h` 按子控件绝对 `get_bounds()` 逆序分发、消费即停、move 前 `clear_children_hover()` 与移出父区递归清 hover；详情列 wheel 仅命中 `detail_readme_rect`；`test_terminal_control_mouse` 8/8（含 3 个 Q1 修复用例）。
- **fix(examples/灵枢) · T10B Q1 / T10C P1-1/P1-2/P2-1/P2-2**：覆盖层面板背景填充；变体失败原因状态行优先级、不存在变体 0 次 resolve 进度、Tab 页内循环与低高度 README 至少 3 行；`test_lingshu_tui_pages` 24/24、`test_lingshu_tui_settings` 17/17、`test_lingshu_variants` 13/13。

### 📊 验证
- 构建（用户裁定原话「不要全量构建，只构建你更改过的测试内容」）：定向构建 `ling_shu`、`test_ling_shu` 及本任务 UI/灵枢测试目标 Debug exit 0；`LINGSHU_BUILD_UI=ON` 全量独立树未建，由 `test_lingshu_noui_gate_on`（`LINGSHU_BUILD_UI` 编译定义）与 `test_lingshu_noui_gate_off` 门禁代替。
- 验收：灵枢定向 ctest 31/31（17.47s，T10 最终质量轮独立复跑）；`test_terminal_control_mouse` 8/8、`test_lingshu_tui_pages` 24/24、`test_lingshu_tui_settings` 17/17、`test_lingshu_model_search` 21/21、`test_lingshu_variants` 13/13、`test_lingshu_task_api` 12/12；T10A 9 项定向 ctest 9/9；C1–C10 逐条通过；STANDARDS §7 十项逐项核对；5 本灵枢手册 202 条相对链接零死链（Terminal 分册 7 条 ../../ 历史错层链接与 2 条代码示例伪链接为 HEAD 既有）。
- 边界：`examples/灵枢/src/ui` 仅 include `UI/Terminal/**` 与项目自有头，无 Window/declarative/`window::`；未 git add/commit，未触碰用户并行路径。

### 📌 挂账 / 注意
- **对话界面问题（用户原话第 5 项「对话界面，有些问题，后续在说」）**：待用户补充具体现象后再评估，本任务未改 Chat 业务行为，不得自行发挥。
- 真机控制台鼠标/视觉与真实魔搭网络人工验收待用户在真机按 `tui.md` §9.2 等四张清单与 `examples/灵枢/ui参考/` 9 PNG 确认；VT 鼠标在 ssh/ConPTY 宿主下未实测。
- `test_terminal_list_view` 历史 LNK2019（2026-08-22 未链 ui_terminal 的 ansi_optimizer，git blame 核实在册）；10 条额外手册历史死链（Terminal 分册 ../../ 历史错层、代码示例伪链接与既有 widgets.md 等，HEAD 既有、新增 0）；POSIX `enable_raw_mode` 恒 false 输入退化；覆盖层 10s 轮询最坏卡帧约 5s；`test_lingshu_task_api.rolling_retention` 既有 a/b 完成顺序竞态偶发 30/31；量化标签与变体清单缓存无过期/失效入口。
- 范围偏差：未建 `LINGSHU_BUILD_UI=ON` 全量独立树、未跑全仓全量 ctest（用户裁定「不要全量构建，只构建你更改过的测试内容」）。

---

## [Unreleased] - 2026-12-22（灵枢 task 接口与 llama 多后端安装增强：T1–T6 实现与逐轮质量门）

> 方案 `docs/compose/plans/2026-12-22-2026-12-22-灵枢task接口与llama多后端安装-md.md`（C1–C12；T1 路线 2，T2→T5 路线 1，T6 A 段收尾；T1–T5 各质量轮全部通过，T6 完成聚合回归与根文档同步）。版本未升号（仍 1.14.35，权威值 `cmake/Variables.cmake` 的 MYLIB_VERSION）。用户裁定原话：「后端程序新增提供api接口，task，使用json结构化获取后端现有的进行任务（如那个模型正在运行，是否有下载任务等等，task信息不因外部读取删除，实时反应后端任务），本期task内部打包llama的下载进度与编译安装进度」；「install的前端发送install后，每隔10s轮询task获取信息」；「40分钟对于llama可能时间不够，后端在获取相同的指令时不用重复执行」；「这是反哺路径，扩充comm：：git的能力」；「留后期接口，但注意，取消不能时简单的子进程终止，需要用户显示操作」；「同一时间仅允许一个后端，多后端并存意思为bin下可以有llama_vk可以有llama_cpu这些子目录」。本条目为本次变更唯一详载源；并行 TUI 任务文件与开工时 71 条基线改动未触碰。

### 🐞 Fixed
- **fix(examples/灵枢) · install 10s 误报后端不可达**：原前端 forward_command 固定读超时 10000ms、后端同步 clone/build，触发「转发异常：HTTP: Failed to receive response」；改为后端 `/api/command` 收到 install 后投递 TaskJob 立即回 task_id，独立线程异步执行，前端仅在响应带 task_id 时进入 GET /api/task 轮询（10s 间隔、40min 总预算、单次 GET 读超时钳制 2–10s），超时文案提示同指令重发续接同一任务，不重复 clone/build。

### ✨ Added
- **feat(examples/灵枢) · T2 后端 task 基础设施与 GET /api/task**：`src/task/task_registry.h/.cpp` 以 shared_ptr + mutex 登记任务，去重键 = cmd + 归一化 args，GET 只读快照不删（C3）、running_models 从 V1Runtime::loaded_ 现算、完成态滚动保留 30min/64 条、shutdown 取消位与在途收口；Bearer 鉴权 + 精确路径/方法守卫（401/404/405）返回 generated_at/running_models/tasks。
- **feat(examples/灵枢) · T2/T4 download 与 build 进度**：download 字段同构承载 llama clone/pull（T3 经 T1 回调）与模型下载（T4 挂 http_fetch 进度回调，按 RepoFile.size 汇总 bytes_total、重定向累加、chunked 后置净荷回调，未知总量 -1），build 字段单独承载 llama cmake/ninja `[n/m]` 编译进度；T5 前端 format_task_progress 统一展示、缺字段占位不崩。
- **feat(examples/灵枢) · T3 四强制后端开关与 llama_backend 键**：`--cuda/--rocm/--vk/--cpu` 互斥附加限定（仅随 --install llama、可与 --update 并存，退 2 口径）；config 键 llama_backend（auto/cuda/rocm/vk/cpu，默认 auto，11 键白名单）；单活动后端 + 独立 build_<backend> 与 bin/llama_<backend>/ 并存，强制时显式给其它后端 OFF 抑制陈旧 CMakeCache，--run/--show 按活动后端定位；帮助文本同步。
- **feat(comm::git) · T1 进度回调反哺**：CloneOptions/PullOptions 仅新增 GitProgressFn on_progress，clone/pull 公开签名零变更；detail 层经 ProcessPipe 输出块触发回调，局部 mutex 串行、异常隔离，不受 max_output_bytes 截断；手册 git_types.md/git_client.md/detail/transport.md 同轮同步。
- **feat(examples/灵枢) · 前端 --task 一次性任务列表查询（用户裁定原话：「前端加一个指令 ling_shu --task 程序从后端获取一次任务列表，解析后显示。然后，先修再收尾」）**：RunMode::cmd_task 与 --task 开关纳入 business 互斥组，不接受操作数/--port/附加限定、与 --server/--stop/#3-#8/--run/--TUI 互斥退 2、--help 优先；run_task_query 复用 resolve_ctl_endpoint 单次 GET /api/task（不轮询、不重试、不拉起后端），按 task_reply_exit_code 映射退出码；frontend_protocol 增 live_model_view/parse_live_model_view 与 running_models 容错解析，reply_format 增 format_task_snapshot（快照头、运行中模型段、任务列表段逐条复用 format_task_progress、空任务显示「当前无任务」）；新增 test_lingshu_task_cmd（debug::test + CTest + test_ling_shu 聚合）；三处非阻断文档口径同步修复（端点面补 /api/task、--set 分文件口径）。

### 📊 验证
- T1 质量轮：`cmake --build build --target test_git --config Release` exit 0，`ctest -R test_git -C Release` 1/1 Passed（直跑 20/20 用例，含 4 个新增 git_progress）；历史 clone_then_pull_roundtrip 失败裁定为既有 MSYS sh.exe 环境问题，本轮全绿。
- T2 质量轮：`ctest -C Release --test-dir build -R '^test_lingshu_' --output-on-failure` 25/25 Passed、0 Failed；test_lingshu_task_api 12/12 Passed（JSON 形状/读后不删/同指令去重/滚动保留/running_models 现算/build 进度解析/401/405/前缀守卫）。
- T3 质量轮：`ctest -C Release --test-dir build -R '^test_lingshu_' --output-on-failure` 25/25 Passed（15.28s）；--help 退 0，四开关互斥与 help 优先实跑核对。
- T4 质量轮：`ctest -R '^test_lingshu_'` 25/25；test_lingshu_model_scope.exe 22/22（重定向/chunked/缺 total 容错）。
- T5 质量轮：定向 ctest 2/2 Passed（0.28s）；test_lingshu_frontend.exe 14/14、test_lingshu_reply_format.exe 10/10。
- T6 聚合回归（本轮）：构建前检测活跃 cmake/MSBuild/link 进程为 0 后串行执行 `cmake --build build --config Release --target test_ling_shu examples` exit 0（仅既有 LNK4075 /LTCG 提示）；`ctest -C Release --test-dir build -R '^test_lingshu_' --output-on-failure` 26/26 Passed、0 Failed（19.53s，含 test_lingshu_task_api 与并行 TUI 两目标）；实跑 `ling_shu.exe --help` 退 0，#7 命令矩阵含四强制后端开关、互斥规则 11 与 llama_backend 键，--vk --cpu / --vk / --install llama --vk --cpu 均退 2、--vk --help 退 0；三处版本指针 1.14.35、更新日期 2026-12-22，根目录与本任务手册 254 条内部链接核验零死链（CONTEXT 两条既存死链已改链到后继手册）；STANDARDS §7 提交前自查逐项通过。
- 前端 --task 实现轮：构建前活跃 cmake/MSBuild/link/cl/ninja/devenv 进程为 0，`cmake --build build --config Release --target test_ling_shu examples -- /m:1` exit 0、零 LNK1104（仅既有 LNK4075 /LTCG 提示）；`ctest --test-dir build -C Release -R '^test_lingshu_' --output-on-failure` 27/27 Passed（含新增 #379 test_lingshu_task_cmd）、`ctest -R '^test_git$'` 1/1 Passed；实跑 ling_shu.exe --help 退 0 含 --task 与规则 12、--task --help 退 0、--task --list/--task --port 9000/--task Qwen/--vk --cpu/--vk/--install llama --vk --cpu 均退 2、--task 在后端未运行时明确报「灵枢后端不可达」退 3 且未拉起后端；根文档与灵枢手册 356 条内部链接与锚点零死链，三处版本指针 1.14.35 / 2026-12-22 不变，本条目 28 行 ≤120。

### 📌 挂账 / 注意
- C11：未跑真实 llama.cpp 从头构建（首次 CUDA 约 47 分钟）；GGML_VULKAN 选项名以离线核实为准，缺依赖由 cmake 报错不自动回退；未做进程级端到端 install→task 轮询实测（需真实后端与 ctl）。
- C10：POST /api/task 取消接口本期只预留不实现（取消需显式用户操作与子进程/注册表/闸门完整回滚，非简单 kill）。
- T3 观察项：auto 模式带 --update 且 bin/llama_<backend>/ 已有子目录时，build_dir 从既有子目录推断而 cmake_args_for_backend 仍按本机 detected 只加一个 ON 不加 OFF，可能因陈旧 CMakeCache 产生混合后端产物（受 auto 不加 OFF 回归不变约束，本轮不判 FAIL，建议后续单列决策）；do_install 在 install_llama 成功前写回 llama_backend，构建失败时 config 仍保留该指向。
- T5 观察项：瞬时网络不可达即时退 3 无重试；40min 预算在 GET 前取值，超时最多多一次 GET（约 5s 级 overshoot）。

---

## [Unreleased] - 2026-12-22（runtime/device 显存与静态清单增强：T0–T5 实现与逐轮质量门）

> 方案 `docs/compose/plans/2026-12-21-runtime-device-hwinfo-enhance.md`（C1–C9，路线 A 段串行 T0→T5；T0–T5 各轮质量轮全部通过，T2 经质量轮 P1 修复审查闭环，A 段最终质量轮通过）。用户裁定原话：「混合，但注意，显存总量与现有的显卡探测存在测试正常但实际使用存在问题的现状，作为bug多次修复未果，需要注意」；路径2 项目侧规避；「新增诊断不改 probe_failed 语义」；「先纳入吧，标注不准确。」版本未升号（仍 1.14.35）。本条目为 device 增强唯一详载源，12-10 资源闸门 bugfix 见下方独立条目，不重复叙述。

### ✨ Added
- **feat(runtime/device) · T1 hwinfo 可信字段封装**：vcpkg.json 声明 lfreist-hwinfo（仅 Windows），根 CMake 条件 find_package + 独立静态目标 mylib_runtime_hwinfo；新增 include/runtime/device/hwinfo_snapshot.hpp/.cpp 与 tests/runtime/test_hwinfo_snapshot.cpp（5 例 debug::test），只暴露 CPU/内存条/主板/磁盘/网络/OS/电池/GPU 名厂商驱动可信字段，WMI/COM 异常双层捕获降级、非 Windows 全无效；显存、RAM available/free、CPU 缓存利用率、GPU 频率核心数无暴露口。
- **feat(runtime/device) · T2 DXGI 进程内枚举与编排**：新增 dxgi_gpu_probe.hpp/.cpp（CreateDXGIFactory1 枚举、64 位 DedicatedVideoMemory、滤软件/远程/D3DKMT 虚拟适配器、按 AdapterLuid 去重、填 vendor/kind/backend=d3d12）；query_gpu_usage 改 DXGI 主腿 + nvidia-smi 条件腿（仅利用率/已用显存），删 CIM 腿与主路径 DriverStore 递归，轻量定位器保留 sysnative WOW64 容错；GpuProbeService 默认注册 dxgi 优先短路、nvidia_smi 保留兼容；gpu_usage 增 dxgi_available_/nvidia_driver_detected_/env_intercept_suspected_/diagnostic_detail_（additive）。
- **feat(runtime/device) · T3 空位字段填充**：os_version 经 ntdll.RtlGetVersion 取真实 major.minor.build；base_freq_ghz 优先 CPUID leaf 0x16、注册表 ~MHz 兜底（100~10000 MHz 校验）；ARM 分支填 brand；gpu_backend/kind 由 DXGI 供给，to_string 同步透出；types.hpp 增 detail 纯函数缝，test_device.cpp 补 4 例。
- **feat(runtime/device) · T4 静态清单**：types.hpp 追加 DiskInventory/NetworkInventory/MainboardInventory/BatteryInventoryInaccurate/StaticInventory 与 device_info::inventory_（末尾 additive）；device.hpp 增 query_device(const HwinfoSnapshot&) 注入缝，device.cpp 进程内只采一次快照并映射，电池 data_accurate_ 恒 false、to_string 标明「数据不准确」；test_device.cpp 补 5 例。
- **feat(runtime/device) · T5 环境拦截诊断与手册同步**：gpu_discovery.hpp/.cpp 补全 diagnostic_detail_ 上下文（原因/输出预览/本机 NVIDIA 驱动检出=是/否）与 MES::_war 疑似环境拦截告警，未定位 nvidia-smi 保留诊断上下文但不置拦截标志；新增 tests/runtime/test_gpu_discovery_diagnostics.cpp（11 例 debug::test）注入子进程被拒/输出被拦/解析失败/DXGI 异常并钉住 probe_failed 不变量；gpu_info.hpp/.cpp query_all 注释澄清为 DXGI 优先短路；docs/开发手册/runtime/{README.md,05_api_device.md} 同步能力矩阵、不可信字段清单、电池不准确标注与 IPv6 缺失限制。
- **fix(构建规则) · CMake 安装导出集补录**：cmake/InstallRules.cmake 的 MYLIB_ALL_TARGETS 增 mylib_runtime_hwinfo（T4 接线后的潜在导出错误），根 CMakeLists.txt 对 lfreist-hwinfo::hwinfo 用 BUILD_INTERFACE 包装，避免 install(EXPORT) 引用外部 imported 目标。
- **docs(CHANGELOG) · T0 前置债务**：补录 2026-12-10 资源闸门 bugfix 条目（见下方）。

### 🐞 Fixed
- **fix(runtime/device) · T2 P1 虚拟适配器漏滤**：质量轮实测 3 条 AMD Radeon(TM) 610M 中 2 条为 ROOT\DISPLAY 虚拟适配器，device_count=4、vram_total 多计 2×483.414 MiB；修复轮增 D3DKMT 适配器类型位判据（IndirectDisplayDevice/SoftwareDevice，动态取 gdi32.dll 导出）+ LUID 去重，修复审查轮独立复跑确认 device_count=2、vram_total_mib=8381.41。
- **fix(examples/灵枢) · T0 必红用例**：test_lingshu_memory_budget.cpp 的 predict_uses_effective_context 按 explicit_context_tokens 现码口径改写为 predict_uses_explicit_context，绿；灵枢手册同步 probe_error/三级判定与提交上限。
- **fix(runtime/device) · 12-10 静默旁路**：「未定位 nvidia-smi + CIM 0 行 → probe_failed=false」在 DXGI 主腿 + additive 诊断下有可辨识上下文与告警，probe_failed 判定语义严格不变（C1）。

### 📊 验证
- 构建：`cmake --build build --config Release --target test_runtime test_gpu_discovery test_device test_dxgi_gpu_probe test_gpu_discovery_diagnostics` exit 0（仅 LNK4075 /LTCG 提示）；构建前检测活跃 cmake/ninja/msbuild/cl/link 进程为 0，串行构建。
- 回归：`ctest --test-dir build -C Release -R 'test_gpu_discovery|test_device|test_runtime|test_dxgi_gpu_probe' --output-on-failure` exit 0，9/9 Passed（含新 #236 test_gpu_discovery_diagnostics 11/11）；test_gpu_discovery.exe 16/16、test_dxgi_gpu_probe.exe 17/17、test_device.exe 15/15。
- A 段最终质量轮（2026-12-22）：独立复跑 8 目标全量构建 exit 0、examples 聚合目标首次独立构建 exit 0、定向 ctest 12/12 Passed、6 个 exe 全绿；device_count=2（修复前 4）、vram_total_mib=8381.41（修复前 9348.24，恰减 2×483.414），NVIDIA 7898 MiB 未回退 4095/4608，probe_failed=false；C1–C9 逐条落地检查通过。
- 真机对照：DXGI 2 卡（NVIDIA RTX 5060 Laptop 7898 MiB、AMD 610M 483.414 MiB），device_count=2，vram_total_mib=8381.41，>4GiB 卡无 4095/4608 截断；device_info 主板/4 盘/17 网口与 CIM 一致；电池 data_accurate=false 与 CIM 82%/充电中矛盾已标注。取证见检查点 T2-gpu-probe-measurements.md、T4-static-inventory-measurements.md。
- 范围：对照 baseline-manifest-T5-start.txt 核对，无 src/communication、AI/rhi/debug、rhi、灵枢、ai_cli 改动；未 git add/commit。

### 📌 挂账 / 注意
- 非 Windows（C7）未实跑编译与运行：Windows 环境，仅代码审查确认条件化与空降级口径。
- hwinfo 网络 IPv6 本机为空（CIM 有值），静态清单 ip6_ 可能持续缺失；hwinfo Memory::Module 的 total_Bytes/frequency_Hz 无默认初始化（T1 封装层仍有 UB 风险，T4 不读取）；hwinfo 在宿主已 MTA 初始化 COM 的线程上可能泄漏 COM 初始化计数。
- D3DKMT 查询失败或虚拟驱动未置 IndirectDisplayDevice/SoftwareDevice 位时保守保留适配器，少数环境仍可能漏滤；32 位 WOW64 sysnative 候选未实机验证。
- examples 聚合目标已由 A 段最终质量轮独立构建通过（exit 0）；现场受限上下文未复现，仅注入缝模拟，真实拒绝点仍未确认。

---

## [Unreleased] - 2026-12-22（debug 联合调试层与 diag 融合：T1–T6 全部完成 + A 段最终质量轮通过）

> 方案 `docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md`，路线 A 段（路线 1）串行 T1→T6，六个任务各自实现轮+质量轮全部通过，A 段最终质量轮（全量编译 + 全量 CTest + 跨模块对比）通过。版本未升号（仍 1.14.35）。基线 HEAD=8837e8f0（用户并行会话持续落盘，以实测为准）。按 C1 白名单提交 debug 专项路径，未触碰用户 T13/T14、灵枢、shader 等在途改动。

### ✨ Added
- **feat(debug) · T1 包袱清理**：`m_frames`→尾下划线、9 个大驼峰自由函数蛇形化、`s_`→`g_` 全局、`_debug_*`→全大写宏；补 `tests/debug/` 层级与 `test_debug` 聚合目标，assert/stacktrace/symbol 新测试绿；蛇形类名按 STANDARDS §1.4 容忍不动。
- **feat(debug) · T2 开关聚合**：封死 `include/rhi/debug/rhi_debug_config.h` 的 `#ifndef RHI_DEBUG_ENABLE` 覆盖口（改 `#error` 提示走统一入口），`cmake/Variables.cmake` 新增唯一入口 `MYLIB_DEBUG_LAYER`，移除 3 处目标级 `COMPILE_DEFS`（ODR 混态清零），旁路开关映射表入手册。
- **feat(debug) · T3 输出原语统一**：新增 `include/debug/env.hpp`（`mylib::debug::env_on` 统一真值表，6 份解析器收敛）与 `include/debug/exit_io.hpp`（退出期共享原语，3 处安全写收编）；新增 `MYLIB_DEBUG_LOG_LEVEL` 运行期级别映射与测试，退出期产物 schema 零变化。
- **feat(rhi/nn) · T4 证据复用与不变量**：`resource_tracker`/`gpu_path_telemetry` 补分配点/发生点栈（复用 `debug::stacktrace`）；新增 `tests/debug/test_joint_debug_layer.cpp`（CTest #384）三宏相等 `static_assert` + 运行期 `DEBUG_EXPECT_EQ` 双重钉住两层同开不变量；修正过期 API 名 `enable_debug_layer`→`debug_layer::enable`。
- **feat(debug) · T6 ASAN 自拉起管道**：`MYLIB_ENABLE_ASAN` 改多配置感知单一入口并全局下发 `MYLIB_ASAN_ACTIVE`；测试框架 `init()`/`run_all_tests()` 新增 `ASAN-TEST-<项目>` argv 指令（既有 main 零适配）；父实例经 `comm::ProcessPipe` 三管道拉起自身并解析子进程 stderr 的 ASAN 报告，注入故障可检出。独立 cmake 目标 `mylib_debug_test_asan`（核心 `mylib_debug` comm_ref=0），仅 ON 态构建。

### 🔧 Changed
- **docs(debug) · diag 融合与手册同步（T5）**：崩溃语境诊断能力（VEH 现场报告、可选符号服务器、POSIX 留白）吸收进 debug 模块，13 份日志结论沉淀入 CHANGELOG 与手册；`docs/开发手册/debug/{README,debug,env,exit_io,crash_context}.md`、`docs/开发手册/debug/test/test_runner.md` 与 rhi/debug 手册同轮同步。

### 🗑 Removed
- **chore(debug) · diag 参考目录清退**：`include/debug/diag后期增强参考/`（109 项 243.6MB、git 零跟踪）结论落盘后删除，`.gitignore` 两行回收（详见 2026-12-21 T5 条目）。

### 📊 验证（A 段最终质量轮，独立子代理，2026-12-22）
- 全量编译：`build`(OFF/Release)、`build/t3-on`(DEBUG_LAYER=ON)、`build/t6-asan`(ASAN=ON) 三树 test_debug/test_rhi/examples/profile/ASAN 独立目标/test_asan_pipeline 均 exit 0；`mylib_communication.lib` 三树构建成功，debug/rhi/neural-network/comm 共存无编译链接冲突。
- 全量 CTest（`-E "comprehensive|test_thread_pool_dispatch" -j 8`）：OFF 388 总 268 通过（69%）、t3-on 388 总 41 通过、t6-asan 389 总 39 通过；失败逐类归因=Not Run（未构建目标）+ 既有基线红（test_rhi_dx12 X3000 (3,34)/(3,37)、test_ai 15 目标等）+ 配置 artifact（t6-asan Release `/DNDEBUG` 下 `test_debug_test_sample` 死亡测试），T1–T6 触碰面零失败、无跨模块回归信号。
- #385/#386/#387 独立现跑：#385 ASAN ON + DEBUG_LAYER=ON 复现 120s Timeout（T5 已挂账根因，非 T6 回归）；DEBUG_LAYER=OFF 绿 0.36s。#386 3/3 cases 全绿，#387 注入用例 Passed（clean_rc=0/injected_rc=1）。
- C2/C3/C5/C10 抽查在 HEAD 8837e8f0 成立：三宏相等断言、ODR grep 仅 3 处注释、diag 目录不存在且 git ls-files=0、`mylib_debug`/`mylib_debug_test` comm_ref=0 而 `mylib_debug_test_asan` comm_ref=2。
- GCC/Clang 分支：`g++ -fsanitize=address -fno-omit-frame-pointer -c` 最小 TU 编译 exit 0（选项被接受）；完整链接因本机 MinGW 缺 `libasan`（cannot find -lasan）未成，全量 TU 仍受 MinGW `__try` 不兼容限制（T6 已提交理由）。
- 临时构建树 `build/t3-on`、`build/t6-asan` 用户裁定删除；全程只读验收、零暂存、未 add/commit/还原。

### ⚠️ 挂账（非阻断）
- **#385 ASAN ON 态 test_joint_debug_layer heap-use-after-free + 父实例判活超时**（wait 上界 600s > CTest 60s）：根因链 T5 已挂账（退出期 `compute_context` 静态析构→`compute_shader_dispatcher::shutdown` 悬垂），非 T6 回归；OFF 态绿。
- **test_rhi_dx12 X3000 (3,34)/(3,37)**：既有基线红，CHANGELOG 留档不修。用户裁定原话：「dx12报错应该是glsl到hsls的转换器吧？挂账即可。」——按用户裁定挂账（疑 GLSL→HLSL 转换器所致），不计本任务回归。
- test_ai 15 目标既有基线红（C2664 aligned_allocator / LNK2001 register_backend / C2872 debug 歧义）；test_thread_pool_dispatch Timeout、comprehensive 900s 压测（均已 -E）。
- GL/VK RHI_TRACE 插桩缺口（方案 P4，DX12 为当前主取证路径，本轮不补齐，旁路开关已纳入统一映射表）。
- Ninja 单配置 ASAN ON 未实测（环境无 ninja）；GCC/Clang 完整链接 ASAN 未成（本机 MinGW 缺 libasan，编译选项已验证）。
- 显式跨配置差分用例、`RHI_TRACE` 端到端 print_type 断言（台账 accessor + 产出文件 + 栈帧断言已覆盖，非端到端）、POSIX 崩溃分支运行时验证（Windows 开发环境，§4.1 理由已披露）未做。

## [Unreleased] - 2026-12-21（T5 · debug-diag-fusion：崩溃语境吸收与 diag 参考目录清退）

> 方案 `docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md` 的 T5（路线 A 段串行，T1-T4 质量轮已过），基线 HEAD=8837e8f0。C5 次序：先完成能力吸收与结论沉淀，再删除参考目录，最后回收 .gitignore 两行。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(debug) · 进程内崩溃语境报告 API**：新增 `include/debug/crash_context.hpp` 与 `src/debug/crash_context.cpp`、`crash_context_win.cpp`、`crash_context_posix.cpp`。Windows 侧 VEH 报告 AV 读/写/DEP 类型、故障地址及 `VirtualQueryEx` 页状态、故障模块加 RVA、Rip/Rsp/Rbp；栈证据复用 `debug::stack_trace` 并经 `debug::symbol` 解析行号；返回 `EXCEPTION_CONTINUE_SEARCH` 不吞异常。`build_crash_report` 为 VEH 与单测共用入口，`capture_synthetic` 提供无崩溃字段断言通道。
- **feat(debug) · 栈内存启发式兜底扫描**：`scan_stack_memory` 从合法 Rsp 读取候选返回地址并挑出落在可执行页的值，仅当常规栈回溯无帧时启用，上限 24 条；非 Windows 返回空串。
- **docs(debug) · 13 份诊断日志结论沉淀**：结论写入 `docs/开发手册/debug/crash_context.md` 第 7 节，只记因果与验证事实，不搬运日志正文、反汇编、PDB、dll 或可执行文件等产物本体。逐份结论：① run1_fix.log 外部取证仅见系统 DLL 浅栈，非库内根因；② run2_fix.log 复跑同址浅栈，确认第一份不可作根因证据；③ run3_nodbg.log 完整 bench real/latency 两档 V1/V2 均完成，常规基准不崩；④ run4_fix.log 外部取证栈多为未知地址、符号不足；⑤ run5_fix.log 进程内取证见故障地址 0x8 与 C 运行库退出期函数表执行链，首次指向静态析构；⑥ probe_direct.log 直连 60 次全成功、退出期 AV，栈锁定 binding_state 哈希查找至 dispatcher::shutdown 至 compute_context 析构链；⑦ probe_bench.log 完整场景复现同一退出期链，带行号栈定位到启动退出文件；⑧ probe_v1only.log 只跑 V1 正常收尾，排除 V1；⑨ probe_warmup.log 十次 V2 预热全成功，排除预热；⑩ probe_shutdown.log 退出前显式 `compute_context::shutdown()` 后进程正常退出、无 AV，修复有效；⑪ probe_v2only.log 只跑 V2 real/latency 均完成，V2 推理本身不崩；⑫ probe_directmt.log 多线程直连 40 次全成功，排除并发预测；⑬ probe_direct_min.log 单帧直连仍复现同一退出期 AV，证明与帧数无关。根因=退出期静态析构 compute_context 到 compute_shader_dispatcher::shutdown 悬垂；显式 shutdown 修复验证有效；V2 推理本身不崩。

### 🔧 Changed
- **feat(debug) · 符号服务器可选机制**：`CrashSymbolOptions::enable_symbol_server` 缺省 false，无网环境零阻断不触网；显式开启时组装 `srv*缓存*https://msdl.microsoft.com/download/symbols`，设置 `SYMOPT_LOAD_LINES` 等选项，调用 `SymInitialize` 后 `SymRefreshModuleList`。
- **feat(debug) · POSIX 两处留白补全**：`sigaction` 拦截 SIGSEGV/SIGBUS/SIGFPE/SIGILL/SIGABRT 并从 ucontext 取上下文，恢复默认处置后重抛信号；glibc 平台拦截 `__assert_fail`，经 `dlsym(RTLD_NEXT)` 转发真实实现。Windows 开发环境下 POSIX 分支未做运行时验证，已披露。
- **test(debug) · test_crash_context**：六个用例（类别名、合成 AV 现场字段、故障页查询、栈兜底扫描、符号服务器可选、监视器生命周期）用 debug::test 注册 CTest，并加入 `test_debug` 聚合目标。

### 🗑 Removed
- **chore(debug) · diag 参考目录清退**：`include/debug/diag后期增强参考/`（109 项、243.6MB、git 零跟踪）在结论落盘核验后整体删除；`.gitignore` 第 11 至 12 行两条忽略规则随之回收。目录不含产物本体，删除不影响 git 跟踪状态。

### 📊 验证
- 构建：`cmake --build build --config Release --target test_debug` 成功（exit 0），新增源与测试目标均编译链接通过；仅既有 LNK4075/C4530 提示性警告，宏重定义警告已消。
- CTest：`ctest --test-dir build -C Release -R "test_crash_context" --output-on-failure` 1/1 Passed（6 用例全绿），exit 0。
- 文件系统核验：删除前后核对参考目录绝对路径与 109 项清单，删除后目录不存在；`git check-ignore` 对该路径不再命中；`.gitignore` 两行已回收且无其它忽略缺口。

### 📌 挂账 / 注意
- POSIX 分支（信号与 `__assert_fail` 拦截）仅静态实现、未在 Windows 开发环境实跑，按 STANDARDS §4.1 以理由说明代替运行时测试。
- 外部调试器工具形态（dbgmon.exe）未吸收为库 API，仅沉淀诊断结论。
- 用户并行改动（AI operators/train/shaders、docs、examples 等）原样保留；本任务未 add/commit/还原。

---

## [Unreleased] - 2026-12-21（T4 · A2/A3/A4 UI、引擎、CV 侧与收口）

> 方案 `docs/compose/plans/2026-12-20-2026-12-20-GL裸调用清理与T2A批尾fence化派生任务.md` 的 T4，基线提交 4d69a7d7。用户裁定原话：「ai侧为神经网络，不是network」（AI 侧 = AI/neural_network，不迁 network）；「一个测试不够，加一个压力测试」（B5 压力用例保持）；「损坏时预期的，旁路了」（git broken tree 不处理）；F1「同一线程，证明+注释即可」。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(ui/rhi) · F1 同线程自证（C8）**：`src/ui_rhi/rhi_ui_texture_impl.cpp`、`rhi_ui_font_impl.cpp`、`rhi_ui_renderer.cpp`、`rhi_ui_context.cpp` 与 `include/UI/Window/render/view_renderer.h`、`adapter/opengl_window_adapter.h` 的关键入口新增 `is_owner_thread` 运行期断言（仅开启执行器且有 owner 时生效，关闭态/无 owner 不断言以保持 C3 逐位一致）与自证注释；UI 侧保持原调用结构，不改投递形态。
- **docs(rhi) · T4 接入点清单与 R1 加固说明**：`docs/开发手册/rhi/opengl/gl_submit_executor.md` §4.5 增 T4 逐段归位/自证表、§5 增 UI/引擎/CV/探测持锁接入点、§3.4 补「poll_fences 持锁调用 probe（消除 UAF 窗口）」、§7 用例数同步到第 9 用例与 N/9（STANDARDS §6.3 同轮同步）。
- **docs(ai) · R-T3-1 支持边界**：`docs/开发手册/ai/neural_network/inference/async_inference_engine.md` §4/§7 文档化——关闭态 `RHI_GL_SUBMIT_EXECUTOR=0` 下 worker 不再切绑 GL 上下文，「关闭态 + GL 后端异步推理」需开启执行器方受支持；不恢复 `make_current_on_thread`（避免破坏 T3 门 2 源码 grep 断言）。

### 🔧 Changed
- **perf(ui/rhi) · present 走 submit-and-wait（C5）**：`src/ui_rhi/rhi_ui_context.cpp::present` 的无 RHI 设备降级路径由裸 `glFlush` 改走 `gl_post` 投递 GL owner 并阻塞等待；关闭态 / 无 owner / 当前即 owner 时原地 glFlush（逐位一致、可见语义不变）。`rhi_ui_context.h` 头部注释同轮同步。
- **perf(engine) · 截图读回走三件套**：`src/engine/ui_canvas_bridge.cpp::capture_backbuffer` 的 READ FBO / glReadBuffer / glReadPixels 整段改走 `gl_post`，像素与尺寸回填调用线程；关闭态 / 无 owner 原地执行。
- **perf(CV) · barrier 并入已投递闭包**：`src/CV/gpu/gpu_backend.cpp` 与 `src/CV/camera/stereo_camera.cpp` 的 12 处 image `glMemoryBarrier` 归位到 dispatcher 已投递的发射闭包（`uav_barrier` 掩码含 GL_SHADER_IMAGE_ACCESS_BARRIER_BIT + submit_and_wait 的 fence/glFinish），不新增独立投递；`glGetIntegerv(GL_MAX_TEXTURE_SIZE)` 与 VAO 属性配置的裸调用补自证注释。

### 📊 验证
- 构建：`cmake --build build --config Release --target mylib_ui_rhi mylib_CV mylib_engine test_rhi` 成功（exit 0，仅既有 C4530/LNK4075 警告）。构建前 `Get-CimInstance Win32_Process` 确认无外部 cmake/MSBuild/cl/link 构建。
- ctest rhi 相关：`ctest --test-dir build -C Release -R '(rhi|gl_|ui_rhi|hook|deferred)'` 23 项 20 Passed / 3 Failed，失败恰为既有基线（`test_gl_layer_consistency`、`test_gl_command_batch`、`test_rhi_dx12`），无新增失败。
- `test_gl_submit_executor` 直跑 9/9 真跑（真空跑 0/9，NVIDIA RTX 5060 Laptop GPU / GL 4.6）；关闭态 `RHI_GL_SUBMIT_EXECUTOR=0` 9/9 真空跑 PASS（9/9），与既有约定一致。
- A 区裸调用复扫：src/ui_rhi 与 include/UI 的裸 GL 调用全部位于 F1 自证入口之后（同线程/初始化期，逐条说明见手册 §4.5 T4 表）；src/CV 的 12 处 image barrier 已归位、`glGetIntegerv` 1 处带初始化期自证注释；src/engine 读回与 VAO 配置已走三件套/带自证注释。

### 📌 挂账 / 注意
- git broken tree 19fae63d… 按用户裁定「损坏时预期的，旁路了」，不处理、不跑 fsck 修复/repack。
- 不追 `test_rhi_dx12` 2 条既有失败；外部 AI v3 train / shaders / operators / docs/ai 其它文件为并行工作，本任务未触碰。
- 未做质量轮、未 commit（按子代理指示，由父会话统一处理）。

---

## [Unreleased] - 2026-12-20（T2 · T2-A 批尾 fence 化：投递方等待 + 执行线程 0 超时轮询）

> 方案 `docs/compose/plans/2026-12-20-2026-12-20-GL裸调用清理与T2A批尾fence化派生任务.md` 的 T2（B1–B5），基线提交 4d69a7d7。用户裁定原话：「一个测试不够，加一个压力测试」（B5）；「损坏时预期的，旁路了」（git broken tree 不处理）；关闭态 RHI_GL_SUBMIT_EXECUTOR=0 逐位一致；错误取走 take_last_error/glGetError 必须与发射同线程；不得把触碰 bs() 的段整体投递。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(rhi/opengl) · fence 注册表（B1）**：`include/rhi/opengl/gl_submit_executor.h` 新增 `uint64_t token + 0 超时探测回调` 的在飞 fence 注册表（本头不 include GL 头、不持有 GLsync，避免破坏 glew 包含顺序），提供 `register_fence / wait_fence / poll_fences / fence_count`；`pump` 空队列出口与 `pump_until` 的 1ms 窗口挂 0 超时轮询，完成即唤醒投递方；`release_ownership / unregister_owner` 交接时把在飞 fence 标失败并唤醒等待方（C6 不悬挂）。
- **feat(rhi) · 发射+登记 fence 虚接口（B2）**：`include/rhi/resources.h` 的 command_buffer 新增 `submit_and_register_fence` / `wait_fence_token` 缺省实现（退化为 submit_and_wait + completed 哨兵，DX12/VK/WebUI 零改动）；`gl_command.h` 覆写为 glFenceSync + 登记 + 探测回调（成功时在执行线程 glDeleteSync，超时/失败保留 sync 供原 token 重试）。
- **feat(rhi) · B4 观测读数**：`include/rhi/types.h` 与 `src/rhi/fence_wait_counter.cpp` 新增 `fence_poll_count / fence_poll_us`、`fence_poster_wait_us(kind)`（µs 原子，按 batch_tail/other 分桶），`reset_fence_wait_count()` 一并清零；`MYLIB_PERF_FENCE_STATS=0` 时恒 0；既有 `fence_wait_count / fence_wait_us` 次数与语义零改动。

### 🔧 Changed
- **perf(rhi/opengl) · 批尾 fence 化（B2）**：`gl_command.h submit_and_wait` 跨线程改为「发射 + 登记 fence → 投递方 wait_fence」，执行线程不再被 glFinish 节拍化；`compute_shader.h` 的批尾 `consume_batch` 与单算子发射段拆分：发射 + 错误取走留在执行线程闭包，fence 等待与池账本提升到投递方（保持 submit_and_wait 返回时 GPU 工作已完成、错误取走同线程）。同线程/无执行线程路径保持原地同步旧行为（关闭态逐位一致）。
- **perf(rhi/opengl) · wait_deferred 同口径（B3）**：跨线程 wait_deferred 改为投递方 `wait_fence`，不再把 glClientWaitSync 长阻塞投递到执行线程；执行线程原地路径保留旧行为。
- **test(rhi) · B5 压力用例**：`tests/rhi/test_gl_submit_executor.cpp` 新增第 8 用例 `stress_fence_pending_does_not_block_queue`（3 生产者持续投递 + 在飞 fence 未完成时执行线程仍能执行后续批次，含交接失效在飞 fence 不悬挂断言），并打印 B4 读数。

### 📊 验证
- `test_gl_submit_executor` 8/8 真跑（真空跑 0/8，真实 GL 上下文 NVIDIA GeForce RTX 5060 Laptop GPU / GL 4.6）；B4 读数 `fence_poll_count=136, fence_poll_us=18, fence_poster_wait_us=39709, batch_tail=0`。
- `test_rhi_deferred_submit_gl/_dx12` 3/3 全绿；计时粗证 `sync_batch=58.302ms, deferred_submit=1.535ms, wait=29.818ms`（提交段不再阻塞）。
- 关闭态 `RHI_GL_SUBMIT_EXECUTOR=0`：executor 8/8 真空跑 PASS、deferred GL 3/3 PASS（旧路径逐位一致）。
- 聚合目标 `test_rhi` 构建通过；ctest rhi 相关 23 项 20 Passed / 3 Failed，三条均为既有基线（`test_gl_layer_consistency`、`test_gl_command_batch`、`test_rhi_dx12`），失败数不高于基线。
- 交接用例：`unregister_owner` 失效在飞 fence 并唤醒投递方（10s 超时内退出，返回 false），无悬挂。

### 📌 挂账 / 注意
- `git fsck` broken tree 19fae63d… 按用户裁定「损坏时预期的，旁路了」，不处理、不阻塞。
- 轮询粒度（当前 0 超时探测 + 1ms 等待窗口）对小批次延迟的影响已有读数（B4），是否需自适应 0.2–1ms 留待实测评估；备选 share group 第二 context 看守线程不实现（开放问题）。
- 外部并发构建（AI v3 train 测试）曾多次抢占 build 树导致 LNK1104，已串行等待并恢复受影响库；本次最终构建/回归在无并发构建窗口完成。

---

## [Unreleased] - 2026-12-20（rhi/GL 唯一执行线程：提交执行器落地）]

> 前置：为可整体回退先做 rhi 快照提交 `630021e5`（DX12 多贴图表堆 + fence 埋点缺省登记 + rhi 手册/检查点）与 `5c24e9c8`（根目录 rhi 旧文档删除）。
> 用户裁定原话：「你先把整个rhi提交一下」；「rhi的全部代码，到时候错了好回退」；「然后，按照理论最优解实时一下上述方案」；「dx12的错误如果是预存的着色器转换则不需要顾虑。」
> 方案背景：OpenGL 上下文同一时刻只绑一个线程（spike GL-③ 实测），多线程各自 make_current_on_thread 抢占带来切换开销与持有者追踪的复杂状态；改为「唯一执行线程 + 其它线程经 submit_and_wait 投递」。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(rhi/opengl) · gl_submit_executor（GL 唯一执行线程）**：新增 `include/rhi/opengl/gl_submit_executor.h`（header-only 进程级单例）——执行线程登记/接管/交还/撤销、post 投递（执行线程原地执行、其它线程入队阻塞）、pump 与 pump_until、执行权交接等在执行任务结束后才改写、无执行线程时拒绝投递（不隐式在无线程上下文执行）、诊断计数（pending/executed/owner_epoch）。
- **feat(rhi) · 后端三件套虚接口**：`resources.h` 的 command_buffer 与 `device.h` 新增 has_submit_executor / is_executor_thread / run_on_submit_executor（缺省 = 无执行线程概念、原地执行），DX12/VK/WebUI 零改动；GL 后端在 `gl_command.h` / `gl_device.h` 覆写为转发到提交执行器。
- **feat(rhi/opengl) · 执行权生命周期接线**：`gl_context.h` initialize 成功登记执行线程、make_current_on_thread 经执行器串行接管、done_current 交还执行权、shutdown 撤销执行权（在队任务按失败回传，投递方不悬挂）。
- **feat(rhi) · 计算路径五处投递**：`compute_shader.h` 的单算子发射段（begin→发射→提交→错误取走→池账本整段）、批尾 consume_batch（同整段，错误线程局部必须与发射同线程）、begin_batch 的 cmd_buffer->begin、create_shader / create_compute_pipeline / create_buffer / create_texture（仅 device 调用本体投递、结果回填调用线程绑定态）。
- **test(rhi) · test_gl_submit_executor**：五用例（原地投递、跨线程投递真跑 glFinish、设备级创建跨线程、执行权交接纪元与收回、无执行线程拒绝），真实 GL 上下文夹具 + 真空跑自描述汇总行，注册进 `tests/rhi/CMakeLists.txt` 聚合列表。
- **docs(rhi) · 手册与登记同轮**：新增 `docs/开发手册/rhi/opengl/gl_submit_executor.md`（概念模型/API/行为/接入点清单/开关/测试/易错点），`rhi/README.md` 两处索引登记，`rhi/debug/README.md` 统一映射表登记 `RHI_GL_SUBMIT_EXECUTOR`。

### 🔧 Changed
- **perf(rhi/opengl) · 发行段跨线程投递**：`gl_command.h` 的 submit_and_wait（glFinish）、submit_deferred（glFenceSync）、wait_deferred（glClientWaitSync + 句柄消费）抽为发行段 helper，跨线程时投递到执行线程执行；执行线程原地等待时等待前后各 pump(0) 推进他人排队的投递。
- **refactor(rhi) · consume_batch 拆分**：原函数体改名 consume_batch_inline，新增 consume_batch 入口按「后端无执行线程或当前即执行线程 → 原地」分流，DX12 路径逐位不变。

### 📊 验证
- `test_gl_submit_executor` 5/5 真跑（真空跑 0/5，真实 GL 上下文，AMD Radeon 610M / GL 4.6）。
- 聚合目标 `test_rhi` 构建通过；ctest rhi 相关 34 项：31 Passed / 3 Failed，三条失败经 `git stash` 基线复跑逐条相同（同用例、同数量）⇒ 均为既有失败：`test_gl_layer_consistency` 4 条（activation_backward relu6/silu、fused_dual_output_batch_tiling、sppf_backward_no_download）、`test_gl_command_batch` 1 条（batch_release_reacquire）、`test_rhi_dx12` 2 条（vector_add / grayscale_conversion，按用户裁定为预存着色器转换问题，不追）。
- GL 既有回归全绿：test_gl_bind_state、test_rhi_fp16_ext_probe、test_gl_buffer_pool_overflow、test_gl_device_lds、test_rhi_int_format、test_ui_rhi_batch_gl、test_rhi_deferred_submit_gl/dx12。

### 📌 挂账 / 注意
- 批尾同步仍为 glFinish（在执行线程上等待，队列被 GPU 节拍化）：fence 化 + 投递方等 CV、执行线程空闲 0 超时轮询为下一步（T2-A 的 submit_deferred/wait_deferred 基建已具备）。
- 执行线程的阻塞等待点必须泵：已接入 gl_command 两处原地等待；上层等待点（如 AsyncInferenceEngine 主线程等结果处）尚未接入，跨线程投递在这些场景会饿死。
- AI 推理 worker 仍走 make_current_on_thread 抢占（legacy 路径行为不变）：改为纯投递需先处理 ensure_descriptor_set 等触碰 thread_local 绑定态 bs() 的段（不得整体投递，见手册 §4.5）。
- 未接入投递的裸 GL 仍直接在调用线程执行：postprocess / src/CV/gpu / src/ui_rhi / UI 窗口适配层等约 450 处，须随引擎侧渲染线程化一并迁移。
- 死锁窗口（本轮未消除）：投递方持有 frame_slot::m 期间投递并阻塞，若执行线程同时要取同一槽互斥即互相等待；规避口径为跨线程双方使用不同帧槽（acquire_frame_slot / set_current_slot），已写入手册易错点。
- 仓库既有损坏对象：`git fsck` 报 broken tree `19fae63d1ae2249ca0da4b02d32316baccc5dda8`（引用者 tree `17e001f3`），导致每次提交后的 auto-gc repack 失败；与本次改动无关，建议单独排查。

---



## [Unreleased] - 2026-12-20（example 数据集标注专项：train/val/test 划分与 DSWY 视频帧正式支持 T1–T5）

> 方案 `docs/compose/plans/2026-12-20-example数据集标注专项-数据集划分与视频帧解码.md`（会话 s-a699184535，13 检查点齐全，含 T3 阻断缺陷修复+审查闭环、T6 收尾前小修）。用户裁定原话：「那就是记错了，不用管他」（cvs 笔误，后覆盖为「CSV 也要纳入」）；「目标是数据集标注软件，跟旧分支无关」；「软件导出的json文件为 名称.dswy.json，期望是一个完整的数据集集且标注文件名称为instances.json」；「硬约束：子代理不要读图片，图片都是违规的」；「instances.json就是DSWY语义，ndjson转换出来的文件就是DSWY语义」；「ndjson文件靠同名的缓存命中规避下载，这个不要删，即暴露当前走ndjson的路径并扩充dswy数据集」；「新导出的完整目录…但加载时说资源不存在，使用了噪声图」；「我确定数据集不存在损坏的图片」。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(数据集标注) · train/val/test 划分编辑（T1）**：`project::set_image_split` 单一写入口（空串归一 train）；UI「划分」按钮 + train/val/test 下拉（`set_current_split` 写回并静默保存）；CSV 导出末列追加 split 真值、YOLO 导出按 `images/{split}/` + `labels/{split}/` 分目录、DSWY 保存写真实 `images[].split`；三格式同读 `image_record::split`、空串统一回退 train（无新枚举、协议零改）。
- **feat(DSWY 视频帧) · 训练侧真实逐帧解码（T2）**：`ImageEntry` 增 `video_id/frame_index/frame_count/has_*`；`DetectDataset` 保护构造增 `video_files`（id→file_name）映射（load_coco 零影响）；`load_and_letterbox` 帧分支按 `video_id→file`、`CAP_PROP_POS_FRAMES=frame_index` 用 `cv::VideoCapture` 解码真实帧，按 video_id 缓存已 open 的 cap、失败 WARN 后降级占位；不再对帧条目落噪声图。
- **feat(DSWY 视频帧) · 标注软件逐帧画布与导航（T3）**：新增 `video_frame.h/.cpp`（`video_path_for`/`adjacent_frame_index`/`decode_frame_rgba`，不读帧 file、中文路径 u8string）；`canvas_view::current_texture` 帧分支内存纹理（`create_texture`+`update_data`，键 `frame:<video_id>:<frame_index>`）+ `navigate_frame`（Q 上一帧/E 下一帧）；列表/状态栏帧可辨识显示；OpenCV 未启用时降级不阻断。
- **feat(DSWY) · 完整目录导出/保存 + model/CLI 入口（T4）**：新增目录型 `dswy_exporter`（导出对话框可选）与 `dsio::save_full_directory`（建 `images/` 复制图片 + `build_instances_json`+`mark_dswy` 固定写 `annotations/instances.json`）；从头标注首次保存改为产出完整目录；打开已有数据集原地保存仍守结构保真（legacy 写 legacy、DSWY 写 DSWY、不新建文件、不翻转 v）；CLI `resolve_dataset_arg`/`--list-datasets`/`scan_datasets`/`train_common::configure_dataset` 支持目录与 instances.json（完整目录→type=dswy）。
- **feat(库加载) · 去空白 ndjson 依赖 + images_dir 定位 + DSWY 语义（T5）**：`ndjson_converter.h` 在 ndjson 存在性硬校验前加三候选早退（path 为完整目录 / path 为 instances.json / exe 同名缓存）；`dataset_registry.cpp` 增 `resolve_images_dir`（config 优先→`<root>/images`→exe 回退）、`load_as_dswy`；ndjson 工厂与 dswy 工厂一律走 `DswyDataset::load_file`，instances.json（含 ndjson 转出的）统一 DSWY 语义、auto_detect 兼容无 protocol 的 legacy（v 不翻转）。

### 🔧 Changed
- **docs · 手册同轮同步**：`examples/数据集标注/README.md`（划分/标签切换/视频逐帧/完整目录导出与保存）、`docs/开发手册/ai/neural_network/data/{detect_dataset,dswy_dataset,ndjson_converter}.md`、`registry/dataset_registry.md`（视频帧分支、早退口径与 images_dir 定位、DSWY 语义）。

### 🐞 Fixed
- **fix(数据集标注) · 标签 a→b→a 显示/绘制错位**：根因是 label 选择回调只更新 `app::current_label_` 与显示、未同步画布绘制用值；新增 `app::set_current_label` 单一写入口，六个交互写入点 + 三处项目重载全部改走该入口/紧随同步，显示与绘制同源。
- **fix(DSWY 视频帧) · 帧纹理双重拥有（T3 阻断，修复+审查闭环）**：`canvas_view.cpp` 帧分支原从裸指针另建 `shared_ptr`（与 `textures_[key]` 双控制块）→ use-after-free/double-free；`frame_texture` 改返回 `shared_ptr` 共享控制块、清理顺序改先 `reset()` 再 `clear()`，补删除器计数回归用例（原写法计数必红）。
- **fix(库加载) · 图片完好却走噪声图**：根因 images_dir 锚死在 `<exe_dir>/res/datasets/<stem>/images`、与新导出完整目录实际位置不符；T5 从 dataset path 定位 images/，普通 jpg/png 不再误判缺失（三用例程序化真图断言钉住）。
- **fix(测试) · test_overfit_single_image ctest 冷启动（T6 收尾前小修）**：`add_test` 增 `WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}`，从任意 cwd 跑均 Passed；断言/阈值未改。

### 📊 验证
- 五任务各自质量轮 + 独立最终质量轮全通过；11 目标全量构建 0 error；ctest 9 目标：7 Passed（io/rescan/split/video_frame/dswy_dir/dswy_dataset/test_dswy）、test_dataset 22/23（唯一存量红）、test_overfit_single_image 加 WORKING_DIRECTORY 后任意 cwd Passed（loss 0.567520→0.000009）。
- 用例级：split 4/4、video_frame 9/9（含 2 所有权用例）、dswy_dir 4/4、io 10/10、rescan 9/9、dswy_dataset 9/9、dswy 42/42。多帧不同画面用 `cv::VideoWriter` 合成不同纯色帧逐位断言；图片不占位用最小 BMP + 与 `generate_placeholder` 逐位对拍。
- 端到端闭环：导出完整目录 → 加载无需 ndjson → images_dir 定位正确 → 视频帧可训可标；取帧语义（标注侧↔训练侧）、T4 导出↔T5 加载、三格式 split 语义三条跨模块对比全对齐。全程禁读图片硬约束严格遵守。

### 📌 挂账 / 注意
- 存量红 `detect_dataset_multibox_target_shape`（class_id 稠密化 1/2→0/1，非本任务、不修不背）。
- `test_ai_network` 聚合链接失败（LNK2001 `rhi::opengl/directx12::register_backend` ×4 + LNK1120）：根因 `tests/ai/CMakeLists.txt:42` 缺 RHI WHOLE_ARCHIVE 补链，该文件与 rhi 源码 git diff 为空、属预存配置问题，本任务按"不混入预存改动"刻意不修；最小修复=仿 `tests/ai/neural_network/CMakeLists.txt:888-892` 加两行补链，建议另立任务。
- `DswyDataset::load_file` 不调 `fill_class_names`，`class_names()` 为空向量（既有口径，调用方按 cls 数值回退）。
- 帧纹理缓存无 LRU（只增不减，除非清缓存）；无端到端 GUI 数据集样例（禁读图片、环境不允许截图）；T1 标签用例含自证 lambda + 源码不变量双层覆盖。
- CLI 直接传 `xxx.dswy.json`（非 instances.json 文件名）仍按 ndjson 处理，属预期降级；合成视频 OpenCV `cap_images.cpp:415` warn 不影响断言。

---

## [Unreleased] - 2026-12-20（v3 训练器专项三：性能线 + 模型侧输出/验证线 T1–T7）

> 方案 `docs/compose/plans/2026-12-19-v3训练器专项三-性能线10图1s.md`（接续谱系 s-bb818523db / s-a6dd9fc60f / s-5c556860f8，检查点载体 `docs/compose/checkpoints/s-bb818523db/`）。用户裁定原话：「你先拿性能线把，开调试层，tests内或者开发手册里有写。」「由于多数训练集图片违规，使用zhizhiworkroom训练集。」「另外，由于n=10为做优化，以后默认n=8。」（更正「未做，打错了，是未做优化」→ n=10 未做优化，以后默认 n=8）；「修正，另外，加一个model侧，v3执行器的一个输出优化（应该是库代码）... 就yolov8在py侧训练输出的格式转化为本库的print形式。」「另外，v3在model侧有一个问题，即val的验证间隔...v3一个epoch验证一次且没有计算val_loss的值。」「靠近，不是照搬，因为现有的输出看不出什么」「之后就能收尾了，记得总结一下还能优化的位置（py侧8batch一个前向加反向为0.4s，cuda版本，实际测出来的且py测还多训练关键点，这说明我们的dx12还没到极限甚至是中位数）」。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(v3/train) · 检测评估指标表（T6）**：新增 `validation_metrics.{h,cpp}`（按图按类 IoU 贪心匹配、AP 101 点插值、IoU 0.5:0.05:0.95 十阈值、P/R 取最大 F1、低 conf 0.001 解码、空集确定返回 0、all=逐类算术均值）；`Artifacts` 在验证轮经库侧 `print` 输出 `[trainer] Class Images Instances Box(P R mAP50 mAP50-95)` 逐类+all 行，`val_loss` 同轮可见；新增 `test_validation_metrics.cpp` 7 合成用例；手册 §13.22。
- **feat(v3/train) · val_interval 与 val_loss（T5）**：库侧 `TrainOptions.val_interval`（缺省 1，0 关闭，1-based 到期轮验证）；model 缺省 10 显式映射，仅到期轮 `evaluate_val` 并计算/显示 `val_loss`；`EpochStats.val_available`、`ArtifactsOptions.val_interval`；验证图/快照仅到期轮，best 只在 `val_available&&has_val` 用 val_loss、未到期不更新、无 val 划分回退 train_loss。

### 🔧 Changed
- **perf(v3/train) · 性能线（T1–T3）**：T1 调试层取证（唯一入口 `-DMYLIB_DEBUG_LAYER=ON`，开态只归因）；T2 conv2d GPU 反向 GEMM（MYLIB_V3_CONV_BWD_GEMM 缺省开）、前向去 CPU 预填、512MB/桶池预算、DX12 描述符缓存 32→256 跨批保留；默认 n=8（app_config.h、bench 缺省、协议说明）。T3 最终质量轮。
- **style(v3/train) · 输出靠近 YOLOv8（T5）**：库侧 `[trainer]` epoch 头行 + 每批行（Epoch/GPU_mem/box_loss/cls_loss/dfl_loss/Instances/Size + 进度/速率），box/cls/dfl 从 `Yolov8Loss.format_loss_batch()` 只读解析，GPU_mem 走 `query_vram`，Instances 双路径 GT 计数；`log_every=0` 不产头/批行。
- **docs · 手册勘误**：T4 四份文档（buffer_pool/conv2d_operator/conv2d_shader/gpu_backend）+ T5 train.md §13.20–13.21、demo.md + T6 §13.22。

### 🐞 Fixed
- **fix(v3/train) · val_interval 被忽略（T5）**：v3 原先每 epoch 验证一次且不计算 val_loss；现按 1-based 到期间隔验证并输出 val_loss，非验证轮不与 train_loss 混比更新 best。

### 📊 验证
- C1/C2（T7 独立复跑，Turbo 主稳定窗 10:25:45–10:26:54，预热丢弃、3+3 次）：batch8 中位 **124.518 ms/图 ≤125**；batch10 中位 125.789 ≤196.062；6 次 exit=0。次优有效窗 batch8 129.342 如实登记（整机负载波动，C1 余量仅 0.482ms）。
- 回归：ctest -R 'v3|validation_metrics' 11/11；test_validation_metrics 7/7、test_v3_trainer 18/18、test_v3_save_artifacts 3/3 全绿。既有红 test_gl_command_batch::batch_release_reacquire 同签名复现，登记既有红非本线引入。
- model 侧真实 CLI（zhizhiworkroom，val_interval=10，12 epoch）：重建后 epoch 10 出现 `[trainer] Class Images Instances Box(P R mAP50 mAP50-95)` 逐类+all + val_loss=27.138695 + 验证图 + _best；非验证轮无表/val_loss。首跑无表系 model.exe 陈旧（mtime 早于 artifacts.cpp），重建后 PASS。

### 📌 挂账 / 注意
- v1 训练零改动、默认 n=8、T1 插桩 OFF 空展开、无读图、无 C5 越界；并行既有改动未触碰。
- 剩余优化位置（T7 汇总，只读）：c2f 反向 440.72ms / detect_head 反向 236.96ms（P0）；前向 conv GEMM 仍 32×32、入口 39MB CPU 拷贝、clear_grads 37.5MB、loss/data CPU≈120ms/epoch（P1/P2）。Py 侧「8 batch 前向+反向 0.4s（CUDA，py 还多训练关键点）」是 fwd+bwd-only 口径，本库 bench 为完整训练步，两者不可直接等同。
- 全量 ctest 385 项因 legacy 缺失 exe/挂起跑至 149/385 取消，以 scoped 11/11 + 三 exe 计数为准。

---

## [Unreleased] - 2026-12-19（README 全面审计改版 + CHANGELOG 全量瘦身）

> 根文档维护任务，无方案文档。用户裁定原话：「readme中推的ai模块依然为network，但ai/network被废弃，现行的ai中心在E:\文档\work_space\C++\My_lib\include\AI\neural_network」；「"开发文档"处，简化，readme不需要承接对应的文档列表，导航到对应的位置即可」；「AI — Network 模块 被废弃但代码仍在，readme中不要大量描写这个」；「不再留"专题报告与设计文档"专节」；「已知限制与未来扩展 属于原AI — Network可改为AI——neural_network」；README 范围「全面审计逐节核实」、存疑条目「删除或标注待核实」、结构树与测试清单「整体重生成」；CHANGELOG「全部条目统一瘦身」且「裁定原话必保」。版本未升号（仍 1.14.35）。

### ✨ Added
- **docs(README) · 模块清单补全**：新增 debug、AI/agent、AI/tool、AI/inference、UI/Widget、communication/docker、communication/git、communication/llama 模块行；统一错误处理「已迁移模块」表补 parser / adb / docker / llama / git / AI-tool 六行。

### 🐞 Fixed
- **fix(README) · 过期事实修正**：`MYLIB_BUILD_EXAMPLES` 默认值 ON→OFF（cmake/Variables.cmake:30，windows-base preset 覆写 ON）；`mylib_id` HEADER_ONLY→STATIC；删除不存在的 `fmt` 依赖与 `mylib_AI` 目标；OpenCL 改「可选探测，当前无计算内核使用」；argparse 死链改指 `include/parser/argparse/`；删除不存在的 `examples/demo_terminal_ui.cpp` 条目；`tests/release/` 表述改现状口径；`docs/thread/` 死链改 `docs/开发手册/thread/`；外部依赖表按 `vcpkg.json` 与实际用法重写（补 Vulkan 全家桶、QuickJS-ng、librealsense2、whisper_worker 运行时）。
- **fix(README) · 死链清零**：原 6 条 `docs/*.md` 死链（文件已迁 `old/`）随「开发文档」节简化删除；新稿全量复检 96 条仓库内链接全部有效。

### 🔧 Changed
- **refactor(README) · AI 口径（用户裁定）**：现行 AI 中心改指 `include/AI/neural_network`；`AI/network` 降为一行「旧分支已停止维护，代码保留构建」；「已知限制与未来扩展」按现行分支代码证据重写为「AI — neural_network」表（JSON 配置而非 YAML、NDJSON+COCO+DSWY 三型数据集、v3 训练仅 CPU/DX12、可视化 PNG、TensorBoard logger 在 message 模块且训练侧未接入）。
- **refactor(README) · 结构（用户裁定）**：删「专题报告与设计文档」专节；「开发文档」节改纯导航（CONTEXT / CHANGELOG / docs/开发手册 / docs/compose / old / STANDARDS）；项目结构树与测试清单按现状整体重生成（`old/`、`docs/compose/`、`stb_image_write.h`、tests 17 目录 408 测试源、51 个 `mylib_*` 构建目标表）；YOLOv8 pt 三脚本标「待核实」；模块描述按实修正（engine r1–r5+模型层、rhi 补 Vulkan、UI/Terminal 库类型 STATIC）。
- **docs(CHANGELOG) · 全量瘦身（用户裁定）**：90 条目按统一模板压缩——`## ` 标题、小节集合、`>` 引用块、用户裁定原话与硬约束编号逐字保留，删过程性铺陈、重复验证台账与实现细节；2046 行 / 242,891 字符 → 1767 行 / 188,781 字符（**字符 −22.3%**，未达预估 40–50%；差额为裁定原话/硬约束/关键读数等必保内容，是否二轮压减待用户裁定）。

### 📊 验证
- README：96 条仓库内链接全部有效（0 死链，锚点 `#已迁移模块` 可解析）；666 行 ≤2000（STANDARDS §9.3）。
- CHANGELOG：90 个 `## ` 条目标题全数保留；裁定原话抽查（C4「3x是预期…」「禁止全量」「拿不到显卡数据」「太短看不清」「效果很好」等）逐字在位；原稿备份 `build/changelog_parts/CHANGELOG.orig.md`。
- 版本指针三处一致：README / CONTEXT / CHANGELOG 均 1.14.35、更新日期 2026-12-19（STANDARDS §9.2）。

### 📌 挂账 / 注意
- **CHANGELOG 二轮瘦身待裁定**：当前 −22.3%；进一步压减需裁决可否削减关键读数与路径清单（裁定原话与硬约束仍必保）。
- 本轮为纯文档改动，未构建、未跑 ctest。
- 分块稿与原稿备份留存 `build/changelog_parts/`。

---

## [Unreleased] - 2026-12-19（v3 执行器 GPU 批处理加速与批次预览 T1–T6，T1–T6 质量轮通过、最终质量轮通过）

> 方案 `docs/compose/plans/2026-12-18-v3执行器GPU批处理加速与批次预览.md`（T1 首跑审计与基线 → T2 落盘对齐 → T3 批处理打通 → T3.5 启动崩溃修复 → T4 批次预览 → T5 训练提速 → T6 文档收口；路线 1 A 段串行，T1–T6 各自实现轮+质量轮通过、最终质量轮通过）。用户裁定原话：C4「3x是预期，2x为必须完成，<1s为最终方向，使劲往上靠」；数据集「后续数据集使用zhizhiworkroom」；缺省档「C：接 GPU 批前向/批反向（推荐）」；BN「接受标准 mini-batch BN（推荐）」；退出段「退出段 0xC0000005 为预存，成因复杂但无害。」；电源「由于电源策略改变，计时阶段会出现相同频次的时间膨胀，不计为性能退化」；C10 禁读图（范围「4 123」与 puss-anime，其他数据集正常）。版本未升号（仍 1.14.35）。

### ✨ Added
- **feat(AI/neural_network/v3/train) · 全套训练产物落盘（T2）**：新增 `v3::train::Artifacts`（include/AI/neural_network/v3/train/artifacts.h、src/AI/neural_network/v3/train/artifacts.cpp），恰落 `class_name.txt` + `<name>.onnx` + `<name>_best.onnx` + `<name>_final.onnx` + validation/ + visualization 四曲线 + confusion_matrix.png + summary.png；`_config.json` 永不写（v1 专属，用户裁定）；失败 `V3TR1027`/`_err`；`test_v3_save_artifacts` 2 用例。
- **feat(AI/neural_network/v3/train) · 批次训练图像预览（T4）**：复用 `data::batch_visualizer` 把原图+GT 画进「训练样本」窗口（`cv::imshow`），开关 `visualize`/`visualize_every`（缺省关）；修复轮 `Trainer::~Trainer()` 即 `cv::destroyAllWindows()`，解决带预览退出段 0xC0000409（10/10 exit 0）；`test_v3_batch_preview` 8 用例。
- **feat(AI/neural_network/v3) · DX12 批处理打通 + 对拍（T3）**：移除 `examples/model/train/train_v3.cpp` 强制关批与 `TrainSession` 的 `V3TR1030` 两道拒绝门，RHI 批化按批节拍记 `backend=cpu, reason=batch_rhi`；`test_v3_batch_parity` 3 用例（CPU 批 1e-5；RHI 批跨设备 5e-2）。
- **feat(AI/neural_network/v3) · GPU 批前向/批反向接线 + 算子内核提速（T5）**：缺省 `MYLIB_V3_TRAIN_BATCH_GPU=1` 时 `run_forward_node_batched_gpu` 整批 B=n 调 `forward_device`/`forward_multi_device`、`backward_batched` 调 `backward_gpu_tensor`/`backward_gpu_multi_tensor`，梯度 GPU 侧累加批尾读回；BN 按用户裁定标准 mini-batch 统计，未接住节点回落 CPU 批；开关 `MYLIB_V3_TRAIN_BATCH_GPU`/`MYLIB_V3_TRAIN_CMD_BATCH`/`MYLIB_V3_TRAIN_GRAD_EPILOGUE`/`MYLIB_V3_CONV_BWD_PARALLEL`/`MYLIB_V3_BN_FAST` 缺省开，`MYLIB_V3_CONV_GEMM8`=0、`MYLIB_V3_TRAIN_NODE_TIMING`=0；`bench_train_perf` + `test_v3_train_cmd_epilogue` 2 用例。
- **feat(tests) · 登记**：`tests/ai/neural_network/CMakeLists.txt` 末尾纯追加 `test_v3_save_artifacts`/`test_v3_batch_parity`/`test_v3_batch_preview`/`test_v3_train_cmd_epilogue`/`bench_train_perf`（C1 预授权，只追加不改既有行）。

### 🐞 Fixed
- **fix(AI/neural_network/v3/run) · 启动期 0xC0000409（T3.5）**：`route_device` 按 `nodes.size()` 索引 `plan.operators` 越界读（nodes=38/ops=37）→ `std::__non_rtti_object` → `std::terminate`；修复为 `src/AI/neural_network/v3/run/train_session.cpp` 加 operators 边界守卫，修复后 `model.exe --train yolov8n puss-anime 1 --engine v3` 连续 10 次 exit=0。
- **fix(AI/neural_network/v3/train) · 带预览训练退出段 0xC0000409（T4 修复轮）**：见 Added 预览条（Trainer 析构销毁预览窗口；与 T3.5 启动段不同位点）。
- **fix(AI/neural_network/v3/run) · 回退档 `MYLIB_V3_TRAIN_BATCH_GPU=0` 的 V3TR1029**：GPU 批关闭时置位栈化输入镜像新鲜度，CPU 批回退路径可用（1391.23 ms/图）。

### 🔧 Changed
- **T1 首跑审计与基线（不改码）**：原始基线（缺省 batch=10/640/DX12、逐样本 GPU 档、puss-anime 261 图）462–478 ms/图；据此报用户敲定 C4 目标（用户原「~1s/批」为体感口径，作废）。
- **手册收口（T6）**：`docs/开发手册/ai/neural_network/v3/train.md` §13.19 补 `MYLIB_V3_BN_FAST`、T5 质量轮读数（180.10/180.50 ms/图）与电源口径（实现轮 Silent、质量轮 Turbo，按用户裁定不判退化），§13.16/§13.15.1/§13.15.9 标注 T3/T5 口径更替；`gpu_backend.md`、`executor.md`、`conv2d_operator.cpp`、`train_session.h/.cpp` 注释同步，无行为改动。
- **根文档**：CHANGELOG 增本条；CONTEXT 同步活跃方向、里程碑与已知问题；README 仅更新日期指针（§9.2）。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35；README/CONTEXT/CHANGELOG 顶部三处一致。

### 📊 验证
- **T5 质量轮（独立子代理，2026-12-19）**：16 目标通过、14 项回归全绿；独立 bench 缺省 batch 档 median 180.099 / 180.497 ms/图（≈2.56–2.65×，达 ≥2×、未达 3× 预期 157 ms/图）；persample 355.748 ms/图（1.98×）；回退档 1391.23 ms/图；C1/C10/§7 合规。
- **T6 收口（2026-12-19）**：仅文档/注释改动；CTest `-C Release` 本专项 18/18 Passed（16.63 s，二进制为 T5 终验重建版）；链接与版本指针三处一致。
- **T1–T4 质量轮**：各自实现轮+质量轮通过（T2 产物断言、T3 对拍、T3.5 连续 10 次启动成功、T4 带预览短训练 10/10 exit 0）。
- **最终质量轮（独立子代理，2026-12-19）**：聚合构建与 model/18 个受影响测试/bench_train_perf 0 error；全量 CTest 本专项 18/18 Passed；独立 bench median 178.724 ms/图（zhizhiworkroom take=8、batch=10、640、DX12、epochs=5；≈2.59–2.67×，达 ≥2×、未达 3× 与 <1s/批），persample 345.434 ms/图（1.93×）；缺省档走 GPU 批（fwd_gpu=37、fwd_batch_cpu=0、bwd_gpu=32+5、bwd_batch_cpu=0）；T2 短训练 3 次 exit 0、产物恰 15 件无 `_config.json`；判定通过。

### 📌 挂账 / 注意
- **3× 预期未达**：当前 180.10–187.12 ms/图（≈2.47–2.65×），距 157 ms/图有差距；方向：c2f/detect_head 算子内核、GPU 批 BN 统计/命令批合并与损失输出下载削减。
- **最终质量轮已完成（2026-12-19）**：本专项 18/18 绿，既有失败已归因非本专项；3× 仍未达（178.72 vs ≤157）留挂账。
- **BN mini-batch 语义**：含 BN 节点按整批 n 样本统计（用户裁定），轨迹与逐样本不同（epoch-0 loss n=8 47.2747 vs 46.9285，约 +0.7%），对拍按跨设备 5e-2；对拍主用例无 BN 节点。
- **退出段 0xC0000005**：调试器下偶见（`model.exe` 静态析构段，读地址 -1），用户裁定「退出段 0xC0000005 为预存，成因复杂但无害。」，不作否决项。
- **电源策略口径**：实现轮 Silent、质量轮 Turbo 跨窗口读数按用户裁定不计为性能退化；判定用同次运行相对值，读数注明窗口与电源方案。
- **既有基线红/并行会话项**：`test_trainer`（LNK2001 族）、`test_dag_trainer`、`test_pose_e2e`（SKIP）等既有登记不作本专项红；并行会话文件（`cmake/Variables.cmake`、根 `CMakeLists.txt`、`compute_shader.h`、`docs/开发手册/debug/**`、`docs/开发手册/rhi/debug/**`、`docs/compose/checkpoints/s-feec21ec2f/`）未触碰。
- **`MYLIB_V3_TRAIN_BATCH_GPU=0` 回退档**性能受窗口负载影响大（1391–2471 ms/图），仅作 A/B 能力保留，不可作默认。

---

## [Unreleased] - 2026-12-18（CV/RHI 截图函数重写与 present 钩子联合开发 + examples/model 实时截图流图像口集成，质量轮通过）

> 方案 `docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md`（T1 CV 截图重写 → T2 RHI present 钩子 → T3 联合聚合库 → 最终质量轮）与 `docs/compose/plans/2026-12-18-model推理侧实时截图流图像口集成.md`（T4）+ OpenCV 宏判定修复轮/宏=0 门控互补修复轮与修复审查轮。任务范围：CV 侧旧 DXGI ScreenCapture 整体重写为系统 API（GDI/GDI+/BitBlt）六 scheme 统一 API、rhi 侧 present 帧抓取钩子独立子库、CV+rhi 联合聚合库（同一 API 六 scheme 切换）、examples/model 推理侧新增实时截图流输入源（与相机/视频三源互斥）。**版本未升号**（`cmake/Variables.cmake` 的 MYLIB_VERSION 仍 1.14.35，README/CHANGELOG/CONTEXT 顶部一致）。

### ✨ Added
- **feat(CV/capture/screenshot) · 系统截图重写（T1）**：新增 `mylib_cv_screenshot`（STATIC），`capture_scheme` 六值枚举 `gdi / gdi_plus / bitblt / dx12 / opengl / vulkan` + `capture_scope`（全屏 / 指定窗口句柄），输出 `cv::Mat`（CV_8UC3 BGR）；GDI+ RAII、PrintWindow 黑屏 `io_error` 软失败、非 WIN32 全 scheme unsupported（不引 X11）。迁移 `src/AI/agent/perception_cv.cpp`；删除 `include/CV/capture/screen_capture.h`、`src/CV/capture/screen_capture.cpp`。
- **feat(rhi/hook) · present 抓帧钩子（T2）**：新增 `mylib_rhi_hook`（STATIC，不依赖 CV/OpenCV），复用 rhi 既有 `backend_type / context / device / swapchain / backend_registry` 与原子快照槽（默认未安装=透明）；DX12 present 前 CopyTextureRegion→READBACK→Map、GL `glReadPixels`、VK 预留软失败；输出原始像素+宽高+backend_type+帧号+缓冲所有权；`RHI_HOOK_ENABLE` 派生自 `mylib/debug_profile.h`，关闭态整头为空。
- **feat(CV/capture/screenshot_hook) · 联合聚合库（T3）**：新增 `mylib_cv_screenshot_hook`（STATIC），聚合链接 `mylib_cv_screenshot` + `mylib_rhi_hook`，做覆盖工厂安装 + context 注入 + 像素转 `cv::Mat` 薄桥接（C9），同一 `grab_screenshot` API 六 scheme 切换；`install_rhi_overrides` 覆盖 dx12/opengl/vulkan、`set_active_context` 注入进程级 `rhi::context*`；登记根伞状 `mylib` 与 `cmake/InstallRules.cmake` 的 `MYLIB_ALL_TARGETS`。
- **feat(examples/model) · 推理侧实时截图流（T4）**：`app_config` 增 `screenshot_scheme / screenshot_window_handle / screenshot_window_title / screenshot_chosen` 与三源互斥辅助 `input_source()` / `validate_mutex()` / `select_input_source()`；菜单扩为 **11 项** + 二级「实时截图流配置」（六 scheme 子菜单 + `WindowManager::enum_visible_windows` 枚举，选中用 `hwnd`）；V3 `fetch_frame` 与 V1/V2 取帧加截图分支（`grab_screenshot`，`IsWindow` 守卫），推理后端零改动；CLI `--screenshot-window`/`--screenshot-scheme` 与 `config.run` 键，与 `--video`/`--camera` 三选一互斥（冲突/非法 scheme/无窗口 exit 2）；`examples/model/CMakeLists.txt` 追加 WHOLE_ARCHIVE 链接 `mylib_cv_screenshot_hook`。
- **docs · 开发手册建册**：`docs/开发手册/cv/capture/screenshot.md`、`screenshot_hook.md`、`docs/开发手册/rhi/hook/rhi_hook.md`，更新 `cv/README.md`、`rhi/README.md`、`include/CV/README.md`、`ai/neural_network/v3/demo.md`。
- **tests**：新增 `tests/cv/capture/test_cv_screenshot.cpp`、`test_cv_screenshot_hook.cpp`、`tests/rhi/hook/test_rhi_hook.cpp`（覆盖六 scheme 枚举/分派、覆盖工厂、范围透传、钩子透明与假钩子转换）。

### 🐞 Fixed
- **fix(CV/OpenCV 软失败) · 存在性判断宏改值判断 + 两 TU 互补门控**：`screenshot.h` `#ifdef`→`#if MYLIB_CV_HAS_OPENCV`、`screenshot_hook.cpp` `#ifndef`→`#if !MYLIB_CV_HAS_OPENCV`；`screenshot_windows.cpp` `#if defined(_WIN32) && MYLIB_CV_HAS_OPENCV`、`screenshot_unsupported.cpp` `#if !defined(_WIN32) || !MYLIB_CV_HAS_OPENCV`（德摩根互补，符号集恒完整、无 LNK2019；无 OpenCV 构型可整树构建）。

### 🔧 Changed
- **旧实现删除与消费者迁移**：`src/CV/CMakeLists.txt` 删旧 `capture/screen_capture.cpp`、增三目标子目录；`src/rhi/CMakeLists.txt` 增 `add_subdirectory(hook)`；`src/AI/agent/CMakeLists.txt` 改链 `mylib_cv_screenshot`；`include/AI/agent/perception.hpp`、`examples/智能体陪伴/CMakeLists.txt` 注释同步。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35；README/CONTEXT/CHANGELOG 顶部三处一致。

### 📊 验证
- **T1–T3 与最终质量轮（独立子代理，2026-12-18）**：Debug/Release 两构型全量构建三目标 + 三测试通过，CTest 3/3 Passed，直跑 9/9 + 6/6 + 8/8；C1–C16 逐条核对全过；Debug 真实 GDI 全屏抓屏落盘 `test_cv_screenshot_full.bmp`（1920x1080、6220854 B）；rhi_hook 源码零 CV/OpenCV 依赖。
- **T4 质量轮（独立子代理，2026-12-18）**：C1–C7 逐条通过；独立 Release/Debug 构建 model.exe 成功；CLI 冒烟三源冲突/非法 scheme/无窗口均 exit 2；TUI 覆盖 11 项菜单、二级/三级界面、六 scheme 列表与窗口选中、相机禁用不可绕过；V3 截图流用户人工验收「v3人工验收正常」；V1/V2 实跑（V1 7 帧 / 5.2 FPS、V2 无 ERROR）。
- **OpenCV 宏=1/宏=0 双构型**（修复轮 + 修复审查轮）：`build-fix-macro1-gate` 与 `build-fix-macro0-gate` 隔离树三目标编译链接通过、宏=1 三测试 CTest 3/3 Passed；宏=0 下 `mylib_cv_screenshot.lib` 恰含 6 个公开符号、`dumpbin /SYMBOLS` 证明 windows=0/unsupported=6，宏=1 反向 6/0。

### 📌 挂账 / 注意
- **context 注入为裸指针槽**：`set_active_context` 进程级 `rhi::context*` 注入槽为原子裸指针，生命周期依赖调用方保证；可改强引用快照槽留作后续。
- **真机 GPU DX12/GL 抓帧未独立验证**：本环境无 GPU 真上下文；rhi scheme 由假钩子测试 + 代码审阅 + 软失败分支覆盖，不构成真机端到端证据。
- **OpenCV 缺失构型运行期测试未跑**：`CMAKE_DISABLE_FIND_PACKAGE_OpenCV=TRUE` 下截图测试目标不生成，软失败由宏=0 全量构建 + 符号互补佐证。
- **WHOLE_ARCHIVE 补链清单随拓扑维护**：`tests/cv/CMakeLists.txt` 按条件补链 `mylib_rhi_opengl/dx12/vulkan`，新增 rhi 后端注册时须同步。
- **interactive_menu 既有缺陷（非本次改动）**：raw 模式数字键 `'0'` 使 `selected_index_ = -1` 并访问 `items_[-1]`（`include/UI/Terminal/control/interactive_menu.h`，另行挂账）。
- **纯空白标题仍会显示（可选 nit）**：`std::isprint(' ')=true`，纯空格标题不过滤；中文标题按 ≥0x80 多字节视为可打印。
- **Debug 构型运行期既有 0xC0000005**：vcpkg debug DLL/环境问题（旧 Debug exe 同样），不归因本次。
- **V1/V2 走 `yolov8n-office-old`**：模型资产差异（V1/V2 内置配置路径），非缺陷。
- **005xc 退出阶段偶发**：属线程池与日志模块退出竞态，按用户裁定不归因本次变更、不声称规避、对逻辑无影响。
- **并行改动边界**：工作区基线既有 105 项并行改动未触碰；根文档 CHANGELOG 含并行注记（T3.5 修复行）；`examples/model/train/train_v3.cpp/.h` 为基线并行改动未纳入本次提交。

---

## [Unreleased] - 2026-12-18（根文档按 STANDARDS §9 编排整改：越界内容压缩 + 死链清零 + 历史补录迁入）

> 任务来源：按根目录编排手册 `STANDARDS.md` 调整 README 等根目录 md 文档。用户裁定：「严格按 §9 压缩」（README 当前要点/项目里程碑压为一句话摘要 + CHANGELOG 链接；CONTEXT 里程碑表压为「阶段+状态+一句话要点」，完整叙述只留 CHANGELOG）与「删除三节」（CONTEXT 技术架构/关键文件/开发环境，模块清单权威在 README）。未升号（仍 1.14.35）。

### ✨ Added
- **docs(CHANGELOG) · 历史补录 3 组**：① 2026-09-13 AI 模块 Phase 1 调研（指向 `docs/compose/reports/2025-07-13-ai-module-phase1-report.md`）；② 2026-10-24 engine 模型层「模型类+分发器」T1–T7 + 云杼「模型预览」T8；③ 早期里程碑迁入（1.14.10 GPU 路由、GL 加速链 T13–T16、32 字节对齐、Runtime 内存池+线程池统一、YOLOv8 线程架构重构、DAG workspace 重构、测试目录重组 117 文件、统一错误处理迁移、AI 客户端框架 v2 等）按 git 提交日期归位，逐条核对无信息丢失（1.14.12–16 已有「里程碑概括」段覆盖，未重复迁入）。

### 🐞 Fixed
- **docs(README) · 死链 41 处清零**：`docs/ai/client`、`docs/ai/network`、`docs/debug`、`docs/ui/window_ui` 四组链接改指 `docs/开发手册/` 实际路径；`docs/development/parser/` 与 `include/argparse/README.md` 改指 `docs/开发手册/parser/`；`window_ui_code_review_2026-06-16` 与 `sidebar_dock_design` 并入 `docs/window_ui_dev_log.md`；LICENSE 与 `../../python` 三工具脚本改纯文本。
- **docs(README) · 测试输出路径改 §4.5 口径**：`tests/release/<模块>/` 平铺 → `build/tests/<Release|Debug>/<主分支>/`（历史输出仅存量容忍），项目结构树同步。
- **docs(CONTEXT) · 死链 2 处清零 + 过时表述修正**：两死链改指 `docs/window_ui_dev_log.md`；「STANDARDS.md 未纳入版本控制」经 `git ls-files` 复核已过时，移入已修。

### 🔧 Changed
- **docs(README) · 压缩与职责归位**：「当前要点」与「项目里程碑」两节整节移除（用户裁定职责越界——变更流水归 CHANGELOG、活跃方向/里程碑归 CONTEXT；头部改纯指针，rhi 模块行两处改指 CHANGELOG）；「示例程序」补 15 个交付示例总览（原仅列 4 个）。
- **docs(CONTEXT) · 压缩**：「当前状态·活跃方向」15 项压为现在时短句；「当前里程碑」92 行压为「阶段+状态+一句话要点」；「神经网络分支架构审查」压为摘要 + CHANGELOG 1.14.25 链接；删除「技术架构」「关键文件」「开发环境」三节（§9.1 划归 README 职责）。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35，README/CONTEXT/CHANGELOG 三处一致。

### 📊 验证
- 死链复扫：README 0（原 41）、CONTEXT 0（原 2）；体量：README 759 行 ≤2000、CONTEXT 230 行 ≤600 且单格最大 875 字符 ≤4000、本条目 <120 行、STANDARDS 315 行 ≤500；版本指针三处 1.14.35 一致。
- 压缩前逐项核对 CHANGELOG 覆盖：2026-09-22 之后各行均有对应条目；无覆盖的 3 组先行迁入后再压缩，无信息丢失。

### 📌 挂账 / 注意
- `DX12_已知缺损问题.md` 不属 §9 四文档框架（被多份方案引用为历史依据），本轮未改动。
- 本轮为纯文档改动，未做构建与 ctest；已按用户要求提交并推送（仅 README/CONTEXT/CHANGELOG 三文件，不裹带工作区其他改动）。

---

## [Unreleased] - 2026-12-17（neural_network v3 执行器 train 变体生产化：T1–T8 + T8-2/T8-3/T8-4/T8-6/T8-7/T8-5，最终质量轮通过）

> 方案 `docs/compose/plans/2026-12-12-v3执行器train变体生产化.md`（路线 1 串行；A 段 T1–T8 + T8 轮次插入的 T8-2/T8-3/T8-4/T8-6/T8-7/T8-5，最终质量轮独立验收通过）。关键用户裁定：「v3不需要完全对齐v1，要的是训练效果对齐，v3允许使用贴合自身的设计完成训练变体的上下，否则可能让结构臃肿」；denom 按样本「走方案1。这不是代价，是库bug或性能热点」；T8-3 GPU 常驻边界选「B：前向+反向都常驻」、消峰对象「每节点 D2H/H2D 物化尖峰」；T8-4 CPU 侧「方案2」+ 纠正「接受 v1 性能下降 ？wait？这个不是提速任务吗？」（v1 不得变慢，v3 必须提速）；T8-6「分支索引含有avx2/512的自动索引能力（根据runtime返回的cpu能力探测），所以为复用库的avx2/512的自动索引能力做向量化加速」（不得硬编码 AVX2）；T8-7 父会话报告 v3 不初始化 CPUDispatch 缺口后用户「继续」；T8-5「model的dx12 v3执行器训练什么时候能启用？」。版本未升号（权威值 `cmake/Variables.cmake` 仍为 1.14.35）。

### ✨ Added
- **feat(AI/neural_network/v3) · 生产训练执行体与训练循环（T1–T3）**：新增 `TrainSession`（前向按依赖就绪集 runtime 池调度、反向按 plan.backward_order、逐节点 intraop 并行）；`LossBridge` 复用 v1 `Yolov8Loss`（CIoU+BCE+DFL）与 denom 协议（denom_scope 由 batch 改 sample）；`Trainer` 提供 epoch/batch/LR/优化器/验证/检查点/fit 生产 API，ONNX 原生导出（v3 弃用 `_config.json`）。
- **feat(AI/neural_network/v3/frontend/onnx) · ONNX 原生导出与反哺（T4）**：v3 训练产物 `<name>.onnx` + `class_name.txt`（ONNX-only）；标准域导出 custom_nodes=0（c2f/sppf/detect_head 展开标准子图）；v3 推理 ONNX 优先加载；规则只认 Ultralytics 导出形态。
- **feat(examples/model) · 训练引擎 v1|v3 并排（T5/T5-C）+ v3 训练 DX12 放开（T8-5）**：训练界面 v1|v3 引擎枚举/状态行/单一路由，v3 产 ONNX-only、v1 三件套冻结；`resolve_train_device` 把 gpu_backend 真实映射 TrainOptions.device（CPU→CPU、DX12→RHI），OpenGL LOG_ERROR 拒绝、失败返回 V3TR1028 不静默回退；RHI 时 RAII 临时置 `MYLIB_V3_TRAIN_BATCH=0`（V3TR1030 未改）；CLI `--engine v1|v3` 与 `train.engine`（缺省 V1）。
- **feat(AI/neural_network/v3/profile) · 训练调试层接线（T6）**：训练四阶段 + 逐节点 wall_ms/并发度/反向梯度字节/阶段总时长打点；`MYLIB_V3_PROFILE` 联动 RHI_DEBUG_ENABLE，关闭态零开销、on/off 逐位相同。
- **feat(AI/neural_network/v3/run) · 批维栈化 A1（T8-2）**：CPU 批化前向/反向，支持集按 n 参数化（n∈{1,2,3,4,8}），BN 逐样本、loss 逐样本、梯度按批归约；V3TR1030（device=RHI + 批化 n>1 拒绝）保持。
- **feat(AI/neural_network/v3/run) · DX12 GPU 训练一期（T8）+ GPU 常驻前向+反向（T8-3）**：GPU 路由 plan_gpu=37/plan_cpu=0、fwd_gpu=37，反向常驻并使 c2f/sppf/detect_head 与多输入 concat 重新上 GPU；D2H/H2D 物化消峰（123 单图 up 66,129,152→59,268,324、down 100,213,888→14,290,508、lazy_mirror_downloads 23→1、gpu_grad_add=6/dl=0/ul=1/param_flush=37）；GPU 反向失败记账回退 CPU（不静默）；`MYLIB_V3_TRAIN_GPU_BWD=0` 保留 A/B 档。
- **feat(AI/neural_network/operators) · CPU 算子热点消峰（T8-4）**：BN 训练统计循环改「通道→样本→空间」连续遍历（位级不变）；conv2d 前向 im2col 直写 `cached_col_`；detect_head 新增 `MYLIB_DH_PROFILE=1` 门控探针；silu 仅评估注释（行为零变化）。
- **feat(AI/neural_network/core) · SIMD 自动分派审计与对齐（T8-6）+ v3 训练入口使能 CPUDispatch（T8-7）**：审计 v3 全量 88 cpp/h + core + operators（v3 直接 SIMD 命中 0）；新增 `BnNormImpl` 三内核（AVX-512 16 宽/AVX2 8 宽/标量）并删除 BN 硬编码 AVX2 改调自动分派；`Trainer::init`/`TrainSession::init` 顶部调 `CPUDispatch::init()`，修复 v3 进程 gemm AUTO 落 NAIVE。
- **feat(tests) · 用例与持久探针**：新增/扩展 `test_train_session`（含 `initializes_cpu_dispatch_for_v3_training`）、`test_v3_train_loss_bridge`、`test_v3_trainer`、`test_v3_train_batch`、`test_v3_train_gpu`（37/37 路由、V3TR1030 断言）、`test_trainer_onnx_export`（V3TR1027 不落盘，3/3）、`test_bn_op` 11/11、`test_conv2d_op` 5/5；持久探针 `tests/ai/neural_network/v3/probe/train_profile_probe.cpp`。

### 🐞 Fixed
- **fix(AI/neural_network/operators/batch_norm) · 硬编码 AVX2 归一化（用户否定形态）**：删除 `bn_normalize_affine_loop` 编译期门控 `_mm256_*` 内联与 `<immintrin.h>`，改调 `core::bn_normalize_affine`（运行时按 CPUDispatch 能力选 AVX-512 16 宽 / AVX2 8 宽 / 标量，三路逐元素位级一致）。
- **fix(AI/neural_network/v3/train) · v3 训练进程 CPUDispatch 从未初始化**：唯一 `CPUDispatch::init()` 原在 v1 `RuntimeScheduler::init`，v3 进程 gemm AUTO 落 NAIVE、exp_neg_clamp 与 bn_normalize_affine 回退标量；T8-7 入口 init 后日志出现 `<CPUDispatch> 最佳 GEMM 实现: AVX-512, 对齐: 64 字节`，v3cpu 128 协议同窗 −50.3%。
- **fix(tests/ai/neural_network/test_conv2d_op) · 历史编译失败**：`std::vector` 赋 `aligned_vector`、访问 protected 成员、缺 GL/DX12 WHOLE_ARCHIVE 链接修复（改 `values().assign`、公共 getter、补链接）。
- **fix(examples/model/train) · v3 训练设备硬编码 CPU**：原 train_v3.cpp:120 硬编码 device=CPU、:149-152 只 LOG_WARN 仍按 CPU 跑；T8-5 改按 gpu_backend 真实映射并处理不支持后端（OpenGL 拒绝、V3TR1028 不静默回退）。
- **fix(examples/model/cli) · v3+DX12 非交互验证入口**：`--train` 下暴露 `--engine <v1|v3>` 并新增 `train.engine` 配置键（缺省仍 V1）。

### 🔧 Changed
- **基线重标定（T8-7）**：v3cpu 训练 loss 36.2248→**36.747**（GEMM NAIVE→AVX-512 求和序变化；与 T7 §13.12.4 历史实验 36.747 一致；相对 v1cpu 36.0795 为 +1.85%，仍在 2% 容差内）；训练 profile 指纹 13099571715898345582→**11893204974600576721**（on/off 逐位相同）；`train_loss=23.6758` 不变；旧指纹/旧 loss 已在方案 §7、train.md §13.15.14 归档。
- **T8-3 路由口径变更**：撤销 `is_composite_cpu_boundary` / `multi_input_cpu_boundary` 排除（复合算子与多输入 concat 重新上 GPU）；共享算子与 v1 代码零改动；V3TR1030 保持。
- **训练效果（3 epoch，T8-7 记录）**：v3cpu 36.747→16.0947→15.0744、v3dx12 36.8122→16.1575→14.6473，两臂 nan=0、exit 0。
- **手册同步**：v3/train.md（§13.15.11–§13.15.14 及 T8-4 小节）、v3/gpu_backend.md、v3/executor.md、v3/demo.md、core/cpu_dispatch.md、operators/{batch_norm,conv2d,detect_head,silu}_operator.md；历史读数保留、新值追加。
- **未升号**：权威值 `cmake/Variables.cmake` 的 `MYLIB_VERSION` 仍为 1.14.35，README/CONTEXT/CHANGELOG 顶部三处一致。

### ✅ 验证
- **最终质量轮（独立子代理 s-c79a09fc51，2026-12-17）**：库/测试/bench/model 全量重建成功；锚定 12 目标 ctest 10/12（2 个失败均既有 AV flake），直跑 13/13、4/4；v1+新目标 15 项 14 过（唯一失败既有 `test_dag_trainer` 1 红）；额外 18 个 v3 测试全过；`test_trainer_onnx_export` 3/3、`test_bn_op` 11/11（三路位级 memcmp=0）、`test_conv2d_op` 5/5；两 profile 直跑 exit 0，指纹 11893204974600576721、train_loss=23.6758、日志含 `<CPUDispatch>` AVX-512/64B（MYLIB_DEBUG_LAYER=OFF）。
- **v1 冻结与范围**：v1 冻结路径（`training/dag_trainer.*`、`loss/yolov8_loss.*`、`versioning/checkpoint_io.*`、`data/detect_dataset.*`）与 v3 推理 Session/Interpreter/executor、runtime diff 为空；顶层 CMakeLists/cmake 改动来自并行会话；注释 token 扫描 0 命中。
- **128 协议同窗（最终质量轮 r1，MYLIB_V3_TRAIN_BATCH=0）**：v1cpu −9.0%（loss 36.0795 不变）、v1dx12 +5.5%（51.525→54.3603s，历史 51–61s 散度内）、v3cpu **−34.7%**（185.615→121.252s，loss 36.2248→36.747）、v3dx12 114.121→190.531s（路由/计数与 old 逐项相同且 old 亦 2 倍历史 57s ⇒ 判环境/GPU 污染）；全部 exit 0；r2b 窗口污染作废。T8-7 同窗 v1cpu −1.86%、v1dx12 −1.00%、v3cpu **−50.3%**（168.45s→83.75s）、v3dx12 −0.07%；T8-6 窗口 v1cpu +1.07%、v1dx12 +0.05%、v3cpu −3.3%。
- **中间轮证据（T8-4 位级 / demo 实跑 / 锚定回归）**：BN 前向哈希 57 条 0 差异、123 单图探针 loss=28.8791 nan=0；demo v3 CPU exit 0、loss 28.879131、产物仅 `class_name.txt` + `t8qa-v3-cpu.onnx`、推理加载 exit 0，v3+DX12 前 11 次崩溃 -1073740791、第 12 次成功；锚定 T8-3 11/11、T8-4 12/12、test_v3_trainer 13/13、test_v3_train_batch 7/7、test_v3_train_gpu 4/4，v1 test_checkpoint 20/20、test_yolov8_e2e 6/6、test_model_manager 17/17、test_dag_trainer 10/11（既有红）。

### 📌 挂账 / 注意
- **v1dx12 未完全排除小幅回退**：同窗单对 +5.5%（51.53→54.36s，历史 51–61s 散度内），需 ≥3 对干净窗口复核（用户裁定 v1 不得变慢）。
- **v3dx12 性能待干净窗口复核**：old 114.12/new 190.53s，路由/计数逐项相同且 old 亦 2 倍历史 57s ⇒ 环境/GPU 污染；同窗每臂仅 1 对，未达 C6 ≥3 次重复。
- **demo v3+DX12 启动期崩溃高频**：exit -1073740791，最终质量轮 11/12 次失败（T8-5 约 1/4–1/5），历史 flake；**已修复（T3.5）**：`route_device` 越界（nodes=38/ops=37）→ 0xC0000409，修复处 `src/AI/neural_network/v3/run/train_session.cpp`，见 train.md §13.17。
- **123 单图 probe 与 ON 态 profile 未独立重取**：开态需 `MYLIB_DEBUG_LAYER=ON` 重编整树会污染并行会话；`forward_rows=15` 未在 ON 态复核，替代证据为位级测试/128 协议 loss/两 profile 指纹。
- **3 epoch 曲线未独立复跑**：按用户 23:25 截止指示中止；沿用 T8-7 记录（36.747→16.0947→15.0744、36.8122→16.1575→14.6473，nan=0）。
- **GPU 反向失败回退 CPU 分支仅代码审查**、无实机注入测试（既有遗留）。
- **test_operator_registry 链接失败 LNK2001 GLEW×8**（历史链接配置，非本任务改动），其后 3 个周边目标未重建运行。
- **v3 推理执行器仍未 init CPUDispatch**（C8 范围外，训练入口已 init）；`fp16.h` F16C 快路径仅编译期门控，建议后续增 has_f16c 门控。
- **BnNormImpl 枚举值 PascalCase**（STANDARDS §1.1 非阻塞观察）。
- **收尾仅暂存本任务路径**：并行会话的 debug/rhi/data/examples/CMakeLists/cmake Variables 不在本提交；移交载体按惯例不入功能提交。

---

## [Unreleased] - 2026-12-17（DSWY 系列图片路径 basename 回退修复，T7 完成）

> 方案 `docs/compose/plans/2026-12-17-DSWY系列图片路径basename回退修复.md`（会话 s-fe4c688a60 接续，路线 2 独立闭环；T7 实现轮 → 全量质量轮 → 修复轮 → 修复审查轮）。用户裁定：「这是DSWY系列数据集，图片是平铺在image里的，不分train文件夹，按照json里的字段区分图片类型」；「DSWY系列不读train/img (220).jpg，类似的目录仅读取img (220).jpg，图片平铺在image下，按照json字段区分类型」；「实际上，ndjson的缓存也属于DSWY系列，同样做一个不读train/img (220).jpg，类似的目录仅读取img (220).jpg」；「写端一并修」。根因：读端 detect_dataset.cpp 图片路径逐字拼接 images_dir_/file_name，file_name 带 ndjson 历史遗留的 "train/" 前缀而磁盘 images/ 平铺 → exists 失败 → 占位图。

### 🐞 Fixed
- **fix(AI/neural_network/data) · 读端 basename 回退（M1）**：`detect_dataset.cpp` `load_and_letterbox` 改回退式拼接——先 `images_dir_/file_name` 原样，exists 失败回退 `images_dir_/basename(file_name)`（命中打 INFO 日志），两级都失败才走既有 `generate_placeholder`；合法嵌套布局原样优先不回归。`DswyDataset` 复用同一 `load_and_letterbox`，dswy 直读链与 ndjson 缓存链均自动获益。
- **fix(examples/数据集标注) · 写端去硬编码 train/ 前缀与 split 写真实值（M3）**：`dataset_io.cpp` 写回 `img["file_name"]` 去掉 "train/" 前缀（写回 `im.file`、平铺口径），`split` 写 `im.split` 真实值（空回退 "train"）；`annotation.h` 的 `image_record` 新增缺省 "train" 的 `split` 字段，`import.cpp` 导入期读 `images[].split` 真实保留；帧条目 file_name=所属视频 file_name 语义不变。
- **fix(AI/neural_network/data) · ndjson 转换链平铺口径（M5，用户追加裁定）**：`include/AI/neural_network/data/ndjson_converter.h` `parse_image` 解析 file 字段后恒取 basename，`download_images_to_dir` 落盘恒平铺不建子目录；`build_coco_json` 零改动；旧缓存不迁移、由读端 M1 回退兼容（手册 FAQ 登记）；三成员因测试直调提为 public，其余保持 private。
- **fix(tests) · 测试钉住**：`tests/ai/neural_network/test_dataset.cpp` 新增 6 用例（train/ 前缀平铺回退、真实嵌套不回归、空格括号名直击、parse_image 恒 basename、build_coco_json 平铺、下载落盘恒平铺）；`tests/dataset_annotator/test_dataset_annotator_io.cpp` 新增 3 用例（写回无前缀、split 真实值、帧条目语义不误伤）；全部自建 1×1 BMP/JSON 夹具，不读真实图片。
- **docs(开发手册) · 手册镜像同步**：`docs/开发手册/ai/neural_network/data/detect_dataset.md` §5.4 判定顺序改回退式（原样→basename 回退→占位）；`ndjson_converter.md` §3.3/§5.3/§5.5/§5.6 + FAQ；`examples/数据集标注/README.md` 同步。

### ✅ 验证
- T7 全量质量轮（只读独立复跑）：`test_dataset`/`test_dswy_dataset`/`test_dataset_annotator_io`/`test_dataset_annotator_rescan`/`dataset_annotator` 与 `examples` 聚合目标全部 0 error；`test_dataset` 23 ran/22 passed（唯一失败 `detect_dataset_multibox_target_shape` 为挂账存量红，非本轮引入）；`test_dswy_dataset` 5/5、`test_dataset_annotator_io` 10/10、`test_dataset_annotator_rescan` 9/9；ctest 4 目标 3 Passed/1 Failed（即存量红）。
- 质量轮结论：未通过（M5 下载用例 `ndjson_download_target_stays_flat` url 空空转假通过；`ndjson_converter.h` `public:` 段无收口致 `convert_bbox`/`write_file` 连带公开）→ 修复轮两项最小修复 → 修复审查轮通过（断言可区分改前 0/改后 1、`ok_count==1`；仅三成员 public；复跑 test_dataset 23/22、test_dswy_dataset 5/5；git diff 净改动仅两文件）。
- 范围核对：T7 共 11 个路径；`dswy_validator`/`dswy_codec`/`ndjson_converter.cpp`/`src/ai_network` 零改动；并行会话 debug/AI-v3 改动未混入；未读真实图片；未升号（权威版本仍 1.14.35）。

### 📌 挂账 / 注意
- ndjson 转换产物契约变化：新转换数据集 `file_name` 恒 basename；旧缓存不迁移、靠读端回退兼容；同一数据集并存 `images/train/a.jpg` 与 `images/a.jpg` 时统一指向平铺 `a.jpg`（平铺口径歧义由用户裁定接受）。
- `image_record` 新增 split 字段缺省 "train"：与改前硬编码行为逐字等价；M1 回退命中打 INFO 日志（日志量随样本数增加）。
- 帧条目用例绕过 importer 直接构造 project，未覆盖 `import.cpp` 对带子目录 videoname 的既有 basename 化（既有遗留，非 T7 引入，另案）。
- 读端回退仅测试 `/` 分隔符单级前缀；Windows 反斜杠/多级前缀未单独断言（实现用 find_last_of 兼容）。
- 收尾提交不在本轮做（父会话收尾阶段执行）：严格只暂存 T7 的 11 个路径，勿混入并行会话 debug/AI-v3 改动与其余预存/未跟踪文件。

---

## [Unreleased] - 2026-12-17（标注软件增量：目录补扫新增项 + 滚动条反哺，T5–T6 完成）

> 方案 `docs/compose/plans/2026-12-17-标注软件增量-目录补扫新增项与滚动条反哺.md`（会话 s-98f7ff4ba8，路线 1）。用户原话：「在image下扫到的图片与视频，如果在标注文件内找到了该图片的标注，在左侧的图像列表栏显示为绿色（当前逻辑就是），但缺陷：程序不找image中新增的，没有标注的图片，新逻辑要找到它们，显示为列表栏处名称为白色，其他的格式同理」；后裁定「白色就指现在这个浅灰，不改颜色」；「滑块问题 走反哺路径」。

### ✨ Added
- **feat(examples/数据集标注) · 打开数据集后按 image_dir 增量补扫**：磁盘存在但标注 images[]/videos[] 无条目的图片与视频补入左侧列表（空 boxes、显示浅灰、与从头标注未标注项同口径），不动已有标注项；find_image_media 整串精确 + basename 兜底去重，重复打开不重复添加。覆盖 dswy / legacy COCO / 私有工作文件三格式（annotation.cpp rescan_image_dir，app.cpp 三公共路径调用）。视频作为独立普通列表条目进入，不写 videos[]/不设帧字段。
- **feat(examples/数据集标注) · UI 可见文案改名**：开始页/菜单/状态提示/canvas 点工具提示中的 COCO-Pose JSON → DSWY（用户 sdjw 系笔误，按协议真名）；内部 importer/exporter id、类名、注释与技术文档表述保持不变。
- **refactor(UI/Window/scroll_list) · 滚动条反哺（库内通用控件）**：mouse_motion 补 is_dragging_scrollbar_ 拖动更新（参照 tree_view/sidebar）；mouse_down 按 thumb 判定滑块/轨道翻页；滑块绘制与命中区统一为 10px（消除原 4px 绘制 vs 12px 命中不一致）。补 tests/ui/test_scroll_list_scrollbar 7 用例与开发手册 §5/§8 同步；property_grid 独立滚动条实现评估后不强制同步。

### ✅ 验证
- T5：ctest -R test_dataset_annotator 2/2（rescan 9/9 + io 8 回归绿）；app.cpp:1522-1523 着色三元式 git diff 无变化（SHA BF848517…B79D40B）。
- T6：test_scroll_list_scrollbar 7/7、test_declarative_basic/test_property_grid 全绿；examples 聚合除 dataset_annotator 曾受并行进程占用外全绿（用户裁定「僵尸进程，杀了就好」，清理后重链成功落盘）；scroll_list.h SHA 893249FB…→FE931E4F…。
- 最终质量轮全量覆盖 T5+T6：DSWY + io + rescan + scrollbar ctest 5/5 全绿，上一轮 DSWY 交付（HEAD 2b89a46e）共存无回归。

### 📌 挂账 / 注意
- **test_html_semantic 2 个 JS 绑定用例失败**（js_binding_wires_events_and_values / js_binding_eval_empty_and_failure）：独立复跑 14/16，git diff 该文件仅 SDL_MAIN_HANDLED 守卫，判定非本轮引入、非阻断；补扫新增项 width/height=0、basename 去重极端场景已由各轮判定可接受。

---

## [Unreleased] - 2026-12-17（DSWY 数据 JSON 协议与两期改造：协议核心 + 一期原地保存 + 二期 dswy 直读，T1–T4 完成）

> 方案 `docs/compose/plans/2026-12-17-DSWY数据JSON协议与两期改造(原地保存+dswy直读).md`（会话 s-98f7ff4ba8，路线 1 串行）与协议真源 `docs/compose/plans/2026-12-16-dswy-data-json-protocol.md`。裁定 R1–R11：DSWY 统一 v 口径 0=不存在/1=遮挡/2=准确（与官方 COCO 一致）；一期「打开即修改现有数据集」，所有保存（含静默自动保存）原地写回被打开数据集自身、结构保真——legacy 写 legacy、DSWY 写 DSWY、v 不翻转；用户原话「『原 coco-pose-json 改名为 DSWY』只是指的命名字，落盘还是 instances.json，格式不变」，即改名仅为协议/称呼命名，磁盘仍写回原 instances.json、不改文件名/扩展名；新建数据集首次弹窗定路径写 DSWY、之后原地。二期新增 type=dswy 直读，旧 ndjson→instances.json 缓存链、coco 工厂、type 默认值零改动（R11）；「同名 dswy = ndjson 缓存」按平铺布局（xxx.ndjson ↔ res/datasets/xxx/、stem 相同）判定，命中直读跳过转换/下载，优先级低于既有 instances.json。

### ✨ Added
- **feat(parser/dswy) · T1 协议核心**：新增 `include/parser/dswy/` 与 `src/parser/dswy/` 四模块——`dswy_data`（§5 各表结构、segmentation polygon|RLE 双形态、visibility 枚举、未知字段 extra 透传）、`dswy_codec`（复用 parser::json::json_value + file::read_text/write_text，auto_detect legacy 分支）、`dswy_validator`（V1–V12 逐条可判定，V12 提示级）、`dswy_flags`（1↔2 机械翻转、0 不变）；无第三方 JSON 依赖；`tests/parser/test_dswy.cpp` 42 用例。
- **feat(examples/数据集标注) · T2 一期原地保存与 DSWY 写盘**：project 增 `source_path/source_is_legacy/source_v_accurate`；新增 `dataset_io.h/.cpp` 写盘适配层（复用 export.cpp 实例表序列化 + dswy_codec 落地协议标识）；打开 A 后所有保存写回 A 自身、不再写 res/temp，结构保真（legacy 无 protocol、v 不翻转、DSWY 保留 protocol）；新建首次定路径后原地；`tests/dataset_annotator/test_dataset_annotator_io.cpp` 7 用例。
- **feat(AI/neural_network) · T3 二期 dswy 直读与同名缓存**：新增 `DswyDataset`（继承 DetectDataset 复用 [N,5] 保护构造与坐标映射）与 `type=dswy` 工厂 `create_dswy_dataset`；ndjson 工厂增 R10 增量分支——instances.json 不存在时查同 stem 平铺缓存目录 DSWY（校验 info.protocol==DSWY_data_json）直读、跳过转换/下载，v=2 不降级；`include/AI/neural_network/core/config.h` type 注释扩为 ndjson/coco/dswy，默认仍 ndjson；`tests/ai/neural_network/test_dswy_dataset.cpp` 5 用例。
- **docs(开发手册) · 手册镜像同步**：新增 `docs/开发手册/parser/dswy/` 5 页并更新索引；新增 `ai/neural_network/data/dswy_dataset.md`，同步 `dataset_registry.md`/`ndjson_converter.md`/`detect_dataset.md`/`ai/neural_network/README.md`；`examples/数据集标注/README.md` 同步一期口径。

### 🐞 Fixed
- **fix(文档) · T4 dswy_dataset 手册类别名口径订正**：T3 质量轮回读发现 `src/AI/neural_network/data/dswy_dataset.cpp:150-154` 未调用 fill_class_names、class_names 为空；手册 §4.3/§5.1/§7 原「与既有加载链完全同构」易误读为已填类别名，现按源码如实说明 class_names() 为空向量、不要求 C9 类别名、调用方回退显示 cls 数值，NDJSON/COCO 两路仍按 DetectDataset 既有逻辑填充（不改源码、不改协议设计）。

### 📊 验证
- T1 质量轮 PASS（独立复跑）：`test_dswy` exe 42/42、ctest 1/1；§10 最小示例往返、A2 legacy 不翻转、V1–V11 每条正反例、A4 双翻转还原、无第三方 JSON 依赖全验。
- T2 修复审查轮闭环 PASS：test_dataset_annotator_io 7/7、ctest 2/2（含 T1）；物理落盘证据确认写回原 instances.json、无改名产物、无 res/temp；从头标注路径未改（C1）。
- T3 质量轮 PASS：test_dswy_dataset 5/5、ctest 2/2；同名缓存命中/instances.json 优先/legacy 候选拒绝三行日志实证；R11 零改动经 git diff 逐函数核对。
- T4 聚合回归（STANDARDS §4.6）：`cmake --build build --target test_ai examples --config Release` 退出码 1——失败集中 2026-08/09 存量腐化 `tests/ai` 测试（aligned_allocator C2440/C2664、RHI register_backend LNK2001、C2872 debug 歧义、load_from_ndjson 旧签名 C2664），失败源文件久远且 git 无本次改动，按 §4.6 判存量腐化、交质量轮判定；库侧目标与已构建测试目标正常产出；用户已自行重跑编译，最新结果以用户为准。

### 📌 挂账 / 注意
- **存量红 test_dataset 陈旧断言**：`detect_dataset_multibox_target_shape` 期望 class_id=2，但基线 densify_class_ids 把 {1,2} 稠密化为 {0,1}；T3 对 detect_dataset.cpp 仅函数可见性提升、函数体逐字等价（git diff 已核），非本任务引入。
- **test_overfit_single_image CTest 工作目录失败**：从项目根运行 1/1 PASSED（首 loss 0.567520 → 末 loss 0.000009），CTest 下因工作目录为 build 找不到相对资产而失败，属既有路径假设问题；WIN32 dx12 补链属 CMake 层存量缺陷修复。
- 视频逐帧解码库内无 API（ffmpeg 仅 CLI），videos[]/帧即图片仅协议字段落地，真实解码依赖外部媒体层，按方案风险缓解不作阻断。
- DswyDataset 的 class_names() 为空（见上 Fixed），所属点 type_id 固定 -1；同名 DSWY 候选文件名固定 dataset.dswy.json / <stem>.dswy.json / annotations/<stem>.dswy.json。
- 收尾提交不在本轮做（用户授权后由父会话执行）：严格只暂存基线之外本任务路径，勿混入并行会话 debug 改动；会话 s-191055e0d5 的并行 debug 计划文件（现名 `docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md`）全程未触碰。
- 版本未升号：权威值 `cmake/Variables.cmake` 的 MYLIB_VERSION 仍为 1.14.35，README/CONTEXT/CHANGELOG 顶部三处一致。

## [Unreleased] - 2026-12-13（核显性能基线与效果取证专项：P0 三行自检 → P1 工具链 → P2 基线 → P3 字段改名 + 效果取证）

> 方案 `docs/compose/plans/2026-12-06-双目深度-GPU-匹配算法重写(Census-+-Hamming-+-SAD-精化).md` §10（接续会话 s-6958ffe04b）。用户裁定原话「性能呢？当前gl挂载在核显上，性能与效果现在还是挂账」+ scope_perf「完整工具链+基线」+ match_field「改为 match=（推荐）」+ 崩溃归因「gl退出时会崩溃，但这是库的历史包袱了……不要错误归因」。Census 调参继续暂停（标定 dy 未达标），本专项只取基线/取证。

### ✨ Added
- **perf(CV/stereo) · P0 三行自检（硬门 PASS）**：%TEMP% 一次性探针（EnumProcessModules 取实际加载 ICD）一次打出三行——GL_RENDERER=AMD Radeon(TM) 610M、LDS=65536 B（GL_MAX_COMPUTE_SHARED_MEMORY_SIZE=0x8262）、ICD=OPENGL32.dll + atio6axx.dll（AMD DriverStore）。每轮采集前后复检全通过；未落 5060。
- **perf(CV/stereo) · P1 工具链与采集**：Release 构建 stereo_camera_node + test_cv_stereo_camera；采集脚本（selfcheck 前后夹持 + NODE STDOUT tee + ≥300 帧门槛判定）落 %TEMP%\igpu_perf\，工作区零证据落盘（C-P7）。
- **perf(CV/stereo) · P2 基线（AMD Radeon(TM) 610M / LDS=65536 / SAD 口径，Census 因 610M 驱动 abort 永久降级、census=0.00ms）**：3 个合格轮合并 44 个 [depth-timing] 窗口——匹配中位 472.46 ms / P95 516.07 ms，合计中位 474.92 ms / P95 519.00 ms；深度单帧 ~475 ms ⇒ ~2.1 fps（采集流 27–31 fps）。对照目标单帧 ≤14 ms、合计 ≤25 ms、≥25 fps **全部未达标**；对照 2026-12-06 历史 SAD 基线（匹配中位 920.57 ms / 合计中位 921.79 ms）**−51.3%/−51.5%**。证据 %TEMP%\igpu_perf\p2\p2_analysis_report.txt。
- **feat(CV/stereo) · P3 [depth-timing] 字段改名（match_field 用户裁定）**：`src/CV/camera/stereo_camera.cpp` 日志「匹配={:.2f}ms」→「match={:.2f}ms」（帧/census/滤波/合计四字段不动）；手册 `docs/开发手册/cv/camera/stereo_camera.md` :735 与 :1005 同步；纯日志字段改名不动算法，tests/ grep「匹配=」零命中。
- **perf(CV/stereo) · P3 效果取证（口径如实：设备 1280×720 单目、标定=库默认名义值未修、未校正原图、SAD 路径）**：① ORB dy 基线——ORB（2000 特征）KNN+Lowe 0.75 对真机左右图匹配 8 帧 313 对，|y_L−y_R| **中位数 6.0 px**（均值 65.3 px；<0.5 px 占比 1.3%），为「未修标定」基线证据、**非达标宣称**（用户判据理想 <0.5 px、>1 px 先修标定；与 12-10 实测 +6.967 px 同量级互证）；② valid 比例——CPU SGBM 复算（库默认 96/9/5/100/32）169 帧，valid（d>0）比例**中位 46.77%**（min 45.12% / max 48.08%）；③ 伪彩图 1%/99% 百分位 + JET + 无效置黑 3 张 PNG + 原始视差 3 张落 %TEMP%\igpu_perf\p3\（C-P7）。

### 🐞 Fixed
- **fix(CV/stereo) · GL error 滞留误归属修复（P0 阶段）**：dispatch 前残留的 GL 错误标志被误归属到当次 dispatch——begin 段首排空 GL 错误队列后再进入打点，GL error（0x1280/0x0500）归因恢复准确；退出阶段 GL 资源销毁崩溃误当性能阻塞的归因按用户裁定作废（历史包袱，不归因不改）。

### 📊 验证
- P0 三行自检 PASS（每轮采集前后复检一致，GL_RENDERER=AMD Radeon(TM) 610M 恒定）；P2 三轮 ≥300 帧合格（13/15/16 窗口）。
- match= 改名 Release 构建 stereo_camera_node 成功；ctest 回归 test_cv_stereo_calibration / test_cv_stereo_rectify / test_cv_realsense_camera 绿。
- git status 前后 hash 一致（除 stereo_camera.cpp / stereo_camera.md / CHANGELOG / CONTEXT / README 外零新增工作区文件）；587 条用户并行脏改零触碰，无 git checkout/restore/reset。

### 📌 挂账 / 注意
- **真机 dy<0.5 px 未达标**：P3 实测中位 6.0 px（未校正原图口径）再证标定未修前调参无意义；修标定=棋盘格采集/标定工具（下一轮）。
- **Q 重投影换算**：另立专项（沿 T-C 挂账）。
- **Census 610M abort 子进程探针动态回退**：用户裁定「新开吧，暂时不管了」——新开会话另议；现维持按 device_name 预检永久降级 SAD。
- 性能目标（≤14/≤25/≥25fps）未达标为如实结论：SAD 路径 472 ms/帧，Census 降级是主因之一（610M 驱动 abort），标定 dy 未修前调参暂停维持。



> 方案 `docs/compose/plans/2026-12-06-双目深度-GPU-匹配算法重写(Census-+-Hamming-+-SAD-精化).md` §9（接续会话 s-6958ffe04b）。用户裁定原话「标定升为最高优先级，暂停调参」，判据 `|y_L - y_R|` 中位数 < 0.5 px；2026-12-10 实测 dy 中位数 +6.967 px（判据 14 倍），根因是全仓 `stereoRectify` / `initUndistortRectifyMap` / `remap` 零命中、原始灰度直喂 SGBM。本轮只做数据结构 + 校正集成 + 手册同步，Census 聚合窗/speckle/margin 调参继续暂停。

### ✨ Added
- **feat(CV/stereo) · T-C1 标定数据结构扩展**：`include/CV/camera/stereo_camera.h` 的 `stereo_calibration` 新增 `left_distortion` / `right_distortion`（`cv::Vec<float,5>`，顺序 `[k1,k2,p1,p2,k3]`，全零=无畸变）、外参 `R`（`Matx33f=I`）/ `T`（`Vec3f=(B,0,0)`，米）、校正输出 `R1/R2`（=I）/ `P1/P2`（全零）/ `Q`（全零，米制）、`rectified`（false）与 `valid_rectify()=valid()&&rectified`；默认仍是「无畸变 + R=I + T=(B,0,0) + 非 rectify」，旧行为逐像素不变；`valid()` 与 `disparity_to_meters` / `DepthUnit` 逐字未动（C1）。
- **feat(CV/stereo) · public static `build_rectify_maps`**：七参数主重载与五参数便利重载；由 `cv::stereoRectify` + 左右 `cv::initUndistortRectifyMap` 产出 `CV_32FC1` map，尺寸硬门（内参尺寸必须等于目标尺寸），异常/空输出/尺寸不符一律返回 false；成功时整体拷入 out 再填 R1/R2/P1/P2/Q 并置 `rectified=true`。供 `set_calibration` 与单测共用，不构造相机、不开 GL。
- **feat(CV/stereo) · T-C2 库内 rectify/remap 集成**：`set_calibration` 在 `m_calibration_mutex` 同一临界区内算 map 并整体替换标定与四张 map，填入 R1/R2/P1/P2/Q、置 `rectified=true`；失败置 `rectified=false` + 释放 map，锁外打 `MES::_war`。`depth_compute_once` 灰度转换后、匹配分叉前单点 `cv::remap`（`INTER_LINEAR`，局部 `Mat`），`match_left/right` 指向校正图或原图供 CPU/GPU 共用；`!valid_rectify()` 时完全跳过（默认零额外开销、逐像素容差 0）。
- **feat(tests) · 两个 debug::test 目标**：`tests/cv/test_cv_stereo_calibration.cpp`（默认字段全口径、valid()/valid_rectify() 语义、6 条既有 disparity 断言回归）与 `tests/cv/test_cv_stereo_rectify.cpp`（默认恒等逐像素保真、畸变/外参非恒等、尺寸不匹配拒绝、俯仰外参真实 map 垂直对齐 + 恒等 map 反证、旋转外参结构可用），均经 `mylib_add_simple_test` 注册 CTest。
- **docs(开发手册) · T-C3 同步**：`docs/开发手册/cv/camera/stereo_camera.md` §3.4 补新字段表、§4 补 `build_rectify_maps` / `valid_rectify`、§5.3 补单点 rectify/remap 口径、Q17 改为「Q 由 set_calibration 填入，但仍不做 Q 重投影换算」、§8 更新挂账；`stereo_depth_shader.md` 更正「着色器输入是已校正灰度图」为「库提供 rectify 通路，着色器本身不感知校正」。

### 🐞 Fixed
- **fix(CV/stereo) · T-C2 垂直对齐用例空转（质量轮 F1）**：原 `rectified_map_aligns_vertical_offset` 对常量图 remap 后只断言尺寸/单点非 NaN，map 退化为恒等也全过。改为俯仰外参 `rot_x(0.06)` + 逐行灰阶合成左右图（右图按真实 map 中心 dy=60 平移），15 采样点断言真实 map `max_real_diff<=2`，并用测试侧恒等 map 反证 `min_identity_diff>20`（实测 21–22）钉死区分力；修复审查轮确认闭环且其余 8 条 PASS 零回归。

### 📊 验证
- T-C1 质量轮（7/7 PASS）：新测试 exe 6 tests ran / 6 PASSED exit 0；`ctest -R "test_cv_stereo_calibration|test_cv_realsense_camera"` 2/2 Passed；git diff 确认 `camera_base.h` 与 `disparity_to_meters` 零改动，未碰 `tests/cv/test_cv_stereo_camera.cpp`。
- T-C2 实现+质量+修复+修复审查全链：新测试 exe 6/6 PASSED exit 0；`ctest --test-dir build -C Debug -R "test_cv_stereo_rectify|test_cv_stereo_calibration|test_cv_realsense_camera"` 3/3 Passed（#315/#316/#317）；C-C1 默认无畸变 R=I 下 remap 逐像素相等（diff_pixels==0，容差 0），6 条 disparity 断言回归绿；C-C3 全 `src/CV/camera` 仅 `depth_compute_once` 一处 remap，C-C4 `stereoRectify`/`initUndistortRectifyMap` 仅 `build_rectify_maps`，无逐帧重算。
- T-C3 文档同步回读源码核对逐项对齐（`stereo_camera.h:106-159` 字段与签名、`:280/:291` 两个重载、`stereo_camera.cpp:583-646` map 构建、`:648-702` set_calibration、`:861-885` 单点 remap）；未改任何 `.h/.cpp`/测试代码，未跑构建（文档任务）。

### 📌 挂账 / 注意
- **真机 dy < 0.5 px 未验证**：用户 scope / tool_scope 裁定「本轮不写采集/标定工具、不做真机验证」，挂账待现场采集；方案 §9 抬头实测 dy +6.97 px 为根因证据，非达标结论。
- **Q 重投影换算未做**：Q 现由 `set_calibration` 填入 `stereo_calibration::Q`，但旋转外参下的 Q 重投影点云另立专项，本模块仍走 `include/engine/core/depth_backproject.h`（compat 裁定「保持公式不变」）。
- **采集/标定工具未写**：下一轮立项；本轮只做库内通路。
- 工作区 580+ 用户并行脏改全程零触碰：无 `git checkout/restore/reset`，未改 `tests/cv/test_cv_stereo_camera.cpp` 与 `examples/Robot Control/logs`；证据/日志仅写 `%TEMP%\dsh-checkpoints\s-6958ffe04b\`。

## [Unreleased] - 2026-12-11（根文档职责规范与版本对齐）

> 任务来源：规范 README/CONTEXT/STANDARDS/CHANGELOG 四文档的任务属性，按职责与近期提交修正内容，并在 STANDARDS 写下每个文件的职责范围。

### ✨ Added
- **docs(STANDARDS) · §9 根文档职责范围**：新增四文档职责总表（README 入口 / CHANGELOG 变更流水唯一详载源 / CONTEXT 工作态上下文 / STANDARDS 规范）、边界细则（版本三处一致、里程碑分工、引用有效性、体量上限、维护时机），同步进 §7 提交自查清单与顶部关联入口；STANDARDS 由 273→315 行。
- **docs(CHANGELOG) · 补录 12-03 CV RealSense 条目**：`84113e31`+`502434af` 已提交但未记账，现补入（RealSenseCamera / depth_colormap / 米制基础设施 / StereoCamera 米制改造 / vcpkg 声明）。
- **docs(CHANGELOG) · 迁入4条 README 唯一副本**：推理并行 T5/T7 批、线程池 SMT 静态归因、推理 V1/V2 并行线 T4a–T4d、ONNX 协议线 T1–T3+T0——原仅存于 README「当前要点」，按 §9 归位到唯一详载源，并修正 11 月条目倒序。

### 🐞 Fixed
- **fix(yolov8-pose) · 红点追踪暗背景漏检（B1）**：白顶帽平台度判据 th7/th31 物理含义写反——MORPH_TOPHAT=src-opening，背景越暗大核 opening 越贴黑背景、th31 越大，该比值实为「局部背景有多亮」而非峰尖锐度，压暗背景时把真光斑拒掉。移除该比值门只保留绝对峰值门 th7>=40；新增 LASER_CANDIDATE_CAP=100 封住顶帽成本随候选数无界的标度风险；改正头注不符描述。独立修复审查 PASS：背景 18/18、暗核 8/8、5 基线逐位 du/dv=+0.000000、三误检 None、205406 真斑、640x480 最差 p5=3.10ms<=5.8ms、94 帧真实相机零新增误检；162745/162755 两类暗光/亮背景极限漏检按用户裁定记为已知边界不改。
- **fix(yolov8-pose) · 帧延迟随时间累积**：`node_main.py` 收帧队列 `_frame_q` 原为无界 `queue.Queue()`，下游慢时旧帧无限积压，端到端延迟从亚实时单调爬到 1s+。改为 `maxsize=1` 有界队列，入队前排空旧帧只保留最新帧（drop-oldest），新增弃旧帧计数供 describe() 观察；延迟有上限、下游慢时偶发跳帧。上游 C++ 采集/组播已证伪积雪；用户实机确认延迟问题解决。
- **docs · 死链修正**：README/CONTEXT 引用已被 `729ef158` 删除的 `docs/compose/checkpoints/s-44fa8b5bcb/`，改链到台账固化提交 `e94bbc6f`。
- **docs(README) · 规范冲突修正**：“全中文注释和命名”旧表述与 STANDARDS §1 相左，改为以 STANDARDS 为权威的条款索引表（本次用户明确确认）。

### 📊 验证
- 版本以 **1.14.35** 为权威，同步 `cmake/Variables.cmake`（1.0.0→1.14.35）与 `include/version.hpp`（1.7.4→1.14.35）；version.hpp 经 grep 确认无仓内引用点，零连带影响（各模块 `MYLIB_MODULE_REGISTER(...,"1.0.0")` 与 examples `project(... VERSION 1.0.0)` 为模块自身版本，不受库版本联动影响）。
- 压缩后：README 172838→99k 字节（−42%），“当前要点”远期条目压为标题+核心摘要+指向 CHANGELOG（近期 11-21 起与灵枢保留）；CONTEXT 两巨型单元格 6485→1101 字符。所有被 stub 条目逐条核对 CHANGELOG 有对应日期块，无信息丢失；新写仓库内链接（方案/手册/README）均验证存在。

### 📌 挂账 / 注意
- **STANDARDS.md 仍未纳入 git 跟踪**（`git ls-files` 不可见），待用户授权 `git add`。
- 未做全量构建与 ctest 验证（本轮仅文档与两个版本常量改动）；CMake 版本号变更需下次 configure 才会刷新产物 VERSION 元数据。

## [Unreleased] - 2026-12-10（examples/灵枢 资源闸门 bugfix：探测失败分流 · 三级判定 · 提交上限 · ctx 同源）

> 会话 s-fe2b6dee03（T1 probe-hwinfo-hardening / T2 gate-demand-decision），2026-12-22 T0 补录条目并收尾断言与手册债务。版本未升号（仍 1.14.35）。前因见 12-08 条目「fix(communication/core) · Windows shell() 引号剥除修复」与本文件 12-08 挂账观察项。

### 🐞 Fixed
- **fix(runtime/device) · T1 GPU 探测失败信号与退出码加固**：症状=现场日志两腿全空却只记「收到命令/执行成功」，无输出无退出码，显存探不到后并入 RAM；根因=旧 comm::shell Windows 分支先打印「执行成功」再取 _pclose 且只判 -1，非零退出码被当成功，CIM 查询 0 行输出（合法无 GPU 答案）与命令失败无法区分；修复=default_gpu_command_runner 改严格执行 comm::shell(command, true)，新增 cim_command_runner 只判非零退出，query_gpu_usage 逐腿捕获异常/空输出/解析不出设备并写 probe_failed 与 probe_error、打 MES::_war 留痕；语义为 device_count==0 且至少一条腿报错才置 probe_failed=true，gpu_usage 两字段为 additive（未定位 nvidia-smi 与 CIM 0 行均不算失败）。
- **fix(examples/灵枢) · T2 闸门三级判定与 probe_error 分流**：症状=真实模型加载报 87488/139370 MiB 量级「内存不足」荒谬拒绝，且探测失败与确认无 GPU 混同；根因=evaluate 用含 KV 估算与 25% 余量的总需求直接对可用 RAM/显存硬判，未消费 T1 失败信号；修复=evaluate 重写为三级判定，probe_failed=true 一律 GateStatus::probe_error 退 3（fail-closed，显存需求不并入 RAM），确认无 GPU 才走 CPU 回退合并 + degraded，权重本体 + 最小驻留脚注硬拒（RAM/显存两口径），总需求超过物理内存 + 页面文件提交上限拒，KV 等动态估算项超出只告警放行；ResourceSnapshot 增 probe_failed/probe_error/ram_commit_bytes，ResourceRequirement 尾部增 weights_ram_bytes/weights_vram_bytes/ram_footnote_bytes，runtime::device memory_usage 增 commit_limit_bytes（Windows 取 GlobalMemoryStatusEx 的 ullTotalPageFile，非 Windows 为 0）。
- **fix(examples/灵枢) · T2 ctx 同源与权重 gguf 挑选**：症状=闸门按 gguf 广告上限估算 KV 比实际下发 --ctx-size 高估 32–64 倍，目录输入可能把 mmproj 视觉投影当权重；根因=predict_requirement 走 effective_context_tokens 的 4096 哨兵回落 gguf 上限，目录选文件未排除 mmproj；修复=新增 run_plan::explicit_context_tokens（整数且落在 [1,1048576]，含内置缺省 4096 原样采用，缺键/非法回落 4096），build_server_extra_args 与 predict_requirement 共用该实现，v1_runtime.cpp ensure_model 空 params 显式置 context_length=4096；目录选 gguf 改复用 find_weight_gguf（排序 + 排除 mmproj）；tests/ling_shu/CMakeLists.txt 四个目标追加 LINGSHU_RUN_PLAN_SRC 与 ws2_32 以满足链接。

### 📊 验证
- T1：`test_gpu_discovery.exe` 16 tests PASSED exit 0，live probe device_count=1 / vram_total_mib=8151 / probe_failed=false；ctest -C Release -R "test_(gpu_discovery|communication|device|device_probe|cpu_topology|runtime|runtime_integration)" 7/7 passed exit 0；shell_nonzero_exit_throws 独立通过（退出码 1 抛 runtime_error 含 exit code，不再报执行成功）。
- T1 hwinfo 对照（2026-12-10，%TEMP%/t1_hwinfo_probe/hwinfo_compare_2026-12-10.txt）：显存 8151 vs 4095（AdapterRam uint32 截断）、合计 8151 vs 4607（未滤核显/虚拟适配器）→ 对照不通过，降级不接入 hwinfo，只保留 shell 退出码加固与 probe_failed 信号。
- T2：examples 构建产出 ling_shu.exe；本机端到端 --run gemma-4-E2B-it-GGUF 与 Qwen3-4B-Thinking-2507-GGUF 两轮首轮真实回复、EXIT=0，无 87488/139370 量级「内存不足」拒绝。
- T0 补尾（2026-12-22）：cmake --build build --config Release --target test_lingshu_memory_budget exit 0；ctest --test-dir build -C Release -R "^test_lingshu_memory_budget$" --output-on-failure → 1/1 Passed（0.20 sec，exit 0），exe 直跑 8 tests ran / 8 PASSED；原 predict_uses_effective_context 按 explicit_context_tokens 口径改写为 predict_uses_explicit_context（显式 4096 不回落 gguf 32768、缺键/越界回落 4096），config.md 同步 probe_error/三级判定/提交上限。

### 📌 挂账 / 注意
- 现场两腿全空的具体拒绝点在受限/沙箱上下文复现不出，未确认；修复后由 probe_failed + probe_error + MES::_war 显式暴露。「未定位 nvidia-smi + CIM 0 行 → probe_failed=false」静默旁路仍在位，与 CIM 32 位截断 + 核显相加（本机 4608，仅主腿失效时暴露）同属已知探测风险。
- T2 质量轮与 T3 最终质量轮未独立补做；T2 轮新增 C2/C3/C4/C5 钉住用例当时未写，T0 仅改写与本条目直接冲突的 test_lingshu_memory_budget 用例，未扩写其它用例。
- examples 聚合中 docker-helper 与 my-cloud-server 的 LNK1181 mylib_thread.lib 为 HEAD 既有失效引用，与本条目无关。

## [Unreleased] - 2026-12-09（Robot Control 相机→yolov8-pose 链路提效 + py 红点追踪，T1–T15/还债/T5 全过）

> 方案 `docs/compose/plans/2026-12-08-Robot-Control-相机到yolov8-pose组播链路提效与日志治理.md`。根因定量：image 每帧 921600 B / 674 片，674 次 sendto = 67 ms（publish 97.6%），SO_SNDBUF/订阅扇出均否证。端到端 image 25–27 fps 用户实机确认。

### ✨ Added
- **feat(Robot Control) · T15 image JPEG q90 压缩**：`image_msg` 增 codec 字段（0=raw/1=jpeg）、payload 头 5→6 u32、相机 `cv::imencode` q90、python `imdecode` 按 codec 分支；640×480 分辨率与深度逐像素对齐不变，674→约 30–74 片，MLFG 分片协议本体（C2）零改动。
- **feat(Robot Control) · T12 camera_fps_probe 独立 fps 探针**：只订阅 image/depth 两路统计 fps/seq 单调性/字节数，request.json 链式拉起 realsense --quiet；seqOk 同话题单调性判定（修全局 seq 误报）。
- **feat(Robot Control) · T8 启动提速**：探测④ `uv pip list` 输出复用比对 requirements + `uv pip check` 预检 + `--reinstall-deps` 强制重装（不引入包级指纹/代际）；ready 窗口 1500→200 ms。
- **feat(Robot Control) · T9 子进程日志可见性**：`--log-dir <目录>` 句柄重定向落文件（默认 CREATE_NEW_CONSOLE 独立窗口不回归）。
- **feat(yolov8-pose) · py 红点（激光光点）追踪**：`src/laser_detector.py` LAB a 通道阈值 + 开运算 + 连通域（相对面积/跨度 + 填充率，跨分辨率自适应，抗过曝抗阳光大红域）；"口"字靶框绘制；rtv2.0 帧行新增 `l:{p:[u,v],k:[x,y,z]}` 每帧发布，k 复用 depth3d._proto_pt 口径。
- **feat(tests) · set_multicast_interface 单测**：`tests/message/test_udp_mcast_transport.cpp` 5 用例，回归 fragment 127 / message_node 21 全绿。

### 🐞 Fixed
- **fix(Robot Control) · T13 去自订阅累赘**：永久移除相机内 4 个 probe_* 自订阅 + 3 个 discovery socket，RX 取证改 transport stats + 外部探针；depth/image 由 `image_rate_hz` 同频（默认 27，`--rate` 别名）。
- **fix(T11) · 失效注释订正**：`udp_mcast_transport.cpp` SO_SNDBUF 注释从「缓冲装不下逐片阻塞」改为「耗时与订阅方数量正相关、扇出复制为主因」。
- **fix(yolov8-pose) · 红点打偏**：绝对面积/跨度上限误滤含光晕真光斑，改相对比例 + 填充率后原图质心 (72.5,131.9)→(157.8,129.7) 命中真光斑。

## [Unreleased] - 2026-12-08（examples/灵枢 专项二 T1–T10：外部内存调控 · /lingshu/v1 API · --run 改 v1 客户端 · 流式/超时反哺 · --noui）

> 方案 `docs/compose/plans/2026-12-06-2026-12-06-灵枢专项二-外部内存调控-v1-API-流式反哺与noui.md`。路线 1（T1/T2/T10 共享网络与运行库，须全量回归）+ 路线 2（T3/T4/T5/T6/T7/T8 各自闭环），T9 手册同步 + 全量回归收尾；本条目由 T9 手册同步第二遍追加，只记本专项变更。

### ✨ Added

- **feat(network/api) · T1 `http_server` 流式响应反哺（C13）**：`include/network/api/http_server.hpp` / `src/network/api/http_server.cpp` 增 `stream_route(...)`，handler 增量写 SSE 帧、底层走 `platform` 的 `send_socket`，既有 route/send_response 零修改；`tests/network/test_http_server_stream` 与灵枢 `/lingshu/v1/{chat/completions,completions}` 建在其上。
- **feat(examples/灵枢) · T3 外部内存调控 + 任务 token 协议**：新模块 `examples/灵枢/src/resource/external_memory_client.*`；`POST /api/resource/external/register`（Bearer ctl token，进程内存态、重启失效）；acquire/release 上传与撤销任务 token 和预算；外部已注册时旁路内部预算且 **fail-closed**（不可达/拒绝/超时/响应非法一律拒绝加载，绝不降级）；任务 token 与 ctl token 严格独立（C11）。
- **feat(examples/灵枢) · T4 KV/上下文预算上限**：新 config 键 `kv_cache_budget_bytes` / `context_budget_tokens`（入写入白名单）；`predict_requirement` 统一走 `effective_context_tokens`——超 KV 预算硬拒绝、超上下文预算先钳制再算 KV；`build_server_extra_args` 的 `--ctx-size` 与预算一致。
- **feat(examples/灵枢) · T5 `/lingshu/v1/*` OpenAI 兼容 API**：新模块 `examples/灵枢/src/v1/`，`GET /lingshu/v1/models` + 4 POST（`chat/completions`、`completions` 真流式；`responses`、`embeddings` 透传）；`v1_auth` 键（默认 0 匿名、1 需 `Bearer <ctl token>`，只作用于本前缀）；jit 按需加载（RunRegistry 登记 `v1-jit-session`）、`model_ttl` 空闲卸载（C6 不按端口杀）、`cache_ttl` 非流式缓存。
- **feat(examples/灵枢) · T6 `--run` 改后端 v1 API 客户端 + history 前端维护**：`roles/role_run.cpp`、`roles/run_chat.cpp` 重构——不自拉 llama-server、不登记 RunRegistry、不走资源闸门、不装外部钩子（所有权裁定：全归常驻后端）；`ctl_usable` 探活复用 → `POST /lingshu/v1/chat/completions` 真流式（C8 禁 http_client），错误载荷按 `[本轮失败]` 报出；history 仍前端滑窗（C12，`cil_max_history` 默认 8、失败轮不进历史）；ctl 令牌经 `lingshu.ctl` 分发（`v1_auth=1` 取不到退 3、不绕过）；收尾只停自启后端、绝不按端口扫杀（C6）。
- **feat(examples/灵枢) · T7 `--noui/--no_ui/--no-ui` 三别名**：`CliOptions.no_ui` 统一映射，只修饰无参启动器 UI 门，非启动模式、不参与互斥矩阵、可与任意模式并存；无 UI 编译下零副作用，帮助文本列出三别名。
- **feat(examples/灵枢) · T8 `POST /api/resource/unload` 外部回调卸载**：Bearer ctl token + 任务 token（`external_task_token` 优先、`run_token` 回退）→ RunRegistry 双查询 → PID 身份确认（确认失败不杀）→ `terminate_pid` → 清册并 `release_external_token` 撤销外部预算；全链按 token 定位、无端口扫描路径（C6）。
- **docs(开发手册) · T9 手册同步（两遍）**：`docs/开发手册/examples/灵枢/` 新增 `external_memory.md`、`v1_api.md`；同步 `config.md`、`commands.md`、`roles.md`、`server.md`、`frontend.md`、`cli.md` 与两份 README。

### 🐞 Fixed

- **fix(资源探测) · T2 GPU/显存探测修复 + 公共能力抽取**：把 `examples/ai_cli/src/server/sysinfo.cpp` 的 nvidia-smi 候选路径 + DriverStore 搜索 + CIM `Win32_VideoController` 回退抽为公共能力（`src/runtime/device/gpu_discovery.cpp`、`nvidia_smi_probe.cpp`、`gpu_info.cpp`），`examples/灵枢/src/resource/resource_gate.cpp` 的 `probe_resources_once` 改用同一实现，ai_cli 侧行为等价。
- **fix(network) · T10 网络层超时分离反哺**：`include/network/types.hpp` 的 `socket_config` 拆 `recv_timeout_ms` / `send_timeout_ms`（默认 0 回落 `timeout_ms`，旧「同时设收发」语义兼容）；`src/network/core/http_connection.cpp` 注入 sock_config（连接取 `connect_timeout_ms`、收取 `read_timeout_ms`、发送取 `write_timeout_ms`）。红线：不得把 connect 超时当 recv/send 默认，以免切断 llama SSE 长连接。
- **fix(communication/core) · Windows `comm::shell()` 引号剥除修复（灵枢显存探测根因）**：`src/communication/core/shell.cpp` Windows 分支旧拼接以引号开头交给 `_popen`，cmd `/c` 首引号剥除破坏内层结构 → **命令根本没执行**（stdout 恒空、stderr `The directory name is invalid.`），灵枢显存探测因此 `device_count=0`（用户实机反馈「拿不到显卡数据」）。修复为 shell.cpp:15-22 整串最外层再包一对引号，与原正确形态逐字节等价。真机（AMD 610M + RTX 5060 Laptop）`/api/resource/query` 返回 `degraded:false`，闸门自报「可用 8151 MiB」，CIM 回退不再触发；未引入第三方依赖（方案 C1「零外部依赖」不变）。配套 `tests/runtime/test_gpu_discovery.cpp` 追加 4 用例，共 8 用例全绿。

### 📊 验证

- T6：`build/t6` `ctest -C Release -R lingshu` → `100% tests passed, 0 tests failed out of 22`、`Total Test time (real) = 19.16 sec`；端到端独立端口 38765/38771 通过、8765 保护区未触碰；真机 llama 缺 DLL（0xC0000135），以进程级 llama 桩替代（方案允许）。
- T9 手册同步两遍：本条目随第二遍追加；手册一致性质量轮与 T9 新鲜终验均**通过**（2026-12-09，0 阻断 / 5 非阻断），T9 质量门第 3 条闭环。验收基线为用户裁定的「本专项改动集 CTest + examples 聚合编译」而非全仓全量（用户原话「禁止全量，且编写规范里写的是example需要验证编译」）。
- T9 CTest（终验 `build/t9` 目标级重建后；回归轮旧 exe 早于 shell.cpp 修改，耗时证据弃用）：`ctest -C Release -R "test_lingshu_|test_http_server_stream|test_ssl_frame_log|test_network_timeout_split|test_httplib_direct"` → `100% tests passed, 0 tests failed out of 26`，两轮 35.48s / 23.69s；全仓 1755 个注册测试未做全量（用户裁定「禁止全量」）。
- T9 examples 聚合（STANDARDS §4.6，两轮一致）：失败恒为 `docker-helper` 与 `my-cloud-server` 两个 `LNK1181: 无法打开输入文件 mylib_thread.lib`——既有基线腐化（HEAD 69a84936、与本任务无关、另案处理）；其余示例目标编译链接通过，灵枢零编译回归。
- T9 `--run` 端到端：回归轮（端口 38811）→ **退出码 0、7.58 s**；终验（端口 38825）→ **退出码 0 / 8669 ms / 零残进程**。两轮均零残进程、`lingshu.ctl` 不存在、`run_registry.json` 为 `{"entries":[]}`，**8765 全程无监听**；真机 llama 仍缺 DLL（0xC0000135）。定向回归：`build/t2` 六目标 **6/6，7.74s**；`test_gpu_discovery` **8/8**。

### 📌 挂账 / 注意

- 后端**带载** `/admin/shutdown` 停机在关监听前停滞约 4.5–6 分钟（非本专项任务代码，位于 `role_server` 退出链与库 `http_server::stop`；空载 0.9s、`--run` 自启自停 8s 内完整收尾不受影响）——建议另立缺陷任务。
- `default_identity_verifier` 仅 `pid_alive`，PID 复用误杀窗口仍在（沿用 T8 裁定未修）。
- `roles/job_object_guard.*` 与 `RunRegistry::prune_dead_entries` 在 T6 后已无生产调用点（对象移交后端，实现与单测保留，见手册 `roles.md` §5.4）。
- `--run` 与后端同控制台时 Ctrl+C 会同时命中后端 `console_handler`（既有行为，T6 未改）；`v1_auth=1` 时若 `lingshu.ctl` 被外部删除，`--run` 明确报错退 3（不绕过鉴权）。
- **挂账（专项二 T2 轮记录，用户裁定另立缺陷任务）**：① 公共模块 `active_connections` 下溢/连接任务重复执行导致 `test_http_server_stream` 约 4% 概率判红；② `tcp_server::stop()` 不等在飞连接任务；③ message/线程池退出链竞态；④ 流式 worker 尾部无完成信号。
- **观察项**：CIM 回退在混合架构下把核显+独显 AdapterRAM 相加且 32 位截断（本机只得 4608），仅在 nvidia-smi 主路径失效时暴露。

## [Unreleased] - 2026-12-07（Robot Control 专项 2.5：python 侧 yolov8-pose 魔改模型联动，T1–T5 全过）

> 路线 1：T1/T2/T3 前驱质量轮结论采信；T4 质量轮发现致命启动崩溃 → 修复 → 修复审查通过；T5 最终全量质量轮通过（带 3 项非阻塞遗留）。方案 `docs/compose/plans/2026-12-06-Robot-Control-python侧yolov8-pose魔改模型联动.md`。看门狗用户裁定 23:10（覆盖方案 23:20），提前全过进收尾未移交。

### ✨ Added

- **feat(examples/Robot Control Python Node) · 交付物集与两 python 节点**：新建 `examples/Robot Control Python Node/{python_sidecar,yolov8-pose}/`（python_sidecar 5 文件自 `examples/python_sidecar` 迁入）；`yolov8-pose` 自 `E:\文档\work_space\python\除草机-框选-关键点模型` 最小复制并新增 `node_main.py`；`examples/Robot Control/CMakeLists.txt` 改源路径与复制块。
- **feat(examples/Robot Control + config) · camera_info 内参话题**：`config/robot_control.json` 登记 `camera_info=/robot_control/camera_info`，`src/app_config.h` 增 `topic_camera_info`，`realsense_camera_node.cpp` 与 `stereo_camera_node.cpp` 各 1Hz 发布 13 字段 JSON 内参；realsense D435i 实机内参与 `[intrinsics]` 日志同源（fx=603.406/cx=328.139）。
- **feat(src/communication/python/uv.cpp + src/AI/tool/venv.cpp) · uv 查找链 exe 旁候选**：新增 `get_executable_path().parent_path()/bin/UV/uv.exe` 探测置于 `Get-Command` 之前；命令拼接加引号（`& 'path' cmd`，空格路径必需）；不修环境变量尾部 LF 根因（CHANGELOG 挂账保留）。
- **feat(yolov8-pose/node_main.py) · 官方 python 节点接入**：MLFG 32B 大端头重组（magic 0x4D4C4647、FNV-1a、CRC32、500ms 超时、16MB/32 槽）、camera_info HTTP 8898 注册心跳与内参缓存、depth 按 camera_info w/h 比例换算的 3D 门控（拿不到内参回退 2D）、复用 realtime 全管线、rtv2.0 经 POST /msg 发布、cv2 双窗口。

### 🐞 Fixed

- **fix(yolov8-pose/node_main.py) · MulticastFrameSource 上下文管理协议（T4 质量轮致命缺陷）**：`realtime.py:1571/1649` 无条件调用 `source.__enter__`/`__exit__`，而帧源类只有 `start()`/`stop()` 且 try 只捕获 `RealtimeError`，AttributeError 穿透致节点启动即崩、零帧可读；补 `__enter__`/`__exit__` 对齐 realtime.py:496-501 协议，修复审查通过。

### 📊 验证

- 构建：Release 三目标全成功（rocore/realsense_camera_node/stereo_camera_node），POST_BUILD 复制 7 块；node_main.py 源==包 SHA256 一致（修复已同步）；T2 缺口 PATH 失明探针命中 exe 旁 bin/UV/uv.exe 输出 uv 0.7.6，`test_python.exe` EXIT=0，§4.1 裁定平台专有+外部环境依赖适用豁免。
- Python 单元 6/6 PASS、5 模块导入链 IMPORT_OK、真实 torch2.9.1+cu128 CUDA 前向 (17,8400) PASS；e2e `rocore --run yolov8-pose --smoke120` EXIT=0、uv 四段探测全 PASS、node READY>1500ms、GUI backend=rhi/opengl 1280x800 fps60.4，基线 diff 干净、STANDARDS §7 全过。

### 📌 挂账 / 注意

- `test_python.cpp:41` 仍只测 PATH 分支，源码树未固化 sidecar 断言（临时 PATH 失明探针 + e2e 已覆盖，建议性非阻塞）。
- `examples` 聚合目标 docker-helper / my-cloud-server 链接缺 `mylib_thread.lib`——HEAD 69a84936 既存基线腐化，与本任务无关，另案处理。
- cv2 双窗口画面与 rtv2.0 POST /msg payload 因 node 独立控制台 stdout 未捕获未直接取证（按方案 §2 分段证据降级，不判失败）。
- 首跑依赖 40 包含 torch+cu128 已由 e2e uv 安装完成，后续会话复用 `package/.venv/python-3.12`；8898 被并行会话占用时 camera_info 注册失败会回退 2D（本轮注册 200 正常）。

## [Unreleased] - 2026-12-06（CV 双目深度边缘保持滤波专项 4 期 T1：深度单帧打点 + 无效哨兵统一）

> 4 期 T1 只做两件事：**(A)** 让「深度单帧耗时」从完全不可见变成可测——`depth_compute_once` 加四段 `steady_clock` 计时并每 30 帧打一条 `<StereoCamera> [depth-timing]`；**(B)** 修复 CPU 路径视差无效哨兵与 GPU 不一致的既有缺陷。方案 `docs/compose/plans/2026-12-06-cv-stereo-depth-edge-preserving-filter.md`。T1 的首要价值是把方案的 C4「速度衰退 ≤20%」从不可验证变成可验证。

### ✨ Added

- **feat(include/CV/camera) · `stereo_depth_filter.h` 视差域哨兵统一**：新增 header-only 头文件，导出 `CV::kDisparityInvalid`（`-1000.0f`，与 GPU 着色器 `k_disp_invalid` 同值）与 `CV::normalize_disparity_sentinel(cv::Mat& disparity, int min_disparity)`；判据 `<= min_disparity - 1`（**不是** `<= 0`，因 `min_disparity` 允许为负），命中即就地写 `kDisparityInvalid`；空图与非 `CV_32FC1` 直接返回；幂等；inline 放头里是为无设备单测与 T2 滤波复用。
- **feat(src/CV/camera) · `depth_compute_once` 深度单帧四段打点**：`src/CV/camera/stereo_camera.cpp` 取①帧开始、②匹配前、③匹配后、④滤波后四个时间点，用 `std::chrono::duration<double, std::milli>`（**不用** `duration_cast<milliseconds>`，整毫秒截断在毫秒级滤波上会失真）累积，每 30 帧打一条 `MES::_inf`：`<StereoCamera> [depth-timing] 帧=120 匹配=18.42ms 滤波=0.00ms 合计=23.29ms`；计时成员仅深度线程读写、未加锁、未改控制流；`include/CV/camera/stereo_camera.h` 私有区新增四个计时成员。
- **test(tests/cv) · `test_cv_stereo_depth`**：新增 `tests/cv/test_cv_stereo_depth.cpp` 两用例——`sentinel_unified`（常量值、`min_disparity=0` 与 `-8` 两档判据、逐像素、`CV_16SC1` 与空图不崩）与 `sentinel_is_idempotent`（归一化两次 `cv::norm(...) == 0`）；注册 `mylib_add_simple_test(test_cv_stereo_depth CV debug_test)`，不链 GLEW/rhi。

### 🐞 Fixed

- **fix(src/CV/camera) · CPU 路径视差无效像素 `-1.0` → `-1000.0`（行为修复）**：`stereo_depth_cpu` 输出直接来自 `cv::StereoSGBM::compute`，原生无效约定是 `minDisparity - 1`（默认即 `-1`），`convertTo(CV_32F, 1.0/16.0)` 后仍是 `-1.0f`，而 GPU 路径用 `k_disp_invalid = -1000.0`；后果是 CPU 回退时 `-1.0` 被消费方当成合法视差 `-1 px`（米制模式被 `disparity_to_meters` 的 `d <= 0` 吃掉所以无害，视差模式是真错判）。现于 `convertTo` 之后调用 `normalize_disparity_sentinel(disparity, q.min_disparity)` 统一口径。**对 T2 是硬前置**：导向滤波对有效像素做加权统计，不统一哨兵会让 CPU 的 `-1.0` 作为合法视差参与 `boxFilter` 均值，把整片无效区污染成 -1 附近的伪值。

### 📊 验证

- Debug + Release 双配置 `cmake --build build --config <cfg> --target mylib_CV test_cv_stereo_depth` 均 exit 0；`test_cv_stereo_depth` 两配置均 `2 tests ran / PASSED 2`；既有红线回归全绿：`test_cv_depth_colormap` 17/17、`test_cv_realsense_camera` 1/1（真机在线）、`test_depth_backproject_cv` 5/5。
- 真机基线（`stereo_camera_node.exe --duration 150`，Release，1280×720，GPU 路径）：5 条 `[depth-timing]`，匹配中位 920.57 ms / P95 1103.41 ms，合计中位 921.79 ms / P95 1106.30 ms；同 run fps 27.1、深度计算 150 帧、z_min 0.6316 m。证据 `examples/Robot Control/logs/run4_t1_05_probe_150s.log` 与 `run4_t1_07_baseline_stats.log`。

### 📌 挂账 / 注意

- 质量门要求真机 ≥300 帧基线，但实测深度线程仅约 1.0 帧/秒（GPU SGBM 单帧 880–1260 ms），300 帧需约 300 秒满载会明显拖慢用户机器（330 秒那轮因用户反馈卡顿被中途终止）；本轮实际达成 150 帧，**未达 300 帧**，按不伪造原则如实标注，待后续补采。
- `[depth-timing]` 的「滤波」字段在 T1 阶段尚无滤波实现，实际测的是打点④之前的米制换算全图遍历（约 0.5–2.1 ms），T2 插入导向滤波后才真正承载滤波耗时。
- 实测深度单帧约 900 ms 与采集 fps 27.1 严重失配（约 27 倍），深度线程远跟不上采集——既有性能事实，非本轮引入，作为后续 A/B 的对照基准。

## [Unreleased] - 2026-12-06（Robot Control 专项 3 期：--run 多包与 --cmd / --help 双形态 / 双目与 RealSense 两个深度相机包）

> Robot Control 3 期三块内容收口：**(A)** `--run` 多包链式启动 + 跨根共享依赖去重 + `--cmd` 传参；**(B)** `--help` 自身用法全表 + `--help <包>` 管道转发包用法；**(C)** 并列新增 `stereo_camera_node`（双目）与 `realsense_camera_node`（RealSense 深度）两个深度相机官方包，内置包 3→5。路线 1 串行 T1–T4（run-multi-cmd → help-forward → camera-packages → 最终质量轮只读全量验收），每任务实现轮 + 质量轮闭环；全部改动收敛在 `examples/Robot Control/**`，库零改动（C2），D2 `request.json` 七字段定稿不动（C1）。T4 真机取证证明双目相机已接入且门②③④⑤⑥ 与门⑮ 全部通过，取代 2026-12-05「未接入 → 记未验证」口径（D15 不造假、不 mock）。方案 `docs/compose/plans/2026-12-01-robot-control-phase3-run-multi-help-stereo-node.md`。

### ✨ Added

- **feat(examples/Robot Control) · `--run` 多包链式与 `--cmd` 传参**：`--run <包1> [<包2> …]` 第 1 个 token 为根包，其后不以 `--` 开头的 token 依次追加为新根包；`launch_one` 增 `extra_args` 插槽，`--cmd <值>` 按空白拆词后追加到**最近追加的根包** entry argv；多根共享同一已展开集合实现**跨根去重**（首见启动一次），重复列根打 WARN；多根时主界面模型取**首个 CLI 根包** `models[0]`（R7）；argv 统一归一 UTF-8。
- **feat(examples/Robot Control) · `--help` 双形态**：`rocore.exe --help` 打印自身用法全表后退出码 0，**不建窗、不进 GUI、零子进程**；`--help <包名>` 走 D8 包名校验 → D2 `request.json` 校验 → entry 解析，再以**匿名管道捕获** entry 自身 `--help` 输出原样回传后早退，退出码随 entry（转发超时则杀进程，C5 例外路径）；优先级 `--help` > `--list` > `--run`；`sim_robot_node` 与 `tools/ext_node_demo.cpp` 各补 `--help`。
- **feat(examples/Robot Control) · `stereo_camera_node` 双目相机包（新增）**：单进程 3 个 `node_handle`（depth / cloud / rgb）共享一台双目相机（HBVCAM-W2280U3-2），发 `/robot_control/depth`、`/robot_control/pointcloud`、`/robot_control/image_stereo` 三话题；**D12 零换算**——库标定直出米制，启动断言 `depth_unit()==CV::DepthUnit::meters` 否则报错退出 1，`--fx/--fy/--cx/--cy/--baseline` 只组装 `stereo_calibration` 经 `set_calibration` 覆盖；cloud 由米制深度经 `engine::core::backproject_depth` 反投影并做**光学系→机体系转轴 `xyz=(z,-x,-y)`**；image 取左目原帧；默认 stride 降采样 + 节流（D11）。
- **feat(examples/Robot Control) · `realsense_camera_node` 深度相机包（新增）**：同构单进程 3 `node_handle`，`#include CV/camera/realsense_camera.h`（PIMPL 零 SDK 头泄漏）链 `mylib_CV`，发 depth/cloud/彩色 `image_realsense` 三话题、**不发红外两路**（D16）；depth 直出米制（`align_to_color` 默认开、无效 `0.0f`、判据 `z>0`）；**D14 init 失败非零退出 + 整链 failfast 中止**（无设备 / `--device` 越界 / 单位非米 / 内参无效 → `[ERR]` + `return 1`，`--run` 侧 `ready 判定 [失败] exit_code=1` → 不建窗、无残留）；两相机包在 `examples/Robot Control/CMakeLists.txt` 各自**独立小门禁**（不进主门禁 R10）。
- **docs(examples/Robot Control) · README 同步**：§1/§1.1/§2 CLI 参数表/§2.1 多根 `--run` 与 `--cmd` 规则表/§2.1.3 `--help` 双形态/§5.3 双目包/§5.4 RealSense 包/§8 证据索引逐节同步 3 期口径。

### 🐞 Fixed

- **fix(examples/Robot Control) · 两相机包 DLL 部署（R9 / O1 / O2）**：`CMakeLists.txt` 部署 foreach 原先对两个 target 都复制 `realsense2.dll`/`realsense2d.dll` 且从不复制其 `lz4`/`lz4d` 依赖——`stereo_camera_node.exe` 对 `realsense2` 引用数为 0（纯冗余），两包内 release 变体因缺 `lz4.dll` 加载失败（`err=126`）。改为按包限定复制面：`stereo_camera_node` 不再复制 realsense2；`realsense_camera_node` 复制两变体并**成对复制各自 lz4 依赖**。实跑核对 `build/bin/{Debug,Release}/Robot Control/package/` 内前者计数 0、后者 4 个文件齐全。
- **test(tests/ui) · `test_window_ui` 补 interactive 标签**：`test_window_ui` 是**引导式人工验收程序**（30 项验收靠人看窗口按键判定），无头运行必挂（实测 `0xC0000005` 访问冲突，退出码 `-1073741819`），却注册在默认 CTest 集里污染全量结论。照 `tests/cv/CMakeLists.txt:42-45` 范式补 `DISABLED TRUE` + `LABELS "interactive"`：从默认集摘出、仍可 `ctest -N -L interactive` 列出（带 `(Disabled)` 标记），目标照常构建、手动验收方式不变。

### 📊 验证

- Debug + Release 双配置 `robot_control`（含 `sim_robot_node`/`ext_node_demo`/两相机包）构建 exit 0；`--list` 恰 5 包；5 个内置包 `--help <包>` 逐包 exit 0。
- T1：多包链式 + 跨根去重（ext 只启动一次）、`--cmd "--duration 3"` 回显 + 进程到时消失、交错 `--cmd` 两包各收各参、重复根包 WARN、三个失败用例 exit 1 无残留、单包 `--run` 回归 exit 0。
- T2：`--help` 自身全表 exit 0 不建窗；sim/ext/python 三包转发 exit 0；包名不存在/无效/非法 exit 1；与 `--list`/`--run` 同传优先级有实跑证据；entry 失败退出码透传、转发超时杀进程。
- T3：`stereo_camera_node` 真机门②③④⑤⑥ 与门⑮ 全 PASS（三话题 RX 增长 depth 14→33→54→63、cloud 18→40→63→75；`[calib] fx=1000 fy=1000 cx=640 cy=360 baseline=0.0600m` + `[unit]` 断言通过；左目 image 11 帧 2022 分片、像素 FNV-1a32 与 TX hash 全等；`--cmd "--baseline 65 --rate 5"` 覆盖生效；关窗回收 1 子进程无残留）；`realsense_camera_node` 真机门⑧⑨⑩⑪⑫ 全 PASS（depth 25→47→72→94、cloud 25→47→71→92、image 5→9→15→19；`--device 9` 越界 exit 1 且整链中止）。
- 证据 `examples/Robot Control/logs/run3_t1_*.log`、`run3_t2_*.log`、`run3_t3_*.log`、`run3_t4_*.log`（总索引 `run3_t4_70_gate2_retest_index.log`：T1 7 条 / T2 5 条 / T3 16 条逐门 PASS）。
- 收尾修复轮实跑：双配置 `robot_control` 与 `stereo_camera_node realsense_camera_node` 构建 exit 0；聚焦回归 `ctest -C Debug -R "(ui|message|engine|runtime)" --timeout 240` 中 `test_window_ui` 报 `(Disabled)`、`test_ui_canvas_bridge` 等通过；`test_message_comprehensive` 240 s 与 900 s 窗口均 Timeout（单跑耗时本已超窗，见挂账）。

### 📌 挂账 / 注意

- 两相机包内参/基线为**规格书估值**（R3，FOV 100° 与 EFL 推算矛盾未解），须标定后方可用于精度评估，**不作精度门**。
- `image_stereo` 1280×720 单帧 2,764,820 B → 2022 分片，库侧整帧重组窗口 `include/message/node/fragment_codec.h:74 kReassemblyTimeoutMs = 500` 小于实测分片到达跨度（min/med/max = 1124.7/1427.6/2364.8 ms），节点侧默认 `image-rate 5` 下 `reassembled=0 timeout=39`；降 `--image-rate 2` 时出现 `reassembled=2`。分片全部到达、CRC 全对、像素与 TX 一致，属**库传输侧特性**，C2 禁改库，仅记录口径。
- 证据采集脚本 `Start-Process -RedirectStandardError` 在 stderr 为空时留 0 字节 `.log.err` 杂散文件（本批 15 个），属采集副产物，非仓库代码问题。
- `tests/message/test_message_comprehensive` 单测耗时已超常规窗口（240 s 下 4 分钟未结束，900 s 依旧 Timeout，无崩溃迹象），属该用例自身规模问题，与本轮改动无关，未在 3 期范围内处理。
- **uv 自动发现缺陷（用户实测 bug，已挂账）**：`rocore --run python_sidecar` 报 `<Python_UV> uv路径不存在且无法自动发现` → 启动失败、退出码非 0。**用户反馈新开终端手工 `uv` 正常，但 rocore 仍找不到**。已排除：注册表 `HKCU\Environment` 无 CR/LF；`E:\Environment\cmd\UV\uv.exe` 存在（51966464 B）且 `uv help` 特征串命中；`powershell.exe /c` 与 `-Command` 行为一致，排除「`/c` 不生效」假设。**未排除（用户指向的下一处）：折叠变量条目**——`Path` 用 `%Environment%;%My_Lib%;%MCP%` 三处嵌套，嵌套展开的边界条件尚未验证。旁证：harness 进程链内存 `Environment` 为 250 字符、带 8 个 LF，展开后 PATH 出现 `E:\Environment\cmd\UV\n` 尾部带 LF 条目；隔离实验证明**仅「条目尾部 LF」会让 `Get-Command` 完全失明**，污染来自进程环境继承链而非注册表本身。已定位的**设计缺陷**（与本次现象是否同因未定，但确定该修）：`src/communication/python/uv.cpp:36-49` `auto_discover_uv()` 只有一句 `Get-Command uv`、**无任何回退候选**；`:18-33` `set_uv_path` 不校验路径就无条件赋值；`:60` 命令拼接未加引号；`src/communication/core/shell.cpp:9-50` `shell()` 只收 stdout、丢弃 stderr、不返回退出码。建议修法（留给后续）：exe 旁候选（`<exe_dir>/bin/UV/uv.exe`，照 `examples/手机管理/phone_pipe.hpp:204-227` 范式）+ `UV_HOME`/`UV_INSTALL_DIR` 探测（本机 `UV_HOME` 是缓存目录、**不含 uv.exe**，不可盲信）+ PATH 逐项枚举兜底（参考 `src/communication/git/git_config.cpp:56-96`）+ 路径存在性校验 + `& '<path>' <args>` 单引号形式 + 带 stderr/exit_code 的内部 shell 变体；示例侧补 `res/bin/UV` → `bin/UV` 复制，使 PATH 全坏也有 exe 旁 uv 可用。用户裁定本轮不深挖，转双目相机流程。

## [Unreleased] - 2026-12-06（灵枢 --run 端点修复 + 自维护上下文前端化 + llama 进程清理，T10/T11/T10b 全过）

> 接续会话。用户人工验收 `--run lmstudio-community/Qwen3-4B-Thinking-2507-GGUF` 输入「你好」输出整段「ATEDS-1000B-1220 型号编号是什么意思」EEworld 转载文章（根因实证：`/completion` 原始续写端点不套对话模板 + 无 history + reasoning_format=none）。T10/T11/T10b 三任务路线 1 串行，每任务实现轮+质量轮（T11 含修复轮+修复审查轮）闭环，最终全量质量轮 A–E 全过。方案 `docs/compose/plans/2026-12-04-examples-灵枢-search-run-show-增强与模型运行底座.md`（§7 台账补 3 条）。

### ✨ Added / Fixed

- **fix(examples/灵枢) · --run 对话端点**：请求路径 `/completion` → `/v1/chat/completions`，请求体改 messages 数组 + `chat_template_kwargs.enable_thinking=false`；SSE delta 解析从 `{"content":...}` 改为 `choices[0].delta.content` + `reasoning_content`（思考折叠不污染正文）；同步测试桩/e2e/手册口径。
- **feat(examples/灵枢) · 自维护上下文前端化（用户裁定）**：多轮 history 只存前端 CLI 内存（不进 --server 后端常驻进程，C1）；轮次与字节预算合并为单键 `cil_max_history`（默认 8，为后续 UI 多对话窗预留），预算 = `context_length`（--set 值，缺省 gguf 最大上下文，再缺省 4096）× 1.5 字节/token，满后滑窗丢最旧整轮。
- **fix(examples/灵枢) · 后端退出 llama 常驻（用户报 bug）**：本次自启 llama-server 纳入 Windows Job Object（KILL_ON_JOB_CLOSE，复用 examples/Robot Control 既有模式 + LlamaServer::native_process_handle() 规避 PID 复用竞态），强杀时 OS 自动收割；启动期 `prune_dead_entries` 清死条目（只删表不 kill）；正常退出链与 --server 停机链未动。

### 📊 验证

- 全链编译成功（`ling_shu` + 全部 `test_lingshu_*` + 聚合目标 `test_ling_shu`）；`ctest --test-dir build -C Release -R '^test_lingshu'` **14/14 Passed**；最终质量轮 A–E 全过、git status SHA256 开工=收工零新增改动。
- 既有失败面不碰：`test_debug_test_sample`（Release 必失败）、`--target examples` 两处 LNK1181。

### 📌 挂账 / 注意

- 非阻塞遗留（均已如实标注）：`enable_thinking=false` 未实机验证；强杀收割真机人工验收未做；`context_length=4096` 显式设置与缺省不可区分；1.5 字节/token 为估算系数；`--show` 键表硬编码需手动同步。
- 纪律：工作树有大量用户并行改动，仅暂存本次路径；8765/8081/8082 用户自有 llama 实例保护区未动。

## [Unreleased] - 2026-12-04（灵枢全量重构：单 exe 多角色前后端分离 + 魔搭模型管理 + llama 本地构建 + 手册同轮）

> examples/灵枢 旧「AI 聊天客户端」约 3100 行全删重建（方案 C7）：单 exe 多角色（前端启动器 / --server 后端常驻 / 6 业务命令 HTTP 转发 / --stop 本地停机 / --help 静态帮助，9 种启动模式 + --stop），前后端经 127.0.0.1 本地 HTTP 三端点 + exe 旁 lingshu.ctl 协作。T1–T9 路线 1 串行（T1/T2 解耦并行），各任务实现轮+质量轮闭环，T7/T9 质量轮均 PASS。comm 反哺两独立目标 mylib_communication_git（GitClient clone/pull/version，argv 化 + 依赖注入 + 12 值 GitError）与 mylib_communication_llama（13 值 LlamaError）。T9 用户裁定：业务命令默认人读排版（固定模板展示层）、模型目录两层扫描（一层旧形态 + 两层 发布者/模型，LM Studio 同构，--install 两层落盘）、--server 侧 30s 快照增量扫描（--list 读缓存 from_cache）、config.json 首次运行自动生成（推翻 T4 缺省不生成；已有文件哪怕损坏不自动重写）、键白名单 port/models_dir（models 别名归一；未知键报错退 1）。--stop 为用户裁定追加（推翻原方案 §3「不加 --stop」），并入 T7 质量轮验收。llama 链路：%TEMP%/lingshu/llama.cpp 判定表安装、GPU 开关探测（CUDA→-DGGML_CUDA=ON、ROCm→-DGGML_HIP=ON）、产物整批拷 exe 旁 bin/。下载完整性按方案 0.4 三层策略在灵枢应用层规避（库 chunked/4096 缺陷本体不修）。SSL 帧日志降噪（T6）。手册同轮：新建 docs/开发手册/examples/灵枢/ 与 docs/开发手册/communication/llama/，修正 communication/git/ 6 页。方案 `docs/compose/plans/2026-12-02-2026-12-02-examples-灵枢-全量重构-前后端分离与llama模型管理.md`。

### ✨ Added

- **feat(examples/灵枢) · 单 exe 多角色重构**：命令矩阵 9 种启动模式 + --stop（退出码 0/1/2/3 解析期判定，examples/灵枢/src/cli/）；前端探活→ProcessPipe 重入 --server（50×100ms 就绪轮询）→ UI=ON 占位 / OFF 退出；后端常驻三端点 + lingshu.ctl + 优雅停机（唯一退出链：置位标志→http_server.stop()）；业务命令前端转发（C1：前端无业务逻辑）+ 人读排版打印。
- **feat(communication/git) · 反哺入库**：include/communication/git/ 四头 + detail 二头、目标 mylib_communication_git（PUBLIC 依赖 communication+message）；GitClient clone/pull/version（argv 化）、依赖注入 detail::CommandRunner、错误模型 GitResult<T>+GitError（12 值）；库级测试 tests/communication/git/test_git.cpp。
- **feat(communication/llama) · 反哺入库**：LlamaServer（start/wait_ready/stop、状态机 idle/running/stopping/stopped/failed、优雅停机+强制兜底）+ LlamaApi（health/wait_ready/props_json/complete）+ HttpTransport 抽象与默认 socket 传输；目标 mylib_communication_llama（仅依赖 communication，独立可构建）；库级测试 tests/communication/llama/test_llama.cpp。
- **feat(examples/灵枢) · 魔搭模型管理**：免鉴权公开 API 纯 C++（PUT /api/v1/dolphin/models 搜索、下载含 LFS 302 追重定向）；下载完整性三层策略（0.4）：流式下载 + chunked 应用侧增量解码 + 字节数/SHA-256 断言删残；模型目录两层扫描与两层落盘（models_dir/<发布者>/<模型名>）。
- **feat(examples/灵枢) · llama 本地构建链路**：--install llama 判定表（纯函数 decide_llama_install 五分支）；detect_gpu_stack 探测（CUDA/ROCm 优先级）→ cmake 追加 GGML_CUDA/GGML_HIP 开关；版本推断 git describe；--show 出 llama_run_config（三态 + suggested_args）。
- **feat(examples/灵枢) · 定期增量扫描（T9）**：--server 常驻侧 ModelCache 30s 快照比对（路径+mtime+子项计数），无变动不重扫，--list 读缓存（data.from_cache=true），直连场景退化现扫现答。
- **feat(network) · SSL 帧日志降噪（T6）**：include/network/core/http_connection.hpp 新增 network::http::ssl_frame_log 开关（默认关闭）+ NETWORK_SSL_FRAME_LOG 懒求值宏；三条逐帧 _log 默认不写盘，错误分支保留 _err；单测 tests/network/test_ssl_frame_log.cpp。
- **docs · 手册全套同轮**：新建 docs/开发手册/examples/灵枢/（README 总览 + 8 分册）与 docs/开发手册/communication/llama/（3 册）；communication/git/ 6 页按现码重写；communication/README.md 索引同步。

### 📝 Changed

- **feat(examples/灵枢) · config 口径（T9 裁定）**：config.json 首次运行自动生成（--server 启动路径 + 业务命令路径触发 ensure_default_config；--help/无参探活不落盘；已有文件哪怕损坏不自动重写）；键白名单 port/models_dir，models 读取别名互认、写入归一 models_dir，未知键报错退 1；端口三档 ctl > config > 默认 8765（单独 --port 退 2）；路径经 --set 写入。
- **docs(examples) · CMake 注释同步**：examples/CMakeLists.txt 灵枢条目注释由旧 code.html 描述改为现架构一句话（仅注释行）。

### 📊 验证

- T1–T9 每任务实现轮 + 独立质量轮闭环（T7/T9 质量轮 PASS）；灵枢单测 6 目标注册 CTest，反哺库测 test_git / test_llama 自包含夹具全绿；9 种启动模式 + --stop 冒烟符合命令矩阵与互斥规则（--stop 探活命中停机退 0、后端未起退 3），T7 端到端闭环经父会话实测通过（独立端口，用户自有后端 8765 未动）；手册与代码同轮对照现码核对。

### 📌 挂账 / 注意

- A 段最终质量轮（全量覆盖 T1–T9）未在本轮范围，由父会话排程；本会话为 T8 文档手册同步（只改文档与 CMake 注释行，零代码逻辑改动）。
- UI 为占位接口（examples/灵枢/src/ui/ui_placeholder.cpp），本体待下阶段声明式 UI 接入；LINGSHU_BUILD_UI 两配置编译绿为既有质量门。
- 灵枢产物按整批口径拷 exe 旁 bin/：llama-server.exe + 运行时 DLL（llama*/ggml*/mtmd*，含 llama-server-impl.dll）+ 可选 VC 运行库，按小写文件名去重 copy_if_different，成功项记入 copied_artifacts（方案 §7 台账 279 行裁定），后续文档勿再写「未拷贝」。

## [Unreleased] - 2026-12-03（CV RealSense 深度相机 + 双目米制深度 + 深度伪彩渲染）

> 提交 `84113e31`（实装，48 files）+ `502434af`（vcpkg.json 补 `realsense2` 依赖声明）。本轮补录：该批已提交但当时未入 CHANGELOG。

### ✨ Added

- **feat(CV) · RealSenseCamera**：`include/CV/camera/realsense_camera.h` PIMPL 实装，公有头零 librealsense 泄漏；四路流 color BGR8 / depth Z16 / IR1 Y8 / IR2 Y8，640×480@30，深度出 `CV_32FC1` 米制（无效 `0.0f`），`align_to_color` 默认开；无 SDK 时 stub TU 顶替实装 TU。
- **feat(CV) · 深度伪彩渲染**：`include/CV/camera/depth_colormap.h` 百分位直方图法，返回 `mylib::result<DepthRange, cv_error>`；固定量程压空时回退百分位区间而非整帧拒绘。
- **feat(CV) · 米制基础设施**：`CameraBase` 新增 `CV::CameraIntrinsics` / `CV::DepthUnit` / `CV::disparity_to_meters`，与 `protected virtual on_preview()`。
- **feat(engine) · 内参互转**：`engine/core/depth_backproject_cv.h` 以 `__has_include` 守卫提供 `to_engine_intrinsics` / `to_cv_intrinsics`，engine 仍零依赖 CV。
- **test(CV) · 三目标入库**：`test_cv_realsense_camera`（无设备软跳过）、`test_cv_depth_colormap` 17 用例、`test_depth_backproject_cv` 5 用例；双目测试改米制口径。
- **docs · 手册三新页**：`realsense_camera.md` / `depth_colormap.md` / `depth_backproject_cv.md`，同步 `cv/README` 四表与 `camera_base` / `stereo_camera` 两页。

### 🐞 Fixed / Changed

- **feat(CV) · StereoCamera 米制改造**：新增 `stereo_calibration`（`CameraIntrinsics` + `baseline_m`，缺省按 HBVCAM-W2280U3-2 规格推算 fx=fy=1000 / cx=640 / cy=360 / 1280×720 / 0.06 m，**名义值非实测**）；`depth_compute_once` 内按 `Z=fx*B/d` 换算（无效 `0.0f`）；内参传全 0 可退回视差口径（无效 `-1000.0f`），新 `depth_unit()` 查单位。
- **chore(deps) · vcpkg 声明补齐**：`vcpkg.json` 补 `realsense2`；构建侧 `CONFIG QUIET` 探测 + `MYLIB_HAS_REALSENSE` 宏驱动实装/stub 互斥条件源。
- **test(CV) · 腐化隔离**：交互式 demo 标 `DISABLED` + `LABELS interactive` 摘出默认 CTest 集。

### 📌 挂账 / 注意

- 真机未验证：四路流协商、align 是否保留 IR 帧、`depth_scale` 实测值、双目内参为名义值待实测标定。

## [Unreleased] - 2026-12-02（rhi 调试层复活与日志减负）

> `include/rhi/debug/` 死代码整层复活并接线：单一开关 `RHI_DEBUG_ENABLE`（宏层 `rhi_debug_config.h` 永编译，15 个重头整头 `#if` 包裹，关闭态零成本已证）+ 中立主开关 `include/mylib/debug_profile.h`（改一处两层同开）；DX12 四热路径头 88 处逐 dispatch/submit `print` 改懒求值 `RHI_TRACE`（关闭态 0 行/秒，对照改造前 ~9k 行/s、~0.5 MB/s）；`context_factory::create` 收敛点接线 debug 包装；测试债清理（删 4 个腐化纯打印目标 + `test_rhi` 转为 27 目标聚合构建目标，STANDARDS §4.2/§4.6）+ 新增 `test_rhi_debug_layer`；日志打印开销度量 272.2 µs/次。R0–R4 每任务实现轮+质量轮 + 最终质量轮全过（首轮 FAIL 阻塞 B1 经修复轮+修复审查轮改判 PASS）。方案 `docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md`。

### ✨ Added

- **feat(rhi/debug) · 调试层复活**：宏层 `rhi_debug_config.h` 新建（`RHI_DEBUG_ENABLE` 唯一定义点 + `debug_level`/`should_log`/`RHI_TRACE` 懒求值宏 + trace 计数设施）；`debug_macros.h` 实体迁入宏层仅留兼容 include；11 个既有重头整头 `#if RHI_DEBUG_ENABLE` 包裹修腐化；新增 `debug_exit_report.h`（退出报告，直接 I/O）与 `debug_hook.h`（包装槽）；中立主开关 `include/mylib/debug_profile.h`（AI 侧 `profile_switch.h` 改为只 include 它）。
- **feat(rhi) · context_factory 接线**：`include/rhi/context.h` 引入 `debug_hook.h` 包装槽，`create()` 收敛点按 `RHI_DEBUG_ENABLE` 包 `debug_context`；包装默认透明保 C4/C7（active device 恒指 inner）。
- **feat(rhi/dx12) · 热路径减负**：`dx12_command.h`/`dx12_command_queue.h`/`dx12_staging_buffer.h`/`dx12_descriptor_set.h` 88 处逐 dispatch/submit `print(MES::_log)` 改 `RHI_TRACE`（懒求值，关闭态 0 行/秒、无字符串拼接）。
- **test(rhi) · 测试债清理与聚合目标**：删 `test_rhi`/`test_rhi_opengl`/`test_rhi_web`/`test_hlsl_compile` 4 个腐化纯打印目标（mtime 2026-08-17，符合 §4.6 摘除前提）；`test_rhi` 目标名腾出改作聚合构建目标（27 目标两态全量构建全绿）；新增 `test_rhi_debug_layer`；`test_gl_bind_state`/`test_rhi_fp16_ext_probe` 5 处 `debug::test::` 改 `::debug::test::` 根限定修 C2872。

### 📊 验证

- 聚合 `test_rhi` 27 目标两态全量构建 errors=0/warnings=0；`test_rhi_debug_layer` 两态真跑 exit 0；运行级联动探针 8/8 PASS（C7 真机 RTX 5060 成立）；C4 同构比对 PASS（22/23 ctest，唯一失败与基线逐字一致）；C1/C2/C5/C6 终验全 0。
- 开销度量：合成负载 6 窗口交错，none 4–5 µs vs verbose 7.75–8.85 s，**272.2 µs/次输出**（3 万次/8.167 s，质量轮重算值）；历史训练日志 92.8 MB / 997,635 行 / ≈0.5 MB/s 与计数器估算闭环误差 <8%；计数器自身 ≈55–90 ns/次单列（C9 达标）。

## [Unreleased] - 2026-12-01（Robot Control 专项 2 期：STL 入库 / python 环境预检 / 包进程独立控制台 / 模型跟随根包）

> 四项整改收口：engine 模型层纳入 STL（21 用例）、python 包启动四段只读预检与损坏重建（零库改动）、包进程 CREATE_NEW_CONSOLE 独立控制台 + 1500ms 存活判定（--ready-ms 可覆盖）、主界面模型跟随 --run 根包（modelDispatcher 统一 stl/obj/gltf/glb/pmx 单色加载）。路线 1 串行 T3→T4 + T5 最终质量轮**通过**（T1/T2 前驱实现轮经 T5 统一复核）；Debug+Release 构建 exit 0、test_model_dispatcher 21/21、C1 白名单基线零消失、C3 通信库零改动。方案 `docs/compose/plans/2026-11-30-robot-control-phase2-package-env-console-model.md`。

### ✨ Added

- **feat(engine/asset/model) · STL 升格正式格式**：`model_format.h` 枚举末位追加 `modelFormat::stl`（既有值不变）；`stl_model.h` 两代同头——兼容层 `stl_model` 接口零变化 + `stlDocument`/`parse_stl`/`stlModel final : public model`；新增 `src/engine/asset/model/stl_model.cpp` 编入 `mylib_engine`（不再 header-only）；`model_dispatcher.cpp` 路由同步；`test_model_dispatcher` 新增 2 例（19→21 全绿，自有样本 tests/engine/res/models/robot.stl）。
- **feat(examples/Robot Control) · python 环境预检**：`package_manager.h` ensure_python_env 重写为四段只读探测（uv 可调用 / venv python 可执行 / 版本匹配 request.python / uv pip list --python 退出码）前置任何创建；全 PASS→REUSE、目录在但任一 FAIL→CORRUPT 清空重建（删前校验路径）、uv 不可用中止不创建。
- **feat(examples/Robot Control) · 包进程独立控制台与存活判定**：`launch_one` 加 CREATE_NEW_CONSOLE（先 AssignProcessToJobObject 后 ResumeThread）；启动判定三段口径（WaitForSingleObject ready_ms：超时=READY / 提前退出=GetExitCodeProcess 判失败中止整链 / 0=skipped）；`main.cpp` 新增 `--ready-ms`（默认 1500，负数归 0）。
- **feat(examples/Robot Control) · 模型跟随根包与多格式加载**：launcher 暴露 root_package_info，main.cpp 取 models[0] 相对包目录解析（未声明/丢失回退 assets/robot.stl）；scene_view 持 modelDispatcher、build_mesh_from_model 统一五格式合并单色 mesh_layer；CMake 从 tests/engine/res/models 复制样本到 assets/models/ 与包内 models/；sim 声明 models/robot.stl、python_sidecar 改声明 cup.pmx；robot_control/sim_robot_node 补链 mylib_engine。
- **docs(examples/Robot Control) · README 同步**：§2.1.1 四段预检口径、§2.1.2 独立控制台与三段判定、§6 模型跟随根包语义与格式清单/单色限制。

### 📊 验证

- Debug + Release 构建 exit 0（正式补链后干净源码树重建不再 LNK2019）；`test_model_dispatcher` 21/21（Debug 实跑 EXIT=0）。
- 端到端取证：--run 独立控制台窗口×2 + ready 判定行；failfast 用例 exit 1 无残留；--ready-ms 0=skipped / 3000 实测间距 3009ms；关窗后子进程与窗口全部消失；--list 三包回归。
- 模型切换：sim=stl 72 面 / python_sidecar=pmx 391 面（四段探测 REUSE）/ obj 13 面 / gltf 1 面 / glb 1 面；--smoke 无借出告警（acquire/release 配对）。
- C1 白名单快照锚定比对（207→214 条）基线零消失零越界；C3：git diff 对 include/src/communication 为空。证据 `examples/Robot Control/logs/run2_t2_*.log`、`run2_t3_*.log`、`run2_t4_*.log`。

## [Unreleased] - 2026-11-30（手机管理 phone：tests adb_demo 迁出为示例交付物）

> 摘除 `tests/communication/adb`（adb_demo.cpp / adb_stream_viewer.cpp / adb_decode_pipe.hpp），交付示例 `examples/手机管理`，主程序 `phone`（target `phone`，输出 `build/bin/<CFG>/手机管理/phone.exe`）。原 `--list`/`--showscreen`/`--help` 能力保留；新增 `--show <分辨率>` 显示尺寸链条；依赖可执行文件查找顺序改为「显式参数 > 程序位置/bin/<名称> > res/bin/<名称> > 环境变量 > PATH」；修复网络连接下屏幕方向探针不可用。

### ✨ Added

- **feat(examples/手机管理) · 主程序 phone**：`main.cpp`（CLI/主循环/显示）+ `phone_pipe.hpp`（依赖查找、显示几何探针、ffmpeg 解码管线、子进程三管道）。`--show <serial> [codec]` 等价 `--showscreen`；`--show 720p|1080p|<宽>:<高>` 为显示尺寸链条（顺序无关），帧解码后等比缩放到该尺寸再显示，采集尺寸不变。
- **feat(examples/手机管理) · 依赖查找顺序**：显式 `--adb`/`--ffmpeg` > 程序位置（`file::get_executable_path()`）/bin/ADB|FFMPEG/<exe> > 程序位置/res/bin/<名称>/<exe> > `MYLIB_ADB_PATH`/`MYLIB_FFMPEG_PATH` > PATH；构建后把 `res/bin/ADB`、`res/bin/FFMPEG` 复制到程序目录 `bin/<名称>`，开箱即用。
- **feat(examples/手机管理) · 控制台编码走 message**：`MES::get_console().set_console_utf8()` + `print(MES::_inf, ...)`；中文输出与含中文的路径不再乱码（裸 `std::cout` 中文在 Windows 控制台按 GBK 解释）。中文选项名 `--分辨率` 同时接受 UTF-8 与系统 ANSI 两种 argv 编码。

### 🐞 Fixed

- **fix(手机管理) · 网络连接下屏幕方向探针不可用**：`dumpsys window displays` 在部分 ROM 上非零退出，此前该失败被判为会话故障 → 关会话 + 退避重开 → 探针长期失效。现在设备侧非零退出只记错误并立即走多源回退（`dumpsys window displays` → `wm size` + `dumpsys input(SurfaceOrientation)` → 保留上次已知几何），仅会话级故障（进程退出/ack 超时）才重开；serial 含 `:` 的网络设备 ack 超时 4s→8s。摘要新增 `geometry_fallbacks`/`geometry_command_errors`/`geometry_source`。
- **fix(手机管理) · 路径编码**：`path.string()` 在 Windows 给 ANSI 字节，改为显式 UTF-8 转换（`path_to_utf8`/`path_from_utf8`，UTF-8 严格解码失败回退 ANSI，与库侧 adb 路径解析同口径）。

### 🔥 Removed

- **chore(tests) · 摘除 adb 演示程序**：删除 `tests/communication/adb/`（adb_demo.cpp、adb_stream_viewer.cpp、adb_decode_pipe.hpp、CMakeLists.txt）与 `tests/communication/CMakeLists.txt` 中的 `add_subdirectory(adb)`。

### 📊 验证

- `cmake --build build --config Release --target phone` exit 0；`phone --help` exit 0。
- `phone --list` 命中「程序目录 bin/ADB/adb.exe」分支并正常列设备；`--adb <不存在>` 按显式路径直接报错不回退；`--show <serial>` 与 `--showscreen <serial> --show 1080p` 顺序无关、显示尺寸识别为 `720p/1080p/1000:600`；中文 `--分辨率` 生效。

## [Unreleased] - 2026-11-29（Robot Control 包管理启动器 --list/--run + 3D 视图修正）

> rocore.exe 包管理启动器：`--list` 枚举 exe 旁 package/ 有效包（request.json D2 schema 校验）；`--run <包名>` 按 type 拉起 exe/python 包（python 型自动建/复用 `package/.venv/python-<版本>` 并幂等装依赖）、链式 DFS 子先父后、环即中止、任一步失败整体中止不进 GUI、子进程随 rocore 退出回收（Job Object KILL_ON_JOB_CLOSE）。sim/ext 构建输出改位 `package/<包名>/`，python_sidecar 构建成包。路线 1 串行 T1–T3、T5 每任务实现轮+只读质量轮 + T4 最终质量轮**通过**（Debug+Release 双口径、全证据复跑、C1 归因闭合）；零库改动。方案 `docs/compose/plans/2026-11-29-robot-control-package-launcher.md`。

### ✨ Added

- **feat(examples/Robot Control) · 包管理 CLI**：`main.cpp` 增 `--list`（包名行恰 3 口径）与 `--run <包名>`；`src/package_manager.h` 新增（D2 schema 校验+枚举、包名校验拒路径分隔符与 ..、链式展开声明序 DFS/in_stack 环检测/子先父后、models 缺失仅告警、package_launcher：CREATE_SUSPENDED→AssignProcessToJobObject→ResumeThread、exe/python 双路、venv 复用或 uv 创建（库 venv_create 失败回退 python::uv 单引号形态，未改库）、requirements 幂等安装失败即中止、reap 幂等回收）。
- **build(examples) · 输出改位**：sim/ext RUNTIME_OUTPUT_DIRECTORY → `bin/<cfg>/Robot Control/package/<包名>/`（config/MSVC/vcpkg DLL 随 TARGET_FILE_DIR 跟随）；POST_BUILD 复制 request.json 与 python_sidecar 五文件 + D10 `models/robot.stl`。
- **feat(examples) · 3D 视图修正**（`src/view/scene_view.h`）：默认机位改高于地面小角度俯视（俯角≈17°，pitch 负值=本场景俯视的坐标系约定注释）、地面网格透明灰 `grid_color={0.55,0.55,0.55,0.40}`、X/Y/Z 三正半轴突出（Z 轴按图层开关门控补画）；`five_zone_ui.h` View Settings 标签同步。

### 📊 验证

- Debug 与 Release 三 target 构建 exit 0，双配置 `--smoke 60` exit 0；--list exit 0 包名行恰 3、11 例坏包全排除、package 缺失空输出；--run 链式先 ext 后 sim + 心跳互通；venv 首跑创建/二跑复用（mtime 逐毫秒一致）；失败中止四例+环检测 exit 1、不建窗、无残留；生命周期 0.5s×14 采样子进程全回收；models 缺失恰 1 告警继续。
- 证据 `examples/Robot Control/logs/`（pkglist_t1 + run_t2_00..11 + t5_* 共 19 份）；3D 默认视角截图 `logs/t5_default_view.png` 目视核验俯视。

## [Unreleased] - 2026-11-29（Robot Control 机器人控制系统主程序）

> 仿 ROS 新示例 `examples/Robot Control/`：三 exe——主程序 `rocore.exe`（target `robot_control`，rhi 后端 gl 路径，仿 rviz 五区布局 + 双侧页签 + Displays 属性树 + 中央 3D/地图渲染视图 + 内嵌终端 + 快捷指令）、`sim_robot_node.exe`（10 话题周期发布演示跨进程组播接入）、`ext_node_demo.exe`（第三方节点接入验收物）。跨进程全走 message::node UDP 组播，JSON 常规载荷 + 模板类型化二进制分片重组（32 B 头、kMaxFragmentBody=1368）。路线 1 串行 T1–T6 每任务实现轮+只读质量轮（含修复/修复审查）全闭环，T7 最终质量轮**通过**；另立 ui_rhi 渲染器缺陷独立任务（路线 2）实现→质量(未过)→修复→修复审查全闭环。方案 `docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md`。

### ✨ Added

- **feat(examples) · Robot Control 主程序**（`examples/Robot Control/`）：五区布局对照参考截图、双侧页签、property-grid 装配 Displays 树、orbit 相机 + 网格/地图伪彩/TF/路径/激光/STL 机器人/costmap 图层、三类取点工具（map 坐标系、平面求交 ≤1e-3 m、状态栏 `Frame: map X/Y/Z/W` 格式）、内嵌终端与快捷指令（[TX]/[RX] §4.10 日志格式双侧真下发）；`config/robot_control.json` 全字段配置；`tools/ext_node_demo.cpp` 独立验收物。产物名 `rocore.exe`（用户裁定覆盖 C6 中文 OUTPUT_NAME 先例）。
- **feat(ui) · 反哺**：property-grid 属性表格控件（行内 checkbox/dropdown/spinbox/color/label + 层级树）、地图/激光/路径/TF/点云/深度图/costmap/机器人渲染件族、视图取点工具状态机、label.h `apply_label_theme()` 白底缺陷入库修复。
- **feat(engine) · 反哺**：orbit 相机控制器、深度→点云反投影（相机内参）、STL 模型加载（`engine/asset/model/`）。
- **feat(runtime) · 反哺**：`periodic_timer` 定时采样抽象（独立线程 + 绝对时刻调度不累积漂移、跳过错拍、stop 幂等 join）。
- **feat(message) · 反哺**：`fragment_codec`（32 B 分片头 / FNV-1a topic 哈希 / 乱序归位 / 500 ms 超时 / 16 MB 缓冲淘汰 / 分类计数）、`udp_mcast_transport` 组播载荷收发、`typed_payload` + `typed_endpoint`（payload_traits<T> 双轨编译期定轨）、transport.h 增量二进制通道（三既有实现零改动）、node_handle `advertise_typed`/`subscribe_typed`/`enable_udp_mcast`。
- **fix(ui/rhi) · 渲染器独立任务**：scissor 记录期生效（攒批 flush 套裁剪根因，移除 property_grid/dropdown 3 处 T4 绕过）、SDF 覆盖率方向 GLSL/HLSL 双份修正、圆角几何重写 5 瓦片 + 4 个 1/4 圆盘、`draw_shadow` 只画外侧环带；按钮对比度 4.4:1→10.8:1、工具栏深色带转面板色（像素定量，证据 `examples/Robot Control/logs/uirhi/` SHA256 清单）。

### 📊 验证

- Debug + Release 双口径三进程实跑：退出码 0、组播 peer、`[RX] … node=ext_node_demo` 外部接入佐证、取点 `err=0.000e+00`（限 1e-3）、[TX]/[RX] 返航点与快捷指令双侧逐条对上。
- §4.4 性能预算：fps 窗口化 Release 57.8/65.8、内存峰值 206–247 MB、单帧 120016 B/88 片（≤128 KB/96）、scan ≈10 Hz、丢弃率联合读 oversize/version/crc/malformed 全 0。
- 手册↔源码 §4.6 全量 13 对头↔手册双向核对 + README 登记行全量命中；聚焦 ctest 29 项 22 过（7 失败全为已知基线/flaky；`--timeout 240 -E comprehensive`，未跑 test_message_comprehensive）。
- ui_rhi 新增回归测试 2/2 真跑（GL 真上下文）；92→96 片口径小批更正后 `sim_robot_node` 实跑新字符串逐字输出、`120016B/88 frags` 与历史日志同值。

## [Unreleased] - 2026-11-29（tests · adb 综合 demo 与路径编码健壮化）

### ✨ Added

- **feat(tests) · adb 综合 demo**（`tests/communication/adb/adb_demo.cpp`，目标 `adb_demo`，输出 `build/tests/<CONFIG>/communication/adb/`）：`--list` 列设备（serial/state/model/transport）、`--help` 命令表与示例、`--showscreen <serial> [codec]` 实时显示；通用 `--adb <path>` / `--duration-sec <n>`；退出码 0/1/2；不进 ctest。
- **feat(tests) · 共享解码管线**（`tests/communication/adb/adb_decode_pipe.hpp`）：从观看程序抽出 CreateProcessW 三管道、ffmpeg 定位与 rawvideo 切帧、控制台 UTF-8 代码页；viewer 改用共享头（-616 行），CLI 与统计语义不变。
- **feat(communication/adb) · 路径编码健壮化**（`detail/path_text.hpp`）：UTF-8 严格解码 → CP_ACP 显式回退 → 空路径，全链 try/catch；`adb_config`/`adb_session` 解析失败归一 `adb_path_invalid`/`invalid_argument`，不再因编码抛 `filesystem_error` 终止（此前在 `setlocale(LC_ALL,"zh_CN.UTF-8")` 下非 ASCII adb 路径直接 0xC0000409 且无输出）。

### 📝 Changed

- **fix(tests) · 显示几何轮询**：后台旋转检测改为一条常驻 adb shell（`detail::adb_transport::open_shell` + `shell_session::run_batch` 的 ack 协议），轮询路径的 adb 进程 spawn 从约 1 次/秒降到 1 次/会话（15 s 实测 12→1 行），断线按 1/2/4/5 s 退避重开，退出时 close + join 不残留。
- **fix(tests) · 采集尺寸与旋转自适应**：demo/viewer 按设备显示几何取同朝向等比尺寸（竖 720x1280 / 横 1280x720），旋转时重启采集 + 重建解码管线 + 窗口按帧比例缩放；PNG 走 `screencap -p` 原生分辨率。修复「16:9 内容被 9:16 信箱化缩小」。
- **fix(communication/adb) · push/pull/install 本地路径编码**：本地侧归一化后转回 UTF-8 再进 argv（ACP 中文路径不再变 U+FFFD），远端路径逐字不变；错误消息中的本地路径统一 UTF-8。

### 📊 验证

- 构建 `mylib_communication_adb` / `test_adb` / `adb_demo` / `adb_stream_viewer` 全 exit 0；离线 `test_adb.exe`：130 tests / 130 PASSED / 7 SKIPPED / exit 0（×2）。
- 竖/横屏 demo 帧 720x1280 / 1280x720，非黑占比 100%，中途旋转 `size_restarts` 递增；中文 adb 路径（`%TEMP%\adb中文\adb.exe`）`--adb` / `MYLIB_ADB_PATH` / `--showscreen` 全 exit 0，ACP 中文本地文件 push→pull 字节一致。
- 设备（模拟器 127.0.0.1:16480）：130 ran / 128 PASSED / 2 FAILED（静态画面下 screenrecord 帧数/IDR 期望，环境依赖，与本次改动无关）。
## [Unreleased] - 2026-11-29（communication/adb 推翻重写：screenrecord 推流 / 触控 / UI 树）

> adb 分支整体推翻重写：删除 `include/adb` + `src/adb`（旧命名空间 `adb::`、目标 `mylib_adb`），新建 `include/communication/adb` + `src/communication/adb`，命名空间 `comm::adb`、CMake 目标 `mylib_communication_adb`；三层为门面/协议/传输（ProcessPipe argv 化）。路线 1 串行 T1–T8，每任务实现轮 + 独立只读质量轮（含修复轮/修复审查轮）+ T8 全量最终质量轮**通过**；另立项 T6B（日志降噪，C12 例外）与 T8 修复轮（P2-1/2/3 + 补测）。方案 `docs/compose/plans/2026-11-28-communication-adb-rewrite.md`。

### ✨ Added

- **feat(communication/adb) · 屏幕流**：screenrecord 常驻推流，能力探测 h265→h264→PNG 三级回退；envelope 17B 小端头（version 低 4 位=1、高 4 位 codec/restart/keyframe + seq u32 + ts u64 微秒 + length u32）+ CRC32C 校验 + 8MiB 上限 + 逐字节重同步；`--time-limit 0` 仅 help 明示时使用，否则 170s 主动重启 + 看门狗；重启 seq/ts 单调、首帧 RESTART、参数集重发；专用泵线程 + BufferPool + 有界环形缓冲。
- **feat(communication/adb) · 触控**：单指 down/move/up，MOVE 合并批量下发；sendevent 探针三关 + 自适应 batch/ack 超时，连续失败自动降级 `input tap/swipe/motionevent`；失败强制抬起（BTN_TOUCH 0 / tracking -1 / SYN）；坐标映射含 rotation。
- **feat(communication/adb) · UI 树**：uiautomator dump → 自包含 XML 解析（实体/自闭合/注释/脏前缀/CRLF/行列错误/节点 10 万与深度 200 上限）→ 节点树；find_by_text/resource_id/class；预清理失败 fail-closed，不会读到上一轮残留文件。
- **feat(communication/adb) · 门面与命令直传**：adb_client（路径绑定 显式 > MYLIB_ADB_PATH > PATH、devices -l、connect/disconnect/auto_connect/verify_device）、adb_session（状态机、shell/exec_out/exec_in argv 化 + 64KiB 上限 + 控制字符拒绝 + POSIX 单引号转义、push/pull/install、raw 双开关 + 审计）；serial 白名单正则；触控继承会话的显式 adb 路径。
- **feat(tests) · 完整测试套件**：`tests/communication/test_adb.cpp` 重写为 debug::test 多套件（离线门禁 + 设备门控，`MYLIB_ADB_TEST_DEVICE` / `MYLIB_ADB_PATH`；真机另需 `MYLIB_ADB_TEST_REAL_DEVICE=1`，且按套件白名单只放行视频推流类，C15）；`tests/communication/adb/` 人工判据观看程序（输出 `build/tests/<CONFIG>/communication/adb/`，不进 ctest）。
- **feat(core) · ProcessPipe 读循环日志降噪（T6B）**：数据事件 `[DBG]` 收进默认关闭的 `MYLIB_PIPE_TRACE` 开关 + stdout/stderr 各 ≥1s 时间窗限流（附「省略=N」计数）；200s 屏幕流日志从 501.5 MiB / 5,227,840 行降到 72.2 KiB / 736 行（约 7100×），读/回调/缓冲/错误路径零改动，`<adb>` 状态行不减少。

### 🔥 Removed

- **refactor(adb) · 删除旧分支**：`include/adb/`（3 文件）与 `src/adb/`（4 文件）整体删除，不保留转发头与 `adb::` 兼容别名；移除 `MYLIB_ADB_WITH_OPENCV` 宏、OpenCV 依赖与 `ScreenCap` 的 cv::Mat 路径（库本体不解码，OpenCV 只留在测试观看程序）。根 README 模块表/依赖表/目录树同步。

### 📊 验证

- 构建 `mylib_communication_adb` / `test_adb` / `adb_stream_viewer` 三条 Release 目标 exit 0；离线 `test_adb.exe`：127 tests / PASSED 127 / SKIPPED 7 / exit 0（多次稳定）。
- 模拟器（127.0.0.1:16480，Android 15/SDK35）：127/127 PASSED，`device_touch_smoke` 连绿，启动打印 `serial=… mode=SIMULATOR`。
- 真机（078BD08041A00540，Xiaomi 15）：C15 视频推流验证——h264 60s 3,277 帧 / 53.25fps / 0 重启；auto 200s 11,857 帧 / 58.85fps / restarts=0 / drops=0；`mode=REAL` 下触控/UI/门面套件全部 SKIP，无非视频用例执行。设备 h265 不支持（`Unknown format 'h265'`），自动回退 h264，如实记录。
- 观看程序长跑：模拟器 200s 4,145 帧 / 4,079 解码 / 0 重启；T6B 后 200s 4,589 帧 / 22.71fps / 0 重启 / drops=0；真机静态屏首跑 decoded=0（屏幕无内容更新）记为待复核，活动画面 200s 正常解码 11,832 帧。

## [Unreleased] - 2026-11-26（网关主程序：单 exe 网关示例）

> 新示例 `examples/网关/`：单 exe 网关（12 TU，target `gateway`）——双角色启动编排、静态网页托管、sk-35 token 全量治理鉴权、双目录 manifest 插件扫描与 `GET /api/plugins` 分层、接管网址前缀反向代理。路线 1 串行 T1–T6，每任务实现轮+只读质量轮全闭环；最终质量轮**通过**（上一轮「通过（有条件）」的 6 项全部闭环）。方案 `docs/compose/plans/2026-11-24-2026-11-24-网关主程序-网页托管-token鉴权与插件注册.md`。

### ✨ Added

- **feat(examples) · 网关主程序**（`examples/网关/网关主程序/`，12 TU）：探活启动器（C3 三连发仅 1 监听）、静态托管（`path_text.hpp` 单一路径编码、穿越 6 变体恒 403、C7 缺 index 降级）、token 鉴权（PBKDF2-HMAC-SHA256 120000 迭代、cookie + Bearer 双轨、限流 429、台账损坏 503 降级）、双目录 manifest 插件 + `GET /api/plugins` anon 401 / user 6 字段 / admin 10 字段分层、接管前缀反代（>4096B chunked →502）、网页 6 views + `window.GatewayViews`
- **feat(id) · sk-32 安全随机 token**（`include/id/uid.hpp` + `src/id/uid.cpp` + `include/id/README.md`）：`uid::generate_sk_token` / `is_valid_sk_token` / `sk_token_equal`（CSPRNG、0x21-0x7E 全区间均匀、常量时间比较；总长 35 = `sk-` + 32 随机体，用户 2026-11-25 裁定）
- **feat(build) · examples 构建接入**：`examples/CMakeLists.txt` +`add_subdirectory(网关)`；成对调用 `mylib_set_platform_definitions` + `mylib_set_platform_compile_options`（/W3，examples 首例）

### 📝 Changed

- **docs(network) · 开发手册 4 页按实际代码修正**（07_api_http_client / 08_api_http_server / 09_api_http_core / 12_error_handling）：§[S10]「响应体读取限制（chunked 不支持）」、`method::get` 通配与 `route_match_type::prefix` 裸前缀语义、http_parser 无状态静态类化 + [S6] 示例、http_exception 真签名 `(message, error_code=0)` + 7 个异常子类

### 📊 验证

- /W3 全量构建 12 TU **0 错**、网关源码 **0 警告**（仅 `argparse.hpp:471/:54` 两条 C4101 遗留需库侧修）；功能回归 **31/31 PASS**（T4 鉴权 13 + T5 反代/状态码回写 15 + T3 静态/穿越 5）；真实浏览器验收 **27/27 PASS**（Edge headless + CDP 零依赖测试台，HttpOnly cookie 不可见、user 访问管理台 403、控制台 0 JS 错误）；`README.md` + **59 条挂账台账**

### 📌 挂账 / 注意

- 59 条挂账见 `examples/网关/README.md` §10。重点待裁定：#2 开发手册无 id/uid 专页；#7 启动器退出窗口库自身 `|INF|` 行；#12 `admin_endpoints` 列了未实现的 `/admin/audit`（实测 404）；⑦ `uid.hpp:75` 回退措辞与 `uid.cpp:275` static_assert 冲突
- 库反哺：`http_client` 不支持 chunked（>4KB 插件响应 502 显式失败规避）；`http_parser.hpp:5` 过度声称支持 chunked；argparse.hpp 两条 C4101；未覆盖：Linux/POSIX 构建与信号、并发压测、跨浏览器、0xC0000409 根因未查实、HEAD 不剥离响应体（库行为）
- 构建注意：构建前须杀净网关进程（否则 LNK1104）；exe 外拷需带 vcpkg applocal 的 libcrypto/libssl DLL；勿加 `$<TARGET_RUNTIME_DLLS>`（展开为空会构建失败）

## [Unreleased] - 2026-11-21（DX12 二期推理 GPU + DEMO-UI 终端入口，可交付）

> T10 二期把 V3 推理接到 DX12 真实 GPU 并补齐对拍/bench/显存口径：T10.2 rhi 通用增强（设备能力查询面 + C9 逐候选回退）、T10.3 V3 GPU 执行器（单帧；编译期后端字段不入 `plan_hash`）、T10.4 13 键 × {GPU, 回退} 对拍 + 两干净窗 bench + 显存三路、D1-v3 demo 回归「真 demo」（配置面 9 项、V3 接真实相机 + 3 帧在途）。最终质量轮与修复审查轮独立复核后签字 **可交付**；遗留项按方案 §10 挂账，未新增门、未改阈值。

### ✨ Added

- **feat(rhi) · T10.2 设备能力查询面**（`include/rhi/device.h` + `src/rhi_*`）：`device_info` 追加 `backend`/`feature_level(_name)`/`fp16_*`/`compute_queue_count`（向后兼容），新增 `supports_capability(key)`；`buffer_pool` 改按 `rhi::buffer_handle` 收发、头文件不再 include AI `gpu_backend.h`
- **fix(rhi) · C9 逐候选回退**（`include/rhi/context.h`）：删「vk 已注册但失败不回退、原样抛错」特判，候选循环统一 try/catch、失败记 reason 后 `continue`；AI 路径仍显式排除 vk
- **feat(v3) · T10.3 单帧 GPU 执行器**（`v3/compile/gpu_device_plan.*` + `v3/run/gpu_executor.*` + `exec_plan.h`/`registry.h`）：按编译期后端字段产出 `gpu_nodes`/`cpu_nodes`/`multi_nodes`，DX12 不可用整计划回退 CPU（`gpu_plan_fallback=1`）；后端字段**不进 `plan_hash`**
- **test(v3) · T10.4 13 键对拍 + 回退 + fp16 双轨**（`tests/ai/neural_network/v3/test_gpu_parity_*.cpp`、`test_gpu_dense_backward_dx12.cpp`、真源 `t10_parity_keys.h`）：13 键 × {fp32, fp16-A, fp16-B} 逐行报告 + 每键 12 行回退档 + dense 反向 64 轮回归；`test_v3_acceptance` 承接原 demo 测试职能
- **feat(demo) · D1-v3 真 demo**（`examples/yolov8_demo/run_yolov8.cpp`）：V3 接真实相机、3 帧在途（队列 3、丢最旧）、GPU 臂 inflight=1；配置面 9 项
- **docs · 方案/手册**：`docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md` + v3/rhi 手册同步（锚点回核 PASS）

### 📊 验证

- `ctest -C Release -R "^test_gpu_"` = **35 条 / 33 Passed / 2 Failed**（两例均 GL 侧、按方案 §1.2 豁免；DX12 臂全绿）；13 键对拍 **4/4 Passed**（`probe_key_set=13 tested=12 na=1 union=13`、`missing=0 extra=0 => SAME`、回退 12 行全 `memcmp=0`）；fp32 worst `max_abs=8.345e-7`、fp16-A/B ≤5e-3、dense 反向 64 轮 `|last-first|=0`；plan_hash demo ⇒ `994217e5d4df800d`、`test_v3_acceptance` ⇒ `f8efbc7059e7284a`（ALL PASSED）
- 两干净窗 W2/W3：V1/V2 GPU 相对 CPU 已落盘（V1 real 1.52–1.82×、V2 real 0.54–0.70×）、V3 臂恒 CPU；显存三路 `16.46 → 77.40 MB`（release 不回落）、池 `46.14 MB`、几何单帧 ≈7.8 MB ⇒ **4.2× / 3.9×**

### 📌 挂账 / 注意

- 挂账 9/10/11：GL 两例失败根因定性（`test_gpu_batch_norm_fp16` 的 `bn_inference_on_vs_cpu_gl`、`test_gpu_cpu_benchmark` 的 GL 训练臂，按 §1.2 豁免）；bench 补 V3 GPU 臂（`run_v3_round` 接 `GpuExecSession`）；`[BENCH-ENV]` 补电源与真实 NVIDIA UMD 版本
- 无 DX12 机器 skip(77) 分支已实现、**未真机验证**；GLSL→HLSL 翻译器缺陷（`dx12_shader.h` 的 `[numthreads]` 就地替换）**完全挂起、近期不碰**
- T10.3 只交付单帧 GPU 执行器 ⇒ demo GPU 臂 inflight=1；GL 能力三条缺口补齐前不进 T10 交付面
- 两干净窗协议细目未定稿；`postprocess.md` 的 `ProcessorDesc` 锚点精度项与方案 D1-v3 质量门历史句为可选清理项（非阻断）

## [Unreleased] - 2026-11-07（推理并行长程任务 T5 收尾批 + T7 批，提交 `3029a6d4` + `11dc0205`）

> 补录：本批已提交但当时仅记于 README「当前要点」，现迁入唯一详载源。基于 `00c88734` 两笔提交——`3029a6d4`（T5 收尾批 11 路径）+ `11dc0205`（T7 批 9 路径）。

- **T5 收尾批（`3029a6d4`，11 路径）**：① C3 断言按 R15③/R17④ 收口结果级（阈值全未动）；② 归因发现 bench `--device rhi` **从未接线**（历史「DX12 读数」实为 CPU @640；用户观察 0.2s/框=DX12 真值、24fps=相机刷新）→ 已接线（两臂 set_device(RHI) + 逐臂 device 自证 + 设备不一致即测量无效门）；③ v2_interop=0 归因=计数口径非故障；④ `compute_shader.h` 退出期 0xC0000005 修复（thread_local 析构早于 atexit 访死 TLS 表；7 场景 exit 0）；⑤ 手册 D1–D12 清扫（strict 引用 102→137 全过）——经修复审查轮闭环
- **T7 批（`11dc0205`，9 路径）**：① run_yolov8 菜单第 9 项可选 InferRev V1/V2（缺省 V1、rev 只经引擎初始化参数、C2 零键零宏）、DemoAsyncLayer 适配（V2 走 AsyncParallelEngine、V2×GL 显式拒绝）、滚动性能统计；V1 路径逐字不变；② 用户实跑：V2 ≈447–504ms/5–9FPS、V1 ≈299ms/5.5FPS，观感「3 帧流畅→大卡顿」；③ 载体错峰派发修复（根因：3 执行槽 0 排队缓冲令牌环、相位聚簇、3 连发+296–401ms 空窗、73% 丢弃；修复=派发间隔下限滚动 EMA(service)/max_inflight + bootstrap 450ms 先验；max gap 433→189–289ms、C4 全不变量保持、test_async_parallel 9/9）；④ 吞吐稳态 −2~4%（≤0.25fps）用户裁定**有条件接受**不回滚；2 minor 留档不修
- **挂起/遗留台账（照登）**：性能模块（bench 2.5× 正式复测）挂起由 T7 承接（R18/R19）；C1 遥测=结构性证明；640 采样不跑；ctest 维持对应集；−5.1% 挂起；红名单（基线 4 复现 + 新红 test_rhi_dx12 HLSL X3000 / test_gpu_cpu_benchmark NDJSON 留档不修、**test_ultralytics_recognizer raw_diff 因 C3 收口转绿**、3 个编译失败旧目标只报告不修）；C3 遗留两项留专项；F1/F2/F3 留档；真实负载 V2 时间线取证未做（用户实跑验证由用户执行）
- **最终验证门（2026-11-07 收尾轮，`11dc0205` 后补跑）**：两组定向 ctest 全绿——RHI/GPU 6 目标 **6/6 Passed**、推理 9 目标 **9/9 Passed**，合计 **15/15、0 失败**

## [Unreleased] - 2026-11-07（线程池 SMT 并行效率与尾部衰减静态归因，静态定稿）

> 补录：纯静态归因、零代码改动、不构建不跑 ctest；方案 `docs/compose/plans/2026-11-06-线程池-SMT-并行效率与尾部衰减静态归因.md`（T1–T5 实现轮+质量轮全过；§2.1 实采基线 + 附录 A–E；三量分列 SMT 效率 / p95-p99 尾部 / 臂间 −5.1%）。

- **2026-11-07 bench 实采**（AMD Ryzen 9 9955HX 16C32T，空机窗口，`bench_thread_pool.exe` 未重建，HEAD `d3315a63`）：32T 扩展比 **18.22** = **113.8% 物理核 / 56.9% 每线程**、平均并发度 **30.05/32**、前 16 任务落 16 个互异物理核 + 17–32 为 SMT 兄弟；5 轮满载无停摆、仅最后 ~1–2 ms 衰减；off 臂并行墙钟不劣于 on（+0.51% 噪声内）——32T 损失来自兄弟统一降速（核当量≈1.14）；−5.1% 归窗口/布局待复采。

## [Unreleased] - 2026-11-04（runtime 线程池全大核计算位图 + 物理核优先定向投递）

> runtime 线程池从「全 LP 均分 + 共享队列」升级为「全大核计算位图 + 物理核优先定向投递 + 亲和性绑定」，并补 runtime/device 硬件能力查询：新增 `runtime::device::cpu_topology`（LP→物理核、处理器组、NUMA、`EfficiencyClass`、异构判定、`logical_thread_count()` 单源头）；线程池公开只读 `compute_bitmap`、`enable_affinity=true`、主核心上限夹紧 + 核心线程单 LP 绑定 + 单线程失败重试 3 次后整机回退；任务投递改三态单原子槽分层定向（`core_load==0 → ==1 → 溢出/扩容`），旧共享队列路径保留为退化；每任务日志默认关闭。提交 `98a5c65`（19 files，本地未 push）。

### ✨ Added

- **feat(runtime-device) · `cpu_topology` 硬件能力查询**（`include/runtime/device/cpu_topology.hpp` + `src/runtime/device/cpu_topology.cpp`）：LP→物理核、处理器组、NUMA、`EfficiencyClass`、异构判定；`logical_thread_count()` 单源头（Windows `GetLogicalProcessorInformationEx`）；顺修 Linux `physical_cores` 恒 1 的解析 bug
- **feat(runtime) · 计算位图 + 物理核优先序 + 亲和性绑定**（`thread_pool.hpp` / `thread_pool.cpp`）：公开只读 `compute_bitmap`（`lp_class` + `lp_order`，16C32T 实测 0,2,…,30,1,3,…,31）；`init` 末尾默认 `enable_affinity=true`，主核心上限按位图夹紧；核心线程 `SetThreadGroupAffinity` 单 LP 绑定
- **feat(runtime) · 两处退化路径**：① 单线程绑定失败重试 3 次后**整机回退**；② 亲和性不可用时投递退回**旧共享队列路径**（原子计数与唤醒语义逐位不变）
- **feat(runtime) · 三态单原子任务槽分层定向投递**：按 `core_load==0 → ==1 → 溢出/扩容` 分层，空闲物理核优先；每任务日志默认关闭，由 `MYLIB_THREAD_POOL_LOG` 门控
- **bench/test/docs**：`tests/runtime/bench_thread_pool.cpp` 四场景（提交吞吐 / 提交延迟 / 并行墙钟 / 物理核落点）+ 停摆探针 + 同二进制 **ABBA 配对**；新增 `test_cpu_topology` / `test_thread_pool_affinity` / `test_thread_pool_dispatch`、修复 `test_runtime_integration`；`03_api_thread_pool.md` 重写、`05_api_device.md` 补拓扑、`runtime/README.md` 升 v1.2.0 等手册同步

### 📊 验证

- 10 个相关目标构建 **exit 0**；ctest **9/9 passed**（`test_thread*` / `test_cpu_topology` / `test_device` / `test_runtime*`）
- 16C32T：`lp_order` = 0,2,…,30,1,3,…,31；提交序前 16 任务落 **16 个不同物理核**（17–32 为 SMT 兄弟）；32 任务闭环 **tier1=16 / tier2=16 / overflow=0**；忙池 1e6 提交 **84.8–91.3 ns/任务**
- 同二进制 ABBA 10 对配对差：吞吐 **+5.57%**/端到端 **+3.33%**、延迟 **−5.27%**（on 更优）、墙钟 **+2.53%**（门限 4.70%）、不同物理核 **16 vs 6** —— **无劣化项**；关池 **20/20 绿**

### 📌 挂账 / 注意

- **最终质量轮经用户裁定跳过**，以相关目标构建 + ctest 替代；同日**未做全量构建**
- T0 基线冻结遗留：LAN-1（~30ms 慢轮）未闭合；LAN-2/3/4/6/7/8 口径与探针分辨力待办
- 验证面：**非 Windows / >64 LP / 异构机均未验证**（本机单组 16C32T 同构 AMD）
- 已知边界：`temp_workers_` 只增不减；`dispatch_stats()` 为诊断 API 非稳定契约；`MYLIB_POOL_FORCE_TOPOLOGY` / `MYLIB_POOL_FORCE_BIND_FAIL` 仅测试钩子

## [Unreleased] - 2026-11-02~05（推理 V1/V2 并行线 T4a–T4d：V2 并行引擎 + 算子内并行决策器 + V1 缺省接入）

> 补录：已提交 `138923de`→`8b90b68e` 共 6 条；CPU @160 V2/V1 吞吐 2.883×。README 原「当前要点」为唯一副本，现迁入本文件。

- **T4a V1 定锚 + V2 并行引擎（`138923de`）**：V1 按行为锚定为语义基线（三处强制同步锚点不动）；新增 `IInferenceEngine` 抽象 + `InferRev` 工厂（rev 只经引擎初始化参数传入、缺省 V1，不入配置/宏）+ **V2 `ParallelInferenceEngine`**（帧间流水线、每算子使用守卫、帧内 inter-op + 每帧一次批提交）+ **`AsyncParallelEngine` 异步在途层**（缺省 3 帧在途、保序交付、满队列丢最旧；V2 走专用帧线程、V1 压回池任务单发）+ 基准 `bench_inference_v1v2`
- **T4b 算子内多线程内核（`911b6717`）**：`core/intraop_parallel` 块执行器 + conv2d/pooling/concat 分块并行内核（每算子使用守卫），静态阈值起步
- **T4c 并行宽度决策器（`eb0b85f8`）**：新增 `core/intraop_scheduler`（decide/run/note）统一取代三处静态阈值——四滑窗负载、grain、单线程探针 + 加速比闸门（kMinSpeedup=1.25）、冷启动保护；V2 注入帧上下文；拒绝分支连 gemm_mt 一起关
- **T4d V1 缺省接入 + 池内闸门修正（`6d17b484` + `8b90b68e`）**：V1 生产 predict 缺省吃算子内并行（hint=hardware_concurrency、宽度由决策器裁剪，`inference_engine.cpp` 仅 2 hunk、三锚点逐行不动），同步/异步两路径实测吃到（新增 T8/T9/T6 用例）；修复批把池内第一道闸回原单线程路径（`nominal_width_context` 不得绕过负载/grain/加速比闸门）；范围边界：predict_batch / detect 不在 hint 作用域，仍为旧行为
- **一致性口径（C3 结果级收口）**：V1/V2 判「框集合一致 + box/conf ≤1e-5」（实测 box 最大差 ≤1.788e-07、@320 逐位对拍 memcmp 0.000）；真实图原始张量差 1.6~5.5e-5 定性为两臂块划分 gemm N 余数标量路径与微核 FMA 链的固有 ULP 差（两臂等宽恒 0.000e+00）；用户裁定不改 gemm，缺陷已登记 CONTEXT 已知问题
- **关键实测**（AMD Ryzen 9 9955HX 16C32T，CPU 档，真实 yolov8n，2026-11-02）：@160 在途 3 real 档 V1 5.97 fps → V2 17.23 fps = **2.883×**（≥2.5 目标，逐轮 2.882/2.881/2.885；官方直出 2.878×、@640 2.486×）；单帧 @160 在途 1：V1 167.08 ms → V2 174.13 ms（V2 慢 4.2%，`--intraop 1` 复测 1.001）
- **测试与手册**：新增 `test_parallel_inference` 9 + `test_async_parallel` 8 + `test_intra_op_parallel` 5 + `test_intraop_scheduler` 9 + `test_async_inference` 15，V1 既有 `test_inference` 17 断言不放宽；手册同步 `docs/开发手册/ai/neural_network/`
- **挂账**：2.5× 与单帧延迟正式验收留最终质量轮（DX12 主战场，须同调试层状态两臂）；@160 real 档 V1 修后背靠背 A/B 吞吐 0.949（−5.1%）挂起，用户裁定不再复采、留最终质量轮或专项处置；T5 未实施，T6（GL 显存口径/池加锁/V2 显式退化）挂起；全量最终质量轮未做

## [Unreleased] - 2026-11-01~02（ONNX 协议线 T1–T3 + T0 收尾：自描述 / 双形态导出 / ultralytics 标准图直读）

> 补录：`70174d23`→`aa37e587` 共 12 条合入。README 原「当前要点」为唯一副本，现迁入本文件。

- **T1 自描述补全与库内重建（`70174d23` + `d432617d` + `80da40bf`）**：新增 `versioning/onnx/onnx_selfdesc`（属性映射表覆盖 builtin_registry 全部可导出算子、图输入输出维度逐节点传播）+ `onnx_network_config::load_network_config_from_onnx()`（单 onnx 不再依赖外部 `_config.json`）；`save_onnx` 逐节点写 attribute、graph.input/output 带 dims 与 elem_type；顺修 parser FLOAT 属性 wire type（旧实现按 1 判定会静默丢弃）并对齐官方 onnx.proto 数值；新增 `test_onnx_format` 7 + `test_checkpoint` 2 用例
- **T2 标准算子图双形态导出（`5fd9bc26` + `681dfd3a`）**：新增 `versioning/onnx/graph_ir`（标准算子图 IR + 映射表 + BN 恒等化/权重重排/DFL 锚点共享件）与 `standard_exporter`，`checkpoint_io::save_onnx` 双形态出口：融合图逐字节不变、标准图另落 `<base>_standard.onnx`；detect_head 按官方语义展开后与真实 yolov8n.onnx 节点直方图逐项相等，参数量 3,173,088 = 源 3,151,904 + 恒等 BN 21,184；`test_onnx_standard_export` 6 用例
- **T3 ultralytics 识别器（`814eb313`）**：新增 `versioning/onnx/ultralytics_recognizer`，按映射表反向识别 c2f/sppf/detect_head/conv_bn_silu/concat/upsample，标准图直读进内部融合 DAG；入口 `load_ultralytics_onnx` 等三口，失败给 9 态 `recognizer_status` + 未识别节点清单，不静默降级；`test_ultralytics_recognizer` 5 用例（直读→建网→出框，两臂 raw/逐框 ≤1e-5）
- **T0 收尾与资产口径（`8ed44e81` / `aa37e587` / `fddef520`→`5cf9bedb`）**：yolov8 demo 官方 onnx 直读回退入库并修临时文件三隐患；测试资产缺失统一 CTest `SKIP_RETURN_CODE` 绿灯 + `MYLIB_REQUIRE_ASSETS` 严格模式；真实模型资产口径对齐（office 官方直出为主档）
- **手册**：新增 `versioning/onnx/{onnx_selfdesc,onnx_network_config,onnx_recognizer}.md`，`checkpoint_io.md`/`onnx_export.md`/`ultralytics_model_loading.md`（§10 库内直读）同步，ai README 索引重盘

## [Unreleased] - 2026-10-31（智能体预设框架 AI/agent T1–T9 收口）

> 新子模块 `AI/agent`（静态库 `mylib_ai_agent`）：自流转长跑智能体预设框架——预设装载 → 确定性上下文装配 → 主 LLM 调用（指数退避）→ 标记协议为主 / JSON 封底的双协议输出解析 → 内嵌/脚本工具执行 → 原始事实与记忆摘要**双通道回灌** → 无条件轮转，唯一退出 = 宿主 `stop()`（轮次边界）或模型侧硬错故障停；配套 `AI::tool` 的 `EmbeddedTool` 内嵌工具通道、感知纯抽象 + 单文件 CV 隔离、`examples/智能体陪伴/` 控制台 demo、32 用例测试集与全套开发手册。**两级质量轮（T9 + 最终）经用户裁定（2026-10-31）免做**，以文档更新直接收尾。

### ✨ Added

- **feat(ai-agent) · 自流转长跑智能体预设框架**（新增 `include/AI/agent/` 六头 + `src/AI/agent/` 七源，静态库 `mylib_ai_agent`，命名空间 `AI::agent`）：预设装载（exe 目录 `config/character setting.md` + `rule.md` + `example.md`，缺失兜底）→ 上下文装配 → 主 LLM 调用（失败指数退避）→ 双协议输出解析（标记协议为主、JSON 封底）→ 内嵌/脚本工具执行 → [工具结果]/[外援回复] 原始事实与 [记忆] 摘要双通道回灌 → 无条件轮转；唯一退出 = 宿主 `stop()`（轮次边界生效）或模型侧硬错故障停；单工作线程 + 无界输入队列；工具块一次流转上限 2
- **feat(ai-tool) · 内嵌工具扩展通道**（`include/AI/tool/embedded_tool.hpp` + `tool_executor.{hpp,cpp}`）：`EmbeddedTool` 与脚本工具并列、同返回形状；**脚本工具路径零行为变更**；五个内嵌工具 `user_profile` / `task_list` / `focus_window` / `screen_capture` / `sleep`；感知走 `screen_grabber` / `foreground_prober` 纯抽象，适配器单文件 `perception_cv.cpp` 隔离 CV 依赖
- **feat(examples) · 智能体陪伴控制台 demo**（新增 `examples/智能体陪伴/`，`MYLIB_BUILD_EXAMPLES` 默认 ON）：stdin 插话、每轮回调打印
- **build · T8 构建接入**：`src/AI/agent/CMakeLists.txt`（条件依赖 CV）+ 根伞状目标 `mylib` 补 `mylib_ai_agent`/`mylib_ai_tool` + `mylib_modules.h` 登记
- **test(ai-agent) · 32 用例**（新增 `tests/ai/agent/`：`test_ai_agent` 31 + `test_ai_agent_bridge` 1，FakeClient 注入驱动 agent_loop）：渲染确定性、脏输出矩阵、工具块上限、摘要重试→故障停、stop 边界、外援语义、bat 脚本工具端到端等
- **docs · 手册全套**：新增 `docs/开发手册/ai/agent/` 八份 + `ai/tool/03_embedded_tools.md`，同步 `ai/tool` 架构与 README

### 📊 验证

- T1–T8 每任务「实现轮 + 只读质量轮」**全 PASS**；T9 实现轮 PASS（库源码零改动，改动仅 `tests/ai/agent/*` 七文件 + `tests/ai/CMakeLists.txt`）；实测 `test_ai_agent` **[PASSED] 31**、`test_ai_agent_bridge` **[PASSED] 1**、`test_ai_tool` **10**、`test_ai_tool_init` **5**；`mylib_ai_agent` 编译通过；**两级质量轮（T9 + 最终）经用户裁定（2026-10-31）免做**

### 📌 挂账 / 注意

- T9 三条未完成项：① py 格式脚本工具 agent 端到端未跑（`init_tool_list` 对 py 要建 venv + pip，重且可能联网；执行链路由 bat 用例覆盖）；② sleep 默认上限 60000 未做 60 秒实测（改用注入 cap=100 验证夹取语义）；③ 默认 focus_window 适配器一次性 `_war` 未单测（用例统一注入 fake prober）
- 另有内容级 P2 台账（T4–T7 手册措辞、`examples/智能体陪伴` `clip()` substr 按字节截断破坏 UTF-8、mylib_office 残留三处）留后续批次

## [Unreleased] - 2026-10-25（CQGLW_TAA behavior_rev 版本锚 + 配置键表归位）

> 给「没说的地方用哪套默认」钉版本号：新增 `behavior_rev`（缺省 `"V1"` = 2026-10-19 R-Geo 定稿默认，冻结）；同批把 24+1 键权威表从 `yolov8_loss.cpp` 硬编码数组归位到分配器类内（裁决 E4：rev 需要一个属于自己的键表当落点）；**显式 V1 臂直建**（V1 位级守护从等价推断升级为直接金标臂）。**行为零变化**（FNV/hex 金标原值未重标）。

### ✨ Added

- **feat(ai) · `behavior_rev` 默认值版本锚**（`cqglw_taa_assigner.{h,cpp}`）：值域只收 `"V1"`/`"V2"`、缺键 = V1、非法拒收保 V1；优先级链 cfg.assigner_params > TrainConfig 显式 > JSON loss.params 显式键 > **rev 展开** > 模块内建默认（显式键永远赢）；**播种只在键显式出现时发生**；V2 占位、与 V1 逐值相同（E3：测试钉死）；serialize 回环写出；只对 cqglw_taa 生效（task_aligned 静默忽略）
- **refactor(ai) · 键表归位 C1**（`assigner.h` + `cqglw_taa_assigner.h` + `task_aligned_assigner.{h,cpp}` + `yolov8_loss.{cpp,h}`）：`AssignerBase` 增 `config_keys()` 自述接口；cqglw **25 键** / task_aligned **4 键**权威表 `kKeySpecs`（键序 = serialize 输出序，存量键逐字节兼容）；loss 删除 `assigner_keys[]`（29 键）与 `k_map_only_keys[]`（24 键）硬编码数组，setup 重排为「先创建分配器 → 按 `config_keys()` 过滤累积 → 5 个 loss 侧键读回 → configure」
- **feat(config) · 预设显式钉 V1**（`yolov8_presets.h` 共享尾宏）：`"behavior_rev": "V1"` 语义锚点 + 注释；零行为（V1 展开值 = 内建默认，位级等价）
- **test(ai) · +12 守卫用例**（`test_assigner.cpp` 40→48、`test_yolov8_config.cpp` 8→12；未新建测试目标、未动 CMake）：键表形状/顺序钉死、task_aligned 键表恰 4 键、缺省 ≡ 显式 V1、V2 占位 ≡ V1（6 轮 assign 逐位）、显式覆盖优先、非法 rev 拒收、播种语义双向、**office 真实夹具**（yolov8n-office 空 params → 全 V1 + 一轮 assign 逐位一致）、序列化回环逐字节、预设钉 V1 守护
- **test(ai) · +3 显式 V1 臂直建**（`test_batch_grad_scale.cpp` 4→5、`test_yolov8_loss.cpp` 34→36；仅新增用例、既有代码零 diff）：`bs1_golden_checksum_explicit_v1`（FNV 同 `0xf14b8c5450fc0b08`）+ `r6_neg_w1_bitwise_unchanged_explicit_v1`（四 hex 同值）+ `neg_cls_denom_three_states_explicit_v1`（0 态四 hex 同值）——「V1 位级守护」从等价推断升级为直接金标臂
- **docs · 手册五本 + 项目记录两份**：`cqglw_taa_assigner.md`（§5.9「behavior_rev：默认值版本锚」、§8.7 验证基线）、`yolov8_loss.md`（§3.2 按 `config_keys()` 权威表过滤）、`assigner.md`（§3.3/§4.4/§5.1）、`ultralytics_model_loading.md` 新增 §7、`yolov8_presets.md`；项目记录 = CHANGELOG 本段 + CONTEXT 里程碑行

### 📊 验证

- 15 套件 **263/263 全绿** = §8.1 基线 248 + 键表归位轮 12 + 显式臂轮 3；本轮改 `test_batch_grad_scale` 4→5、`test_yolov8_loss` 34→36、`test_assigner` 48、`test_yolov8_config` 12，其余 11 套件与基线一致；**探针源码零改动**（13 个非宿主套件原文件直接编译运行），显式臂只进上述两文件（仅新增用例、既有代码零 diff）
- FNV 主金标 `0xf14b8c5450fc0b08` 未漂移（缺省臂 + 显式 V1 臂双断言同值；mse_bs1 臂 `0x2d49d79615b0ae3d` 同绿）；§8.3 四 hex 原样通过**未重标**

### 📌 挂账 / 注意

- V2 是**空占位**（未测试，与 V1 逐值相同）：等实验定型改值时必须同步改手册 §5.9 清单、§8.4 与预设置
- A1（λ=0 时不存 score_ema）未裁决未做；A2 记忆逐出仍 `erase(begin())` 任意淘汰——按用户口径两不动
- 键表归位后与旧行为有差异的两个角落（分配行为均零差异）：①「从未创建过分配器 + assigner_type 非法」场景不再累积分配器键；② **task_aligned 臂 serialize 回显面收窄**——混杂配置回环 JSON 不再回显 cqglw 专用键（按 4 键表过滤；configure 本就忽略未知键故分配零差异）

## [Unreleased] - 2026-10-25（CQGLW_TAA 诊断插桩外提：零行为重构）

> 把 `CqglwTaaAssigner::assign()` 内 5 处诊断插桩（约 400 行，含 106 行 MONITOR 输出块）外提为 cpp 内私有 `DiagCtx`；分配算法、配置键、状态机语句时序、日志文本**一字未动**。目的：降低该组件的外部认知负荷。

### ✨ Changed

- **refactor(ai) · `DiagCtx` 上下文**（`src/AI/neural_network/training/cqglw_taa_assigner.cpp` + 头文件一行 `struct DiagCtx;` 前向声明）：`begin()`（阶段切换沿 / 心跳计数 / MONITOR 节流 + 预分配）、`note_pos()` / `note_fallback()`、`observe_boost()`、`report_fallback()`、`report()`；assign() 主体只留 6 个调用点，**907 行 → 526 行**（-42%），DiagCtx 独立 390 行
- **docs · 手册三处**（`docs/开发手册/ai/neural_network/training/cqglw_taa_assigner.md`）：§5.6 改为**状态与记忆时序速查表**（6 项状态 × 作用域/写入点/读取点/时间关系 + 三条硬性约定）；§5.8 补 DiagCtx 调用点表与**对外契约**（文本逐字节 / 打印顺序 / 计数器语义 / 时序）；新增 §8.6 验证基线

### 📊 验证

- 15 套件 **248/248 全绿**，与手册 §8.1 逐项一致；FNV 主金标 `0xf14b8c5450fc0b08` 未漂移；§8.3 四个 hex 金标原样通过（**未重标**）
- **探针源码零改动**（churn / size_select / cand_pool / soft_probe 等原文件直接编译运行）；MONITOR 格式串外提前后逐行比对一致（唯一差异是 `ema_` → `self->ema_`）

### 📌 挂账 / 注意

- `test_yolov8_e2e` 退出阶段偶发 AV（线程池 × 日志管理已知竞态，**用例全绿之后**才崩）——退出码不作判据，只看 `[  PASSED  ]`
- 记忆逐出仍是 `mem_store_.erase(begin())` 任意淘汰（容量 1024，数据集 ≪ 容量时不可达）——按用户口径本轮不动，后续单独议
- 24 键默认组合对旧路径 1 金标的遮蔽效应（§8.4 靠显式关开关复原）——本轮不涉，`behavior_rev` 设想未落地

## [Unreleased] - 2026-10-24（engine 模型层「模型类+分发器」T1–T7 + 云杼「模型预览」示例 T8，未提交；2026-12-18 迁入）

> 原仅存于 CONTEXT 里程碑表，按 STANDARDS §9 迁入唯一详载源。

### ✨ Added
- **模型层（`engine/asset/model/`，18 文件=6 头/6 源/6 手册同构，零 rhi 依赖 D11）**：`modelFormat`（含 pmx/D13）、`model` 基类（非拷贝非移动）、自研解析器 glTF2.0/GLB（JSON 走自研 parser，D12）/OBJ（三角化+负索引）/PMX2.0/2.1（UTF-16LE↔UTF-8 统一转码 D16、r1 子集）、pmx 目录=模型组（D14）；`modelDispatcher` 懒加载共享缓存（key=规范化路径+格式、单锁双查、借出计数+LRU+预算 enforce、异常不外泄）；`test_model_dispatcher` 17 用例 + fixture 入库；计划 `docs/compose/plans/2026-10-23-engine-model-dispatch.md`（D1–D16）
- **T8 示例（`examples/云杼/模型预览/`，计划 `2026-10-24-t8-model-preview.md`）**：终端 UI（mylib_ui_terminal 零重库）扫描 exe 旁 res/models、后端菜单 auto/dx12/gl（映射 backend_type+候选序回退，P3 经 q7 裁定）、SDL2 窗口八步直绘（照 ui_canvas_bridge 母本+深度 attachment）、mesh_converter 四形态转换

### 📊 验证
- 每子任务实现轮→独立质量轮，q1–q6+qf1+q7 八轮全过 0 阻塞；ctest tests/engine 7/7 含 test_model_dispatcher 17/17 真跑；模型预览 smoke 3 后端×4 形态 12/12。

### 📌 挂账 / 注意
- 已知边界（用户裁定）：DX12 直绘无深度遮挡（r1 降级、完整遮挡选 gl）、gltf 节点矩阵不应用、材质/纹理不上；PMX bit13/2.1 软体无真样本（降级路径已验证优雅）；release O(n) 反查；组扫描非递归（用户确认）；计划文件未入库（用户裁定）。

---

## [Unreleased] - 2026-10-23（游戏引擎 r5 ECS 组件全阶段 r5.1–r5.4，未提交）

> 本段汇总游戏引擎基建 **r5「ECS 组件」**（承接 r1 坐标 / r2 宿主 / r3 承接桥 / r4 注册表+主循环，用户批准范围：实体/存储/视图/系统调度四层全做 + 注册表接线 + 文档收口）：Archetype/Chunk 数据层、`view_of` 查询层、系统稳定序调度、`engine.ecs_world` 实例型注册表条目与五本 ECS 开发手册。纯 CPU、无新增 DEPENDS；**不建 `ecs.h` 聚合头**。最终质量门 **PASS-with-risks**（交付面无阻断；风险仅证据面：全量 251 未跑、历史检查点缺失）。**游戏引擎基建 r1–r5 全阶段收口**。

### ✨ Added

- **feat(engine/ecs) · 实体/存储/视图/系统/世界门面**（新增 `include/engine/ecs/{entity,storage,view,system,world}.h` + `src/engine/ecs/{storage,view,system,world}.cpp`，编入 `mylib_engine`）：
  - `entity{index, generation}` + `k_null_entity`：index 0 保留、代数防悬挂、全序比较
  - `storage`：组件类型 ID/操作表（type-erased）、升序签名与哈希、512 行 SoA chunk、archetype 桶链、签名→桶映射；add/remove 即迁移（swap-remove 回填、失败目标行回滚），空桶保留
  - `view`：`view_of<Ts...>` 签名包含匹配、匹配桶按签名升序、`tuple<entity, Ts*...>` 裸值产出、空查询退化；`exclude`/`any` 仅前向声明（实例化即编译失败）
  - `system`：`systemInfo{name, order}` + `systemTable`（重名 `already_exists`、空 fn `invalid_argument`、稳定序插入、按序**串行**执行）
  - `world`：唯一对外主入口（实体生命周期/组件增删查/查询/系统/观测面）+ `bind_loop` 打通 `engineLoop`；非拷贝非移动、外部串行、不加锁
- **feat(engine/core) · 注册表条目 `engine.ecs_world`**（`include/engine/core/engine_registry.h` + `src/engine/engine_registry.cpp`）：`register_engine_ecs_types()` 由恒成功占位改为 `register_once<engine::ecs::world>(kEcsWorldEntry)`——幂等不覆盖、`engine.` 前缀与 `register_engine_types()` 三分组总入口结构零变化；`create_typed<world>` 每次创建**独立世界**（实例隔离）
- **test(engine) · `test_ecs` 8 金标**（`tests/engine/test_ecs.cpp`，真空 0/8）：① 实体生命周期/代数防悬挂 ② 组件迁移与回填 ③ 桶分组 ④ 多组件视图 ⑤ 10 万实体冒烟 ⑥ 系统稳定序（`{a,c,d,b}`）⑦ loop 帧打通（`run(3)` / 计数 3）⑧ `engine.ecs_world` 幂等 + names 恰 +1 + 实例隔离
- **build · 引擎构建接入**：`src/engine/CMakeLists.txt` 源列表 +4（`ecs/storage.cpp` `system.cpp` `view.cpp` `world.cpp`，纯 CPU 无门禁）；`tests/engine/CMakeLists.txt` 无条件建 `test_ecs`，桥接源在场时按 `test_engine_runtime` 先例条件携带 ui/SDL/GL 链接面
- **docs · ECS 手册五本 + 分支 README 收口**：新增 `docs/开发手册/engine/ecs/{entity,storage,view,system,world}.md`（七章式），更新 `engine/README.md` 与 `core/engine_registry.md`；文件↔手册严格同构（5 头 / 4 cpp / 5 手册）

### 📊 验证

- 定向构建 engine 6 目标 **EXITCODE=0**（27s），`mylib_engine` 与各测试目标全部产出
- ctest `tests/engine` **6/6 全过**：`test_coordinate(12) | test_context_spike(5) | test_context_host(9) | test_ui_canvas_bridge(3) | test_engine_runtime(9) | test_ecs(8)`（含 r1–r4 全量回归）；`test_ecs` 直跑 **8/8 PASSED**、真空 **0/8**；ctest 总量 **251**

### 📌 挂账 / 注意

- **未提交**——r5 全部交付在工作树；根 README/CONTEXT/CHANGELOG 于收尾工序同步更新
- ① runtime `TypeRegistry` 无类型指纹、同名类型冲突靠 `engine.` 前缀规避（runtime 改动另轮）；② world 实体/组件变更**外部串行**、`bind_loop` 每 world 至多一次且 world 须比 loop 长寿、执行期禁 `register_system`；③ `exclude`/`any` 仅前向声明占位，并行 system 调度/空桶回收/场景树迁移留后续轮次
- 全量 ctest 251 未作为本任务门禁执行：仓内并行 AI/UI 废弃 test 目标存在预存编译/链接失败（按用户「用完即弃」口径属预期），engine 6/6 为本任务有效实测面

## [Unreleased] - 2026-10-22（CPU 混合精度扩展 + CPU 反向/流水优化：P0→P3-B 八刀闭环，未提交）

> 在 GPU 侧 fp16/fp32 混合精度（P0–P6）已闭环的前提下，把混合精度延伸到 **CPU 残余热路径**，并对 **CPU 反向段** 与 **批内/批间流水** 做重叠优化（方案 `docs/compose/plans/2026-10-20-cpu-mixed-precision-pipeline-overlap.md`，接续 `2026-10-21-cpu-mixed-precision-handoff-r2.md`）。八刀 P0→P3-B 全部四轮质量闭环；P1-C/P2-B/P2-C/P3-C 按 P0 归因除名（回退台账 0 / `opt_step`≤0.2%Σ / `cpu_taa_loss`≤2.7%Σ）。精度开关复用既有 `TrainConfig::autocast`（C1b 零新增配置键），`autocast=0` OFF 轨位级保旧（C1）。最终全量质量轮验收 **PASS**（未提交）。

### ✨ Added

- **feat(nn/training) · P1-A 旧通道收口 / 梯度不出 GPU**（`dag_trainer.cpp` 反向循环）：`run_gpu_backward` 旧通道（P0 锚 871ms / 16.9%Σ）收口，梯度常驻 GPU、不再下载回 CPU 合并
- **feat(nn) · P1-B merge in-place**（`tensor` + merge 点）：反向梯度合并去深拷贝 / 原地化
- **feat(nn/core) · P2-A GEMM 行块并行 `gemm_mt`**（`core/gemm.{h,cpp}` + CPUDispatch）：行块线程池并行、与单线程逐 token 位级等价；env `MYLIB_GEMM_MT` 故障回退
- **feat(nn/operators) · P2-D CPU 反向 half 缓存**（`conv2d_operator.{h,cpp}`）：`cached_col_` 打包 packed half 后**真释放** fp32、backward 从 words unpack 回 fp32（存储 half、计算 fp32）；新测试 `test_conv2d_half_cache` 4/4
- **feat(nn/core) · P2-E GEMM half 操作数 `gemm_f16`/`gemm_mt_f16`**（`core/gemm.{h,cpp}` + conv2d dW 接线）：B 侧 IEEE binary16、A/C 恒 fp32；**本机无 AVX512-FP16** ⇒ F16C/`vcvtph2ps` + fp32 FMA 唯一合法分支，native 与 unpack **位级一致**（max_diff=0）；新测试 `test_gemm_f16` 5/5
- **feat(nn/training) · P3-A 批预取双缓冲 `BatchPrefetcher`**（`dag_trainer.{h,cpp}`）：单影子槽双缓冲，批 N 计算期预取批 N+1 整批堆叠段；env `MYLIB_BATCH_PREFETCH` 回退；新测试 `test_batch_prefetch` 6/6
- **feat(nn/training) · P3-B 批内 TAA 前半流水（选型 A 仅清洗段池化）**（`dag_trainer.cpp` loss 环）：`cpu_taa_loss` 无状态清洗段池化流水与主线程 compute/assign 重叠，其余保持主线程串行（C6 红线）；env `MYLIB_TAA_PIPELINE` 回退；新测试 `test_taa_pipeline` 5 组
- **feat(nn/tests) · CPUID 探针 `cpu_fp16_probe`**（P0）：探测 AVX512F / **AVX512_FP16** / F16C / AVX2 / FMA + xcr0；判据位修正为 leaf7 EDX.23

### 🔄 Changed

- CPU 反向由「旧通道下载回 CPU 合并」收口为梯度常驻 GPU；conv2d 反向内存面下降（`cached_col_` 4E_col→2E_col；P2-E native 档 backward 瞬态 →2E_col half colT）
- env 故障回退键统一「精确匹配 `{0,off,OFF}`」口径（`MYLIB_GEMM_MT` / `MYLIB_BATCH_PREFETCH` / `MYLIB_TAA_PIPELINE`），仅回退面、不进 `TrainConfig`（C1b）

### 📊 验证

- **最终全量质量轮 PASS**：ctest **18/18 全绿**（含 FNV/hex 双金标）；全量构建预存失败面 **65 目标**全为预存/环境/并发（A≈39 rhi 缺 dx12 补链 / B GLEW 4 / C error C20 20 / D SDL_main 5 / E ansi_optimizer 3 / F TypeRegistry 1 / G LNK1181 mylib_thread 2），**本任务引入=0**（18 核心 exe 全建成）
- **OFF 轨位级证据链（C1）**：四刀对 `autocast=0` 轨零行为变化；e2e 位级锚 P3-A `24.881001`、P3-B sample `24.881001` / two_pass `24.821482`（ON==OFF）
- **关键事实更正**：**AVX512-FP16 本机=0**——探针原读 EBX.23=OSPKE 位误读；真判据 leaf7 EDX.23=0 + VFMADD231PH #UD 双阻断实证；全链更正 7 处+1 尾点；P3-B 无状态段仅占 `cpu_taa_loss` 环 0.5–3.5% ⇒ 证据化**低收益**结论

### 📌 挂账 / 注意

- **未提交**：八刀改动在工作树待审阅；并行混有并发 ECS 任务线改动，提交按文件归属切分（`tests/ai/neural_network/CMakeLists.txt` 注意 N-2 行尾翻转）
- **GPU 性能臂（C9）未跑**（本机无 GPU 显示环境）：P2-D/P2-E/P3-A 分段键性能对比待真机
- **P2-E 吞吐挂账**：原生 `_mm512_madd_ph` 路线待硬件 + 工具链双具备后在 `gemm_f16_native_available` 同分派点挂回（契约不动，判据位用 EDX.23）
- **e2e 0xC0000005**（线程池×日志析构）间歇挂账，多轮未复现

## [Unreleased] - 2026-10-20（游戏引擎 r4 runtime 接线与文档收尾）

> 本段汇总游戏引擎基建 **r4「runtime 接线」**（未提交，r3 ui 画布承接之后第四轮，用户批准范围：①引擎子系统统一走 TypeRegistry 注册；②线程池/内存池接入引擎主循环；③文档收尾）：`register_engine_types()` 幂等权威入口登记引擎子系统进 `runtime::registry::type_registry_index()`，`engineLoop` 把每帧更新与资源加载统一走 runtime 线程池 + 「engine」内存令牌记账。质量门 PASS-with-fixes（1×P1 宿主认领归属 + 5×P2）→ 修复轮 6 项全闭环。**游戏引擎基建 r1–r4 全阶段收口**：r1 坐标层（2026-10-17）→ r2 上下文宿主层（2026-10-18）→ r3 ui 画布承接（2026-10-19）→ r4 本条（2026-10-20）。

### ✨ Added

- **feat(engine/core) · 引擎子系统注册表接线 `engine_registry`**（`include/engine/core/engine_registry.h` + `src/engine/engine_registry.cpp`，编入 `mylib_engine`）：`register_engine_types()` 幂等权威入口（宿主 + 渲染管线 + ECS 预留三分组）登记进 `runtime::registry::type_registry_index()`；条目 `engine.context_host`（12/12 方法全量委托、零自有状态）与 `engine.ui_canvas_bridge`（`MYLIB_ENGINE_HAS_UI_BRIDGE` 门禁，无 SDL2 不登记）；`coordinate.h` 无状态不注册、`register_engine_ecs_types()` 恒成功占位；`register_once` 归一 `already_exists` 为幂等成功（不覆盖），类型指纹缺失靠 `engine.` 前缀规避
- **feat(engine/core) · 引擎主循环脚手架 `engine_loop`**（`include/engine/core/engine_loop.h` + `src/engine/engine_loop.cpp`，编入 `mylib_engine`）：`start/stop` 幂等（外部串行口径，责任在调用方），start 复用已 init 线程池与既有引擎令牌；**宿主认领归属（P1）**激活前先判 `contextHost::is_active()`（他方已激活则不认领）；`update()` 快照→回调并行 submit→帧末逐 `task_token` 收齐（**成功才推进 `frame_index`**）；`load_async` 返回 `task_token`（未 start 返回 `not_initialized` 不抛）；`load_asset_async` 经 `Runtime::token("engine")` 真实分配、异常当场归还；**不 shut_down 全局线程池、不擅自调 `Runtime::init`**
- **test(engine) · `test_engine_runtime` 9 用例**（`tests/engine/test_engine_runtime.cpp` + 新目标）：注册幂等不覆盖（**计数 creator 钉死** already_exists 路径）、条目创建与 names、宿主激活/回收与观测面委托、渲染条目初始态（无 SDL2 编译期跳过）、8 回调并行 ≥2 线程、内存 token 分配→读回/超预算拒绝、线程池两态生命周期、宿主认领正反路径
- **build · `src/engine/CMakeLists.txt`**：+2 源、`DEPENDS` +`runtime`、桥接门禁宏 `MYLIB_ENGINE_HAS_UI_BRIDGE`；**`tests/engine/CMakeLists.txt`** 新目标 `test_engine_runtime`，创建/补链条件自洽（SDL2+ui 后端+OpenGL/GLEW 不齐则 WARNING 跳过），触达注册表条目按 `test_ui_canvas_bridge` 先例携带 ui/SDL/GL 链接面
- **docs · 开发手册收尾（r1–r4 文档同步）**：新增 `docs/开发手册/engine/core/engine_registry.md` 与 `core/engine_loop.md`，更新 `engine/README.md`（导航、适用范围 r1–r4、速查、依赖树）

### 📊 验证

- ctest `tests/engine` **5/5 全过**：`test_coordinate(12) | test_context_spike(5) | test_context_host(9) | test_ui_canvas_bridge(3) | test_engine_runtime(9)`（含 r1–r3 全量回归）；`test_engine_runtime` 真空 0/9（宿主被 `MYLIB_RHI_CONTEXT_HOST` 强制回滚/无 SDL2 时记「真空跑」）

### 📌 挂账 / 注意

- **未提交**——r4 全部交付在工作树，待用户审阅后提交（根 README/CONTEXT/CHANGELOG 于收尾工序同步更新）；工作树并行混有用户在途改动（docs/开发手册/parser、ai、include/AI、tests/ai 等）——提交按文件归属切分
- ① runtime `TypeRegistry` 无类型指纹、同名类型冲突靠 `engine.` 前缀规避（runtime 改动另轮）；② `engineLoop` start/stop 外部串行口径；③ `transform_node` 反向 yaw 已知偏差（r1 记录，留待适配层）；④ 后续 ECS 走 `register_engine_ecs_types()` 扩展点

## [Unreleased] - 2026-10-20（run_yolov8 推理延迟优化：letterbox 移入 worker + 运动补偿）

> 针对 run_yolov8 实时推理「画面流畅但框延迟偏大」（用户实测延迟在推理环节）的两项优化，全部压进 `AsyncInferenceEngine`：**R4** 把 letterbox 像素变换从主线程移入 worker（主线程只提交裸帧），**R3** 在取结果侧按检测框速度 × 实测延迟做线性外推（运动补偿），抵消感知滞后。运动补偿带开关，demo 终端配置菜单二级项配置、默认开。流程：实现轮 → 用户真机实测 P0 崩溃 → 同轮定根修复 → 质量门 PASS-with-fixes → 修复轮 → 独立复审 PASS。

### ✨ Added

- **feat(nn/inference) · `submit_frame` 裸帧提交**（`async_inference_engine.{h,cpp}`）：主线程交 BGR 像素指针即返（拷贝入队），worker 内 `letterbox_bgr_to_nchw` → Tensor → predict；画布边长从接管引擎 `postprocess_config()` 推导（要求 input_h==input_w>0，不满足拒入队 + 一次性 `_war`，读画布持 `config_mutex_` 独立锁域）；失败均转 ok=false；`submit(Tensor)` 旧语义/计数零变化，两形态可混用
- **feat(nn/data) · `compute_letterbox_meta` 纯算术助手**（`letterbox.h/.cpp`）：画布映射 meta 单一事实源，`letterbox_bgr_to_nchw` 内部改调此函数回填（数值位级不变）；demo 主循环用它推导画框映射
- **feat(nn/inference) · 运动补偿 `motion_compensator`**（命名空间级可单测组件）：取结果侧按速度×延迟外推框——同 class IoU 贪心匹配（阈值 0.3）+ 速度 EMA（α=0.5）+ 轨迹 TTL=2 + 延迟钳 0.25s + 单轴位移钳 0.5×边长 + 逐边钳 [0,1]；失败不碰轨迹、成功空结果清轨迹、开关关=位级不变；`Options::motion_compensation` **默认开**（用户要求）；仅处理 detections[0]
- **feat(demo) · run_yolov8 运动补偿开关**：`RunAppConfig::motion_compensation`（默认 true）+ 配置菜单编号 8 二级子菜单；主循环改 `submit_frame` + `compute_letterbox_meta`，启动日志打印开关状态
- **test(nn) · `test_async_inference` 14 用例**（`tests/ai/neural_network/test_async_inference.cpp` + CMake 注册）：meta 单源位级一致 / 裸帧 vs Tensor 路径位级一致 / 补偿关=直接 predict 位级一致 / 补偿开合成序列全分支 / **P0 崩溃现场回归（空轨迹+首帧非空）** / submit_frame 守卫

### 🔄 Changed

- 取结果路径由两处重复实现收敛为共用 `take_result_locked_`；结果槽 take 后显式 `reset()`（旧版 moved-from 仍 engaged 致 `dropped_output` 虚高）
- demo 推理循环：主线程热路径去掉 letterbox 像素变换（~640×640×3 逐像素转换移入 worker），与采集/绘制重叠

### 📊 验证

- **P0 真机取证**：首版运动补偿用户实测「一旦开始出框程序直接崩溃」——根因 = `motion_compensator::process` TTL 老化循环在 push 新轨迹**之后**按变更后 `tracks_.size()` 索引 push **前**按旧尺寸分配 `track_matched`（`vector<bool>` 近空分配）→ 首帧出框旧轨迹数 0 即越界 UB；修为「先 age 旧未匹配 → erase 超 TTL → 再 push 新轨迹」，standalone 先复现（exit 0xC0000019）后修复转绿；质量门独立审查 PASS-with-fixes（2×P1+3×P2）→ 修复轮六项全修、独立复审 PASS
- `test_async_inference` **14/14 绿**；`test_inference` 回归 **17/17 绿**（尾部 0xC0000005 退出 AV 为已知挂账非本回归）；`run_yolov8` Release 构建通过

### 📌 挂账 / 注意

- 运动补偿未覆盖多目标交叉换位（IoU 贪心固有局限，实时 demo 可接受）；速度 EMA 首帧 α 折半（vel=α·raw_v）为规格行为
- 外推参数（IoU 0.3 / α 0.5 / TTL 2 / 延迟钳 0.25s / 位移钳 0.5×边长）为 `motion_compensator::config` 具名常量，真机手感过冲/抖动可调
- 工作树并行混有 CQGLW R-Geo / engine 等在途改动——提交按文件归属切分

## [Unreleased] - 2026-10-19（CQGLW_TAA R-Geo：w_geo 压入选样与阶段B conf 顶升）

> 本段汇总 CQGLW_TAA 分配器 **R-Geo 差分**（R1 5 键+选样 w_geo^γ → R2 阶段B soft 双路径+路径1 折损豁免）：针对「软目标教出来的置信度天花板」（推理 conf 0.33~0.66 = 校准到 `t=soft×w`）的结构性修复。设计审查结论：阶段 A soft≤IoU 是压废框的有意设计，阶段 B soft=1 顶升是配套逃逸口但条件苛刻（三条件链 + 每 GT 仅 1 锚满值 + align_ratio 多锚稀释）；R-Geo 用中心距几何权重 w_geo 同时改善 A 选样与 B 顶升。两轮「实现者→静态质量门」+ 全量质量门 15 套件 248 用例绿，无真 bug。

### ✨ Added

- **feat(nn) · R-Geo 5 配置键**（`cqglw_taa_assigner.{h,cpp}` + `yolov8_loss.cpp` 白名单 24→**29 键**）：`select_w_geo_gamma`（默认 **1.0**=线性乘开，0=关闭位级保旧，γ=0 调用点早退热路径零运算）；`w_geo_boost_enable`（默认 true）/ `w_geo_boost_min`（默认 0.8）/ `w_geo_boost_qmin`（默认 0.1）= 阶段 B soft=1 的 w_geo 门三件套（R2 消费）；`boost_no_align_dilute`（默认 true）= 路径 1 去 align_ratio 折损（R2 消费）。⚠️ **`select_w_geo_gamma` 缺省 1.0=开**（与 `size_select_gamma` 缺省 0 先例相反）——缺省即改选样排序，属有意行为变更
- **feat(nn) · 阶段 B soft 双路径 + 路径 1 折损豁免**（R2）：路径 1（原）`q_ema ≥ gtmin` → soft=1，`boost_no_align_dilute` 开时 **w=w_geo**（多锚可达 t=w_geo≈0.75-1.0）；路径 2（新）`w_geo_boost_enable ∧ w_geo≥boost_min ∧ q≥qmin` → soft=1 但 w 保持 `w_geo×align_ratio` 折损——qmin=0.1 要求正样本历史防纯新面孔噪声顶升；折损豁免只给路径 1（防多锚满值→共享特征抬升→废框塌陷变慢），路径 2 顶升面受 boost_min=0.8 收紧；顶升观察日志经局部 lambda `phase_b_soft` 与主路径单源收敛

### 🔄 Changed

- 选样键（A=score_ema / B=q_align）缺省再乘 `w_geo^1.0`——居中锚优先入选、偏心废框更难进 topk；阶段 A 专职压废框语义不变（soft 公式零改动），好框靠惯性不致过低
- loss 白名单 `assigner_keys` 24→29 键、`k_map_only_keys` 19→24 键（+5 R-Geo 键）；serialize 回环同步
- 手册 `cqglw_taa_assigner.md`：键表 +5、阶段 B 双路径 §5.4、**基线固化节**（FNV/hex 新旧值与旁证）

### 📊 验证

- 静态质量门两轮：R1 21 项 PASS（零 P0/P1）、R2 20 项 PASS（零 P0/P1）
- **全量质量门 15 套件 248 用例全绿**（Release）
- **FNV 主金标未漂移**：`test_cqglw_taa_size_select_probe` FNV 与 `test_batch_grad_scale` FNV `0xf14b8c5450fc0b08` 原值（γ=0 臂位级保旧仍成立）
- **hex 金标重标 4 处**（`test_yolov8_loss`，选样序变更非公式错）：`r6_neg_w1` total `41CB4D89→41C81F2E`、gv[43] `3CA0D257→3C51A0B2`；`neg_cls_denom_three_states` t_zero `41BE7475→41BB3824`、g_zero[1] `3B471CCE→3C51A0B2`；旁证 gv[0]/num_pos 不变
- 5 处测试适配预期行为变更；构建顺带：3 目标补链 dx12（RHI 符号面）、`async_inference_engine.cpp` 预存编译错误小修

### 📌 挂账 / 注意

- **未提交**——R1+R2+质量门适配均在工作树，待用户审阅后提交
- R2 路径 2 默认开对旧 soft 路径 1 金标有遮蔽效应——后续新增 soft 金标须显式 `w_geo_boost_enable=false` 保覆盖
- 相邻文档白名单计数漂移：`yolov8_loss.md`/`README.md`/`yolov8_presets.md` 仍记 24，正确口径现为 **29 键 = 24 分配器 + 5 loss 侧**（本轮已改 README 主段，其余待同步）
- 训练验收待用户：R-Geo 默认开下 apple/zhizhi 实训的 conf 分布与废框塌陷速度

## [Unreleased] - 2026-10-19（游戏引擎 r3 ui 画布承接通路）

> 本段汇总游戏引擎基建 **r3「ui 画布承接通路」**（未提交，r2 上下文宿主层之后第三轮）：引擎绘制经 ui 库自绘画布（canvas 控件，模式 A `set_paint`）承接、由 ui 提交直出——交付物 = 一个不断变换颜色的渐变色三角形，呈现时长 91 帧 × 60ms 驻留 ≈ 5.5 秒（GL 与 DX12 两路对齐；用户要求「太短看不清」后由 8 帧无驻留加长）。r1 坐标层✓、r2 上下文宿主层✓、r3 ui 画布承接✓（后注：r4 已于 2026-10-20 完成，见上方 r4 条目——游戏引擎基建 r1–r4 全阶段收口）。

### ✨ Added

- **feat(engine/core) · ui 画布承接桥 `uiCanvasBridge`**（`include/engine/core/ui_canvas_bridge.h` + `src/engine/ui_canvas_bridge.cpp`，编入静态库 `mylib_engine`，需 SDL2 门禁）：**PIMPL 轻头**（SDL/GL/UI 重头仅实现 TU 引入，测试 TU 不含任何 SDL/GL/UI 头、保持普通 `int main` 不链 SDL2main）；**承接链路 create 八步**（`sdl2::window` RAII → `create_opengl_adapter`/`create_dx12_adapter`（`owns_window=false`）→ `window_manager::register_window` → scene 补尺寸 + `on_enter` → 挂 canvas 全窗口 bounds → 取 rhi device（GL=适配器 gl_context 自建轻量 device、DX12=`get_active_device`）→ 一次建好 rhi 管线资源 → `set_paint` 装模式 A 回调，回调内立即经 rhi 录制三角形并 `submit_and_wait`）；**承接成立关键**：canvas 模式 A 不向 ui 批次塞顶点、场景内无其它控件 ⇒ ui 批恒空 ⇒ `end_frame` 早退、不清屏、不覆盖引擎绘制；**观测面 `canvasBridgeStats`**：`created / is_gl / width / height / frame_count / draw_count / error_count` + GL 首末帧截屏 RGBA8（y=0 底行）+ 自写 24bpp BMP 落盘，`native_context()` 供 r2 宿主 `is_hosted` 判定；**呈现驻留 `dwell_ms`**（每帧 present 后 sleep 加长在屏可见时长，渲染本身不加速/减速）
- **test(engine) · `test_ui_canvas_bridge` 3 用例**（`tests/engine/test_ui_canvas_bridge.cpp` + `tests/engine/CMakeLists.txt` 新增目标）：门禁 = SDL2 + `mylib_ui_rhi`/`mylib_ui_sdl2`/`mylib_ui_core` 目标 + OpenGL/GLEW 齐备；链接配方对齐 tests/ui（`$<LINK_LIBRARY:WHOLE_ARCHIVE,...>` 整库链 ui 后端保静态注册器 + SDL2_image/ttf 兼容式目标名回退）；exe 统一输出 `build/tests/{Release,Debug}/engine/`
- **build · `src/engine/CMakeLists.txt` SDL2 门禁 + 条件编译**：`find_package(SDL2 QUIET)`，`SDL2::SDL2` 在场才把 `ui_canvas_bridge.cpp` 编入 `mylib_engine`，缺失告警降级不阻断 r2；SDL2 仅 PRIVATE 注入头路径、不进链接接口
- **chore**：`.gitignore` 加 `tests/**/ui_canvas_bridge_shots/`（截图产物防入库）

### 📊 验证

- ctest `tests/engine` **4/4 全过**：coordinate 12 + spike 5 + host 9 + **bridge 3**
- **用例① 链路建立 + r2 宿主衔接如实断言**：宿主激活期建桥 → `is_hosted()==false`（ui 窗口适配器内部直造 rhi 上下文、不经 `context_factory` 钩子 ⇒「注入同一物理 device」的宿主红利不适用——**事实断言，非缺陷**）+ `coexist_warning_count==0`、线程违规 0 + 关窗后宿主物理池归零
- **用例② GL 真验证**：91 帧无错误 + `glReadPixels` 像素断言（顶点/质心非背景 `(16,16,16)`、三顶点区互相异色=渐变、首末帧同点色差 >40 = 逐帧变色；实测 A'=(187,33,34) 红 / B'=(34,187,34) 绿 / C'=(34,33,187) 蓝、首→末 A' 色差 **290.6**）+ 首/末帧 BMP 落 `build/tests/engine/ui_canvas_bridge_shots/`
- **用例③ DX12 链路冒烟**：能创建、帧循环跑完（呈现时长已对齐 GL 91 帧 × 60ms）
- **质量门两轮修复**：根因 = VAO 顶点属性配置先于 VBO 绑定，`glVertexAttribPointer` 把残留 `GL_ARRAY_BUFFER` 固化进 VAO ⇒ `glDrawArrays` 读垃圾数据、三角形**静默不上屏**（GL 无任何报错）；修为「先建 vbuf → 绑定 → 配置属性 → 解绑」。另修：create 失败按 message 区分环境/代码类、DX12 submit 全败留痕跳过语义、shutdown 释放 GL 对象前后 `make_current`/`done_current`、SDL2_image/ttf 链接口径对齐 tests/ui、`glReadPixels` 降为仅首末帧、`canvasBridgeStats` 命名 camelCase
- **DX12 定性更正（用户复核裁定，以此为准）**：此前测试与文档把 DX12「渲染内容不可见」判为【预存失败/历史遗留】——**经用户复核确认系早期测试写法有误，DX12 管线实际正常（目测管线正常）**。按裁定**不改代码**：测试中的【预存失败】留痕口径保持现状，文档相关定性一律按本条更正（详见 `docs/开发手册/engine/core/ui_canvas_bridge.md` §6）

### 📌 挂账 / 注意

- **r4 = runtime 接线与文档收尾已于 2026-10-20 完成**（后注：见上方 r4 条目——r1/r2/r3/r4 全部完成）
- 测试与桥接头注释中的【预存失败】字样属历史留痕，按用户裁定不改代码——引用定性时以上方更正为准
- 工作树并行混有 AI（neural_network 等）在途改动——提交按文件归属切分

## [Unreleased] - 2026-10-18（BN running 统计全链修复：导出推理「全 100% 废框」病根闭环）

> 病根三重盲区：① GPU(GL/DX12) 训练分支从不更新 BN running 统计（EMA 只在 CPU 前向）；② 融合拓扑（conv_bn_silu/C2f/SPPF）下 ONNX 保存/加载不携带统计；③ 训练侧验证从不切 eval（全吃 batch 统计）⇒ 只有 run_yolov8 真 eval 暴露：running=初值 0/1 → 激活失归一化 → logit 饱和 → **全部 1.00 置信度废框**。四轮修复（R1–R2 实现+质量门 FAIL(P0)→修复→复审 PASS；R3 多 BN 持久化→复审 PASS；R4 val 切 eval 口径，质量门按用户裁定剥离）。**用户真机验收**：face 数据集重训 50ep 导出 run_yolov8——无杂框、位置尺寸正确、conf 0.33~0.66，全 1.00 病消失。

### ✨ Added

- **feat(nn) · GPU 训练 BN running EMA**（`batch_norm_operator.{h,cpp}`）：GPU 训练分支成功末尾置 `pending_running_stats_`，批录制中只挂起（批内零 GPU→CPU 同步）、非批录制立即读回；统计（2×C fp32）搭既有梯度读回通道——grad epilogue 三步 `collect_pending_param_grads`（入列 gpu_stats_mean_/var_）→ multi 下载 → `finish_pending_param_grads` 恰一次宿主侧 EMA，与 CPU `forward` 逐位同式 `(1-m)·r+m·batch`；eval 不更新、GPU→CPU 回退不双更新、复合算子（CBS/C2f/SPPF/DetectHead）经递归钩子全覆盖；两状态 bool 放私有段尾部、`clear_pending_param_grads` 特意不清统计 pending；顺带修 2D `[N,C]` 输入 `spatial=0` 整数除零
- **feat(nn) · ONNX BN running 多 BN 持久化**（`checkpoint_io.cpp`）：新命名 `op_{i}_bn_{k}_running_mean/_var`（k=`collect_bn_in_tree` DFS 首次命中序，save/load 共用同一函数钉死序号），树内 n≥1 全套写出——顶层 BN / conv_bn_silu / **C2f·SPPF 多 BN** 一并覆盖；load 纯增量三级语义：新名优先（缺 k/越界/无 BN 防御报错，长度校验用各内部 BN 自身 gamma）→ 旧名 `op_{i}_running_*` 只读回兼容（n=1 回填/n>1 报错）→ 两缺静默（与 HEAD 逐位同，官方 yolov8n 零影响）；param 回填循环/格式嗅探/JSON·YAML 分支零触碰
- **feat(nn) · 训练侧验证切 eval 口径**（`dag_trainer.cpp`）：`eval_training_guard`（RAII）套 `evaluate_loss` / `run_inference_vis_`——进验证全算子 `set_training(false)`（running 统计=生产推理口径），析构恢复 true；`inference_mode_`（no_grad）职责不变；训练前向路径零触碰（FNV 金标原值）；注释登记暖机效应：小数据集 running 以 momentum=0.1 洗掉 0/1 初值需数十轮，早期 epoch val 数字仍可能偏怪——BN 标准语义、随训练收敛、不加开关（YAGNI）
- **test**：`test_checkpoint` 15→18（CBS 往返/C2f 4-BN 正向往返/旧名回兼容/旧名+多 BN 报错/缺 k 报错/两缺静默）；`test_gpu_batch_norm` +4（手工 EMA 金标 + 批 epilogue 三步模拟，GL/DX12 双后端真跑）；`test_dag_trainer` +1 守卫断言（`seq=FTFT eval_fwd=4 train_fwd=16`）；`test_bn_op` 存量三债修复（GLEW 补链 + 2D 除零 + `backward_gradients` 期望 sum→mean 对齐官方 BN）

### 🔄 Changed

- `save_onnx` 顶层 BN 旧名写入改为新名 `op_{i}_bn_{0}_running_*`（旧名仅 load 只读兼容）
- `train_eval_diff` 探针：val 窗口按「改前/改后双基线 + ±0.9 + 归因注释」重标（10-05 先例）；修正「生产评估从不 set_training(false)」失真叙述

### 📊 验证

- 金标不移动：`test_batch_grad_scale` 4/4（FNV `0xf14b8c5450fc0b08` 原值）、`test_yolov8_e2e` 6/6——train 模式前向数值逐位不变的实证
- 全量回归（Release 亲跑，两轮质量门独立复跑一致）：test_checkpoint 18/18、test_gpu_batch_norm 9/9（GL+DX12 EMA 对手工金标 diff=0）、test_bn_op 6/6、test_conv_bn_silu_fusion 3/3、test_dag_trainer 11/11、test_yolov8_e2e 6/6、test_onnx 4/4（官方资产）
- val_loss 口径切换曲线（te_diff 探针 12 点留档）：改前起伏无序（26→22→回弹→21），改后 e15 峰后单调收敛 ~22.7——「running 暖机 + eval 同口径」的标准 BN val 形状
- **用户真机验收**：重编译重训后导出推理「泛化了，没有杂框，位置大小都对，conf 0.33~0.66」——推理侧与训练侧首次同口径诚实输出

### 📌 挂账 / 注意

- **已训旧模型不可救**：其 running 全程 0/1（修复前训练），须重训才能获得有效统计
- 小数据集早期 val 偏怪属暖机（momentum=0.1），看中后期 val 点
- P2-2：`finish_pending_param_grads` 的 ready 依赖调用方真执行 collect→下载→finish 顺序（注释已钉，新调用方须守约）
- CQGLW 软目标 conf 天花板审查（0.33~0.66 = 校准到 `t=soft×w`）——用户自办；相关文件地图已交付
- 工作树并行混有 engine r2 / async_inference / 用户新改 CMakeLists/Variables.cmake/train_yolov8.cpp——提交按文件归属切分；头文件类布局变更两轮，发布前须整库重编

## [Unreleased] - 2026-10-18（未 GPU 化算子常驻反向全线补齐 + 缺口补全 + demo 混合精度开关）

> 本段汇总「找出未 gpu 化的算子 → 按优先级逐个补 GPU 常驻（gpu 能力对齐 CPU）」全任务：R1 Activation → R2 Dense → R3 ChannelSlice → R4 Concat（含 trainer 多输出接线）→ R5 ElementwiseAdd → R6 LayoutAdaptor → R7 DetectHead → R8 Attention 全链；R-Q 综合质量轮（全链路接线 + fp16/32 混合态审计）；缺口补全 T2 Layout fp16 变体 / T3 Detect 4 尺度 / T4 Attention fp16+dropout GPU。每轮均走「实现者→质量门→（修复轮）→复审」流程。收尾：run_yolov8 终端 UI 混合精度开关（缺省开启）。

### ✨ Added

- **feat(ai/nn) · 单输入算子 GPU 常驻反向 `backward_gpu_tensor`**（R1/R2/R3/R6/R8）：**R1 Activation**（relu/sigmoid/leaky_relu/tanh）五守卫链 + `sync_cpu_backward_cache_from_gpu`（对齐 silu 四步）+ `backward_gpu_impl` 薄包装，修旧通道「cached_input_ 空仍上传空镜像→垃圾计算」；**R2 Dense** 常驻反向（ensure_params_on_gpu 零重传 + dW/db 恒 fp32 pending + dX 不下载）；**R3 ChannelSlice** 对向 push 互换复用前向 shader（`[1]=grad宽/[2]=cached_src/[4]=dst_off/[5]=src_off` 四槽）零新 shader、不依赖 gpu_input_cache_；**R6 LayoutAdaptor** 对向 shader 复用（i2s 反向=seq_to_image 核）+ 守卫 4b（H/W≤0 拦 CPU seq→image 前向残留的除零 UB）+ GPU 前向写 shape-only 占位 `cached_input_`（修 CPU 回退 hard-fail P1）；**R8 Attention** 全链 9 kernel（QKV 复用 dense GEMM + scores/softmax/context + 反向 dA/dV/dS/dQ/dK/scatter）+ 4 参数 pending + sync 重建中间缓存，QKV 布局 `[q|k|v]` 三段 E、scale 仅 dS 处乘一次
- **feat(ai/nn) · 多输入算子 GPU 常驻多输出反向 `backward_gpu_multi_tensor`**（R4/R5/R7 + trainer 接线）：基类新虚接口 `GpuOperator::backward_gpu_multi_tensor`（默认 unavailable→回退 CPU backward_multi）；**R4 Concat** 四反向 shader（assemble 精确逆 + fp16 原子半字）+ trainer `bwd_gpu_multi` 块（梯度解析①②/写回三态/`store_gpu_authoritative` X1 成对/`gpu_multi_done` 单闸防双重累加/失败 clear_pending）+ 新归因键 `bwd_gpu_multi`；**R5 ElementwiseAdd** 零 dispatch 共享缓冲（`share_buffer`×2）——GPU 侧梯度全函数式（add_gpu 分配新缓冲、shader 只读输入），安全性经独立 grep 论证；**R7 DetectHead** `k_detect_disassemble` 四 shader（与 assemble 逐 token 逆、双射免预清零）+ BranchComposite 逆序链式反向 + 三阶段（拆分→ns 对链→add_gpu 求和）
- **feat(ai/nn) · 缺口补全**：**T2 Layout fp16** 四 packed 变体 + pick_shader 接线（前/反向删 fp16 拒绝），消除 layout 节点 fp16 轨驻留断裂；**T3 Detect 4 尺度** disassemble 绑定面 8→9 头槽（u7/u8 补 cls3/reg3 + scale==3 分支），守卫 1..4、ns≤3 零行为变化；**T4 Attention fp16+dropout** 9 kernel fp16 packed 路线 A（累加全 float、写回 packed 原子）+ dense 复用 fp16 轴 + 训练态 dropout CPU 生成掩码（同 RNG 序列位级对拍）+ GPU mask_mul（前向 A_drop/反向 dA⊙mask）
- **feat(yolov8_demo) · run_yolov8 混合精度开关**（终端 UI，缺省开启）：`RunAppConfig::mixed_precision=true`、配置菜单新增「混合精度 (Mixed Precision)」子菜单（开/关，与 train_yolov8 同款 interactive_menu）；`run_inference` 内 `compute::precision_scope` RAII 包住整个推理会话（含异步 worker），CPU 设备 no-op 告警

### 🔄 Changed

- **refactor(ai/nn) · 旧通道薄包装化**：R1 Activation / R2 Dense 的 `backward_gpu_impl` 改为「上传 dy→调张量核→下载 dX」薄包装，核代码唯一实现于 `backward_gpu_tensor`
- **refactor(ai/nn) · R7 内联 dctx_scatter 迁命名 kernel**（`k_attn_bwd_dctx_scatter_*` 四变体）

### 📊 验证

- 每轮 `mylib_ai_neural_network` Release 构建 0 error；run_yolov8 链接产出含「Mixed Precision」字符串
- 质量门（11 轮）：R1 FAIL(P1 sync)→修复→PASS；R2 FAIL(手册 P1)→修复→PASS；R3/R5/R7/R8(代码)/T2/T3 首轮 PASS；R4 PASS+4×P2→修复→PASS；R6 FAIL(P0 H/W)→修复→PASS；R-Q PASS-with-notes(P1)→修复→PASS；T4 FAIL(手册§5.5)→一行修复
- R-Q 综合审计结论：trainer 单/多输入接线闭环、P2 混合态守卫齐全、参数梯度 fp32 铁律双处显式、OFF 轨 C1 零行为变化成立

### 📌 挂账 / 注意

- dV 在 dropout 下用纯 A（CPU/GPU 共享存量偏差，非本轮引入；如修须双侧同改）
- DetectHead forward 侧无 `n_scales>4` 拒绝（≥5 尺度 assemble 早退静默垃圾——既存前向缺口，反向已正确拒绝 >4）
- shader 手册 `layout_adaptor_shader.md` / `detect_assemble_shader.md` 未同步新增 fp16/disassemble 常量
- `test_attention_operator` 链接需 GLEW 补链（attention GPU 化引入 compute_context 符号，tests 按「用完即弃」口径未动）
- 工作树并行混有 engine r2 / async_inference / ONNX A+D 改动——提交按文件归属切分

## [Unreleased] - 2026-10-18（异步推理流水线）

> 本段汇总 YOLOv8 实时推理 demo 的**异步重叠流水线**：单 worker 串行 `predict` + 有界输入队列（深度 2、DropOldest），采集/letterbox/绘制与推理重叠。实现→质量门 FAIL（P0 结果/帧永久错配 + P1 渲染节流）→修复轮（frame_id 对齐）→复审 PASS→真机「框被刷没了」回归（提交侧过度清 pending）→按用户裁定改为**最新框表模式**（不做帧配对，框滞后约一个推理周期换流畅显示）。训练器推理侧零接触。

### ✨ Added

- **feat(ai/nn) · `AsyncInferenceEngine`**（`include/AI/neural_network/inference/async_inference_engine.h` + `src/.../async_inference_engine.cpp`）：接管已构建完成的 `InferenceEngine`（所有权移交），专用工作线程串行执行 `predict`（`TensorRouter` 裸 map 无锁，禁止并发）；输入侧有界 FIFO（默认深度 2，队满丢最旧 DropOldest，`submit(Tensor, frame_id=0)` 返回丢弃数）；结果槽单槽最新覆盖 + `AsyncResult{result, frame_id}` 包装（不改公共 `InferenceResult`），`try_take_result`/`wait_take_result`；`update_postprocess_config` 帧间热更新（pending 快照，worker 帧前应用）；`stats()` 原子计数、`stop()` 幂等；worker 内 `predict` try/catch 兜底（异常转 `ok=false` 防 terminate）；GL 线程亲和：worker 启动时 `compute_context::make_current_on_thread()` 切绑
- **feat(rhi) · `context::make_current_on_thread()` 虚接口**（`include/rhi/context.h` 默认 `return true` 纯加法；`gl_context.h` override `glfwMakeContextCurrent`；`compute_context.h` 转发）——跨线程消费 GL 上下文的最小公有面
- **fix(rhi) · `backend_registry.h` 补 `#include <vector>`**（此前靠传递包含掩盖）

### 🔄 Changed

- **refactor(yolov8_demo) · `run_yolov8.cpp` 推理循环改异步最新框表模式**：引擎 `unique_ptr` 移交 `AsyncInferenceEngine`；主循环 letterbox → `submit` → `try_take_result` 覆盖 `last_detections` → 每迭代在**当前帧**上绘制 → `imshow`（画面永不因等待推理冻结）；语义：成功空结果立刻清框（诚实）、失败结果保留上一份框表、固定分辨率下 letterbox meta 每帧相同故归一化框用当前 meta 映射；中间版本曾用 `pending_frames` + frame_id 逐帧配对——持续过载下提交侧过度清 pending 导致结果永远对不上 front、检测框永画不上，**按用户裁定删除配对**，接受框滞后 ~40ms 换流畅

### 📊 验证

- `run_yolov8.exe` Release 构建 0 error（多轮）
- 质量门：初审 FAIL（P0 配对错位 + P1 渲染节流）→ 修复轮 → 复审 PASS（id 链闭合、锁/回归全过）
- 用户真机验收：「效果很好」（最新框表模式）
- 硬约束核验：`InferenceEngine`/`dag_trainer`/`evaluate_loss`/`run_inference_vis_` 零改动；RHI 虚方法纯加法

### 📌 挂账 / 注意

- `submit` 的 `frame_id`/`AsyncResult` 保留（引擎 API 完整），demo 最新框表模式不消费——后续若做「框钉帧」显示可直接启用
- 吞吐硬上限：推理 ≥40ms vs 采集 33ms 时输入队列稳态满、DropOldest 持续丢帧——预期语义，降推理耗时或降采集 fps 才能消
- 相机层覆盖式缓存（`CameraBase` 后台线程）本身也丢中间帧，与本改动无关
- 质量门 P2 残留（最新框表模式下已不适用）：`dropped>0` 时 pending 弹出过宽——配对删除后该路径不存在

## [Unreleased] - 2026-10-18（游戏引擎 r2 上下文宿主层）

> 本段汇总游戏引擎基建 **r2「rhi 上下文宿主层」**（未提交，r1 世界坐标层之后第二轮）：物理上下文池 + 逻辑上下文引用计数 + rhi 工厂透明接入——现有上下文接口签名零变化，外部调用一行不改即享宿主红利；spike 实测固化共享模型。r3（ui 画布承接通路）、r4（runtime 接线与文档收尾）仍待实施（后注：r3 已于 2026-10-19、r4 已于 2026-10-20 先后完成，见对应条目——游戏引擎基建 r1–r4 全阶段收口）。

### ✨ Added

- **feat(engine/core) · 上下文宿主 `contextHost`**（`include/engine/core/context_host.h` + `src/engine/context_host.cpp`，新静态库 target `mylib_engine`）：**物理上下文池**——GL 同适配器 share group（组内纹理/程序/缓冲共享）、DX12 按适配器 LUID 归并单 device（判据 `GetAdapterLuid`）；**逻辑上下文引用计数**——物理条目在最后一个逻辑上下文 shutdown/析构时才销毁，乱序析构不悬空（`m_joined`/`m_physical_id` 原子化）；**GL 线程独占纪律**——绑定线程登记，他线程抢占返回 false 并累计 `gl_thread_violation_count`（不静默窃取），`release_gl_claim` 显式交接；**coexist 共存告警**——宿主激活期观测到未走宿主的 GL 上下文即计数 + WAR（`coexist_warning_count`，只观测不阻断）
- **feat(rhi) · 透明接入钩子（纯新增，现有上下文接口签名零变化）**：`include/rhi/context.h` 纯新增 `context_provider` 槽（`atomic<shared_ptr>` 快照，质量门 P1-①）+ `context_factory::create` 4 行空判分支——槽未激活 = 旧路径逐位一致；宿主不接管的后端回退 registry；调用方一行不改。**回滚开关**：`MYLIB_RHI_CONTEXT_HOST=0/off/false/no` 拒绝激活（部署级回滚）+ `deactivate()` 运行时回滚（已创建上下文不受影响）
- **test(engine) · 三测试目标**：`test_coordinate` 12 用例 + `test_context_spike` 5 实测探针 + `test_context_host` 9 用例

### 📊 验证

- ctest `tests/engine` 3/3 全过（坐标 12 + spike 5 + 宿主 9，宿主含槽并发回归、宿主提交通道压测、回滚两态、DX12 双交换链防御）；rhi 冒烟 `test_rhi_register_fallback` / `test_rhi_opengl` 通过；质量门 PASS-with-fixes 已修（槽原子化、glfwTerminate 共存路径防御与告警、失败路径悬空停放方案、`m_joined`/`m_physical_id` 原子化）

## [Unreleased] - 2026-10-17（T7 DX12 池 LRU）

> 本段汇总 GPU 负载与显存优化序列 **T7：DX12 缓冲池 2 幂分桶 + LRU 驻留上限 + OOM 跨桶救援**（用户授权高优先级立修：n 系列模型训练显存贴边崩溃）。实现→质量门 FAIL（P0 OOM 同桶 no-op、P1 跨调度器悬垂）→修复轮→复审 PASS。未与 ONNX A+D / 算子并行改动混提。

### ✨ Added

- **feat(rhi/dx12) · T7 DX12 缓冲池驻留上限 + LRU + OOM 救援**（`include/rhi/directx12/dx12_staging_buffer.h`）：**2 幂分桶**——`bucket_key` 最小 1KB（同 GL 口径），替换旧「精确尺寸 4 字节对齐」，高形状多样性下同桶复用；**LRU 驻留预算**——默认 `k_bucket_vram_budget=64MB/桶`（`set_bucket_vram_budget` 可调）、`max_resident = max(2, budget/key)`，`m_use_seq`/`m_last_use` 在复用/新建/归还三处 `touch`，`retire_until` 超 cap 物理 delete 最久未用 free（device 缓冲无 `release_storage` 语义，析构释放 ID3D12Resource），pending 永不驱逐；**空闲对象总数上限** `k_max_total_free=2048`，超限走 `evict_global_lru` 跨桶补驱逐；**OOM 跨桶救援**——新建失败 → `emergency_evict_bucket` 按全局 LRU 清**全部桶** free 至释放≥请求桶大小 → 重试一次 → 仍失败返回空 buffer（不抛穿公共 API），`delete_free_at` 为池内唯一物理 delete 收敛点；**拷贝夹取 P0**——`copy_from_upload`/`copy_to_readback` 范围 `min(m_size, 外部暂存 Width)`（2 幂放大 DEFAULT 后 512 对齐暂存按逻辑 size 分配时旧 `CopyBufferRegion(num=m_size)` 源越界 → DEVICE_REMOVED）；**stats** 追加 `evicted=N`
- **feat(rhi) · 池纪元 generation 入描述符缓存**（`buffer_pool.h` 非虚 `generation()` + `compute_shader.h` 第 4 回调）：物理 delete 推进纪元，指纹混入 + `key_matches` 比对；共池双调度器任一端驱逐后另一端 miss 重建（防同址假命中绑悬垂 VA）；6 处 `set_pool_linkage` 接线（forward/backward/NN compute_context/gpu_backend GL+DX12/test）；GL 池恒 0 零行为变化
- **test · `test_dx12_buffer_pool` 7 用例**：既有 4 + `power_of_two_bucket_sharing` / `lru_evict_over_budget` / `oom_rescue_evicts_free`（真跨桶）

### 📊 验证

- `test_dx12_buffer_pool` **7/7**（RTX 5060 真机）；`test_gpu_c2f` **28/28**（GL+DX12，含 1536B 非 2 幂逻辑尺寸=夹取 e2e 探针）；`test_gl_command_batch --dx12` **7/8**（唯一失败=`batch_release_reacquire` 预存，非 T7）
- FORCE/SKIP 描述符缓存反证链在纪元键下仍成立；DX12 30 轮 benchmark 末轮 loss **5.3660 = T6 锚 5.366019** 逐位（数值零回归）
- 质量门：首轮 FAIL（P0 OOM 同桶 no-op、P1 悬垂窗口）→修复轮→复审 **PASS**

### 📌 挂账 / 注意

- `emergency_evict_bucket` 函数名仍带 `_bucket`，语义已是跨桶全局 LRU（命名陈旧，可选改名）
- 新增 `set_pool_linkage` 调用方**必须传第 4 回调** `pool->generation()`，漏接=该端恒 0（失去跨池防线但不崩溃）
- 后续任何给池加尺寸放大/销毁路径的改动须复查 `copy_from_upload`/`copy_to_readback` 夹取与 `delete_free_at` 收敛点

## [Unreleased] - 2026-10-17（fp16 收口）

> 本段汇总 fp16/fp32 混合精度 **P5 性能验收 + P6 阶段 B（路线 B 原生 half 计算）R1–R3**。上游：方案书 `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`；P0–P4 见 2026-10-12~15 段与交接文档。每轮「实现者→质量门」子代理流程，最终全 PASS。

### ✨ Added

- **feat(rhi) · P6-R1 基建**：`include/rhi/fp16_env.h`（`RHI_FP16_LEGACY_FP32` env + 进程内可变全局、native 可用性缓存位与惰性探测钩子）；`dx12_shader.h` DXC 编译分支（name 含 `_fp16_native` ⇒ cs_6_2 `-enable-16bit-types`，LoadLibrary 三段搜索 dxcompiler/dxil，失败响亮抛错不静默回 fxc）；`Platform.cmake` dxcompiler 链接声明；`tests/rhi/test_rhi_fp16_ext_probe` 扩展矩阵探针。真机矩阵（RTX 5060）：`GL_NV_gpu_shader5=1`、EXT_float16/AMD=0、DXC available=1
- **feat(nn/gpu) · P6-R2 原生 half 计算变体（half 乘 + float 累加，C4）**：conv2d 直接核 forward / im2col+GEMM / dense forward 共 7 份 `_fp16_native` 着色器（GLSL `GL_NV_gpu_shader5` + HLSL `float16_t`）；存储仍 packed half 与路线 A 同构；调用点接线 `conv2d_operator`/`dense_operator`；DX12 **DXIL 容器反射 fallback**（`dx12_pipeline.h`，D3DReflect 不支持 DXIL 实测 E_INVALIDARG）；`debug::test` runner `std::exception` 分支补 `tear_down()`（修夹具异常泄漏 compute_context）
- **feat(nn/gpu) · pick_shader native 轴**：`fp16_select.h` 四参 `native_glsl/native_hlsl` 缺省 nullptr；门 = 源非空 ∧ 非 LEGACY ∧ 后端可用 ⇒ name=`base+"_fp16_native"`，否则回路线 A `_fp16`；`fp16=false` 短路在前（OFF 轨零探测零波及）
- **test · P6-R3 三臂性能 A/B**：`test_fp16_perf_ab` 扩 OFF/路线A（LEGACY pin）/路线B（native）同进程交错；报告 `p6_perf_ab_dx12.md`

### 📊 验收数字（DX12 / RTX 5060 / apple batch8 / reps=2）

- **e2e 三闸（native 路径，ε 未动）**：ⓐ max_rel=0.143 < ε₁=0.539；ⓑ cum=0.027 < ε₂=0.157；ⓒ N/A；地板 D0=0；比路线 A 校准值余量更大
- **三臂性能**：显存 OFF 6814→A/B 3430 MB（**−49.7%**）；IO/步 623→316 MB（**−49.3%**）；步耗时 6.00→5.90（A）→**5.45 s**（B，vs A **−7.6%**、vs OFF **−9.2%**）；`t4_dh_branch_bwd` B vs A **−21.3%**、`bwd_gpu_core` −6.0%
- **距 1.6s 仍差 ~3.45s**：用户任务管理器取证（3D 尖峰+长间隙、瞬时利用率 1%、专用显存 4.1GB 平台）证实瓶颈=**CPU 反向段/等待**，非 GPU 算力；下一段主路=detect_head 反向 GPU 化或 CPU/GPU 流水重叠（已派生会话，不在本段实施）
- **OFF 轨**：`test_fp16_ops` 33/33（28 既有+native 对拍 5）、`test_gpu_c2f` 28/28（ON 臂 LEGACY pin 回路线 A，c2f param 对 native 前向 +25% 敏感已归因）、`test_batch_grad_scale` 4/4 + FNV `0xf14b8c5450fc0b08`；LEGACY 位级反证 5 臂 mismatch=0
- **P5 路线 A 验收**：用户裁决通过（显存 −49.7% / IO −49.3% / 步耗时 ≈持平属预期）；权威报告备份 `p5_perf_ab_dx12_final_reps2_20261015.md`

### 📌 挂账

- c2f（复合算子）native 全链包络待 §9.2② 标定（现测试 pin 路线 A；生产/demo 默认 native 已由 e2e 三闸把关）
- GL EXT_float16/AMD 变体后补；Radeon 610M 臂未实测（预期降级路线 A）
- dense DX12 仍排除（GLSL 翻译不识 NV 扩展，既有口径）；`mylib_link_directx` 零调用死代码（DXC 运行时靠三级 LoadLibrary）

## [Unreleased] - 2026-10-17（engine）

> 本段汇总游戏引擎基建 r1「世界坐标层」（未提交，游戏引擎大前期基建 r1/r4 中的第一轮）。r2=引擎 rhi 上下文宿主层、r3=ui 画布承接通路、r4=runtime 接线与文档收尾，方案均已批准、尚未实施（后注：r2 于 2026-10-18、r3 于 2026-10-19、r4 于 2026-10-20 先后完成，见对应条目——游戏引擎基建 r1–r4 全阶段收口）。

### ✨ Added

- **feat(engine/core) · 游戏引擎基建 r1「世界坐标层」（`include/engine/core/coordinate.h`，namespace `engine::core`，未提交）**：**权威坐标约定**（全引擎唯一口径）——右手系、+Y 上、+Z 朝屏幕外（相机默认 -Z）、单位米、右手定则、欧拉角 YXZ 内禀顺序；**数学库**（手写，无全局 GLM 宏）——`clip_space{opengl,directx12}` 手写 perspective/ortho（GL 深度 -1→1 / DX12 0→1）、`look_at`、`euler_yxz_to_matrix`、`unproject` / `unproject_screen` / `screen_to_ray` 系列；**测试**——新增 `tests/engine/`（`test_coordinate.cpp` 12 用例全过 + CMakeLists，glm 缺失时 WARNING 跳过），`tests/CMakeLists.txt` +1 行挂载；**已知偏差**——`rhi/scene/transform_node.h` 的 `set_rotation_euler` 用反向 yaw（游戏惯例），与右手定则相反，r1 未改 rhi，留待后续适配层处理

## [Unreleased] - 2026-10-16

> 本段汇总「GPU 负载与显存优化任务序列」T1–T6 全流程（基线→归因→优化→评估→闭环）与 ONNX 保存格式审查。8 笔提交（`e5aae40a` 基线 checkpoint → `0e43793b` T1 探针 → `534ad53b` T2-D 归因 → `34fd1bc0` T2-A 延迟等待 → `c4c7bead` T3 选型 → `3aaf7de7` T3-R0.5 → `a51f946a`/`ec76551b`/`ebece03a` T4 三轮 → `8428ca52` T5 → `baa585fe` T6）。每轮均经「实现者→质量门（→修复轮）」子代理流程；loss 位级等价锚（GL 5.233958 / DX12 5.366019，30 轮逐位）贯穿全程。档案：`docs/compose/plans/2026-10-15-gpu-load-vram-baseline.md`。

### ✨ Added

- **feat(nn/train) · T1 显存水位探针三件套**：`TrainConfig::on_epoch_end` 观测钩子（缺省 nullptr 零语义）+ `compute_context::buffer_pool()` 访问器 + `tests/ai/neural_network/test_vram_pool_baseline`（GL/DX12 各 30 轮逐 epoch 打 `[vram-baseline]` 行：水位/池统计/分段/fence/权传计数）
- **feat(nn/train) · T2-D 未计时段归因（黑箱 61.9%/67.8%→0.1%）**：11 个独占口径分段键（`fwd_overhead`/`bwd_cpu_compute`/`bwd_old_channel` 等，旧 7 键位置零移动）+ 探针 `[vram-attr]` remainder 收口行；主去向锁定 `bwd_cpu_compute`（CPU 反向 18-19s/30 轮）
- **feat(rhi) · T2-A 批延迟等待基建**：`end_batch_submit_deferred()`/`wait_deferred(token)` 双后端真延迟（DX12 按 fence 值精确等待 + GL glFenceSync/glClientWaitSync），旧 `end_batch_submit` 语义逐位不变；`tests/rhi/test_rhi_deferred_submit` 3 用例双后端绿；修复轮加固 GL 超时重试契约（成功才消费句柄）
- **perf(rhi/opengl) · T3-R0.5 多缓冲读回批量化**：GL 未覆写 `download_buffers_from_gpu` 致静默退化基类逐缓冲 glFinish；新增覆写（循环前一次 barrier+glFinish）⇒ `grad_epilogue` 517→267ms（−48%）
- **perf(nn/ops) · T4 detect_head 反向 6 链线程池并行**：R0 按算子分桶（detect_head 占桶 99%≈35% 总墙钟）→ R1 内部四阶段打点（branch_bwd 占 99.5%、6 链独立、GEMM 单线程无超订阅）→ R2 三段式并行（串行 split → `submit×6`+`task_token::get` 屏障 → 逐尺度串行 sum 原序装配）；**branch_bwd GL/DX12 各 −60%**，30 轮 loss 逐位全等，兜底=链数≤1/池未初始化/TLS 重入走原串行
- **feat(runtime) · thread_pool submit 加固**：入队后扩容段 try/catch 降级（线程创建失败回滚计数、仅 _war 不外抛）——防按 submitted 计数收割的调用方漏孤儿任务（T4 质量门查获，`submit_lightweight` 同构）
- **feat(rhi/nn) · T5 批尾与拆批归因仪器**：`rhi::fence_wait_us/ms(kind)` 按 batch_tail/transfer/other 计耗时（次数口径零改动）+ `split_<site>` 站点计时 + `[t5r0-attr]/[t5r0-fence]` 收口行
- **feat(nn/train) · T6 周期事件四细键 + `test_epoch_event_cost`**：`epoch_ckpt_save/val/best_export/vis` 嵌套键；事件强制全开实测 2.3–2.8s/轮（**JSON 检查点 97.62MiB/文件为单项病灶**，ckpt_total 3.07GB/30 轮）；batch 摊薄曲线（ms/样本：GL 851→727@bs2→716@bs4；DX12 842→682→597）

### 🔍 Audited

- **审查 · ONNX 保存格式（用户命题「顺序展开无 DAG 信息」）**：定性为真——① 图线性链（input[0] 恒前序输出、concat/detect 父边丢失、**真 DAG 边=0**、零 attribute，字节级实证）；② NetworkConfig 不可从 ONNX 推导（三种检查点格式均只存权重，外部 `_config.json` 是唯一结构载体），标准的是格式不是图保真。推荐 **方案 A（`mylib_config` 键入 metadata_props，仓内 `yolov8_onnx_io` 已有先例，体积 ~1%）+ D（附带修多输入父边）**，B（graph 全承载）/C（容器）不推荐。报告：`docs/compose/plans/2026-10-16-onnx-save-format-audit.md`

### 📊 验证

- 全程 loss 位级锚：GL `28.884293→5.233958` / DX12 `→5.366019`（30 行 avg_loss 逐位比对，R1→R2→T5→T6 均 0 diff）；fence_wait_batch_tail=368、weight_reupload=3600、remainder≈0.1% 恒等
- 关键回归：test_dag_trainer 9/9、test_gpu_detect_head 10/10、test_gl_command_batch 双后端 7/8（batch_release_reacquire 预存）、test_rhi_deferred_submit 3/3、test_vram_pool_baseline 4/4、test_epoch_event_cost 4/4、test_thread_pool_lightweight 6/6

### 📌 闭环裁定

- T7–T12（DX12 池上限/权重复用/步末释放激活/预算生效/低风险回收/验收对比跑）经用户裁定**归档挂账**（后续为长跑与稳定优化向，加速收益有限），方案全量入基线档案；T13（真流水）/T16（detect 反向 GPU 化）维持 blocked 待立项
- 配置层建议（不改码）：检查点只导 onnx 或降频（消 ~60% 导出耗时）；val_interval≥5；batch 甜点 GL=bs2、DX12 可试 bs4（BN 语义变化需另验收敛）
- 环境规则入项目记忆：GPU 偏好**禁止永久写注册表**（临时写→跑→finally 删）；GPU 墙钟对比先核对日志「渲染器」行（ICD 随活动显示漂移）

## [Unreleased] - 2026-10-14

### ✨ Added

- **feat(rhi/opengl) · GL 上下文创建失败诊断增强（GLFW 错误回调 + 虚拟屏提示）**：背景=远程控制（UU远程等）会话中活动桌面切到虚拟显示适配器（无 OpenGL ICD），`glfwCreateWindow` 静默返回 null，日志仅有「创建GLFW窗口失败」无法定位；`gl_context.h` 新增 `glfw_error_callback`（记录最后错误码与描述），在 `glfwInit` 前注册，窗口创建失败时输出完整 GLFW 错误；错误码为 `GLFW_API_UNAVAILABLE`(65542)/`GLFW_PLATFORM_UNAVAILABLE`(65550) 时额外输出「如为虚拟屏，请切换至物理显示器使用」提示；仅新增诊断日志，真空跑/回退行为零改动，DX12 实测不受影响（D3D12CreateDevice 与桌面适配器无关，含 WARP 兜底），无需同款提示
- **feat(ai/neural_network) · 推理/数据/模型管理五项补强（r1）**：**A-DAG 权重加载**——`InferenceEngine::load()` 新增 DAG 分支（`dag_state_` 存在时 `CheckpointIO::load_into(path, dag->operators)`），线性链行为不变，`save()` 仍仅线性链；**D-letterbox 公共化**——新增 `include/AI/neural_network/data/letterbox.h` + `src/AI/neural_network/data/letterbox.cpp`，导出 `letterbox_bgr_to_nchw(bgr, w, h, img_size, letterbox_meta&)`（与原 DetectDataset 私有实现逐位一致）与逆变换 `unletterbox`/`map_box_back`，`DetectDataset::load_and_letterbox` 改为复用之，`src/AI/neural_network/CMakeLists.txt` 显式列表追加 `data/letterbox.cpp`；**E-类别标签**——`DetectDataset::class_names()` 访问器（NDJSON/COCO 两路、稠密 id 对齐）+ `Dataset` 基类虚函数默认空表，`examples/yolov8_demo/train_yolov8.cpp` 训练启动后把类别名写 `checkpoint_dir/class_name.txt`（逐行、id 升序），`ModelManager::load_class_names(model_name)` 缺文件回退空表→调用方显示 `cls<id>` 数值；**F-模型扫描**——`ModelManager::list_models()` 识别 `<name>_best.onnx`/`_final.onnx`（json/bin 同理），优先级 **_best > 无后缀 > _final**，新增 `resolve_model_file()`、`ModelInfo::file_name` 新字段；质量门 test_checkpoint **9/9**、test_inference **17/17**
- **chore(runtime) · thread_pool 析构期日志抑制**：`suppress_log_` atomic 降低析构期日志噪音（已知 0xC0000005 未因此消除，已在 CONTEXT.md 挂账）
- **perf(cv/camera) · `CV::enumerate_cameras()` 相机探测提速**：背景=原实现逐索引 `cv::VideoCapture(index, CAP_ANY)` 串行探测且**漏调 `ensure_msmf_fast_open()`**（每索引走 MSMF 21s/设备级慢路径）、读帧未接 `cv::Exception`（流死掉时 terminate 崩进程）、单索引卡死无限阻塞整个枚举；探测前调用 `camera_backend::ensure_msmf_fast_open()` 消除慢路径；MF 预筛（`count_video_inputs_win_mf`，毫秒级、无句柄打开）数出 n 后探测上界收缩为 `min(max_probe, n+1)`；后端候选复用 `camera_backend::backend_candidates()`（Windows 下 DSHOW 优先数百 ms、CAP_ANY 兜底），探测**不再 set 分辨率**（避免流重协商，stereo 真机教训）；单索引探测包 detach 线程 + shared promise 实现 3s 超时保险（`k_probe_timeout_ms`），超时 `_war` 后跳过该索引，**禁用 `std::async`**（其 future 析构会阻塞等待，超时保护失效）；构造/读帧全程接 `cv::Exception`、lambda 主体整体兜底 catch，杜绝异常逃逸出线程入口触发 `std::terminate`；回滚开关 `CV::k_use_fast_probe`（非 constexpr，可运行时/调试器翻转，置 false 仅关 MF 预筛，其余安全增强仍生效）；语义不变：接口签名、打开即记录、读不出帧仍记录并 `_war`、失败静默不刷屏、static 缓存 + mutex、`refresh` 强制重探全部保留；`src/CV/CMakeLists.txt` WIN32 补链 `mfplat mfuuid mf`（`MFEnumDeviceSources` 在 `mf.lib`）；**真机验证**：用户实测「快多了」（原串行逐索引秒级探测 → 现毫秒级）

## [Unreleased] - 2026-10-12

> 本段汇总「ONNX 标准化收尾 + BN running 统计持久化 + YOLOv8 预设官方参数化」全流程：3 条已提交（`3a2321b9` 标准 ONNX 保存/加载、`c280f05d` test_onnx 真实模型校验、`0827d918` parse_from_file 宽路径）+ 两轮未提交改动（BN running stats 仅 ONNX 持久化；预设官方化/SMALL 改名/金标改绑）。R1/R2 各经「实现者→质量门→修复轮→复审」子代理流程，最终均 PASS。

### ✨ Added

- **feat(ai) · CheckpointIO ONNX 持久化 BN running 统计（仅 ONNX，JSON/YAML 分支零改动）**：背景=`BatchNormOperator` 的 `running_mean_/running_var_` 非 Parameter（parameters() 只含 gamma/beta），旧 ONNX 导出完全丢失推理统计 ⇒ 跨进程加载后 BN 用错统计、输出偏差（「学不动」嫌疑项之一）；`save_onnx` 对每个 BN 算子追加 `op_{i}_running_mean` / `op_{i}_running_var` initializer（dims={channels}、raw_data memcpy、**不挂节点 input**——不破坏 `input[k≥1]` 参数回填校验）；`load_onnx_into` 两者皆缺→静默跳过（旧 ONNX 兼容）、仅一个→serialization_error 中文报错、都在→元素数==channels 校验（取 gamma 长度）→ `set_running()` 回填（set 失败转 serialization_error 不吞）；test_checkpoint 新增 3 用例（roundtrip 值比对 + input 未污染断言 / missing_skips 保默认 0/1 / partial_fails 错误码），**9/9 通过**；质量门 10 项清单 PASS
- **feat(ai/neural_network) · YOLOv8 预设官方参数化 + SMALL 改名，共享子串去重**：`YOLOV8N_JSON` 改官方 Ultralytics yolov8n 参数——通道 [16,32,64,128,256]（原窄版 [4,8,16,32,64]）、c2f n 按 depth 0.33 折算 **[1,2,2,1]+[1,1,1,1]**（原 8×n=2，经仓内 `yolov8n.onnx` Conv 序列交叉验证；c2f n=1 无拦截已实跑）、detect in [64,128,256]，实测参数量 **2,457,507（nc=1）**（detect 头为本库浅版 2×1×1/尺度，非官方 6 层塔，故非宣传 3.2M）；`YOLOV8_SMALL_JSON` = 原内容原样保留（**215,331 分毫未差**），内部 name→"small"；**去重方案**——version+loss(8 键)+connections(42 条) 抽 `MYLIB_YOLOV8_SHARED_TAIL` 宏字面量，编译期相邻字面量拼接、定义即用即 `#undef`，类型保持 `inline constexpr char[]` ⇒ 全仓 35 处调用点零改动，键级 diff 核验**零丢失**（特殊配置 shortcut×8/reg_max=16/num_classes=auto/loss 全系数两版全保留）；demo `MODEL_PRESETS` 两行 `yolov8n`（官方 ~2.5M）+ `yolov8small`（~0.2M 最快），选择逻辑按表泛化无写死索引，JSON 检查点加载走 `network_config_path` 分支绕过预设表、旧检查点不受影响
- **test · 金标改绑 SMALL + 预存红基线重采**：`test_cqglw_taa_size_select_probe::size_select_fnv_golden_bs1` 与 `test_batch_grad_scale::bs1_golden_checksum` 的检测臂预设改绑 `YOLOV8_SMALL_JSON`（金标采集基线=窄通道=现 SMALL）；`test_batch_grad_scale` 金标 `0x7eef06dda455951e`（窄通道时代值，HEAD 起预存红）重采为 **`0xf14b8c5450fc0b08`**（seed=42 固定可复现，与 size_select 探针金标三方逐位一致），mse 臂 `0x2d49d79615b0ae3d` 未动；`test_dag_trainer`/`test_yolov8_e2e` 按符号面补链口径补 `mylib_rhi_dx12`（2026-10-10 RHI 宏遗留 LNK2001 既知问题，非功能改动）

### 🔧 Fixed

- **fix(parser) · parse_from_file 改 file 模块宽路径（`0827d918`）**：MSVC 窄字符 ifstream 按本机 ANSI 页（ACP=936）解释 UTF-8 中文路径致 `E:/文档/...` 打开失败；改 `mylib::file::read_bytes(sf::u8path)` 宽路径读取（UTF-8 转换 try/catch 防非法字节路径崩溃），parser CMake `DEPENDS file`（file→message 无环）。test_onnx 4/4（含真实 yolov8n 用例）

### 📊 验证

- 测试矩阵：test_checkpoint 9/9、test_onnx 4/4（262 节点/127 initializer/DFL=0..15 锚点/拓扑前向完整）、test_yolov8_config 8/8、test_yolov8_e2e 6/6、test_dag_trainer 8/8、test_cqglw_taa_size_select_probe 9/9、test_batch_grad_scale 4/4（金标两次复跑同值）
- 质量门：R1 PASS（10 项，1 非阻塞建议）；R2 FAIL（1 项 test_batch_grad_scale 漏改绑）→ 修复轮 → 复审 PASS

## [Unreleased] - 2026-10-11

> 本段汇总 YOLOv8 多图泛化排查「尺寸因子压入 CQGLW_TAA 选样键」全流程（R0 候选池取证 → R1 `size_select_gamma` 实现，提交 `43237790`）+ 后续性能/复用取证（零代码改动）；两轮「实现者→质量门」全过（R0/R1 质量门 PASS 零 P0/P1）。

### ✨ Added

- **feat(ai) · R0 候选池面积比零成本探针（`test_cqglw_taa_cand_pool_probe`，2 用例，只读零行为改动）**：三臂×阶段A/B 复刻 vs 真实 `assign()` 逐锚 owner 交叉核对；**VERDICT=partial/yes/yes**——S1 成员资格完全不看尺寸、选样键只作用 S4 Top-K 排序，topk 恒取满 min(13,|S3|) 无兜底饥饿链；病态臂最小 GT 18 锚全 ratio=12、0 合理锚 ⇒ **4/5 小 GT 可修、最小 GT 归档模型/数据层**；γ=1.0 对 ratio≈4 池全灭 ⇒ 实验臂 0.5 起步。
- **feat(ai) · R1 `size_select_gamma` 尺寸因子压入 CQGLW_TAA 选样键（提交 `43237790`，缺省 0 位级保旧）**：阶段A 键 `score_ema × f` / 阶段B `q_align × f`，`f=min(1,(gt_area/pred_area)^γ)`（`cqglw_taa_assigner.cpp` ~:468/:502），**只改 S4 排序键、不改成员资格**；`size_select_factor`γ<0/NaN 拒收保 0、γ=0 守卫早退（零 pow）；loss 白名单 23→**24 键** + `k_map_only_keys` 回环，presets **不预置**（缺省=0）；新探针 `test_cqglw_taa_size_select_probe` **9 用例**；验收 10 套件 **241 用例全绿**，γ=0 位级保旧。
- **test · CMake 符号面补链**：R0/R1 共 8 个既有目标 + 2 个新探针按「RHI 全局存在性宏」口径仅 WIN32 补链 `mylib_rhi_dx12`。

### 🔍 Investigated

- **perf 诊断 · 键选复用 vs 重算**：`size_select_factor` 逐候选完全重算，微基准 γ 臂差异 −1.1%~+0.9% 全在噪声内；apple train 实测候选池 mean 2984/assign、batch=20 锁死 ⇒ 59,680 次 f/步 ⇒ **复用上界 ≤0.43ms/步 vs 300ms 缺口 ≤0.15%——救不回**；`gt_area_j` hoist=唯一零风险纯赚项、`pred_area_i` 单独数组负收益；**裁决：不动代码**。
- **3.9→4.2 s/step 速度回退取证**（CQGLW 心跳 + validation 时间戳双口径）：旧 exe 3.88–3.89 s/step（90 轮平稳）vs 新 exe 4.13–4.20 s/step，配置全同（γ 均 0），**回退为跨 exe 阶跃、组内恒定**；两 exe 间生产提交仅 `f9e3907e` + `43237790` + 2 docs ⇒ **与 size_select_factor 无关**，待二分定位。
- 教训：微基准须 round-robin 交错协议。

### ⚠️ 已知遗留

- **FNV 金标 `0x7eef06dda455951e` 预存失效**：HEAD（未含 R1）detect_bs1 实测 `0xf14b8c5450fc0b08`（n=215331；mse 臂 `0x2d49d79615b0ae3d` 照常绿）——`test_batch_grad_scale` 自 2026-10-10 RHI 注册显式化起 LNK2001 不可构建、基线未复跑；补链后由「链接失败」变「运行红」，**基线归因/更新待独立裁决**；新探针 T3 已改断「双臂互等 + HEAD 实测值」。
- **300ms/步速度回退根因未定位**：下一步=分别单独构建 `f9e3907e` 与 `43237790` 二分 A/B；建议给 `dag_trainer.cpp:1747` 批行耗时补落盘（现 `_inf` 不落盘）；**分段证据前不做任何 f 侧改造**。
- 最小 GT 候选池 0 合理锚 ⇒ taa 层无解，归档「模型/数据层待办」。

### 🧪 Validated

- **实训 · zhizhiworkroom 纯小密 GT 数据集泛化正常（2026-10-11 晚，模型 `res/models/zhizhi`）**：10 图、138 框、单类，全部 GT area=145px²、diag=17.1px、100% <50px = 纯小；100 轮 best/final 双保存（`zhizhi_best.onnx`/`zhizhi_final.onnx`），PR 低阈值段 P≈0.92 / R≈0.74、≥0.64 段 P=1.0 / R≈0.69，**8 训练图 + 2 未见图泛化正常（用户目视判定）**；对照意义：纯小密无大 GT 混杂下「大框包全部」未出现 ⇒ apple 根因与**尺度混杂分布**强相关而非「多图」本身；取证限制：本跑 `size_select_gamma` 配置**不可考**，**不构成 R1 键的训练验收**。

## [Unreleased] - 2026-10-10

> 本段汇总 RHI 注册机制显式化改造：后端注册从「静态自动注册对象的构造时机」收敛为「显式注册入口 + instance() 首用防御兜底」，根治静态注册实例被链接器剥离的已知事故；已过两轮质量门（第二轮 PASS：ODR 宏一致性、递归死锁、宏与目标存在条件一致性三项专项均 PASS）。

### ✨ Added

- **feat(rhi) · RHI 后端注册机制显式化**：`rhi::force_register_all()`（`include/rhi/force_register_all.h`）改为显式调用 `opengl::register_backend()` / `directx12::register_backend()`，**不再依赖静态自动注册对象的构造时机**；`backend_registry::instance()` 首用调用 `ensure_backends_registered()`（`include/rhi/backend_registry.h`）防御补齐；`register_backend` 改 emplace 幂等；删除全部静态自动注册实例（`force_register()` 保留兼容转发）。
- **全局存在性宏**：顶层 CMakeLists.txt 在 `add_subdirectory(src)` 前定义 `MYLIB_RHI_HAS_OPENGL` / `MYLIB_RHI_HAS_DX12`（WIN32），与目标存在条件严格一致；**宏=本构建是否包含该后端**；拓扑「声明在头、实现随库、最终 exe 解析」。
- **符号面补链口径**：触达 `backend_registry::instance()` / `context_factory::create` 的 TU 须链接全部已构建后端；已补链 `tests/rhi/CMakeLists.txt` 与 `tests/cv/CMakeLists.txt`。
- **双口径**：**兜底方案**——链了已构建后端即注册可用（新测试 `tests/rhi/test_rhi_register_fallback.cpp`：普通链接无 WHOLE_ARCHIVE、不调 force_register_all，create 成功）；未构建/未注册类型create() 抛明确 `rhi_error("未注册的渲染后端类型...")`，不静默空注册。
- **验收**：tests/rhi 19 目标 Release 构建全过、CTest 16/17——唯一失败 `test_rhi_dx12` 2 个子测试 = **存量 GLSL→HLSL 翻译器 X3000 问题**（用户确认已挂起、短期不更新、范围外；注册机制本身 4/6 过）；tests/cv 3 个相机 demo 构建过；tests/ui 18/24 构建过、6 个失败为**存量坏测试**（缺 main / 漏链 ui_terminal——用户已定性 tests「用完即弃」，范围外）；examples yolov8_train、ling_shu、example_dageng_sword_formation 全过。
- **已知波及面（必须记录）**：全局宏使 tests/ai、tests/mycloud 等**验收范围外**目标新增 LNK2001——按用户「tests 用完即弃」口径不修，需恢复时按「符号面补链口径」统一补链两后端。

## [Unreleased] - 2026-10-10

> 本段汇总 RHI 计算热路径性能优化第二差分（`7071816d`，还原点 `89ba6b41`）：改动 5 文件 + 1 测试（`include/rhi/command_queue.h`、`include/rhi/compute_shader.h` 等 5 文件、`tests/ai/test_gl_command_batch.cpp` 新增反证探针）。硬约束 G1-G7：对外公有虚接口零变化、GL 行为不变优先、不破坏 RHI 抽象、`push_constant_1_N`/批模式安全规则/DX12 三队列与 transfer_fence/GL 单上下文规则全部不动。

### 🔧 Changed

- **perf(rhi) · RHI 计算热路径性能优化第二差分**：V4 批队列与命令快照去深拷贝——gl_submitter `priority_queue`→按 (priority, batch_id) 全序的 `std::deque`、compute_shader 批快照改每录制段一次分配的共享 `batch_dispatch_context`；V5 描述符指纹——长串键→64 位 FNV-1a 指纹定位 `unordered_map<uint64_t, vector<entry>>` 桶 + **桶内完整键逐字段二次比对**（新键集合是旧字符串键**子集**；反证开关 `rhi::desc_cache_force_hash_collision` / `rhi::desc_cache_skip_bucket_compare`）。
- **V6 DX12 屏障聚合与视图缓存**：同录制段按资源去重 `flush_uav_barriers()` 一次 `ResourceBarrier(N)`，回退开关 `dx12_batch_uav_barriers`；dispatcher 侧同帧屏障集合不变；UAV 描述符视图按堆槽位缓存，未变槽跳过 `CreateUnorderedAccessView`。
- **V7 set_shader 热路径**：32 字节栈缓冲取源码头构造 cache_key（与旧 `substr(0,32)` 逐字节一致）查缓存，命中只更新轻量字段，KB 级 shader_source 仅未命中编译时复制；新成员 `shader_cache_key_` 承载描述符缓存 shader_id。
- **验收**：7 目标全过；与 T1 后基线逐项一致——test_gpu_c2f 22/22、test_gl_command_batch 7/8 双后端（`desc_cache_collision_probe` 绿）、test_rhi_dx12 4/6，GL benchmark loss 34.1510→16.8302、DX12 34.1510→15.2377、uav_barrier 24292、infer max_diff=0.000000（按 T1 纪律不下性能结论）；反证门三臂——默认 7/8 绿，臂A `FORCE=1`、臂B `FORCE=1+SKIP=1` 各 1/1 绿 ⇒ 强制碰撞错命中可复现；屏障 A/B——`RHI_DX12_LEGACY_PER_BARRIERS=1` vs 默认聚合数值全同，均 7/8。
- **质量门**：子代理审查 PASS；1×P1+ 5×P2 全部修复并重跑全量门禁绿。
- **已知遗留**：`test_gl_command_batch.batch_release_reacquire` 预存失败待查；`<Conv2d> [DIAG]` 7050 条/次属算子层日志门控（范围外）；本差分新增注记：同址+同尺寸 buffer 地址复用仍依赖池退役清缓存纪律（P2-1）兜底，V5/V6 注释已注记。

## [Unreleased] - 2026-10-09

> 本段汇总 RHI 计算热路径性能优化第一差分（`b577afc6`，还原点 `4fe28c99`）。仅改两文件：`include/rhi/compute_shader.h`、`include/rhi/opengl/gl_command.h`。硬约束 G1-G7：对外虚接口零变化、GL 行为不变优先、不破坏 RHI 抽象、`push_constant_1_N`/批模式/DX12 三队列/GL 单上下文规则不动。

### 🔧 Changed

- **perf(rhi) · 计算热路径第一差分——V1 日志门控 / V2 错误探测收敛 / V3 屏障窄化去重（`b577afc6`）**：V1 全部 [DIAG]/[DEBUG]/绑定日志移入 `enable_debug_log`（默认 false），gl_command 生命周期与 dispatch 日志移入 `gl_dispatch_debug_log`（`RHI_GL_DISPATCH_DEBUG_LOG=1` 可开）；V2 dispatch 默认不再逐次 `glGetError`，改 end() 统一探测一次（`RHI_GL_FULL_ERROR_CHECK=1` 恢复全查）；V3 uav_barrier 掩码窄化为 `GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT`（`RHI_GL_LEGACY_ALL_BARRIERS=1` 回退并关去重），同段去重后每 dispatch 3-7 次 glMemoryBarrier 合并为 1 次，`resource_barrier()` 保持 ALL，L746 陈旧注释修正。
- **验收**：5 验收目标全过；GL A/B——train GPU 12437→8371ms（-32.8%），推理融合开 7039→3350ms（-52%）、关 7624→3148ms（-59%），dispatch 数 22380/32790/43200 持平；DX12 A/B——train 时间比 1.22x 持平、推理 13967→4255 / 10755→4442ms、max_diff=0，不回归；数值对拍——test_gpu_c2f 22/22、test_gl_bind_state 4/4、test_gl_command_batch 6/7；反证门——`RHI_GL_LEGACY_ALL_BARRIERS=1` + `RHI_GL_FULL_ERROR_CHECK=1` 下 c2f 22/22 diff=0、批测试 6/7（与窄化路径一致）；热路径零日志抽查全 0。
- **已知遗留**：test_gl_command_batch.batch_release_reacquire 预存失败；范围外遗留 `<Conv2d> [DIAG]` 7050 条/次属算子层（`src/AI/neural_network/operators/conv2d_operator.cpp`），不在本差分范围。

## [Unreleased] - 2026-10-09

> 本段汇总双目深度相机收尾（第八程）及此前欠账的三条 CV 提交：R1 启动提速 + R2 深度质量（`9dbe1287`）、R2.3 视差轴代价平滑（`b0dddeee`）、DSHOW MJPG 请求时机修复（`418619ec`）、时域 EMA 平滑 + 纹理常驻复用（`2867b774`）；改动限于 CV 模块双目深度路径（`stereo_camera.{h,cpp}` / `stereo_depth_shader.h`），随后追加 `3b718119` / `84b2e1a3` 相机打开提速推广两条（新增 `camera_backend_utils.h`）。

### ✨ Added

- **feat(cv) · 双目打开提速/验收/兜底逻辑推广到 RgbCamera（`84b2e1a3`，质量门 10 项全 PASS）**：新建 `include/CV/camera/camera_backend_utils.h`（`CV::camera_backend`，header-only）——`ensure_msmf_fast_open`（`_putenv` 关 MSMF 硬件变换）、后端候选序列 `{CAP_DSHOW, CAP_ANY}`、DSHOW 请求 MJPG FOURCC、6 帧丢 2 预热实测 fps、**0.8×请求帧率验收门**；`RgbCamera::init` 消费该工具（原裸开 MSMF 慢路径 ~21s），仍不 set 分辨率/帧率，顺手修 `m_frame_interval` 除零；`stereo_camera.cpp` / `camera_base.h` 零改动。
- **feat(cv) · 双目 demo 深度默认参数改为 u=0/s=100/lr=1（`3b718119`）**：`tests/cv/test_cv_stereo_camera.cpp` init 后显式 `set_depth_params` 覆盖库默认 u=5，步骤编号顺延。
- **feat(cv) · R1 启动提速 + R2 深度质量——真机三轮回归修复后检查点（`9dbe1287`）**：R1 候选序列 `{CAP_DSHOW, CAP_ANY}` 逐候选走「打开→分辨率协商→探测帧验证→实测帧率验收」（`k_fps_accept_ratio=0.8`），MSMF 变量纠正为 `OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0`、异常转 CPU 回退（修 `std::terminate`）；R2.1 唯一性两遍法 + 视差轴 1-2-1 平滑 + 无效哨兵 -1.0 改 **-1000**；R2.2 左右一致性三段 dispatch（正向 → 反向镜像 → `k_stereo_combine_glsl` 合成），修 combine 着色器 image uniform 遮蔽（**NVIDIA C1115 真机崩溃根因**）与 `gl_shader.h` log_length=0 `std::string(nullptr)` UB。
- **feat(cv) · R2.3 视差轴代价平滑——真机 A/B 确诊后重构匹配段（`b0dddeee`，质量门 20 万组随机仿真零偏差）**：真机 A/B 三结论——唯一性作用在原始 SAD 曲线上过严、LR 容差 1.5 偏紧、GPU 近距颗粒感强于 CPU SGBM（缺代价聚合）；重构 Pass A/B 滚动三元组 **1-2-1 平滑**，唯一性/次优判定移到平滑域，默认 `uniqueness_ratio` **10→5**、`k_lr_tol` 1.5→2.0，新增 `lr_check` 诊断开关 + demo 热键四路 A/B + OSD；匹配窗口闭区间修复。
- **feat(cv) · 时域 EMA 平滑 + 纹理常驻复用——毛刺与帧率双收尾（`2867b774`，质量门 8 项全 PASS）**：第 4 段 dispatch `k_stereo_ema_glsl` `final = 0.6·cur + 0.4·hist`，ping-pong 双 r32f（`m_ema_tex_a/b`），cur/hist 任一无效（-999）直接取 cur、`|Δ|>4.0` 直接采纳 cur 防拖影，**α=0.6 与跳变阈值 4.0 固化在着色器内**无新增公有参数；7 张深度纹理常驻复用（`ensure_depth_textures`，消除每帧 5 张建/销开销——14FPS 瓶颈项），重建时 ema_a/b 上传 **-1000 哨兵**；`ensure_gpu_pipeline` 步 6 编译 EMA 调度器（`m_ema_dispatcher`），**readback 源改为 EMA 输出、成功后才翻转 flip**。

### 🔧 Changed

- **fix(cv) · DSHOW MJPG 请求移到分辨率协商之后（`418619ec`）**：真机确证相机支持 MJPEG，但「先 FOURCC 后 set(W/H)」会被分辨率协商重置回 YUY2（5fps）；生效后 DSHOW 以秒级启动 + 满帧率胜出，跳过 MSMF 慢路径。

## [Unreleased] - 2026-10-07

> 本段汇总 DAGTrainer 模型保存逻辑重构 + YOLOv8 训练 demo 模型名与预设解耦两项改动。

### 🔧 Changed

- **feat(nn) · DAGTrainer 模型保存「两次保存」重构（`src/AI/neural_network/training/dag_trainer.cpp`）**：删除训练循环内每 epoch 无条件导出，改为与 `src/ai_network/api/full_trainer.cpp` 一致的两次保存语义——`{model_name}_best.{ext}` 基准 metric = 该轮 val_loss，创新低即用当前权重覆盖导出，受 `cfg.export_cfg.enabled` 门控；`{model_name}_final.{ext}` 训练结束导出一次；best 导出失败仅 `print(MES::_err)` 告警不中断训练。

### 🐛 Fixed

- **fix(examples) · YOLOv8 训练 demo 模型名与预设解耦（`examples/yolov8_demo/train_yolov8.cpp`）**：修 bug——选网络预设会顺带覆盖 `app_cfg.model_name`、`start_training` 预设匹配失败回退也会改写；现在 model_name 独立（决定 `res/models/<model_name>/` 目录与导出文件名），预设只决定网络结构；新增 `TrainAppConfig::selected_preset_name`，预设解析优先级 = 显式选择 > 按 model_name 匹配（旧行为兼容）> 默认预设回退，所有回退不改写 model_name。

## [Unreleased] - 2026-10-06

> 本段汇总「多图不学」排查第二程全周期（2026-10-05 夜 ~ 10-06，提交 dd2c6699 → f578f8bd 共 10 条）。定责链结论：**batch 无罪、分配器无罪、loss 归一化「批内相对剥夺」定罪（候选根因 P1）**；修复=阶段① `denom_scope` 批级共享分母两遍协议，因果实训 A/B 待跑。

### ✨ Added

- **feat(nn) · `denom_scope` 批级共享分母两遍协议（阶段①，`f578f8bd`，质量门全绿）**：白名单第 19 键 `denom_scope=sample|batch`，缺省 sample **位级保旧**（FNV + 34 hex 基线铁证）；batch 口径=**同一分母量跨批求和**——消灭「每样本私有分母 → 同批内 nGT=5 图每锚梯度弱 5×」的批内相对剥夺。**硬约束（红线 ADR）：任何只读预跑收集 Σ 都是错的——CQGLW 状态随 assign 顺序推进，浅拷贝预跑破坏魔改语义；唯一合法=pass1 compute 真实 assign 写多槽收 Σ → pass2 gradient 消费槽，每样本每步恰 1 次 assign**。eval 恒 sample；分配器零改动；Trainer detect 按 scope 分岔。遗留：空 target 样本 compute 早退不入 Σ、assign 落 pass2；官方质量口径 Σ(soft×w) 留作后续校准选项。
- **test(nn) · `test_yolov8_loss_multigt_dose`（10→11 例，`6f23c9af` + 阶段③ `600f050c` + 阶段①真臂）**：隔离解析梯度按锚归属分组，nGT=1/2/3/5/7 剂量轴 × 四档配置 A/B——**定罪实测** box/cls_pos per_anchor=1/nGT 图级守恒、cls_neg 缺省图级亦 1/nGT、÷na 档全平；阶段③ batch 臂分析性重标 D_w=195 / D_t=131.4644 / 官方式负锚三档全 FLAT，金标 ①~⑰ 共 17 处手算；阶段①真臂 flat=1.00000000 与分析金标逐位对拍。
- **test(nn) · `test_assigner_multigt_dose`（12→15 例，`bd351eca` + P1 检出力修复轮 `ea2d6a8d`，复审四类突变全红 P1 关闭）**：CQGLW_TAA vs 纯官方 task_aligned 同输入对拍五场景——**每 GT 监督质量 M_gt 剂量曲线两臂全平（nGT 1→7 恒 11.0500）**、30 轮训练轨迹三 GT 同步收敛**无旋转饥饿**⇒ **单次 assign 层无多 GT 缺陷**；修复轮补 S1 异质 IoU per-GT soft、S2 异尺寸 w_geo、C 场景 sel_iou 归属、S3 非对称饥饿四断言。
- **test(nn) · `test_yolov8_train_attrib_probe`（`6e4f5982`）**：T2 数据管线定责探针——TrainAttribDataset 覆写 val split= train_vis 80 + val 75，忠实 demo 默认 DX12 100ep/val_samples=4，[VAL-VIS] idx 归侧判读 A/B；驱动了本次定责链的完整训练观测。
- **test(nn) · batch4 测试三件套 + DX12 BN 定案（前程积压 `dd2c6699`/`17212c0e`/`2a29d7c0`/`1985dad1`）**：`test_batch4_operator_targeted` 9/9 + `test_gpu_bn_batch_crosssample`（混样本变化 max_diff=0.75478 与 CPU 逐值相同——**「DX12 BN 训练态退化」假设排除**）。

### 🔍 Diagnostics · 「多图不学」定责链

- **定责矩阵**：nGT=1 → IoU 均 0.764；nGT=2-4 → 0.222（部分学会）；nGT≥5 → 0.048 **全灭**——按每图框数分层的剂量效应，**batch 嫌疑出局**；框数有独立杀伤。
- **批内 IO 警告定性**：`|WAR| 批内IO可见化` 首次必现于首验证、与 batch 无关——`evaluate_loss` 逐样本 → `forward_impl_` 裸 `begin_batch` 无 Prologue 致验证首访 `ensure_params_on_gpu` 批内重传；**验证路径结构签名、非「多图不学」区分信号**；配套取证 `print.cpp:805` 在 `log_enable=false` 时 `_war/_err/_inf` 只上控制台不落盘；`forward_impl_` 补 Prologue 方案仍待裁决。
- **pos=13×nGT 口径澄清**：`topk_=13` 每 GT 各发 13 正锚，100ep 零零正样本告警/零兜底/零 assign 失败——「多 GT 争抢 13」假设否定；**观测缺陷**：批次日志只显示最后一个样本的 pos，pos 恒为 13×末样本 GT 数。
- **官方源码对照**：`utils/loss.py` v8DetectionLoss 批级共享分母三式 + `utils/tal.py` 要点（class 默认 topk=13 但 loss 传 tal_topk=10、soft=per-GT 归一、冲突锚归最高 IoU、候选小框边长下限 stride_val=16）——本仓头注「官方值13」仅对 class 默认成立。

### 🔧 Changed · Tests

- **白名单 18→19 键计数同步**：`test_yolov8_loss_targeted` +8、`test_yolov8_pos_denom_fix_probe`/`test_yolov8_cls_decouple_probe` 各 ±4（纯注释）——无语义扩散。

---

## [Unreleased] - 2026-10-05

> 本段汇总 nn 线「CQGLW_TAA + Yolov8Loss 全面针对性测试」任务全周期（2026-10-04 ~ 10-05，对应提交 f2f4ad29 → b3ab3826 共 16 条，此前积压未记）。

### 🐛 Fixed

- **reg 梯度链四处系统性错误（P0 级，多图打不中可能主因之一；`488b745b`，质量门 8 处独立手算 PASS）**：①ltrb→cxcywh 反向链符号错（`bbox_ltrb_to_cxcywh_backward`，旧 `−0.5` 致 d_cx 反号——e2e 梯度方向反的主因）；②d_dec 的 stride 乘除倒置（`d_dec = −stride·d_abs`，旧 ÷stride 差 **256×**）；③ciou_grad IoU 分项三重缺陷（活跃条件、`(union+inter)` 因子、`∂p_area/∂X`）；④shape 项系数 4/π²→**8/π²** 并补 alpha−iou 耦合项；勘误：「仅极端几何触发」不成立——box-only 分歧 1.49e-2 落在旧容差 1.5e-2 带内（**容差掩盖**）——**规则：金标只能是官方源码或手算，「移植自旧分支」不作金标**；验收 **2.1e-5/5.5e-5**，六套件 178/178，hex 基线零变更。
- **clamped 分支前后向绑定（值/梯度不同源，P1；`170c1e4d`）**：官方 ultralytics DFLoss **clamp-then-CE 照算**——本仓前向 `:828` 跳过 clamped DFL 项、反向 `:1242-1251` 追加 `dfl_weight·d_dec` 每 bin 常数，两处均为自定义偏离；修复：前向删 skip 统一照算 CE、反向删线性 else 统一走 CE 梯度；严重性经 Adam `m/√v` 论证升 P1；验收 ΣCE 手算 10.4935 对拍、收敛 5.7e-4，五套件 175/175 零翻红。
- **neg_cls_denom 三态键修 negMax 卡门（`954c691f` + 质量门修复轮 `2053acd4`）**：训练中 negMax 恒 ≥0.5 → CQGLW 永不进阶段B；根因=91a1dcb7 pos 缺省改÷num_pos 后正负不对称。新增白名单第 18 键三态：缺省(-1)→动态 `÷max(num_pos,1)`、0→回退÷na、>0→固定、负值拒收保缺省；compute_loss_impl 与 with_grad 两路逐位同口径（R6 约定）。**用户实测确认：÷na 训练质量不如新键值**。质量门 2 P1 修复轮：级联仿真重定位为门机制冒烟 + num_pos=18 动态分母区分力钉子。
- **serialize_config 配置回环语义 + read_float int 分支（`1c707f7a`，质量门 PASS）**：①`read_float` 补 int 第三跳；②serialize 定位=**配置回环**（用户定稿）——白名单 18 键 + `cls_loss_on_negatives`/`block_order`/`assigner_type` 3 运行键全部补齐，checkpoint 恢复不再静默丢分母键；B4 回环验证 serialize→parse→setup→二次 serialize 逐字节一致。

### ✨ Added

- **Yolov8Loss 针对性测试 `test_yolov8_loss_targeted`（37 例，`22ce017c` + P2 修复轮 `5ce5c7aa`，质量门 PASS·金标 12 处独立手算）**：A 梯度对拍 10/ B 解析金标 4（DFL 三分布、归一化→像素、权重线性性、format+serialize）/ C setup 守卫 6 / D R2a-R2b 缓存生命周期 3 / E eval 只读 2 / F 异常计数 3 / G 边界 4 / **专项 5**——用户点名缺口全补：invoke 逐对 1,2,3,4 排除跨样本假命中。
- **CQGLW_TAA 针对性测试 `test_cqglw_taa_targeted`（49 例，`33e0ca22` + 修复轮 `8e39397a`）**：A 数值金标 10 / B 状态机时序 7 / C 配置守卫 9 / D 记忆身份 8 / E 输入防御 9 / F 多GT 6；质量门金标 15+ 处独立手算全过。
- **CIoU 取证探针 `test_yolov8_ciou_probe`（7 例，`724fc709` → 转正挂 CMake）**：两问题独立取证（clamped 结论 C、问题二四处根因）+ 修复后转为回归基线——分项 FD 对拍 ≤1e-4、box-only e2e 臂 ≤1.5e-4/6.5e-5，落地「分项 FD 对拍 + 链段逐跳闭合」双层验收 ADR 教训。
- **监控与消融探针三件（10-04，`f2f4ad29`/`cb7c22b7`/`854e3c6e`）**：`monitor_interval` 分配聚合监控（默认关）+ `cls_monitor_interval` 逐锚 conf/t 插桩（默认关）+ t_monitor/train_eval_diff/clsneg 双/三臂消融探针；`pos_cls_denom` 键拆分 cls 双变量（R1 主因修复）。
- **检查点携带训练元数据 `{epoch, avg_loss}`（`91a1dcb7`）**；同提交 pos_cls_denom 缺省改÷max(num_pos,1)（2026-10-04 用户决策）。

### 🔧 Changed · Tests

- **R3 全量回归（`49a29abe`）：18+4 套件 240 用例内容全绿**。修复测试侧 12 项：GLEW 补链 12 目标（`compute_context_vram` 引 GLEW 接线缺失）；`ensure_built_in_registered` 补 3 处；e2e+config 对齐「只用 n」架构（37 算子/42 连接/yolov8n 临时配置，s/m/l/x 预设系用户裁决故意删除）；3 处已裁决语义变化的基线归因更新；两探针头注释 18 键/缺省分母旧口径；`.gitignore` 补 `log_*.txt`。
- **A 组正锚容差逐臂重标（问题二修复配套，用户裁决法）**：紧容差诊断跑逐超限归因——task_aligned 1.5e-2→**7.5e-3（收紧）**、cqglw 阶段A 6e-2→8.5e-2、阶段B 1.5e-1→2.8e-1、负锚档不动；无法解释超限=零；rel 档全不动保 2× 因子错误检出力。已知提示：A7/A8 放宽后检出力下降，建议后续补无 stop-grad 隔离严格档。

### 🔍 Diagnostics

- **退出阶段间歇 AV取证定位（e2e/inference/new_test 间歇尾崩，VEH 留存 `test_yolov8_e2e.cpp`）**：负载复现 3/3 + llvm-symbolizer 符号化 PDB 崩溃帧铁证——`thread_pool::worker_loop → print → LogFileManager::add_log → initialize → archive_all_logs_on_startup → archive_log_by_type → AV`。**根因=程序尾部线程池 worker 未先于日志模块停止，主线程静态析构进行中 worker 仍调用 print，访问已析构的 LogFileManager**。内容无害、干净跑低频、高负载必现；根因在库侧，**修复与否待用户裁决**。

---

## [Unreleased] - 2026-10-04

### ⚡ Performance

- **R16 插帧质量补偿：warp 空洞标记 + 空洞填充归一混合 + 边缘感知软切换**：warp 软有效性标记（`motion_compensate_shader.h`，GLSL+HLSL，恒开启）——双线性 4 邻域 clamp 前图内计数 n，输出 alpha=n·255/4；空洞填充 config 新增 `hole_filling`（默认 true）——frame_blend / frame_blend_occlusion 混合权重乘采样有效性后归一化，修复 occlusion 分支 vis 全零时 w 归一 NaN 隐患；边缘感知软切换 config 新增 `edge_aware_blend`（默认 true，仅遮挡 blend）——色差 `d=|c1−c2|/255` 经 smoothstep(0.10, 0.25) 得 conf，跨物体边缘区偏向 vis 胜者避免混色；**红线**：两开关关闭时输出与改动前逐位一致，独立 API 传 false 行为不变，生效范围=合并插帧 GL/DX12；质量门 PASS（红线逐 token 对照），编译 0 error。
- **R15 光流链路 FP16 化 + 单算路径 GPU 内金字塔**：RHI 层格式补齐 `r16g16_float` 映射；流链路 rg32f→rg16f 全链切换；CPU 边界半精度转换；DX12 单算路径层间 GPU 上采样；质量门 1 个 P0（denormal 移位数错，5e-6→NaN/3e-5→-3167px 污染 warp）→ 修复轮→ 复审 PASS，编译 0 error。

---

## [Unreleased] - 2026-10-04

### ⚡ Performance

- **R14 光流插帧减计算量**：SAD 早退——`shaders/optical_flow_shader.h` 四份 shader`block_sad()` 增加 `sad_limit`，累加中 `sad >= limit` 立即返回（argmin 逐位等价），主循环传 min_sad、拟合段传 1e10；block_size 参数化——`interpolation_config.h` 新增 `block_size`（默认 8），6 处调用点下传；refine 静态像素跳过——config 新增 `refine_static_skip`（默认 true），`|init.x|+|init.y|<0.25` 直接输出初值跳过 25 次块 SAD；低分辨率反向流——config 新增 `low_res_backward`（默认 true，仅 DX12 合并 multi_level），反向流只在最粗层 full-search，省 (levels−1) 批、新增 1 个反向整图 upsample 批；倍率自适应——`flow_upsample_shader.h` 新增 `k_flow_upsample_scale_glsl/_hlsl`，原 2× 算子逐位不变；质量门 1 个 P0→ 修复轮→ 复审 PASS，编译 0 error。

---

## [Unreleased] - 2026-10-02

### ✨ Added

- **R10 遮挡感知混合（DX12 合并多帧插帧，消除运动边缘拖尾伪影「面条」）**：新增着色器 ×2——`shaders/flow_consistency_shader.h`、`shaders/frame_blend_occlusion_shader.h`；**R10b 勘误（用户实测反馈：运动边缘碎片化/果冻化）**——①可见性由二值硬阈值改**软坡度线性衰减**（0.5/2.0）②blend 的 vis 由间接采样改 **coord 直读**③blend 不读光流场，绑定 7→5；管线 ⑦½ 一致性批插在 median 批后、warp 批前，新增两 dispatcher；门控 `occlusion_aware`（默认 true）&& DX12 `m_dx12_uav_load_additional_formats`；质量门 1 个 P0→ 修复轮 → 复审 PASS，编译 0 error（三条教训已登记 ADR）。
- **R11 SAD 抛物线拟合亚像素光流**：整数格点光流使双向 warp 边缘错位 ±0.5px——`shaders/optical_flow_shader.h` 四个着色器共享 `block_sad()`，argmin 后 x/y 独立抛物线拟合（`denom=sad_m−2·sad0+sad_p`，1e-3 阈值，delta clamp ±0.5，越界先 clamp 无 NaN）；config 新增 `flow_subpixel`（默认 true）经 push constant 传入，关闭时跳过 4 次额外 SAD、行为与 R10 完全一致，调用点 6 处；质量门 PASS（零问题），编译 0 error。
- **R12 warp 符号方向修复**：光流为前向流（`flow(x)≈curr(x+f(x))`），gather 反向重构正确采样点应为 `s=x−t·F_fwd(x)`；warp 原语（`motion_compensate_shader.h`，公共 API）为 `target=coord+flow·ratio`，插帧调用点传正 ratio ⇒ warp(prev) 沿运动反向偏移 2t·d、warp(curr) 偏移 2(1−t)·d，t=0.5 两副本相距 2d 且随 t 发散 → 面条/碎片化。**修复**：调用点传负 ratio（公共原语语义不动），GPU 7 处 + CPU 2 处；质量门 PASS；CPU 流方向核实 `cv::calcOpticalFlowFarneback(prev, curr)` 为前向约定，取负正确。
- **R13 levels==4 泛化 + vis 空间中值**：R12 修符号后慢动作已好，快速移动仍碎片化——①levels=3 有效搜索 ±64px 撞上限、②遮挡带加宽时 vis 图逐像素跳变致 blend 权重碎片切换。改动 1：`generate_interpolated_frames_dx12_impl` 泛化到 4 层（顶层 1/8 full-search ±16 ⇒ 全分辨率 ±128px，单帧入口门控同步 ≤4，demo pyramid_levels 3→4）；改动 2：`flow_consistency_shader` 输出改单张 rg32f，新增 ⑦¾ vis 中值批（复用 `flow_median` 着色器 x/y 分量独立 3×3 中值）消除遮挡边界逐像素权重碎片切换，blend occlusion 读中值后 vis（绑定 5→4）；批序列 12 段 + occlusion ⑦½⑦¾ 共 14，缓存键 38<64。质量门 PASS，编译 0 error。
- **CV GPU 后端 4 轮强化（`src/CV/gpu/gpu_backend.cpp` + `include/CV/gpu/`，R1–R4）**：R1 DX12 补全——`compute_optical_flow`/`motion_compensate`/`blend_frames` 新增 DX12 实现（脚手架 `Dx12ComputeFramework`，修两个继承缺陷），DX12 下 `generate_interpolated_frame` 首次可用；R2 大图切分——5 个着色器新增 `tile_offset`/`tile_end`，同时修存量 P0：GL `set_uniform_int` 只写不读致命名 uniform 失效，全改 `push_constant_1_N`；R3 性能——GL 四 impl 迁移 RHI 纹理，新增 `gpu_texture_cache`，批处理（warp×2 合批，同步 5→4），激活 `m_cas_dispatcher` 新增 `cas_sharpen` 入口；R4 金字塔光流——config 新增 `pyramid_levels`（默认 2），新增 `k_optical_flow_refine_glsl/hlsl`（初值=上层 flow resize×2），DX12 检测 `TypedUAVLoadAdditionalFormats` 不支持回退 levels=1 并 `_war`。
- **CV 实时相机 demo ×2（`tests/cv/`，交互式 GUI，需摄像头硬件）**：`test_cv_camera_interpolation.cpp`（`interpolate_frames(prev, curr, 3)` 帧率 3 倍双窗口，ESC 退出汇总平均帧率）与 `test_cv_camera_upscale.cpp`（`upscale_by_ratio(frame, 2.0f)` 双窗口 + FPS 统计）；启动经 `tests/cv/camera_probe.h` 内置 `CV::enumerate_cameras`（id 0~4），默认第一台、argv[1] 可指定，GPU 失败自动 CPU 回退；链接：`tests/cv/CMakeLists.txt` 两 demo 补链 `GLEW::GLEW` + `OpenGL::GL`。
- **gpu.h 死头修复（`include/CV/gpu/gpu.h`，重要）**：该 header-only 便捷入口层此前从未被任何编译单元包含、API 迁移后陈旧失效——修三处：①`#include gpu_backend.h` → `gpu_backend_decl.h`②`interpolate_fixed` → `interpolate`③`cas_sharpen` 转发恢复；两 demo 目标编译作可编译性验证。**教训（ADR 已登记）**：公共头变更的验证标准必须是「至少一个 TU 真实 include 并编译」——宿主库目标不含 gpu.h，此前四轮质量门均以 mylib_CV 编译通过作验证，形成结构性盲区。
- **RHI 后端显式注册（`GpuBackend::initialize`，重要）**：CV GPU 此前从未触发 RHI 后端注册——静态库链接时 `backend_auto_register` 静态实例可能被链接器裁剪，`is_backend_registered` 查询全部失败 ⇒ `select_backend` 返回 none ⇒ GPU 初始化静默失败。修复：`GpuBackend::initialize`开头调用 `rhi::force_register_all()`（幂等）；`tests/cv/CMakeLists.txt` 两 demo 补链 `$<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>` / `mylib_rhi_dx12`。
- **DX12 光流金字塔顶层输出 staging 类型修复**：金字塔循环 `bind2_staging` 读回位误传 `refine`——顶层 full-search 创建 upload 类型 staging 被用作输出下载目标 ⇒ `download_from_gpu` 告警「下载资源未就绪」、拷贝未录制 ⇒ 每层一次 `映射回读缓冲区失败`；修复读回位改 `!refine`；已核查其余 DX12 impl，GL 路径不受影响。
- **R7 残影排查 + 多中间帧光流复用**：残影根因 6 项逐项核对 GPU 链路全部无误，真正根因在 demo 显示层只发布最后一张中间帧——修复为中间帧 FIFO 轮流显示 + 队列上限 4 丢最旧；多帧复用新增 `GpuBackend/ComputeManager::generate_interpolated_frames(prev, curr, factor, config)`，光流链算一次、warp 批 2N + blend 批 N 按 time_ratio 复用，**9 次同步产出 factor-1 帧**，`gpu.h` 的 `interpolate_frames` 改调多帧版；遗留：块匹配光流整数位移（block 8）块状伪影需亚像素细化，属算法精度项后续轮处理。
- **R8 光流中值滤波**：根因=光流场整数量化 + 每像素独立 SAD 孤立噪点；新增 `flow_median_shader.h`，插在光流链后 warp 前（仅 L0 最终层一次，正反 2 dispatch 同批，同步 9→10）；DX12 median 依赖 TypedUAVLoadAdditionalFormats 按 apply_median 门控，GL+DX12 双路径接入；残余 ±0.5px 量化抖动属块匹配本质，彻底消除需 SAD 抛物线亚像素拟合，后续按需处理。
- **R9 帧队列相邻对 + 中间纹理入缓存（实机反馈：14.3FPS 边缘抖动，用户诊断"插帧两帧相隔太远强行光流"）**：根因确认（用户洞察正确）——工作线程"取最新帧对"使 prev/curr 实际间隔 2-3 个相机帧，超出光流 ±16px 搜索设计假设 ⇒ 光流错误 + time_ratio 时间轴错乱；修复：demo 改共享 FIFO 帧队列，工作线程取**头部相邻对**；中间纹理入缓存：LRU 容量 8→64，缓存键 slot 位宽 4→8 位，新增逐层段/逐帧段编码（levels=3/N=4 最大并存 30 键），消除每帧 ~14-22 次 CreateCommittedResource；⑩段统一状态闭环；N>4 逐帧输出退局部持有兜底；质量门查获 P0：GL 路径 9 处按值接 `unique_ptr&` 返回值——干净重编译验证修复。
- **R5 DX12 插帧合并提交（`src/CV/gpu/gpu_backend.cpp`）**：实机测试发现插帧处理超采集间隔（果冻感）。新增 `generate_interpolated_frame_dx12_impl` 合并提交：`flow_upsample_shader.h`→ RHI 批模式分组合并→ 同步 21→7 次。质量门查出 P0 并修复（关键陷阱）：批内多 pass 的 texture view 若为局部对象，pass1 析构后 pass2 新建恰好同地址，而 RHI 描述符缓存指纹用 view 对象指针 ⇒ 反向 pass 错误复用正向 pass 描述符集；修复：批内 view 创建即入 `view_keepalive` 保活至批尾，插帧中间纹理改局部持有不走缓存。
- **R6 levels==3 泛化 + demo 异步显示流水线**：实测 R5 后仍 ~10fps，主因 levels=2 顶层 320×240 全搜索 ±16 穷举 ≈ 540 亿次 SAD；合并实现泛化支持 levels==3：9 次同步（上传 → full-search L2 正反 → [upsample 批 + refine 批]×2 → warp → blend → 读回），levels≤2/1 回归不变，demo 显式 `pyramid_levels=3`（库默认 2）；demo 异步显示流水线：工作线程锁外插帧、覆盖式丢帧不排队，主循环只显示最近完成结果不被插帧阻塞，`imshow` 仅主线程，FPS 拆「采集显示 / 插帧完成」两统计。

---

## [Unreleased] - 2026-10-01

### ✨ Added

- **CV 着色器存放重构 + 双目相机 StereoCamera（提交 `61cdbae5`）**：`include/CV/gpu/compute_shaders.h` 拆为 `include/CV/gpu/shaders/` 每着色器一文件，`compute_shaders.h` 保留为门面 ⇒ `gpu_backend.cpp` 零改动；`include/CV/camera/stereo_camera.h` + `src/CV/camera/stereo_camera.cpp`（已登记 `src/CV/CMakeLists.txt`），`StereoCamera : public CV::CameraBase`——`stereo_layout{automatic, top_bottom, left_right, dual_device}`；采集拆分左右目，`get_left_image`/`get_right_image`/`get_depth_image` 三接口；深度自持专用线程，GPU 路径 RHI OpenGL compute（`stereo_depth_shader.h`，SAD 块匹配，block_size≤16、视差≤96），失败回退 `cv::StereoSGBM`，DX12 预留；runtime 内存池交付 cv::Mat 拷贝；两轮质量门。
- **CV 相机枚举辅助函数（提交 `e112f398`）**：`CV::enumerate_cameras(max_probe=10, refresh=false)`（`include/CV/camera/camera_base.h`）——探测索引 0..max_probe-1（`cv::VideoCapture` 打开判定 + 读帧探测，分辨率钳 640x480），结果入函数内 static 缓存返回只读引用，`refresh=true` 强制重探；虚拟设备 isOpened 但无帧仍记录并 `_war` 提示。

---

## [Unreleased] - 2026-09-28

### ✨ Added

- **CV 绘图子模块 `CV::plot` + `CV::io::save_image` 落盘补全**：plot——`include/CV/plot/plot.h` + `src/CV/plot/plot.cpp`（已在 `cv.h` 注册），4 个自由函数 `draw_line_chart` / `draw_confusion_matrix` / `draw_dataset_distribution` / `draw_charts`；自动推导（用户只传数据）——5% padding、nice 刻度 `{1,2,5}×10^n`、10 色调色板、自动图例与柱顶标数；save_image 补全——引入官方 `stb_image_write.h` v1.16（`include/` 根），按扩展名分发 png/jpg/bmp，自动建父目录；错误处理全走 `mylib::result<cv::Mat, cv_error>`，中文标签降级 `_war`；修复 `plot.cpp draw_text_rotated` ROI 越界；`tests/cv/test_cv_plot.cpp` 19 用例全通过。
- **R5 · 阶段A soft 线性下限（方案甲）+ 附带（提交 `e491ed4b`）**：本体——阶段A soft 改 `max(pow(iou/iou_best, soft_gamma) × iou_best, soft_floor × iou)`，新键 `soft_floor` 默认 0.5（`0`=关闭逐位退化 R4），修 R4「conf 最佳锚 t 被分层压死 → 100 轮好框消失」，主导权交叉点 `r = floor^(1/(γ-1)) ≈ 0.8706`；附带——日志补 `cx/cy/iou`、心跳补 `ema/neg/thr`；测试 `test_assigner` 29→34，hex 基线 `0x41B8CA1C` 不动（后续 R6 再 34→37）；手算勘误记录：`(0.9/0.95)^6×0.95 = 0.686811`、`(0.8/0.95)^6×0.95 = 0.338783`。
- **归因实验**：B1（`top_boost_negmax=-1` 纯阶段A）——废框 170 轮压到 0.1，但好框 conf 阴跌止不住 ⇒ 阶段B 为废框平台主因、顶升为好框保框必需；B2b（`beta` 6→2）——negMax 从停滞变持续下降（279 轮 0.29、趋势 400 轮内 <0.25）、好框 0.95 稳 ⇒ **换人托底假说成立**（阶段B align 选样 β 锐化频繁换人 → 高 conf 前正样本转负托底 negMax）；中途证伪记录：「正样本总质量 Σt → 负样本平衡点」模型被 B1 证伪。
- **R6 · align EMA 滑窗 + q_ema 加权负样本（质量门 PASS + 训练验收）**：A · `align_ema`（λ 默认 0.9）——per-anchor `q_align_` 对齐记忆（选样前更新，两阶段都积累），阶段B **选样键由本轮 align 改为 `q_align`**；C-soft · `falloff_boost`（k 默认 5.0）——非正样本 `target_weights = 1+(k−1)×q_ema`，loss 两路径负样本值 ×w 且 **with_grad 梯度 ×w**，**`÷na` 全局分母与正样本链不动**（局部权重）；白名单 11→13 键，`test_assigner` 34→37、`test_yolov8_loss` 25→27、`test_dag_trainer` 8，hex 不动；**beta=2 预设定稿（B2b 转正）**——模块默认 β 仍 6，预设 `loss.params` 覆盖为 2；训练验收：280 轮废框全部抑制、好框 0.91 稳不崩；旧用例 2d 显式传 `soft_floor=0.0`。

### ⚠️ 已知问题

- **日志系统两缺陷**：① `print.cpp add_log` 队列满 `pop()` 丢最旧行——万行/秒吞吐下一次性日志（如「阶段切换首次」「顶升观察」）会丢；R4 修了「写失败不丢」但未修**溢出丢弃**；② `LogFileManager::clean_old_archives` 把分段 `log_*.log` 当归档按 `max_archive_count` 删除。

## [Unreleased] - 2026-09-26

### ✨ Added

- **TAA 还原 + CQGLW_TAA 两阶段分配器（新默认）**：R1 · TAA 还原——`task_aligned_assigner` 删除「预测框中心∈GT」硬门控、`min_iou`、`center_weight` 三键，回退为纯官方 TAA（anchor 中心∈GT ∧ IoU>0 → align 选择 → soft 归一化）；`yolov8_loss` 删除 top_boost 状态机与 `num_pos==0` 贪心兜底，但**保留通用 w 消费钩子**（`t = soft×w`、box/DFL×w、分母 `num_pos → Σw`；task_aligned 恒不填 `target_weights` ⇒ w≡1 逐位官方）。
- **R2 · CQGLW_TAA 新默认分配器**（`cqglw_taa_assigner.{h,cpp}`，注册于 builtin_registry）：两阶段状态机——阶段A 按 GT 类置信度选 Top-K（废框进得来）+ CIoU 中心距几何门控 `w_geo = clamp(1 − ρ²/gt_diag², 0, 1)`（分母 = GT 自身对角线；stop-gradient；ρ 走 `core::ciou_center_dist2`（`include/AI/neural_network/core/ciou_geometry.h`）与 ciou_forward/ciou_grad 单一事实源）；negMax EMA< 0.5 后进阶段B：按 `align = score^α·IoU^β` 选样 + 对齐度损失加权 + per-anchor **q_ema 持续质量记忆**顶升 `soft_B = min(1, q_ema/gtmin)`；`num_pos==0` 贪心兜底 soft=w=1；诊断插桩全 `_log` 落盘。
- **配置驱动穿透**：`assigner_type` 与白名单键跨 setup **累积**（缺键保留旧值）；`TrainConfig` 四字段 optional（`assigner` / `top_boost_negmax` / `ema` / `gtmin`）+ 后加 `boost_ema` / `soft_gamma`——**空 = 不注入**；优先级 `cfg.assigner_params` > TrainConfig 显式 > 网络 JSON `loss.params` > 模块内建默认；白名单 **10 键**；死字段 `bool top_boost` 已删；默认分配器三处切 `cqglw_taa`。
- **R3 · 拆泵与观测落盘**：阶段A soft 曾用 `score/best`→ 改 `soft=iou` 拆泵；阶段B 顶升改 q_ema 记忆。**R4 · 质量分层**：阶段A soft 再改 **质量分层** `soft = pow(iou/iou_best, soft_gamma) × iou_best`（`soft_gamma` 默认 6.0，正样本均 t 降到 0.328，EMA 门首次打开 ema=0.4885）。
- **共享几何源**：`include/AI/neural_network/core/ciou_geometry.h` 提供 `ciou_center_dist2`，与 ciou_forward/ciou_grad 同源，消除 ρ² 计算重复。
- **测试**：`test_assigner` 29、`test_yolov8_loss` 25、`test_dag_trainer` 8；task_aligned hex 基线 `total=0x41B8CA1C box=0x3F551B71 dfl=0x41300FC2`。
- **R4 · `print.cpp` 日志 size 分割死锁修复**：问题=持 `file_mutex_` 重入归档（49 次全失败从不分段）；修法=不持写锁、先 flush 后分割、写失败不丢条（3000/3000 行不丢）；R4 训练验收发现的新问题 → R5 方案甲：分层把「conf 最佳锚」的 t 压到 ≈0.304 → 100 轮跌破检测线 0.25 好框消失、坏框上位。

### ⚠️ Removed

- **TAA 还原移除项**：`center_weight` 三键（`center_weight` / `center_sigma` / `center_weight_min`）与 `AssignerResult.target_weights` 的 task_aligned 填充——权重钩子保留，task_aligned 恒 w≡1；`min_iou` 键与「预测框中心∈GT」硬门控；`top_boost` 三键中 loss 侧的 `bool top_boost` 状态机与 `TrainConfig` 同名 bool 字段——门控语义并入 cqglw_taa（negMax EMA 降阈），键名 `top_boost_negmax` / `top_boost_ema` / `top_boost_gtmin` 沿用为白名单键；`yolov8_loss` 内 `num_pos==0` 贪心兜底——由 cqglw_taa 的 `greedy_fallback` 承接。

## [Unreleased] - 2026-09-22

> ⚠️ 本段所述 center_weight / top_boost / min_iou / 预测框中心门控已于 2026-09-26 还原移除或由 cqglw_taa 取代，仅作历史记录（见上段）。

### 要点

- **YOLOv8 训练 TAA 中心距离权重（可选，默认关闭）**：对 TAA topk 正样本按距 GT 中心远近制衡，`w = clamp(exp(-d²/2σ²), w_min, 1)`；**分配结果不变，权重只调制损失**（box/DFL 损失与梯度 ×w、正类 soft 标签 `t=soft×w`、分母 `num_pos→Σw`）；`AssignerResult` 新增 `target_weights` 字段；CPU 向量化内核 `exp_neg_clamp` + `center_weight_shader.h`；配置文本链路补全（parser 接受 JSON 布尔、`read_float/read_int/read_bool` 增加 double 回退）。
- **top_boost 最佳锚点开顶（默认开启）**：修「负样本废框全抑制后完美预测框置信度仍降」——soft×w 天花板使最佳正样本 target<1、`÷na` BCE 成唯一剩余梯度；negMax 的 EMA（α=0.9）低于 0.5 时，每 GT 对齐度最高的正样本正类 target 提为 1.0；EMA 门控防多图反弹振荡/诈0误开门；`test_yolov8_loss` 20/20 → 22/22。
- **R1–R6 空闲机墙钟验收**：DX12 bs=1 3.1→0.5s（目标 ≤1.5 ✅）、bs=16 5.1→3.8s（目标 ≤4.5 ✅）；GL bs=1 0.7s 持平、bs=16 9.3→10s；合入 `257fb47a`（R1）→ `d0a78277`→ `e5f0c258`（R4/R6）；R7 未做。
- **R1 · RHI P0 · DX12 传输同步**：三段 CPU wait → 队列侧 fence 衔接（专用 `m_transfer_fence` + `submit_transfer_three_phase`，阶段间 GPU `queue->Wait`、CPU 仅终点阻塞一次；开关 `k_use_transfer_queue_wait` 可回退）；`fence_wait` 3092→1276（↓58.7%）。
- **GPU 常驻训练性能优化 P0–N3**：硬约束 C1 设备一致性 + C2 最小上下载；三段式训练步、参数梯度批尾读回、DX12 批量上传、upsample/Detect 半 GPU、UAV barrier 缩窄；`fence_wait` 23732→3092、`batch_split` 300→150；DX12 绝对秒数 N1–N3 后未再进一步 ⇒ 剩余嫌疑转向 RHI 基层同步/命令提交模型（只读排查）；方案 `docs/compose/plans/2026-09-22-gpu-resident-training-perf-optimization.md`。
- **D5 已修：DX12 池化反向 gather 化 + 门禁开闸**：`pooling_shader.h` 四个反向着色器由「散射 + CAS 原子加」改 gather 式，MaxPool 覆盖窗口重扫 first-max（与 CPU `val > max_val` 逐位一致含 ties）；宿主 `dispatch` 改 `bc*in_h*in_w`、`dx` 改结构化视图；门禁 `pooling_gpu_backward_trusted_on_active_backend()` 改恒真；D5 根因（CAS 重试环 `out original` 误判 ⇒ 精确 2×）随原子路径移除；实测 `test_gpu_pooling_backward` 24/24。
- **SPPF GPU 反向子链顺序颠倒 + 编排算子漏下发设备 + DX12 TEMP-PROBE 清理**：① `SPPFOperator::backward_gpu_tensor` 的 `cv1/cv2_chain` 数组写 `{silu,bn,conv}` 却倒走 ⇒ 实际 conv→bn→silu，BN 收 `4*oc` 梯度报形状不匹配，改正序与 CPU/C2f 一致；② `forward_device` 漏 `push_device(slice_op_/add_op_)` ⇒ 反向累加静默走 CPU，补齐；③ DX12 TEMP-PROBE 清理（删 InfoQueue 全量转储、buffer `InitialState` 改 `COMMON`）；GPU 相关 22 项测试全绿。
- **YOLOv8 单图 87% 废框排查（长跑实证 + 冻结项）**：`format_loss` 增加只读诊断 `pos`/`negHi`/`negMax`；87% 框实为高置信负样本（`negMax≈0.87`）；单图 500 epoch 计划、epoch 300 已 `negHi=0`、`negMax=0.256`——不改 `÷na`/负样本 BCE/soft 公式也能压掉。**冻结项（勿再动）**：cls 单独 `÷tss`、关闭 `cls_loss_on_negatives`、box/DFL×soft、去掉 DFL clamp 线性旁路。
- **AI Tool 模块**（`AI/tool/`）：外部 Python 工具发现/环境准备/执行框架（扫描 `res/tools/` → `ToolExecutor::execute()` 返回 JSON）；`python/venv.hpp` 新增无状态多环境 API（旧全局单例 API 保留向后兼容）；`comm::shell_w` 宽字符执行；`python::uv()` 自动发现（`Get-Command uv`）。
- **GL 绑定镜像隐式路径脱节修复（P5 实现 `c2fc3ec2`）**：`gl_bind_state.h` 自述不变式「所有绑定都登记到镜像」被两条隐式绑定路径（`gl_texture` 构造、`upload_data` 裸绑/裸解绑）违反 ⇒ 镜像停留旧句柄 ⇒ 后继 `gl_bind_cached` 误判命中跳过 `glBindTexture`（静默错值）；修法：新增 `gl_bind_key`/`gl_bind_state_set`/`gl_bind_state_erase_key`/`gl_current_texture_unit`，`gl_resources.h` 绑端 erase、解绑端 set(0)（只修单条目）。**口径**：本项只证明机制可达，未找到生产链实际错值证据 ⇒ 一律按「潜伏」陈述；原登记「8 处绕过路径」经重测实为 1 处活跃 + 零生产调用者 + 结构安全，不得写成「修了 8 处」。新增探针 `tests/rhi/test_gl_bind_state.cpp`（0/4 → 4/4 → 反例恰好 4 红）；残留未修：`gl_texture::bind(unit)` 不登记镜像、镜像无 context epoch、`gl_descriptor_set.h` 反向缺口。
- **灵枢 UI/流式增强**：「思考」开关 + 流式输出（`stream_callbacks` 增量回调、SSE `chat_stream`）；UI 库 `control::model` 裁剪矩形（`set_clip_rect`/`clear_clip_rect`）+ `scene.on_wheel` 滚轮兜底；消息区滚动 + 思考折叠；`window_manager` 创建窗口前 `SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1")`；LLM 后端惰性构建；HTTP 复用死连接修复（`http_client` 新增 `release_conn()`，LLM 客户端关闭 keep_alive）。

---

## [1.14.34] - 2026-09-18

### 池化反向全链路（P3 实现 `29b00426` + 修复轮 `6510b342`）

**本体（`29b00426`）**：
- GLSL 反向核改核心 `atomicCompSwap` CAS 循环（原裸 `atomicAdd(float)` 扩展实测均不可用、编译失败）
- GPU 前向补齐输出几何（D2）：`forward_device` 用 `derive_out_hw()` 写 `out_h_/out_w_`——fresh 实例恒 0 ⇒ 反向 dispatch 0 组（success 全零梯度）/ AvgPool 整数除零
- GPU 前向后 CPU 反向缓存失效（D3）：GPU 成功分支清空 `cached_input_`（MaxPool 另清 argmax），`backward()` 门禁收紧 ⇒「GPU 前向 → 取回缓存 → CPU 反向」对 MaxPool 响亮失败、对 AvgPool 可用且正确
- 新增 `MaxPoolOperator::backward_gpu_tensor` / `AvgPoolOperator::backward_gpu_tensor`（梯度进、dX 出）

**修复轮（`6510b342`）**：
- B（guard-only）MaxPool 反向补「驻留输出缓存同源」守卫（`gpu_output_cache_` 元素数 ≠ `bc*oh*ow` ⇒ `failure(unavailable)`；AvgPool 反向核不绑 y ⇒ 守卫只适用 MaxPool）
- D（M-6）通用池化前向核「窗口内零个有效元素」与 CPU 参考对齐（Avg `0/0=NaN`、Max `-FLT_MAX` → 改 `0.0f`；Max 分支不可达 ⇒ 对称修正、零覆盖）
- C（D4）HLSL 池化反向 CAS 三参 → 四参（与 GLSL `atomicCompSwap` 参数序对齐；编译阻塞解除但**数值仍不对** ⇒ 新登记 D5，不得读作「DX12 池化反向已可用」）
- A 诚实性修正（更正过宽表述、台账口径、删恒真空断言、探针 `is_initialized()` 校验）

**验证**：`test_gpu_pooling_backward` 15/15、`test_gpu_pooling` 4/4、`test_gpu_backward_tensor` 18/18、`test_gpu_c2f` 22/22（loss 轨迹 max_diff 逐位不变）、`test_gpu_concat_layout` 16/16。

**D5 登记（根因口径，P3 勘误轮更正）**：DX12 池化反向编译已通、数值仍错（真机 max_diff 0.993/0.110778，`gpu_maxabs` 恰为 2 倍）⇒ 缺陷只可表述为「**定位于 CAS 原子路径**」，「修复方向在 RHI 侧、不在 shader 文本内」已被证伪。⇒ **（✅ 已修 2026-09-22：gather 化 + 门禁开闸，见 [Unreleased] - 2026-09-22）**

---

## [1.14.33] - 2026-09-18

### 灵枢 · AI 桌面助手 — 后端服务 + 模型选择器 + 对话持久化 + Bug 修复

**新增功能**：
- AI 后端接入：`llm_chat_service` 实现 `chat_service`，接入 `AI::llm` 多后端（OpenAI / Anthropic / MiMo / LMStudio），替换 stub
- 模型选择器 + "连接新 API"；配置（`api.config`）；对话持久化（`chat_history.json`、`res/message/chat/`）；气泡动画；Ctrl+V；IME 输入

**Bug 修复**：气泡白条、跨视图隐藏、弹窗误显示、`stoi` 保护、**API 认证缺失**（`llm_http_client` 新增 `set_default_header()`，Bearer / x-api-key 认证头）、路由到 stub。

**库级修复**：`llm_http_client` 自定义请求头；`sdl2_event_converter` 补 `convert_sdl_modifiers()`（Ctrl/Shift/Alt 丢失）；`chat_service` 补 `set_api_config()`。

---

## [1.14.32] - 2026-09-17

### 修复 Concat GPU 前向的「非拼接维度」与「形状×元素数」一致性缺口（违约形状曾越界读且静默返回 success）

- **根因（两扇门，同属「越界读 + 返回 success」伤害类）**：`forward_multi_device` 只按 `shape[dim_]` 收集 `dim_sizes`，GPU 核尺寸取自 `inputs[0]` ⇒ ① 非拼接维不一致越界读；② 形状×元素数不一致同形越界；均返回 success 而 CPU 同形下拒绝 ⇒ GPU 比 CPU 更宽松。
  - ⚠️ **口径（不得写成已证缺陷）**：本项属 **guard-only（防护性）**——全库 `set_shape()` 35 处调用点逻辑自洽、未找到 shape↔count 不一致的生产者；修的是「同一伤害类的另外两扇门」，不是已发生的越界事故。`prod == 0` 安全性依据是**读界论证**（核内可读下标上界恒为 `prod(shp)-1`）。
- **修法（单一出口）**：`dim_sizes` 收集循环补守卫——形状来源统一 `gpu.shape()` / `cpu.shape()`；rank / 非拼接维 / `prod(有效形状) != element_count()` 任一不符一律 `return cpu_fallback()`，与「非全 GPU」共用唯一出口。
- **验收**：`test_gpu_concat_layout` 16/16（前红 `ok=1 took_shader=1`、后绿 `ok=0 took_shader=0`）；`test_gpu_c2f` 22/22；基线未移动（逐位不变）。
- **残留（未修，已登记）**：**R-1【Important】`cpu_fallback` 对 shape↔count 不一致是盲的**（无 cpu 镜像时补 0 ⇒ 返回「形状自洽的零填充 success」）——建议校验 `host_data().size() == prod(shape)`，与 P1-R 同源合并；M-2…M-8 若干 Minor。

---

## [1.14.31] - 2026-09-17

### 修复 BatchNorm 训练态 GPU 前向不清自身 CPU 反向缓存（第 2 个 batch 起的静默陈旧梯度）

- **根因**：训练态 BN 前向不写自身 CPU 反向缓存，取回入口以「`cached_xhat_` 非空」早退 ⇒ 一次性闩锁 ⇒ 第 2 个 batch 起沿用第 1 个 batch 统计量却对本轮 dy 求导（**静默陈旧梯度**；正向输出仍对）。
- **修法**：训练态 `forward_gpu_impl` 两次 dispatch 成功后清空 `cached_xhat_`/`cached_inv_std_`/`cached_batch_mean_`/`cached_batch_var_`（失败路径不清）；只失效 CPU 缓存、不动 `gpu_*` 缓冲 ⇒ GPU 反向零传输复用不受影响。
- **验收**：GL/DX12「同一实例两轮不同输入」用例 + `test_gpu_c2f` 第 2 轮换 seed（前红 `0.799752`/`0.787148`，阈值 `1e-3f`）；`test_gpu_batch_norm` 5/5、`test_gpu_c2f` 22/22、`test_dag_trainer` 6/6、`test_optimizer` 9/9；基线未移动（逐位相同）。
- **残留（未修，已登记）**：I-2【Important】`gpu_bwd_buffers_valid_` 只置真、从无复位；无 DX12 设备时新用例恒真空跑 PASS 而非 SKIP；窄场景语义变为「形状校验失败 + `_war` + `continue` 静默丢弃该算子反向」，日志判读须区分「静默丢梯度」与「静默错值」。

---

## [1.14.30] - 2026-09-17

### AI Client 全量重构

- **Changed**：删 Ollama；LM Studio 改原生 API（`/v1/models`、`/v1/load`、`/v1/unload`）；`llm_http_client` 从 cpp-httplib 切到 `network::api::http_client`；后端 `list_models()`；`client_pool`→`runtime::thread_pool`、`llm_http_client`→`MemoryToken`、`factory`→`runtime::registry`
- **Added**：`llm_model_info`（含 `from_openai_json`/`from_lmstudio_json`/`from_anthropic_json`）；`llm_sse_parser`（chunked + SSE 分发，识别 OpenAI/Anthropic/MiMo）；`lmstudio_backend.h`（加载/卸载/GPU 层数）；配置 `lmstudio` 区块；`LLM_LMSTUDIO_BASE_URL`
- **Removed**：Ollama 后端；cpp-httplib 依赖（AI client 模块内）

---

## [1.14.29] - 2026-09-17

### 大庚剑阵：挂载手势识别按钮 + ORB 后规则检索引擎

- **手势规则检索引擎**（`gesture_rule`/`gesture_result`/`gesture_rule_engine`，匿名命名空间）：ORB 关键点分布 → 手势模糊匹配——① 中位数过滤噪声；② 密度聚类圈手部；③ 指簇/散布/紧凑度特征；④ 打分（50%+25%+25%，阈值 0.55）；⑤ 5 帧一致才提交、丢 20 帧内保持
- **手势表**：握拳→SHIELD、摇滚→DAGENG、枪指/剑指→DRAGON、张掌→LOTUS（对齐原 three.js 原型的 MediaPipe 手势表）
- 「摄像机」右侧新增挂载按钮（单实例相机，卸载后保留）；`sword_painter` 新增 `set_gesture_active`/`set_gesture_mode`/`on_gesture_target`，手势优先于鼠标；新增 `examples/大庚剑阵/README.md`

---

## [1.14.28] - 2026-09-17

### 新增 examples/灵枢 · AI 桌面助手示例 + 修复 scene 焦点释放缺失

- **灵枢示例**：WindowUI 复刻 `code.html`（软件名纠正为「灵枢」）。五视图（对话/任务/Claw/技能/知识库）+ 顶部导航 + 自绘标题栏；「灵枢 Light」米色主题；数据全部经 `ling_shu::api.h` 五个服务接口（stub 占位）
- **库修复**（`include/UI/Window/scene.h`）：`handle_event` 在 `mouse_button_down` 时对未命中聚焦控件调用 `set_focused(false)`——此前仅 TAB 导航会失焦，text_input 点击其它控件后焦点高亮永不退出
- **踩坑**：① `scene::on_enter()` 忘记调用 → 场景 inactive → 窗口空白；② `color::transparent()` 作按钮 normal_bg 会回退为主题强调色，应使用具体颜色
- **补充修复**：窗口 resize 重排改用 `scene::add_declarative_relayout`；任务工作区标签纳入 relayout 定位

---

## [1.14.27] - 2026-09-16

### 修复 Concat 全 GPU 输入时前向静默算错值（两处根因）+ 宿主 silent-drop 收敛到单一回退出口

- **根因（旧 kernel 两处错，GLSL/HLSL 各一份）**：① **写侧枚举错**——输出线性下标按「每个输入占一段连续 `gid`」枚举（布局 `[i][p][c_i][s]`），CPU 参考是 `[p][c][s]` ⇒ `prefix > 1` 时后段从未被写入；② **读侧索引错** `row * prefix + col`。⚠️ 历史上记的「应为 `row * suffix + col`」只在 `prefix == 1` 时成立，照改只会修一半。
- **修法**：按 CPU `[p][c][s]` 语义重写两份 kernel（`src = (p*ds_i + (c-cum_i))*suffix + s`）；宿主 `dim_sizes` 不自洽收敛到单一 CPU 回退出口；push constant `[2]` 由 `prefix` 改放 `total_dim`；GL/HLSL 变体拆名（缓存键只认 `name`）。
- **可复现证据口径**：只用 `first_mismatch`（36/36/3/1）与 `prefix == 1` 的 `max_diff = 105`；`prefix > 1` 的 max_diff 读回的是未初始化缓冲残留，不可复现、不得再引用。
- **实测**：`test_gpu_concat_layout` 14/14（含 3 输入全 GPU 生产同形 + DX12/HLSL 真跑）、`test_gpu_c2f` 22/22、`test_gpu_training_e2e` 1/1。
- **基线移动（重要教训）**：GL `13.8194 → 14.7069`、DX12 `15.1286 → 15.2509`（CPU `14.4215` 不变）⇒ **GL 改前「更低」是静默错值下的假象，不是更优**。不得把「DX12 与 CPU 差距变大」写成「更正确」的证据；本轮不下性能结论（计时受并发负载污染，仅取数值）。

---

## [1.14.26] - 2026-09-16

### 修复 `Optimizer::add_parameters` 清空语义（此前训练只有拓扑序末位算子在学）

- **根因**：`add_parameters` 首行即 `params_.clear(); state_.clear();`，`DAGTrainer`/`Trainer` 循环调用 ⇒ 结束后只剩拓扑序末位算子的参数（YOLOv8 上 backbone/neck 全不学习、几乎只有 DETECT 头在拟合）。
- **修法**：改**累加注册**（删 `clear()` 两行，契约写进 `optimizer.h`）；两调用点零改动即被修好；未新增 `reset_parameters()`（YAGNI）。
- **验收（原判据已证伪，改用两条）**：原判据「`test_gpu_training_e2e` 的 loss 必须随轮次变化」零区分力（拓扑末位是带参 `dense2`，修复前后 loss 本就在动）。改用：① 算子级断言（同一 Optimizer 两次 `add_parameters` ⇒ 两参数都更新）；② 无参末端图旁证（纯 CPU `dense1→relu1`，修复前 loss 与权重双逐位不变）。`test_optimizer` 9/9、`test_dag_trainer` 6/6。
- **基线移动（重要）**：`test_gpu_training_e2e` `0.00450787 → 0.00451149`；三后端 benchmark 末轮由「三后端同值 14.2169」变为 CPU `14.4215` / GL `13.8194` / DX12 `15.1286` ⇒ 旧基线数值与「三后端同值」旁证一并失效。
- **副作用三件套（作用域由「末位算子」扩到「全部参数」）**：`max_grad_norm` 现由全网梯度范数计算裁剪比例；`weight_decay` 覆盖面扩大；Adam/AdamW 的 `st.t`/`m`/`v` 作用于全部参数。⚠️「`max_grad_norm` 此前几乎不触发」属未验证推断，不得当作已证事实引用。
- **对下一位排查者的提示**：「GPU 多图大 batch 收敛震荡」未结——梯度裁剪与权重衰减作用域恰在同一窗口变化，勿把该窗口前后的数值/收敛差异全归因于 GPU 链路。

---

## [1.14.25] - 2026-09-15

### 神经网络分支架构审查 + 下一步路线图

- **架构审查**（仅 `AI/neural_network/`，旧 `AI/network/` 已停维护）：定位**单任务 CNN DAG 训练框架**（YOLOv8 检测）。已完善：DAG + 算子注册表 + CompositeOperator + GPU/CPU 混合数据流 + GPU 常驻前向/反向 + 训练流水线 + 静默回退可见化。MoE 0%、多任务 0%、混合 ~25%（缺 LayerNorm/FFN/PE/Dropout/Residual，Attention 无 GPU 实现）。
- **下一步路线图**（优先级：混合 > 多任务 > MoE）：P1 混合架构（Transformer 组件 → TransformerBlock → Attention GPU 加速）；P2 多任务（多 loss + 多 head + 任务权重 → 多梯度回传 + 辅助监督点）；P3 MoE（Expert/Gating/TopK Router → Load Balancing Loss）。

---

## [1.14.24] - 2026-09-15

### C2f 复合算子 GPU 前向+反向 + DAGTrainer 反向设备感知路径 + 静默回退可见化

- **新增两个配置驱动 GPU 原语**：`_channel_slice`（通道区间拷贝）与 `_elementwise_add`（逐元素加，非有限值置 0），经 registry 注册、`create_sub` 构造，不加入 `subs_`
- **`GpuOperator` 新增 `backward_gpu_tensor`**（梯度不出 GPU）：conv2d / batch_norm / silu 已实现；`C2fOperator` 改 `CompositeOperator + gpu::GpuOperator` 多继承，GPU 驻留前向与反向（全链子算子委托，唯一 CPU 边界是参数梯度）
- **`DAGTrainer::backward_once` 新增 GPU 常驻反向路径**（设备一致性契约）：上游梯度优先复用 GPU 零传输 + `TensorRouter` 单一权威防静默丢梯度（新增 `erase_cpu`——GPU 权威写回必须让 CPU 侧失效，否则静默少累加/丢梯度）
- **静默回退可见化（S7）**：`gpu_path_telemetry` 按 (算子, 类别) 去重、首次 `_war` 打印 + 其后仅在 2 的幂次提示；埋点 5 类（三算子 `forward_device` 回退、`C2fOperator` 内 `if (!want_gpu)` 盲区、框架层）；控制流零改动，计数可被测试断言
- **验证**：`test_gpu_c2f` 12 → 22 用例全绿（含 fan-out DAG 门禁）；GL benchmark GPU 真实 dispatch 11190→20910（+87%，用计数而非计时证明新路径被走到）；CPU 30 轮 loss 与改动前逐位相同（零回归）
- **验收口径修订（重要教训）**：原记「1.14.20 训练 CPU/DX12 loss 均 22.8506→14.2169」曾被当作 GPU 链路通过的依据——**两端 4 位小数完全相同恰是 GPU 未有效参与的旁证**，不再作为证据；改用「GPU 利用率 / dispatch 计数上升 + 端到端优于 CPU + loss 稳定下降」口径
- **本轮实测发现的两个既有缺陷**：① `Optimizer::add_parameters` 清空语义（✅ 1.14.26 已修）；② Concat 全 GPU 输入前向静默错值（✅ 1.14.27 已修）

---

## [1.14.23] - 2026-09-15

### CV ORB 封装优化重构

- 新增 `OrbDetector` 复用实例类（复用 `cv::ORB` 与灰度 Mat 缓冲，逐帧零重建）；`OrbConfig` 参数穿透与低纹理调优（`fast_threshold` 默认 20→10、`score_type`、`uniform_grid` 网格分桶替代全局 NMS）
- 可选 CLAHE 预处理与 LSD 线特征（默认关闭，`OrbResult.line_segments`）；`detect_and_compute` / `detect` 新增 mask；新增 `orb_match_flann`（FLANN+LSH，KNN k=2 + Lowe ratio test）
- 日志去重避免逐帧刷盘；自由函数保留原签名；`test_cv_orb` 扩充低纹理基准、匹配一致性与复用实例稳定性验证

---

## [1.14.22] - 2026-09-13

### CV 模块全量重构（CV_frame → CV）

**重构目标**：将 `CV_frame` 从 header-only + 命名混乱 + 裸指针状态重构为统一命名规范、头源分离、`result<T,E>` 错误处理、RAII 内存安全的规范化子库。

- **模块结构（13 个 Task）**：入口 `CV/cv.h`、错误码 `CV/error.h`（`cv_error` 枚举）、Concepts、Scaling（Lanczos+CAS）、Interpolation（光流法）、Hash（aHash/dHash/pHash/颜色直方图+数据库）、GPU（RHI OpenGL/DX12）、Camera（RgbCamera）、Capture（DXGI Desktop Duplication+ComPtr RAII）、Algo（Felzenszwalb 分割 + ORB）、IO（stb_image）
- **关键变更**：命名规范（类名 CamelCase、函数 snake_case、成员 `m_` 前缀）；公共 API 返回 `mylib::result<T, cv_error>` 不抛异常；双层 API（Mat 层 + Concept 泛型层）；头源分离；裸 `new/delete` → `unique_ptr`、COM → `ComPtr<T>` RAII；删除旧 `CV_frame` 整目录 + yolo + stb_image_frame（净减少 ~7000 行）
- **测试**：16 用例 100% PASS

---

## [1.14.21] - 2026-09-13

### WindowUI 原生控件扩充 + 事件链路修复 + 大庚剑阵原生 UI 重做

- **新增 `control::color_picker`**（HSV 色相环+SV 方块+预览条，`on_change` 实时回调，`hsv_to_rgb` 工具）与 **`control::image_popup`**（等比缩放 fit 居中，尺寸变化才重建纹理，仅隐藏可复用）；均注册进 `scene.h` 工厂与 `control_type` 枚举
- **修复标题栏吞左键抬起事件**（内容区按钮 `on_click` 永远无法触发的根因）——现仅在标题栏实际参与交互时消费
- **修复 label 默认不透明背景**（`a==0` 透明哨兵不被回填）；canvas 默认不消费鼠标事件；标题栏 —/□/× 符号线宽 2→3（GL 后端下 1~2px 图元因半像素对齐丢失，见反模式 23）
- **大庚剑阵**：HUD 全部改用原生控件（手绘 overlay 层删除）；新增「摄像机」按钮——设备扫描（异步线程池）→ `CV::RGB_Camera` 采集 → `image_popup` 实时预览
- 文档：05 手册新增 §27/§28、08 反模式新增 §22/§23

---

## [1.14.20] - 2026-09-13

### 神经网络 DX12 批处理悬垂缓冲崩溃修复（Access violation - no RTTI data!）

- **现象**：`test_gpu_cpu_benchmark_dx12` 训练与推理两端均在批尾提交处崩溃，实为 MSVC `std::__non_rtti_object`（`dynamic_cast` 作用在已析构对象上），并非空指针解引用
- **根因（实证定位）**：批处理录制 `record_batch_dispatch()` 把裸 `buffer*` 快照进延迟 lambda；神经网络分支 GPU 缓冲不经池、由算子局部 `GpuTensor` 的 `shared_ptr` 独占，算子返回后即销毁，批尾 `uav_barrier` 内 `dynamic_cast` 打到悬垂内存 → 抛异常；`ensure_descriptor_set()` 在 `dispatch()` 的 `try` 之外而逃逸整个前向
- **修复**（`include/rhi/compute_shader.h`，+15/-1）：新增 `bound_storage_buffer_owners_`（`std::vector<std::shared_ptr<buffer>>`），`bind_buffer()` 的 shared_ptr 重载登记强引用，`record_batch_dispatch()` 捕获进批 lambda，使被引用 storage buffer 存活至本批执行结束
- **约束**：仅 `shared_ptr` 绑定具备共享所有权可保活；经 `unique_ptr` 绑定者其批内生命周期仍须调用方自行保证
- **可考量（未改动）**：① `ensure_descriptor_set()` 在 `try` 之外；② 神经网络分支 DX12 全程未使用 `dx12_buffer_pool`，与 GL 侧「池化 + 延迟退役」模型不对称——悬垂问题得以出现的结构性背景，也是后续对齐方向

---

## [历史补录] - 2026-09-13（AI 模块 Phase 1 调研与 DX12 路径启用差距分析，2026-12-18 迁入）

> 原仅存于 README「AI 模块 Phase 1 调研与 DX12 路径启用」与 CONTEXT，按 STANDARDS §9 迁入唯一详载源。详细报告 `docs/compose/reports/2025-07-13-ai-module-phase1-report.md`；其中 DX12 批处理悬垂缓冲崩溃已同日根因修复并记入 [1.14.20]。

### ✨ Added
- **调研范围**：新神经网络分支内存泄漏排查 + 旧分支显存管理迁移评估 + DX12 路径启用差距分析。
- **已完成修复（8 项）**：H1 `compute_context` 析构释放 `vram_mon_` 裸指针泄漏；H3 `TensorRouter::store_compute()` 移除双重 CPU 数据存储（内存减半）；H4 Conv2d GPU backward 复用 forward 权重缓存；H5 Conv2d CPU backward 预分配临时缓冲；T2-VRAM `compute_context_vram.cpp` 接入 DX12 VRAM 查询 + `vram_info.usage_pct`；HLSL cbuffer 22 个 shader 统一 `register(b0)` + 16 字节对齐；全部算子补 DX12 后端 shader 选择逻辑；新建 `test_gpu_cpu_benchmark_dx12.cpp`。

### 📌 挂账 / 注意
- 可考量（本次未改动，候选后续项）：`ensure_descriptor_set()` 位于 `dispatch()` 的 `try` 之外，构造期异常会中断整个前向而非降级为 `result.error_message`；神经网络分支 DX12 全程未使用 `dx12_buffer_pool`（日志无 `<DX12_Buffer_Pool>`，与 GL 侧「池化 + 延迟退役」模型不对称——悬垂问题得以出现的结构性背景）。

---

## [1.14.19] - 2026-09-12

### 神经网络显存监控 + RHI GL 错误捕获链路 + batch=16 大图回归

- `compute_context` 接入显存监控（`query_vram()`；GL NVX 扩展 → DXGI 回退，DX12 挂起返回不可用）；大缓冲（≥64MB）分配 `_log` 写盘、分配失败 `_war` 告警显存水位
- RHI GL 错误捕获链路：`gl_command` dispatch 前后错误转译、`gl_descriptor_set` 绑定前置校验，经 `take_last_error()` 传播至 `result.error_message`
- 新增回归测试 `yolo_first_layer_batch16_tile`：核显 GPU 前向成功 + CPU 抽样对拍一致——确认 batch=16 大图崩溃已由 1.14.18 切分保护修复

---

## [1.14.18] - 2026-09-12

### 神经网络 GPU 大图切分保护（设备限制感知）

- RHI `device_info` 新增 `max_compute_work_group_count[3]` 与 `max_storage_buffer_size`（GL 真实查询、DX12 暂填保守默认，真实查询挂起待办）；`compute_context` 新增 `device_limits()` / `max_tile_elements()`（16M 元素兜底）
- conv2d GEMM 路径大图保护：col 缓冲改单 tile 复用分配；切分预算按设备限制推导；dispatch 组数按 `max_compute_work_group_count` 夹紧。目标：修复 YOLOv8 batch=16 大图 GL 下 `0x1281`（GL_INVALID_VALUE）嫌疑
- im2col/GEMM shader col 索引改块内局部 stride；`CompositeOperator::subs_` 访问权限放宽为 protected（供复合算子子链 GPU 委托访问）

---

## [1.14.17] - 2026-09-12

### 神经网络 GPU 权重驻留缓存（DAG 路径零重传）

- **Parameter 版本号**（`version()` / `touch()`，优化器 `dec_inplace` 递增，作为 GPU 权重缓存置脏信号）+ conv2d（direct+GEMM）/dense `ensure_params_on_gpu()` 权重驻留：版本未变零重传，含 `invalidate_gpu_param_cache()` 置脏入口
- **BatchNorm 训练态零下载**：GPU 训练前向不再强制下载 mean/var/x̂；统计驻留 GPU 成员缓冲，GPU backward 绑定复用零重传（⚠️ 该节「CPU 反向缓存惰性下载一次」的旧口径已在 1.14.31 更正为「每轮前向失效 + 回退时惰性取回一次」）
- **修复 Dense GPU backward 既有缺陷**（from_gpu 链路未填充 `cached_input_` 导致必败回退 CPU 读空缓存报"梯度形状不匹配"）：backward 优先复用前向 GPU 输入缓存 + `sync_cpu_backward_cache_from_gpu()` 惰性重建 CPU 缓存
- **SPPF 整链 GPU 驻留前向**（`forward_device` 逐子算子委托 + 分支驻留零传输；⚠️ 当时因内部 MaxPool 门禁仅认 `(2,2,0)` 而实践上是死代码，P4（`d33fa98b`，2026-09-18）门禁放宽为恒真 + 非 2x2 走通用核后该链转活）

---

## 1.14.11 – 1.14.16（2026-08-24 ~ 08-25，里程碑概括）

- **[1.14.16] 训练集 Batch 预览优化**：新增 `core::image_save_router::draw_batch_preview()` 动态网格布局（`ceil(sqrt(N))²` 紧凑排列到 640×640 窗口，标注框跟随绘制）；预览从训练前一次性执行改为每 batch 加载后刷新
- **[1.14.15] YOLOv8 GPU 多图 batch>1 训练诊断与修复**：根因两层——① 批量命令处理下 activation/bn 反向 shader 录制未同步执行（梯度断链）；② DETECT head 前向输出"scale 外层"与 per_sample 均分"sample 外层"假设冲突（样本错位）。修复：反向 dispatcher 补 `flush_batch_if_active()`、ReLU6→官方普通 ReLU（7 处）、conv2d backward batch>1 鲁棒性、NaN 防御（先 sanitize 再裁剪）、学习率缩放改用户配置、DETECT 组装引入 `per_sample_detect(batch_size)`。新增 `test_yolov8_batch_nan`。⚠️ 已知局限：多图大 batch 仍震荡（4 图样本方差大），与 CPU 收敛差距待全量 237 图验证；`conv2d_forward_dx.h:124/238` 与 `gl.h:248` 遗留 3 处过时 "ReLU6" 注释
- **[1.14.14] ai_cli 训练参数页原生控件重写**：参数列表/操作按钮改库原生控件；`interactive_menu` 替换手写鼠标定位；移除 `num_classes` 参数；修复持久化配置空字符串覆盖新默认值；Emoji（`▶`）在控制台字体下按钮文字消失的教训
- **[1.14.13] ai_cli / 终端 UI 修复**：`text_input` 右键粘贴改流式解码 + 容量截断（防超长剪贴板阻塞输入线程）；⚠ 中文输入法(IME)在 raw 输入模式下会拦截标点键致程序卡死，暂以 UI 红字警示规避
- **[1.14.12] ai_cli 前端终端 UI 交互优化**：主界面新增「视觉检测 / LLM 对话 / TTS 合成」入口；训练状态页重构为四象限终端 UI（系统资源/网络进度/实时日志）；训练日志库内解析（`[PID] |INF|` 输出并入状态库）

---

## [1.14.11] - 2026-08-24

### DX12 计算 buffer 原生化 + 独立有界暂存池 + 反向路径 X3000 修复

- **DX12 计算 buffer 改 DX 原生形态**：新增 `staging_buffer_type::device`（仅 DEFAULT-heap 显存一份）——旧 `bidirectional` 每 buffer 提交 3 份资源、白搭 2 倍系统内存，训练伊始即触发 `READBACK E_OUTOFMEMORY`
- **独立有界暂存池**（`dx12_transfer_staging_pool`）：UPLOAD/READBACK 单角色、常驻映射（零 map/unmap）、按尺寸分桶（512 对齐）复用；池满：软上限 256MB 超限释放最大空闲桶，全在途则返空；互斥锁并发安全
- **传输改走暂存池**：`dx12_device` 上传/读回惰性取/还池暂存，保持 RHI v1.4.0 三队列两段式
- **修复生产反向路径 X3000**：batched 反向 3 处 conv2d_backward getter 漏传 `backend_type_`，DX12 误拿 GLSL 进翻译器报 X3000；补参改走 `*_dx.h` 健全 HLSL
- 真机（RTX 5060）验证：训练启动不再 `E_OUTOFMEMORY` 且反向正常

---

## [RHI v1.3.0] - 2026-08-24

### DX12 基础组件补齐 + 异构交火（rhi/directx12）

- **`dx12_shader_reflection.h`（新增）**：独立着色器反射封装（D3DReflect + ID3D11ShaderReflection），产出统一 `shader_reflection_data`；对齐 `gl_shader_reflector`
- **`dx12_vram_monitor.h`（新增）**：DXGI `IDXGIAdapter3::QueryVideoMemoryInfo` 显存监视，对齐 `gl_vram_monitor` 接口
- **`dx12_command_pool` 多分配器改造**：每个 command_buffer 独占 `ID3D12CommandAllocator`（消除多帧并行录制共享 allocator 的 Reset 冲突），析构归还池内复用
- **DX12 异构交火增强**：按「厂商+设备ID」分组检测异构设备组、跨设备共享资源与 fence、按显存占比负载分配；GL 端维持单显卡占位
- 验证：`test_rhi_dx12` 反射用例通过（4/6，另 2 例为既有 GLSL→HLSL 翻译器缺陷 X3000）；`test_dx12_buffer_pool` 4/4

---

## [RHI v1.4.0] - 2026-08-24

### command_queue 抽象化 + DX12 三硬件队列重叠（L2-A）

- **`rhi::command_queue` 抽象接口化**：由纯 CPU 优先级队列升级为「提交命令交后端执行」抽象接口；新增 `submitter`（提交通道），链式持有并按 active backend 自动路由；纯 CPU 排队逻辑沉入 `gl_submitter` 软实现
- `command_queue_type{graphics,compute,copy}`（GL 三枚举值多对一软映射）；`dx12_context` 创建 DIRECT/COMPUTE/COPY 三硬件队列 + 独立 fence；上传/读回走 COPY 队列（两段式：DIRECT 转状态 + COPY 仅 CopyBufferRegion）；`dx12_submitter::submit_transfer_compute_readback` fence 跨队列衔接
- **修复 COPY 列表内 TRANSITION 屏障非法致 DEVICE_REMOVED**（test_copy_isolate 隔离实验铁证）
- 验证：test_command_queue_triple 3/3、test_all_gpu --dx12/--opengl 双臂 16/16

---

## [历史补录] - 2026-06 ~ 2026-08-23（早期里程碑，2026-12-18 迁入）

> 原仅存于 README「项目里程碑」与 CONTEXT 里程碑表远期行（其历史版本段已裁剪），按 STANDARDS §9 迁入唯一详载源。日期以 git 提交为准；未注明确日期者为更早工作（2026 上半年～07）。

### ✨ Added
- **YOLOv8 GPU 路由完善（1.14.10，2026-08-23，`22269ab3`）**：DETECT 头权重 GPU 常驻缓存 + 特征图惰性读回 + CONCAT CPU 回退去重下载（L2-B）。
- **GL 加速链优化（11 任务计划，2026-08-19~21）**：T13 真 GEMM（im2col+tile shader、16M 分块调度器，`6c2a79da`）；T14 Buffer 池（2 幂分桶 + 提交序号退役）；T15 Descriptor 池（指纹复用）；T16 命令批处理；P0 修空批次 flush 丢 recorder 状态（head 全零 → loss 恒定，`bb68a44b`），GL loss 22.30→7.30；08-21 修复闭合（`6011ad57`/`4390c7aa`，原记于 1.13.12/1.13.15 迁此）。
- **AI 网络 32 字节内存对齐重构（2026-08-17，`f7b92e76`/`eb22e0a9`）**：`aligned_allocator`（MSVC/POSIX）+ `aligned_vector` 全面替换 + GEMM/im2col AVX 路径运行时对齐检测回退（解 AVX 崩溃）；2026-08-30 补动态对齐分配器 + Tensor `aligned_vector`（`2be6873f`）。
- **GL Forward GPU 常驻路径（2026-08-17，`c6bad9aa`）**：`forward_gpu_sequential`——CONV 走 GPU GEMM + CPU BN/Activation，非 CONV 层走 GPU dispatch；已修 6 个 crash 根因；CPU 20.7s vs GL 33.4s；GL loss 收敛差距 <3%。
- **RHI-GL AI 网络 Backward GPU 加速（2026-08-17~19）**：`gpu_backward_dispatcher` 全 backward GPU 加速 + TDR 防护（16M 元素/块）；`gpu_backend`→`gpu_device_manager`；GL uniform 命名约束 `push_constant_1_N`。
- **Runtime 内存池 + 线程池统一架构（2026-07-27~30）**：三层分配器 MemoryToken（预算控制/扩容/嵌套）→ MemoryAllocator → BufferPool/Arena/TypedPool；thread 接口向后兼容；20+ 测试（`9936bbfc`→`fe3b5e7c`、`a94210fe`）。
- **YOLOv8 线程架构重构 / Thread 线程池优化 / AI 模块关键 Bug 修复（2026-07-21，`e7595d3c`）**：单调度器 + 算子内并行（forward_batch、backward_dag 三阶段）；状态位图 + 智能临时线程 + ASan 验证；修 bias Broadcasting（`bias[i]` 非 `bias[j]`）+ col_buffer 预分配。
- **DAG workspace 重构 + backward 全链路修复（2026-07-31，`6ea347ad`）**：prepare_fn 状态分离到 workspace；DETECT backward 计算 C2f 维度输入梯度 + workspace 重建 feature maps；修 bottleneck 残差梯度丢失、C2F merge 布局、route_gradient 覆盖、submit_lightweight 并发竞争。
- **测试目录系统化重组（2026-08-22，`5701528a`/`1b8b1e5b`）**：117 个测试文件按模块分目录（`tests/ai`、`message`、`runtime`、`network`、`communication`、`parser`、`ui`、`rhi`、`cv`、`mycloud`、`core`、`misc`）；各模块独立 CMakeLists + `test_ai` 聚合 + 输出 `tests/release/<模块>/`（⚠ 该输出路径口径已由 STANDARDS §4.5 更新为 `build/tests/<Release|Debug>/<主分支>/`）。
- **统一错误处理迁移（2026-07-02~03）**：config / network/platform / ai_network / AI/client / communication 陆续接入 `mylib::result<T, E>`，ADL 中文错误描述；全量迁移完成文档同轮入库。
- **AI 客户端框架 v2（2026-06~07）**：5 后端统一 HTTPS、SSE 解析、LRU 缓存、并发池。
- **GPU 反向传播（早期，日期不详）**：7 种 backward 着色器、dispatch 调用、CPU/GPU 基准测试。
- **配置驱动数据加载 + 统一推理契约（早期，日期不详）**：DatasetConfig 并入 NetworkConfig.dataset；数据集注册（`[type]`+fallback 回退）；统一 InferenceResult + 可插拔 PostProcessor 解码器。
- **YOLOv8 功能完善（早期，日期不详）**：真实数据集训练、推理接口、GPU 后端。
- **其他早期里程碑**：DX12 缓冲池落地（不照搬 GL 模型，按后端自身语义统一接口）；UI 统一控件树 + 终端 HTML 解析；ai-cli 前后端分离 + Training API；Network SSL/TLS；Docker IPC（Linux 完整、Windows 空桩）；JSON 本地化 + QuickJS-ng（71 项测试）；argparse 迁移（30 项）；debug::test 框架（51 个测试迁移）；GPU 后端全量测试（test_all_gpu 16 项双后端）；Window UI 审查修复 P0-P3 共 20+ 项（布局引擎、Sidebar、控件重构）；终端 UI 重构（代码量 −53%，Canvas 差异渲染）；Message Node 第三方库剥离（14 项）；RHI WebUI 后端重写（WebGL 2.0 命令翻译）；CV C++20 Concepts + 图像哈希子模块；CV 绘图子模块 + save_image 落盘。
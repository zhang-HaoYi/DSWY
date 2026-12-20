# 方案定稿检查点（规划阶段，尚未进入实现轮）

## 本轮目标
完成「CV截图函数重写与RHI图形API钩子联合开发」方案的只读调研、需求澄清与方案落盘，供接续会话按方案进入实现阶段。

## 调研清单（只读，已消费）
- 子代理 research-cv：CV 截图现状——ScreenCapture 为 DXGI Desktop Duplication+D3D11，550 行、#ifdef _WIN32 整体包裹、start() 竞态、裸 Release 与 ComPtr 混用、40+ 处日志混杂、强耦合 cv::Mat、无测试、无 Linux 入口；全仓无 cv_screenshot 目标与 MYLIB_BUILD_CV 开关，CV 真名 mylib_CV。
- 子代理 research-rhi：RHI 无图形 API 拦截钩子；现有原子槽范式（debug_hook/context_provider_slot/fp16）；DX12 present 在 dx12_context::present()，GL 在 gl_swapchain::present()，VK swapchain 未实现；DX12 交换链 readback_pixels 直接 return false。
- 子代理 research-build：构建开关清单；库目标统一 mylib_ 前缀；mylib_add_library 机制；无 CV 专属开关；测试注册宏 debug_add_test / mylib_add_simple_test；CV/rhi 手册树已存在。
- 子代理 research-runtime：runtime 三库 mylib_runtime / mylib_runtime_memory / mylib_runtime_registry；线程池 runtime::get_pool()（is_initialized 守卫、不自行 init/shut_down）；MemoryToken+BufferPool；TypeRegistry 按 key 注册无参工厂（适合 scheme 分派）；src/rhi 已 PUBLIC 链 mylib_runtime。

## 关键决策（用户权威裁定，原话保留）
- Q1：目标名用 mylib_ 前缀 → mylib_cv_screenshot / mylib_rhi_hook / mylib_cv_screenshot_hook
- Q2 原话：「方案1，但注意，cv自维护的是系统截图方案，但需要确保，同样的api，仅传入的截图方案字段不同时，能在与rhi联合构建下启用dxgl，opengl甚至vk的截图功能。」
- Q3：Linux 接口+软失败空实现，不引 X11
- Q4：保留 cv::Mat 交付
- Q5 原话：「是不用理解偏差？rhi_hook是提供图形化钩子能力的，与cv联合构建时为cv提供dxgl等底层能力，cv侧维护上层逻辑」
- Q6 原话：「emm，目录沿用，这个没问题，但需要为其构建子分支文件夹，开发手册沿用」+「tests/cv/ 沿用小写，这一点就不用了」
- A1 原话：「方案1，但注意，联合构建时用户依然能选择gdi等，另外，system_gdi太笼统，分不清是gdi，gdi+还是bitblt」
- A2：联合目标作聚合链接库
- A3：迁移消费者并删除旧实现
- A4：dx12 值表示 DirectX 后端 → scheme 六值 gdi/gdi_plus/bitblt/dx12/opengl/vulkan
- 新增依赖 1 原话：「runtime为本库基础全局依赖，允许引用期线程池与内存池，注册表等」
- 新增依赖 2 原话：「功能要求：能指定对应的窗口抓取（最好直接抓取窗口而不是全屏然后截图）与全屏抓取。」
- 新增依赖 3 原话：「rhi侧编写要求：新的hook必须完美融入现有rhi（当前，文件编排这里不按历史惯性，我指的是代码上的风格与对现有功能的引用，hook也可以完全独立。）」
- 005xc 原话：「引用runtime有一个预存失败，退出阶段偶发005xc（竞争崩溃）」+ 纠正「无法避免，但为偶发且对逻辑无任何影响，为程序最终的退出阶段，届时所有逻辑都退出了，是线程池与日志模块的退出竞态。」

## 方案与状态
- 方案文件：docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md（含全部新增依赖与 005xc 纠正定性）
- 三个子任务：T1（CV 截图重写，路线 2）、T2（RHI hook，路线 2）、T3（联合聚合库，路线 1），T1/T2 可并发，T3 收尾并做最终质量轮
- 工作区基线：103 项既有未提交改动，本次只动方案文件（docs/compose/plans/...），未碰源码与既有改动
- 当前阶段：方案定稿，出口选择 A（移交），尚未进入实现轮，无实现/质量轮检查点

## 未完成项
- T1/T2/T3 全部实现与质量轮
- 收尾文档（README/CHANGELOG/CONTEXT）与最终 git 提交

## 遗留风险
- 见方案「5. 风险」节；尤其 005xc 为线程池与日志模块退出竞态，偶发、无法避免、对逻辑无影响，验收不归因本次变更
- 工作区 103 项并行改动，构建失败需甄别归属

## 下一步建议
- 接续会话用 longrun adopt 认领方案文件，按 T1/T2/T3 派发实现与质量轮子代理，逐轮写检查点到新会话标识目录

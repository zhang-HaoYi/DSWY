# T3-rhi-vk-skeleton-实现轮

生成时间：2026-11-15T13:06:11.204Z
> 会话：s-f35ec69b56

## 本轮目标
【重启后重建：源=父会话对话记录】建立 vk 后端构建与注册骨架：依赖入册、宏门禁、注册链、auto 顺序、注册≠可用语义、双断言测试、双配置、补链（含父裁决领地扩展）、手册同批。

## 变更文件
- 重建声明：依对话记录重建
- vcpkg.json — 增5依赖（vulkan-headers/loader/validationlayers、shaderc、spirv-reflect）；validationlayers 1.4.328.0 由父会话 overlay 安装
- CMakeLists.txt根 — MYLIB_RHI_VULKAN_ENABLED 唯一事实源（WITH=ON AND find_package(Vulkan)）→ add_compile_definitions(MYLIB_RHI_HAS_VULKAN=1)，与 src/rhi_vulkan 目标存在条件同源同值
- cmake/Variables.cmake + src/CMakeLists.txt — option(MYLIB_RHI_WITH_VULKAN 默认ON)、模块注册表增 rhi_vulkan
- src/rhi_vulkan/{CMakeLists.txt,vk_backend_register.cpp} — 独立静态库1TU，非启用即return
- include/rhi/vulkan/vk_backend.h — vk_features骨架（全false留T4）、register_vulkan_backend 工厂抛 backend_not_implemented、非vk空分支照dx12_backend.h:60-101
- backend_registry.h/force_register_all.h — vulkan前向声明与宏分支
- context.h — auto顺序 Win={dx12,vulkan,gl}/Linux={vulkan,gl}、未注册跳过、vk_no_fallback（已注册vk创建失败原样抛错不回退；DX12/GL既有回退分支逐字节不变）
- tests/rhi/test_rhi_register_fallback.cpp — 双断言动态口径+③骨架语义④auto顺序子集探针⑤C9不回退
- tests/rhi/CMakeLists.txt — vk门禁+补链；tests/CMakeLists.txt、examples/CMakeLists.txt — 目录级 link_libraries(mylib_rhi_vulkan)（父裁决领地扩展）；tests/ui/CMakeLists.txt — FetchContent benchmark 取出/恢复隔离
- docs/开发手册/rhi/vulkan/vk_backend.md — 同批同构

## 关键决策
（无）

## 验证方式与结果
带vk：30目标（mylib_rhi_vulkan+tests/rhi 22+tests/engine 7）链接全过 LNK2001=0；novk（-DMYLIB_RHI_WITH_VULKAN=OFF）配置编译过、日志「Vulkan 后端未启用…跳过」；两树 register_fallback 全绿（骨架期 [INFO] create(vulkan) message: backend_not_implemented；auto探针 {dx12,vulkan}→directx12、{vulkan,gl}→vulkan、no-vk {dx12,gl}→directx12）；Q门禁4证据（Export/*.cmake 0命中、宏唯一定义点根:142、源码CMake零INTERFACE_、探针已删）；tests/rhi 21项20过

## 未完成项
- test_rhi_dx12 两既存红（novk 新树同样复现，非 T3 引入）
- cmake/InstallRules.cmake 导出集未收录 mylib_rhi_vulkan — 领地外，用 $<BUILD_INTERFACE:> 伞状绕开，挂 T9/T11 补一行
- Linux auto 顺序仅源码级证据（首期非验收平台）
- validation 注入与零error门禁属 T4（C15）

## 遗留风险
- 目录级 link_libraries 补链口径：tests/examples 已覆盖，独立 exe 工程若撞 LNK2001 按 if(TARGET) 同款补链
- C9 行为变化：Win auto 中 dx12 注册但创建失败→vk 直接抛错不落 GL（方案规定口径），T10 回退策略评审须向用户明示
- 与 v3 车道共享主 build/ 并发竞态需容忍重试

## 下一步建议
质量轮；T4 可开工

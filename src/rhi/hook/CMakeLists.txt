# ==============================================================================
# rhi::hook 子库构建配置（T2，方案 §6 T2 / C1 / C6 / C14 / C16）
# ==============================================================================
# mylib_rhi_hook 是独立 STATIC 库，用统一 mylib_add_library 创建（NAME 前缀由
# 函数自动加 mylib_，目标真名 mylib_rhi_hook）。
#
# 依赖纪律（硬约束）：
#   · 只依赖 rhi（复用 backend_type / context / device / swapchain / backend_registry）
#     与 runtime 三库（线程池 + MemoryToken/BufferPool + registry）；
#     依赖保持单向，本子库不反向依赖任何上层图像/视觉模块（方案 C6）。
#   · 开关 RHI_HOOK_ENABLE 由 rhi_hook_config.h 从中立头派生（与 RHI_DEBUG_ENABLE
#     同源），关闭态整头为空，平台实现 TU 也整段 #if 掉（零符号、零成本）。
#
# DX12/GL 的平台实现是头文件内联 + 一个转型/调度 .cpp，本身不依赖任何后端
# 注册 TU；需要真实设备时由宿主链接对应后端库（与本构建其余部分同款纪律）。

set(MYLIB_RHI_HOOK_SOURCES
    rhi_hook.cpp
    rhi_hook_dx12.cpp
    rhi_hook_gl.cpp
)

set(MYLIB_RHI_HOOK_HEADERS
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/rhi_hook.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/rhi_hook_config.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/rhi_hook_types.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/dx12_present_hook.h
    ${CMAKE_SOURCE_DIR}/include/rhi/hook/gl_present_hook.h
)

mylib_add_library(
    NAME rhi_hook
    TYPE STATIC
    SOURCES ${MYLIB_RHI_HOOK_SOURCES}
    HEADERS ${MYLIB_RHI_HOOK_HEADERS}
    DEPENDS rhi runtime runtime_memory runtime_registry
)

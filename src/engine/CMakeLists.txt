# ==============================================================================
# 游戏引擎基建模块构建配置（engine/core；r1 坐标层为 header-only，r2 起建库）
# r2 上下文宿主层：物理上下文池 + rhi 工厂透明接入提供器（context_host.cpp）
# ==============================================================================

# 引擎核心库：r1 仅头文件层未建 target；r2 宿主带物理池状态与宿主上下文类，
# 收敛为静态库 mylib_engine（暴露头仍为 include/engine/core/context_host.h）。
mylib_add_library(
    NAME engine
    SOURCES context_host.cpp
    DEPENDS rhi message
)

# ── 后端补链与 USE_GLFW（与 tests/rhi 同款口径）──────────────────────────────
# 1) 触达 backend_registry::instance() 的 TU 在全局存在性宏下引用「本构建全部
#    已构建后端」的 register_backend 符号 ⇒ 逐个补链已存在的后端目标。
# 2) USE_GLFW 是 mylib_rhi_opengl 的 PRIVATE 定义不传递；本目标编译 gl 隐藏
#    共享窗口分支须自行定义，且条件须与其一致（目标存在 + glfw3 找到），
#    否则宿主 GL 分支与 rhi_opengl 的 gl_context 实现口径分裂。
if(TARGET mylib_rhi_opengl)
    target_link_libraries(mylib_engine PRIVATE mylib_rhi_opengl)
    find_package(glfw3 QUIET)
    if(glfw3_FOUND)
        target_compile_definitions(mylib_engine PRIVATE USE_GLFW)
    endif()
endif()
if(WIN32 AND TARGET mylib_rhi_dx12)
    target_link_libraries(mylib_engine PRIVATE mylib_rhi_dx12)
endif()

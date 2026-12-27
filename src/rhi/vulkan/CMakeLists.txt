# ==============================================================================
# Vulkan 后端模块构建配置（DSWY 三段结构）
# 提供 Vulkan 渲染后端注册实现（src/rhi/vulkan）
#
# 门禁 = 开关 + 依赖（非平台门禁）：
#   DSWY_RHI_VULKAN_ENABLED 由根 CMakeLists 在 add_subdirectory(src) 前按
#   「DSWY_RHI_WITH_VULKAN=ON 且 find_package(Vulkan) 成功（vulkan-loader +
#   vulkan-headers）」计算一次，同时驱动全局宏 DSWY_RHI_HAS_VULKAN；
#   宏与本目标的存在条件严格一致（同源同值）。
#   开关 OFF / 依赖缺失 ⇒ 直接 return() 跳过，不建目标、不定义宏。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

if(NOT DSWY_RHI_VULKAN_ENABLED)
    message(STATUS "Vulkan 后端未启用（DSWY_RHI_WITH_VULKAN=OFF 或 Vulkan 依赖缺失），跳过")
    return()
endif()

set(DSWY_RHI_VULKAN_SOURCES
    vk_backend_register.cpp
)

set(DSWY_RHI_VULKAN_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

set(DSWY_RHI_VULKAN_PRIVATE_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

dswy_add_library(
    NAME rhi_vulkan
    SOURCES ${DSWY_RHI_VULKAN_SOURCES}
    DEPENDS rhi message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 回写）
# ------------------------------------------------------------------------------
set(MYLIB_RHI_VULKAN_SOURCES "${DSWY_RHI_VULKAN_SOURCES}")
set(MYLIB_RHI_VULKAN_PUBLIC_INCLUDE_DIRS "${DSWY_RHI_VULKAN_PUBLIC_INCLUDE_DIRS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_RHI_VULKAN_REAL_TARGET dswy_rhi_vulkan)

target_include_directories(${_DSWY_RHI_VULKAN_REAL_TARGET}
    PUBLIC ${DSWY_RHI_VULKAN_PUBLIC_INCLUDE_DIRS}
)

target_compile_definitions(${_DSWY_RHI_VULKAN_REAL_TARGET}
    PRIVATE ${DSWY_RHI_VULKAN_PRIVATE_COMPILE_DEFS}
)

# Vulkan loader（门禁已通过，目标必在）：PRIVATE 链接
if(TARGET Vulkan::Vulkan)
    target_link_libraries(${_DSWY_RHI_VULKAN_REAL_TARGET} PRIVATE Vulkan::Vulkan)
elseif(TARGET Vulkan::Loader)
    target_link_libraries(${_DSWY_RHI_VULKAN_REAL_TARGET} PRIVATE Vulkan::Loader)
endif()

set_target_properties(${_DSWY_RHI_VULKAN_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

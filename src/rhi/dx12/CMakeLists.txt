# ==============================================================================
# DirectX12 后端模块构建配置（DSWY 三段结构）
# 提供 DirectX12 渲染后端注册实现（src/rhi/dx12）
# Windows 平台专用
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

if(NOT WIN32)
    message(STATUS "DirectX12 后端仅在 Windows 平台可用，跳过")
    return()
endif()

set(DSWY_RHI_DX12_SOURCES
    dx12_backend_register.cpp
)

set(DSWY_RHI_DX12_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

set(DSWY_RHI_DX12_PRIVATE_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

dswy_add_library(
    NAME rhi_dx12
    SOURCES ${DSWY_RHI_DX12_SOURCES}
    DEPENDS rhi message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 回写）
# ------------------------------------------------------------------------------
set(MYLIB_RHI_DX12_SOURCES "${DSWY_RHI_DX12_SOURCES}")
set(MYLIB_RHI_DX12_PUBLIC_INCLUDE_DIRS "${DSWY_RHI_DX12_PUBLIC_INCLUDE_DIRS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_RHI_DX12_REAL_TARGET dswy_rhi_dx12)

target_include_directories(${_DSWY_RHI_DX12_REAL_TARGET}
    PUBLIC ${DSWY_RHI_DX12_PUBLIC_INCLUDE_DIRS}
)

target_compile_definitions(${_DSWY_RHI_DX12_REAL_TARGET}
    PRIVATE ${DSWY_RHI_DX12_PRIVATE_COMPILE_DEFS}
)

# Windows 平台库依赖
target_link_libraries(${_DSWY_RHI_DX12_REAL_TARGET}
    PUBLIC d3d12 dxgi dxguid
)

set_target_properties(${_DSWY_RHI_DX12_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

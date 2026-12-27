# DirectX12 后端模块构建配置
# 提供 DirectX12 渲染后端实现
# Windows 平台专用

if(NOT WIN32)
    message(STATUS "DirectX12 后端仅在 Windows 平台可用，跳过")
    return()
endif()

# DirectX12 后端库
add_library(dswy_rhi_dx12 STATIC
    dx12_backend_register.cpp
)
add_library(mylib_rhi_dx12 ALIAS dswy_rhi_dx12)

target_include_directories(dswy_rhi_dx12
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>
)

# 依赖 RHI 核心接口
target_link_libraries(dswy_rhi_dx12
    PUBLIC dswy_rhi
    PRIVATE dswy_message
)

# Windows 平台库依赖
target_link_libraries(dswy_rhi_dx12
    PUBLIC
        d3d12
        dxgi
        dxguid
)

# 编译定义
target_compile_definitions(dswy_rhi_dx12
    PRIVATE
        MYLIB_EXPORTS
)

# 设置属性
set_target_properties(dswy_rhi_dx12 PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
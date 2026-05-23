# rhi 模块构建配置
# 渲染硬件接口模块（依赖 message, config, file）

add_library(mylib_rhi INTERFACE)

target_include_directories(mylib_rhi INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

# 依赖
target_link_libraries(mylib_rhi INTERFACE 
    mylib_message 
    mylib_config 
    mylib_file
)

# Windows 平台 DirectX 12 依赖
if(WIN32)
    target_link_libraries(mylib_rhi INTERFACE d3d12 dxgi dxguid)
endif()

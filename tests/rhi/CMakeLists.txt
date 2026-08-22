# ==============================================================================
# RHI 渲染后端 / WebUI 测试
# 可执行程序统一输出至 tests/release/rhi
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/rhi
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/rhi")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/rhi")

mylib_add_simple_test(test_rhi              rhi)
mylib_add_simple_test(test_resource_manager rhi)
mylib_add_simple_test(test_webui_types      rhi)
mylib_add_simple_test(test_webui_buffer     rhi)
mylib_add_simple_test(test_webui_texture    rhi)
mylib_add_simple_test(test_webui_device     rhi)
mylib_add_simple_test(test_http_server      rhi)
mylib_add_simple_test(test_websocket_server rhi)
mylib_add_simple_test(test_command_queue    rhi)
mylib_add_simple_test(test_command_bridge   rhi)

# RHI WebUI 后端可视化测试
mylib_add_executable(
    NAME test_rhi_web
    SOURCES test_rhi_web.cpp
    DEPENDS rhi message
)
target_include_directories(test_rhi_web PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME test_rhi_web COMMAND test_rhi_web)

# RHI DirectX12 后端（Windows 专用）
if(WIN32)
    mylib_add_simple_test(test_rhi_dx12 rhi_dx12 debug_test)
endif()

# RHI OpenGL 后端
if(OpenGL_FOUND AND glfw3_FOUND)
    mylib_add_simple_test(test_rhi_opengl rhi_opengl)
else()
    mylib_add_simple_test(test_rhi_opengl message)
endif()

# DX12 显存缓冲池单元测试（Windows + DX12 目标可用时）
if(WIN32 AND TARGET mylib_rhi_dx12)
    mylib_add_executable(
        NAME test_dx12_buffer_pool
        SOURCES test_dx12_buffer_pool.cpp
        DEPENDS rhi rhi_dx12 debug_test message
    )
    add_test(NAME test_dx12_buffer_pool COMMAND test_dx12_buffer_pool)
endif()

# HLSL 编译工具（开发辅助程序，不注册 CTest）
if(WIN32 AND MSVC)
    add_executable(test_hlsl_compile test_hlsl_compile.cpp)
    target_link_libraries(test_hlsl_compile PRIVATE d3dcompiler)
endif()

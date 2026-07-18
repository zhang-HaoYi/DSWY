# RHI 后端模块构建配置
# 提供 RHI 渲染后端实现
# 依赖 mylib_rhi 模块

find_package(OpenGL QUIET)
find_package(GLEW QUIET)

if(NOT OpenGL_FOUND)
    message(STATUS "OpenGL 未找到，跳过 UI RHI 后端")
    return()
endif()

if(NOT GLEW_FOUND)
    message(STATUS "GLEW 未找到，跳过 UI RHI 后端")
    message(STATUS "  请安装: vcpkg install glew")
    return()
endif()

add_library(mylib_ui_rhi STATIC
    rhi_backend_register.cpp
    rhi_ui_context.cpp
    rhi_ui_font_impl.cpp
    rhi_ui_renderer.cpp
    rhi_ui_texture_impl.cpp
    glyph_atlas.cpp
    stb_impl.cpp
)

target_include_directories(mylib_ui_rhi
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
)

target_link_libraries(mylib_ui_rhi
    PUBLIC mylib_UI mylib_rhi
    PRIVATE mylib_message OpenGL::GL GLEW::GLEW
)

set_target_properties(mylib_ui_rhi PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

message(STATUS "UI RHI 后端已启用")
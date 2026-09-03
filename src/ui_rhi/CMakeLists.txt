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

# S4.5 窗口属性补齐：有 SDL2 时允许 rhi_ui_context 通过 SDL 原生 API 下发窗口属性
find_package(SDL2 QUIET)
if(SDL2_FOUND)
    target_link_libraries(mylib_ui_rhi PRIVATE SDL2::SDL2)
    target_compile_definitions(mylib_ui_rhi PRIVATE MYLIB_SDL2_FOUND)
endif()

set_target_properties(mylib_ui_rhi PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

message(STATUS "UI RHI 后端已启用")
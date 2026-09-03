# ui_core 模块构建配置
# 多窗口系统核心实现

find_package(SDL2 QUIET)

add_library(mylib_ui_core STATIC
    window_context.cpp
    window_manager.cpp
    window_titlebar.cpp
    window_theme.cpp
    ui_html_serializer.cpp
    ui_html_loader.cpp
    js_animation_bridge.cpp
    widget_parser.cpp
    declarative/theme_resolver.cpp
    declarative/compiler.cpp
    declarative/layout_solver.cpp
    declarative/async.cpp
    declarative/html_semantic.cpp
    declarative/js_binding.cpp
    declarative/frameless_window.cpp
)

target_include_directories(mylib_ui_core
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_ui_core
    PUBLIC mylib_UI mylib_id
    PRIVATE mylib_message mylib_parser mylib_runtime
)

if(SDL2_FOUND)
    target_link_libraries(mylib_ui_core PRIVATE SDL2::SDL2)
    target_compile_definitions(mylib_ui_core PRIVATE MYLIB_SDL2_FOUND)
endif()

# MSVC: 强制同步 PDB 写入，配合 /MP 多进程编译防止 C1041 竞争
if(MSVC)
    target_compile_options(mylib_ui_core PRIVATE /FS)
endif()

# 设置导出宏
target_compile_definitions(mylib_ui_core PRIVATE MYLIB_EXPORTS)

# 设置符号可见性
set_target_properties(mylib_ui_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# 安装规则由 cmake/InstallRules.cmake 统一处理
# ==============================================================================
# UI 模块测试（终端 UI + Window UI + HTML 布局）
# 可执行程序统一输出至 build/tests/<构建类型>/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/ui
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ui")

# 终端 UI 测试
mylib_add_simple_test(test_terminal_ui ui_terminal debug_test message)

# 跨平台控制台写入器测试
mylib_add_executable(
    NAME test_console_writer
    SOURCES test_console_writer.cpp
    DEPENDS ui_terminal debug_test
)
add_test(NAME test_console_writer COMMAND test_console_writer)

# ANSI 转义序列优化器测试
mylib_add_executable(
    NAME test_ansi_optimizer
    SOURCES test_ansi_optimizer.cpp
    DEPENDS ui_terminal debug_test
)
add_test(NAME test_ansi_optimizer COMMAND test_ansi_optimizer)

# 终端 UI 控件测试（重构后使用 debug::test 框架）
mylib_add_simple_test(test_terminal_spinner  debug_test message)
mylib_add_simple_test(test_terminal_list_view  debug_test message)
mylib_add_simple_test(test_terminal_tree_view  debug_test message)

# 新控件单元测试（container, split_panel, scroll_view, popup_menu, text_editor,
# code_renderer, markdown_renderer, console_output, i18n_label）
mylib_add_simple_test(test_terminal_new_controls ui_core debug_test message)

# Canvas双缓冲和差异渲染验证测试
mylib_add_simple_test(test_canvas_diff ui_core ui_terminal debug_test message)

# 统一控件树（控件文本）模块测试
mylib_add_executable(
    NAME test_ui_widget_tree
    SOURCES test_ui_widget_tree.cpp
    DEPENDS ui_core debug_test
)
add_test(NAME test_ui_widget_tree COMMAND test_ui_widget_tree)

# 终端 UI HTML 控件文本解析测试
mylib_add_executable(
    NAME test_terminal_html
    SOURCES test_terminal_html.cpp
    DEPENDS ui_core ui_terminal message debug_test
)
add_test(NAME test_terminal_html COMMAND test_terminal_html)

# 终端 UI HTML 控件文本解析 —— 可视化（文本快照）验证
mylib_add_executable(
    NAME test_terminal_html_visual
    SOURCES test_terminal_html_visual.cpp
    DEPENDS ui_core ui_terminal message debug_test
)
add_test(NAME test_terminal_html_visual COMMAND test_terminal_html_visual)

# 主题切换与动画兼容性测试
mylib_add_executable(
    NAME test_theme_animation
    SOURCES test_theme_animation.cpp
    DEPENDS ui_core debug_test
)
add_test(NAME test_theme_animation COMMAND test_theme_animation)

# Window UI 统一流式测试程序
mylib_add_executable(
    NAME test_window_ui
    SOURCES test_window_ui.cpp
    DEPENDS ui_core message
)
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(test_window_ui PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(test_window_ui PRIVATE MYLIB_UI_SDL2_ENABLED)
elseif(TARGET mylib_ui_rhi)
    target_link_libraries(test_window_ui PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    )
    target_compile_definitions(test_window_ui PRIVATE MYLIB_UI_RHI_ENABLED)
endif()
add_test(NAME test_window_ui COMMAND test_window_ui)

# 声明式主题令牌（theme tokens）解析与失效订阅测试（S0）
mylib_add_simple_test(test_theme_tokens ui_core debug_test message)

# 声明式地基测试（S1）：ui_node IR / DSL / 数据绑定 / 声明式编译器
mylib_add_simple_test(test_declarative_basic ui_core debug_test message)

# 声明式布局引擎测试（S2）：box_solver 两趟求解 + 编译器写回 bounds
mylib_add_simple_test(test_declarative_layout ui_core debug_test message)

# 声明式异步调度与回投测试（S3）：post / post_to_ui / drain / mount_view
mylib_add_simple_test(test_declarative_async ui_core debug_test message)

# 声明式 HTML 语义声明 + JS 声明式绑定测试（S4）
mylib_add_executable(
    NAME test_html_semantic
    SOURCES test_html_semantic.cpp
    DEPENDS ui_core debug_test message parser
)
add_test(NAME test_html_semantic COMMAND test_html_semantic)

# 声明式无边框窗口外壳 + RHI 窗口属性测试（S4.5）
mylib_add_simple_test(test_frameless_window ui_core debug_test message)
# frame窗口工厂引用 window_manager，其 obj 依赖 SDL_image / SDL_ttf 符号，需补链
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(test_frameless_window PRIVATE
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
endif()
if(TARGET mylib_ui_rhi)
    target_link_libraries(test_frameless_window PRIVATE mylib_ui_rhi)
    target_compile_definitions(test_frameless_window PRIVATE MYLIB_UI_RHI_ENABLED)
    # rhi_ui_context 翻译单元引用 OpenGL/GLEW（ui_rhi 中为 PRIVATE 链接，需在此补链）
    if(TARGET OpenGL::GL)
        target_link_libraries(test_frameless_window PRIVATE OpenGL::GL)
    endif()
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_frameless_window PRIVATE GLEW::GLEW)
    endif()
endif()

# Dock 停靠系统测试
mylib_add_executable(
    NAME test_dock_system
    SOURCES test_dock_system.cpp
    DEPENDS ui_core message debug_test
)
add_test(NAME test_dock_system COMMAND test_dock_system)

# Window UI HTML 文本化布局保存/加载器测试
mylib_add_executable(
    NAME test_ui_html_layout
    SOURCES test_ui_html_layout.cpp
    DEPENDS ui_core debug_test
)
add_test(NAME test_ui_html_layout COMMAND test_ui_html_layout)

# Window UI HTML 布局可视化测试（默认命令行，--visual 打开真实窗口）
mylib_add_executable(
    NAME test_ui_html_visual
    SOURCES test_ui_html_visual.cpp
    DEPENDS ui_core debug_test
)
if(TARGET mylib_ui_sdl2)
    target_link_libraries(test_ui_html_visual PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
endif()
add_test(NAME test_ui_html_visual COMMAND test_ui_html_visual)

# ==============================================================================
# 终端渲染性能 Benchmark（使用 Google Benchmark）
# 编译方式：cmake --build build --target benchmark_terminal
# 运行方式：build/tests/<构建类型>/ui/benchmark_terminal
# ==============================================================================
include(FetchContent)
FetchContent_Declare(
    googlebenchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.9.3
)
# 禁用 benchmark 的测试以节省构建时间
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googlebenchmark)

add_executable(benchmark_terminal
    benchmark_terminal_render.cpp
)
target_link_libraries(benchmark_terminal
    PRIVATE mylib_ui_terminal benchmark::benchmark benchmark::benchmark_main
)

# HTML + JS 动画绑定测试（条件编译）
if(MYLIB_PARSER_ENABLE_JS)
    mylib_add_executable(
        NAME test_ui_html_js_animation
        SOURCES test_ui_html_js_animation.cpp
        DEPENDS parser ui_core debug_test
    )
    if(TARGET mylib_ui_sdl2)
        target_link_libraries(test_ui_html_js_animation PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        )
    endif()
    target_link_directories(test_ui_html_js_animation PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_ui_html_js_animation PRIVATE qjs)
    add_test(NAME test_ui_html_js_animation COMMAND test_ui_html_js_animation)
endif()

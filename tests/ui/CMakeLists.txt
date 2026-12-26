# ==============================================================================
# UI 模块测试（终端 UI + Window UI + HTML 布局）
# 可执行程序统一输出至 build/tests/<构建类型>/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/ui
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ui")

# T6: 双侧自动省略号截断与独立悬浮气泡 tooltip 测试
mylib_add_simple_test(test_window_tooltip ui_core debug_test message)
# 经 scene -> window_manager 引用 SDL_image / SDL_ttf 符号，且需禁用 SDL_main 改写
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_compile_definitions(test_window_tooltip PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(test_window_tooltip PRIVATE
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
endif()
mylib_add_simple_test(test_terminal_tooltip ui_core ui_terminal debug_test message)
mylib_add_simple_test(test_ui_tooltip_symmetry ui_core ui_terminal debug_test message parser)

# 终端 UI 测试
mylib_add_simple_test(test_terminal_ui ui_terminal debug_test message)

# 终端输入链 UTF-8 兼容与 Ctrl+V 粘贴测试
mylib_add_simple_test(test_terminal_input_utf8 ui_terminal debug_test message)

# 终端 Ctrl 组合键码翻译测试（Windows 控制键状态位与 POSIX 控制字节两条通路）
mylib_add_simple_test(test_terminal_ctrl_keys ui_terminal debug_test message)

# 终端 VT 鼠标跟踪与鼠标报文解码测试（T9：模式开关 / SGR 与基础报文解码 /
# 按键序列组装 / 鼠标语义码页与文本输入排除）
mylib_add_simple_test(test_terminal_mouse ui_terminal debug_test message)

# 终端布局分区工具测试（T9 分栏反哺：比例钳制 + 矩形二分）
mylib_add_simple_test(test_terminal_layout ui_terminal debug_test message)

# 终端控件统一鼠标虚接口、悬浮态与滚轮反哺测试（T10A）
mylib_add_simple_test(test_terminal_control_mouse ui_terminal debug_test message)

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
mylib_add_simple_test(test_terminal_spinner  ui_terminal debug_test message)
mylib_add_simple_test(test_terminal_list_view  ui_terminal debug_test message)
mylib_add_simple_test(test_terminal_tree_view  ui_terminal debug_test message)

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
# 上面这个是**引导式人工验收程序，不是自动化测试**：开屏导航界面 + 数字键跳转，
# 30 项验收全靠人看窗口、按鼠标键盘逐项判定，无头运行没有窗口也没有输入，只会
# SegFault 或 Timeout，把全量 CTest 结论污染成失败。
# 处置与 tests/cv/CMakeLists.txt:42-45（test_cv_camera_interpolation /
# test_cv_camera_upscale / test_cv_stereo_camera）同范式：DISABLED TRUE 从默认
# CTest 集摘出，同时打 LABELS "interactive" 让它们仍可被成组列出
# （ctest -N -L interactive 可见，输出带 "(Disabled)" 标记，自解释"存在且有意不
# 自动跑"）。目标本身照常构建，手动验收方式不变：
#   cmake --build build --target test_window_ui
#   build/tests/<配置>/ui/test_window_ui.exe
# 注意 DISABLED 不可被 -R 覆盖（ctest -R test_window_ui 仍报 "Not Run (Disabled)"）。
set_tests_properties(test_window_ui PROPERTIES
    DISABLED TRUE
    LABELS "interactive")

# 声明式主题令牌（theme tokens）解析与失效订阅测试（S0）
mylib_add_simple_test(test_theme_tokens ui_core debug_test message)

# 声明式地基测试（S1）：ui_node IR / DSL / 数据绑定 / 声明式编译器
mylib_add_simple_test(test_declarative_basic ui_core debug_test message)
# 经 scene 联动 window_manager 的 SDL_image / SDL_ttf 符号
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_compile_definitions(test_declarative_basic PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(test_declarative_basic PRIVATE
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
endif()

# 声明式布局引擎测试（S2）：box_solver 两趟求解 + 编译器写回 bounds
mylib_add_simple_test(test_declarative_layout ui_core debug_test message)

# 声明式异步调度与回投测试（S3）：post / post_to_ui / drain / mount_view
mylib_add_simple_test(test_declarative_async ui_core debug_test message)

# 声明式可重排视图测试（T1）：mount + relayout + 标题栏抹除（无窗口）
mylib_add_simple_test(test_window_ui_declarative ui_core debug_test message)
# 测试经 scene::init_titlebar 引用 window_titlebar，其 obj 可能联动 window_manager，
# 后者依赖 SDL_image / SDL_ttf 符号，需补链（与 test_frameless_window 相同处理）。
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_compile_definitions(test_window_ui_declarative PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(test_window_ui_declarative PRIVATE
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
endif()

# 声明式 HTML 语义声明 + JS 声明式绑定测试（S4）
mylib_add_executable(
    NAME test_html_semantic
    SOURCES test_html_semantic.cpp
    DEPENDS ui_core debug_test message parser
)
add_test(NAME test_html_semantic COMMAND test_html_semantic)
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_compile_definitions(test_html_semantic PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(test_html_semantic PRIVATE
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
endif()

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

# T2 SDL2 资源析构安全集成验证（命令行触发真实后端 init+shutdown）。
# 创建真实（可隐藏）SDL 窗口验证 m_owns_renderer / 共享 stats 块不再二次释放，
# 不作为依赖图形环境的常规 CTest 注册（避免无头环境失败），仅手动/CI 显式运行。
if(TARGET mylib_ui_core AND SDL2_FOUND)
    mylib_add_executable(
        NAME test_sdl2_destructor_safety
        SOURCES test_sdl2_destructor_safety.cpp
    )
    target_include_directories(test_sdl2_destructor_safety PRIVATE
        ${PROJECT_SOURCE_DIR}/include
        ${PROJECT_SOURCE_DIR}/lib
    )
    # 注意：sdl2_context/sdl2_device 均为头文件实现（无 mylib_ui_sdl2 必要符号）。
    # 仅链接 SDL2（不含 SDL2main，避免其 WinMain→SDL_main 与测试自带 main 冲突，
    # sdl2_context.h 已定义 SDL_MAIN_HANDLED）。
    target_link_libraries(test_sdl2_destructor_safety PRIVATE
        SDL2::SDL2
    )
    # SDL2_image / SDL2_ttf 目标名兼容（vcpkg 静态库使用 -static 后缀）。
    # 测试 TU 直接引用 IMG_* / TTF_* 符号，需在本目标显式补链。
    if(TARGET SDL2_image::SDL2_image)
        target_link_libraries(test_sdl2_destructor_safety PRIVATE SDL2_image::SDL2_image)
    elseif(TARGET SDL2_image::SDL2_image-static)
        target_link_libraries(test_sdl2_destructor_safety PRIVATE SDL2_image::SDL2_image-static)
    endif()
    if(TARGET SDL2_ttf::SDL2_ttf)
        target_link_libraries(test_sdl2_destructor_safety PRIVATE SDL2_ttf::SDL2_ttf)
    elseif(TARGET SDL2_ttf::SDL2_ttf-static)
        target_link_libraries(test_sdl2_destructor_safety PRIVATE SDL2_ttf::SDL2_ttf-static)
    endif()
endif()

# Dock 停靠系统测试
mylib_add_executable(
    NAME test_dock_system
    SOURCES test_dock_system.cpp
    DEPENDS ui_core message debug_test
)
add_test(NAME test_dock_system COMMAND test_dock_system)

# ==============================================================================
# WindowUI 声明式 + 无阻塞重构 · 验收 Demo（交互式，命令行参数或菜单选后端）
# -------------------------------------------------------------
# 后端选择：1=SDL2（推荐命令行验收）、2=RHI(OpenGL)、3=RHI(DirectX12)。
#   命令行 `window_ui_demo 2` / `--gl` / `--backend=3` 直接指定；无参数时弹非阻塞菜单
#   （_kbhit 轮询，5s 超时默认 SDL2），不再以 std::cin 阻塞。
#   - SDL2 路径走 window_manager::create_window + declarative::view，命令行即可交互
#     验收（声明式 UI / 主题令牌 / 无阻塞回投 / 无边框标题栏 / resize 重排）。
#   - RHI 路径经 window_manager::register_window(adapter) 接入；DX12 走 RHI-only 原生
#     HLSL 出图链路；需 GPU/图形会话，无头/CI 下打印说明优雅退出，标记手动验收。
# 不作为常规 CTest（图形/交互依赖），按目标单独构建/运行：
#   cmake --build build --target window_ui_demo
# 注意：不注册 add_test，避免无头自动化失败。
# ==============================================================================
mylib_add_executable(
    NAME window_ui_demo
    SOURCES window_ui_demo.cpp
    DEPENDS ui_core debug_test message
)
# SDL2 后端（WHOLE_ARCHIVE 保证 sdl2_backend_register 静态注册生效，
# 与 test_window_ui 一致；mylib_ui_sdl2 内含 SDL2main 提供命令行入口）
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(window_ui_demo PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(window_ui_demo PRIVATE MYLIB_UI_SDL2_ENABLED)
endif()
# 声明式 scene 调用了 window_titlebar，其 obj 联动 window_manager；后者依赖
# SDL_image / SDL_ttf 符号，需补链（与 test_frameless_window 相同处理）。
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(window_ui_demo PRIVATE
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
endif()
# RHI(OpenGL/DirectX12) 后端：注册窗口路径，链接 mylib_ui_rhi 并补 OpenGL/GLEW
if(TARGET mylib_ui_rhi)
    target_link_libraries(window_ui_demo PRIVATE mylib_ui_rhi)
    target_compile_definitions(window_ui_demo PRIVATE MYLIB_UI_RHI_ENABLED)
    if(TARGET OpenGL::GL)
        target_link_libraries(window_ui_demo PRIVATE OpenGL::GL)
    endif()
    if(TARGET GLEW::GLEW)
        target_link_libraries(window_ui_demo PRIVATE GLEW::GLEW)
    endif()
endif()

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
# T3 Vulkan 符号面补链隔离：tests/ 目录级的 link_libraries(mylib_rhi_vulkan)
# 会随目录属性继承给本目录后续创建的全部目标，但 googlebenchmark 是第三方
# 工程且自带 install(EXPORT)/export()——继承后生成阶段会报
# 「requires target "mylib_rhi_vulkan" that is not in any export set」。
# 故取出继承值、临时清空本目录属性，让 FetchContent 只创建无补链的 benchmark
# 目标，完成后恢复（benchmark_terminal 等本目录目标仍正常获得补链）。
get_property(_MYLIB_TESTS_INHERITED_LINK_LIBS DIRECTORY PROPERTY LINK_LIBRARIES)
set_property(DIRECTORY PROPERTY LINK_LIBRARIES "")
FetchContent_MakeAvailable(googlebenchmark)
set_property(DIRECTORY PROPERTY LINK_LIBRARIES "${_MYLIB_TESTS_INHERITED_LINK_LIBS}")
unset(_MYLIB_TESTS_INHERITED_LINK_LIBS)

add_executable(benchmark_terminal
    benchmark_terminal_render.cpp
)
target_link_libraries(benchmark_terminal
    PRIVATE mylib_ui_terminal benchmark::benchmark benchmark::benchmark_main
)

# 说明：旧坐标快照 HTML 机制及其测试（test_ui_html_layout / test_ui_html_visual /
# test_ui_html_js_animation）已移除，由 ui::declarative::semantic（html_semantic）+ js_binding 取代。

# T2 反哺：property_grid 属性表格控件单元测试
# 覆盖：可见列表 DFS/展开折叠、回声安全（set_row_value 不触发回调）、
#       底部按钮组使能联动、remove_row 递归删除
mylib_add_simple_test(test_property_grid ui_core debug_test message)

# T6 反哺：scroll_list 通用滚动条拖动与命中单元测试
# 覆盖：mouse_motion 拖动真实更新 offset、滑块/轨道命中判定、clamp 边界、
#       指针移出控件仍继续拖动、内容不足一屏不命中滚条
mylib_add_simple_test(test_scroll_list_scrollbar ui_core debug_test message)

# ==============================================================================
# test_ui 聚合构建目标（STANDARDS §4.6）：库代码变更后一键回归本目录全部测试
# ==============================================================================
add_custom_target(test_ui DEPENDS
    test_terminal_ui test_terminal_input_utf8 test_terminal_ctrl_keys
    test_terminal_mouse test_terminal_layout test_terminal_control_mouse
    test_console_writer test_ansi_optimizer test_terminal_spinner
    test_terminal_list_view test_terminal_tree_view test_terminal_new_controls
    test_canvas_diff test_ui_widget_tree test_terminal_html test_terminal_html_visual
    test_theme_animation test_window_ui test_theme_tokens test_declarative_basic
    test_declarative_layout test_declarative_async test_window_ui_declarative
    test_html_semantic test_frameless_window test_sdl2_destructor_safety
    test_dock_system test_property_grid test_scroll_list_scrollbar
    test_window_tooltip test_terminal_tooltip test_ui_tooltip_symmetry
)

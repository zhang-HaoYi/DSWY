# examples/云杼/模型预览/CMakeLists.txt
# 云杼「模型预览」—— 终端 UI（mylib_ui_terminal）选模型/后端，窗口（SDL2 栈）显示网格几何。
#
# 构建：cmake --build build --target model_preview
# 运行：build/bin/<配置>/云杼/模型预览.exe
#
# D1 裸 add_executable 三件套：
#   · target 名用 ASCII（model_preview），OUTPUT_NAME 落中文「模型预览」——
#     中文 target 名在 CMake/MSBuild 链有风险，先例（大庚剑阵）用中文目录做输出落位。
#   · 链 mylib_ui_terminal mylib_message mylib_engine mylib_ui_core
#     + WHOLE_ARCHIVE mylib_ui_sdl2 mylib_ui_rhi（静态注册器不被剥除）
#     + SDL2 兼容式 + OpenGL::GL + GLEW::GLEW +（WIN32）d3d12 dxgi dxguid
#     + WHOLE_ARCHIVE mylib_rhi_opengl +（WIN32）WHOLE_ARCHIVE mylib_rhi_dx12（符号面补链）。
#   · 门禁（贴 tests/engine r3 配方）：SDL2::SDL2 + 三 ui 目标 + OpenGL/GLEW 缺则 return()。
#   · CONSOLE 子系统（终端 UI 必须有控制台，普通 add_executable 默认即 CONSOLE）。
#   · 输出 bin/<配置>/云杼/；POST_BUILD 复制 tests/engine/res → exe 旁 res/（fixture 单一来源，D15 先例）。

# ── 门禁：SDL2 + ui 目标 + OpenGL/GLEW 不满足则整体跳过本目标（不判失败）──
if(NOT (TARGET SDL2::SDL2 AND TARGET mylib_ui_terminal AND TARGET mylib_ui_core AND
        TARGET mylib_ui_sdl2 AND TARGET mylib_ui_rhi AND OpenGL_FOUND AND GLEW_FOUND))
    message(WARNING
        "SDL2/ui 后端目标或 OpenGL/GLEW 未齐备，跳过 云杼/模型预览 示例构建"
        "（需要 vcpkg 安装 sdl2/sdl2-image/sdl2-ttf + OpenGL/GLEW）。")
    return()
endif()

add_executable(model_preview
    main.cpp
    preview_app.cpp
    mesh_converter.cpp
)

target_include_directories(model_preview PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 基础链接面：终端 UI + 消息 + engine（modelDispatcher）+ ui core
target_link_libraries(model_preview PRIVATE
    mylib_ui_terminal
    mylib_message
    mylib_engine
    mylib_ui_core
)

# SDL2 后端整库链接：静态注册器不被剥除；SDL2::SDL2main 在 mylib_ui_sdl2 中为
# PRIVATE 链接不向下传递，故此处显式补链（提供真正的入口 WinMain，回调 SDL_main）。
target_link_libraries(model_preview PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    SDL2::SDL2
    $<IF:$<TARGET_EXISTS:SDL2::SDL2main>,SDL2::SDL2main,>
    $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,$<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image-static>,SDL2_image::SDL2_image-static,>>
    $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,$<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf-static>,SDL2_ttf::SDL2_ttf-static,>>
)

# OpenGL/GLEW（rhi_ui_context / opengl_window_adapter 引用 GL 符号，ui_rhi 为 PRIVATE 链接需补链）
target_link_libraries(model_preview PRIVATE
    OpenGL::GL
    GLEW::GLEW
)

# RHI 后端符号面补链（force_register_all / 后端注册 TU）
target_link_libraries(model_preview PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(model_preview PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        d3d12
        dxgi
        dxguid
    )
endif()

if(MSVC)
    target_compile_options(model_preview PRIVATE /bigobj)
endif()

# 输出目录：bin/<配置>/云杼/，可执行名 = OUTPUT_NAME 中文「模型预览」
set_target_properties(model_preview PROPERTIES
    OUTPUT_NAME "模型预览"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/云杼"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/云杼"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/云杼"
)

# D15 res 复制规则（贴 tests/engine/CMakeLists.txt T6 先例）：
# tests/engine/res → exe 旁 res/（fixture 单一来源复用，中文目录名随 copy_directory 原样复制）
add_custom_command(TARGET model_preview POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/tests/engine/res"
        "$<TARGET_FILE_DIR:model_preview>/res"
    COMMENT "复制 tests/engine/res 到模型预览输出目录（fixture 单一来源）"
)

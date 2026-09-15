# examples/大庚剑阵/CMakeLists.txt
# 「大庚剑阵」飞剑粒子群动画 —— 基于 my-lib WindowUI(SDL2) 复刻 three.js 原型
#
# 构建：cmake --build build --target example_dageng_sword_formation
# 运行：build/bin/<配置>/大庚剑阵/example_dageng_sword_formation.exe

set(DAGENG_SOURCES sword_formation.cpp)

add_executable(example_dageng_sword_formation ${DAGENG_SOURCES})

target_include_directories(example_dageng_sword_formation PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(example_dageng_sword_formation PRIVATE
    mylib_message
    mylib_ui_core
    mylib_CV          # cv 模块（RgbCamera + OpenCV VideoCapture 封装）
)

# 输出目录：对齐项目约定（见 ai_cli），落到 bin/<配置>/大庚剑阵/
set_target_properties(example_dageng_sword_formation PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/大庚剑阵"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/大庚剑阵"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/大庚剑阵"
)

# SDL2 后端：WHOLE_ARCHIVE 保证 sdl2_backend_register 的静态注册不被链接器丢弃。
# mylib_ui_rhi（WHOLE_ARCHIVE）：注册 OpenGL 适配器工厂，支持 --gl 切 GL 后端。
# SDL2::SDL2main 在 mylib_ui_sdl2 中为 PRIVATE 链接、不向下传递，故本目标需显式补链：
# 它提供真正的入口 WinMain，并回调由 SDL.h 宏改写出的 extern "C" SDL_main。
if(TARGET SDL2::SDL2)
    target_link_libraries(example_dageng_sword_formation PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2::SDL2main>,SDL2::SDL2main,>
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
    target_compile_definitions(example_dageng_sword_formation PRIVATE MYLIB_UI_SDL2_ENABLED)
else()
    message(WARNING "未找到 SDL2::SDL2，跳过 大庚剑阵 示例构建（需要 vcpkg 安装 sdl2/sdl2-image/sdl2-ttf）")
endif()

# ---- MSVC 运行时 DLL 构建后自动复制 ----
# 构建完成后自动将 MSVC C++ 运行时 DLL（vcruntime140.dll、msvcp140.dll 等）
# 复制到输出目录，确保脱离 Visual Studio 环境也能运行。
if(MSVC)
    set(_RUNTIME_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake")
    add_custom_command(TARGET example_dageng_sword_formation POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:example_dageng_sword_formation>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${_RUNTIME_SCRIPT}"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()

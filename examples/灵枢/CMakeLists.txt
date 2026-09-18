# examples/灵枢/CMakeLists.txt
# 灵枢 —— AI 桌面助手示例（WindowUI 控件层复刻 code.html 设计稿）
#
# 构建：cmake --build build --target ling_shu
# 运行：build/bin/<配置>/灵枢/ling_shu.exe

set(LINGSHU_SOURCES
    src/main.cpp
    src/app.cpp
    src/views.cpp
    src/llm_chat_service.cpp
    src/chat_storage.cpp
    src/model_selector.cpp
)

add_executable(ling_shu ${LINGSHU_SOURCES})

target_include_directories(ling_shu PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/include   # ling_shu::api 接口头
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(ling_shu PRIVATE
    mylib_ui_core
    mylib_ai_client
)

# 输出目录：项目约定 build/bin/<配置>/灵枢/
set_target_properties(ling_shu PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/灵枢"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/灵枢"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/灵枢"
)

# SDL2 后端：WHOLE_ARCHIVE 保证静态注册不被链接器丢弃（同 大庚剑阵）
if(TARGET SDL2::SDL2)
    target_link_libraries(ling_shu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2::SDL2main>,SDL2::SDL2main,>
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
    target_compile_definitions(ling_shu PRIVATE MYLIB_UI_SDL2_ENABLED)
else()
    message(WARNING "未找到 SDL2::SDL2，跳过 灵枢 示例构建（需要 vcpkg 安装 sdl2/sdl2-image/sdl2-ttf）")
endif()

# ---- 资源复制：examples/灵枢/res → 输出目录/res（非根目录 res）----
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/res")
    add_custom_command(TARGET ling_shu POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/res"
            "$<TARGET_FILE_DIR:ling_shu>/res"
        COMMENT "Copying 灵枢 res..."
    )
endif()

# ---- MSVC 运行时 DLL 构建后自动复制 ----
if(MSVC)
    set(_RUNTIME_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake")
    add_custom_command(TARGET ling_shu POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:ling_shu>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${_RUNTIME_SCRIPT}"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()

# ==============================================================================
# Mylib 测试目录
# 按功能模块分目录组织测试程序，使用 debug::test 框架统一运行
#
# 目录结构：
#   tests/
#   ├── ai/            # AI 网络/GPU/卷积/YOLOv8/训练/DAG/模型保存测试
#   ├── message/       # 消息系统测试
#   ├── runtime/       # 运行时/线程池/内存池测试
#   ├── network/       # 网络库测试
#   ├── communication/ # 通信模块测试（adb/python/ffmpeg/docker 等）
#   ├── parser/        # 解析器测试
#   ├── ui/            # UI 模块测试
#   ├── rhi/           # RHI 渲染后端/WebUI 测试
#   ├── cv/            # 计算机视觉测试
#   ├── mycloud/       # my-cloud 私有云系统测试
#   ├── core/          # 基础模块测试（config/argparse/id/file）
#   ├── misc/          # 独立测试
#   └── (输出至 build/tests/<构建类型>/<模块名>/)
#
# 编译方式：
#   # 一键编译 AI 模块全部测试
#   cmake --build build --target test_ai
#   # 按测试名称选择性编译单个测试
#   cmake --build build --target test_yolov8
# ==============================================================================

# ------------------------------------------------------------------------------
# 依赖预查找（部分测试目标需要外部依赖才启用）
# ------------------------------------------------------------------------------
find_package(httplib QUIET)
find_package(nlohmann_json QUIET)
find_package(OpenCV QUIET)
find_package(OpenGL QUIET)
find_package(glfw3 QUIET)
find_package(SDL2 QUIET)

# ------------------------------------------------------------------------------
# 便捷函数：创建链接 mylib_debug_test 的可执行测试并注册到 CTest
# ------------------------------------------------------------------------------
function(debug_add_test TARGET_NAME)
    add_executable(${TARGET_NAME} ${ARGN})
    target_link_libraries(${TARGET_NAME} PRIVATE mylib_debug_test)
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# ------------------------------------------------------------------------------
# 通用辅助：为简单模块测试创建目标并注册 CTest
# 源文件约定：${TARGET_NAME}.cpp 位于调用方所在子目录
# ------------------------------------------------------------------------------
function(mylib_add_simple_test TARGET_NAME)
    mylib_add_executable(
        NAME ${TARGET_NAME}
        SOURCES ${TARGET_NAME}.cpp
        DEPENDS ${ARGN}
    )
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# ------------------------------------------------------------------------------
# my-cloud 私有云系统测试公共配置（源文件位于 examples/my-cloud/src）
# ------------------------------------------------------------------------------
set(MYCLOUD_DIR "${CMAKE_SOURCE_DIR}/examples/my-cloud")
set(MYCLOUD_INCLUDE_DIRS
    ${MYCLOUD_DIR}/include
    ${MYCLOUD_DIR}/src
)
set(MYCLOUD_CLIENT_UI_SRC
    ${MYCLOUD_DIR}/src/client/ui/main_window.cpp
    ${MYCLOUD_DIR}/src/client/ui/file_list_widget.cpp
)
set(MYCLOUD_CLIENT_NETWORK_SRC
    ${MYCLOUD_DIR}/src/client/network/api_client.cpp
)
set(MYCLOUD_SERVER_API_SRC
    ${MYCLOUD_DIR}/src/server/api/api_server.cpp
)
set(MYCLOUD_SERVER_STORAGE_SRC
    ${MYCLOUD_DIR}/src/server/storage/storage_manager.cpp
)
set(MYCLOUD_SERVER_DATABASE_SRC
    ${MYCLOUD_DIR}/src/server/database/database.cpp
)

# my-cloud 通用 UI 后端链接辅助
function(_mycloud_link_ui_backend TARGET_NAME)
    if(SDL2_FOUND OR TARGET SDL2::SDL2)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        )
        target_compile_definitions(${TARGET_NAME} PRIVATE MYLIB_UI_SDL2_ENABLED)
    elseif(TARGET mylib_ui_rhi)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        )
        target_compile_definitions(${TARGET_NAME} PRIVATE MYLIB_UI_RHI_ENABLED)
    endif()
endfunction()

# ------------------------------------------------------------------------------
# 按功能模块引入各测试子目录
# ------------------------------------------------------------------------------
add_subdirectory(ai)
add_subdirectory(message)
add_subdirectory(runtime)
add_subdirectory(network)
add_subdirectory(communication)
add_subdirectory(parser)
add_subdirectory(ui)
add_subdirectory(rhi)
add_subdirectory(cv)
add_subdirectory(mycloud)
add_subdirectory(core)
add_subdirectory(misc)
add_subdirectory(engine)

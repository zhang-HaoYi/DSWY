# examples/ai_cli/CMakeLists.txt
# ai-cli 第 1 阶段：单二进制、前后端分离架构
#
# - 默认模式（前端）：检测后端、拉起后端、输出访问地址
# - server 模式（后端）：HTTP 服务器 + Web 界面 + 模拟 AI API
#
# Phase 1 阶段所有 AI 能力返回模拟数据，不链接 mylib_AI；
# Phase 2-4 接入真实 AI 模块时再追加 mylib_AI / mylib_ai_network 依赖。

cmake_minimum_required(VERSION 3.20)
project(ai_cli VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 主程序源文件（按职责拆分到 src/，main.cpp 仅保留前后端区分）
set(SOURCES
    main.cpp
    src/common/common.cpp
    src/common/log_ring.cpp
    src/server/training_parser.cpp
    src/server/training_ipc.cpp
    src/server/vision_ipc.cpp
    src/server/sysinfo.cpp
    src/server/server_http.cpp
    src/frontend/frontend.cpp
)

# 创建可执行文件
add_executable(ai_cli ${SOURCES})

# 包含目录：项目头文件 + 当前目录
target_include_directories(ai_cli PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接依赖库（全部为本库模块，无第三方依赖）
# - mylib_network        : http_server / http_client
# - mylib_message        : 日志系统 + 全局回调
# - mylib_communication  : 后台进程拉起（ProcessPipe）
# - mylib_file           : 资源文件读取 / 可执行文件路径
# - mylib_parser         : argparse 命令行解析 + json_value 序列化
# - mylib_thread         : 线程池（网络子系统间接依赖）
# 注：线程池由 mylib_runtime 提供（thread_pool.cpp）；此处链接 mylib_runtime
target_link_libraries(ai_cli PRIVATE
    mylib_network
    mylib_message
    mylib_communication
    mylib_file
    mylib_parser
    mylib_runtime
    mylib_runtime_device
    mylib_ui_terminal
)

# MSVC 下单文件较大，启用 /bigobj 避免对象文件格式限制
if(MSVC)
    target_compile_options(ai_cli PRIVATE /bigobj)
endif()

# 复制资源文件到输出目录（保留 res/ 子目录结构）
# 浏览器通过 GET / 访问 main.html，其他资源经 /res/* 路由提供
add_custom_command(TARGET ai_cli POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ai_cli>/res"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/res/main.html"
        "$<TARGET_FILE_DIR:ai_cli>/res/main.html"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ai_cli>/res/audio"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ai_cli>/res/yaml"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/res/yolov8.yaml"
        "$<TARGET_FILE_DIR:ai_cli>/res/yaml/yolov8.yaml"
    COMMENT "复制 ai_cli 资源文件到输出目录"
)

# ============================================================================
# Windows + MSVC：复制 VC++ 运行时 DLL 到输出目录
# 确保在没有安装 Visual Studio 的电脑上也能运行
# ============================================================================
if(WIN32 AND MSVC)
    # 获取 VC++ 工具目录（包含运行时 DLL）
    get_filename_component(VC_TOOLS_DIR "${CMAKE_CXX_COMPILER}" DIRECTORY)
    
    # 创建 CMake 脚本复制运行时 DLL
    set(RUNTIME_COPY_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/copy_msvc_runtime.cmake")
    file(WRITE "${RUNTIME_COPY_SCRIPT}" "
# 复制 MSVC 运行时 DLL 的辅助脚本
# 在构建时由 ai_cli 目标调用

set(DLL_NAMES
    vcruntime140.dll
    vcruntime140_1.dll
    msvcp140.dll
    msvcp140_1.dll
    msvcp140_2.dll
    msvcp140_codecvt_ids.dll
)

# 搜索路径：编译器目录 + 环境变量
set(SEARCH_PATHS
    \"${VC_TOOLS_DIR}\"
    \"$ENV{VCToolsInstallDir}bin/Hostx64/x64\"
    \"$ENV{VCToolsInstallDir}bin/Hostx86/x64\"
)

foreach(DLL_NAME \${DLL_NAMES})
    set(DLL_FOUND FALSE)
    foreach(SEARCH_PATH \${SEARCH_PATHS})
        if(EXISTS \"\${SEARCH_PATH}/\${DLL_NAME}\")
            message(STATUS \"复制 MSVC 运行时: \${DLL_NAME}\")
            execute_process(
                COMMAND \${CMAKE_COMMAND} -E copy_if_different
                    \"\${SEARCH_PATH}/\${DLL_NAME}\"
                    \"\${DEST_DIR}/\${DLL_NAME}\"
            )
            set(DLL_FOUND TRUE)
            break()
        endif()
    endforeach()
    if(NOT DLL_FOUND)
        message(STATUS \"MSVC 运行时 \${DLL_NAME} 未找到（可能不需要）\")
    endif()
endforeach()
")

    add_custom_command(TARGET ai_cli POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DVC_TOOLS_DIR="${VC_TOOLS_DIR}"
            -DDEST_DIR="$<TARGET_FILE_DIR:ai_cli>"
            -P "${RUNTIME_COPY_SCRIPT}"
        COMMENT "复制 MSVC 运行时 DLL（通过脚本）"
    )
endif()

# 输出目录：ai_cli 输出到 bin/<配置>/ai_cli/，配套工具输出到 bin/<配置>/ai_cli/tools/
set_target_properties(ai_cli PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ai_cli"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/ai_cli"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/ai_cli"
)

# ============================================================================
# 配套命令行工具（tools/）：独立 CMake 配置，随主工程一起编译
# train_models.exe 输出至主程序生成目录下的 tools 子目录
# ============================================================================
add_subdirectory(tools)

# 构建 ai_cli 时连带全量编译配套工具（train_models.exe / vision.exe）
# 仅 add_subdirectory 时，单独构建 ai_cli 目标不会连带构建 tools 子目标；
# 通过 add_dependencies 建立依赖，保证 tools 目标随 ai_cli 一起构建。
add_dependencies(ai_cli tools_train_models tools_vision)

# 前端（终端 UI）vision 检测结果经 OpenCV 显示标注图
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(ai_cli PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(ai_cli PRIVATE USE_OPENCV)
endif()
# examples/ai_cli/tools/CMakeLists.txt
# ai-cli 配套命令行工具（独立构建单元）
#
# - 通过 ai_cli 主 CMake 的 add_subdirectory 挂载，随主工程一起编译
# - 输出到 bin/<配置>/ai_cli/tools/ 下，与主程序同级目录树
# - 仅依赖本库模块（mylib_ai_network / mylib_message），无第三方依赖
#
# 若希望作为独立工程单独构建，可用：
#   cmake -S examples/ai_cli/tools -B build/tools
# 但更推荐随主工程一起编译，以复用已构建的 mylib_ai_network 等库目标。

cmake_minimum_required(VERSION 3.20)

# OpenCV：vision 工具依赖其解码 base64 图像/绘制标注（train_models 可选）
find_package(OpenCV QUIET)

# 名称：与主工程解耦，保证可被 add_subdirectory 复用
set(TRAIN_TOOLS_NAME "tools_train_models")
set(VISION_TOOLS_NAME "tools_vision")

# 仅当未处于主工程（顶层 project 尚未定义 mylib_ai_network）时才独立声明工程
if(NOT TARGET mylib_ai_network)
    project(tools_train_models VERSION 1.0.0 LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

# 训练工具源文件
add_executable(${TRAIN_TOOLS_NAME}
    train_models.cpp
)

# 目标检测常驻工具（vision）：stdin→base64 图像，stdout→检测结果协议行
add_executable(${VISION_TOOLS_NAME}
    vision.cpp
)

target_include_directories(${TRAIN_TOOLS_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接本库模块：AI 网络(ann_network/损失函数 + GPU 后端) + 日志(message)
#
# 参照 test_yolov8 的链接方式：
# - mylib_ai_network       ：网络模型、全连接层、损失函数、优化器
#   （检测到 GLEW+OpenGL 时会编译 GPU 路径，需链接 ai_network_gpu 解析符号）
# - mylib_ai_network_gpu   ：GPU 计算后端（gpu_compute_manager）
# - mylib_message          ：日志系统（LOG_*）
# - mylib_rhi_opengl/dx12  ：GPU 后端注册所需的渲染后端（WHOLE_ARCHIVE 保证统一入口生效）
#
# 以上均为项目内已有模块；GLEW/OpenGL 等为项目既有依赖，不引入新的第三方库。
target_link_libraries(${TRAIN_TOOLS_NAME} PRIVATE
    mylib_ai_network
    mylib_ai_network_gpu
    mylib_message
    mylib_parser
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)

if(WIN32)
    target_link_libraries(${TRAIN_TOOLS_NAME} PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()

if(OpenCV_FOUND)
    target_link_libraries(${TRAIN_TOOLS_NAME} PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(${TRAIN_TOOLS_NAME} PRIVATE HAS_OPENCV)
endif()

# Windows + MSVC：启用 /bigobj
if(MSVC)
    target_compile_options(${TRAIN_TOOLS_NAME} PRIVATE /bigobj)
endif()

# 输出至 ai_cli 主程序目录下的 tools 子目录
# - OUTPUT_NAME = train_models：与 server 侧 get_training_tool_path() 查找的
#   <主程序目录>/tools/train_models(.exe) 保持一致（target 名仍为 tools_train_models）
# - 位于 bin/<配置>/ai_cli/tools/，与 ai_cli.exe 同级目录树
set_target_properties(${TRAIN_TOOLS_NAME} PROPERTIES
    OUTPUT_NAME "train_models"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ai_cli/tools"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/ai_cli/tools"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/ai_cli/tools"
)

# 复制 tools/res/ 资源到输出目录
# - 训练工具运行时通过 cwd=tools/ 下的相对路径解析资源（res/...），
#   故必须把源 tools/res 的实际内容（datasets/*.ndjson、models/ 等）一并复制，
#   而非仅创建空目录结构（此前只建目录导致数据集/模型未被复制，训练启动即失败）。
add_custom_command(TARGET ${TRAIN_TOOLS_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${TRAIN_TOOLS_NAME}>/res/bin"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${TRAIN_TOOLS_NAME}>/res/yaml"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res"
        "$<TARGET_FILE_DIR:${TRAIN_TOOLS_NAME}>/res"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/res/yolov8.yaml"
        "$<TARGET_FILE_DIR:${TRAIN_TOOLS_NAME}>/res/yaml/yolov8.yaml"
    COMMENT "复制 tools/res/ 资源到输出目录（数据集/模型等）"
)

# ==============================================================================
# vision 目标检测常驻工具配置
#   - 复用 train_models 的链接链（AI 网络 + GPU 后端 + 日志 + 解析）
#   - 追加 mylib_file（get_executable_path 定位模型目录）+ OpenCV（图像解码/标注）
#   - 输出 OUTPUT_NAME=vision 到 ai_cli/tools/，与 server 侧 get_vision_tool_path() 匹配
# ==============================================================================
target_include_directories(${VISION_TOOLS_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(${VISION_TOOLS_NAME} PRIVATE
    mylib_ai_network
    mylib_ai_network_gpu
    mylib_message
    mylib_parser
    mylib_file
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)

if(WIN32)
    target_link_libraries(${VISION_TOOLS_NAME} PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()

if(OpenCV_FOUND)
    target_link_libraries(${VISION_TOOLS_NAME} PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(${VISION_TOOLS_NAME} PRIVATE HAS_OPENCV)
endif()

if(MSVC)
    target_compile_options(${VISION_TOOLS_NAME} PRIVATE /bigobj)
endif()

set_target_properties(${VISION_TOOLS_NAME} PROPERTIES
    OUTPUT_NAME "vision"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/ai_cli/tools"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/ai_cli/tools"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/ai_cli/tools"
)

# 复制 tools/res/ 到 vision 输出目录（模型、数据等资源）
add_custom_command(TARGET ${VISION_TOOLS_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res"
        "$<TARGET_FILE_DIR:${VISION_TOOLS_NAME}>/res"
    COMMENT "复制 tools/res/ 资源到 vision 输出目录"
)
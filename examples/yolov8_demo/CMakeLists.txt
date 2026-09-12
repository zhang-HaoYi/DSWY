# examples/yolov8_demo/CMakeLists.txt
# YOLOv8 交互式训练程序

cmake_minimum_required(VERSION 3.20)
project(yolov8_train VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(yolov8_train train_yolov8.cpp)

target_include_directories(yolov8_train PRIVATE
    ${CMAKE_SOURCE_DIR}/include
)

target_link_libraries(yolov8_train PRIVATE
    mylib_message
    mylib_ui_terminal
    mylib_ai_neural_network
    mylib_runtime
)

# 链接 RHI 后端（WHOLE_ARCHIVE 确保静态注册）
target_link_libraries(yolov8_train PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(yolov8_train PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()

if(MSVC)
    target_compile_options(yolov8_train PRIVATE /bigobj)
endif()

# 复制 res/ 资源文件到输出目录（与可执行文件同级）
add_custom_command(TARGET yolov8_train POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:yolov8_train>/res/datasets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:yolov8_train>/res/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/datasets"
        "$<TARGET_FILE_DIR:yolov8_train>/res/datasets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/models"
        "$<TARGET_FILE_DIR:yolov8_train>/res/models"
    COMMENT "复制 yolov8_demo 资源文件到输出目录"
)

# 输出目录：bin/<配置>/yolov8_demo/
set_target_properties(yolov8_train PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/yolov8_demo"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/yolov8_demo"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/yolov8_demo"
)

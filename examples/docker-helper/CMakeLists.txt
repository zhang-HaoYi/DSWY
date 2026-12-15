# examples/docker-helper/CMakeLists.txt
# docker-helper 第1阶段：前端+后端架构

cmake_minimum_required(VERSION 3.20)
project(docker-helper VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 主程序源文件
set(SOURCES
    main.cpp
)

# 创建可执行文件
add_executable(docker-helper ${SOURCES})

# 包含目录
target_include_directories(docker-helper PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接依赖库
target_link_libraries(docker-helper PRIVATE
    mylib_network
    mylib_file
    mylib_message
    mylib_communication
    mylib_runtime
    mylib_parser
)

# 复制资源文件到输出目录
add_custom_command(TARGET docker-helper POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:docker-helper>/res"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/res/docker-web.html"
        "$<TARGET_FILE_DIR:docker-helper>/res/docker-web.html"
    COMMENT "复制 docker-web.html 到输出目录"
)

# 设置输出目录（与 CMake 一致）
set_target_properties(docker-helper PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release"
)

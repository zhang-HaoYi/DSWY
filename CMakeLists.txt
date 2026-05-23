# mylib 构建配置
# 编译库模式

cmake_minimum_required(VERSION 3.20)

project(mylib
    VERSION 1.0.0
    LANGUAGES CXX
    DESCRIPTION "A comprehensive C++ utility library"
)

# C++20 标准
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC 编译选项：UTF-8 编码支持
if(MSVC)
    add_compile_options("/utf-8")
endif()

# 构建选项
option(MYLIB_BUILD_SHARED "构建动态库" OFF)
option(MYLIB_BUILD_TESTS "构建测试" OFF)
option(MYLIB_BUILD_EXAMPLES "构建示例" OFF)
option(MYLIB_INSTALL "安装目标" ON)

# 编译库模式
if(MYLIB_BUILD_SHARED)
    set(BUILD_SHARED_LIBS ON)
endif()

# 设置导出宏
add_compile_definitions(MYLIB_EXPORTS)

# 添加源码目录
add_subdirectory(src)

# 测试
if(MYLIB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# 示例
if(MYLIB_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# 安装规则
if(MYLIB_INSTALL)
    include(cmake/InstallRules.cmake)
endif()

# Runtime 模块 CMake 配置

# 内存子模块
add_subdirectory(memory)

# Runtime 统一入口 + 线程池
set(MYLIB_RUNTIME_SOURCES
    runtime.cpp
    thread_pool.cpp
)

mylib_add_library(
    NAME runtime
    SOURCES ${MYLIB_RUNTIME_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/runtime.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/runtime_config.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/thread_pool.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/task_token.hpp
    DEPENDS runtime_memory message
)

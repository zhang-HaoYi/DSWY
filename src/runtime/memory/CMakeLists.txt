# 内存子模块 CMake 配置

set(MYLIB_MEMORY_SOURCES
    memory_allocator.cpp
    memory_token.cpp
    buffer_pool.cpp
    arena.cpp
)

mylib_add_library(
    NAME runtime_memory
    SOURCES ${MYLIB_MEMORY_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory_allocator.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/memory_token.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/buffer_pool.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/arena.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/memory/typed_pool.hpp
    DEPENDS id message debug
)

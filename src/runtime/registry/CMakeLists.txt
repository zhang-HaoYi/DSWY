# registry 子模块 CMake 配置
# 主体为 header-only（inline 实现）；registry.cpp 仅作为编译库翻译单元占位，
# 以满足项目 mylib 静态库链接约定（INTERFACE 库与平台链接辅助不兼容）。

set(MYLIB_REGISTRY_SOURCES
    registry.cpp
)

mylib_add_library(
    NAME runtime_registry
    SOURCES ${MYLIB_REGISTRY_SOURCES}
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/runtime/registry/registry.hpp
        ${CMAKE_SOURCE_DIR}/include/runtime/registry/type_registry.hpp
    DEPENDS id message debug
)
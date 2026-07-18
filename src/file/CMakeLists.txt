# file 模块构建配置
# 文件操作模块（依赖 message）
# 提供文件读取、编码转换等功能

add_library(mylib_file STATIC
    file.cpp
)

target_include_directories(mylib_file
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_file
    PUBLIC mylib_message
)

target_compile_definitions(mylib_file
    PRIVATE MYLIB_EXPORTS
)

set_target_properties(mylib_file PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
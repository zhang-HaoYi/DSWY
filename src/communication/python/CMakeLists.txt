# python 子模块构建配置
# Python集成模块（communication 模块的子功能）
# 依赖：message, communication

add_library(mylib_python
    python.cpp
    venv.cpp
    uv.cpp
)

target_include_directories(mylib_python
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_python
    PUBLIC mylib_message
    PUBLIC mylib_communication
)

target_compile_definitions(mylib_python
    PRIVATE MYLIB_EXPORTS
)

set_target_properties(mylib_python PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

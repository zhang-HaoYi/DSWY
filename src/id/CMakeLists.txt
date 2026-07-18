# id 模块构建配置
# ID生成模块（依赖 message）

add_library(mylib_id
    uid.cpp
    window_id.cpp
)

target_include_directories(mylib_id
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# 依赖 message 模块
target_link_libraries(mylib_id PUBLIC mylib_message)

# 设置导出宏
target_compile_definitions(mylib_id PRIVATE MYLIB_EXPORTS)

# 设置符号可见性
set_target_properties(mylib_id PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

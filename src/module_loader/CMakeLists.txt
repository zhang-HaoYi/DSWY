# module_loader 模块构建配置
# 模块生命周期管理（依赖 message）

add_library(mylib_module_loader STATIC
    module_loader.cpp
)

target_include_directories(mylib_module_loader
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_module_loader
    PUBLIC mylib_message
)

target_compile_definitions(mylib_module_loader
    PRIVATE MYLIB_EXPORTS
)

set_target_properties(mylib_module_loader PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
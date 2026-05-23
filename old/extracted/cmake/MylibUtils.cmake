# mylib 模块辅助函数
# 简化模块的 CMake 配置

# mylib_add_module: 创建编译库模块
# 参数:
#   MODULE_NAME - 模块名称
#   SOURCES - 源文件列表
#   HEADERS - 头文件列表（可选）
#   DEPENDS - 依赖模块列表（可选）
function(mylib_add_module MODULE_NAME)
    set(options "")
    set(oneValueArgs "")
    set(multiValueArgs SOURCES HEADERS DEPENDS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    
    add_library(mylib_${MODULE_NAME} ${ARG_SOURCES})
    
    # 设置公共头文件目录
    target_include_directories(mylib_${MODULE_NAME}
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )
    
    # 链接依赖
    if(ARG_DEPENDS)
        target_link_libraries(mylib_${MODULE_NAME} PUBLIC ${ARG_DEPENDS})
    endif()
    
    # 设置导出宏
    target_compile_definitions(mylib_${MODULE_NAME} PRIVATE MYLIB_EXPORTS)
    
    # 设置符号可见性
    set_target_properties(mylib_${MODULE_NAME} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
endfunction()

# mylib_add_interface_module: 创建接口库模块（header-only）
# 参数:
#   MODULE_NAME - 模块名称
#   HEADERS - 头文件列表（可选）
#   DEPENDS - 依赖模块列表（可选）
function(mylib_add_interface_module MODULE_NAME)
    set(multiValueArgs HEADERS DEPENDS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})
    
    add_library(mylib_${MODULE_NAME} INTERFACE)
    
    # 设置公共头文件目录
    target_include_directories(mylib_${MODULE_NAME} INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    
    # 链接依赖
    if(ARG_DEPENDS)
        target_link_libraries(mylib_${MODULE_NAME} INTERFACE ${ARG_DEPENDS})
    endif()
endfunction()

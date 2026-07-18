# ==============================================================================
# Mylib 日志系统模块
# 提供格式化的CMake配置信息输出
# ==============================================================================

# ==============================================================================
# 颜色定义（终端输出）
# ==============================================================================
if(NOT WIN32)
    string(ASCII 27 ESC)
    set(MYLIB_LOG_COLOR_RESET "${ESC}[0m")
    set(MYLIB_LOG_COLOR_GREEN "${ESC}[32m")
    set(MYLIB_LOG_COLOR_YELLOW "${ESC}[33m")
    set(MYLIB_LOG_COLOR_BLUE "${ESC}[34m")
    set(MYLIB_LOG_COLOR_MAGENTA "${ESC}[35m")
    set(MYLIB_LOG_COLOR_CYAN "${ESC}[36m")
else()
    set(MYLIB_LOG_COLOR_RESET "")
    set(MYLIB_LOG_COLOR_GREEN "")
    set(MYLIB_LOG_COLOR_YELLOW "")
    set(MYLIB_LOG_COLOR_BLUE "")
    set(MYLIB_LOG_COLOR_MAGENTA "")
    set(MYLIB_LOG_COLOR_CYAN "")
endif()

# ==============================================================================
# 基础日志函数
# ==============================================================================

# mylib_log_status: 输出状态信息（绿色）
function(mylib_log_status msg)
    message(STATUS "${MYLIB_LOG_COLOR_GREEN}[Mylib]${MYLIB_LOG_COLOR_RESET} ${msg}")
endfunction()

# mylib_log_info: 输出普通信息（蓝色）
function(mylib_log_info msg)
    message(STATUS "${MYLIB_LOG_COLOR_BLUE}[Info]${MYLIB_LOG_COLOR_RESET} ${msg}")
endfunction()

# mylib_log_warning: 输出警告信息（黄色）
function(mylib_log_warning msg)
    message(WARNING "${MYLIB_LOG_COLOR_YELLOW}[Warning]${MYLIB_LOG_COLOR_RESET} ${msg}")
endfunction()

# mylib_log_error: 输出错误信息
function(mylib_log_error msg)
    message(FATAL_ERROR "[Error] ${msg}")
endfunction()

# ==============================================================================
# 配置日志函数
# ==============================================================================

# mylib_log_header: 输出标题头
function(mylib_log_header title)
    message(STATUS "")
    message(STATUS "${MYLIB_LOG_COLOR_CYAN}========================================${MYLIB_LOG_COLOR_RESET}")
    message(STATUS "${MYLIB_LOG_COLOR_CYAN}  ${title}${MYLIB_LOG_COLOR_RESET}")
    message(STATUS "${MYLIB_LOG_COLOR_CYAN}========================================${MYLIB_LOG_COLOR_RESET}")
endfunction()

# mylib_log_config: 输出配置项
function(mylib_log_config key value)
    message(STATUS "  ${key}: ${MYLIB_LOG_COLOR_YELLOW}${value}${MYLIB_LOG_COLOR_RESET}")
endfunction()

# mylib_log_dependency: 输出依赖查找结果
function(mylib_log_dependency dep_name found)
    if(${found})
        message(STATUS "  ${MYLIB_LOG_COLOR_GREEN}✓${MYLIB_LOG_COLOR_RESET} ${dep_name} - 已找到")
    else()
        message(STATUS "  ${MYLIB_LOG_COLOR_RED}✗${MYLIB_LOG_COLOR_RESET} ${dep_name} - 未找到")
    endif()
endfunction()

# mylib_log_dependency_detail: 输出依赖详细信息
function(mylib_log_dependency_detail dep_name found version path)
    if(${found})
        message(STATUS "  ${MYLIB_LOG_COLOR_GREEN}✓${MYLIB_LOG_COLOR_RESET} ${dep_name}")
        if(NOT version STREQUAL "")
            message(STATUS "      版本: ${version}")
        endif()
        if(NOT path STREQUAL "")
            message(STATUS "      路径: ${path}")
        endif()
    else()
        message(STATUS "  ${MYLIB_LOG_COLOR_RED}✗${MYLIB_LOG_COLOR_RESET} ${dep_name} - 未找到")
    endif()
endfunction()

# ==============================================================================
# 模块日志函数
# ==============================================================================

# mylib_log_module: 输出模块配置信息
function(mylib_log_module module_name)
    message(STATUS "  ${MYLIB_LOG_COLOR_BLUE}[模块]${MYLIB_LOG_COLOR_RESET} ${module_name}")
endfunction()

# mylib_log_module_deps: 输出模块依赖
function(mylib_log_module_deps module_name)
    set(deps "${ARGN}")
    if(deps)
        message(STATUS "    依赖: ${deps}")
    else()
        message(STATUS "    依赖: 无")
    endif()
endfunction()

# ==============================================================================
# 构建状态日志函数
# ==============================================================================

# mylib_log_build_summary: 输出构建摘要
function(mylib_log_build_summary)
    mylib_log_header("构建配置摘要")

    # 项目信息
    mylib_log_config("项目名称" "${MYLIB_PROJECT_NAME}")
    mylib_log_config("版本" "${MYLIB_VERSION}")
    mylib_log_config("C++标准" "C++${MYLIB_CXX_STANDARD}")

    # 编译器信息
    mylib_log_config("编译器" "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
    mylib_log_config("构建类型" "${CMAKE_BUILD_TYPE}")
    mylib_log_config("平台" "${MYLIB_PLATFORM}")

    # 构建选项
    mylib_log_config("构建动态库" "${MYLIB_BUILD_SHARED}")
    mylib_log_config("构建测试" "${MYLIB_BUILD_TESTS}")
    mylib_log_config("构建示例" "${MYLIB_BUILD_EXAMPLES}")
    mylib_log_config("安装目标" "${MYLIB_INSTALL}")

    # 路径信息
    mylib_log_config("源码目录" "${PROJECT_SOURCE_DIR}")
    mylib_log_config("构建目录" "${PROJECT_BINARY_DIR}")
    mylib_log_config("安装前缀" "${CMAKE_INSTALL_PREFIX}")

    message(STATUS "")
endfunction()

# mylib_log_final_report: 输出最终构建报告
function(mylib_log_final_report)
    mylib_log_header("构建完成报告")

    # 系统信息
    mylib_log_config("操作系统" "${CMAKE_SYSTEM_NAME}")
    mylib_log_config("系统版本" "${CMAKE_SYSTEM_VERSION}")
    mylib_log_config("处理器架构" "${CMAKE_SYSTEM_PROCESSOR}")

    # C++环境
    mylib_log_config("C++标准" "C++${MYLIB_CXX_STANDARD}")
    mylib_log_config("编译器" "${CMAKE_CXX_COMPILER_ID}")
    mylib_log_config("编译器版本" "${CMAKE_CXX_COMPILER_VERSION}")
    mylib_log_config("编译器路径" "${CMAKE_CXX_COMPILER}")

    # 构建统计
    mylib_log_config("已配置模块数" "${MYLIB_CONFIGURED_MODULES_COUNT}")
    mylib_log_config("已找到依赖数" "${MYLIB_FOUND_DEPS_COUNT}")

    message(STATUS "")
    message(STATUS "${MYLIB_LOG_COLOR_GREEN}构建配置完成！${MYLIB_LOG_COLOR_RESET}")
    message(STATUS "")
endfunction()

# ==============================================================================
# DSWY 日志系统模块
# 提供格式化的CMake配置信息输出
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 函数主名 dswy_log_*；mylib_log_* 旧函数名在别名区保留转发。
# ==============================================================================

# ==============================================================================
# 颜色定义（终端输出；声明区）
# ==============================================================================
if(NOT WIN32)
    string(ASCII 27 ESC)
    set(DSWY_LOG_COLOR_RESET "${ESC}[0m")
    set(DSWY_LOG_COLOR_GREEN "${ESC}[32m")
    set(DSWY_LOG_COLOR_YELLOW "${ESC}[33m")
    set(DSWY_LOG_COLOR_BLUE "${ESC}[34m")
    set(DSWY_LOG_COLOR_MAGENTA "${ESC}[35m")
    set(DSWY_LOG_COLOR_CYAN "${ESC}[36m")
    set(DSWY_LOG_COLOR_RED "${ESC}[31m")
else()
    set(DSWY_LOG_COLOR_RESET "")
    set(DSWY_LOG_COLOR_GREEN "")
    set(DSWY_LOG_COLOR_YELLOW "")
    set(DSWY_LOG_COLOR_BLUE "")
    set(DSWY_LOG_COLOR_MAGENTA "")
    set(DSWY_LOG_COLOR_CYAN "")
    set(DSWY_LOG_COLOR_RED "")
endif()

# ==============================================================================
# 变量别名向后兼容区（MYLIB_LOG_COLOR_* 旧名映射到 DSWY_LOG_COLOR_*）
# ==============================================================================
set(MYLIB_LOG_COLOR_RESET "${DSWY_LOG_COLOR_RESET}")
set(MYLIB_LOG_COLOR_GREEN "${DSWY_LOG_COLOR_GREEN}")
set(MYLIB_LOG_COLOR_YELLOW "${DSWY_LOG_COLOR_YELLOW}")
set(MYLIB_LOG_COLOR_BLUE "${DSWY_LOG_COLOR_BLUE}")
set(MYLIB_LOG_COLOR_MAGENTA "${DSWY_LOG_COLOR_MAGENTA}")
set(MYLIB_LOG_COLOR_CYAN "${DSWY_LOG_COLOR_CYAN}")
set(MYLIB_LOG_COLOR_RED "${DSWY_LOG_COLOR_RED}")

# ==============================================================================
# 基础日志函数（正文要求合规区）
# ==============================================================================

# dswy_log_status: 输出状态信息（绿色）
function(dswy_log_status msg)
    message(STATUS "${DSWY_LOG_COLOR_GREEN}[DSWY]${DSWY_LOG_COLOR_RESET} ${msg}")
endfunction()

# dswy_log_info: 输出普通信息（蓝色）
function(dswy_log_info msg)
    message(STATUS "${DSWY_LOG_COLOR_BLUE}[Info]${DSWY_LOG_COLOR_RESET} ${msg}")
endfunction()

# dswy_log_warning: 输出警告信息（黄色）
function(dswy_log_warning msg)
    message(WARNING "${DSWY_LOG_COLOR_YELLOW}[Warning]${DSWY_LOG_COLOR_RESET} ${msg}")
endfunction()

# dswy_log_error: 输出错误信息
function(dswy_log_error msg)
    message(FATAL_ERROR "[Error] ${msg}")
endfunction()

# ==============================================================================
# 配置日志函数
# ==============================================================================

# dswy_log_header: 输出标题头
function(dswy_log_header title)
    message(STATUS "")
    message(STATUS "${DSWY_LOG_COLOR_CYAN}========================================${DSWY_LOG_COLOR_RESET}")
    message(STATUS "${DSWY_LOG_COLOR_CYAN}  ${title}${DSWY_LOG_COLOR_RESET}")
    message(STATUS "${DSWY_LOG_COLOR_CYAN}========================================${DSWY_LOG_COLOR_RESET}")
endfunction()

# dswy_log_config: 输出配置项
function(dswy_log_config key value)
    message(STATUS "  ${key}: ${DSWY_LOG_COLOR_YELLOW}${value}${DSWY_LOG_COLOR_RESET}")
endfunction()

# dswy_log_dependency: 输出依赖查找结果
function(dswy_log_dependency dep_name found)
    if(${found})
        message(STATUS "  ${DSWY_LOG_COLOR_GREEN}[OK]${DSWY_LOG_COLOR_RESET} ${dep_name} - 已找到")
    else()
        message(STATUS "  ${DSWY_LOG_COLOR_RED}[NO]${DSWY_LOG_COLOR_RESET} ${dep_name} - 未找到")
    endif()
endfunction()

# dswy_log_dependency_detail: 输出依赖详细信息
function(dswy_log_dependency_detail dep_name found version path)
    if(${found})
        message(STATUS "  ${DSWY_LOG_COLOR_GREEN}[OK]${DSWY_LOG_COLOR_RESET} ${dep_name}")
        if(NOT version STREQUAL "")
            message(STATUS "      版本: ${version}")
        endif()
        if(NOT path STREQUAL "")
            message(STATUS "      路径: ${path}")
        endif()
    else()
        message(STATUS "  ${DSWY_LOG_COLOR_RED}[NO]${DSWY_LOG_COLOR_RESET} ${dep_name} - 未找到")
    endif()
endfunction()

# ==============================================================================
# 模块日志函数
# ==============================================================================

# dswy_log_module: 输出模块配置信息
function(dswy_log_module module_name)
    message(STATUS "  ${DSWY_LOG_COLOR_BLUE}[模块]${DSWY_LOG_COLOR_RESET} ${module_name}")
endfunction()

# dswy_log_module_deps: 输出模块依赖
function(dswy_log_module_deps module_name)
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

# dswy_log_build_summary: 输出构建摘要
function(dswy_log_build_summary)
    dswy_log_header("构建配置摘要")

    # 项目信息
    dswy_log_config("项目名称" "${DSWY_PROJECT_NAME}")
    dswy_log_config("版本" "${DSWY_VERSION}")
    dswy_log_config("C++标准" "C++${DSWY_CXX_STANDARD}")

    # 编译器信息
    dswy_log_config("编译器" "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
    dswy_log_config("构建类型" "${CMAKE_BUILD_TYPE}")
    dswy_log_config("平台" "${DSWY_PLATFORM}")

    # 构建选项
    dswy_log_config("构建动态库" "${DSWY_BUILD_SHARED}")
    dswy_log_config("构建测试" "${DSWY_BUILD_TESTS}")
    dswy_log_config("构建示例" "${DSWY_BUILD_EXAMPLES}")
    dswy_log_config("安装目标" "${DSWY_INSTALL}")

    # 路径信息
    dswy_log_config("源码目录" "${PROJECT_SOURCE_DIR}")
    dswy_log_config("构建目录" "${PROJECT_BINARY_DIR}")
    dswy_log_config("安装前缀" "${CMAKE_INSTALL_PREFIX}")

    message(STATUS "")
endfunction()

# dswy_log_final_report: 输出最终构建报告
function(dswy_log_final_report)
    dswy_log_header("构建完成报告")

    # 系统信息
    dswy_log_config("操作系统" "${CMAKE_SYSTEM_NAME}")
    dswy_log_config("系统版本" "${CMAKE_SYSTEM_VERSION}")
    dswy_log_config("处理器架构" "${CMAKE_SYSTEM_PROCESSOR}")

    # C++环境
    dswy_log_config("C++标准" "C++${DSWY_CXX_STANDARD}")
    dswy_log_config("编译器" "${CMAKE_CXX_COMPILER_ID}")
    dswy_log_config("编译器版本" "${CMAKE_CXX_COMPILER_VERSION}")
    dswy_log_config("编译器路径" "${CMAKE_CXX_COMPILER}")

    # 构建统计
    dswy_log_config("已配置模块数" "${DSWY_CONFIGURED_MODULES_COUNT}")
    dswy_log_config("已找到依赖数" "${DSWY_FOUND_DEPS_COUNT}")

    message(STATUS "")
    message(STATUS "${DSWY_LOG_COLOR_GREEN}构建配置完成！${DSWY_LOG_COLOR_RESET}")
    message(STATUS "")
endfunction()

# ==============================================================================
# 变量别名向后兼容区（mylib_log_* 旧函数名转发到 dswy_log_* 规范名）
# ==============================================================================
function(mylib_log_status)
    dswy_log_status(${ARGV})
endfunction()

function(mylib_log_info)
    dswy_log_info(${ARGV})
endfunction()

function(mylib_log_warning)
    dswy_log_warning(${ARGV})
endfunction()

function(mylib_log_error)
    dswy_log_error(${ARGV})
endfunction()

function(mylib_log_header)
    dswy_log_header(${ARGV})
endfunction()

function(mylib_log_config)
    dswy_log_config(${ARGV})
endfunction()

function(mylib_log_dependency)
    dswy_log_dependency(${ARGV})
endfunction()

function(mylib_log_dependency_detail)
    dswy_log_dependency_detail(${ARGV})
endfunction()

function(mylib_log_module)
    dswy_log_module(${ARGV})
endfunction()

function(mylib_log_module_deps)
    dswy_log_module_deps(${ARGV})
endfunction()

function(mylib_log_build_summary)
    dswy_log_build_summary(${ARGV})
endfunction()

function(mylib_log_final_report)
    dswy_log_final_report(${ARGV})
endfunction()

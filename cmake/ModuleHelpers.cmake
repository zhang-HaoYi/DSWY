# ==============================================================================
# DSWY 模块辅助函数库
# 提供统一的模块创建和管理接口
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 函数主名 dswy_*；mylib_* 旧函数名在别名区保留转发。
# ==============================================================================

# ==============================================================================
# 模块计数器
# ==============================================================================
set(DSWY_CONFIGURED_MODULES_COUNT 0 CACHE INTERNAL "已配置模块计数")

# ==============================================================================
# 核心模块创建函数
# ==============================================================================

# dswy_add_library: 创建编译库模块（增强版）
# 参数:
#   NAME - 模块名称（必需）
#   SOURCES - 源文件列表（可选）
#   HEADERS - 头文件列表（可选，用于IDE显示）
#   DEPENDS - 内部依赖模块列表（可选）
#   EXTERNAL_DEPS - 外部依赖列表（可选）
#   COMPILE_DEFS - 编译定义（可选）
#   LINK_SCOPE - 链接作用域（可选，默认PUBLIC）
#   TYPE - 库类型（STATIC/SHARED/INTERFACE，可选，默认自动）
function(dswy_add_library)
    # 解析参数
    set(options "")
    set(oneValueArgs NAME TYPE LINK_SCOPE)
    set(multiValueArgs SOURCES HEADERS DEPENDS EXTERNAL_DEPS COMPILE_DEFS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT ARG_NAME)
        message(FATAL_ERROR "dswy_add_library: 必须指定NAME参数")
    endif()

    # 确定库类型
    if(ARG_TYPE)
        set(lib_type ${ARG_TYPE})
    elseif(ARG_SOURCES)
        set(lib_type "")
    else()
        set(lib_type INTERFACE)
    endif()

    # 创建库目标
    set(target_name "dswy_${ARG_NAME}")

    if(lib_type STREQUAL "INTERFACE")
        add_library(${target_name} INTERFACE)
    else()
        add_library(${target_name} ${lib_type} ${ARG_SOURCES} ${ARG_HEADERS})
    endif()

    # 变量别名向后兼容区（mylib_<模块> 为 dswy_<模块> 的 ALIAS）
    add_library(mylib_${ARG_NAME} ALIAS ${target_name})

    # 设置头文件目录
    if(lib_type STREQUAL "INTERFACE")
        target_include_directories(${target_name} INTERFACE
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        )
    else()
        target_include_directories(${target_name} PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        )
    endif()

    # 链接作用域
    if(NOT ARG_LINK_SCOPE)
        set(ARG_LINK_SCOPE PUBLIC)
    endif()

    # 链接内部依赖
    if(ARG_DEPENDS)
        foreach(dep ${ARG_DEPENDS})
            if(lib_type STREQUAL "INTERFACE")
                target_link_libraries(${target_name} INTERFACE dswy_${dep})
            else()
                target_link_libraries(${target_name} ${ARG_LINK_SCOPE} dswy_${dep})
            endif()
        endforeach()
    endif()

    # 链接外部依赖
    if(ARG_EXTERNAL_DEPS)
        dswy_link_dependency(TARGET ${target_name} DEPS ${ARG_EXTERNAL_DEPS} SCOPE ${ARG_LINK_SCOPE})
    endif()

    # 设置编译定义
    if(ARG_COMPILE_DEFS)
        target_compile_definitions(${target_name} PRIVATE ${ARG_COMPILE_DEFS})
    endif()

    # 设置导出宏（非接口库；DSWY_EXPORTS 为规范名，MYLIB_EXPORTS 保留兼容）
    if(NOT lib_type STREQUAL "INTERFACE")
        target_compile_definitions(${target_name} PRIVATE DSWY_EXPORTS MYLIB_EXPORTS)

        # 设置符号可见性
        set_target_properties(${target_name} PROPERTIES
            POSITION_INDEPENDENT_CODE ON
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON
        )
    endif()

    # 应用平台配置
    dswy_set_platform_definitions(${target_name})
    dswy_set_platform_compile_options(${target_name})
    dswy_link_platform_libs(${target_name})

    # 更新模块计数
    math(EXPR DSWY_CONFIGURED_MODULES_COUNT "${DSWY_CONFIGURED_MODULES_COUNT} + 1")
    set(DSWY_CONFIGURED_MODULES_COUNT "${DSWY_CONFIGURED_MODULES_COUNT}" CACHE INTERNAL "")
    set(MYLIB_CONFIGURED_MODULES_COUNT "${DSWY_CONFIGURED_MODULES_COUNT}" CACHE INTERNAL "")

    # 输出日志
    dswy_log_module("${ARG_NAME}")
    if(ARG_DEPENDS)
        dswy_log_module_deps("${ARG_NAME}" ${ARG_DEPENDS})
    endif()
endfunction()

# ==============================================================================
# 简化的模块创建函数
# ==============================================================================

# dswy_add_module: 创建编译库模块（简化接口）
function(dswy_add_module MODULE_NAME)
    set(options "")
    set(oneValueArgs "")
    set(multiValueArgs SOURCES HEADERS DEPENDS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    dswy_add_library(
        NAME ${MODULE_NAME}
        SOURCES ${ARG_SOURCES}
        HEADERS ${ARG_HEADERS}
        DEPENDS ${ARG_DEPENDS}
    )
endfunction()

# dswy_add_interface_module: 创建接口库模块
function(dswy_add_interface_module MODULE_NAME)
    set(multiValueArgs HEADERS DEPENDS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    dswy_add_library(
        NAME ${MODULE_NAME}
        TYPE INTERFACE
        DEPENDS ${ARG_DEPENDS}
    )
endfunction()

# ==============================================================================
# 可执行目标辅助函数
# ==============================================================================

# dswy_add_executable: 创建可执行目标
# 参数:
#   NAME - 目标名称
#   SOURCES - 源文件列表
#   DEPENDS - 依赖模块列表
#   EXTERNAL_DEPS - 外部依赖列表
#   COMPILE_DEFS - 编译定义
function(dswy_add_executable)
    set(oneValueArgs NAME)
    set(multiValueArgs SOURCES DEPENDS EXTERNAL_DEPS COMPILE_DEFS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT ARG_NAME)
        message(FATAL_ERROR "dswy_add_executable: 必须指定NAME参数")
    endif()

    add_executable(${ARG_NAME} ${ARG_SOURCES})

    # 链接内部依赖
    if(ARG_DEPENDS)
        foreach(dep ${ARG_DEPENDS})
            target_link_libraries(${ARG_NAME} PRIVATE dswy_${dep})
        endforeach()
    endif()

    # 链接外部依赖
    if(ARG_EXTERNAL_DEPS)
        dswy_link_dependency(TARGET ${ARG_NAME} DEPS ${ARG_EXTERNAL_DEPS} SCOPE PRIVATE)
    endif()

    # 设置编译定义
    if(ARG_COMPILE_DEFS)
        target_compile_definitions(${ARG_NAME} PRIVATE ${ARG_COMPILE_DEFS})
    endif()

    # 应用平台配置
    dswy_set_platform_definitions(${ARG_NAME})
endfunction()

# ==============================================================================
# 条件编译辅助函数
# ==============================================================================

# dswy_add_executable_if: 条件创建可执行目标
# 参数:
#   CONDITION - 条件表达式
#   NAME - 目标名称
#   SOURCES - 源文件列表（条件为真时使用）
#   FALLBACK_SOURCES - 备用源文件（条件为假时使用）
#   DEPENDS - 依赖模块列表（条件为真时使用）
#   FALLBACK_DEPENDS - 备用依赖（条件为假时使用）
function(dswy_add_executable_if)
    set(oneValueArgs CONDITION NAME)
    set(multiValueArgs SOURCES FALLBACK_SOURCES DEPENDS FALLBACK_DEPENDS COMPILE_DEFS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(${ARG_CONDITION})
        dswy_add_executable(
            NAME ${ARG_NAME}
            SOURCES ${ARG_SOURCES}
            DEPENDS ${ARG_DEPENDS}
            COMPILE_DEFS ${ARG_COMPILE_DEFS}
        )
    else()
        if(ARG_FALLBACK_SOURCES)
            dswy_add_executable(
                NAME ${ARG_NAME}
                SOURCES ${ARG_FALLBACK_SOURCES}
                DEPENDS ${ARG_FALLBACK_DEPENDS}
            )
        endif()
    endif()
endfunction()

# ==============================================================================
# 静态库强制链接辅助
# ==============================================================================

# dswy_link_whole_archive: 强制链接整个静态库
# 参数:
#   TARGET - 目标名称
#   LIBS - 静态库列表
function(dswy_link_whole_archive)
    set(oneValueArgs TARGET)
    set(multiValueArgs LIBS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    foreach(lib ${ARG_LIBS})
        target_link_libraries(${ARG_TARGET} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_${lib}>
        )
    endforeach()
endfunction()

# ==============================================================================
# 模块依赖声明辅助
# ==============================================================================

# dswy_declare_module_deps: 声明模块依赖
# 参数:
#   MODULE - 模块名称
#   INTERNAL_DEPS - 内部依赖
#   EXTERNAL_DEPS - 外部依赖
function(dswy_declare_module_deps)
    set(oneValueArgs MODULE)
    set(multiValueArgs INTERNAL_DEPS EXTERNAL_DEPS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    # 设置模块依赖变量（供后续使用）
    string(TOUPPER ${ARG_MODULE} MODULE_UPPER)
    set(DSWY_MODULE_${MODULE_UPPER}_INTERNAL_DEPS "${ARG_INTERNAL_DEPS}" CACHE INTERNAL "")
    set(DSWY_MODULE_${MODULE_UPPER}_EXTERNAL_DEPS "${ARG_EXTERNAL_DEPS}" CACHE INTERNAL "")
endfunction()

# ==============================================================================
# 批量模块注册
# ==============================================================================

# dswy_register_modules: 批量注册模块
# 参数:
#   MODULES - 模块列表
function(dswy_register_modules)
    set(multiValueArgs MODULES)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    foreach(module ${ARG_MODULES})
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${module}/CMakeLists.txt")
            add_subdirectory(${module})
        endif()
    endforeach()
endfunction()

# ==============================================================================
# 输出目录统一登记（T5，C6）
# ==============================================================================

# dswy_set_output_directory: 输出目录统一登记点唯一入口
# 参数:
#   TARGET - 目标名称（必需）
#   KIND   - executable / test / library（必需）
#   NAME   - 交付物名称；KIND=executable 时缺省取目标名，落 bin/<cfg>/<NAME>
#   MODULE - 模块名；KIND=test 时落 tests/<cfg>/<MODULE>（必填）；
#            KIND=library 时落 src/<MODULE>/<cfg>（必填）
# 说明:
#   目录含生成器表达式 $<CONFIG>，多配置生成器按配置分目录，单配置生成器取
#   CMAKE_BUILD_TYPE，因此无需再设置 RUNTIME_OUTPUT_DIRECTORY_DEBUG/_RELEASE。
#   同时登记 PDB_OUTPUT_DIRECTORY 与 COMPILE_PDB_OUTPUT_DIRECTORY，使 MSVC 的
#   PDB 与产物同目录。目录根变量登记在 cmake/Variables.cmake 的输出目录节。
function(dswy_set_output_directory target)
    set(options "")
    set(oneValueArgs KIND NAME MODULE)
    set(multiValueArgs "")
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT TARGET ${target})
        message(FATAL_ERROR "dswy_set_output_directory: 目标不存在: ${target}")
    endif()
    if(NOT ARG_KIND)
        message(FATAL_ERROR "dswy_set_output_directory: 必须指定 KIND (executable/test/library): ${target}")
    endif()

    if(ARG_KIND STREQUAL "executable")
        if(NOT ARG_NAME)
            set(ARG_NAME "${target}")
        endif()
        set(_out_dir "${DSWY_OUTPUT_BIN_ROOT}/$<CONFIG>/${ARG_NAME}")
    elseif(ARG_KIND STREQUAL "test")
        if(NOT ARG_MODULE)
            message(FATAL_ERROR "dswy_set_output_directory: KIND=test 必须指定 MODULE: ${target}")
        endif()
        set(_out_dir "${DSWY_OUTPUT_TEST_ROOT}/$<CONFIG>/${ARG_MODULE}")
    elseif(ARG_KIND STREQUAL "library")
        if(NOT ARG_MODULE)
            message(FATAL_ERROR "dswy_set_output_directory: KIND=library 必须指定 MODULE: ${target}")
        endif()
        set(_out_dir "${DSWY_OUTPUT_SRC_ROOT}/${ARG_MODULE}/$<CONFIG>")
    else()
        message(FATAL_ERROR "dswy_set_output_directory: 未知 KIND=${ARG_KIND}: ${target}")
    endif()

    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${_out_dir}"
        LIBRARY_OUTPUT_DIRECTORY "${_out_dir}"
        ARCHIVE_OUTPUT_DIRECTORY "${_out_dir}"
        PDB_OUTPUT_DIRECTORY "${_out_dir}"
        COMPILE_PDB_OUTPUT_DIRECTORY "${_out_dir}"
    )
endfunction()

# ==============================================================================
# 变量别名向后兼容区（mylib_* 旧函数名 / 旧变量名转发到 dswy_* 规范名）
# ==============================================================================

# 旧变量名回写（只读兼容：供未迁移脚本读取）
set(MYLIB_CONFIGURED_MODULES_COUNT "${DSWY_CONFIGURED_MODULES_COUNT}")

# 旧函数名转发（源文件与未迁移调用点逐位不变）
function(mylib_add_library)
    dswy_add_library(${ARGV})
endfunction()

function(mylib_add_module MODULE_NAME)
    dswy_add_module(${MODULE_NAME} ${ARGN})
endfunction()

function(mylib_add_interface_module MODULE_NAME)
    dswy_add_interface_module(${MODULE_NAME} ${ARGN})
endfunction()

function(mylib_add_executable)
    dswy_add_executable(${ARGV})
endfunction()

function(mylib_add_executable_if)
    dswy_add_executable_if(${ARGV})
endfunction()

function(mylib_link_whole_archive)
    dswy_link_whole_archive(${ARGV})
endfunction()

function(mylib_declare_module_deps)
    dswy_declare_module_deps(${ARGV})
endfunction()

function(mylib_register_modules)
    dswy_register_modules(${ARGV})
endfunction()

function(mylib_set_output_directory)
    dswy_set_output_directory(${ARGV})
endfunction()

# ==============================================================================
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 函数名）
# ==============================================================================

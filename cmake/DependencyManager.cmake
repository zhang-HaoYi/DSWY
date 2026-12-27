# ==============================================================================
# DSWY 依赖管理模块
# 统一管理第三方依赖查找，实现优先级查找机制
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 函数主名 dswy_*；mylib_* 旧函数名在别名区保留转发。
# ==============================================================================

# ==============================================================================
# 依赖查找优先级（与 vcpkg 工具链协同）：
# 1. vcpkg全局安装包（VCPKG_MANIFEST_MODE=OFF，查 installed/ 目录）
# 2. vcpkg清单模式（VCPKG_MANIFEST_MODE=ON，从 vcpkg.json 安装缺失包）
# 3. 系统路径（find_package 默认搜索行为）
# 4. 用户自定义路径（DSWY_DEP_*_ROOT，兜底）
# 注：无vcpkg时（CMAKE_TOOLCHAIN_FILE 未传入）跳过1-2，直接使用3-4
# ==============================================================================

# ==============================================================================
# 依赖查找结果缓存（声明区）
# ==============================================================================
set(DSWY_DEP_CACHE "" CACHE INTERNAL "依赖查找结果缓存")
set(DSWY_FOUND_DEPS_COUNT 0 CACHE INTERNAL "已找到依赖计数")

# ==============================================================================
# 核心依赖查找函数
# ==============================================================================

# dswy_find_dependency: 统一依赖查找函数
# 参数:
#   PACKAGE - 包名（必需）
#   TARGETS - 导入目标列表（可选，用于现代CMake）
#   COMPONENTS - 组件列表（可选）
#   REQUIRED - 是否必需（可选，默认为可选）
#   QUIET - 静默模式（可选）
# 返回:
#   设置 DSWY_DEP_<PACKAGE>_FOUND 变量
#   设置 DSWY_DEP_<PACKAGE>_VERSION 变量
#   设置 DSWY_DEP_<PACKAGE>_TARGETS 变量
function(dswy_find_dependency)
    # 解析参数
    set(options REQUIRED QUIET)
    set(oneValueArgs PACKAGE)
    set(multiValueArgs TARGETS COMPONENTS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT ARG_PACKAGE)
        message(FATAL_ERROR "dswy_find_dependency: 必须指定PACKAGE参数")
    endif()

    # 转换为大写用于变量命名
    string(TOUPPER ${ARG_PACKAGE} PACKAGE_UPPER)

    # 检查是否已查找过
    if(DEFINED DSWY_DEP_${PACKAGE_UPPER}_FOUND)
        return()
    endif()

    # 构建find_package参数
    set(find_args ${ARG_PACKAGE})

    # 添加组件
    if(ARG_COMPONENTS)
        list(APPEND find_args COMPONENTS ${ARG_COMPONENTS})
    endif()

    # 添加QUIET或REQUIRED
    if(ARG_QUIET)
        list(APPEND find_args QUIET)
    elseif(ARG_REQUIRED)
        list(APPEND find_args REQUIRED)
    else()
        list(APPEND find_args QUIET)
    endif()

    # 执行查找
    find_package(${find_args})

    # 设置结果变量
    set(found_var "${ARG_PACKAGE}_FOUND")
    if(${found_var})
        set(DSWY_DEP_${PACKAGE_UPPER}_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_${PACKAGE_UPPER}_VERSION "${${ARG_PACKAGE}_VERSION}" CACHE INTERNAL "")

        # 确定导入目标
        if(ARG_TARGETS)
            set(DSWY_DEP_${PACKAGE_UPPER}_TARGETS "${ARG_TARGETS}" CACHE INTERNAL "")
        else()
            # 尝试常见的目标命名模式
            set(target_name "${ARG_PACKAGE}::${ARG_PACKAGE}")
            if(TARGET ${target_name})
                set(DSWY_DEP_${PACKAGE_UPPER}_TARGETS "${target_name}" CACHE INTERNAL "")
            else()
                set(DSWY_DEP_${PACKAGE_UPPER}_TARGETS "${ARG_PACKAGE}" CACHE INTERNAL "")
            endif()
        endif()

        # 更新计数
        math(EXPR DSWY_FOUND_DEPS_COUNT "${DSWY_FOUND_DEPS_COUNT} + 1")
        set(DSWY_FOUND_DEPS_COUNT "${DSWY_FOUND_DEPS_COUNT}" CACHE INTERNAL "")

        # 输出日志
        if(NOT ARG_QUIET)
            dswy_log_dependency_detail("${ARG_PACKAGE}" TRUE "${${ARG_PACKAGE}_VERSION}" "${${ARG_PACKAGE}_DIR}")
        endif()
    else()
        set(DSWY_DEP_${PACKAGE_UPPER}_FOUND FALSE CACHE INTERNAL "")
        set(DSWY_DEP_${PACKAGE_UPPER}_VERSION "" CACHE INTERNAL "")
        set(DSWY_DEP_${PACKAGE_UPPER}_TARGETS "" CACHE INTERNAL "")

        if(NOT ARG_QUIET)
            dswy_log_dependency_detail("${ARG_PACKAGE}" FALSE "" "")
        endif()

        if(ARG_REQUIRED)
            message(FATAL_ERROR "必需依赖 ${ARG_PACKAGE} 未找到")
        endif()
    endif()

    # 变量别名向后兼容区（MYLIB_DEP_<PKG>_* 旧变量名回写）
    set(MYLIB_DEP_${PACKAGE_UPPER}_FOUND "${DSWY_DEP_${PACKAGE_UPPER}_FOUND}" CACHE INTERNAL "")
    set(MYLIB_DEP_${PACKAGE_UPPER}_VERSION "${DSWY_DEP_${PACKAGE_UPPER}_VERSION}" CACHE INTERNAL "")
    set(MYLIB_DEP_${PACKAGE_UPPER}_TARGETS "${DSWY_DEP_${PACKAGE_UPPER}_TARGETS}" CACHE INTERNAL "")

    # 添加到缓存
    set(DSWY_DEP_CACHE "${DSWY_DEP_CACHE};${ARG_PACKAGE}" CACHE INTERNAL "")
endfunction()

# ==============================================================================
# 批量依赖查找函数
# ==============================================================================

# dswy_find_dependencies: 批量查找依赖
# 参数:
#   DEPS - 依赖列表（格式：package1;package2;...）
function(dswy_find_dependencies)
    set(multiValueArgs DEPS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    foreach(dep ${ARG_DEPS})
        dswy_find_dependency(PACKAGE ${dep})
    endforeach()
endfunction()

# ==============================================================================
# 依赖链接辅助函数
# ==============================================================================

# dswy_link_dependency: 链接依赖到目标
# 参数:
#   TARGET - 目标名称
#   DEPS - 依赖列表
#   SCOPE - 链接作用域（PUBLIC/PRIVATE/INTERFACE，默认PUBLIC）
function(dswy_link_dependency)
    set(oneValueArgs TARGET SCOPE)
    set(multiValueArgs DEPS)
    cmake_parse_arguments(ARG "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT ARG_TARGET)
        message(FATAL_ERROR "dswy_link_dependency: 必须指定TARGET参数")
    endif()

    if(NOT ARG_SCOPE)
        set(ARG_SCOPE PUBLIC)
    endif()

    foreach(dep ${ARG_DEPS})
        string(TOUPPER ${dep} DEP_UPPER)

        if(DSWY_DEP_${DEP_UPPER}_FOUND)
            set(targets "${DSWY_DEP_${DEP_UPPER}_TARGETS}")
            if(targets)
                target_link_libraries(${ARG_TARGET} ${ARG_SCOPE} ${targets})
            endif()
        endif()
    endforeach()
endfunction()

# ==============================================================================
# 常用依赖查找集合
# ==============================================================================

# dswy_find_common_deps: 查找常用依赖
function(dswy_find_common_deps)
    dswy_log_header("查找常用依赖")

    # JSON库
    find_package(nlohmann_json QUIET)
    if(nlohmann_json_FOUND)
        set(DSWY_DEP_NLOHMANN_JSON_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_NLOHMANN_JSON_TARGETS "nlohmann_json::nlohmann_json" CACHE INTERNAL "")
        dswy_log_dependency_detail("nlohmann_json" TRUE "${nlohmann_json_VERSION}" "${nlohmann_json_DIR}")
    else()
        set(DSWY_DEP_NLOHMANN_JSON_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("nlohmann_json" FALSE "" "")
    endif()

    # HTTP库
    find_package(httplib QUIET)
    if(httplib_FOUND)
        set(DSWY_DEP_HTTPLIB_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_HTTPLIB_TARGETS "httplib::httplib" CACHE INTERNAL "")
        dswy_log_dependency_detail("httplib" TRUE "${httplib_VERSION}" "${httplib_DIR}")
    else()
        set(DSWY_DEP_HTTPLIB_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("httplib" FALSE "" "")
    endif()

    # 加密库
    find_package(OpenSSL QUIET)
    if(OpenSSL_FOUND)
        set(DSWY_DEP_OPENSSL_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_OPENSSL_TARGETS "OpenSSL::SSL;OpenSSL::Crypto" CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenSSL" TRUE "${OpenSSL_VERSION}" "")
    else()
        set(DSWY_DEP_OPENSSL_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenSSL" FALSE "" "")
    endif()

    # 图形库
    find_package(OpenGL QUIET)
    if(OpenGL_FOUND)
        set(DSWY_DEP_OPENGL_FOUND TRUE CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenGL" TRUE "" "")
    else()
        set(DSWY_DEP_OPENGL_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenGL" FALSE "" "")
    endif()

    # GLEW（OpenGL扩展加载库）
    find_package(GLEW QUIET)
    if(GLEW_FOUND)
        set(DSWY_DEP_GLEW_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_GLEW_TARGETS "GLEW::GLEW" CACHE INTERNAL "")
        dswy_log_dependency_detail("GLEW" TRUE "${GLEW_VERSION}" "${GLEW_DIR}")
    else()
        set(DSWY_DEP_GLEW_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("GLEW" FALSE "" "")
    endif()

    find_package(glfw3 QUIET)
    if(glfw3_FOUND)
        set(DSWY_DEP_GLFW3_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_GLFW3_TARGETS "glfw" CACHE INTERNAL "")
        dswy_log_dependency_detail("glfw3" TRUE "${glfw3_VERSION}" "${glfw3_DIR}")
    else()
        set(DSWY_DEP_GLFW3_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("glfw3" FALSE "" "")
    endif()

    find_package(SDL2 QUIET)
    if(SDL2_FOUND)
        set(DSWY_DEP_SDL2_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_SDL2_TARGETS "SDL2::SDL2;SDL2::SDL2main" CACHE INTERNAL "")
        dswy_log_dependency_detail("SDL2" TRUE "${SDL2_VERSION}" "${SDL2_DIR}")
    else()
        set(DSWY_DEP_SDL2_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("SDL2" FALSE "" "")
    endif()

    find_package(SDL2_image QUIET)
    if(SDL2_image_FOUND)
        set(DSWY_DEP_SDL2_IMAGE_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_SDL2_IMAGE_TARGETS "SDL2_image::SDL2_image" CACHE INTERNAL "")
        dswy_log_dependency_detail("SDL2_image" TRUE "${SDL2_image_VERSION}" "${SDL2_image_DIR}")
    else()
        set(DSWY_DEP_SDL2_IMAGE_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("SDL2_image" FALSE "" "")
    endif()

    find_package(SDL2_ttf QUIET)
    if(SDL2_ttf_FOUND)
        set(DSWY_DEP_SDL2_TTF_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_SDL2_TTF_TARGETS "SDL2_ttf::SDL2_ttf" CACHE INTERNAL "")
        dswy_log_dependency_detail("SDL2_ttf" TRUE "${SDL2_ttf_VERSION}" "${SDL2_ttf_DIR}")
    else()
        set(DSWY_DEP_SDL2_TTF_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("SDL2_ttf" FALSE "" "")
    endif()

    # 计算机视觉库
    find_package(OpenCV QUIET)
    if(OpenCV_FOUND)
        set(DSWY_DEP_OPENCV_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_OPENCV_TARGETS "${OpenCV_LIBS}" CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenCV" TRUE "${OpenCV_VERSION}" "${OpenCV_DIR}")
    else()
        set(DSWY_DEP_OPENCV_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenCV" FALSE "" "")
    endif()

    # 并行计算库
    find_package(OpenCL QUIET)
    if(OpenCL_FOUND)
        set(DSWY_DEP_OPENCL_FOUND TRUE CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenCL" TRUE "${OpenCL_VERSION}" "")
    else()
        set(DSWY_DEP_OPENCL_FOUND FALSE CACHE INTERNAL "")
        dswy_log_dependency_detail("OpenCL" FALSE "" "")
    endif()

    # 变量别名向后兼容区（MYLIB_DEP_* 旧变量名回写，未迁移模块读取逐位不变）
    foreach(_dswy_dep_key
            NLOHMANN_JSON HTTPLIB OPENSSL OPENGL GLEW GLFW3 SDL2 SDL2_IMAGE SDL2_TTF OPENCV OPENCL)
        set(MYLIB_DEP_${_dswy_dep_key}_FOUND "${DSWY_DEP_${_dswy_dep_key}_FOUND}" CACHE INTERNAL "")
        set(MYLIB_DEP_${_dswy_dep_key}_TARGETS "${DSWY_DEP_${_dswy_dep_key}_TARGETS}" CACHE INTERNAL "")
    endforeach()
    unset(_dswy_dep_key)

    # ===== 自动回退检测（仅 vcpkg 全局模式下触发） =====
    if(DSWY_VCPKG_EFFECTIVE_MODE STREQUAL "全局模式"
       AND EXISTS "${CMAKE_SOURCE_DIR}/vcpkg.json")
        # 检查代表性依赖是否缺失（覆盖不同模块需求）
        set(_critical_missing FALSE)
        if(NOT nlohmann_json_FOUND)
            set(_critical_missing TRUE)
        endif()

        if(_critical_missing)
            set(_vcpkg_sentinel "${CMAKE_BINARY_DIR}/CMakeFiles/.dswy_vcpkg_manifest_needed")
            file(WRITE "${_vcpkg_sentinel}" "auto-reconfigure-needed")
            message(STATUS "")
            message(STATUS "[DSWY] ====================================================")
            message(STATUS "[DSWY] vcpkg全局模式未找到部分依赖")
            message(STATUS "[DSWY] 已标记清单模式，下次配置将自动切换")
            message(STATUS "[DSWY] 请重新运行cmake配置命令以完成切换")
            message(STATUS "[DSWY] ====================================================")
        endif()
    endif()

    message(STATUS "")
endfunction()

# ==============================================================================
# QuickJS-ng 依赖查找
# ==============================================================================

# dswy_find_quickjs_ng: 查找 QuickJS-ng JS 引擎
# 查找优先级：
#   1. vcpkg 全局安装包
#   2. vcpkg 清单模式回退
#   3. 系统路径
#   4. 用户自定义变量 QUICKJS_NG_ROOT
function(dswy_find_quickjs_ng)
    # 防重入用本次 configure 有效的 GLOBAL 属性标记（不落缓存，跨 configure 会重新探测）；
    # 不能以 DSWY_DEP_QUICKJS_NG_FOUND 为判据（可能被目录级变量或旧缓存遮蔽）。
    get_property(_dswy_qjs_probed GLOBAL PROPERTY DSWY_DEP_QUICKJS_NG_PROBED)
    if(_dswy_qjs_probed)
        return()
    endif()

    set(_found FALSE)
    set(_targets "")
    set(_version "")

    # 尝试查找 qjs 包（vcpkg 安装的 quickjs-ng 使用此名称）
    find_package(qjs CONFIG QUIET)
    if(qjs_FOUND)
        set(_found TRUE)
        set(_version "${qjs_VERSION}")
        if(TARGET qjs)
            set(_targets "qjs")
        endif()
    endif()

    # 直接通过 find_path / find_library 回退查找
    if(NOT _found)
        find_path(_QUICKJS_INCLUDE_DIR NAMES quickjs.h
            PATHS "E:/Environment/c++/vcpkg/installed/x64-windows/include"
            NO_DEFAULT_PATH)
        find_library(_QUICKJS_LIBRARY NAMES quickjs
            PATHS "E:/Environment/c++/vcpkg/installed/x64-windows/lib"
            NO_DEFAULT_PATH)
        message(STATUS "[QuickJS] include_dir=${_QUICKJS_INCLUDE_DIR} library=${_QUICKJS_LIBRARY}")
        if(_QUICKJS_INCLUDE_DIR AND _QUICKJS_LIBRARY)
            set(_found TRUE)
            if(NOT TARGET quickjs-ng::quickjs-ng)
                add_library(quickjs-ng::quickjs-ng UNKNOWN IMPORTED)
                set_target_properties(quickjs-ng::quickjs-ng PROPERTIES
                    IMPORTED_LOCATION "${_QUICKJS_LIBRARY}"
                    INTERFACE_INCLUDE_DIRECTORIES "${_QUICKJS_INCLUDE_DIR}"
                )
            endif()
            set(_targets "quickjs-ng::quickjs-ng")
        endif()
    endif()

    # 回退查找 quickjs-ng 包
    if(NOT _found)
        find_package(quickjs-ng CONFIG QUIET)
        if(quickjs-ng_FOUND)
            set(_found TRUE)
            set(_version "${quickjs-ng_VERSION}")
            if(TARGET quickjs-ng::quickjs-ng)
                set(_targets "quickjs-ng::quickjs-ng")
            endif()
        endif()
    endif()

    # 回退查找 quickjs 包（兼容旧版）
    if(NOT _found)
        find_package(quickjs CONFIG QUIET)
        if(quickjs_FOUND)
            set(_found TRUE)
            set(_version "${quickjs_VERSION}")
            if(TARGET quickjs::quickjs)
                set(_targets "quickjs::quickjs")
            endif()
        endif()
    endif()

    # 尝试用户自定义路径
    if(NOT _found AND DEFINED QUICKJS_NG_ROOT)
        find_path(QUICKJS_NG_INCLUDE_DIR
            NAMES quickjs.h
            PATHS "${QUICKJS_NG_ROOT}/include"
            NO_DEFAULT_PATH
        )
        find_library(QUICKJS_NG_LIBRARY
            NAMES quickjs-ng quickjs
            PATHS "${QUICKJS_NG_ROOT}/lib"
            NO_DEFAULT_PATH
        )
        if(QUICKJS_NG_INCLUDE_DIR AND QUICKJS_NG_LIBRARY)
            set(_found TRUE)
            set(_targets "${QUICKJS_NG_LIBRARY}")
            # 创建导入目标
            if(NOT TARGET quickjs-ng::quickjs-ng)
                add_library(quickjs-ng::quickjs-ng UNKNOWN IMPORTED)
                set_target_properties(quickjs-ng::quickjs-ng PROPERTIES
                    IMPORTED_LOCATION "${QUICKJS_NG_LIBRARY}"
                    INTERFACE_INCLUDE_DIRECTORIES "${QUICKJS_NG_INCLUDE_DIR}"
                )
                set(_targets "quickjs-ng::quickjs-ng")
            endif()
        endif()
    endif()

    # 设置结果
    if(_found)
        set(DSWY_DEP_QUICKJS_NG_FOUND TRUE CACHE INTERNAL "")
        set(DSWY_DEP_QUICKJS_NG_VERSION "${_version}" CACHE INTERNAL "")
        set(DSWY_DEP_QUICKJS_NG_TARGETS "${_targets}" CACHE INTERNAL "")
        math(EXPR DSWY_FOUND_DEPS_COUNT "${DSWY_FOUND_DEPS_COUNT} + 1")
        set(DSWY_FOUND_DEPS_COUNT "${DSWY_FOUND_DEPS_COUNT}" CACHE INTERNAL "")
        dswy_log_dependency_detail("QuickJS-ng" TRUE "${_version}" "")
    else()
        set(DSWY_DEP_QUICKJS_NG_FOUND FALSE CACHE INTERNAL "")
        set(DSWY_DEP_QUICKJS_NG_VERSION "" CACHE INTERNAL "")
        set(DSWY_DEP_QUICKJS_NG_TARGETS "" CACHE INTERNAL "")
        dswy_log_dependency_detail("QuickJS-ng" FALSE "" "")
    endif()

    # 变量别名向后兼容区（MYLIB_DEP_QUICKJS_NG_* 旧变量名回写）
    set(MYLIB_DEP_QUICKJS_NG_FOUND "${DSWY_DEP_QUICKJS_NG_FOUND}" CACHE INTERNAL "")
    set(MYLIB_DEP_QUICKJS_NG_VERSION "${DSWY_DEP_QUICKJS_NG_VERSION}" CACHE INTERNAL "")
    set(MYLIB_DEP_QUICKJS_NG_TARGETS "${DSWY_DEP_QUICKJS_NG_TARGETS}" CACHE INTERNAL "")
    # 调用方目录内若存在同名目录级变量会遮蔽缓存写入，故同步回传父作用域
    set(DSWY_DEP_QUICKJS_NG_FOUND "${DSWY_DEP_QUICKJS_NG_FOUND}" PARENT_SCOPE)
    set(DSWY_DEP_QUICKJS_NG_VERSION "${DSWY_DEP_QUICKJS_NG_VERSION}" PARENT_SCOPE)
    set(DSWY_DEP_QUICKJS_NG_TARGETS "${DSWY_DEP_QUICKJS_NG_TARGETS}" PARENT_SCOPE)
    set(MYLIB_DEP_QUICKJS_NG_FOUND "${MYLIB_DEP_QUICKJS_NG_FOUND}" PARENT_SCOPE)
    set(MYLIB_DEP_QUICKJS_NG_VERSION "${MYLIB_DEP_QUICKJS_NG_VERSION}" PARENT_SCOPE)
    set(MYLIB_DEP_QUICKJS_NG_TARGETS "${MYLIB_DEP_QUICKJS_NG_TARGETS}" PARENT_SCOPE)

    # 标记本次 configure 已探测（GLOBAL 属性，不持久化到缓存）
    set_property(GLOBAL PROPERTY DSWY_DEP_QUICKJS_NG_PROBED TRUE)
    set(DSWY_DEP_CACHE "${DSWY_DEP_CACHE};quickjs-ng" CACHE INTERNAL "")
endfunction()

# ==============================================================================
# 依赖状态检查函数
# ==============================================================================

# dswy_check_dependency: 检查依赖是否可用
# 参数:
#   PACKAGE - 包名
# 返回:
#   在父作用域设置 result_var 为 TRUE/FALSE
function(dswy_check_dependency PACKAGE result_var)
    string(TOUPPER ${PACKAGE} PACKAGE_UPPER)

    if(DSWY_DEP_${PACKAGE_UPPER}_FOUND)
        set(${result_var} TRUE PARENT_SCOPE)
    else()
        # 如果缓存中没有，尝试查找
        dswy_find_dependency(PACKAGE ${PACKAGE} QUIET)
        set(${result_var} ${DSWY_DEP_${PACKAGE_UPPER}_FOUND} PARENT_SCOPE)
    endif()
endfunction()

# dswy_dep_is_found: 简化的依赖检查宏
macro(dswy_dep_is_found PACKAGE)
    string(TOUPPER ${PACKAGE} PACKAGE_UPPER)
    if(DSWY_DEP_${PACKAGE_UPPER}_FOUND)
        set(${PACKAGE}_AVAILABLE TRUE)
    else()
        set(${PACKAGE}_AVAILABLE FALSE)
    endif()
endmacro()

# ==============================================================================
# 变量别名向后兼容区（mylib_* 旧函数名/旧变量名转发到 dswy_* 规范名）
# ==============================================================================
set(MYLIB_FOUND_DEPS_COUNT "${DSWY_FOUND_DEPS_COUNT}")
set(MYLIB_DEP_CACHE "${DSWY_DEP_CACHE}")

function(mylib_find_dependency)
    dswy_find_dependency(${ARGV})
endfunction()

function(mylib_find_dependencies)
    dswy_find_dependencies(${ARGV})
endfunction()

function(mylib_link_dependency)
    dswy_link_dependency(${ARGV})
endfunction()

function(mylib_find_common_deps)
    dswy_find_common_deps(${ARGV})
endfunction()

function(mylib_find_quickjs_ng)
    dswy_find_quickjs_ng(${ARGV})
endfunction()

function(mylib_check_dependency)
    dswy_check_dependency(${ARGV})
endfunction()

macro(mylib_dep_is_found PACKAGE)
    dswy_dep_is_found(${PACKAGE})
endmacro()

# ==============================================================================
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 函数名）
# ==============================================================================

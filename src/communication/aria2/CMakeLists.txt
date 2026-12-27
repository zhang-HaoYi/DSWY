# ==============================================================================
# aria2 子模块构建配置
# aria2 RPC客户端（communication 模块的子功能）
# 依赖：message, nlohmann_json, cpp-httplib
# vcpkg 依赖：vcpkg install nlohmann-json / vcpkg install httplib
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_ARIA2_COMPILE_DEFS MYLIB_EXPORTS DSWY_EXPORTS)

find_package(nlohmann_json QUIET)
find_package(httplib QUIET)

if(nlohmann_json_FOUND AND httplib_FOUND)
    set(DSWY_ARIA2_DEPS_AVAILABLE ON)
else()
    set(DSWY_ARIA2_DEPS_AVAILABLE OFF)
endif()
set(DSWY_ARIA2_DEPS_AVAILABLE "${DSWY_ARIA2_DEPS_AVAILABLE}" PARENT_SCOPE)

if(DSWY_ARIA2_DEPS_AVAILABLE)
    set(DSWY_ARIA2_AVAILABLE TRUE)
    message(STATUS "aria2: 找到依赖 (nlohmann_json, httplib)，启用编译库模式")
    add_library(dswy_aria2
        aria2_rpc.cpp
        detail/aria2_rpc_transport.cpp
        detail/aria2_daemon.cpp
    )

add_library(mylib_aria2 ALIAS dswy_aria2)
else()
    set(DSWY_ARIA2_AVAILABLE FALSE)
    message(STATUS "aria2: 未找到依赖 (nlohmann_json 或 httplib)")
    message(STATUS "aria2: 请通过 vcpkg 安装依赖:")
    message(STATUS "  vcpkg install nlohmann-json")
    message(STATUS "  vcpkg install httplib")
    add_library(dswy_aria2 INTERFACE)

add_library(mylib_aria2 ALIAS dswy_aria2)
endif()

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_aria2 目标名与 MYLIB_ARIA2_AVAILABLE 旧标志）
# ------------------------------------------------------------------------------
set(_DSWY_ARIA2_REAL_TARGET dswy_aria2)
set(MYLIB_ARIA2_AVAILABLE "${DSWY_ARIA2_AVAILABLE}" PARENT_SCOPE)

# ------------------------------------------------------------------------------
set(MYLIB_ARIA2_COMPILE_DEFS "${DSWY_ARIA2_COMPILE_DEFS}")

# 正文要求合规区（仅使用 DSWY_* 与 dswy_* 规范名）
# ------------------------------------------------------------------------------
if(DSWY_ARIA2_AVAILABLE)
    target_include_directories(${_DSWY_ARIA2_REAL_TARGET}
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(${_DSWY_ARIA2_REAL_TARGET}
        PUBLIC dswy_communication
        PUBLIC dswy_message
        PUBLIC nlohmann_json::nlohmann_json
        PUBLIC httplib::httplib
    )

    target_compile_definitions(${_DSWY_ARIA2_REAL_TARGET}
        PRIVATE ${DSWY_ARIA2_COMPILE_DEFS}
        PRIVATE WIN32_LEAN_AND_MEAN
        PRIVATE _WINSOCK_DEPRECATED_NO_WARNINGS
    )

    set_target_properties(${_DSWY_ARIA2_REAL_TARGET} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
else()
    target_include_directories(${_DSWY_ARIA2_REAL_TARGET} INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(${_DSWY_ARIA2_REAL_TARGET} INTERFACE dswy_message)
endif()

# aria2 子模块构建配置
# aria2 RPC客户端（communication 模块的子功能）
# 依赖：message, nlohmann_json, cpp-httplib
#
# vcpkg 依赖：
#   vcpkg install nlohmann-json
#   vcpkg install httplib

# 查找依赖
find_package(nlohmann_json QUIET)
find_package(httplib QUIET)

if(nlohmann_json_FOUND AND httplib_FOUND)
    message(STATUS "aria2: 找到依赖 (nlohmann_json, httplib)，启用编译库模式")
    
    add_library(mylib_aria2
        aria2_rpc.cpp
        detail/aria2_rpc_transport.cpp
        detail/aria2_daemon.cpp
    )

    target_include_directories(mylib_aria2
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(mylib_aria2
        PUBLIC mylib_communication
        PUBLIC mylib_message
        PUBLIC nlohmann_json::nlohmann_json
        PUBLIC httplib::httplib
    )

    target_compile_definitions(mylib_aria2
        PRIVATE MYLIB_EXPORTS
        PRIVATE WIN32_LEAN_AND_MEAN
        PRIVATE _WINSOCK_DEPRECATED_NO_WARNINGS
    )

    set_target_properties(mylib_aria2 PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    
    # 设置 aria2 可用标志
    set(MYLIB_ARIA2_AVAILABLE TRUE PARENT_SCOPE)
else()
    message(STATUS "aria2: 未找到依赖 (nlohmann_json 或 httplib)")
    message(STATUS "aria2: 请通过 vcpkg 安装依赖:")
    message(STATUS "  vcpkg install nlohmann-json")
    message(STATUS "  vcpkg install httplib")
    
    # 创建空目标以保持构建兼容
    add_library(mylib_aria2 INTERFACE)

    target_include_directories(mylib_aria2 INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(mylib_aria2 INTERFACE mylib_message)
    
    set(MYLIB_ARIA2_AVAILABLE FALSE PARENT_SCOPE)
endif()

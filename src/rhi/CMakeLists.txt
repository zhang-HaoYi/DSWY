# rhi 模块构建配置
# 渲染硬件接口模块（依赖 message, config, file）

add_library(mylib_rhi STATIC
    active_device.cpp
    event_manager.cpp
    shader_loader.cpp
    web_rhi_bridge.cpp
    fence_wait_counter.cpp
    webui/http_server.cpp
)

target_include_directories(mylib_rhi PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

# 依赖
target_link_libraries(mylib_rhi PUBLIC
    mylib_message
    mylib_config
    mylib_file
    mylib_runtime
    mylib_network
)

# Windows 平台 DirectX 12 依赖
if(WIN32)
    target_link_libraries(mylib_rhi PUBLIC d3d12 dxgi dxguid)
endif()

# ------------------------------------------------------------------------------
# T2：rhi 图形 API present 钩子（独立子库，显式 mylib_ 前缀，C1/C16）
# ------------------------------------------------------------------------------
# 见 include/rhi/hook/ 与 src/rhi/hook/；CMake 依赖只指向 runtime 三库与 rhi，
# 绝不出现 CV / OpenCV 字样（C6 依赖单向）。本目标由 src/rhi/CMakeLists.txt
# 的 add_subdirectory(hook) 创建，配置阶段即存在，供上层聚合库链接。
add_subdirectory(hook)

# WebUI 模块
option(BUILD_WEBUI "Build WebUI module" ON)

if(BUILD_WEBUI)
    # WebUI 头文件
    set(WEBUI_HEADERS
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/core/webui_types.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/core/resource_manager.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/core/webui_device.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/core/webui_context.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/protocol/message.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/protocol/http_server.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/protocol/websocket_server.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/bridge/command_bridge.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/bridge/command_queue.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/resources/webui_buffer.h
        ${PROJECT_SOURCE_DIR}/include/rhi/webui/resources/webui_texture.h
    )
    
    # 添加 WebUI 头文件到源文件列表
    target_sources(mylib_rhi PRIVATE ${WEBUI_HEADERS})
    
    # 查找 nlohmann_json
    find_package(nlohmann_json QUIET)
    if(nlohmann_json_FOUND)
        target_link_libraries(mylib_rhi PUBLIC nlohmann_json::nlohmann_json)
        message(STATUS "[WebUI] nlohmann_json found")
    else()
        message(STATUS "[WebUI] nlohmann_json not found, some features may be disabled")
    endif()
    
    message(STATUS "[WebUI] Module enabled")
endif()
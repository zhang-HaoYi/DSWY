# rhi 模块构建配置
# 渲染硬件接口模块（依赖 message, config, file）

add_library(dswy_rhi STATIC
    active_device.cpp
    event_manager.cpp
    shader_loader.cpp
    web_rhi_bridge.cpp
    fence_wait_counter.cpp
    webui/http_server.cpp
)
add_library(mylib_rhi ALIAS dswy_rhi)

target_include_directories(dswy_rhi PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

# 依赖
target_link_libraries(dswy_rhi PUBLIC
    dswy_message
    dswy_config
    dswy_file
    dswy_runtime
    dswy_network
)

# Windows 平台 DirectX 12 依赖
if(WIN32)
    target_link_libraries(dswy_rhi PUBLIC d3d12 dxgi dxguid)

    # ---- T16：Agility SDK 1.621 + DXC 1.10 工具链 ----
    # third_party 头目录作为 PUBLIC include：Agility d3d12.h 覆盖 Windows SDK 旧头
    # （新增 D3D_SHADER_MODEL_6_10 / D3D12_FEATURE_LINEAR_ALGEBRA_* 枚举与结构），
    # dxcapi.h 与 dx/linalg.h 由 DXC 1.10.2611.19 提供。目录存在才启用，缺失时
    # 回退系统 SDK 头（只是 SM 6.10 查询/编译路径不可用，旧路径不受影响）。
    set(_mylib_agility_dir "${PROJECT_SOURCE_DIR}/third_party/agility-1.621")
    set(_mylib_dxc_dir "${PROJECT_SOURCE_DIR}/third_party/dxc-1.10.2611.19")
    if(EXISTS "${_mylib_agility_dir}/include/d3d12.h" AND
       EXISTS "${_mylib_dxc_dir}/include/dxcapi.h")
        target_include_directories(dswy_rhi PUBLIC
            $<BUILD_INTERFACE:${_mylib_agility_dir}/include>
            $<BUILD_INTERFACE:${_mylib_dxc_dir}/include>)
        # BUILD_INTERFACE：两个宏与上面的 third_party include 目录同为构建树限定。
        # 安装树不携带 Agility/DXC 头，若把宏导出给安装消费者会导致头文件按“有
        # Agility 头”分支编译却找不到头；改为仅构建树生效，安装树消费者走 #else 回退。
        target_compile_definitions(dswy_rhi PUBLIC
            $<BUILD_INTERFACE:MYLIB_RHI_AGILITY_SDK=1>
            $<BUILD_INTERFACE:MYLIB_RHI_DXC_1_10=1>)

        # D3D12SDKVersion / D3D12SDKPath 导出：对象必须进入最终 exe。
        # dswy_rhi_agility_exports 静态库 + INTERFACE /INCLUDE 强制拉入。
        add_library(dswy_rhi_agility_exports STATIC dx12_agility_exports.cpp)
add_library(mylib_rhi_agility_exports ALIAS dswy_rhi_agility_exports)
        target_include_directories(dswy_rhi_agility_exports PRIVATE
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)
        # BUILD_INTERFACE：导出符号库与 /INCLUDE 仅构建树生效（安装树导出集未收录
        # dswy_rhi_agility_exports，且安装消费者不带 D3D12SDKPath 部署文件）。
        target_link_libraries(dswy_rhi PUBLIC
            $<BUILD_INTERFACE:dswy_rhi_agility_exports>)
        if(MSVC)
            target_link_options(dswy_rhi INTERFACE
                "$<BUILD_INTERFACE:/INCLUDE:D3D12SDKVersion>"
                "$<BUILD_INTERFACE:/INCLUDE:D3D12SDKPath>")
        endif()
        message(STATUS "[RHI] Agility SDK 1.621 + DXC 1.10 工具链已启用: ${_mylib_agility_dir}")
    else()
        message(STATUS "[RHI] third_party Agility/DXC 不完整——回退系统 SDK 头（SM 6.10 路径禁用）")
    endif()
    unset(_mylib_agility_dir)
    unset(_mylib_dxc_dir)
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
    target_sources(dswy_rhi PRIVATE ${WEBUI_HEADERS})
    
    # 查找 nlohmann_json
    find_package(nlohmann_json QUIET)
    if(nlohmann_json_FOUND)
        target_link_libraries(dswy_rhi PUBLIC nlohmann_json::nlohmann_json)
        message(STATUS "[WebUI] nlohmann_json found")
    else()
        message(STATUS "[WebUI] nlohmann_json not found, some features may be disabled")
    endif()
    
    message(STATUS "[WebUI] Module enabled")
endif()
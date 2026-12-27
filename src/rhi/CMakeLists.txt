# ==============================================================================
# rhi 模块构建配置（DSWY 三段结构）
# 渲染硬件接口模块（依赖 message, config, file, runtime, network）
# 后端目录收敛：src/rhi/dx12、src/rhi/opengl、src/rhi/vulkan（由 DSWY_MODULES_ADVANCED 注册）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_RHI_SOURCES
    active_device.cpp
    event_manager.cpp
    shader_loader.cpp
    web_rhi_bridge.cpp
    fence_wait_counter.cpp
    webui/http_server.cpp
)

set(DSWY_RHI_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

set(DSWY_RHI_PRIVATE_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)

dswy_add_library(
    NAME rhi
    SOURCES ${DSWY_RHI_SOURCES}
    DEPENDS message config file runtime network
)

# WebUI 构建开关（选项在根 CMakeLists 声明，此处只消费）
if(BUILD_WEBUI)
    set(DSWY_RHI_WEBUI_HEADERS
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
    target_sources(dswy_rhi PRIVATE ${DSWY_RHI_WEBUI_HEADERS})
    find_package(nlohmann_json QUIET)
    if(nlohmann_json_FOUND)
        set(DSWY_RHI_HAS_NLOHMANN_JSON ON)
    else()
        set(DSWY_RHI_HAS_NLOHMANN_JSON OFF)
    endif()
else()
    set(DSWY_RHI_HAS_NLOHMANN_JSON OFF)
endif()

# T16：Agility SDK 1.621 + DXC 1.10 工具链（仅 Windows；third_party 目录存在才启用）
set(DSWY_RHI_AGILITY_SDK_ENABLED OFF)
if(WIN32)
    set(DSWY_RHI_AGILITY_DIR "${PROJECT_SOURCE_DIR}/third_party/agility-1.621")
    set(DSWY_RHI_DXC_DIR "${PROJECT_SOURCE_DIR}/third_party/dxc-1.10.2611.19")
    if(EXISTS "${DSWY_RHI_AGILITY_DIR}/include/d3d12.h" AND
       EXISTS "${DSWY_RHI_DXC_DIR}/include/dxcapi.h")
        set(DSWY_RHI_AGILITY_SDK_ENABLED ON)
    endif()
endif()

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 回写与 dswy_rhi_agility_exports 别名）
# ------------------------------------------------------------------------------
set(MYLIB_RHI_SOURCES "${DSWY_RHI_SOURCES}")
set(MYLIB_RHI_PUBLIC_INCLUDE_DIRS "${DSWY_RHI_PUBLIC_INCLUDE_DIRS}")
set(MYLIB_RHI_AGILITY_DIR "${DSWY_RHI_AGILITY_DIR}")
set(MYLIB_RHI_DXC_DIR "${DSWY_RHI_DXC_DIR}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_RHI_REAL_TARGET dswy_rhi)

target_include_directories(${_DSWY_RHI_REAL_TARGET}
    PUBLIC ${DSWY_RHI_PUBLIC_INCLUDE_DIRS}
)

if(DSWY_RHI_HAS_NLOHMANN_JSON)
    target_link_libraries(${_DSWY_RHI_REAL_TARGET} PUBLIC nlohmann_json::nlohmann_json)
    message(STATUS "[WebUI] nlohmann_json found")
else()
    message(STATUS "[WebUI] nlohmann_json not found, some features may be disabled")
endif()

# Windows 平台 DirectX 12 依赖
if(WIN32)
    target_link_libraries(${_DSWY_RHI_REAL_TARGET} PUBLIC d3d12 dxgi dxguid)

    if(DSWY_RHI_AGILITY_SDK_ENABLED)
        # third_party 头目录作为 PUBLIC include：Agility d3d12.h 覆盖 Windows SDK 旧头，
        # dxcapi.h 与 dx/linalg.h 由 DXC 1.10 提供；目录存在才启用，缺失时回退系统 SDK 头。
        target_include_directories(${_DSWY_RHI_REAL_TARGET} PUBLIC
            $<BUILD_INTERFACE:${DSWY_RHI_AGILITY_DIR}/include>
            $<BUILD_INTERFACE:${DSWY_RHI_DXC_DIR}/include>)
        # BUILD_INTERFACE：两个宏与 third_party include 目录同为构建树限定，
        # 安装树不携带 Agility/DXC 头，避免消费者按有头分支编译却找不到头。
        target_compile_definitions(${_DSWY_RHI_REAL_TARGET} PUBLIC
            $<BUILD_INTERFACE:DSWY_RHI_AGILITY_SDK=1>
            $<BUILD_INTERFACE:DSWY_RHI_DXC_1_10=1>
            $<BUILD_INTERFACE:MYLIB_RHI_AGILITY_SDK=1>
            $<BUILD_INTERFACE:MYLIB_RHI_DXC_1_10=1>)

        # D3D12SDKVersion / D3D12SDKPath 导出：对象必须进入最终 exe。
        # dswy_rhi_agility_exports 静态库 + INTERFACE /INCLUDE 强制拉入。
        add_library(dswy_rhi_agility_exports STATIC dx12_agility_exports.cpp)
        target_include_directories(dswy_rhi_agility_exports PRIVATE
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)
        target_link_libraries(${_DSWY_RHI_REAL_TARGET} PUBLIC
            $<BUILD_INTERFACE:dswy_rhi_agility_exports>)
        if(MSVC)
            target_link_options(${_DSWY_RHI_REAL_TARGET} INTERFACE
                "$<BUILD_INTERFACE:/INCLUDE:D3D12SDKVersion>"
                "$<BUILD_INTERFACE:/INCLUDE:D3D12SDKPath>")
        endif()
        message(STATUS "[RHI] Agility SDK 1.621 + DXC 1.10 工具链已启用: ${DSWY_RHI_AGILITY_DIR}")
    else()
        message(STATUS "[RHI] third_party Agility/DXC 不完整，回退系统 SDK 头（SM 6.10 路径禁用）")
    endif()
endif()

# 变量别名向后兼容区：导出符号库目标别名
if(TARGET dswy_rhi_agility_exports)
    add_library(mylib_rhi_agility_exports ALIAS dswy_rhi_agility_exports)
endif()

# ------------------------------------------------------------------------------
# T2：rhi 图形 API present 钩子（独立子库，源目录 src/rhi/hook）
# ------------------------------------------------------------------------------
# 见 include/rhi/hook/ 与 src/rhi/hook/；CMake 依赖只指向 runtime 三库与 rhi，
# 绝不出现 CV / OpenCV 字样（C6 依赖单向）。本目标由本文件 add_subdirectory(hook)
# 创建，配置阶段即存在，供上层聚合库链接。
add_subdirectory(hook)

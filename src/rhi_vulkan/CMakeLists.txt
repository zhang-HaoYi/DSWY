# Vulkan 后端模块构建配置
# 提供 Vulkan 渲染后端实现（T3：构建与注册骨架；功能自 T4 起落地）
#
# 门禁 = 开关 + 依赖（**非平台门禁**）：
#   MYLIB_RHI_VULKAN_ENABLED 由根 CMakeLists 在 add_subdirectory(src) 前按
#   「MYLIB_RHI_WITH_VULKAN=ON 且 find_package(Vulkan) 成功（vulkan-loader +
#   vulkan-headers）」计算一次——该变量同时驱动全局宏 MYLIB_RHI_HAS_VULKAN
#   的定义，因此宏与本目标的存在条件**严格一致（同源同值）**。
#   开关 OFF / 依赖缺失 ⇒ 直接 return() 跳过，不建目标、不定义宏。

if(NOT MYLIB_RHI_VULKAN_ENABLED)
    message(STATUS "Vulkan 后端未启用（MYLIB_RHI_WITH_VULKAN=OFF 或 Vulkan 依赖缺失），跳过")
    return()
endif()

# Vulkan 后端库（T3 仅 1 个注册 TU，仿 src/rhi_dx12 结构；T4+ 追加实现 TU）
add_library(dswy_rhi_vulkan STATIC
    vk_backend_register.cpp
)

add_library(mylib_rhi_vulkan ALIAS dswy_rhi_vulkan)
target_include_directories(dswy_rhi_vulkan
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>
)

# 依赖 RHI 核心接口（注册 TU 只消费头文件接口，与 dswy_rhi_dx12 同款）
target_link_libraries(dswy_rhi_vulkan
    PUBLIC dswy_rhi
    PRIVATE dswy_message
)

# Vulkan loader（门禁已通过 ⇒ 目标必在）：PRIVATE 链接，仅进本目标的
# LINK_LIBRARIES / $<LINK_ONLY:>，与 MYLIB_RHI_HAS_VULKAN 宏无关（Q 门禁只约束宏）
if(TARGET Vulkan::Vulkan)
    target_link_libraries(dswy_rhi_vulkan PRIVATE Vulkan::Vulkan)
elseif(TARGET Vulkan::Loader)
    target_link_libraries(dswy_rhi_vulkan PRIVATE Vulkan::Loader)
endif()

# 编译定义
target_compile_definitions(dswy_rhi_vulkan
    PRIVATE
        MYLIB_EXPORTS
)

# 设置属性
set_target_properties(dswy_rhi_vulkan PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

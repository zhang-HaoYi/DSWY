# ==============================================================================
# DSWY 主构建配置
# 采用变量解构方式统一管理项目配置
# ==============================================================================

cmake_minimum_required(VERSION 3.20)

# ==============================================================================
# 加载核心模块
# ==============================================================================
# 变量管理
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Variables.cmake)

# 日志系统
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Logging.cmake)

# 平台配置
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Platform.cmake)

# 依赖管理
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/DependencyManager.cmake)

# 模块辅助函数
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ModuleHelpers.cmake)

# ==============================================================================
# 项目定义
# ==============================================================================
project(${DSWY_PROJECT_NAME}
    VERSION ${DSWY_VERSION}
    LANGUAGES ${DSWY_LANGUAGES}
    DESCRIPTION "${DSWY_DESCRIPTION}"
)

# ==============================================================================
# T16：Agility SDK 1.621 / DXC 1.10 工具链目录与运行时分发
# ==============================================================================
# - third_party/agility-1.621：D3D12 1.621 头 + D3D12Core.dll / d3d12SDKLayers.dll
# - third_party/dxc-1.10.2611.19：DXC 1.10.2611.19 头（dxcapi.h / dx/linalg.h）+ 运行时
# 可执行文件构建后统一复制运行时分发文件（见 dswy_deploy_dx12_runtime）：
#   exe 目录/D3D12/D3D12Core.dll 与 d3d12SDKLayers.dll（D3D12SDKPath 相对口径）
#   exe 目录/dxcompiler.dll 与 dxil.dll（DXC 运行时）
#   exe 目录/DXC/include/dx/linalg.h（SM 6.10 着色器包含路径）
# 只链接 dswy_rhi 的可执行文件才导出 D3D12SDKVersion / D3D12SDKPath；其他可执行
# 文件仅多出复制动作，不产生 SDK 符号引用。
set(DSWY_AGILITY_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/agility-1.621")
set(DSWY_DXC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dxc-1.10.2611.19")
# 变量别名向后兼容区（旧变量名保留）
set(MYLIB_AGILITY_SDK_DIR "${DSWY_AGILITY_SDK_DIR}")
set(MYLIB_DXC_DIR "${DSWY_DXC_DIR}")

# 可执行目标的运行时部署：覆盖内建 target_link_libraries，在链接调用点按目标
# 类型追加幂等 POST_BUILD（见 cmake/Platform.cmake 的 dswy_deploy_dx12_runtime）。
# 不覆盖内建 add_executable：本工程经 vcpkg toolchain 已覆盖该命令，二次覆盖会
# 触发覆盖链递归；target_link_libraries 未被 vcpkg 覆盖。平台辅助函数同时兜底。
if(WIN32)
    function(target_link_libraries _dswy_tll_target)
        _target_link_libraries(${ARGV})
        if(TARGET ${_dswy_tll_target})
            get_target_property(_dswy_tll_type ${_dswy_tll_target} TYPE)
            if(_dswy_tll_type STREQUAL "EXECUTABLE")
                dswy_deploy_dx12_runtime(${_dswy_tll_target})
            endif()
        endif()
    endfunction()
endif()

# ==============================================================================
# 输出项目配置信息
# ==============================================================================
dswy_log_header("项目初始化")
dswy_log_config("项目名称" "${DSWY_PROJECT_NAME}")
dswy_log_config("版本" "${DSWY_VERSION}")
dswy_log_config("C++标准" "C++${DSWY_CXX_STANDARD}")
dswy_log_config("构建类型" "${CMAKE_BUILD_TYPE}")
dswy_log_config("调试层 DSWY_DEBUG_LAYER" "${DSWY_DEBUG_LAYER}")

# 检测平台特性
dswy_check_platform_features()
dswy_log_platform_info()

# ==============================================================================
# C++ 标准设置
# ==============================================================================
set(CMAKE_CXX_STANDARD ${DSWY_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ${DSWY_CXX_STANDARD_REQUIRED})
set(CMAKE_CXX_EXTENSIONS ${DSWY_CXX_EXTENSIONS})

# ==============================================================================
# 全局编译配置
# ==============================================================================
# 导出宏定义：静态库使用 DSWY_STATIC（兼容 MYLIB_STATIC），动态库使用 DSWY_EXPORTS（兼容 MYLIB_EXPORTS）
if(DSWY_BUILD_SHARED)
    add_compile_definitions(DSWY_EXPORTS MYLIB_EXPORTS)
else()
    add_compile_definitions(DSWY_STATIC MYLIB_STATIC)
endif()

# MSVC 编译选项
if(MSVC)
    add_compile_options("/utf-8")
    # /MP: 默认启用多进程（多线程）编译，加速构建
    add_compile_options("/MP")
    # /FS: 强制同步 PDB 写入，解决 /MP + /Zi 的竞争问题
    add_compile_options("/FS")

endif()

# ==============================================================================
# AddressSanitizer (ASan) 配置（T6：多配置感知，VS 多配置与 Ninja 单配置均生效）
# ==============================================================================
# 旧实现把 ASan 藏在 if(MSVC) 内且要求 CMAKE_BUILD_TYPE STREQUAL "Debug"；
# VS 多配置生成器下 CMAKE_BUILD_TYPE 为空，开关永不生效。现按 MYLIB_ENABLE_ASAN
# 单一入口判定，编译器分支分别下发编译与链接选项；MYLIB_ASAN_ACTIVE 在
# cmake/Variables.cmake 全局下发，用于传导启用态给 debug::test 测试框架。
if(DSWY_ENABLE_ASAN)
    if(MSVC)
        add_compile_options("/fsanitize=address")
        # MSVC 由 cl 的 /fsanitize=address 驱动 ASAN 运行时链接，link.exe 不识别该开关
        # /RTC (栈帧检查) 与 /INCREMENTAL (增量链接) 与 ASan 冲突；
        # CMAKE_CXX_FLAGS_DEBUG 与 CMAKE_EXE_LINKER_FLAGS_DEBUG 为 VS 与 Ninja 共用。
        string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        string(REPLACE "/RTC" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        string(REPLACE "/INCREMENTAL" "" CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS_DEBUG}")
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /INCREMENTAL:NO")
        message(STATUS "AddressSanitizer (ASan) 已开启 [MSVC]")
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
        message(STATUS "AddressSanitizer (ASan) 已开启 [${CMAKE_CXX_COMPILER_ID}]")
    else()
        message(WARNING "DSWY_ENABLE_ASAN=ON，但编译器 ${CMAKE_CXX_COMPILER_ID} 未配置 ASan 选项")
    endif()
endif()

# ==============================================================================
# 构建选项处理
# ==============================================================================
if(DSWY_BUILD_SHARED)
    set(BUILD_SHARED_LIBS ON)
    dswy_log_config("库类型" "动态库")
else()
    dswy_log_config("库类型" "静态库")
endif()

# ==============================================================================
# 查找常用依赖
# ==============================================================================
dswy_find_common_deps()

# 输出vcpkg模式信息
dswy_log_config("vcpkg模式" "${DSWY_VCPKG_EFFECTIVE_MODE}")

# ==============================================================================
# hwinfo 可信静态清单封装（仅 Windows 接入 lfreist-hwinfo；非 Windows 不引入依赖）
# ==============================================================================
add_library(dswy_runtime_hwinfo STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/device/hwinfo_snapshot.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/runtime/device/hwinfo_snapshot.hpp
)
add_library(mylib_runtime_hwinfo ALIAS dswy_runtime_hwinfo)
# 输出目录统一登记（T5）：与 src/runtime 模块库同位，落 <构建根>/src/runtime/<cfg>
dswy_set_output_directory(dswy_runtime_hwinfo KIND library MODULE runtime)
target_include_directories(dswy_runtime_hwinfo PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
if(WIN32)
    find_package(lfreist-hwinfo CONFIG REQUIRED)
    # 安装树导出不引用外部 imported 目标，构建树照常获得 lfreist-hwinfo 符号面
    target_link_libraries(dswy_runtime_hwinfo PUBLIC
        $<BUILD_INTERFACE:lfreist-hwinfo::hwinfo>)
    dswy_log_config("lfreist-hwinfo" "已找到（Windows 可信字段封装）")
endif()
if(MSVC)
    # WMI/COM 异常捕获需要完整 C++ 栈展开语义
    target_compile_options(dswy_runtime_hwinfo PUBLIC /EHsc)
endif()
dswy_set_platform_definitions(dswy_runtime_hwinfo)
dswy_set_platform_compile_options(dswy_runtime_hwinfo)
dswy_link_platform_libs(dswy_runtime_hwinfo)

# ==============================================================================
# RHI 后端存在性宏（全局，必须在 add_subdirectory(src) 前定义）
# ==============================================================================
# 语义：本次构建中哪些 RHI 后端"被编译进了工程"（≠ 是否链接到某个目标）。
# 用途：rhi/force_register_all.h 与 rhi/backend_registry.h 的防御性注册按此
#       决定引用哪些后端的 register_backend() 符号。
# 拓扑理由：宏对全部 TU 一致 ⇒ 同一 inline 函数定义处处相同（无 ODR 分裂）；
#       符号「声明在头、实现随库、最终 exe 解析」，单后端目标只需链接它
#       实际触达的后端（未构建的后端宏不存在 ⇒ 不产生符号引用）。
# 一致性：条件与 src/rhi/opengl / src/rhi/dx12 / src/rhi/vulkan 的目标存在条件严格一致
#       （OpenGL+GLEW 找到才建 GL 后端；WIN32 才建 DX12 后端；
#        DSWY_RHI_WITH_VULKAN 开关 + find_package(Vulkan) 成功才建 Vulkan 后端）。
# 变量别名向后兼容区（旧名 MYLIB_RHI_HAS_* 与 DSWY_RHI_HAS_* 同值全局定义）
# WebUI 构建开关（rhi 专属；WebUI 完整后端尚未接入统一注册面，见 rhi 手册待确认清单）
option(BUILD_WEBUI "Build WebUI module" ON)
find_package(OpenGL QUIET)
find_package(GLEW QUIET)
if(OpenGL_FOUND AND GLEW_FOUND)
    add_compile_definitions(DSWY_RHI_HAS_OPENGL=1 MYLIB_RHI_HAS_OPENGL=1)
endif()
if(WIN32)
    add_compile_definitions(DSWY_RHI_HAS_DX12=1 MYLIB_RHI_HAS_DX12=1)
endif()

# ── Vulkan 后端（T3）：开关 + 依赖门禁，非平台门禁 ──
# DSWY_RHI_VULKAN_ENABLED 是宏与目标的唯一事实源：本处计算一次，
# src/rhi/vulkan/CMakeLists.txt 用同一变量决定是否建目标（return() 跳过），
# 因此「DSWY_RHI_HAS_VULKAN 宏定义条件」与「dswy_rhi_vulkan 目标存在条件」
# 严格一致（同源同值，不靠两处表达式各自求值）。
# 开关 OFF 时不 find_package(Vulkan)、不定义宏 ⇒ 不带 vk 配置完全不需要 Vulkan。
set(DSWY_RHI_VULKAN_ENABLED OFF)
if(DSWY_RHI_WITH_VULKAN)
    find_package(Vulkan QUIET)   # vulkan-loader + vulkan-headers（vcpkg）
    if(Vulkan_FOUND)
        set(DSWY_RHI_VULKAN_ENABLED ON)
    else()
        message(STATUS "[RHI] Vulkan 未找到（vulkan-loader/vulkan-headers），本构建跳过 Vulkan 后端")
    endif()
endif()
# 变量别名向后兼容区（旧名与 DSWY_* 同值全局定义）
set(MYLIB_RHI_VULKAN_ENABLED "${DSWY_RHI_VULKAN_ENABLED}")
if(DSWY_RHI_VULKAN_ENABLED)
    add_compile_definitions(DSWY_RHI_HAS_VULKAN=1 MYLIB_RHI_HAS_VULKAN=1)
endif()

# ==============================================================================
# 添加源码目录
# ==============================================================================
add_subdirectory(src)

# ==============================================================================
# 伞状目标：统一链接所有已构建的 mylib_ 模块（主库编译名 dswy）
# ==============================================================================
set(_DSWY_UMBRELLA_SUBTARGETS
    dswy_debug     dswy_message   dswy_id        dswy_config    dswy_file      dswy_argparse
    dswy_parser    dswy_network   dswy_communication
    dswy_audio
    dswy_communication_adb
    dswy_ai_client     dswy_ai_neural_network
    dswy_ai_network    dswy_ai_network_gpu
    dswy_ai_tool
    dswy_ai_agent
    dswy_CV        dswy_rhi       dswy_rhi_dx12      dswy_rhi_opengl
    dswy_cv_screenshot    dswy_rhi_hook    dswy_cv_screenshot_hook
    dswy_engine
    dswy_UI        dswy_ui_sdl2   dswy_ui_rhi        dswy_ui_core
    dswy_ui_terminal
    dswy_python    dswy_aria2        dswy_ffmpeg    dswy_docker
)
set(_DSWY_UMBRELLA_LIBS "")
foreach(_t ${_DSWY_UMBRELLA_SUBTARGETS})
    if(TARGET ${_t})
        list(APPEND _DSWY_UMBRELLA_LIBS ${_t})
    endif()
endforeach()
# 生成锚点 TU，使 dswy 成为可独立构建的实体静态库目标：
# cmake --build build --target dswy 即编译主库全部模块（不含测试与示例）。
set(_DSWY_ANCHOR_CPP "${CMAKE_CURRENT_BINARY_DIR}/dswy_anchor.cpp")
file(WRITE "${_DSWY_ANCHOR_CPP}"
    "// DSWY 主库目标锚点（由根 CMakeLists.txt 生成）\n"
    "namespace dswy { constexpr int umbrella_anchor = 1; }\n"
)
add_library(dswy STATIC "${_DSWY_ANCHOR_CPP}")
target_link_libraries(dswy PUBLIC ${_DSWY_UMBRELLA_LIBS})
# T3 Vulkan 后端：伞状目标仅以 BUILD_INTERFACE 挂入。
# 原因：cmake/InstallRules.cmake 的导出集 MYLIB_ALL_TARGETS 尚未收录
# dswy_rhi_vulkan（该文件不在 T3 允许修改清单内），若直接放进上面的
# INTERFACE 链接列表，install(EXPORT) 生成阶段会报
# 「requires target "dswy_rhi_vulkan" that is not in any export set」而失败。
# BUILD_INTERFACE 包装 ⇒ 安装树导出不引用它（安装树消费者重编译时
# MYLIB_RHI_HAS_VULKAN 未定义、无需该符号），构建树消费者照常获得
# 符号面补链（触达 instance()/force_register_all 的 TU 须链全部已构建后端）。
if(TARGET dswy_rhi_vulkan)
    target_link_libraries(dswy PUBLIC $<BUILD_INTERFACE:dswy_rhi_vulkan>)
endif()
dswy_log_config("伞状目标 dswy" "已创建，包含 ${_DSWY_UMBRELLA_LIBS} 个模块")

# ==============================================================================
# 测试
# ==============================================================================
if(DSWY_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    dswy_log_config("测试" "已启用")
endif()

# ==============================================================================
# 示例
# ==============================================================================
if(DSWY_BUILD_EXAMPLES)
    add_subdirectory(examples)
    dswy_log_config("示例" "已启用")
endif()

# ==============================================================================
# 安装规则
# ==============================================================================
if(DSWY_INSTALL)
    include(cmake/InstallRules.cmake)
    dswy_log_config("安装" "已启用")
endif()

# ==============================================================================
# 输出最终构建报告
# ==============================================================================
dswy_log_final_report()

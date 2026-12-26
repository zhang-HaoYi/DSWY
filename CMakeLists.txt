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
project(${MYLIB_PROJECT_NAME}
    VERSION ${MYLIB_VERSION}
    LANGUAGES ${MYLIB_LANGUAGES}
    DESCRIPTION "${MYLIB_DESCRIPTION}"
)

# ==============================================================================
# T16：Agility SDK 1.621 / DXC 1.10 工具链目录与运行时分发
# ==============================================================================
# - third_party/agility-1.621：D3D12 1.621 头 + D3D12Core.dll / d3d12SDKLayers.dll
# - third_party/dxc-1.10.2611.19：DXC 1.10.2611.19 头（dxcapi.h / dx/linalg.h）+ 运行时
# 可执行文件构建后统一复制运行时分发文件（见 mylib_deploy_dx12_runtime）：
#   exe 目录/D3D12/D3D12Core.dll 与 d3d12SDKLayers.dll（D3D12SDKPath 相对口径）
#   exe 目录/dxcompiler.dll 与 dxil.dll（DXC 运行时）
#   exe 目录/DXC/include/dx/linalg.h（SM 6.10 着色器包含路径）
# 只链接 mylib_rhi 的可执行文件才导出 D3D12SDKVersion / D3D12SDKPath；其他可执行
# 文件仅多出复制动作，不产生 SDK 符号引用。
set(MYLIB_AGILITY_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/agility-1.621")
set(MYLIB_DXC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/dxc-1.10.2611.19")

# 可执行目标的运行时部署：覆盖内建 target_link_libraries，在链接调用点按目标
# 类型追加幂等 POST_BUILD（见 cmake/Platform.cmake 的 mylib_deploy_dx12_runtime）。
# 不覆盖内建 add_executable：本工程经 vcpkg toolchain 已覆盖该命令，二次覆盖会
# 触发覆盖链递归；target_link_libraries 未被 vcpkg 覆盖。平台辅助函数同时兜底。
if(WIN32)
    function(target_link_libraries _mylib_tll_target)
        _target_link_libraries(${ARGV})
        if(TARGET ${_mylib_tll_target})
            get_target_property(_mylib_tll_type ${_mylib_tll_target} TYPE)
            if(_mylib_tll_type STREQUAL "EXECUTABLE")
                mylib_deploy_dx12_runtime(${_mylib_tll_target})
            endif()
        endif()
    endfunction()
endif()

# ==============================================================================
# 输出项目配置信息
# ==============================================================================
mylib_log_header("项目初始化")
mylib_log_config("项目名称" "${MYLIB_PROJECT_NAME}")
mylib_log_config("版本" "${MYLIB_VERSION}")
mylib_log_config("C++标准" "C++${MYLIB_CXX_STANDARD}")
mylib_log_config("构建类型" "${CMAKE_BUILD_TYPE}")
mylib_log_config("调试层 DSWY_DEBUG_LAYER" "${DSWY_DEBUG_LAYER}")

# 检测平台特性
mylib_check_platform_features()
mylib_log_platform_info()

# ==============================================================================
# C++ 标准设置
# ==============================================================================
set(CMAKE_CXX_STANDARD ${MYLIB_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ${MYLIB_CXX_STANDARD_REQUIRED})
set(CMAKE_CXX_EXTENSIONS ${MYLIB_CXX_EXTENSIONS})

# ==============================================================================
# 全局编译配置
# ==============================================================================
# 导出宏定义：静态库使用 MYLIB_STATIC，动态库使用 MYLIB_EXPORTS
if(MYLIB_BUILD_SHARED)
    add_compile_definitions(MYLIB_EXPORTS DSWY_EXPORTS)
else()
    add_compile_definitions(MYLIB_STATIC DSWY_STATIC)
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
if(MYLIB_BUILD_SHARED)
    set(BUILD_SHARED_LIBS ON)
    mylib_log_config("库类型" "动态库")
else()
    mylib_log_config("库类型" "静态库")
endif()

# ==============================================================================
# 查找常用依赖
# ==============================================================================
mylib_find_common_deps()

# 输出vcpkg模式信息
mylib_log_config("vcpkg模式" "${MYLIB_VCPKG_EFFECTIVE_MODE}")

# ==============================================================================
# hwinfo 可信静态清单封装（仅 Windows 接入 lfreist-hwinfo；非 Windows 不引入依赖）
# ==============================================================================
add_library(mylib_runtime_hwinfo STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/device/hwinfo_snapshot.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/include/runtime/device/hwinfo_snapshot.hpp
)
# 输出目录统一登记（T5）：与 src/runtime 模块库同位，落 <构建根>/src/runtime/<cfg>
mylib_set_output_directory(mylib_runtime_hwinfo KIND library MODULE runtime)
target_include_directories(mylib_runtime_hwinfo PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)
if(WIN32)
    find_package(lfreist-hwinfo CONFIG REQUIRED)
    # 安装树导出不引用外部 imported 目标，构建树照常获得 lfreist-hwinfo 符号面
    target_link_libraries(mylib_runtime_hwinfo PUBLIC
        $<BUILD_INTERFACE:lfreist-hwinfo::hwinfo>)
    mylib_log_config("lfreist-hwinfo" "已找到（Windows 可信字段封装）")
endif()
if(MSVC)
    # WMI/COM 异常捕获需要完整 C++ 栈展开语义
    target_compile_options(mylib_runtime_hwinfo PUBLIC /EHsc)
endif()
mylib_set_platform_definitions(mylib_runtime_hwinfo)
mylib_set_platform_compile_options(mylib_runtime_hwinfo)
mylib_link_platform_libs(mylib_runtime_hwinfo)

# ==============================================================================
# RHI 后端存在性宏（全局，必须在 add_subdirectory(src) 前定义）
# ==============================================================================
# 语义：本次构建中哪些 RHI 后端"被编译进了工程"（≠ 是否链接到某个目标）。
# 用途：rhi/force_register_all.h 与 rhi/backend_registry.h 的防御性注册按此
#       决定引用哪些后端的 register_backend() 符号。
# 拓扑理由：宏对全部 TU 一致 ⇒ 同一 inline 函数定义处处相同（无 ODR 分裂）；
#       符号「声明在头、实现随库、最终 exe 解析」，单后端目标只需链接它
#       实际触达的后端（未构建的后端宏不存在 ⇒ 不产生符号引用）。
# 一致性：条件与 src/rhi_opengl / src/rhi_dx12 / src/rhi_vulkan 的目标存在条件严格一致
#       （OpenGL+GLEW 找到才建 GL 后端；WIN32 才建 DX12 后端；
#        MYLIB_RHI_WITH_VULKAN 开关 + find_package(Vulkan) 成功才建 Vulkan 后端）。
find_package(OpenGL QUIET)
find_package(GLEW QUIET)
if(OpenGL_FOUND AND GLEW_FOUND)
    add_compile_definitions(MYLIB_RHI_HAS_OPENGL=1)
endif()
if(WIN32)
    add_compile_definitions(MYLIB_RHI_HAS_DX12=1)
endif()

# ── Vulkan 后端（T3）：开关 + 依赖门禁，非平台门禁 ──
# MYLIB_RHI_VULKAN_ENABLED 是宏与目标的**唯一事实源**：本处计算一次，
# src/rhi_vulkan/CMakeLists.txt 用同一变量决定是否建目标（return() 跳过），
# 因此「MYLIB_RHI_HAS_VULKAN 宏定义条件」与「mylib_rhi_vulkan 目标存在条件」
# 严格一致（同源同值，不靠两处表达式各自求值）。
# 开关 OFF 时不 find_package(Vulkan)、不定义宏 ⇒ 不带 vk 配置完全不需要 Vulkan。
set(MYLIB_RHI_VULKAN_ENABLED OFF)
if(MYLIB_RHI_WITH_VULKAN)
    find_package(Vulkan QUIET)   # vulkan-loader + vulkan-headers（vcpkg）
    if(Vulkan_FOUND)
        set(MYLIB_RHI_VULKAN_ENABLED ON)
    else()
        message(STATUS "[RHI] Vulkan 未找到（vulkan-loader/vulkan-headers），本构建跳过 Vulkan 后端")
    endif()
endif()
if(MYLIB_RHI_VULKAN_ENABLED)
    add_compile_definitions(MYLIB_RHI_HAS_VULKAN=1)
endif()

# ==============================================================================
# 添加源码目录
# ==============================================================================
add_subdirectory(src)

# ==============================================================================
# 伞状目标：统一链接所有已构建的 mylib_ 模块（主库编译名 dswy）
# ==============================================================================
set(_MYLIB_UMBRELLA_SUBTARGETS
    mylib_debug     mylib_message   mylib_id        mylib_config    mylib_file      mylib_argparse
    mylib_parser
    mylib_parser    mylib_thread    mylib_network   mylib_communication
    mylib_communication_adb   mylib_office
    mylib_ai_client     mylib_ai_neural_network
    mylib_ai_network    mylib_ai_network_gpu
    mylib_ai_tool
    mylib_ai_agent
    mylib_CV        mylib_rhi       mylib_rhi_dx12      mylib_rhi_opengl
    mylib_cv_screenshot    mylib_rhi_hook    mylib_cv_screenshot_hook
    mylib_engine
    mylib_UI        mylib_ui_sdl2   mylib_ui_rhi        mylib_ui_core
    mylib_ui_terminal
    mylib_module_loader
    mylib_python    mylib_aria2        mylib_ffmpeg    mylib_docker
)
set(_MYLIB_UMBRELLA_LIBS "")
foreach(_t ${_MYLIB_UMBRELLA_SUBTARGETS})
    if(TARGET ${_t})
        list(APPEND _MYLIB_UMBRELLA_LIBS ${_t})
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
target_link_libraries(dswy PUBLIC ${_MYLIB_UMBRELLA_LIBS})
# T3 Vulkan 后端：伞状目标**仅以 BUILD_INTERFACE 挂入**。
# 原因：cmake/InstallRules.cmake 的导出集 MYLIB_ALL_TARGETS 尚未收录
# mylib_rhi_vulkan（该文件不在 T3 允许修改清单内），若直接放进上面的
# INTERFACE 链接列表，install(EXPORT) 生成阶段会报
# 「requires target "mylib_rhi_vulkan" that is not in any export set」而失败。
# BUILD_INTERFACE 包装 ⇒ 安装树导出不引用它（安装树消费者重编译时
# MYLIB_RHI_HAS_VULKAN 未定义、无需该符号），构建树消费者照常获得
# 符号面补链（触达 instance()/force_register_all 的 TU 须链全部已构建后端）。
if(TARGET mylib_rhi_vulkan)
    target_link_libraries(dswy PUBLIC $<BUILD_INTERFACE:mylib_rhi_vulkan>)
endif()
mylib_log_config("伞状目标 dswy" "已创建，包含 ${_MYLIB_UMBRELLA_LIBS} 个模块")

# ==============================================================================
# 测试
# ==============================================================================
if(MYLIB_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    mylib_log_config("测试" "已启用")
endif()

# ==============================================================================
# 示例
# ==============================================================================
if(MYLIB_BUILD_EXAMPLES)
    add_subdirectory(examples)
    mylib_log_config("示例" "已启用")
endif()

# ==============================================================================
# 安装规则
# ==============================================================================
if(MYLIB_INSTALL)
    include(cmake/InstallRules.cmake)
    mylib_log_config("安装" "已启用")
endif()

# ==============================================================================
# 输出最终构建报告
# ==============================================================================
mylib_log_final_report()

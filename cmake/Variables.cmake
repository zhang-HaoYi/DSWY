# ==============================================================================
# Mylib 变量集中管理模块
# 统一管理所有项目配置变量，建立清晰的命名规范和层级结构
# ==============================================================================

# ==============================================================================
# 项目元数据
# ==============================================================================
set(MYLIB_PROJECT_NAME "dswy")
set(MYLIB_VERSION_MAJOR 1)
set(MYLIB_VERSION_MINOR 14)
set(MYLIB_VERSION_PATCH 35)
set(MYLIB_VERSION "${MYLIB_VERSION_MAJOR}.${MYLIB_VERSION_MINOR}.${MYLIB_VERSION_PATCH}")
set(MYLIB_DESCRIPTION "A comprehensive C++ utility library")
set(MYLIB_LANGUAGES CXX)

# ==============================================================================
# C++ 标准配置
# ==============================================================================
set(MYLIB_CXX_STANDARD 20)
set(MYLIB_CXX_STANDARD_REQUIRED ON)
set(MYLIB_CXX_EXTENSIONS OFF)

# ==============================================================================
# 构建选项（可通过CMake命令行或Presets配置）
# ==============================================================================
option(MYLIB_BUILD_SHARED "构建动态库" OFF)
option(MYLIB_BUILD_TESTS "构建测试" OFF)
option(MYLIB_ENABLE_AVX "启用 AVX2 SIMD 加速（需要 CPU 支持 AVX2+FMA）" ON)
option(MYLIB_BUILD_EXAMPLES "构建示例" OFF)
option(MYLIB_INSTALL "安装目标" ON)
option(MYLIB_ENABLE_GPU "启用GPU支持" ON)
option(MYLIB_ENABLE_PYTHON "启用Python绑定" ON)
option(MYLIB_PARSER_ENABLE_JS "启用HTML解析器JS引擎集成" OFF)
# T6：多配置感知开关（VS 多配置与 Ninja/Unix Makefiles 单配置均生效），
# 启用态全局下发 MYLIB_ASAN_ACTIVE，使测试框架走 ASAN 自拉起管道。
option(MYLIB_ENABLE_ASAN "启用 AddressSanitizer（多配置感知；传导 MYLIB_ASAN_ACTIVE）" OFF)
if(MYLIB_ENABLE_ASAN)
    add_compile_definitions(MYLIB_ASAN_ACTIVE=1 DSWY_ASAN_ACTIVE=1)
endif()

# Vulkan RHI 后端开关（T3）：默认 ON；OFF 时不定义 MYLIB_RHI_HAS_VULKAN、
# 不创建 mylib_rhi_vulkan 目标（= 「不带 vk」配置路径）。
# 即使 ON，仍需 find_package(Vulkan)（vulkan-loader/vulkan-headers）成功才会
# 启用——依赖缺失自动跳过（C8：非平台门禁，纯开关+依赖门禁）。
option(MYLIB_RHI_WITH_VULKAN "构建 Vulkan RHI 后端（需 vulkan-loader/vulkan-headers）" ON)

# 联合调试层唯一入口（T2，方案 docs/compose/plans/2026-12-17-debug联合调试层与diag融合.md §6 T2）：
#   ON  ⇒ 全局下发 -DMYLIB_V3_PROFILE=1，派生链严格同值：
#          MYLIB_V3_PROFILE → MYLIB_DEBUG_PROFILE（include/mylib/debug_profile.h 严格派生）
#          → RHI_DEBUG_ENABLE（include/rhi/debug/rhi_debug_config.h 无条件派生）
#          ⇒ rhi 追踪层与 NN v3 profile 层一处同开，两层不存在取值分叉。
#   OFF ⇒ 不下发任何定义，沿用头文件缺省（_DEBUG ? 1 : 0：Debug 开、Release 关）。
# 纪律（C3，ODR 混态清零）：调试开关禁止目标级 COMPILE_DEFS 私带
# MYLIB_V3_PROFILE / MYLIB_DEBUG_PROFILE，一律经本入口全局传播；
# RHI_DEBUG_ENABLE 的外部 -D 覆盖口已在头内封死（#error 提示走本入口）。
option(MYLIB_DEBUG_LAYER "联合调试层唯一入口：ON 时全局 MYLIB_V3_PROFILE=1（rhi/NN 两层同开）" OFF)
if(MYLIB_DEBUG_LAYER)
    add_compile_definitions(MYLIB_V3_PROFILE=1 DSWY_V3_PROFILE=1)
endif()

# debug::test 框架组件开关（T2：定义点自 src/debug/CMakeLists.txt 上移本处，
# 默认值与消费点不变——src/debug/CMakeLists.txt 仍按它决定是否 add_subdirectory(test)）。
option(DEBUG_BUILD_TESTING "Build the debug::test framework" OFF)

# JS 引擎选择（仅在 MYLIB_PARSER_ENABLE_JS=ON 时生效）
# 默认使用 quickjs-ng，支持 quickjs / quickjs-ng 两种后端
if(MYLIB_PARSER_ENABLE_JS)
    set(MYLIB_JS_ENGINE "quickjs-ng" CACHE STRING "JS引擎后端 (quickjs / quickjs-ng)")
    set_property(CACHE MYLIB_JS_ENGINE PROPERTY STRINGS "quickjs" "quickjs-ng")
endif()

# ==============================================================================
# 调试/性能旁路开关缺省登记（T2：口径唯一登记点）
# ==============================================================================
# 登记不等于全局下发：取值等于头文件缺省时不下发 -D（下发无意义，且会与
# 目标级定义重定义冲突，如 examples/yolov8_demo 的 run_yolov8_e2e 私带
# MYLIB_V3_E2E_PROFILE=1）；显式改为非缺省值时才经 add_compile_definitions
# 全局下发。两个头文件的 #ifndef 缺省必须与本处登记值逐字一致：
#   MYLIB_PERF_FENCE_STATS = 1（定义点 include/rhi/types.h）
#   MYLIB_V3_E2E_PROFILE   = 0（定义点 include/mylib/e2e_profile.h）
# 全部调试/性能旁路开关见统一映射表 docs/开发手册/rhi/debug/README.md。
set(MYLIB_PERF_FENCE_STATS "1" CACHE STRING "rhi fence wait 埋点（1=记账开；0=零开销关闭态）")
set(MYLIB_V3_E2E_PROFILE "0" CACHE STRING "v3 端到端分段计时（0=关；1=开）")
if(NOT MYLIB_PERF_FENCE_STATS STREQUAL "1")
    add_compile_definitions(MYLIB_PERF_FENCE_STATS=${MYLIB_PERF_FENCE_STATS})
endif()
if(NOT MYLIB_V3_E2E_PROFILE STREQUAL "0")
    add_compile_definitions(MYLIB_V3_E2E_PROFILE=${MYLIB_V3_E2E_PROFILE})
endif()

# ==============================================================================
# vcpkg 配置
# 优先级：用户传入 CMAKE_TOOLCHAIN_FILE > MYLIB_VCPKG_ROOT > 跳过vcpkg
# 无vcpkg时直接走 系统路径 → 用户自定义变量
# ==============================================================================

# 判断是否启用 vcpkg
set(_MYLIB_HAS_VCPKG FALSE)

if(DEFINED CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_TOOLCHAIN_FILE STREQUAL "")
    # 用户已指定工具链文件（通过 -DCMAKE_TOOLCHAIN_FILE=... 或环境变量）
    set(_MYLIB_HAS_VCPKG TRUE)
elseif(DEFINED MYLIB_VCPKG_ROOT AND EXISTS "${MYLIB_VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    # 从 MYLIB_VCPKG_ROOT 构建工具链路径
    set(CMAKE_TOOLCHAIN_FILE "${MYLIB_VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE PATH "vcpkg工具链文件")
    set(_MYLIB_HAS_VCPKG TRUE)
else()
    # 无vcpkg配置，跳过vcpkg相关逻辑
    set(_MYLIB_HAS_VCPKG FALSE)
endif()

set(_MYLIB_HAS_VCPKG "${_MYLIB_HAS_VCPKG}" CACHE INTERNAL "")

# vcpkg 清单模式控制（仅在有vcpkg时生效）
# AUTO（默认）- 全局模式优先，缺失依赖时自动回退到清单模式
# ON          - 强制清单模式（vcpkg.json 必须存在）
# OFF         - 强制全局模式（不使用清单）
set(MYLIB_VCPKG_MANIFEST_MODE "AUTO" CACHE STRING "vcpkg清单模式 (ON/OFF/AUTO)")

# 两阶段配置：哨兵文件用于自动回退检测
set(_vcpkg_sentinel "${CMAKE_BINARY_DIR}/CMakeFiles/.mylib_vcpkg_manifest_needed")

if(_MYLIB_HAS_VCPKG)
    if(MYLIB_VCPKG_MANIFEST_MODE STREQUAL "AUTO")
        if(EXISTS "${_vcpkg_sentinel}")
            # 第2阶段：上一次配置发现全局模式缺失依赖，切换到清单模式
            set(VCPKG_MANIFEST_MODE ON CACHE BOOL "" FORCE)
            set(MYLIB_VCPKG_EFFECTIVE_MODE "清单模式（自动回退）")
            file(REMOVE "${_vcpkg_sentinel}")
        else()
            # 第1阶段：先尝试全局模式
            set(VCPKG_MANIFEST_MODE OFF CACHE BOOL "" FORCE)
            set(MYLIB_VCPKG_EFFECTIVE_MODE "全局模式")
        endif()
    elseif(MYLIB_VCPKG_MANIFEST_MODE STREQUAL "ON")
        if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json")
            message(FATAL_ERROR "[Mylib] 强制清单模式但 vcpkg.json 不存在于 ${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
        set(VCPKG_MANIFEST_MODE ON CACHE BOOL "" FORCE)
        set(MYLIB_VCPKG_EFFECTIVE_MODE "清单模式（手动启用）")
    else() # OFF
        set(VCPKG_MANIFEST_MODE OFF CACHE BOOL "" FORCE)
        set(MYLIB_VCPKG_EFFECTIVE_MODE "全局模式（手动禁用清单）")
    endif()
else()
    # 无vcpkg，跳过所有vcpkg相关逻辑
    set(MYLIB_VCPKG_EFFECTIVE_MODE "未启用（无vcpkg配置）")
endif()

set(MYLIB_VCPKG_EFFECTIVE_MODE "${MYLIB_VCPKG_EFFECTIVE_MODE}" CACHE INTERNAL "")

# ==============================================================================
# 编译器特定配置
# ==============================================================================
if(MSVC)
    # MSVC 编译选项
    set(MYLIB_MSVC_COMPILE_OPTIONS
        /utf-8           # UTF-8源码和执行字符集
        /W3              # 提升警告等级，启用/W3严格检查
        $<$<CONFIG:Release>:/O2>  # Release优化
    )
    set(MYLIB_MSVC_DEFINITIONS
        _CRT_SECURE_NO_WARNINGS
        _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS
    )
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # GCC 编译选项
    set(MYLIB_GCC_COMPILE_OPTIONS
        -Wall
        -Wextra
        -Wpedantic
        $<$<CONFIG:Release>:-O3>
    )
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # Clang 编译选项
    set(MYLIB_CLANG_COMPILE_OPTIONS
        -Wall
        -Wextra
        -Wpedantic
        $<$<CONFIG:Release>:-O3>
    )
endif()

# ==============================================================================
# 平台特定配置
# ==============================================================================
if(WIN32)
    set(MYLIB_PLATFORM "windows")
    set(MYLIB_SYSTEM_LIBS
        ws2_32   # Winsock
        shell32  # Shell API
    )
elseif(UNIX AND NOT APPLE)
    set(MYLIB_PLATFORM "linux")
    set(MYLIB_SYSTEM_LIBS
        pthread
        dl
    )
elseif(APPLE)
    set(MYLIB_PLATFORM "macos")
    set(MYLIB_SYSTEM_LIBS
        ""
    )
endif()

# ==============================================================================
# 安装路径配置
# ==============================================================================
include(GNUInstallDirs)
set(MYLIB_INSTALL_INCLUDE_DIR "${CMAKE_INSTALL_INCLUDEDIR}")
set(MYLIB_INSTALL_LIB_DIR "${CMAKE_INSTALL_LIBDIR}")
set(MYLIB_INSTALL_BIN_DIR "${CMAKE_INSTALL_BINDIR}")
set(MYLIB_INSTALL_CMAKE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/${MYLIB_PROJECT_NAME}")

# ==============================================================================
# 输出目录统一登记点（T5，C6）
# ==============================================================================
# 所有构建产物落位的规则只在本节与 cmake/ModuleHelpers.cmake 的
# mylib_set_output_directory 登记；新目标优先调用该函数，不再逐目标手写
# RUNTIME_OUTPUT_DIRECTORY 三连（GENERAL + _DEBUG + _RELEASE）。
# 构建根由 CMAKE_BINARY_DIR 适配：Windows 为 build/，Linux 为 build-linux/。
#   KIND=executable  <构建根>/bin/<cfg>/<交付物名称>       STANDARDS §5
#   KIND=test        <构建根>/tests/<cfg>/<模块>           STANDARDS §4.5
#   KIND=library     <构建根>/src/<模块>/<cfg>             （模块库，MODULE 必填，与既有默认落位一致）
# 顶层伞状主库 dswy 仍按历史默认落 <构建根>/<cfg>（本轮不移动，遗留待用户裁定）；
# 新增顶层库目标先按模块登记，不新增平铺构建根的落位。
# <cfg> 由生成器表达式 $<CONFIG> 求值：多配置生成器（VS）按配置分目录，
# 单配置生成器（Ninja/Unix Makefiles）取 CMAKE_BUILD_TYPE，两条路径同一写法。
# 既有逐目标输出设置保持原样不重排：examples 已是 bin/<cfg>/<名称>、tests 已是
# tests/<cfg>/<模块>，与新规则一致；重排会放大变更面并覆盖用户并行编辑。
set(MYLIB_OUTPUT_BIN_ROOT "${CMAKE_BINARY_DIR}/bin")
set(MYLIB_OUTPUT_TEST_ROOT "${CMAKE_BINARY_DIR}/tests")
set(MYLIB_OUTPUT_SRC_ROOT "${CMAKE_BINARY_DIR}/src")

# ==============================================================================
# 模块分类（按依赖层级）
# ==============================================================================
# 第一层：基础模块（无外部依赖）
set(MYLIB_MODULES_BASE
    debug
    message
    id
    config
    file
    argparse
    parser
)

# 第二层：系统模块（依赖基础模块）
set(MYLIB_MODULES_SYSTEM
    network
    communication
    runtime
)

# 第三层：业务模块
set(MYLIB_MODULES_BUSINESS
    office
)

# 第四层：大型模块（复杂依赖）
set(MYLIB_MODULES_ADVANCED
    AI
    ai_network
    ai_network_gpu
    CV
    rhi
    rhi_dx12
    rhi_opengl
    rhi_vulkan
    engine
    UI
    UI/core
    UI/sdl2
    UI/rhi
)

# 第五层：模块加载器
set(MYLIB_MODULES_LOADER
    module_loader
)

# 所有模块列表
set(MYLIB_ALL_MODULES
    ${MYLIB_MODULES_BASE}
    ${MYLIB_MODULES_SYSTEM}
    ${MYLIB_MODULES_BUSINESS}
    ${MYLIB_MODULES_ADVANCED}
    ${MYLIB_MODULES_LOADER}
)

# ==============================================================================
# 导出变量到父作用域
# ==============================================================================
# 这些变量需要在子目录中访问，使用CACHE确保全局可见
set(MYLIB_PROJECT_NAME "${MYLIB_PROJECT_NAME}" CACHE INTERNAL "")
set(MYLIB_VERSION "${MYLIB_VERSION}" CACHE INTERNAL "")
set(MYLIB_CXX_STANDARD "${MYLIB_CXX_STANDARD}" CACHE INTERNAL "")

# ==============================================================================
# DSWY_* 兼容别名（末尾追加区；只增不改，不改写任何 MYLIB_* 定义）
# 完整三段统合层见 cmake/DSWYDebugConfig.cmake；本处仅提供根作用域派生别名，
# 供五个模块在任何 include 顺序下读取 DSWY_* 同名同值变量。
# ==============================================================================
set(DSWY_PROJECT_NAME "${MYLIB_PROJECT_NAME}")
set(DSWY_VERSION "${MYLIB_VERSION}")
set(DSWY_VERSION_MAJOR "${MYLIB_VERSION_MAJOR}")
set(DSWY_VERSION_MINOR "${MYLIB_VERSION_MINOR}")
set(DSWY_VERSION_PATCH "${MYLIB_VERSION_PATCH}")
set(DSWY_CXX_STANDARD "${MYLIB_CXX_STANDARD}")
set(DSWY_BUILD_SHARED "${MYLIB_BUILD_SHARED}")
set(DSWY_BUILD_TESTS "${MYLIB_BUILD_TESTS}")
set(DSWY_BUILD_EXAMPLES "${MYLIB_BUILD_EXAMPLES}")
set(DSWY_INSTALL "${MYLIB_INSTALL}")
set(DSWY_ENABLE_ASAN "${MYLIB_ENABLE_ASAN}")
set(DSWY_ASAN_ACTIVE 0)
if(MYLIB_ENABLE_ASAN OR DEFINED MYLIB_ASAN_ACTIVE)
    set(DSWY_ASAN_ACTIVE 1)
endif()
set(DSWY_DEBUG_LAYER "${MYLIB_DEBUG_LAYER}")
set(DSWY_V3_PROFILE 0)
if(MYLIB_DEBUG_LAYER)
    set(DSWY_V3_PROFILE 1)
endif()
set(DSWY_DEBUG_PROFILE "${DSWY_V3_PROFILE}")
set(DSWY_BUILD_TESTING "${DEBUG_BUILD_TESTING}")
set(DSWY_PERF_FENCE_STATS "${MYLIB_PERF_FENCE_STATS}")
set(DSWY_V3_E2E_PROFILE "${MYLIB_V3_E2E_PROFILE}")


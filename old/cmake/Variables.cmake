# ==============================================================================
# Mylib 变量集中管理模块
# 统一管理所有项目配置变量，建立清晰的命名规范和层级结构
# ==============================================================================

# ==============================================================================
# 项目元数据
# ==============================================================================
set(MYLIB_PROJECT_NAME "mylib")
set(MYLIB_VERSION_MAJOR 1)
set(MYLIB_VERSION_MINOR 0)
set(MYLIB_VERSION_PATCH 0)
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
option(MYLIB_BUILD_EXAMPLES "构建示例" OFF)
option(MYLIB_INSTALL "安装目标" ON)
option(MYLIB_ENABLE_GPU "启用GPU支持" ON)
option(MYLIB_ENABLE_PYTHON "启用Python绑定" ON)

# ==============================================================================
# vcpkg 配置
# ==============================================================================
# vcpkg 根目录（可通过命令行覆盖）
if(NOT DEFINED MYLIB_VCPKG_ROOT)
    set(MYLIB_VCPKG_ROOT "E:/Environment/c++/vcpkg" CACHE PATH "vcpkg根目录")
endif()

# vcpkg 工具链文件
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE AND EXISTS "${MYLIB_VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    set(CMAKE_TOOLCHAIN_FILE "${MYLIB_VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" CACHE PATH "vcpkg工具链文件")
endif()

# vcpkg 清单模式（默认关闭，使用全局模式）
option(MYLIB_VCPKG_MANIFEST_MODE "使用vcpkg清单模式" OFF)

# ==============================================================================
# 编译器特定配置
# ==============================================================================
if(MSVC)
    # MSVC 编译选项
    set(MYLIB_MSVC_COMPILE_OPTIONS
        /utf-8           # UTF-8源码和执行字符集
        /W4              # 警告等级4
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
# 模块分类（按依赖层级）
# ==============================================================================
# 第一层：基础模块（无外部依赖）
set(MYLIB_MODULES_BASE
    message
    id
    config
    file
    argparse
)

# 第二层：系统模块（依赖基础模块）
set(MYLIB_MODULES_SYSTEM
    thread
    network
    communication
)

# 第三层：业务模块
set(MYLIB_MODULES_BUSINESS
    adb
    office
)

# 第四层：大型模块（复杂依赖）
set(MYLIB_MODULES_ADVANCED
    AI
    ai_network
    ai_network_gpu
    CV_frame
    cv_frame_gpu
    rhi
    rhi_dx12
    rhi_opengl
    UI
    ui_sdl2
    ui_rhi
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

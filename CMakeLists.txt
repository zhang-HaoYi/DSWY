# ==============================================================================
# Mylib 主构建配置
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
# 输出项目配置信息
# ==============================================================================
mylib_log_header("项目初始化")
mylib_log_config("项目名称" "${MYLIB_PROJECT_NAME}")
mylib_log_config("版本" "${MYLIB_VERSION}")
mylib_log_config("C++标准" "C++${MYLIB_CXX_STANDARD}")
mylib_log_config("构建类型" "${CMAKE_BUILD_TYPE}")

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
    add_compile_definitions(MYLIB_EXPORTS)
else()
    add_compile_definitions(MYLIB_STATIC)
endif()

# MSVC 编译选项
if(MSVC)
    add_compile_options("/utf-8")
    # /MP: 默认启用多进程（多线程）编译，加速构建
    add_compile_options("/MP")
    # /FS: 强制同步 PDB 写入，解决 /MP + /Zi 的竞争问题
    add_compile_options("/FS")

    # AddressSanitizer (ASan) 配置：检测内存越界、堆损坏等问题
    if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND MYLIB_ENABLE_ASAN)
        # 开启 AddressSanitizer
        add_compile_options("/fsanitize=address")

        # 必须关闭 /RTC (栈帧检查) 和 /INCREMENTAL (增量链接)，否则与 ASan 冲突
        string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        string(REPLACE "/RTC" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /INCREMENTAL:NO")

        message(STATUS "✅ AddressSanitizer (ASan) 已开启！")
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
# RHI 后端存在性宏（全局，必须在 add_subdirectory(src) 前定义）
# ==============================================================================
# 语义：本次构建中哪些 RHI 后端"被编译进了工程"（≠ 是否链接到某个目标）。
# 用途：rhi/force_register_all.h 与 rhi/backend_registry.h 的防御性注册按此
#       决定引用哪些后端的 register_backend() 符号。
# 拓扑理由：宏对全部 TU 一致 ⇒ 同一 inline 函数定义处处相同（无 ODR 分裂）；
#       符号「声明在头、实现随库、最终 exe 解析」，单后端目标只需链接它
#       实际触达的后端（未构建的后端宏不存在 ⇒ 不产生符号引用）。
# 一致性：条件与 src/rhi_opengl / src/rhi_dx12 的目标存在条件严格一致
#       （OpenGL+GLEW 找到才建 GL 后端；WIN32 才建 DX12 后端）。
find_package(OpenGL QUIET)
find_package(GLEW QUIET)
if(OpenGL_FOUND AND GLEW_FOUND)
    add_compile_definitions(MYLIB_RHI_HAS_OPENGL=1)
endif()
if(WIN32)
    add_compile_definitions(MYLIB_RHI_HAS_DX12=1)
endif()

# ==============================================================================
# 添加源码目录
# ==============================================================================
add_subdirectory(src)

# ==============================================================================
# 伞状目标：统一链接所有已构建的 mylib_ 模块
# ==============================================================================
set(_MYLIB_UMBRELLA_SUBTARGETS
    mylib_debug     mylib_message   mylib_id        mylib_config    mylib_file      mylib_argparse
    mylib_parser
    mylib_parser    mylib_thread    mylib_network   mylib_communication
    mylib_communication_adb   mylib_office
    mylib_ai_client     mylib_ai_neural_network
    mylib_ai_network    mylib_ai_network_gpu
    mylib_ai_tool       mylib_ai_agent
    mylib_CV        mylib_rhi       mylib_rhi_dx12      mylib_rhi_opengl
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
add_library(mylib INTERFACE)
target_link_libraries(mylib INTERFACE ${_MYLIB_UMBRELLA_LIBS})
mylib_log_config("伞状目标 mylib" "已创建，包含 ${_MYLIB_UMBRELLA_LIBS} 个模块")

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

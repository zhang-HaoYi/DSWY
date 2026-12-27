# ==============================================================================
# DSWY 平台配置模块
# 处理不同平台的特定配置和系统依赖
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 函数主名 dswy_*；mylib_* 旧函数名在别名区保留转发。
# ==============================================================================

# ==============================================================================
# 平台检测（声明区）
# ==============================================================================
if(WIN32)
    set(DSWY_PLATFORM_NAME "Windows")
    set(DSWY_PLATFORM_WINDOWS TRUE)
    set(DSWY_PLATFORM_UNIX FALSE)
    set(DSWY_PLATFORM_MACOS FALSE)
    set(DSWY_PLATFORM_LINUX FALSE)
elseif(APPLE)
    set(DSWY_PLATFORM_NAME "macOS")
    set(DSWY_PLATFORM_WINDOWS FALSE)
    set(DSWY_PLATFORM_UNIX TRUE)
    set(DSWY_PLATFORM_MACOS TRUE)
    set(DSWY_PLATFORM_LINUX FALSE)
elseif(UNIX)
    set(DSWY_PLATFORM_NAME "Linux")
    set(DSWY_PLATFORM_WINDOWS FALSE)
    set(DSWY_PLATFORM_UNIX TRUE)
    set(DSWY_PLATFORM_MACOS FALSE)
    set(DSWY_PLATFORM_LINUX TRUE)
else()
    message(FATAL_ERROR "不支持的平台: ${CMAKE_SYSTEM_NAME}")
endif()

# ==============================================================================
# 变量别名向后兼容区（MYLIB_PLATFORM_* 旧名映射到 DSWY_PLATFORM_*）
# ==============================================================================
set(MYLIB_PLATFORM_NAME "${DSWY_PLATFORM_NAME}")
set(MYLIB_PLATFORM_WINDOWS "${DSWY_PLATFORM_WINDOWS}")
set(MYLIB_PLATFORM_UNIX "${DSWY_PLATFORM_UNIX}")
set(MYLIB_PLATFORM_MACOS "${DSWY_PLATFORM_MACOS}")
set(MYLIB_PLATFORM_LINUX "${DSWY_PLATFORM_LINUX}")

# ==============================================================================
# 平台特定编译定义
# ==============================================================================

# dswy_set_platform_definitions: 设置平台定义到目标
function(dswy_set_platform_definitions target)
    # 检查是否为INTERFACE库
    get_target_property(target_type ${target} TYPE)

    # T16：可执行目标挂 DX12 运行时部署（幂等，目标属性去重）
    if(target_type STREQUAL "EXECUTABLE")
        dswy_deploy_dx12_runtime(${target})
    endif()

    if(DSWY_PLATFORM_WINDOWS)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE
                DSWY_PLATFORM_WINDOWS
                MYLIB_PLATFORM_WINDOWS
                WIN32_LEAN_AND_MEAN
                NOMINMAX
                _CRT_SECURE_NO_WARNINGS
            )
        else()
            target_compile_definitions(${target} PRIVATE
                DSWY_PLATFORM_WINDOWS
                MYLIB_PLATFORM_WINDOWS
                WIN32_LEAN_AND_MEAN
                NOMINMAX
                _CRT_SECURE_NO_WARNINGS
            )
        endif()
    elseif(DSWY_PLATFORM_LINUX)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE DSWY_PLATFORM_LINUX MYLIB_PLATFORM_LINUX)
        else()
            target_compile_definitions(${target} PRIVATE DSWY_PLATFORM_LINUX MYLIB_PLATFORM_LINUX)
        endif()
    elseif(DSWY_PLATFORM_MACOS)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE DSWY_PLATFORM_MACOS MYLIB_PLATFORM_MACOS)
        else()
            target_compile_definitions(${target} PRIVATE DSWY_PLATFORM_MACOS MYLIB_PLATFORM_MACOS)
        endif()
    endif()

    # 通用Unix定义
    if(DSWY_PLATFORM_UNIX)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE DSWY_PLATFORM_UNIX MYLIB_PLATFORM_UNIX)
        else()
            target_compile_definitions(${target} PRIVATE DSWY_PLATFORM_UNIX MYLIB_PLATFORM_UNIX)
        endif()
    endif()
endfunction()

# ==============================================================================
# 平台特定系统库
# ==============================================================================

# dswy_link_platform_libs: 链接平台系统库
function(dswy_link_platform_libs target)
    if(DSWY_PLATFORM_WINDOWS)
        target_link_libraries(${target} PRIVATE
            ws2_32    # Winsock2
            shell32   # Shell API
            advapi32  # Advanced Windows API
        )
    elseif(DSWY_PLATFORM_LINUX)
        # 静态库消费者需要继承系统库，确保最终链接成功
        target_link_libraries(${target} PUBLIC
            pthread   # POSIX线程
            dl        # 动态链接
            rt        # 实时扩展
        )
    elseif(DSWY_PLATFORM_MACOS)
        # macOS通常不需要额外的系统库链接
    endif()
endfunction()

# ==============================================================================
# 平台特定编译选项
# ==============================================================================

# dswy_set_platform_compile_options: 设置平台编译选项
function(dswy_set_platform_compile_options target)
    # 检查是否为INTERFACE库
    get_target_property(target_type ${target} TYPE)

    # T16：可执行目标挂 DX12 运行时部署（幂等，目标属性去重）
    if(target_type STREQUAL "EXECUTABLE")
        dswy_deploy_dx12_runtime(${target})
    endif()

    if(target_type STREQUAL "INTERFACE_LIBRARY")
        # INTERFACE库不设置编译选项
        return()
    endif()

    if(MSVC)
        # MSVC编译选项
        target_compile_options(${target} PRIVATE
            /utf-8              # UTF-8编码
            /W3                 # 提升警告等级，启用/W3严格检查
            /MP                 # 多进程编译
            /FS                 # 强制同步PDB写入（配合/MP防止C1041）
            $<$<CONFIG:Debug>:/Od /Zi>           # Debug模式
            $<$<CONFIG:Release>:/O2 /GL>         # Release优化
            $<$<CONFIG:Release>:/Gy>             # 函数级链接
        )

        # 链接选项
        target_link_options(${target} PRIVATE
            $<$<CONFIG:Release>:/LTCG>           # 链接时代码生成
        )

    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # GCC编译选项
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
            $<$<CONFIG:Debug>:-g -O0>
            $<$<CONFIG:Release>:-O3 -DNDEBUG>
        )

        if(DSWY_PLATFORM_LINUX)
            target_compile_options(${target} PRIVATE
                -fPIC
            )
        endif()

    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # Clang编译选项
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
            $<$<CONFIG:Debug>:-g -O0>
            $<$<CONFIG:Release>:-O3 -DNDEBUG>
        )

        if(DSWY_PLATFORM_LINUX)
            target_compile_options(${target} PRIVATE
                -fPIC
            )
        endif()
    endif()
endfunction()

# ==============================================================================
# T16：DirectX12 工具链运行时分发（Agility SDK 1.621 + DXC 1.10）
# ==============================================================================

# dswy_deploy_dx12_runtime(target)：把运行时分发文件复制到可执行文件旁。
# 调用方为根 CMakeLists.txt 包装的 target_link_libraries（仅 WIN32 可执行目标，
# 链接调用点幂等追加 POST_BUILD）；不覆盖内建 add_executable（vcpkg toolchain
# 已覆盖该命令，二次覆盖会触发覆盖链递归）。平台辅助函数同时兜底调用。
# 复制布局：
#   <exe_dir>/D3D12/D3D12Core.dll、d3d12SDKLayers.dll  <- D3D12SDKPath 指向
#   <exe_dir>/dxcompiler.dll、dxil.dll                 <- rhi::dxc::load() 首查
#   <exe_dir>/DXC/include/dx/linalg.h                  <- 静态编译包含路径
function(dswy_deploy_dx12_runtime target)
    if(NOT WIN32)
        return()
    endif()
    if(DEFINED DSWY_AGILITY_SDK_DIR)
        set(_ag_dir "${DSWY_AGILITY_SDK_DIR}")
    else()
        set(_ag_dir "${MYLIB_AGILITY_SDK_DIR}")
    endif()
    if(DEFINED DSWY_DXC_DIR)
        set(_dxc_dir "${DSWY_DXC_DIR}")
    else()
        set(_dxc_dir "${MYLIB_DXC_DIR}")
    endif()
    if("${target}" STREQUAL "" OR NOT TARGET ${target})
        return()
    endif()
    get_target_property(_deploy_imported ${target} IMPORTED)
    if(_deploy_imported)
        return()
    endif()
    get_target_property(_deploy_aliased ${target} ALIASED_TARGET)
    if(_deploy_aliased)
        return()
    endif()
    get_target_property(_deploy_type ${target} TYPE)
    if(NOT _deploy_type STREQUAL "EXECUTABLE")
        return()
    endif()
    # 幂等标记：DSWY_DX12_RUNTIME_DEPLOYED 为规范属性名，MYLIB_ 旧属性名兼容判重
    get_target_property(_deploy_done ${target} DSWY_DX12_RUNTIME_DEPLOYED)
    get_target_property(_deploy_done_legacy ${target} MYLIB_DX12_RUNTIME_DEPLOYED)
    if(_deploy_done OR _deploy_done_legacy)
        return()
    endif()
    set_target_properties(${target} PROPERTIES
        DSWY_DX12_RUNTIME_DEPLOYED TRUE
        MYLIB_DX12_RUNTIME_DEPLOYED TRUE
    )
    if(NOT EXISTS "${_ag_dir}/bin/x64/D3D12Core.dll" OR
       NOT EXISTS "${_dxc_dir}/bin/x64/dxcompiler.dll")
        return()
    endif()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/D3D12"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_ag_dir}/bin/x64/D3D12Core.dll"
            "$<TARGET_FILE_DIR:${target}>/D3D12/D3D12Core.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_ag_dir}/bin/x64/d3d12SDKLayers.dll"
            "$<TARGET_FILE_DIR:${target}>/D3D12/d3d12SDKLayers.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_dxc_dir}/bin/x64/dxcompiler.dll"
            "$<TARGET_FILE_DIR:${target}>/dxcompiler.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_dxc_dir}/bin/x64/dxil.dll"
            "$<TARGET_FILE_DIR:${target}>/dxil.dll"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/DXC/include/dx"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${_dxc_dir}/include/dx/linalg.h"
            "$<TARGET_FILE_DIR:${target}>/DXC/include/dx/linalg.h"
        COMMENT "部署 DX12 运行时（Agility 1.621 + DXC 1.10）到 ${target}"
        VERBATIM)
endfunction()

# ==============================================================================
# DirectX 平台检测（Windows专用）
# ==============================================================================

# dswy_check_directx: 检查DirectX可用性
function(dswy_check_directx result_var)
    if(DSWY_PLATFORM_WINDOWS)
        # Windows上DirectX始终可用（SDK内置）
        set(${result_var} TRUE PARENT_SCOPE)
    else()
        set(${result_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

# dswy_link_directx: 链接DirectX库
function(dswy_link_directx target)
    if(DSWY_PLATFORM_WINDOWS)
        target_link_libraries(${target} PRIVATE
            d3d12     # DirectX 12
            dxgi      # DXGI
            dxguid    # DirectX GUIDs
            d3dcompiler  # D3D编译器
        )
        # 【P6-B R1】DXC（原生 fp16 SM6.2 cs_6_2 编译，include/rhi/fp16_env.h 动态加载
        # dxcompiler.dll；此处链接 import lib 仅为可选静态解析 DxcCreateInstance 的
        # 工具链可达性声明——运行时不依赖：fp16_env.h 经 LoadLibrary 搜索
        # exe 目录 → System32 → Windows Kits bin，缺席即 unavailable 不破构建）。
        # T16：优先使用仓库内 DXC 1.10.2611.19（third_party/dxc-1.10.2611.19），
        # 缺省路径回退 Windows SDK（旧 DXC 8.x）以保持旧构型可配置。
        if(DEFINED DSWY_DXC_DIR)
            set(_DSWY_VENDOR_DXC_LIB "${DSWY_DXC_DIR}/lib/x64/dxcompiler.lib")
        else()
            set(_DSWY_VENDOR_DXC_LIB "${MYLIB_DXC_DIR}/lib/x64/dxcompiler.lib")
        endif()
        if(EXISTS "${_DSWY_VENDOR_DXC_LIB}")
            set(DSWY_DXCOMPILER_LIB "${_DSWY_VENDOR_DXC_LIB}")
        else()
            find_library(DSWY_DXCOMPILER_LIB NAMES dxcompiler)
        endif()
        unset(_DSWY_VENDOR_DXC_LIB)
        if(NOT DSWY_DXCOMPILER_LIB)
            # SDK lib 目录不在工具链搜索路径时：GLOB Windows Kits lib/*/um/x64 选最新
            file(GLOB _DSWY_DXC_LIB_CANDIDATES
                "C:/Program Files (x86)/Windows Kits/10/Lib/*/um/x64/dxcompiler.lib"
                "C:/Program Files/Windows Kits/10/Lib/*/um/x64/dxcompiler.lib")
            if(_DSWY_DXC_LIB_CANDIDATES)
                list(SORT _DSWY_DXC_LIB_CANDIDATES)
                list(REVERSE _DSWY_DXC_LIB_CANDIDATES)  # 目录名 10.0.x.x 字典序≈版本序，倒序取最新
                list(GET _DSWY_DXC_LIB_CANDIDATES 0 DSWY_DXCOMPILER_LIB)
            endif()
            unset(_DSWY_DXC_LIB_CANDIDATES)
        endif()
        if(DSWY_DXCOMPILER_LIB)
            target_link_libraries(${target} PRIVATE ${DSWY_DXCOMPILER_LIB})
            # POST_BUILD：把 dxcompiler.dll（+校验依赖 dxil.dll）复制到目标输出目录，
            # 保证运行时 LoadLibrary 首查 exe 目录即可命中（找不到时 fp16_env.h
            # 仍会兜底搜 System32 / Windows Kits bin——运行时可加载性双保险）
            get_filename_component(_DSWY_DXC_LIB_DIR "${DSWY_DXCOMPILER_LIB}" DIRECTORY)
            # import lib 在 Lib/<ver>/um/x64，DLL 在 bin/<ver>/x64——由 lib 路径反推 bin
            string(REPLACE "/Lib/" "/bin/" _DSWY_DXC_BIN_DIR "${_DSWY_DXC_LIB_DIR}")
            if(EXISTS "${_DSWY_DXC_BIN_DIR}/dxcompiler.dll")
                add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_DSWY_DXC_BIN_DIR}/dxcompiler.dll"
                        "$<TARGET_FILE_DIR:${target}>/dxcompiler.dll"
                    COMMENT "复制 dxcompiler.dll 到 $<TARGET_FILE_DIR:${target}>")
                if(EXISTS "${_DSWY_DXC_BIN_DIR}/dxil.dll")
                    add_custom_command(TARGET ${target} POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                            "${_DSWY_DXC_BIN_DIR}/dxil.dll"
                            "$<TARGET_FILE_DIR:${target}>/dxil.dll"
                        COMMENT "复制 dxil.dll 到 $<TARGET_FILE_DIR:${target}>")
                endif()
            endif()
            unset(_DSWY_DXC_LIB_DIR)
            unset(_DSWY_DXC_BIN_DIR)
        else()
            message(STATUS "dswy_link_directx(${target}): 未找到 dxcompiler.lib——DXC 原生 fp16 走运行时动态加载（缺席则 unavailable）")
        endif()
    endif()
endfunction()

# ==============================================================================
# 平台特性检测（需要在project()之后调用）
# ==============================================================================

# dswy_check_platform_features: 检测平台特性
function(dswy_check_platform_features)
    # 检测线程支持
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("
#include <thread>
int main() {
    std::thread t([]{});
    t.join();
    return 0;
}
" DSWY_HAS_NATIVE_THREADS)

    # 检测文件系统支持
    check_cxx_source_compiles("
#include <filesystem>
int main() {
    std::filesystem::path p = \"/tmp\";
    return 0;
}
" DSWY_HAS_FILESYSTEM)

    # 变量别名向后兼容区（供旧脚本读取）
    set(MYLIB_HAS_NATIVE_THREADS "${DSWY_HAS_NATIVE_THREADS}" CACHE INTERNAL "")
    set(MYLIB_HAS_FILESYSTEM "${DSWY_HAS_FILESYSTEM}" CACHE INTERNAL "")
endfunction()

# ==============================================================================
# 平台信息输出
# ==============================================================================

# dswy_log_platform_info: 输出平台信息
function(dswy_log_platform_info)
    dswy_log_config("平台名称" "${DSWY_PLATFORM_NAME}")
    dswy_log_config("系统名称" "${CMAKE_SYSTEM_NAME}")
    dswy_log_config("系统版本" "${CMAKE_SYSTEM_VERSION}")
    dswy_log_config("处理器架构" "${CMAKE_SYSTEM_PROCESSOR}")

    if(DSWY_HAS_NATIVE_THREADS)
        dswy_log_config("原生线程" "支持")
    else()
        dswy_log_config("原生线程" "不支持")
    endif()

    if(DSWY_HAS_FILESYSTEM)
        dswy_log_config("文件系统" "支持")
    else()
        dswy_log_config("文件系统" "不支持")
    endif()
endfunction()

# ==============================================================================
# 变量别名向后兼容区（mylib_* 旧函数名转发到 dswy_* 规范名）
# ==============================================================================
function(mylib_set_platform_definitions)
    dswy_set_platform_definitions(${ARGV})
endfunction()

function(mylib_link_platform_libs)
    dswy_link_platform_libs(${ARGV})
endfunction()

function(mylib_set_platform_compile_options)
    dswy_set_platform_compile_options(${ARGV})
endfunction()

function(mylib_deploy_dx12_runtime)
    dswy_deploy_dx12_runtime(${ARGV})
endfunction()

function(mylib_check_directx)
    dswy_check_directx(${ARGV})
endfunction()

function(mylib_link_directx)
    dswy_link_directx(${ARGV})
endfunction()

function(mylib_check_platform_features)
    dswy_check_platform_features(${ARGV})
endfunction()

function(mylib_log_platform_info)
    dswy_log_platform_info(${ARGV})
endfunction()

# ==============================================================================
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 函数名）
# ==============================================================================

# ==============================================================================
# Mylib 平台配置模块
# 处理不同平台的特定配置和系统依赖
# ==============================================================================

# ==============================================================================
# 平台检测
# ==============================================================================
if(WIN32)
    set(MYLIB_PLATFORM_NAME "Windows")
    set(MYLIB_PLATFORM_WINDOWS TRUE)
    set(MYLIB_PLATFORM_UNIX FALSE)
    set(MYLIB_PLATFORM_MACOS FALSE)
    set(MYLIB_PLATFORM_LINUX FALSE)
elseif(APPLE)
    set(MYLIB_PLATFORM_NAME "macOS")
    set(MYLIB_PLATFORM_WINDOWS FALSE)
    set(MYLIB_PLATFORM_UNIX TRUE)
    set(MYLIB_PLATFORM_MACOS TRUE)
    set(MYLIB_PLATFORM_LINUX FALSE)
elseif(UNIX)
    set(MYLIB_PLATFORM_NAME "Linux")
    set(MYLIB_PLATFORM_WINDOWS FALSE)
    set(MYLIB_PLATFORM_UNIX TRUE)
    set(MYLIB_PLATFORM_MACOS FALSE)
    set(MYLIB_PLATFORM_LINUX TRUE)
else()
    message(FATAL_ERROR "不支持的平台: ${CMAKE_SYSTEM_NAME}")
endif()

# ==============================================================================
# 平台特定编译定义
# ==============================================================================

# mylib_set_platform_definitions: 设置平台定义到目标
function(mylib_set_platform_definitions target)
    # 检查是否为INTERFACE库
    get_target_property(target_type ${target} TYPE)

    if(MYLIB_PLATFORM_WINDOWS)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE
                MYLIB_PLATFORM_WINDOWS
                WIN32_LEAN_AND_MEAN
                NOMINMAX
                _CRT_SECURE_NO_WARNINGS
            )
        else()
            target_compile_definitions(${target} PRIVATE
                MYLIB_PLATFORM_WINDOWS
                WIN32_LEAN_AND_MEAN
                NOMINMAX
                _CRT_SECURE_NO_WARNINGS
            )
        endif()
    elseif(MYLIB_PLATFORM_LINUX)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE MYLIB_PLATFORM_LINUX)
        else()
            target_compile_definitions(${target} PRIVATE MYLIB_PLATFORM_LINUX)
        endif()
    elseif(MYLIB_PLATFORM_MACOS)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE MYLIB_PLATFORM_MACOS)
        else()
            target_compile_definitions(${target} PRIVATE MYLIB_PLATFORM_MACOS)
        endif()
    endif()

    # 通用Unix定义
    if(MYLIB_PLATFORM_UNIX)
        if(target_type STREQUAL "INTERFACE_LIBRARY")
            target_compile_definitions(${target} INTERFACE MYLIB_PLATFORM_UNIX)
        else()
            target_compile_definitions(${target} PRIVATE MYLIB_PLATFORM_UNIX)
        endif()
    endif()
endfunction()

# ==============================================================================
# 平台特定系统库
# ==============================================================================

# mylib_link_platform_libs: 链接平台系统库
function(mylib_link_platform_libs target)
    if(MYLIB_PLATFORM_WINDOWS)
        target_link_libraries(${target} PRIVATE
            ws2_32    # Winsock2
            shell32   # Shell API
            advapi32  # Advanced Windows API
        )
    elseif(MYLIB_PLATFORM_LINUX)
        # 静态库消费者需要继承系统库，确保最终链接成功
        target_link_libraries(${target} PUBLIC
            pthread   # POSIX线程
            dl        # 动态链接
            rt        # 实时扩展
        )
    elseif(MYLIB_PLATFORM_MACOS)
        # macOS通常不需要额外的系统库链接
    endif()
endfunction()

# ==============================================================================
# 平台特定编译选项
# ==============================================================================

# mylib_set_platform_compile_options: 设置平台编译选项
function(mylib_set_platform_compile_options target)
    # 检查是否为INTERFACE库
    get_target_property(target_type ${target} TYPE)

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

        if(MYLIB_PLATFORM_LINUX)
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

        if(MYLIB_PLATFORM_LINUX)
            target_compile_options(${target} PRIVATE
                -fPIC
            )
        endif()
    endif()
endfunction()

# ==============================================================================
# DirectX 平台检测（Windows专用）
# ==============================================================================

# mylib_check_directx: 检查DirectX可用性
function(mylib_check_directx result_var)
    if(MYLIB_PLATFORM_WINDOWS)
        # Windows上DirectX始终可用（SDK内置）
        set(${result_var} TRUE PARENT_SCOPE)
    else()
        set(${result_var} FALSE PARENT_SCOPE)
    endif()
endfunction()

# mylib_link_directx: 链接DirectX库
function(mylib_link_directx target)
    if(MYLIB_PLATFORM_WINDOWS)
        target_link_libraries(${target} PRIVATE
            d3d12     # DirectX 12
            dxgi      # DXGI
            dxguid    # DirectX GUIDs
            d3dcompiler  # D3D编译器
        )
    endif()
endfunction()

# ==============================================================================
# 平台特性检测（需要在project()之后调用）
# ==============================================================================

# mylib_check_platform_features: 检测平台特性
function(mylib_check_platform_features)
    # 检测线程支持
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles("
#include <thread>
int main() {
    std::thread t([]{});
    t.join();
    return 0;
}
" MYLIB_HAS_NATIVE_THREADS)

    # 检测文件系统支持
    check_cxx_source_compiles("
#include <filesystem>
int main() {
    std::filesystem::path p = \"/tmp\";
    return 0;
}
" MYLIB_HAS_FILESYSTEM)
endfunction()

# ==============================================================================
# 平台信息输出
# ==============================================================================

# mylib_log_platform_info: 输出平台信息
function(mylib_log_platform_info)
    mylib_log_config("平台名称" "${MYLIB_PLATFORM_NAME}")
    mylib_log_config("系统名称" "${CMAKE_SYSTEM_NAME}")
    mylib_log_config("系统版本" "${CMAKE_SYSTEM_VERSION}")
    mylib_log_config("处理器架构" "${CMAKE_SYSTEM_PROCESSOR}")

    if(MYLIB_HAS_NATIVE_THREADS)
        mylib_log_config("原生线程" "支持")
    else()
        mylib_log_config("原生线程" "不支持")
    endif()

    if(MYLIB_HAS_FILESYSTEM)
        mylib_log_config("文件系统" "支持")
    else()
        mylib_log_config("文件系统" "不支持")
    endif()
endfunction()

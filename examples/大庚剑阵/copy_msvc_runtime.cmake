# copy_msvc_runtime.cmake
# 从 MSVC 安装目录复制 C++ 运行时 DLL 到输出目录
#
# 参数：
#   OUTPUT_DIR     - 输出目录（exe 所在目录）
#   MSVC_TOOLS_DIR - MSVC 编译器路径（用于定位 redist 目录）

cmake_minimum_required(VERSION 3.15)

if(NOT OUTPUT_DIR)
    message(FATAL_ERROR "OUTPUT_DIR must be set")
endif()

# 要复制的运行时 DLL
set(_RUNTIME_DLLS
    "vcruntime140.dll"
    "vcruntime140_1.dll"
    "msvcp140.dll"
    "vcomp140.dll"
    "concrt140.dll"
)

# 从 MSVC 编译器路径推导 redist 目录
# 例如：D:/Visual Studio/VC/Tools/MSVC/14.51.36231/bin/Hostx64/x64/cl.exe
#   → D:/Visual Studio/VC/Redist/MSVC/v143/x64/
get_filename_component(_MSVC_ROOT "${MSVC_TOOLS_DIR}" DIRECTORY)  # .../bin/Hostx64/x64
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)      # .../bin/Hostx64
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)      # .../bin
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)      # .../MSVC/14.x.x
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)      # .../Tools
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)      # .../VC
set(_REDIST_BASE "${_MSVC_ROOT}/Redist/MSVC")

# 确定架构目录名
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_ARCH_DIR "x64")
else()
    set(_ARCH_DIR "x86")
endif()

# 查找 redist 目录（可能有多个版本号）
file(GLOB _REDIST_VERSIONS "${_REDIST_BASE}/*")

set(_FOUND_DLLS "")

# 遍历所有版本目录，找到 DLL 就停止
foreach(_version_dir IN LISTS _REDIST_VERSIONS)
    if(IS_DIRECTORY "${_version_dir}")
        set(_candidate "${_version_dir}/${_ARCH_DIR}")
        if(IS_DIRECTORY "${_candidate}")
            foreach(_dll IN LISTS _RUNTIME_DLLS)
                set(_src "${_candidate}/${_dll}")
                set(_dst "${OUTPUT_DIR}/${_dll}")
                if(EXISTS "${_src}" AND NOT EXISTS "${_dst}")
                    file(COPY_FILE "${_src}" "${_dst}")
                    list(APPEND _FOUND_DLLS "${_dll}")
                endif()
            endforeach()
        endif()
    endif()
endforeach()

# 如果 redist 目录没找到，尝试从 PATH 中查找
if(NOT _FOUND_DLLS)
    foreach(_dll IN LISTS _RUNTIME_DLLS)
        set(_dst "${OUTPUT_DIR}/${_dll}")
        if(NOT EXISTS "${_dst}")
            find_program(_found ${_dll})
            if(_found)
                file(COPY_FILE "${_found}" "${_dst}")
                list(APPEND _FOUND_DLLS "${_dll}")
            endif()
            unset(_found CACHE)
        endif()
    endforeach()
endif()

if(_FOUND_DLLS)
    message(STATUS "Copied MSVC runtime DLLs: ${_FOUND_DLLS}")
else()
    message(STATUS "MSVC runtime DLLs already present or not found in redist directory")
endif()

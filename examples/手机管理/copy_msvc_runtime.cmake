# copy_msvc_runtime.cmake
# 从 MSVC 安装目录复制 C++ 运行时 DLL 到输出目录
# （与 examples/大庚剑阵/copy_msvc_runtime.cmake 同源，保持一致）

cmake_minimum_required(VERSION 3.15)

if(NOT OUTPUT_DIR)
    message(FATAL_ERROR "OUTPUT_DIR must be set")
endif()

set(_RUNTIME_DLLS
    "vcruntime140.dll"
    "vcruntime140_1.dll"
    "msvcp140.dll"
    "vcomp140.dll"
    "concrt140.dll"
)

# 从 MSVC 编译器路径推导 Redist 目录
get_filename_component(_MSVC_ROOT "${MSVC_TOOLS_DIR}" DIRECTORY)
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)
get_filename_component(_MSVC_ROOT "${_MSVC_ROOT}" DIRECTORY)
set(_REDIST_BASE "${_MSVC_ROOT}/Redist/MSVC")

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(_ARCH_DIR "x64")
else()
    set(_ARCH_DIR "x86")
endif()

file(GLOB _REDIST_VERSIONS "${_REDIST_BASE}/*")

set(_FOUND_DLLS "")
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

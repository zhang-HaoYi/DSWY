# copy_runtime_dlls.cmake
# 把「phone.exe 运行期依赖的全部 DLL（含传递依赖）」复制到输出目录，
# 使程序目录开箱即跑，且与 msbuild(vcpkg AppLocal, VCPKG_APPLOCAL_DEPS=ON)
# 自动带出的「运行 dll」一致。
#
# 为什么不直接用 $<TARGET_RUNTIME_DLLS> 复制完事：
#   $<TARGET_RUNTIME_DLLS:phone> 只给出「直接依赖」的非系统 DLL（这里是 5 个
#   opencv_*.dll），不含 opencv 再依赖的 zlib1 / libpng16 / libwebp* / tiff /
#   jpeg62 / liblzma / libsharpyuv 等传递依赖。而 msbuild 的 AppLocal 是递归的，
#   会带全这一闭包。本脚本用 dumpbin /dependents 做 BFS，从直接依赖出发递归
#   解析整条依赖闭包并复制，从而不依赖 AppLocal 时机（命令行直接链接 / 非
#   VS generator 也能保证产物完整）。
#
# 入参（由 CMakeLists.txt 在 POST_BUILD 中传入）：
#   OUTPUT_DIR    程序目录（$<TARGET_FILE_DIR:phone>）
#   START_DLLS    直接依赖 DLL 的绝对路径列表（$<TARGET_RUNTIME_DLLS:phone> 求得）
#   DUMPBIN       dumpbin.exe 绝对路径（用于解析 PE 依赖）
#   SEARCH_DIRS   传递依赖的搜索目录（vcpkg 的 bin / debug/bin / tools 子目录）
#
# 规则：
#   - 仅复制能在 SEARCH_DIRS 命中的 DLL，因此天然排除系统 DLL 与 MSVC 运行时
#     （它们不在 vcpkg bin 中）；另加一层黑名单作防御。
#   - 同名同内容（大小一致）跳过；递归遇到已处理 DLL 不再展开（防环）。

cmake_minimum_required(VERSION 3.15)

foreach(_req OUTPUT_DIR START_DLLS DUMPBIN SEARCH_DIRS)
    if(NOT DEFINED ${_req})
        message(FATAL_ERROR "copy_runtime_dlls: ${_req} 未设置")
    endif()
endforeach()

if(NOT EXISTS "${DUMPBIN}")
    message(STATUS "copy_runtime_dlls: 未找到 dumpbin（${DUMPBIN}），跳过递归复制（交由 vcpkg AppLocal 处理）")
    return()
endif()

file(MAKE_DIRECTORY "${OUTPUT_DIR}")

# 系统 / MSVC 运行时黑名单（即便误命中 SEARCH_DIRS 也不复制；交由系统或
# copy_msvc_runtime.cmake 负责）。匹配小写 DLL 名的前缀。
set(_SKIP_PREFIX
    "api-ms-" "ext-ms-" "kernel32" "kernelbase" "ntdll" "user32" "gdi32" "gdiplus"
    "shell32" "ole32" "oleaut32" "advapi32" "ws2_32" "wsock32" "crypt32" "winhttp"
    "wininet" "secur32" "ncrypt" "bcrypt" "version" "wldap32" "normaliz" "setupapi"
    "cfgmgr32" "runtimeobject" "windows." "windowsai" "d3d" "dxgi" "dxcompiler"
    "vulkan" "opencl" "cuda" "msvcp" "vcruntime" "vcomp" "concrt" "ucrtbase"
)

function(_is_skipped name out)
    string(TOLOWER "${name}" _n)
    set(_res FALSE)
    foreach(_p IN LISTS _SKIP_PREFIX)
        if(_n MATCHES "^${_p}")
            set(_res TRUE)
            break()
        endif()
    endforeach()
    set(${out} ${_res} PARENT_SCOPE)
endfunction()

# 起始队列：直接依赖 DLL 的绝对路径；并把它们所在目录作为最优先搜索路径
# ——START_DLLS 由 $<TARGET_RUNTIME_DLLS> 在当前配置下求值为绝对路径，其所在
# 目录即本配置正确的 bin（Release→<triplet>/bin，Debug→<triplet>/debug/bin），
# 传递依赖（zlib/libpng/...）必与之同目录，由此保证不会错抓到另一配置的 d 版。
set(_queue "")
set(_search_extra "")
foreach(_d IN LISTS START_DLLS)
    if(EXISTS "${_d}")
        list(APPEND _queue "${_d}")
        get_filename_component(_dir "${_d}" DIRECTORY)
        list(FIND _search_extra "${_dir}" _s)
        if(_s EQUAL -1)
            list(APPEND _search_extra "${_dir}")
        endif()
    endif()
endforeach()
# 起始目录优先，其次 CMakeLists 传入的 SEARCH_DIRS 兜底
set(SEARCH_DIRS "${_search_extra};${SEARCH_DIRS}")

set(_visited "")
set(_copied "")
set(_skipped "")
set(_depth 0)
set(_MAX_ROUNDS 16)

while(_queue AND _depth LESS _MAX_ROUNDS)
    math(EXPR _depth "${_depth} + 1")
    set(_next "")
    foreach(_dllpath IN LISTS _queue)
        get_filename_component(_name "${_dllpath}" NAME)
        list(FIND _visited "${_name}" _seen)
        if(_seen GREATER -1)
            continue()
        endif()
        list(APPEND _visited "${_name}")

        set(_dst "${OUTPUT_DIR}/${_name}")
        set(_do_copy TRUE)
        if(EXISTS "${_dst}")
            file(SIZE "${_dllpath}" _ss)
            file(SIZE "${_dst}" _ds)
            if(_ss STREQUAL _ds)
                set(_do_copy FALSE)
            endif()
        endif()
        if(_do_copy)
            file(COPY_FILE "${_dllpath}" "${_dst}")
            list(APPEND _copied "${_name}")
        else()
            list(APPEND _skipped "${_name}")
        endif()

        # 解析该 DLL 的依赖
        execute_process(
            COMMAND "${DUMPBIN}" /dependents "${_dllpath}"
            OUTPUT_VARIABLE _dep_out
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        string(REGEX MATCHALL "[A-Za-z0-9_.+-]+\\.dll" _dep_list "${_dep_out}")
        foreach(_dep IN LISTS _dep_list)
            _is_skipped("${_dep}" _skip)
            if(_skip)
                continue()
            endif()
            # 在 SEARCH_DIRS 中定位真实文件（大小写不敏感地精确匹配文件名）
            set(_found "")
            foreach(_sd IN LISTS SEARCH_DIRS)
                if(EXISTS "${_sd}/${_dep}")
                    set(_found "${_sd}/${_dep}")
                    break()
                endif()
            endforeach()
            if(_found)
                list(APPEND _next "${_found}")
            endif()
        endforeach()
    endforeach()
    set(_queue "${_next}")
endwhile()

list(LENGTH _visited _nv)
if(_copied)
    list(LENGTH _copied _nc)
    message(STATUS "phone: 递归复制运行期 DLL ${_nc} 个（闭包共 ${_nv}）→ ${_copied}")
else()
    message(STATUS "phone: 运行期 DLL 闭包已全部就位（闭包共 ${_nv}）")
endif()
if(_depth GREATER_EQUAL _MAX_ROUNDS AND _queue)
    message(STATUS "phone: 运行期 DLL 递归达到深度上限 ${_MAX_ROUNDS}，剩余 ${_queue} 未处理")
endif()

# ==============================================================================
# examples/手机管理/CMakeLists.txt
# 手机管理（phone）—— adb 设备管理主程序（设备列表 / 屏幕流实时显示）
#
# 构建：cmake --build build --config <Debug|Release> --target phone
# 运行：build/bin/<配置>/手机管理/phone.exe --list
#       build/bin/<配置>/手机管理/phone.exe --show <serial> --分辨率 1080p
#
# 依赖可执行程序查找顺序（程序内实现，见 phone_pipe.hpp 的 find_tool）：
#   显式参数 --adb / --ffmpeg > 程序目录/bin/<名称>/<exe>
#   > 程序目录/res/bin/<名称>/<exe>（兼容旧布局）> 环境变量 > PATH
# 本文件在构建后把仓库内置的 res/bin/ADB、res/bin/FFMPEG 复制到程序目录
# （bin/ADB、bin/FFMPEG），使「程序位置/bin/<名称>/」一级开箱可用；
# 内容一致时不重复拷贝。
#
# 构建后还会自动复制到程序目录：
#   - README.md（说明文档随产物一起交付）；
#   - MSVC 运行时 DLL（vcruntime140.dll 等，copy_msvc_runtime.cmake）；
#   - 运行期依赖 DLL（OpenCV/zlib/libpng/… 由 $<TARGET_RUNTIME_DLLS> 求得，
#     即 msbuild vcpkg AppLocal 带出的同一批，copy_runtime_dlls.cmake）。
# ==============================================================================

add_executable(phone main.cpp)

target_include_directories(phone PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(phone PRIVATE
    mylib_communication_adb
    mylib_communication
    mylib_file
    mylib_message
)

# 输出目录：项目约定 build/bin/<配置>/手机管理/
set_target_properties(phone PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/手机管理"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/手机管理"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/手机管理"
)

# OpenCV 可选：找到则启用 PNG 解码 + 实时显示；找不到则 --show 报「无显示能力」，
# --list / --help 仍可用（与冻结前的 adb_demo 降级语义一致）。
if(TARGET opencv_core)
    target_link_libraries(phone PRIVATE
        opencv_core opencv_imgproc opencv_highgui opencv_imgcodecs)
    if(OpenCV_INCLUDE_DIRS)
        target_include_directories(phone PRIVATE ${OpenCV_INCLUDE_DIRS})
    endif()
    target_compile_definitions(phone PRIVATE MYLIB_PHONE_WITH_OPENCV=1)
    message(STATUS "phone: OpenCV 可用（PNG 解码 + cv::imshow 实时显示）")
elseif(OpenCV_FOUND AND OpenCV_LIBS)
    target_link_libraries(phone PRIVATE ${OpenCV_LIBS})
    if(OpenCV_INCLUDE_DIRS)
        target_include_directories(phone PRIVATE ${OpenCV_INCLUDE_DIRS})
    endif()
    target_compile_definitions(phone PRIVATE MYLIB_PHONE_WITH_OPENCV=1)
    message(STATUS "phone: OpenCV 可用（${OpenCV_LIBS}）")
else()
    message(STATUS
        "phone: 未找到 OpenCV —— --show 按无显示能力报错，--list/--help 可用")
endif()

# ---- 依赖可执行文件复制：res/bin/<名称> → 程序目录/bin/<名称> ----
# 与查找顺序的第 2 级对齐（file 模块解析 exe 真实路径，与工作目录无关）。
function(phone_copy_dependency name)
    set(_src "${CMAKE_SOURCE_DIR}/res/bin/${name}")
    if(NOT IS_DIRECTORY "${_src}")
        message(STATUS "phone: res/bin/${name} 不存在，跳过复制（运行期回退环境变量/PATH）")
        return()
    endif()
    add_custom_command(TARGET phone POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:phone>/bin/${name}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${_src}" "$<TARGET_FILE_DIR:phone>/bin/${name}"
        COMMENT "phone: 复制依赖 ${name} 到程序目录 bin/${name}"
    )
endfunction()

phone_copy_dependency(ADB)
phone_copy_dependency(FFMPEG)

# ---- MSVC 运行时 DLL 构建后自动复制 ----
if(MSVC)
    set(_RUNTIME_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake")
    add_custom_command(TARGET phone POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:phone>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${_RUNTIME_SCRIPT}"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()

# ---- 运行期依赖 DLL 构建后自动复制（与 msbuild 运行 dll 对齐）----
# $<TARGET_RUNTIME_DLLS:phone> 递归解析目标运行所需的非系统 DLL（OpenCV / zlib /
# libpng / libwebp / tiff / jpeg / liblzma 等，来源 vcpkg 安装树），即 msbuild 在
# VCPKG_APPLOCAL_DEPS=ON 下自动带出的同一批「运行 dll」。显式复制以保证产物目录
# 在任何 generator / 命令行链接下都开箱即跑。仅 Windows 生效（非 Win 无 DLL 概念，
# 且该表达式对 RPATH 目标可能为空）。
if(WIN32)
    # dumpbin.exe 与链接器同目录（VC/Tools/MSVC/<ver>/bin/Host<arch>/<arch>/）
    get_filename_component(_PHONE_BINDIR "${CMAKE_LINKER}" DIRECTORY)
    set(_PHONE_DUMPBIN "${_PHONE_BINDIR}/dumpbin.exe")
    # 传递依赖搜索目录：优先由脚本从 START_DLLS 所在目录推导，这里再用
    # vcpkg 安装树兑底（非 vcpkg 构建时该块为空，脚本仅靠 START_DLLS 目录）。
    set(_PHONE_SEARCH_DIRS "")
    if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
        list(APPEND _PHONE_SEARCH_DIRS
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/bin")
    endif()
    set(_RUNTIME_DLLS_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/copy_runtime_dlls.cmake")
    add_custom_command(TARGET phone POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:phone>
            "-DSTART_DLLS=$<TARGET_RUNTIME_DLLS:phone>"
            "-DDUMPBIN=${_PHONE_DUMPBIN}"
            "-DSEARCH_DIRS=${_PHONE_SEARCH_DIRS}"
            -P "${_RUNTIME_DLLS_SCRIPT}"
        COMMENT "Copying runtime dependency DLLs (recursive closure, msbuild AppLocal set)..."
        VERBATIM
    )
endif()

# ---- README 构建后复制到输出目录 ----
# 与 exe 同目录放置说明文档，便于「拷走程序目录即带文档」的交付。
add_custom_command(TARGET phone POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
        "$<TARGET_FILE_DIR:phone>/README.md"
    COMMENT "phone: 复制 README.md 到程序目录"
    VERBATIM
)

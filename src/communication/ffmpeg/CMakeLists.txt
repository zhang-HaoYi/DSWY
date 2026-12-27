# ==============================================================================
# ffmpeg 子模块构建配置
# FFmpeg C++封装库（communication 模块的子功能）
# 依赖：communication, file, message
# 外部依赖：FFmpeg（需要在系统中安装或提供路径）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_FFMPEG_COMPILE_DEFS MYLIB_EXPORTS DSWY_EXPORTS)

# DSWY_ENABLE_FFMPEG 与 DSWY_FFMPEG_AVAILABLE 由 cmake/DSWYDebugConfig.cmake 统合定义
if(DSWY_ENABLE_FFMPEG)
    message(STATUS "ffmpeg: 启用 FFmpeg 封装模块")
    add_library(dswy_ffmpeg
        ffmpeg_wrapper.cpp
        detail/ffmpeg_path_manager.cpp
        detail/ffmpeg_encoder.cpp
        detail/ffmpeg_probe.cpp
    )

add_library(mylib_ffmpeg ALIAS dswy_ffmpeg)
else()
    message(STATUS "ffmpeg: 未启用 FFmpeg 模块")
    add_library(dswy_ffmpeg INTERFACE)

add_library(mylib_ffmpeg ALIAS dswy_ffmpeg)
endif()

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（旧选项 MYLIB_ENABLE_FFMPEG 与旧标志 MYLIB_FFMPEG_AVAILABLE）
# ------------------------------------------------------------------------------
set(MYLIB_FFMPEG_AVAILABLE "${DSWY_FFMPEG_AVAILABLE}" PARENT_SCOPE)
set(_DSWY_FFMPEG_REAL_TARGET dswy_ffmpeg)

# ------------------------------------------------------------------------------
set(MYLIB_FFMPEG_COMPILE_DEFS "${DSWY_FFMPEG_COMPILE_DEFS}")

# 正文要求合规区
# ------------------------------------------------------------------------------
if(DSWY_FFMPEG_AVAILABLE)
    target_include_directories(${_DSWY_FFMPEG_REAL_TARGET}
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(${_DSWY_FFMPEG_REAL_TARGET}
        PUBLIC dswy_communication
        PUBLIC dswy_file
        PUBLIC dswy_message
        PRIVATE nlohmann_json::nlohmann_json
    )

    # Windows 版本信息 API 需要链接 version.lib
    if(WIN32)
        target_link_libraries(${_DSWY_FFMPEG_REAL_TARGET} PRIVATE version)
    endif()

    target_compile_definitions(${_DSWY_FFMPEG_REAL_TARGET}
        PRIVATE ${DSWY_FFMPEG_COMPILE_DEFS}
        PRIVATE WIN32_LEAN_AND_MEAN
    )

    set_target_properties(${_DSWY_FFMPEG_REAL_TARGET} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )

    message(STATUS "ffmpeg: 模块构建配置完成")
    message(STATUS "ffmpeg: 注意 - 需要在系统中安装 FFmpeg 或通过 set_ffmpeg_path() 指定路径")
else()
    target_include_directories(${_DSWY_FFMPEG_REAL_TARGET} INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(${_DSWY_FFMPEG_REAL_TARGET} INTERFACE dswy_communication)
endif()

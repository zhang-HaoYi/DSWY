# ==============================================================================
# whisper 子模块构建配置
# OpenAI Whisper 语音识别封装（通过 whisper_worker.exe 运行时）
# vcpkg 依赖：无（运行时自包含）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_WHISPER_COMPILE_DEFS MYLIB_EXPORTS DSWY_EXPORTS)

find_program(DSWY_WHISPER_WORKER_PATH
    NAMES whisper_worker.exe whisper_worker
    PATHS "${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime"
    NO_DEFAULT_PATH
)

if(DSWY_WHISPER_WORKER_PATH)
    set(DSWY_WHISPER_AVAILABLE TRUE)
    message(STATUS "whisper: 找到 whisper_worker.exe，启用编译库模式")
    message(STATUS "whisper: 路径: ${DSWY_WHISPER_WORKER_PATH}")
    add_library(dswy_whisper
        whisper_wrapper.cpp
        detail/whisper_config.cpp
        detail/whisper_worker.cpp
    )

add_library(mylib_whisper ALIAS dswy_whisper)
else()
    set(DSWY_WHISPER_AVAILABLE FALSE)
    message(STATUS "whisper: 未找到 whisper_worker.exe")
    message(STATUS "whisper: 请将 whisper_worker.exe 放置到 res/bin/whisper-runtime/ 目录")
    add_library(dswy_whisper INTERFACE)

add_library(mylib_whisper ALIAS dswy_whisper)
endif()

# ------------------------------------------------------------------------------
# 变量别名向后兼容区
# ------------------------------------------------------------------------------
set(MYLIB_WHISPER_AVAILABLE "${DSWY_WHISPER_AVAILABLE}" PARENT_SCOPE)
set(_DSWY_WHISPER_REAL_TARGET dswy_whisper)

# ------------------------------------------------------------------------------
set(MYLIB_WHISPER_COMPILE_DEFS "${DSWY_WHISPER_COMPILE_DEFS}")

# 正文要求合规区
# ------------------------------------------------------------------------------
if(DSWY_WHISPER_AVAILABLE)
    target_include_directories(${_DSWY_WHISPER_REAL_TARGET}
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(${_DSWY_WHISPER_REAL_TARGET}
        PUBLIC dswy_communication
        PUBLIC dswy_message
        PUBLIC dswy_runtime
        PUBLIC dswy_file
    )

    target_compile_definitions(${_DSWY_WHISPER_REAL_TARGET}
        PRIVATE ${DSWY_WHISPER_COMPILE_DEFS}
        PRIVATE WIN32_LEAN_AND_MEAN
    )

    set_target_properties(${_DSWY_WHISPER_REAL_TARGET} PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )

    add_custom_command(TARGET ${_DSWY_WHISPER_REAL_TARGET} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${_DSWY_WHISPER_REAL_TARGET}>/res/bin/whisper-runtime"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime/whisper_worker.exe"
            "$<TARGET_FILE_DIR:${_DSWY_WHISPER_REAL_TARGET}>/res/bin/whisper-runtime/whisper_worker.exe"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${_DSWY_WHISPER_REAL_TARGET}>/res/models/whisper"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${_DSWY_WHISPER_REAL_TARGET}>/res/tmp"
        COMMENT "whisper: 复制 res 目录到输出目录"
    )
else()
    target_include_directories(${_DSWY_WHISPER_REAL_TARGET} INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )
    target_link_libraries(${_DSWY_WHISPER_REAL_TARGET} INTERFACE dswy_message)
endif()

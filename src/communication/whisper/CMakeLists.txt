# whisper 子模块构建配置
# OpenAI Whisper 语音识别封装（通过 whisper_worker.exe 运行时）
#
# vcpkg 依赖：无（运行时自包含）

# 查找 whisper_worker.exe
find_program(WHISPER_WORKER_EXE
    NAMES whisper_worker.exe whisper_worker
    PATHS "${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime"
    NO_DEFAULT_PATH
)

if(WHISPER_WORKER_EXE)
    message(STATUS "whisper: 找到 whisper_worker.exe，启用编译库模式")
    message(STATUS "whisper: 路径: ${WHISPER_WORKER_EXE}")

    add_library(mylib_whisper
        whisper_wrapper.cpp
        detail/whisper_config.cpp
        detail/whisper_worker.cpp
    )

    target_include_directories(mylib_whisper
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(mylib_whisper
        PUBLIC mylib_communication
        PUBLIC mylib_message
        PUBLIC mylib_runtime
        PUBLIC mylib_file
    )

    target_compile_definitions(mylib_whisper
        PRIVATE MYLIB_EXPORTS
        PRIVATE WIN32_LEAN_AND_MEAN
    )

    set_target_properties(mylib_whisper PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )

    add_custom_command(TARGET mylib_whisper POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:mylib_whisper>/res/bin/whisper-runtime"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime/whisper_worker.exe"
            "$<TARGET_FILE_DIR:mylib_whisper>/res/bin/whisper-runtime/whisper_worker.exe"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:mylib_whisper>/res/models/whisper"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:mylib_whisper>/res/tmp"
        COMMENT "whisper: 复制 res 目录到输出目录"
    )

    set(MYLIB_WHISPER_AVAILABLE TRUE PARENT_SCOPE)
else()
    message(STATUS "whisper: 未找到 whisper_worker.exe")
    message(STATUS "whisper: 请将 whisper_worker.exe 放置到 res/bin/whisper-runtime/ 目录")

    add_library(mylib_whisper INTERFACE)

    target_include_directories(mylib_whisper INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(mylib_whisper INTERFACE mylib_message)

    set(MYLIB_WHISPER_AVAILABLE FALSE PARENT_SCOPE)
endif()

# ==============================================================================
# 通信模块测试（adb/python/ffmpeg/docker/aria2/whisper）
# 可执行程序统一输出至 build/tests/<构建类型>/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/communication
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/communication")

mylib_add_simple_test(test_communication  communication)
mylib_add_simple_test(test_adb            communication_adb debug_test)

# ProcessPipe detach 句柄继承白名单回归（T7 修复轮：常驻子进程不继承父捕获管道）
mylib_add_simple_test(test_process_pipe_detach communication debug_test)
mylib_add_simple_test(test_python         python)
# 2026-12-25 T2：yolov8pose 依赖判定（关键模块实测导入 / 噪音行拒绝 /
# stderr+退出码捕获 / Python 入口 Traceback 落盘）回归
mylib_add_simple_test(test_robot_package_deps debug_test communication message file parser python)
target_include_directories(test_robot_package_deps PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
target_compile_definitions(test_robot_package_deps PRIVATE
    ROBOT_CONTROL_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)
# 2026-12-26 T1/T2：独立控制台 + 日志双写中继回归（常驻排空 / Job Object 回收）
mylib_add_simple_test(test_robot_console_relay debug_test communication message file parser python)
target_include_directories(test_robot_console_relay PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
mylib_add_simple_test(test_ffmpeg         ffmpeg)
mylib_add_simple_test(test_ffmpeg_error   ffmpeg)
mylib_add_simple_test(test_docker_ipc     docker debug_test)

# aria2 测试（依赖可用时使用完整实现，否则使用降级实现）
if(nlohmann_json_FOUND AND httplib_FOUND)
    mylib_add_simple_test(test_aria2 aria2)
    target_compile_definitions(test_aria2 PRIVATE MYLIB_ARIA2_DEPS_AVAILABLE)
else()
    mylib_add_simple_test(test_aria2 message)
endif()

# Whisper 测试（仅当 mylib_whisper 目标存在时构建，并复制运行时资源）
if(TARGET mylib_whisper)
    mylib_add_executable(
        NAME test_whisper
        SOURCES test_whisper.cpp
        DEPENDS whisper
    )
    add_custom_command(TARGET test_whisper POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:test_whisper>/res/bin/whisper-runtime"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime/whisper_worker.exe"
            "$<TARGET_FILE_DIR:test_whisper>/res/bin/whisper-runtime/whisper_worker.exe"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:test_whisper>/res/models/whisper"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:test_whisper>/res/tmp"
        COMMENT "whisper: 复制 res 目录到 test_whisper 输出目录"
    )
    add_test(NAME test_whisper COMMAND test_whisper)
endif()

# adb 演示/观看程序已迁出 tests：主程序改为 examples/手机管理（目标 phone）

# git 模块库级测试（argv 构造 / 路径解析 / mock 执行层 / 本机 git fixture）
add_subdirectory(git)
add_subdirectory(llama)

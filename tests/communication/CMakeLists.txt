# ==============================================================================
# communication 模块测试（adb/python/ffmpeg/docker/aria2/whisper/git/llama）
# 输出 build/tests/<Release|Debug>/communication[/<子分支>]/<目标名>.exe
# test_communication 为模块级总编译目标（STANDARDS §4.6），聚合本目录及子目录全部产物。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_COMMUNICATION_TEST_TARGETS "")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区
# ------------------------------------------------------------------------------

# ------------------------------------------------------------------------------
# 正文要求合规区
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/communication")

mylib_add_simple_test(test_communication_entry communication debug_test)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_communication_entry)

mylib_add_simple_test(test_adb communication_adb debug_test)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_adb)

# ProcessPipe detach 句柄继承白名单回归（T7 修复轮：常驻子进程不继承父捕获管道）
mylib_add_simple_test(test_process_pipe_detach communication debug_test)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_process_pipe_detach)

mylib_add_simple_test(test_python python)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_python)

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
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_robot_package_deps)

# 2026-12-26 T1/T2：独立控制台 + 日志双写中继回归（常驻排空 / Job Object 回收）
mylib_add_simple_test(test_robot_console_relay debug_test communication message file parser python)
target_include_directories(test_robot_console_relay PRIVATE
    "${CMAKE_SOURCE_DIR}/include"
    "${CMAKE_SOURCE_DIR}/examples/Robot Control/src"
)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_robot_console_relay)

mylib_add_simple_test(test_ffmpeg ffmpeg)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_ffmpeg)
mylib_add_simple_test(test_ffmpeg_error ffmpeg)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_ffmpeg_error)
mylib_add_simple_test(test_docker_ipc docker debug_test)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_docker_ipc)

# aria2 纯打印腐化测试 test_aria2.cpp 已于二期移除（STANDARDS §4.2）

# Whisper 测试（仅当 dswy_whisper 目标存在时构建，并复制运行时资源）
if(TARGET dswy_whisper)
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
    list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_whisper)
endif()

# adb 演示/观看程序已迁出 tests：主程序改为 examples/手机管理（目标 phone）

# git 模块库级测试（argv 构造 / 路径解析 / mock 执行层 / 本机 git fixture）
add_subdirectory(git)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_git)
add_subdirectory(llama)
list(APPEND DSWY_COMMUNICATION_TEST_TARGETS test_llama test_llama_stream_transport)

# 模块级总编译目标（STANDARDS §4.6）：聚合本模块全部测试产物
add_custom_target(test_communication DEPENDS ${DSWY_COMMUNICATION_TEST_TARGETS})

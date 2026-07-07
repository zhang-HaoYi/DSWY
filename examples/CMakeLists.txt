# 示例程序构建配置

# 测试消息模块
add_executable(example_message test_message.cpp)
target_link_libraries(example_message PRIVATE mylib_message)

# 测试 message {} 格式化与分层架构
add_executable(test_message_fmt test_message_fmt.cpp)
target_link_libraries(test_message_fmt PRIVATE mylib_message)

# 测试 ID 模块
add_executable(example_id test_id.cpp)
target_link_libraries(example_id PRIVATE mylib_id)

# 测试文件模块
add_executable(example_file test_file.cpp)
target_link_libraries(example_file PRIVATE mylib_file)

# 测试线程池模块
add_executable(example_thread test_thread.cpp)
target_link_libraries(example_thread PRIVATE mylib_thread)

# ============================================================
# 网络模块测试（3个统一测试程序）
# ============================================================
# 网络核心全量测试 + 压力测试
add_executable(example_network test_network.cpp)
target_link_libraries(example_network PRIVATE mylib_network)

# 网络 API 子模块全量测试 + 压力测试
add_executable(test_network_api test_network_api.cpp)
target_link_libraries(test_network_api PRIVATE mylib_network)

# httplib 对照测试
find_package(httplib QUIET)
if(httplib_FOUND)
    add_executable(test_httplib_direct test_httplib_direct.cpp)
    target_link_libraries(test_httplib_direct PRIVATE httplib::httplib)
    # httplib::httplib 通过 INTERFACE 传递 /W1，此处覆盖为 /W3 以统一项目警告等级
    target_compile_options(test_httplib_direct PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W3>)
endif()

# 测试进程通信模块
add_executable(example_communication test_communication.cpp)
target_link_libraries(example_communication PRIVATE mylib_communication)

# 测试配置模块
add_executable(example_config test_config.cpp)
target_link_libraries(example_config PRIVATE mylib_config)

# 测试 ADB 模块
add_executable(example_adb test_adb.cpp)
target_link_libraries(example_adb PRIVATE mylib_adb)

# 测试 Python 模块
add_executable(example_python test_python.cpp)
target_link_libraries(example_python PRIVATE mylib_python)

# 测试 aria2 模块（仅当依赖可用时编译）
find_package(nlohmann_json QUIET)

if(nlohmann_json_FOUND AND httplib_FOUND)
    add_executable(example_aria2 test_aria2.cpp)
    target_link_libraries(example_aria2 PRIVATE mylib_aria2)
    target_compile_definitions(example_aria2 PRIVATE MYLIB_ARIA2_DEPS_AVAILABLE)
else()
    add_executable(example_aria2 test_aria2.cpp)
    target_link_libraries(example_aria2 PRIVATE mylib_message)
endif()

# 测试 Whisper 模块
if(TARGET mylib_whisper)
    add_executable(test_whisper test_whisper.cpp)
    target_link_libraries(test_whisper PRIVATE mylib_whisper)
    add_custom_command(TARGET test_whisper POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:test_whisper>/res/bin/whisper-runtime"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/res/bin/whisper-runtime/whisper_worker.exe"
            "$<TARGET_FILE_DIR:test_whisper>/res/bin/whisper-runtime/whisper_worker.exe"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:test_whisper>/res/models/whisper"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:test_whisper>/res/tmp"
        COMMENT "whisper: 复制 res 目录到 test_whisper 输出目录"
    )
endif()

# 测试 FFmpeg 模块
add_executable(example_ffmpeg test_ffmpeg.cpp)
target_link_libraries(example_ffmpeg PRIVATE mylib_ffmpeg)

# 测试 FFmpeg 错误处理
add_executable(example_ffmpeg_error test_ffmpeg_error.cpp)
target_link_libraries(example_ffmpeg_error PRIVATE mylib_ffmpeg)

# 测试 CV_frame 模块
find_package(OpenCV QUIET)
find_package(OpenGL QUIET)
find_package(glfw3 QUIET)

if(OpenCV_FOUND)
    add_executable(example_CV_frame test_CV_frame.cpp)
    target_link_libraries(example_CV_frame PRIVATE mylib_CV_frame)
    target_compile_definitions(example_CV_frame PRIVATE CV_FRAME_ENABLED)
else()
    add_executable(example_CV_frame test_CV_frame.cpp)
    target_link_libraries(example_CV_frame PRIVATE mylib_message)
endif()

# 测试 CV_frame GPU 后端
if(OpenCV_FOUND AND OpenGL_FOUND AND glfw3_FOUND)
    add_executable(example_cv_frame_gpu test_cv_frame_gpu.cpp)
    target_link_libraries(example_cv_frame_gpu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_cv_frame_gpu>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
    )
    target_compile_definitions(example_cv_frame_gpu PRIVATE
        CV_FRAME_GPU_ENABLED
        CV_FRAME_GPU_COMPILATION
        USE_GLFW
    )
    target_link_libraries(example_cv_frame_gpu PRIVATE ${OpenCV_LIBS})
else()
    add_executable(example_cv_frame_gpu test_cv_frame_gpu.cpp)
    target_link_libraries(example_cv_frame_gpu PRIVATE mylib_message)
endif()

# 测试 RHI 模块
add_executable(example_rhi test_rhi.cpp)
target_link_libraries(example_rhi PRIVATE mylib_rhi)

# 测试 RHI DirectX12 后端（Windows 专用）
if(WIN32)
    add_executable(example_rhi_dx12 test_rhi_dx12.cpp)
    target_link_libraries(example_rhi_dx12 PRIVATE mylib_rhi_dx12)
endif()

# 测试 RHI OpenGL 后端
if(OpenGL_FOUND AND glfw3_FOUND)
    add_executable(example_rhi_opengl test_rhi_opengl.cpp)
    target_link_libraries(example_rhi_opengl PRIVATE mylib_rhi_opengl)
else()
    add_executable(example_rhi_opengl test_rhi_opengl.cpp)
    target_link_libraries(example_rhi_opengl PRIVATE mylib_message)
endif()

# 测试 RHI WebUI 后端（可视化测试）
add_executable(test_rhi_web test_rhi_web.cpp)
target_link_libraries(test_rhi_web PRIVATE mylib_rhi mylib_message)
target_include_directories(test_rhi_web PRIVATE ${CMAKE_SOURCE_DIR}/include)

# 终端 UI 测试（保持独立，非 Window UI）
add_executable(example_terminal_ui test_terminal_ui.cpp)
target_link_libraries(example_terminal_ui PRIVATE mylib_message)

# 终端 UI 可视化展示
add_executable(example_terminal_demo demo_terminal_ui.cpp)
target_link_libraries(example_terminal_demo PRIVATE mylib_message)

# ai_cli — AI 统一命令行工具（含终端 UI 模式）
add_executable(ai_cli ai_cli/main.cpp)
target_compile_options(ai_cli PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_include_directories(ai_cli PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(ai_cli PRIVATE
    mylib_message
    mylib_ai_network
    mylib_ai_network_gpu
    mylib_AI
    mylib_rhi_opengl
)

# ============================================================
# Window UI 统一流式测试程序
# ============================================================
find_package(SDL2 QUIET)

add_executable(test_window_ui test_window_ui.cpp)
target_link_libraries(test_window_ui PRIVATE mylib_ui_core mylib_message)

if(SDL2_FOUND OR TARGET SDL2::SDL2)
    target_link_libraries(test_window_ui PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(test_window_ui PRIVATE MYLIB_UI_SDL2_ENABLED)
elseif(TARGET mylib_ui_rhi)
    target_link_libraries(test_window_ui PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
    )
    target_compile_definitions(test_window_ui PRIVATE MYLIB_UI_RHI_ENABLED)
endif()

# ============================================================
# message::node 节点通信测试
# ============================================================
if(TARGET mylib_message_node)
    add_executable(test_message_node test_message_node.cpp)
    target_link_libraries(test_message_node PRIVATE mylib_message_node)
endif()

# ============================================================
# message模块全面自动化测试程序
# ============================================================
add_executable(test_message_comprehensive test_message_comprehensive.cpp)
target_link_libraries(test_message_comprehensive PRIVATE mylib_message)
target_compile_options(test_message_comprehensive PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)

if(TARGET mylib_message_node)
    target_link_libraries(test_message_comprehensive PRIVATE mylib_message_node)
    target_compile_definitions(test_message_comprehensive PRIVATE MYLIB_NODE_ENABLED)
endif()

# ============================================================
# 进程内消息基础设施测试
# ============================================================
if(TARGET mylib_message_node)
    add_executable(test_message_bus test_message_bus.cpp)
    target_link_libraries(test_message_bus PRIVATE mylib_message_node)
endif()

# ============================================================
# YOLOv8 测试
# ============================================================
add_executable(test_yolov8 test_yolov8.cpp)
target_link_libraries(test_yolov8 PRIVATE mylib_ai_network mylib_ai_network_gpu)
target_compile_options(test_yolov8 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)

# ============================================================
# GPU反向传播正确性测试
# ============================================================
add_executable(test_gpu_backward test_gpu_backward.cpp)
target_link_libraries(test_gpu_backward PRIVATE mylib_ai_network mylib_ai_network_gpu mylib_rhi_opengl mylib_rhi mylib_debug)
target_compile_options(test_gpu_backward PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)

# ============================================================
# my-cloud 私有云系统
# ============================================================
add_subdirectory(my-cloud)

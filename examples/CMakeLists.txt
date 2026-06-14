# 示例程序构建配置

# 测试消息模块
add_executable(example_message test_message.cpp)
target_link_libraries(example_message PRIVATE mylib_message)

# 测试 ID 模块
add_executable(example_id test_id.cpp)
target_link_libraries(example_id PRIVATE mylib_id)

# 测试文件模块
add_executable(example_file test_file.cpp)
target_link_libraries(example_file PRIVATE mylib_file)

# 测试线程池模块
add_executable(example_thread test_thread.cpp)
target_link_libraries(example_thread PRIVATE mylib_thread)

# 测试网络模块
add_executable(example_network test_network.cpp)
target_link_libraries(example_network PRIVATE mylib_network)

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
find_package(httplib QUIET)

if(nlohmann_json_FOUND AND httplib_FOUND)
    add_executable(example_aria2 test_aria2.cpp)
    target_link_libraries(example_aria2 PRIVATE mylib_aria2)
    target_compile_definitions(example_aria2 PRIVATE MYLIB_ARIA2_DEPS_AVAILABLE)
else()
    add_executable(example_aria2 test_aria2.cpp)
    target_link_libraries(example_aria2 PRIVATE mylib_message)
endif()

# 测试 FFmpeg 模块
add_executable(example_ffmpeg test_ffmpeg.cpp)
target_link_libraries(example_ffmpeg PRIVATE mylib_ffmpeg)

# 测试 FFmpeg 错误处理
add_executable(example_ffmpeg_error test_ffmpeg_error.cpp)
target_link_libraries(example_ffmpeg_error PRIVATE mylib_ffmpeg)

# 测试 AI 模块（文件不存在，已禁用）
# find_package(httplib QUIET)
# 
# if(nlohmann_json_FOUND)
#     add_executable(example_AI test_AI.cpp)
#     target_link_libraries(example_AI PRIVATE mylib_AI)
#     target_compile_definitions(example_AI PRIVATE AI_NETWORK_ENABLED)
#     if(httplib_FOUND)
#         target_compile_definitions(example_AI PRIVATE AI_CLIENT_ENABLED)
#     endif()
# else()
#     add_executable(example_AI test_AI.cpp)
#     target_link_libraries(example_AI PRIVATE mylib_message)
# endif()

# 测试 AI 网络模块（文件不存在，已禁用）
# if(nlohmann_json_FOUND)
#     add_executable(example_ai_network test_ai_network.cpp)
#     target_link_libraries(example_ai_network PRIVATE 
#         mylib_ai_network
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ai_network_gpu>
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
#     )
#     target_compile_definitions(example_ai_network PRIVATE AI_NETWORK_ENABLED AI_GPU_ENABLED)
# else()
#     add_executable(example_ai_network test_ai_network.cpp)
#     target_link_libraries(example_ai_network PRIVATE mylib_message)
# endif()

# 测试 AI 网络 GPU 后端（文件不存在，已禁用）
# find_package(OpenGL QUIET)
# find_package(GLEW QUIET)
# 
# if(OpenGL_FOUND AND GLEW_FOUND AND nlohmann_json_FOUND)
#     add_executable(example_ai_network_gpu test_ai_network_gpu.cpp)
#     target_link_libraries(example_ai_network_gpu PRIVATE 
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ai_network_gpu>
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
#     )
#     target_compile_definitions(example_ai_network_gpu PRIVATE AI_GPU_ENABLED)
# else()
#     add_executable(example_ai_network_gpu test_ai_network_gpu.cpp)
#     target_link_libraries(example_ai_network_gpu PRIVATE mylib_message)
# endif()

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

# 测试 UI 核心接口
add_executable(example_ui test_ui.cpp)
target_link_libraries(example_ui PRIVATE mylib_UI mylib_message)

# 测试终端 UI（纯头文件库，仅需 mylib_message 用于日志）
add_executable(example_terminal_ui test_terminal_ui.cpp)
target_link_libraries(example_terminal_ui PRIVATE mylib_message)

# 终端 UI 可视化展示
add_executable(example_terminal_demo demo_terminal_ui.cpp)
target_link_libraries(example_terminal_demo PRIVATE mylib_message)

# 测试 UI SDL2 后端
find_package(SDL2 QUIET)

if(SDL2_FOUND)
    add_executable(example_ui_sdl2 test_ui_sdl2.cpp)
    # 使用 WHOLE_ARCHIVE 强制链接整个静态库，确保静态注册器被初始化
    target_link_libraries(example_ui_sdl2 PRIVATE 
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
else()
    add_executable(example_ui_sdl2 test_ui_sdl2.cpp)
    target_link_libraries(example_ui_sdl2 PRIVATE mylib_message)
endif()

# 测试 UI RHI 后端
add_executable(example_ui_rhi test_ui_rhi.cpp)
# 使用 WHOLE_ARCHIVE 强制链接整个静态库，确保静态注册器被初始化
target_link_libraries(example_ui_rhi PRIVATE 
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
)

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
)

# 测试 YOLOv8 兼容层（文件不存在，已禁用）
# if(nlohmann_json_FOUND)
#     add_executable(example_yolov8 test_yolov8.cpp)
#     target_link_libraries(example_yolov8 PRIVATE 
#         mylib_ai_network
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ai_network_gpu>
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
#         $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
#     )
#     target_compile_definitions(example_yolov8 PRIVATE AI_NETWORK_ENABLED YOLOV8_COMPATIBLE_ENABLED)
#     # 如果 OpenCV 可用，添加图像处理支持
#     if(OpenCV_FOUND)
#         target_link_libraries(example_yolov8 PRIVATE mylib_CV_frame ${OpenCV_LIBS})
#         target_compile_definitions(example_yolov8 PRIVATE CV_FRAME_ENABLED)
#     endif()
# else()
#     add_executable(example_yolov8 test_yolov8.cpp)
#     target_link_libraries(example_yolov8 PRIVATE mylib_message)
# endif()

# Window UI Theme Unit Test（纯逻辑，无需 SDL2）
add_executable(test_theme test_theme.cpp)
target_link_libraries(test_theme PRIVATE mylib_message)

# Window UI Controls Unit Test（纯逻辑，无需 SDL2）
# 测试 checkbox、progress_bar、dropdown、slider、scroll_list、layout 等控件
find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    add_executable(test_controls test_controls.cpp)
    target_link_libraries(test_controls PRIVATE mylib_message nlohmann_json::nlohmann_json)
else()
    add_executable(test_controls test_controls.cpp)
    target_link_libraries(test_controls PRIVATE mylib_message)
endif()

# Window UI Theme Demo（依赖 SDL2 后端）
if(SDL2_FOUND OR TARGET SDL2::SDL2)
    add_executable(test_theme_window test_theme_window.cpp)
    target_link_libraries(test_theme_window PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
    target_compile_definitions(test_theme_window PRIVATE MYLIB_UI_SDL2_ENABLED)
else()
    add_executable(test_theme_window test_theme_window.cpp)
    target_link_libraries(test_theme_window PRIVATE mylib_message)
endif()


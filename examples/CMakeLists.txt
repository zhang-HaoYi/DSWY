# 示例程序构建配置

# 查找所有可能需要的包（提前查找，供后续条件判断使用）
find_package(nlohmann_json QUIET)
find_package(httplib QUIET)
find_package(OpenCV QUIET)
find_package(OpenGL QUIET)
find_package(glfw3 QUIET)
find_package(SDL2 QUIET)
find_package(SDL2_image QUIET)
find_package(SDL2_ttf QUIET)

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

if(nlohmann_json_FOUND AND httplib_FOUND)
    add_executable(example_aria2 test_aria2.cpp)
    target_link_libraries(example_aria2 PRIVATE mylib_aria2)
    target_compile_definitions(example_aria2 PRIVATE MYLIB_ARIA2_DEPS_AVAILABLE)
else()
    add_executable(example_aria2 test_aria2.cpp)
    target_link_libraries(example_aria2 PRIVATE mylib_message)
endif()

# 统一AI测试程序（多模块结构，替换旧 ai_cli.cpp）
# 子命令: bench / train / gpu / yolov8 / chat
add_executable(ai_cli
    ai_cli/main.cpp
)
target_include_directories(ai_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ai_cli)
target_link_libraries(ai_cli PRIVATE mylib_AI mylib_ai_network mylib_argparse)

# Windows平台：避免 winsock.h/winsock2.h 冲突
if(WIN32)
    target_compile_definitions(ai_cli PRIVATE WIN32_LEAN_AND_MEAN)
endif()

# 启用 GPU 后端（如果依赖可用）
if(OpenGL_FOUND AND glfw3_FOUND)
    target_link_libraries(ai_cli PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ai_network_gpu>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
    )
    target_compile_definitions(ai_cli PRIVATE AI_GPU_ENABLED USE_GLFW)
    if(WIN32)
        target_link_libraries(ai_cli PRIVATE $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>)
    endif()
endif()

# 最简 network.h 编译测试
add_executable(test_net_minimal test_network_minimal.cpp)

# 训练调试测试
add_executable(test_train_debug test_train_debug.cpp)
target_link_libraries(test_train_debug PRIVATE mylib_ai_network mylib_message)
target_link_libraries(test_net_minimal PRIVATE mylib_ai_network mylib_message)
if(nlohmann_json_FOUND)
    target_compile_definitions(ai_cli PRIVATE AI_NETWORK_ENABLED)
endif()
if(httplib_FOUND)
    target_compile_definitions(ai_cli PRIVATE AI_CLIENT_ENABLED)
endif()

# 测试 CV_frame 模块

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

# 测试 VSCode 风格文本编辑器
add_executable(example_editor test_editor.cpp)
target_link_libraries(example_editor PRIVATE mylib_UI mylib_message)

# 测试 VSCode 风格文本编辑器窗口（完整窗口示例，支持多后端）

message(STATUS "SDL2_FOUND=${SDL2_FOUND}, SDL2_image_FOUND=${SDL2_image_FOUND}, SDL2_ttf_FOUND=${SDL2_ttf_FOUND}")

if(SDL2_FOUND AND SDL2_image_FOUND AND SDL2_ttf_FOUND)
    add_executable(example_editor_window test_editor_window.cpp)
    # 获取SDL2包含路径
    get_target_property(SDL2_INC SDL2::SDL2 INTERFACE_INCLUDE_DIRECTORIES)
    message(STATUS "SDL2包含路径: ${SDL2_INC}")
    if(SDL2_INC)
        target_include_directories(example_editor_window PRIVATE ${SDL2_INC})
    endif()
    target_link_libraries(example_editor_window PRIVATE 
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        mylib_UI
        mylib_message
        mylib_rhi
        SDL2::SDL2
        SDL2::SDL2main
        SDL2_image::SDL2_image
        SDL2_ttf::SDL2_ttf
    )
    target_compile_definitions(example_editor_window PRIVATE SDL2_BACKEND_ENABLED)
else()
    add_executable(example_editor_window test_editor_window.cpp)
    target_link_libraries(example_editor_window PRIVATE mylib_message)
endif()

# 测试 UI SDL2 后端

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

# YOLOv8 测试已合并到 ai_cli （旧文件 test_yolov8.cpp 已删除）

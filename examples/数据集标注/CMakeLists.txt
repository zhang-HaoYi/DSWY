# examples/数据集标注/CMakeLists.txt
# 数据集标注工具 —— WindowUI(SDL2) 图像目标检测标注软件
#
# 构建：cmake --build build --target dataset_annotator
# 运行：build/bin/<配置>/数据集标注/dataset_annotator.exe

set(ANNOTATOR_SOURCES
    src/main.cpp
    src/app.cpp
    src/canvas_view.cpp
    src/annotation.cpp
    src/assist_apply.cpp
    src/ai_assist.cpp
    src/dataset_io.cpp
    src/import.cpp
    src/export.cpp
    src/video_frame.cpp
)

add_executable(dataset_annotator ${ANNOTATOR_SOURCES})

target_include_directories(dataset_annotator PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(dataset_annotator PRIVATE
    dswy_ui_core
    dswy_file
    dswy_parser
    dswy_message
    # 模型辅助：AI 模块 neural_network v3 执行器（ONNX → IR → ExecPlan → Session）
    dswy_ai_neural_network
    dswy_ai_neural_network_v3
    dswy_ai_neural_network_v3_frontend
    dswy_ai_neural_network_v3_executor
    dswy_ai_neural_network_v3_processors
    dswy_runtime
)

if(MSVC)
    target_compile_options(dataset_annotator PRIVATE /bigobj)
endif()

# 视频帧解码底座：cv::VideoCapture（C4，不引 FFmpeg CLI）。
# OpenCV 可选：未找到时 video_frame.cpp 走无解码降级分支，标注软件其余功能不受影响。
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(dataset_annotator PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(dataset_annotator PRIVATE USE_OPENCV)
    message(STATUS "数据集标注: OpenCV ${OpenCV_VERSION} 已找到，视频帧真实解码已启用")
else()
    message(STATUS "数据集标注: OpenCV 未找到，视频帧走降级提示（不阻断）")
endif()

# 输出目录：项目约定 build/bin/<配置>/数据集标注/
set_target_properties(dataset_annotator PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/数据集标注"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/数据集标注"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/数据集标注"
)

# SDL2 后端：WHOLE_ARCHIVE 保证静态注册不被链接器丢弃（同 灵枢）
if(TARGET SDL2::SDL2)
    target_link_libraries(dataset_annotator PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_ui_sdl2>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_ui_rhi>
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2::SDL2main>,SDL2::SDL2main,>
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,>
    )
    target_compile_definitions(dataset_annotator PRIVATE MYLIB_UI_SDL2_ENABLED)
else()
    message(WARNING "未找到 SDL2::SDL2，跳过 数据集标注 示例构建（需要 vcpkg 安装 sdl2/sdl2-image/sdl2-ttf）")
endif()

# ---- MSVC 运行时 DLL 构建后自动复制 ----
if(MSVC)
    set(_RUNTIME_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake")
    add_custom_command(TARGET dataset_annotator POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:dataset_annotator>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${_RUNTIME_SCRIPT}"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()

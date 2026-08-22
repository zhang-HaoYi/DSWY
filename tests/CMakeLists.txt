# ==============================================================================
# Mylib 测试目录
# 使用 debug::test 框架统一运行，同时包含各模块独立测试程序
# ==============================================================================

# ------------------------------------------------------------------------------
# 依赖预查找（部分测试目标需要外部依赖才启用）
# ------------------------------------------------------------------------------
find_package(httplib QUIET)
find_package(nlohmann_json QUIET)
find_package(OpenCV QUIET)
find_package(OpenGL QUIET)
find_package(glfw3 QUIET)
find_package(SDL2 QUIET)

# ------------------------------------------------------------------------------
# 便捷函数：创建链接 mylib_debug_test 的可执行测试并注册到 CTest
# ------------------------------------------------------------------------------
function(debug_add_test TARGET_NAME)
    add_executable(${TARGET_NAME} ${ARGN})
    target_link_libraries(${TARGET_NAME} PRIVATE mylib_debug_test)
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# ------------------------------------------------------------------------------
# 框架自身示例测试
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_debug_test_sample
    SOURCES test_debug_test_sample.cpp
    DEPENDS debug_test
)
add_test(NAME test_debug_test_sample COMMAND test_debug_test_sample)

# ------------------------------------------------------------------------------
# 通用辅助：为简单模块测试创建目标并注册 CTest
# ------------------------------------------------------------------------------
function(mylib_add_simple_test TARGET_NAME)
    mylib_add_executable(
        NAME ${TARGET_NAME}
        SOURCES ${TARGET_NAME}.cpp
        DEPENDS ${ARGN}
    )
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# ------------------------------------------------------------------------------
# 基础模块测试
# ------------------------------------------------------------------------------
mylib_add_simple_test(test_message      message)
mylib_add_simple_test(test_message_fmt  message)
mylib_add_simple_test(test_id           id)
mylib_add_simple_test(test_file         file debug_test)
mylib_add_simple_test(test_thread       runtime)
mylib_add_simple_test(test_thread_pool  runtime)
mylib_add_simple_test(test_thread_pool_lightweight runtime debug_test)

# ------------------------------------------------------------------------------
# Runtime 模块测试
# ------------------------------------------------------------------------------
mylib_add_simple_test(test_memory_token    runtime_memory runtime debug_test)
mylib_add_simple_test(test_memory_allocator runtime_memory runtime debug_test)
mylib_add_simple_test(test_buffer_pool     runtime_memory runtime debug_test)
mylib_add_simple_test(test_arena           runtime_memory runtime debug_test)
mylib_add_simple_test(test_typed_pool      runtime_memory runtime debug_test)
mylib_add_simple_test(test_runtime         runtime debug_test)
mylib_add_simple_test(test_config       config)
mylib_add_simple_test(test_parser       parser debug_test)
mylib_add_simple_test(test_json_parser  parser debug_test)
if(MYLIB_PARSER_ENABLE_JS)
    target_link_libraries(test_parser PRIVATE qjs)
    target_link_directories(test_parser PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_json_parser PRIVATE qjs)
    target_link_directories(test_json_parser PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
endif()
mylib_add_simple_test(test_argparse     argparse debug_test)

# ------------------------------------------------------------------------------
# 通信/网络模块测试
# ------------------------------------------------------------------------------
mylib_add_simple_test(test_network        network)
mylib_add_simple_test(test_network_api    network)
mylib_add_simple_test(test_ssl_connect    network)
mylib_add_simple_test(test_communication  communication)
mylib_add_simple_test(test_adb            adb)
mylib_add_simple_test(test_python         python)
mylib_add_simple_test(test_ffmpeg         ffmpeg)
mylib_add_simple_test(test_ffmpeg_error   ffmpeg)
mylib_add_simple_test(test_docker_ipc     docker debug_test)

# httplib 对照测试（仅当依赖可用时编译）
if(httplib_FOUND)
    mylib_add_executable(
        NAME test_httplib_direct
        SOURCES test_httplib_direct.cpp
        EXTERNAL_DEPS httplib
    )
    target_compile_options(test_httplib_direct PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W3>)
    add_test(NAME test_httplib_direct COMMAND test_httplib_direct)
endif()

# aria2 测试（依赖可用时使用完整实现，否则使用降级实现）
if(nlohmann_json_FOUND AND httplib_FOUND)
    mylib_add_simple_test(test_aria2 aria2)
    target_compile_definitions(test_aria2 PRIVATE MYLIB_ARIA2_DEPS_AVAILABLE)
else()
    mylib_add_simple_test(test_aria2 message)
endif()

# ------------------------------------------------------------------------------
# AI / CV 模块测试
# ------------------------------------------------------------------------------
mylib_add_simple_test(test_ai_network     ai_network ai_network_gpu)
mylib_add_simple_test(test_network_minimal ai_network ai_network_gpu)
mylib_add_simple_test(test_train_debug    ai_network ai_network_gpu)
mylib_add_simple_test(test_image_hash     CV_frame id)

# 训练诊断：单图片单目标过拟合
mylib_add_executable(
    NAME test_train_diagnostic
    SOURCES test_train_diagnostic.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_train_diagnostic PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_train_diagnostic COMMAND test_train_diagnostic)

# NDJSON 训练集兼容功能测试（依赖 network 模块用于图像下载，parser 用于 JSON 解析，debug 用于崩溃捕获）
mylib_add_simple_test(test_ndjson         ai_network network parser debug_test)

# YOLOv8 GPU 训练完整测试（CPU/OpenGL/DirectX12 后端切换 + NDJSON 加载 + 损失曲线 + 可视化）
# 使用 debug::test 框架运行，崩溃时自动捕获堆栈调用信息
# 用法：test_yolov8 [ndjson_path]
#       test_yolov8 --debug_filter=yolov8_suite.cpu_train
mylib_add_executable(
    NAME test_yolov8
    SOURCES test_yolov8.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test network parser
)
target_link_libraries(test_yolov8 PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_yolov8 PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_yolov8 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_yolov8 PRIVATE USE_GLFW)
if(OpenCV_FOUND)
    target_link_libraries(test_yolov8 PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(test_yolov8 PRIVATE HAS_OPENCV)
endif()
add_test(NAME test_yolov8 COMMAND test_yolov8)

# YOLOv8 内存优化测试
mylib_add_executable(
    NAME test_yolov8_memory
    SOURCES test_yolov8_memory.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test network parser runtime_memory
)
target_link_libraries(test_yolov8_memory PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_yolov8_memory PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_yolov8_memory PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_yolov8_memory PRIVATE USE_GLFW)
if(OpenCV_FOUND)
    target_link_libraries(test_yolov8_memory PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(test_yolov8_memory PRIVATE HAS_OPENCV)
endif()
add_test(NAME test_yolov8_memory COMMAND test_yolov8_memory)

# 流式数据集测试
add_executable(test_streaming_dataset test_streaming_dataset.cpp)
target_link_libraries(test_streaming_dataset PRIVATE mylib_ai_network mylib_debug_test mylib_message mylib_parser)
target_include_directories(test_streaming_dataset PRIVATE ${CMAKE_SOURCE_DIR}/include)

# 复制 OpenCV DLL 到输出目录（运行时依赖）
if(OpenCV_FOUND AND WIN32)
    get_filename_component(_opencv_root "${OpenCV_DIR}/../.." ABSOLUTE)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_opencv_bin "${_opencv_root}/debug/bin")
    else()
        set(_opencv_bin "${_opencv_root}/bin")
    endif()
    if(EXISTS "${_opencv_bin}")
        file(GLOB _opencv_dlls "${_opencv_bin}/opencv_*.dll")
        foreach(_dll ${_opencv_dlls})
            add_custom_command(TARGET test_yolov8 POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:test_yolov8>"
            )
        endforeach()
    endif()
    # 同时复制 debug/bin 下的图像编解码依赖 DLL
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        foreach(_name libpng16d tiffd zlibd1)
            set(_p "${_opencv_root}/debug/bin/${_name}.dll")
            if(EXISTS "${_p}")
                add_custom_command(TARGET test_yolov8 POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_p}" "$<TARGET_FILE_DIR:test_yolov8>"
                )
            endif()
        endforeach()
    endif()
endif()

# GPU 反向传播正确性测试（RHI 多后端验证）
mylib_add_executable(
    NAME test_gpu_backward
    SOURCES test_gpu_backward.cpp
    DEPENDS ai_network ai_network_gpu rhi debug
)
target_link_libraries(test_gpu_backward PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_backward PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_backward PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gpu_backward PRIVATE USE_GLFW)
add_test(NAME test_gpu_backward COMMAND test_gpu_backward)

# GL 逐层一致性测试矩阵（最终验收：GL vs CPU 逐层数值对拍，替代 test_yolov8 作为最终验收）
mylib_add_executable(
    NAME test_gl_layer_consistency
    SOURCES test_gl_layer_consistency.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_gl_layer_consistency PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gl_layer_consistency PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gl_layer_consistency PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gl_layer_consistency PRIVATE USE_GLFW)
if(OpenCV_FOUND)
    target_link_libraries(test_gl_layer_consistency PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(test_gl_layer_consistency PRIVATE HAS_OPENCV)
endif()
add_test(NAME test_gl_layer_consistency COMMAND test_gl_layer_consistency)

# GL 命令批处理隔离测试（P0 排查：RHI 路径 begin_batch/end_batch_submit 批处理 vs 单算子路径行为差异）
mylib_add_executable(
    NAME test_gl_command_batch
    SOURCES test_gl_command_batch.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_gl_command_batch PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gl_command_batch PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gl_command_batch PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gl_command_batch PRIVATE USE_GLFW)
add_test(NAME test_gl_command_batch COMMAND test_gl_command_batch)

# RHI 显存缓冲池测试（Buffer池 + 延迟释放）
# 注：runtime 模块已有 test_buffer_pool 目标，本测试命名 test_rhi_buffer_pool
mylib_add_executable(
    NAME test_rhi_buffer_pool
    SOURCES test_rhi_buffer_pool.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_rhi_buffer_pool PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_rhi_buffer_pool PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_rhi_buffer_pool PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_rhi_buffer_pool PRIVATE USE_GLFW)
add_test(NAME test_rhi_buffer_pool COMMAND test_rhi_buffer_pool)

# GPU backward tiling测试（TDR防护验证）
mylib_add_executable(
    NAME test_gpu_backward_tiling
    SOURCES test_gpu_backward_tiling.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_gpu_backward_tiling PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
target_compile_options(test_gpu_backward_tiling PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gpu_backward_tiling PRIVATE USE_GLFW)
add_test(NAME test_gpu_backward_tiling COMMAND test_gpu_backward_tiling)

# Bias shader 隔离测试
mylib_add_executable(
    NAME test_bias_shader
    SOURCES test_bias_shader.cpp
    DEPENDS ai_network ai_network_gpu rhi debug
)
target_link_libraries(test_bias_shader PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_bias_shader PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_bias_shader PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_bias_shader PRIVATE USE_GLFW)
add_test(NAME test_bias_shader COMMAND test_bias_shader)

# 逐个着色器RHI管线验证测试
mylib_add_executable(
    NAME test_shader_individual
    SOURCES test_shader_individual.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_shader_individual PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
target_compile_options(test_shader_individual PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_shader_individual PRIVATE USE_GLFW)
add_test(NAME test_shader_individual COMMAND test_shader_individual)

# YOLOv8 backward_dag 反向传播 DAG 并行调度测试
mylib_add_executable(
    NAME test_yolov8_backward_dag
    SOURCES test_yolov8_backward_dag.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_yolov8_backward_dag PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_yolov8_backward_dag COMMAND test_yolov8_backward_dag)

# CIoU loss 梯度数值检验（finite difference 验证）
mylib_add_executable(
    NAME test_ciou_gradient
    SOURCES test_ciou_gradient.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_ciou_gradient PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_ciou_gradient COMMAND test_ciou_gradient)

# YOLOv8 反向传播轻量验证（真实 YAML + 小输入，快速验证权重更新）
mylib_add_executable(
    NAME test_yolov8_backward_check
    SOURCES test_yolov8_backward_check.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_yolov8_backward_check PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_yolov8_backward_check COMMAND test_yolov8_backward_check)

# YOLOv8 weight_update_dag 权重更新 DAG 并行调度测试
mylib_add_executable(
    NAME test_yolov8_weight_update_dag
    SOURCES test_yolov8_weight_update_dag.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_yolov8_weight_update_dag PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_yolov8_weight_update_dag COMMAND test_yolov8_weight_update_dag)

# 模型保存格式独立测试（YAML加载 + .pt/.json保存验证）
mylib_add_executable(
    NAME test_model_save
    SOURCES test_model_save.cpp
    DEPENDS ai_network ai_network_gpu debug_test network parser
)
target_compile_options(test_model_save PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_model_save COMMAND test_model_save)

# YOLOv8 yaml scales 变体加载与算子构建验证
mylib_add_executable(
    NAME test_yolov8_variant
    SOURCES test_yolov8_variant.cpp
    DEPENDS ai_network ai_network_gpu debug_test network parser
)
target_compile_options(test_yolov8_variant PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_yolov8_variant COMMAND test_yolov8_variant)

# GPU 后端完整功能测试（RHI 多后端验证，使用 debug::test 框架）
mylib_add_executable(
    NAME test_all_gpu
    SOURCES test_all_gpu.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_all_gpu PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_all_gpu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_all_gpu PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_all_gpu PRIVATE USE_GLFW)
add_test(NAME test_all_gpu COMMAND test_all_gpu)

# GPU 数据流转测试（GL加速链：前向CPU + 后向GPU）
mylib_add_executable(
    NAME test_gpu_data_flow
    SOURCES test_gpu_data_flow.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test network parser
)
target_link_libraries(test_gpu_data_flow PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_data_flow PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_data_flow PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gpu_data_flow PRIVATE USE_GLFW)
if(OpenCV_FOUND)
    target_link_libraries(test_gpu_data_flow PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(test_gpu_data_flow PRIVATE HAS_OPENCV)
endif()
add_test(NAME test_gpu_data_flow COMMAND test_gpu_data_flow)

# GPU 前向传播验证测试（GPU vs CPU 数值对比）
mylib_add_executable(
    NAME test_gpu_forward
    SOURCES test_gpu_forward.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_gpu_forward PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_forward PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_forward PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gpu_forward PRIVATE USE_GLFW)
add_test(NAME test_gpu_forward COMMAND test_gpu_forward)

# GPU+SPPF 冲突隔离测试
mylib_add_executable(
    NAME test_gpu_sppf_conflict
    SOURCES test_gpu_sppf_conflict.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test
)
target_link_libraries(test_gpu_sppf_conflict PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_gpu_sppf_conflict PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_gpu_sppf_conflict PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gpu_sppf_conflict PRIVATE USE_GLFW)
add_test(NAME test_gpu_sppf_conflict COMMAND test_gpu_sppf_conflict)

# CV_frame 测试（OpenCV 可用时启用真实功能，否则降级）
if(OpenCV_FOUND)
    mylib_add_simple_test(test_CV_frame CV_frame)
    target_compile_definitions(test_CV_frame PRIVATE CV_FRAME_ENABLED)
else()
    mylib_add_simple_test(test_CV_frame message)
endif()

# CV_frame GPU 后端测试
if(OpenCV_FOUND AND OpenGL_FOUND AND glfw3_FOUND)
    mylib_add_executable(
        NAME test_cv_frame_gpu
        SOURCES test_cv_frame_gpu.cpp
        DEPENDS CV_frame
    )
    target_link_libraries(test_cv_frame_gpu PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_cv_frame_gpu>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
        ${OpenCV_LIBS}
    )
    target_compile_definitions(test_cv_frame_gpu PRIVATE
        CV_FRAME_GPU_ENABLED
        CV_FRAME_GPU_COMPILATION
        USE_GLFW
    )
    add_test(NAME test_cv_frame_gpu COMMAND test_cv_frame_gpu)
else()
    mylib_add_simple_test(test_cv_frame_gpu message)
endif()

# ------------------------------------------------------------------------------
# RHI / WebUI 模块测试
# ------------------------------------------------------------------------------
mylib_add_simple_test(test_rhi              rhi)
mylib_add_simple_test(test_resource_manager rhi)
mylib_add_simple_test(test_webui_types      rhi)
mylib_add_simple_test(test_webui_buffer     rhi)
mylib_add_simple_test(test_webui_texture    rhi)
mylib_add_simple_test(test_webui_device     rhi)
mylib_add_simple_test(test_http_server      rhi)
mylib_add_simple_test(test_websocket_server rhi)
mylib_add_simple_test(test_command_queue    rhi)
mylib_add_simple_test(test_command_bridge   rhi)

# RHI WebUI 后端可视化测试
mylib_add_executable(
    NAME test_rhi_web
    SOURCES test_rhi_web.cpp
    DEPENDS rhi message
)
target_include_directories(test_rhi_web PRIVATE ${CMAKE_SOURCE_DIR}/include)
add_test(NAME test_rhi_web COMMAND test_rhi_web)

# RHI DirectX12 后端（Windows 专用）
if(WIN32)
    mylib_add_simple_test(test_rhi_dx12 rhi_dx12 debug_test)
endif()

# RHI OpenGL 后端
if(OpenGL_FOUND AND glfw3_FOUND)
    mylib_add_simple_test(test_rhi_opengl rhi_opengl)
else()
    mylib_add_simple_test(test_rhi_opengl message)
endif()

# ------------------------------------------------------------------------------
# UI 模块测试
# ------------------------------------------------------------------------------
# 终端 UI 测试
mylib_add_simple_test(test_terminal_ui debug_test message)

# 测试报告生成器测试
mylib_add_executable(
    NAME test_report_generator
    SOURCES test_report_generator.cpp
    DEPENDS debug_test
)
add_test(NAME test_report_generator COMMAND test_report_generator)

# 终端 UI 控件测试（重构后使用 debug::test 框架）
mylib_add_simple_test(test_terminal_spinner  debug_test message)
mylib_add_simple_test(test_terminal_list_view  debug_test message)
mylib_add_simple_test(test_terminal_tree_view  debug_test message)

# 统一控件树（控件文本）模块测试
mylib_add_executable(
    NAME test_ui_widget_tree
    SOURCES test_ui_widget_tree.cpp
    DEPENDS ui_core debug_test
)
add_test(NAME test_ui_widget_tree COMMAND test_ui_widget_tree)

# 终端 UI HTML 控件文本解析测试
mylib_add_executable(
    NAME test_terminal_html
    SOURCES test_terminal_html.cpp
    DEPENDS ui_core message debug_test
)
add_test(NAME test_terminal_html COMMAND test_terminal_html)

# 终端 UI HTML 控件文本解析 —— 可视化（文本快照）验证
mylib_add_executable(
    NAME test_terminal_html_visual
    SOURCES test_terminal_html_visual.cpp
    DEPENDS ui_core message debug_test
)
add_test(NAME test_terminal_html_visual COMMAND test_terminal_html_visual)

# 主题切换与动画兼容性测试
mylib_add_executable(
    NAME test_theme_animation
    SOURCES test_theme_animation.cpp
    DEPENDS ui_core debug_test
)
add_test(NAME test_theme_animation COMMAND test_theme_animation)

# Window UI 统一流式测试程序
mylib_add_executable(
    NAME test_window_ui
    SOURCES test_window_ui.cpp
    DEPENDS ui_core message
)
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
add_test(NAME test_window_ui COMMAND test_window_ui)

# Dock 停靠系统测试
mylib_add_executable(
    NAME test_dock_system
    SOURCES test_dock_system.cpp
    DEPENDS ui_core message debug_test
)
add_test(NAME test_dock_system COMMAND test_dock_system)

# Window UI HTML 文本化布局保存/加载器测试
mylib_add_executable(
    NAME test_ui_html_layout
    SOURCES test_ui_html_layout.cpp
    DEPENDS ui_core debug_test
)
add_test(NAME test_ui_html_layout COMMAND test_ui_html_layout)

# Window UI HTML 布局可视化测试（默认命令行，--visual 打开真实窗口）
mylib_add_executable(
    NAME test_ui_html_visual
    SOURCES test_ui_html_visual.cpp
    DEPENDS ui_core debug_test
)
if(TARGET mylib_ui_sdl2)
    target_link_libraries(test_ui_html_visual PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
    )
endif()
add_test(NAME test_ui_html_visual COMMAND test_ui_html_visual)

# ------------------------------------------------------------------------------
# message 进阶测试
# ------------------------------------------------------------------------------
if(TARGET mylib_message_node)
    mylib_add_simple_test(test_message_node message_node)

    mylib_add_executable(
        NAME test_message_bus
        SOURCES test_message_bus.cpp
        DEPENDS message_node
    )
    add_test(NAME test_message_bus COMMAND test_message_bus)
endif()

mylib_add_executable(
    NAME test_message_comprehensive
    SOURCES test_message_comprehensive.cpp
    DEPENDS message
)
target_compile_options(test_message_comprehensive PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
if(TARGET mylib_message_node)
    target_link_libraries(test_message_comprehensive PRIVATE mylib_message_node)
    target_compile_definitions(test_message_comprehensive PRIVATE MYLIB_NODE_ENABLED)
endif()
add_test(NAME test_message_comprehensive COMMAND test_message_comprehensive)

# ------------------------------------------------------------------------------
# Whisper 测试（仅当 mylib_whisper 目标存在时构建，并复制运行时资源）
# ------------------------------------------------------------------------------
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

# ------------------------------------------------------------------------------
# 无特殊依赖的独立测试
# ------------------------------------------------------------------------------
mylib_add_executable(NAME test_simple SOURCES test_simple.cpp)
add_test(NAME test_simple COMMAND test_simple)

mylib_add_executable(NAME test_concept_api SOURCES test_concept_api.cpp)
add_test(NAME test_concept_api COMMAND test_concept_api)

# ------------------------------------------------------------------------------
# my-cloud 私有云系统测试（源文件位于 examples/my-cloud/src）
# ------------------------------------------------------------------------------
set(MYCLOUD_DIR "${CMAKE_SOURCE_DIR}/examples/my-cloud")
set(MYCLOUD_INCLUDE_DIRS
    ${MYCLOUD_DIR}/include
    ${MYCLOUD_DIR}/src
)
set(MYCLOUD_CLIENT_UI_SRC
    ${MYCLOUD_DIR}/src/client/ui/main_window.cpp
    ${MYCLOUD_DIR}/src/client/ui/file_list_widget.cpp
)
set(MYCLOUD_CLIENT_NETWORK_SRC
    ${MYCLOUD_DIR}/src/client/network/api_client.cpp
)
set(MYCLOUD_SERVER_API_SRC
    ${MYCLOUD_DIR}/src/server/api/api_server.cpp
)
set(MYCLOUD_SERVER_STORAGE_SRC
    ${MYCLOUD_DIR}/src/server/storage/storage_manager.cpp
)
set(MYCLOUD_SERVER_DATABASE_SRC
    ${MYCLOUD_DIR}/src/server/database/database.cpp
)

# my-cloud 通用 UI 后端链接辅助
function(_mycloud_link_ui_backend TARGET_NAME)
    if(SDL2_FOUND OR TARGET SDL2::SDL2)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        )
        target_compile_definitions(${TARGET_NAME} PRIVATE MYLIB_UI_SDL2_ENABLED)
    elseif(TARGET mylib_ui_rhi)
        target_link_libraries(${TARGET_NAME} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        )
        target_compile_definitions(${TARGET_NAME} PRIVATE MYLIB_UI_RHI_ENABLED)
    endif()
endfunction()

# 集成测试
mylib_add_executable(
    NAME test_integration
    SOURCES test_integration.cpp
        ${MYCLOUD_CLIENT_UI_SRC}
        ${MYCLOUD_CLIENT_NETWORK_SRC}
        ${MYCLOUD_SERVER_API_SRC}
        ${MYCLOUD_SERVER_STORAGE_SRC}
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS ui_core message file network config id rhi rhi_opengl
)
target_include_directories(test_integration PRIVATE ${MYCLOUD_INCLUDE_DIRS})
_mycloud_link_ui_backend(test_integration)
add_test(NAME test_integration COMMAND test_integration)

# UI 初始化测试
mylib_add_executable(
    NAME test_ui_init
    SOURCES test_ui_init.cpp
    DEPENDS ui_core message
)
target_include_directories(test_ui_init PRIVATE ${MYCLOUD_INCLUDE_DIRS})
_mycloud_link_ui_backend(test_ui_init)
add_test(NAME test_ui_init COMMAND test_ui_init)

# API 服务器测试
mylib_add_executable(
    NAME test_api
    SOURCES test_api.cpp
        ${MYCLOUD_SERVER_API_SRC}
        ${MYCLOUD_SERVER_STORAGE_SRC}
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS network file config message runtime id rhi
)
target_include_directories(test_api PRIVATE ${MYCLOUD_INCLUDE_DIRS})
add_test(NAME test_api COMMAND test_api)

# 客户端网络测试
mylib_add_executable(
    NAME test_client_network
    SOURCES test_client_network.cpp
        ${MYCLOUD_CLIENT_NETWORK_SRC}
    DEPENDS network message config
)
target_include_directories(test_client_network PRIVATE ${MYCLOUD_INCLUDE_DIRS})
add_test(NAME test_client_network COMMAND test_client_network)

# 客户端 UI 测试
mylib_add_executable(
    NAME test_client_ui
    SOURCES test_client_ui.cpp
        ${MYCLOUD_CLIENT_UI_SRC}
        ${MYCLOUD_CLIENT_NETWORK_SRC}
    DEPENDS ui_core message file config id
)
target_include_directories(test_client_ui PRIVATE ${MYCLOUD_INCLUDE_DIRS})
_mycloud_link_ui_backend(test_client_ui)
add_test(NAME test_client_ui COMMAND test_client_ui)

# 数据库测试
mylib_add_executable(
    NAME test_database
    SOURCES test_database.cpp
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS message runtime
)
target_include_directories(test_database PRIVATE ${MYCLOUD_INCLUDE_DIRS})
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(test_database PRIVATE nlohmann_json::nlohmann_json)
endif()
add_test(NAME test_database COMMAND test_database)

# 存储管理测试
mylib_add_executable(
    NAME test_storage
    SOURCES test_storage.cpp
        ${MYCLOUD_SERVER_STORAGE_SRC}
        ${MYCLOUD_SERVER_DATABASE_SRC}
    DEPENDS file message runtime config
)
target_include_directories(test_storage PRIVATE ${MYCLOUD_INCLUDE_DIRS})
add_test(NAME test_storage COMMAND test_storage)

# JS 引擎测试（条件编译）
if(MYLIB_PARSER_ENABLE_JS)
    mylib_add_executable(
        NAME test_js_engine
        SOURCES test_js_engine.cpp
        DEPENDS parser debug_test
    )
    target_link_directories(test_js_engine PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_js_engine PRIVATE qjs)
    add_test(NAME test_js_engine COMMAND test_js_engine)

    # HTML + JS 动画绑定测试
    mylib_add_executable(
        NAME test_ui_html_js_animation
        SOURCES test_ui_html_js_animation.cpp
        DEPENDS parser ui_core debug_test
    )
    if(TARGET mylib_ui_sdl2)
        target_link_libraries(test_ui_html_js_animation PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        )
    endif()
    target_link_directories(test_ui_html_js_animation PRIVATE "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib")
    target_link_libraries(test_ui_html_js_animation PRIVATE qjs)
    add_test(NAME test_ui_html_js_animation COMMAND test_ui_html_js_animation)
endif()

# AI调度器测试
mylib_add_executable(
    NAME test_scheduler
    SOURCES test_scheduler.cpp
    DEPENDS ai_network runtime
)

# DAG调度器测试
mylib_add_executable(
    NAME test_dag_scheduler
    SOURCES test_dag_scheduler.cpp
    DEPENDS ai_network runtime debug_test
)

# DAG调度器优先级增强测试
mylib_add_executable(
    NAME test_dag_priority_scheduling
    SOURCES test_dag_priority_scheduling.cpp
    DEPENDS ai_network runtime debug_test
)

# DAG 动态切片优化测试（batch 感知 + 实时负载微调）
mylib_add_executable(
    NAME test_dag_adaptive_slicing
    SOURCES test_dag_adaptive_slicing.cpp
    DEPENDS ai_network runtime debug_test
)
add_test(NAME test_dag_adaptive_slicing COMMAND test_dag_adaptive_slicing)

# forward_batch_slice 单元测试
mylib_add_executable(
    NAME test_batch_slice
    SOURCES test_batch_slice.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
add_test(NAME test_batch_slice COMMAND test_batch_slice)

# register_dag_forward prepare_fn+subtask_fn 模式测试
mylib_add_executable(
    NAME test_yolov8_register_subtask
    SOURCES test_yolov8_register_subtask.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
add_test(NAME test_yolov8_register_subtask COMMAND test_yolov8_register_subtask)

# forward_blocked 缓存分块单元测试
mylib_add_executable(
    NAME test_conv_cache_blocking
    SOURCES test_conv_cache_blocking.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
add_test(NAME test_conv_cache_blocking COMMAND test_conv_cache_blocking)

# 权重CNHW转置单元测试
mylib_add_executable(
    NAME test_conv_weight_reorder
    SOURCES test_conv_weight_reorder.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
add_test(NAME test_conv_weight_reorder COMMAND test_conv_weight_reorder)

# C2f backward 数值梯度验证
mylib_add_executable(
    NAME test_c2f_backward
    SOURCES test_c2f_backward.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_c2f_backward PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_c2f_backward COMMAND test_c2f_backward)

# Conv2d backward 数值梯度验证
mylib_add_executable(
    NAME test_conv_backward
    SOURCES test_conv_backward.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_conv_backward PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_conv_backward COMMAND test_conv_backward)

# 简单 conv2d backward 数值梯度验证（无激活函数）
mylib_add_executable(
    NAME test_conv_simple
    SOURCES test_conv_simple.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_conv_simple PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_conv_simple COMMAND test_conv_simple)

# Conv backward full_output 诊断
mylib_add_executable(
    NAME test_conv_debug
    SOURCES test_conv_debug.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_conv_debug PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_conv_debug COMMAND test_conv_debug)

# Conv backward full_output 诊断 v2
mylib_add_executable(
    NAME test_conv_debug2
    SOURCES test_conv_debug2.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_conv_debug2 PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_conv_debug2 COMMAND test_conv_debug2)

# 单步训练验证
mylib_add_executable(
    NAME test_one_step_train
    SOURCES test_one_step_train.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_one_step_train PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_one_step_train COMMAND test_one_step_train)

# YOLOv8 最小化子图（Conv->C2f->Detect）端到端数值梯度检验
mylib_add_executable(
    NAME test_minimal_yolov8_gradient
    SOURCES test_minimal_yolov8_gradient.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_minimal_yolov8_gradient PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_minimal_yolov8_gradient COMMAND test_minimal_yolov8_gradient)

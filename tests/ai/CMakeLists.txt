# ==============================================================================
# AI 模块测试
# 覆盖：AI 网络、GPU/OpenGL/DX12 加速、卷积、YOLOv8、训练、DAG 调度、模型保存
#
# 编译方式：
#   # 一键编译本目录全部测试
#   cmake --build build --target test_ai
#   # 按测试名称选择性编译单个测试
#   cmake --build build --target test_yolov8
#
# 可执行程序统一输出至 build/tests/<构建类型>/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/ai
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ai")

# ------------------------------------------------------------------------------
# 交互式 demo 子目录（YOLOv8 视频实时检测）
# ------------------------------------------------------------------------------
add_subdirectory(demo)

# ------------------------------------------------------------------------------
# 工具执行器测试
# ------------------------------------------------------------------------------
add_subdirectory(tool)

# ------------------------------------------------------------------------------
# 智能体框架测试（AI::agent：上下文装配 / 输出解析 / 自流转轮转引擎）
# ------------------------------------------------------------------------------
add_subdirectory(agent)

# ------------------------------------------------------------------------------
# 新模块：Neural Network 核心接口测试
# ------------------------------------------------------------------------------
add_subdirectory(neural_network)

# ------------------------------------------------------------------------------
# AI 网络基础测试
# ------------------------------------------------------------------------------
mylib_add_simple_test(test_ai_network     ai_network ai_network_gpu)
mylib_add_simple_test(test_network_minimal ai_network ai_network_gpu)
mylib_add_simple_test(test_train_debug    ai_network ai_network_gpu)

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

# 流式数据集测试
add_executable(test_streaming_dataset test_streaming_dataset.cpp)
target_link_libraries(test_streaming_dataset PRIVATE mylib_ai_network mylib_debug_test mylib_message mylib_parser)
target_include_directories(test_streaming_dataset PRIVATE ${CMAKE_SOURCE_DIR}/include)

# ------------------------------------------------------------------------------
# YOLOv8 训练完整测试（GPU 多后端）
# ------------------------------------------------------------------------------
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

# ------------------------------------------------------------------------------
# GPU / GL 加速链路测试（RHI 多后端）
# ------------------------------------------------------------------------------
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
# T10.4：补 DX12 WHOLE_ARCHIVE 链接（与其他 test_gpu_* 同配方）。
# 缺这一段时 Release 链接报 LNK2001：`rhi::directx12::register_backend` 未解析
# （mylib_rhi_opengl/vulkan/ai_network_gpu 都引用该注册入口，G4/R10 的 WHOLE_ARCHIVE 拉注册）。
if(WIN32)
    target_link_libraries(test_gpu_backward_tiling PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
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

# ------------------------------------------------------------------------------
# YOLOv8 多图 batch>1 前向对拍插桩（定位 NaN/布局错位）
# 对比"一次性 batch=N 前向"与"逐张 batch=1 前向"的 detect 输出
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_yolov8_batch_nan
    SOURCES test_yolov8_batch_nan.cpp
    DEPENDS ai_network ai_network_gpu rhi debug_test network parser
)
target_link_libraries(test_yolov8_batch_nan PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_yolov8_batch_nan PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_yolov8_batch_nan PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_yolov8_batch_nan PRIVATE USE_GLFW)
add_test(NAME test_yolov8_batch_nan COMMAND test_yolov8_batch_nan)

# YOLOv8 back endd 反向传播 DAG 并行调度测试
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

# YOLOv8 register_dag_forward prepare_fn+subtask_fn 模式测试
mylib_add_executable(
    NAME test_yolov8_register_subtask
    SOURCES test_yolov8_register_subtask.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
add_test(NAME test_yolov8_register_subtask COMMAND test_yolov8_register_subtask)

# YOLOv8 最小化子图（Conv->C2f->Detect）端到端数值梯度检验
mylib_add_executable(
    NAME test_minimal_yolov8_gradient
    SOURCES test_minimal_yolov8_gradient.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_minimal_yolov8_gradient PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_minimal_yolov8_gradient COMMAND test_minimal_yolov8_gradient)

# YOLOv8 yaml scales 变体加载与算子构建验证
mylib_add_executable(
    NAME test_yolov8_variant
    SOURCES test_yolov8_variant.cpp
    DEPENDS ai_network ai_network_gpu debug_test network parser
)
target_compile_options(test_yolov8_variant PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_yolov8_variant COMMAND test_yolov8_variant)

# 模型保存格式独立测试（YAML加载 + .pt/.json保存验证）
mylib_add_executable(
    NAME test_model_save
    SOURCES test_model_save.cpp
    DEPENDS ai_network ai_network_gpu debug_test network parser
)
target_compile_options(test_model_save PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_model_save COMMAND test_model_save)

# ------------------------------------------------------------------------------
# 黑盒推理框架测试（统一入口 from().run() + 类型安全结果 + 设备/注册表）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_inference_framework
    SOURCES test_inference_framework.cpp
    DEPENDS ai_network ai_network_gpu debug_test network parser
)
target_compile_options(test_inference_framework PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_inference_framework COMMAND test_inference_framework)

# ------------------------------------------------------------------------------
# 卷积反向传播 / 数值梯度测试
# ------------------------------------------------------------------------------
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

# ------------------------------------------------------------------------------
# 训练 / 调度 / DAG 测试
# ------------------------------------------------------------------------------
# 单步训练验证
mylib_add_executable(
    NAME test_one_step_train
    SOURCES test_one_step_train.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
target_compile_options(test_one_step_train PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
add_test(NAME test_one_step_train COMMAND test_one_step_train)

# forward_batch_slice 单元测试
mylib_add_executable(
    NAME test_batch_slice
    SOURCES test_batch_slice.cpp
    DEPENDS ai_network ai_network_gpu debug_test
)
add_test(NAME test_batch_slice COMMAND test_batch_slice)

# Conv2d backward batch>1 切分一致性测试（GPU batch split vs CPU reference）
mylib_add_executable(
    NAME test_backward_batch_split
    SOURCES test_backward_batch_split.cpp
    DEPENDS ai_network ai_network_gpu rhi debug
)
target_link_libraries(test_backward_batch_split PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(test_backward_batch_split PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
target_compile_options(test_backward_batch_split PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_backward_batch_split PRIVATE USE_GLFW)
add_test(NAME test_backward_batch_split COMMAND test_backward_batch_split)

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

# ------------------------------------------------------------------------------
# test_ai 聚合目标：一键编译本目录全部测试
# ------------------------------------------------------------------------------
add_custom_target(test_ai DEPENDS
    test_ai_network
    test_network_minimal
    test_train_debug
    test_train_diagnostic
    test_ndjson
    test_streaming_dataset
    test_yolov8
    test_yolov8_memory
    test_yolov8_batch_nan
    test_yolov8_backward_dag
    test_yolov8_backward_check
    test_yolov8_weight_update_dag
    test_yolov8_register_subtask
    test_yolov8_variant
    test_minimal_yolov8_gradient
    test_model_save
    test_inference_framework
    test_gpu_backward
    test_gpu_backward_tiling
    test_gpu_data_flow
    test_gpu_forward
    test_gpu_sppf_conflict
    test_gl_layer_consistency
    test_gl_command_batch
    test_shader_individual
    test_bias_shader
    test_rhi_buffer_pool
    test_all_gpu
    test_c2f_backward
    test_conv_backward
    test_conv_simple
    test_conv_debug
    test_conv_debug2
    test_conv_cache_blocking
    test_conv_weight_reorder
    test_batch_slice
    test_backward_batch_split
    test_one_step_train
    test_ciou_gradient
    test_scheduler
    test_dag_scheduler
    test_dag_priority_scheduling
    test_dag_adaptive_slicing
    test_gpu_channel_slice
    test_gpu_elementwise_add
    test_gpu_backward_tensor
    test_gpu_c2f
    test_gpu_sppf
)

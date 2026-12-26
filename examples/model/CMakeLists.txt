# examples/model/CMakeLists.txt
# model —— 交互式训练 + 实时推理单 exe（原 examples/yolov8_demo 两巨石文件的拆分整合）

cmake_minimum_required(VERSION 3.20)
project(model VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(model
    main.cpp
    app_config.cpp
    log_sink.cpp
    cli/command_parser.cpp
    ui/main_menu.cpp
    ui/ui_session.cpp
    ui/log_screen.cpp
    ui/train_menu.cpp
    ui/train_config_menu.cpp
    ui/run_menu.cpp
    train/train_common.cpp
    train/start_training.cpp
    run/run_common.cpp
    run/inference_v1v2.cpp
    run/inference_v3_stage.cpp
    run/inference_v3_run.cpp
    run/start_inference.cpp
    # T4：v1 pose 拒绝判定 / 黑盒层绘制数据与样式 / 类条目槽位 pose spec
    pose_model_detect.cpp
    run/outcome_data.cpp
    run/visual_style.cpp
    run/pose_spec_from_entries.cpp
)

target_include_directories(model PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接面 = 原 yolov8_train 与 run_yolov8 两目标的并集
target_link_libraries(model PRIVATE
    mylib_message
    mylib_ui_terminal
    mylib_ai_neural_network
    mylib_runtime
)
# WHOLE_ARCHIVE 确保 RHI 后端静态注册
target_link_libraries(model PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(model PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()
# 相机采集/枚举（CV 模块含 OpenCV、MF 预筛等平台依赖）
target_link_libraries(model PRIVATE mylib_CV)
# 实时截图流：六 scheme 统一入口（聚合 cv_screenshot + rhi_hook，经 hook 覆盖工厂分派）
# WHOLE_ARCHIVE 确保 rhi present 钩子后端静态注册符号不被裁剪（参照 rhi 后端先例）
target_link_libraries(model PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_cv_screenshot_hook>
)
# V3 引擎：前端 / 编译 / 执行器 / 后处理
target_link_libraries(model PRIVATE
    mylib_ai_neural_network_v3
    mylib_ai_neural_network_v3_frontend
    mylib_ai_neural_network_v3_executor
    mylib_ai_neural_network_v3_processors
)

if(MSVC)
    target_compile_options(model PRIVATE /bigobj)
endif()

# 输出目录：bin/<配置>/model/（STANDARDS §5）
set_target_properties(model PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/model"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/model"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/model"
)

# 复制 res/ 资源到输出目录（与可执行文件同级，保持 get_resource_path / ModelManager 契约）
add_custom_command(TARGET model POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:model>/res/datasets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:model>/res/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/datasets"
        "$<TARGET_FILE_DIR:model>/res/datasets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/models"
        "$<TARGET_FILE_DIR:model>/res/models"
    COMMENT "复制 model 资源文件到输出目录"
)

# [T5-B] v3 训练体接线（训练引擎 v1|v3 选择）——末尾纯追加：
# 只追加源文件与链接面，不改上方源列表、链接面与既有 target 属性
target_sources(model PRIVATE train/train_v3.cpp)
target_link_libraries(model PRIVATE mylib_ai_neural_network_v3_train)

# [T5-C] v3 推理入口判定（ONNX 优先 + 受控回退）——末尾纯追加：
# 判定逻辑单列一个 TU，供 inference_v3_run.cpp 真实调用；探针可单编译该 TU 取得同一实现
target_sources(model PRIVATE run/v3_entry_decision.cpp)

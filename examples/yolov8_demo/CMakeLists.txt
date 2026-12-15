# examples/yolov8_demo/CMakeLists.txt
# YOLOv8 交互式训练程序 + 实时推理演示程序

cmake_minimum_required(VERSION 3.20)
project(yolov8_train VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 公共链接依赖（训练与推理两个目标共用）
set(YOLOV8_DEMO_COMMON_LIBS
    mylib_message
    mylib_ui_terminal
    mylib_ai_neural_network
    mylib_runtime
)

# 公共 RHI 后端链接（WHOLE_ARCHIVE 确保静态注册）
function(yolov8_demo_link_common target)
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
    )
    target_link_libraries(${target} PRIVATE ${YOLOV8_DEMO_COMMON_LIBS})
    target_link_libraries(${target} PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
    )
    if(WIN32)
        target_link_libraries(${target} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
        )
    endif()
    if(MSVC)
        target_compile_options(${target} PRIVATE /bigobj)
    endif()
    # 输出目录：bin/<配置>/yolov8_demo/
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/yolov8_demo"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/yolov8_demo"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/yolov8_demo"
    )
endfunction()

# ── 训练程序 ──
add_executable(yolov8_train train_yolov8.cpp)
yolov8_demo_link_common(yolov8_train)

# ── 实时推理演示程序 ──
add_executable(run_yolov8 run_yolov8.cpp)
yolov8_demo_link_common(run_yolov8)
# 相机采集/枚举（CV 模块含 OpenCV、MF 预筛等平台依赖）
target_link_libraries(run_yolov8 PRIVATE mylib_CV)
# [T11] V3 引擎（demo V3 分支）：前端 / 编译 / 执行器 / 后处理。均为独立静态库，
# 不改变 run_yolov8 既有链接面（只追加）。
target_link_libraries(run_yolov8 PRIVATE
    mylib_ai_neural_network_v3
    mylib_ai_neural_network_v3_frontend
    mylib_ai_neural_network_v3_executor
    mylib_ai_neural_network_v3_processors
)

# 复制 res/ 资源文件到输出目录（与可执行文件同级，训练与推理两个目标共用）
add_custom_command(TARGET yolov8_train POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:yolov8_train>/res/datasets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:yolov8_train>/res/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/datasets"
        "$<TARGET_FILE_DIR:yolov8_train>/res/datasets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/models"
        "$<TARGET_FILE_DIR:yolov8_train>/res/models"
    COMMENT "复制 yolov8_demo 资源文件到输出目录"
)

add_custom_command(TARGET run_yolov8 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:run_yolov8>/res/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/models"
        "$<TARGET_FILE_DIR:run_yolov8>/res/models"
    COMMENT "复制 yolov8_demo 模型资源到输出目录"
)

# ── [T12-A] 端到端分段计时探针（专用 target，缺省不构建）─────────────────────
# 方案：docs/compose/plans/2026-12-05-t12-real-e2e-profile.md。
# 同一份 run_yolov8.cpp，只多一个编译期定义 MYLIB_V3_E2E_PROFILE=1 ⇒ 计时宏展开为
# 真实计时（CSV 落盘），而上面已发布的 run_yolov8 **一字未改**：默认产物行为与改动前
# 逐字一致（C2 要求默认 Release 产物零符号零字符串，故不能把宏开在 run_yolov8 上）。
# EXCLUDE_FROM_ALL ⇒ 全量构建（ALL）不会产出它，只有显式
#   cmake --build build --config Release --target run_yolov8_e2e --parallel 1
# 才会编译。输出与 run_yolov8 同目录，资源复制照做（探针要自己找 res/models）。
add_executable(run_yolov8_e2e EXCLUDE_FROM_ALL run_yolov8.cpp)
yolov8_demo_link_common(run_yolov8_e2e)
target_link_libraries(run_yolov8_e2e PRIVATE mylib_CV)
target_link_libraries(run_yolov8_e2e PRIVATE
    mylib_ai_neural_network_v3
    mylib_ai_neural_network_v3_frontend
    mylib_ai_neural_network_v3_executor
    mylib_ai_neural_network_v3_processors
)
target_compile_definitions(run_yolov8_e2e PRIVATE MYLIB_V3_E2E_PROFILE=1)
add_custom_command(TARGET run_yolov8_e2e POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:run_yolov8_e2e>/res/models"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/models"
        "$<TARGET_FILE_DIR:run_yolov8_e2e>/res/models"
    COMMENT "复制 yolov8_demo 模型资源到探针输出目录"
)

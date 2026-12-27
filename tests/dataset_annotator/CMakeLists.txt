# ==============================================================================
# 数据集标注工具 · 原地保存与 DSWY 写盘测试
# 复用 examples/数据集标注 的纯数据模块（annotation/dataset_io/import/export），
# 不引入 SDL/UI。统一输出至 build/tests/<构建类型>/dataset_annotator/
# ==============================================================================

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/dataset_annotator")

set(ANNOTATOR_SRC_DIR "${CMAKE_SOURCE_DIR}/examples/数据集标注/src")

mylib_add_executable(
    NAME test_dataset_annotator_io
    SOURCES
        test_dataset_annotator_io.cpp
        ${ANNOTATOR_SRC_DIR}/annotation.cpp
        ${ANNOTATOR_SRC_DIR}/dataset_io.cpp
        ${ANNOTATOR_SRC_DIR}/import.cpp
        ${ANNOTATOR_SRC_DIR}/export.cpp
    DEPENDS parser file debug_test
)

target_include_directories(test_dataset_annotator_io PRIVATE ${ANNOTATOR_SRC_DIR})
target_compile_definitions(test_dataset_annotator_io PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_dataset_annotator_io COMMAND test_dataset_annotator_io)

mylib_add_executable(
    NAME test_dataset_annotator_rescan
    SOURCES
        test_dataset_annotator_rescan.cpp
        ${ANNOTATOR_SRC_DIR}/annotation.cpp
        ${ANNOTATOR_SRC_DIR}/dataset_io.cpp
        ${ANNOTATOR_SRC_DIR}/import.cpp
        ${ANNOTATOR_SRC_DIR}/export.cpp
    DEPENDS parser file debug_test
)

target_include_directories(test_dataset_annotator_rescan PRIVATE ${ANNOTATOR_SRC_DIR})
target_compile_definitions(test_dataset_annotator_rescan PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_dataset_annotator_rescan COMMAND test_dataset_annotator_rescan)

mylib_add_executable(
    NAME test_dataset_annotator_split
    SOURCES
        test_dataset_annotator_split.cpp
        ${ANNOTATOR_SRC_DIR}/annotation.cpp
        ${ANNOTATOR_SRC_DIR}/dataset_io.cpp
        ${ANNOTATOR_SRC_DIR}/import.cpp
        ${ANNOTATOR_SRC_DIR}/export.cpp
    DEPENDS parser file debug_test
)

target_include_directories(test_dataset_annotator_split PRIVATE ${ANNOTATOR_SRC_DIR})
target_compile_definitions(test_dataset_annotator_split PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_dataset_annotator_split COMMAND test_dataset_annotator_split)

# 视频帧解码与逐帧导航测试（C5）：纯数据模块 + 可选 OpenCV 程序化合成视频取帧。
mylib_add_executable(
    NAME test_dataset_annotator_video_frame
    SOURCES
        test_dataset_annotator_video_frame.cpp
        ${ANNOTATOR_SRC_DIR}/annotation.cpp
        ${ANNOTATOR_SRC_DIR}/video_frame.cpp
    DEPENDS parser file debug_test
    EXTERNAL_DEPS opencv
)

target_include_directories(test_dataset_annotator_video_frame PRIVATE ${ANNOTATOR_SRC_DIR})
target_compile_definitions(test_dataset_annotator_video_frame PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(OpenCV_FOUND)
    target_compile_definitions(test_dataset_annotator_video_frame PRIVATE USE_OPENCV)
endif()
add_test(NAME test_dataset_annotator_video_frame COMMAND test_dataset_annotator_video_frame)

# DSWY 完整目录导出 / 从头标注首次保存 / 原地保存结构保真测试
mylib_add_executable(
    NAME test_dataset_annotator_dswy_dir
    SOURCES
        test_dataset_annotator_dswy_dir.cpp
        ${ANNOTATOR_SRC_DIR}/annotation.cpp
        ${ANNOTATOR_SRC_DIR}/dataset_io.cpp
        ${ANNOTATOR_SRC_DIR}/import.cpp
        ${ANNOTATOR_SRC_DIR}/export.cpp
    DEPENDS parser file debug_test
)

target_include_directories(test_dataset_annotator_dswy_dir PRIVATE ${ANNOTATOR_SRC_DIR})
target_compile_definitions(test_dataset_annotator_dswy_dir PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_dataset_annotator_dswy_dir COMMAND test_dataset_annotator_dswy_dir)

# 模型辅助标注合并规则（90% IoU 调整人工框并保留标签 / 否则新增）
mylib_add_executable(
    NAME test_dataset_annotator_assist
    SOURCES
        test_dataset_annotator_assist.cpp
        ${ANNOTATOR_SRC_DIR}/annotation.cpp
        ${ANNOTATOR_SRC_DIR}/assist_apply.cpp
    DEPENDS parser file debug_test
)

target_include_directories(test_dataset_annotator_assist PRIVATE ${ANNOTATOR_SRC_DIR})
target_compile_definitions(test_dataset_annotator_assist PRIVATE SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME test_dataset_annotator_assist COMMAND test_dataset_annotator_assist)

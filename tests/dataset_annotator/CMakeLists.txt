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

# ==============================================================================
# adb 测试辅助程序（tests/communication/adb，C14）
# 可执行程序统一输出至 build/tests/<构建类型>/communication/adb/
#
# 说明：
# - 本目录只放「人工判据」程序（观看程序），不纳入 ctest 默认门禁；
# - 子目录作用域内改写 CMAKE_RUNTIME_OUTPUT_DIRECTORY 只影响本目录目标，
#   父目录 tests/communication 的 .../communication 输出目录不变；
# - OpenCV 可选：tests/CMakeLists.txt 已 find_package(OpenCV QUIET)，
#   找到则启用 PNG 解码 + 实时显示；找不到则程序编成「只统计不解码」。
# ==============================================================================

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/communication/adb")

if(TARGET mylib_communication_adb)
    mylib_add_executable(
        NAME adb_stream_viewer
        SOURCES adb_stream_viewer.cpp
        DEPENDS communication_adb communication
    )

    if(TARGET opencv_core)
        target_link_libraries(adb_stream_viewer PRIVATE
            opencv_core opencv_imgproc opencv_highgui opencv_imgcodecs)
        if(OpenCV_INCLUDE_DIRS)
            target_include_directories(adb_stream_viewer PRIVATE ${OpenCV_INCLUDE_DIRS})
        endif()
        target_compile_definitions(adb_stream_viewer PRIVATE MYLIB_VIEWER_WITH_OPENCV=1)
        message(STATUS "adb_stream_viewer: OpenCV 可用（PNG 解码 + cv::imshow 实时显示）")
    elseif(OpenCV_FOUND AND OpenCV_LIBS)
        target_link_libraries(adb_stream_viewer PRIVATE ${OpenCV_LIBS})
        if(OpenCV_INCLUDE_DIRS)
            target_include_directories(adb_stream_viewer PRIVATE ${OpenCV_INCLUDE_DIRS})
        endif()
        target_compile_definitions(adb_stream_viewer PRIVATE MYLIB_VIEWER_WITH_OPENCV=1)
        message(STATUS "adb_stream_viewer: OpenCV 可用（${OpenCV_LIBS}）")
    else()
        message(STATUS "adb_stream_viewer: 未找到 OpenCV —— PNG 仅统计不解码、无显示窗口")
    endif()

    # adb 综合 demo（--list / --showscreen / --help）：与观看程序共用 adb_decode_pipe.hpp
    mylib_add_executable(
        NAME adb_demo
        SOURCES adb_demo.cpp
        DEPENDS communication_adb communication
    )

    if(TARGET opencv_core)
        target_link_libraries(adb_demo PRIVATE
            opencv_core opencv_imgproc opencv_highgui opencv_imgcodecs)
        if(OpenCV_INCLUDE_DIRS)
            target_include_directories(adb_demo PRIVATE ${OpenCV_INCLUDE_DIRS})
        endif()
        target_compile_definitions(adb_demo PRIVATE MYLIB_VIEWER_WITH_OPENCV=1)
        message(STATUS "adb_demo: OpenCV 可用（PNG 解码 + cv::imshow 实时显示）")
    elseif(OpenCV_FOUND AND OpenCV_LIBS)
        target_link_libraries(adb_demo PRIVATE ${OpenCV_LIBS})
        if(OpenCV_INCLUDE_DIRS)
            target_include_directories(adb_demo PRIVATE ${OpenCV_INCLUDE_DIRS})
        endif()
        target_compile_definitions(adb_demo PRIVATE MYLIB_VIEWER_WITH_OPENCV=1)
        message(STATUS "adb_demo: OpenCV 可用（${OpenCV_LIBS}）")
    else()
        message(STATUS "adb_demo: 未找到 OpenCV —— --showscreen 按无显示能力报错，--list/--help 可用")
    endif()
else()
    message(STATUS "adb_stream_viewer: mylib_communication_adb 目标不存在，跳过观看程序构建")
endif()

# ==============================================================================
# AI 模块 demo：YOLOv8 视频实时检测
# 源码位于 yolov8/ 子目录（多文件拆分：main / selectors / infer_loop）
#
# 功能：终端 UI 菜单配置模型/参数/摄像头 → OpenCV 窗口实时推理显示
# 模型使用 AI 黑盒推理层加载，位于 <exe_dir>/res/models/<模型名>/
#
# 编译方式：
#   cmake --build build --target yolov8_demo
# 可执行程序输出至 build/tests/<构建类型>/ai/
# ==============================================================================

# ------------------------------------------------------------------------------
# 实时检测可执行目标
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME yolov8_demo
    SOURCES
        yolov8/main.cpp
        yolov8/selectors.cpp
        yolov8/infer_loop.cpp
    DEPENDS
        ai_network
        ai_network_gpu
        CV_frame
        ui_terminal
        message
        runtime
        file
)

# RHI 多后端（GPU 推理符号需要 WHOLE_ARCHIVE 强链保证注册入口生效）
target_link_libraries(yolov8_demo PRIVATE
    $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
)
if(WIN32)
    target_link_libraries(yolov8_demo PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
    )
endif()

if(MSVC)
    target_compile_options(yolov8_demo PRIVATE /bigobj)
endif()

# OpenCV：相机 / 图像显示 / 标注绘制（demo 硬依赖，需在环境中存在）
if(OpenCV_FOUND)
    target_link_libraries(yolov8_demo PRIVATE ${OpenCV_LIBS})
    target_compile_definitions(yolov8_demo PRIVATE HAS_OPENCV)
endif()

# ------------------------------------------------------------------------------
# 复制 demo 自带的 res 到输出目录（模型资源位于 yolov8/res/，
# 运行时经 get_exe_dir()/res/... 定位；若 demo 无 res 则跳过）
# ------------------------------------------------------------------------------
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/yolov8/res")
    add_custom_command(TARGET yolov8_demo POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/yolov8/res"
            "$<TARGET_FILE_DIR:yolov8_demo>/res"
        COMMENT "复制 demo res 资源（模型）到输出目录"
    )
endif()

# ------------------------------------------------------------------------------
# 复制 OpenCV DLL 到输出目录（运行时依赖），与 test_yolov8 保持一致
# ------------------------------------------------------------------------------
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
            add_custom_command(TARGET yolov8_demo POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:yolov8_demo>"
            )
        endforeach()
    endif()
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        foreach(_name libpng16d tiffd zlibd1)
            set(_p "${_opencv_root}/debug/bin/${_name}.dll")
            if(EXISTS "${_p}")
                add_custom_command(TARGET yolov8_demo POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_p}" "$<TARGET_FILE_DIR:yolov8_demo>"
                )
            endif()
        endforeach()
    endif()
endif()
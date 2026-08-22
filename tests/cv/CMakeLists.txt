# ==============================================================================
# 计算机视觉模块测试
# 可执行程序统一输出至 tests/release/cv
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 tests/release/cv
# ------------------------------------------------------------------------------
foreach(_cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${_cfg} "${CMAKE_SOURCE_DIR}/tests/release/cv")
endforeach()
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/tests/release/cv")

mylib_add_simple_test(test_image_hash     CV_frame id)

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

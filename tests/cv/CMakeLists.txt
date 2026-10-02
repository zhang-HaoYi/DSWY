# ==============================================================================
# CV 模块测试
# 可执行程序统一输出至 build/tests/<构建类型>/cv/
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/cv
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/cv")

# --- 基础功能测试（依赖 CV 核心 + OpenCV） ---
if(OpenCV_FOUND)
    mylib_add_simple_test(test_cv_scaling       CV debug_test)
    mylib_add_simple_test(test_cv_hash          CV debug_test)
    mylib_add_simple_test(test_cv_interpolation CV debug_test)
    mylib_add_simple_test(test_cv_algo          CV debug_test)
    mylib_add_simple_test(test_cv_orb           CV debug_test)
    mylib_add_simple_test(test_cv_io            CV debug_test)
    mylib_add_simple_test(test_cv_plot          CV debug_test)
    # --- 实时相机 demo（交互式 GUI 程序，需摄像头硬件，主要供手动运行） ---
    mylib_add_simple_test(test_cv_camera_interpolation CV debug_test)
    mylib_add_simple_test(test_cv_camera_upscale       CV debug_test)
    # 补链 GL 后端：两个 demo 经 CV/gpu/gpu.h 引用 ComputeManager，拉入库内
    # gpu_backend.obj（其直接引用 glGetIntegerv / glewMemoryBarrier），
    # mylib_CV 未链接 GLEW，需在此补链解析，否则 LNK2019×2 + LNK1120
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_camera_interpolation PRIVATE GLEW::GLEW OpenGL::GL)
        target_link_libraries(test_cv_camera_upscale       PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
else()
    mylib_add_simple_test(test_cv_scaling message)
endif()

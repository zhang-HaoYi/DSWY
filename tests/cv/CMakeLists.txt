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
else()
    mylib_add_simple_test(test_cv_scaling message)
endif()

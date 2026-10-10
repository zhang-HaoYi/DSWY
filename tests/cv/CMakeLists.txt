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
    mylib_add_simple_test(test_cv_stereo_camera        CV debug_test)
    # 补链 GL 后端：两个 demo 经 CV/gpu/gpu.h 引用 ComputeManager，拉入库内
    # gpu_backend.obj（其直接引用 glGetIntegerv / glewMemoryBarrier），
    # mylib_CV 未链接 GLEW，需在此补链解析，否则 LNK2019×2 + LNK1120
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_camera_interpolation PRIVATE GLEW::GLEW OpenGL::GL)
        target_link_libraries(test_cv_camera_upscale       PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    # RHI 后端显式注册（force_register 定义在 rhi_opengl / rhi_dx12 实现单元，
    # 普通静态链接会被裁剪为 LNK2019），WHOLE_ARCHIVE 强制拉入——与 tests/ai 先例一致；
    # GpuBackend::initialize 内部调用 rhi::force_register_all() 触发符号引用
    target_link_libraries(test_cv_camera_interpolation PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    target_link_libraries(test_cv_camera_upscale PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_camera_interpolation PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>)
        target_link_libraries(test_cv_camera_upscale PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>)
    endif()
    # --- 双目相机 demo 补链：StereoCamera 内部经 rhi::create_context(opengl)
    # 创建 GL 上下文，GL 头是 header-only、被编入 mylib_CV 的 stereo_camera.obj，
    # 引用 GLEW 符号需补链解析；RHI 后端注册符号在 mylib_rhi_opengl，普通链接
    # 会被裁剪为 LNK2019，须 WHOLE_ARCHIVE 强制拉入（与上方两个 demo 同理）。
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_camera PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    target_link_libraries(test_cv_stereo_camera PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    # RHI 显式注册改造（2026-10）：全局存在性宏下 stereo_camera.obj 触达
    # backend_registry::instance() 首用防御，引用「本构建全部已构建后端」的
    # register_backend 符号（声明在头/实现随库/最终 exe 解析）⇒ 补链 dx12。
    # 原「StereoCamera 只用 opengl、不链 mylib_rhi_dx12」的约定随该拓扑更新。
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_stereo_camera PRIVATE mylib_rhi_dx12)
    endif()
else()
    mylib_add_simple_test(test_cv_scaling message)
endif()

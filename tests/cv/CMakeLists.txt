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
    # 深度伪彩渲染（header-only 库函数，纯函数断言，不依赖相机硬件）
    mylib_add_simple_test(test_cv_depth_colormap CV debug_test)
    # --- 实时相机 demo（交互式 GUI 程序，需摄像头硬件，主要供手动运行） ---
    mylib_add_simple_test(test_cv_camera_interpolation CV debug_test)
    mylib_add_simple_test(test_cv_camera_upscale       CV debug_test)
    mylib_add_simple_test(test_cv_stereo_camera        CV debug_test)
    # 上面三个是**交互式 demo，不是自动化测试**：它们进入主循环后靠人工按 ESC
    # 退出（cv::waitKey 轮询），且需要真实摄像头/双目硬件；无人值守的 CTest 里
    # 既没有按键也没有画面，只会在超时后判 Timeout（实测 ctest -R
    # test_cv_stereo_camera --timeout 25 判 Timeout），把全量 CTest 结论污染成
    # 失败——那不是"发现缺陷"，而是把跑不了的东西塞进了错误的运行器。
    #
    # 处置：DISABLED TRUE 从默认 CTest 集摘出，同时打 LABELS "interactive" 让
    # 它们仍可被成组列出（ctest -N -L interactive 可见，输出带 "(Disabled)" 标记，
    # 自解释"存在且有意不自动跑"，比悄悄不注册更容易被后来者看懂）。
    # 目标本身照常构建，手动验收方式不变：
    #   cmake --build build --target test_cv_stereo_camera
    #   build/tests/<配置>/cv/test_cv_stereo_camera.exe [device_id]
    #
    # 注意 DISABLED 不可被 -R 覆盖（ctest -R <名> 仍报 "Not Run (Disabled)"），
    # 这是刻意的：交互式 demo 的唯一正确入口就是直接运行 exe。
    # 同理处置的既有先例见 tests/ui/CMakeLists.txt 的 window_ui_demo（不注册 add_test）。
    set_tests_properties(test_cv_camera_interpolation test_cv_camera_upscale test_cv_stereo_camera
        PROPERTIES
            DISABLED TRUE
            LABELS "interactive")
    # --- RealSense 深度相机测试（纯函数断言 + 无设备软跳过） ---
    # 只调 RealSenseCamera 的公开接口，不直接 include librealsense2：
    # mylib_CV 已 PUBLIC 链接 realsense2::realsense2（找到 SDK 时），未找到时
    # 库内编入 stub TU 提供同名符号，两种构建下本目标都能编译并软跳过。
    # RealSenseCamera 不触达 RHI，故无需像上面两个 demo 那样补链 GLEW/WHOLE_ARCHIVE。
    mylib_add_simple_test(test_cv_realsense_camera    CV debug_test)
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

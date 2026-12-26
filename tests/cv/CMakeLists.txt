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
    # T1 CV 系统截图测试：tests/cv/capture/（小写 tests/cv，保持既有编排）
    # 源在 capture/ 子目录（镜像 include/CV/capture/screenshot 层级），
    # 故不用 mylib_add_simple_test（其源固定为调用目录 <目标名>.cpp），
    # 改显式 add_executable + CTest 注册，链接 mylib_cv_screenshot + runtime + debug_test。
    add_executable(test_cv_screenshot capture/test_cv_screenshot.cpp)
    target_link_libraries(test_cv_screenshot PRIVATE
        mylib_cv_screenshot mylib_runtime mylib_debug_test)
    add_test(NAME test_cv_screenshot COMMAND test_cv_screenshot)
    set_tests_properties(test_cv_screenshot PROPERTIES
        ENVIRONMENT "MYLIB_SCREENSHOT_TEST_OUTPUT=${CMAKE_BINARY_DIR}/tests")

    # T3 联合聚合库测试：六 scheme 统一 API 切换、范围透传、context* 注入、
    # rhi 覆盖工厂经 TypeRegistry 分派。不依赖真实 GPU。
    # 链接聚合库即传递获得 cv_screenshot + rhi_hook + runtime 三库；
    # 源在 capture/ 子目录，故显式 add_executable + CTest（同 test_cv_screenshot）。
    add_executable(test_cv_screenshot_hook capture/test_cv_screenshot_hook.cpp)
    target_link_libraries(test_cv_screenshot_hook PRIVATE
        mylib_cv_screenshot_hook mylib_runtime mylib_debug_test)
    # WHOLE_ARCHIVE 符号面（方案风险节 / 参照 tests/rhi 先例）：rhi_hook 触达
    # backend_registry::instance()，会引用本构建全部已构建后端的 register_backend
    # 符号（声明在头、实现随后端库、最终 exe 解析）。普通静态链接会裁掉这些 obj，
    # 故按条件补链 backend 注册库（未触达 instance() 的 TU 零成本）。
    if(TARGET mylib_rhi_opengl)
        target_link_libraries(test_cv_screenshot_hook PRIVATE mylib_rhi_opengl)
    endif()
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_screenshot_hook PRIVATE mylib_rhi_dx12)
    endif()
    if(TARGET mylib_rhi_vulkan)
        target_link_libraries(test_cv_screenshot_hook PRIVATE mylib_rhi_vulkan)
    endif()
    add_test(NAME test_cv_screenshot_hook COMMAND test_cv_screenshot_hook)
    mylib_add_simple_test(test_cv_scaling       CV debug_test)
    mylib_add_simple_test(test_cv_hash          CV debug_test)
    mylib_add_simple_test(test_cv_interpolation CV debug_test)
    mylib_add_simple_test(test_cv_algo          CV debug_test)
    mylib_add_simple_test(test_cv_orb           CV debug_test)
    mylib_add_simple_test(test_cv_io            CV debug_test)
    mylib_add_simple_test(test_cv_plot          CV debug_test)
    # 深度伪彩渲染（header-only 库函数，纯函数断言，不依赖相机硬件）
    mylib_add_simple_test(test_cv_depth_colormap CV debug_test)
    # 双目深度域（视差无效哨兵 / 后续滤波）：header-only 纯函数断言，不依赖相机
    # 硬件。StereoCamera 的公开接口本身未在此调用，故不补链 GLEW/rhi。
    mylib_add_simple_test(test_cv_stereo_depth CV debug_test)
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
    # T1 取证加固：CameraBase 采集线程异常不静默、异常路径清 m_loop_active 防 stop() 自旋
    mylib_add_executable(
        NAME test_camera_base_loop
        SOURCES camera/test_camera_base_loop.cpp
        DEPENDS CV debug_test
    )
    add_test(NAME test_camera_base_loop COMMAND test_camera_base_loop)
    # --- T-C1 标定数据结构扩展纯函数测试：只构造 stereo_calibration POD 与调
    # disparity_to_meters 纯函数，不开相机、不建 GL 上下文；链接方式与
    # test_cv_realsense_camera 相同（mylib_CV 传递依赖），不额外补链 RHI。
    mylib_add_simple_test(test_cv_stereo_calibration  CV debug_test)
    # --- T-C2 极线校正/重映射集成纯函数测试：钉住 build_rectify_maps 的
    # 恒等退化、非恒等校正、尺寸拒绝与合成图 remap；只调 public static 纯函数，
    # 不开相机/不建 GL 上下文，但 StereoCamera 构造/析构引用的 GLEW/RHI 符号
    # 须补链（与 test_cv_stereo_depth_mapping 同款处置，见下方）。
    mylib_add_simple_test(test_cv_stereo_rectify      CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_rectify PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    target_link_libraries(test_cv_stereo_rectify PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_stereo_rectify PRIVATE mylib_rhi_dx12)
    endif()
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
    # --- Census 变换对拍测试：k_stereo_census_glsl 是 header-only 字符串常量，
    # 但用例要真实 GL 上下文 + 计算调度器做逐位对拍，故补链 GLEW / rhi_opengl。
    # USE_GLFW：gl_context 的无窗口分支整段在 #ifdef USE_GLFW 内，而该宏是
    # mylib_rhi_opengl 的 PRIVATE 定义不传递给消费者，须本目标自行定义
    #（与 tests/rhi 的 test_rhi_int_format 同款处置）。
    mylib_add_simple_test(test_cv_stereo_census CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_census PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    target_link_libraries(test_cv_stereo_census PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    target_compile_definitions(test_cv_stereo_census PRIVATE USE_GLFW)
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_stereo_census PRIVATE mylib_rhi_dx12)
    endif()
    # --- Census + Hamming 主匹配对拍测试：k_stereo_depth_census_glsl 同样只是
    # header-only 字符串常量，但用例要真实 GL 上下文、两次计算调度（右目描述子
    # 预计算 + 主匹配）与 GPU/CPU 逐像素对拍，故与上面的 Census 测试同款补链。
    mylib_add_simple_test(test_cv_stereo_depth_census CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_depth_census PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    target_link_libraries(test_cv_stereo_depth_census PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    target_compile_definitions(test_cv_stereo_depth_census PRIVATE USE_GLFW)
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_stereo_depth_census PRIVATE mylib_rhi_dx12)
    endif()
    # --- T5 修复轮 D3：深度参数库侧行为测试（§4.1 / §7 第 6 项） ---
    # 覆盖 Census 唯一性阈值的四条兼容映射规则、哨兵 census_uniqueness_explicit
    # 的自动推断、快照往返不固化、block_size 钳正共存。全部是纯参数逻辑，不建 GL
    # 上下文也不开相机；但 StereoCamera 的构造/析构在 stereo_camera.cpp 里引用
    # GLEW 与 RHI 符号，故与上面的双目 demo 同款补链。
    mylib_add_simple_test(test_cv_stereo_depth_mapping CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_depth_mapping PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    target_link_libraries(test_cv_stereo_depth_mapping PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_stereo_depth_mapping PRIVATE mylib_rhi_dx12)
    endif()
    # --- T5 C2 实跑闭环：census_enabled=false 与 HEAD 原 SAD 路径逐像素容差 0 ---
    # 用例经受控友元驱动 StereoCamera 的私有 GPU 管线，并独立复刻 HEAD 的
    # SAD+combine+EMA+filterSpeckles 路径，需要真实 GL 上下文，补链同 Census 测试。
    mylib_add_simple_test(test_cv_stereo_c2_fallback CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_c2_fallback PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    target_link_libraries(test_cv_stereo_c2_fallback PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>)
    target_compile_definitions(test_cv_stereo_c2_fallback PRIVATE USE_GLFW)
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(test_cv_stereo_c2_fallback PRIVATE mylib_rhi_dx12)
    endif()
else()
    mylib_add_simple_test(test_cv_scaling message)
endif()

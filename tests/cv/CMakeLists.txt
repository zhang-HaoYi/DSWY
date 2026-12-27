# ==============================================================================
# CV 模块测试
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# 输出路径：build/tests/<构建类型>/cv（源位于 capture/ 的落 cv/capture，
#           源位于 camera/ 的落 cv/camera；层级镜像 tests/cv 目录）
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
set(DSWY_CV_TEST_OUTPUT_DIR "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/cv")
set(DSWY_CV_TEST_CAPTURE_OUTPUT_DIR "${DSWY_CV_TEST_OUTPUT_DIR}/capture")
set(DSWY_CV_TEST_CAMERA_OUTPUT_DIR "${DSWY_CV_TEST_OUTPUT_DIR}/camera")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${DSWY_CV_TEST_OUTPUT_DIR}")
set(DSWY_CV_TEST_TARGETS "")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（MYLIB_* 旧变量回写）
# ------------------------------------------------------------------------------
set(MYLIB_CV_TEST_OUTPUT_DIR "${DSWY_CV_TEST_OUTPUT_DIR}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 dswy_* 目标名与 DSWY_* 变量）
# ------------------------------------------------------------------------------
if(OpenCV_FOUND)
    # T1 CV 系统截图测试：源在 capture/ 子目录（镜像 include/CV/capture/screenshot），
    # 故用 dswy_add_executable 显式登记源文件与 CTest，产物落 cv/capture。
    dswy_add_executable(
        NAME test_cv_screenshot
        SOURCES capture/test_cv_screenshot.cpp
        DEPENDS cv_screenshot runtime debug_test
    )
    add_test(NAME test_cv_screenshot COMMAND test_cv_screenshot)
    set_tests_properties(test_cv_screenshot PROPERTIES
        ENVIRONMENT "DSWY_SCREENSHOT_TEST_OUTPUT=${DSWY_CV_TEST_CAPTURE_OUTPUT_DIR}")
    set_target_properties(test_cv_screenshot PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${DSWY_CV_TEST_CAPTURE_OUTPUT_DIR}")
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_screenshot)

    # T3 联合聚合库测试：六 scheme 统一 API 切换、范围透传、context* 注入、
    # rhi 覆盖工厂经 TypeRegistry 分派。不依赖真实 GPU。
    # 链接聚合库即传递获得 cv_screenshot + rhi_hook + runtime 三库；产物落 cv/capture。
    dswy_add_executable(
        NAME test_cv_screenshot_hook
        SOURCES capture/test_cv_screenshot_hook.cpp
        DEPENDS cv_screenshot_hook runtime debug_test
    )
    # WHOLE_ARCHIVE 符号面（方案风险节 / 参照 tests/rhi 先例）：rhi_hook 触达
    # backend_registry::instance()，会引用本构建全部已构建后端的 register_backend
    # 符号（声明在头、实现随后端库、最终 exe 解析）。普通静态链接会裁掉这些 obj，
    # 故按条件补链 backend 注册库（未触达 instance() 的 TU 零成本）。
    if(TARGET dswy_rhi_opengl)
        target_link_libraries(test_cv_screenshot_hook PRIVATE dswy_rhi_opengl)
    endif()
    if(WIN32 AND TARGET dswy_rhi_dx12)
        target_link_libraries(test_cv_screenshot_hook PRIVATE dswy_rhi_dx12)
    endif()
    if(TARGET dswy_rhi_vulkan)
        target_link_libraries(test_cv_screenshot_hook PRIVATE dswy_rhi_vulkan)
    endif()
    add_test(NAME test_cv_screenshot_hook COMMAND test_cv_screenshot_hook)
    set_target_properties(test_cv_screenshot_hook PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${DSWY_CV_TEST_CAPTURE_OUTPUT_DIR}")
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_screenshot_hook)

    # --- 基础功能测试（依赖 CV 核心 + OpenCV） ---
    dswy_add_simple_test(test_cv_scaling       CV debug_test)
    dswy_add_simple_test(test_cv_hash          CV debug_test)
    dswy_add_simple_test(test_cv_interpolation CV debug_test)
    dswy_add_simple_test(test_cv_algo          CV debug_test)
    dswy_add_simple_test(test_cv_orb           CV debug_test)
    dswy_add_simple_test(test_cv_io            CV debug_test)
    dswy_add_simple_test(test_cv_plot          CV debug_test)
    list(APPEND DSWY_CV_TEST_TARGETS
        test_cv_scaling test_cv_hash test_cv_interpolation test_cv_algo
        test_cv_orb test_cv_io test_cv_plot)

    # 深度伪彩渲染（header-only 库函数，纯函数断言，不依赖相机硬件）
    dswy_add_simple_test(test_cv_depth_colormap CV debug_test)
    # 双目深度域（视差无效哨兵 / 后续滤波）：header-only 纯函数断言，不依赖相机
    # 硬件。StereoCamera 的公开接口本身未在此调用，故不补链 GLEW/rhi。
    dswy_add_simple_test(test_cv_stereo_depth CV debug_test)
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_depth_colormap test_cv_stereo_depth)

    # --- RealSense 深度相机测试（纯函数断言 + 无设备软跳过） ---
    # 只调 RealSenseCamera 的公开接口，不直接 include librealsense2：
    # dswy_CV 已 PUBLIC 链接 realsense2::realsense2（找到 SDK 时），未找到时
    # 库内编入 stub TU 提供同名符号，两种构建下本目标都能编译并软跳过。
    dswy_add_simple_test(test_cv_realsense_camera CV debug_test)
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_realsense_camera)

    # T1 取证加固：CameraBase 采集线程异常不静默、异常路径清 m_loop_active 防 stop() 自旋
    dswy_add_executable(
        NAME test_camera_base_loop
        SOURCES camera/test_camera_base_loop.cpp
        DEPENDS CV debug_test
    )
    add_test(NAME test_camera_base_loop COMMAND test_camera_base_loop)
    set_target_properties(test_camera_base_loop PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${DSWY_CV_TEST_CAMERA_OUTPUT_DIR}")
    list(APPEND DSWY_CV_TEST_TARGETS test_camera_base_loop)

    # --- T-C1 标定数据结构扩展纯函数测试：只构造 stereo_calibration POD 与调
    # disparity_to_meters 纯函数，不开相机、不建 GL 上下文；链接方式与
    # test_cv_realsense_camera 相同（dswy_CV 传递依赖），不额外补链 RHI。
    dswy_add_simple_test(test_cv_stereo_calibration CV debug_test)
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_stereo_calibration)

    # --- T-C2 极线校正/重映射集成纯函数测试：钉住 build_rectify_maps 的
    # 恒等退化、非恒等校正、尺寸拒绝与合成图 remap；只调 public static 纯函数，
    # 不开相机/不建 GL 上下文，但 StereoCamera 构造/析构引用的 GLEW/RHI 符号
    # 须补链（与 test_cv_stereo_depth_mapping 同款处置，见下方）。
    dswy_add_simple_test(test_cv_stereo_rectify CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_rectify PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    if(TARGET dswy_rhi_opengl)
        target_link_libraries(test_cv_stereo_rectify PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_rhi_opengl>)
    endif()
    if(WIN32 AND TARGET dswy_rhi_dx12)
        target_link_libraries(test_cv_stereo_rectify PRIVATE dswy_rhi_dx12)
    endif()
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_stereo_rectify)

    # --- Census 变换对拍测试：k_stereo_census_glsl 是 header-only 字符串常量，
    # 但用例要真实 GL 上下文 + 计算调度器做逐位对拍，故补链 GLEW / rhi_opengl。
    # USE_GLFW：gl_context 的无窗口分支整段在 #ifdef USE_GLFW 内，而该宏是
    # dswy_rhi_opengl 的 PRIVATE 定义不传递给消费者，须本目标自行定义
    # （与 tests/rhi 的 test_rhi_int_format 同款处置）。
    dswy_add_simple_test(test_cv_stereo_census CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_census PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    if(TARGET dswy_rhi_opengl)
        target_link_libraries(test_cv_stereo_census PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_rhi_opengl>)
    endif()
    target_compile_definitions(test_cv_stereo_census PRIVATE USE_GLFW)
    if(WIN32 AND TARGET dswy_rhi_dx12)
        target_link_libraries(test_cv_stereo_census PRIVATE dswy_rhi_dx12)
    endif()
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_stereo_census)

    # --- Census + Hamming 主匹配对拍测试：k_stereo_depth_census_glsl 同样只是
    # header-only 字符串常量，但用例要真实 GL 上下文、两次计算调度（右目描述子
    # 预计算 + 主匹配）与 GPU/CPU 逐像素对拍，故与上面的 Census 测试同款补链。
    dswy_add_simple_test(test_cv_stereo_depth_census CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_depth_census PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    if(TARGET dswy_rhi_opengl)
        target_link_libraries(test_cv_stereo_depth_census PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_rhi_opengl>)
    endif()
    target_compile_definitions(test_cv_stereo_depth_census PRIVATE USE_GLFW)
    if(WIN32 AND TARGET dswy_rhi_dx12)
        target_link_libraries(test_cv_stereo_depth_census PRIVATE dswy_rhi_dx12)
    endif()
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_stereo_depth_census)

    # --- T5 修复轮 D3：深度参数库侧行为测试（§4.1 / §7 第 6 项） ---
    # 覆盖 Census 唯一性阈值的四条兼容映射规则、哨兵 census_uniqueness_explicit
    # 的自动推断、快照往返不固化、block_size 钳正共存。全部是纯参数逻辑，不建 GL
    # 上下文也不开相机；但 StereoCamera 的构造/析构在 stereo_camera.cpp 里引用
    # GLEW 与 RHI 符号，故补链同款后端库。
    dswy_add_simple_test(test_cv_stereo_depth_mapping CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_depth_mapping PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    if(TARGET dswy_rhi_opengl)
        target_link_libraries(test_cv_stereo_depth_mapping PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_rhi_opengl>)
    endif()
    if(WIN32 AND TARGET dswy_rhi_dx12)
        target_link_libraries(test_cv_stereo_depth_mapping PRIVATE dswy_rhi_dx12)
    endif()
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_stereo_depth_mapping)

    # --- T5 C2 实跑闭环：census_enabled=false 与 HEAD 原 SAD 路径逐像素容差 0 ---
    # 用例经受控友元驱动 StereoCamera 的私有 GPU 管线，并独立复刻 HEAD 的
    # SAD+combine+EMA+filterSpeckles 路径，需要真实 GL 上下文，补链同 Census 测试。
    dswy_add_simple_test(test_cv_stereo_c2_fallback CV debug_test message)
    if(TARGET GLEW::GLEW)
        target_link_libraries(test_cv_stereo_c2_fallback PRIVATE GLEW::GLEW OpenGL::GL)
    endif()
    if(TARGET dswy_rhi_opengl)
        target_link_libraries(test_cv_stereo_c2_fallback PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,dswy_rhi_opengl>)
    endif()
    target_compile_definitions(test_cv_stereo_c2_fallback PRIVATE USE_GLFW)
    if(WIN32 AND TARGET dswy_rhi_dx12)
        target_link_libraries(test_cv_stereo_c2_fallback PRIVATE dswy_rhi_dx12)
    endif()
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_stereo_c2_fallback)

    # --- 配置兼容测试：DSWY_*/MYLIB_* 宏别名、result 类型别名、
    # CENSUS_DIAG / SCREENSHOT_TEST_OUTPUT 环境键优先级与旧键回退。 ---
    dswy_add_simple_test(test_cv_config CV cv_screenshot debug_test)
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_config)

    # --- CV/gpu/gpu_backend.h 默认（header-only）分支编译覆盖：公开类与成员签名 ---
    # 不链接 dswy_CV：header-only 内联成员与库内 gpu_backend.obj 同名，会 LNK2005。
    # 仅链接非 CV 依赖，确保该头不再无 TU 覆盖。
    dswy_add_simple_test(test_cv_gpu_header debug_test)
    target_include_directories(test_cv_gpu_header PRIVATE ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(test_cv_gpu_header PRIVATE dswy_message dswy_rhi ${OpenCV_LIBS})
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_gpu_header)
else()
    dswy_add_simple_test(test_cv_scaling message)
    list(APPEND DSWY_CV_TEST_TARGETS test_cv_scaling)
endif()

# 聚合构建目标：覆盖 tests/cv 下全部（含条件）测试目标
add_custom_target(test_cv DEPENDS ${DSWY_CV_TEST_TARGETS})

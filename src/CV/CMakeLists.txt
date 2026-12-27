# ==============================================================================
# CV 模块构建配置（DSWY 三段结构）
# 计算机视觉模块（依赖 message, rhi, runtime 等）
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

# OpenCV 与 RealSense 是构建条件变量，按模块声明；正文只使用 DSWY_* 规范名。
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    set(DSWY_CV_HAS_OPENCV 1)
else()
    set(DSWY_CV_HAS_OPENCV 0)
endif()

# RealSense 条件编译：找到 SDK 编实装 TU（camera/realsense_camera.cpp），
# 未找到编降级 TU（camera/realsense_camera_stub.cpp）。两个 TU 提供同名符号，
# 互斥，绝不同时编入，否则会重复定义链接失败。
find_package(realsense2 CONFIG QUIET)
if(realsense2_FOUND)
    set(DSWY_HAS_REALSENSE ON)
    set(DSWY_CV_REALSENSE_SOURCE camera/realsense_camera.cpp)
else()
    set(DSWY_HAS_REALSENSE OFF)
    set(DSWY_CV_REALSENSE_SOURCE camera/realsense_camera_stub.cpp)
endif()

set(DSWY_CV_SOURCES
    cv.cpp
    io/stb_image.cpp
    plot/plot.cpp
    scaling/lanczos.cpp
    scaling/cas_sharpen.cpp
    scaling/image_scaling.cpp
    interpolation/frame_interpolation.cpp
    hash/hash_algorithms.cpp
    hash/hash_database.cpp
    hash/hash_library.cpp
    algo/felzenszwalb.cpp
    algo/orb.cpp
    camera/stereo_camera.cpp
    gpu/gpu_backend.cpp
    ${DSWY_CV_REALSENSE_SOURCE}
)

set(DSWY_CV_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

dswy_add_library(
    NAME CV
    TYPE STATIC
    SOURCES ${DSWY_CV_SOURCES}
    DEPENDS message rhi
)

# RealSense 存在性：编译定义供消费方与测试判定，宏名与新名同步下发。
if(DSWY_HAS_REALSENSE)
    target_link_libraries(dswy_CV PUBLIC realsense2::realsense2)
    target_compile_definitions(dswy_CV PUBLIC DSWY_HAS_REALSENSE=1)
    message(STATUS "[DSWY][CV] realsense2 ${realsense2_VERSION} 已启用（RealSense 深度相机）")
else()
    message(STATUS "[DSWY][CV] realsense2 未找到，RealSense 深度相机降级为 stub（方法返回 false）")
endif()

if(DSWY_CV_HAS_OPENCV)
    target_link_libraries(dswy_CV PUBLIC ${OpenCV_LIBS})
    target_include_directories(dswy_CV PUBLIC ${OpenCV_INCLUDE_DIRS})
endif()

find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(dswy_CV PUBLIC nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    # mfplat/mfuuid/mf：enumerate_cameras 的 MF 预筛（MFEnumDeviceSources，实测在 mf.lib，
    # SDK 10.0.26100 无独立 mfidl.lib）所需
    target_link_libraries(dswy_CV PUBLIC d3d11 dxgi mfplat mfuuid mf)
endif()

# ==============================================================================
# CV 侧系统截图库：dswy_cv_screenshot
# ==============================================================================
# 独立 STATIC 库；系统三方案 GDI / GDI+ / BitBlt 各有独立实现，dx12/opengl/vulkan
# 在本库独立构建下软失败 unsupported（联合构建由 dswy_cv_screenshot_hook 提供）。
# runtime 为显式直接依赖（不经伞状目标、不 find_package）：线程池异步抓取、
# MemoryToken+BufferPool 帧缓冲、TypeRegistry scheme 分派。
# OpenCV 缺失时定义 DSWY_CV_HAS_OPENCV=0，公共头用空壳 cv::Mat 保持可编译，
# 实现 TU 提供软失败空实现；MYLIB_CV_HAS_OPENCV 旧名由兼容定义同步下发。
dswy_add_library(
    NAME cv_screenshot
    TYPE STATIC
    SOURCES
        capture/screenshot/screenshot_scheme.cpp
        capture/screenshot/screenshot_windows.cpp
        capture/screenshot/screenshot_unsupported.cpp
    DEPENDS runtime runtime_memory runtime_registry
)
# 该宏必须 PUBLIC：消费者（测试/perception）包含 screenshot.h 时据此选择
# 真 cv::Mat 还是空壳声明；dswy_add_library 的 COMPILE_DEFS 恒为 PRIVATE，故在此单独设定。
target_compile_definitions(dswy_cv_screenshot PUBLIC
    DSWY_CV_HAS_OPENCV=${DSWY_CV_HAS_OPENCV}
)

if(DSWY_CV_HAS_OPENCV)
    target_link_libraries(dswy_cv_screenshot PUBLIC ${OpenCV_LIBS})
    target_include_directories(dswy_cv_screenshot PUBLIC ${OpenCV_INCLUDE_DIRS})
endif()

if(WIN32)
    target_link_libraries(dswy_cv_screenshot PUBLIC gdiplus user32 gdi32)
endif()

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 MYLIB_* 旧变量；mylib_* 目标别名由 dswy_add_library 建立）
# ------------------------------------------------------------------------------
set(MYLIB_CV_SOURCES "${DSWY_CV_SOURCES}")
set(MYLIB_CV_PUBLIC_INCLUDE_DIRS "${DSWY_CV_PUBLIC_INCLUDE_DIRS}")
set(MYLIB_CV_HAS_OPENCV "${DSWY_CV_HAS_OPENCV}")
set(MYLIB_HAS_REALSENSE "${DSWY_HAS_REALSENSE}")
set(_CV_SCREENSHOT_HAS_OPENCV "${DSWY_CV_HAS_OPENCV}")
set(_CV_REALSENSE_SOURCE "${DSWY_CV_REALSENSE_SOURCE}")

# 旧宏名兼容编译定义（规范名派生，仅旧消费者使用）
if(DSWY_HAS_REALSENSE)
    target_compile_definitions(dswy_CV PUBLIC MYLIB_HAS_REALSENSE=1)
endif()
target_compile_definitions(dswy_cv_screenshot PUBLIC
    MYLIB_CV_HAS_OPENCV=${DSWY_CV_HAS_OPENCV}
)

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
target_include_directories(dswy_CV PUBLIC ${DSWY_CV_PUBLIC_INCLUDE_DIRS})

# T3：CV 与 rhi::hook 联合聚合库 dswy_cv_screenshot_hook（C1 / C9 / C14）
# 本子目录由 src/CV/CMakeLists.txt 创建；dswy_cv_screenshot_hook 聚合链接
# dswy_cv_screenshot + dswy_rhi_hook + runtime 三库，覆盖 rhi 三值工厂，
# 六 scheme 同一 API 分派。放在最后确保两个被依赖目标已创建。
add_subdirectory(capture/screenshot_hook)

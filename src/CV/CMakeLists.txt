find_package(OpenCV QUIET)

add_library(mylib_CV STATIC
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
    capture/screen_capture.cpp
)

target_include_directories(mylib_CV PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_CV PUBLIC
    mylib_message
    mylib_rhi
)

if(OpenCV_FOUND)
    target_link_libraries(mylib_CV PUBLIC ${OpenCV_LIBS})
    target_include_directories(mylib_CV PUBLIC ${OpenCV_INCLUDE_DIRS})
endif()

# ── RealSense 深度相机条件编译 ──
# 找到 SDK 编实装 TU（camera/realsense_camera.cpp），未找到编降级 TU
# （camera/realsense_camera_stub.cpp）。两个 TU 提供同名符号，互斥，绝不同时编入，
# 否则会重复定义链接失败。
find_package(realsense2 CONFIG QUIET)
if(realsense2_FOUND)
    target_link_libraries(mylib_CV PUBLIC realsense2::realsense2)
    target_compile_definitions(mylib_CV PUBLIC MYLIB_HAS_REALSENSE=1)
    set(_CV_REALSENSE_SOURCE camera/realsense_camera.cpp)
    message(STATUS "[CV] realsense2 ${realsense2_VERSION} 已启用（RealSense 深度相机）")
else()
    set(_CV_REALSENSE_SOURCE camera/realsense_camera_stub.cpp)
    message(STATUS "[CV] realsense2 未找到，RealSense 深度相机降级为 stub（方法返回 false）")
endif()

# 源文件由后续任务落地。尚未创建时跳过追加，文件出现后本文件无需回改即自动生效。
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_CV_REALSENSE_SOURCE}")
    target_sources(mylib_CV PRIVATE ${_CV_REALSENSE_SOURCE})
    message(STATUS "[CV] RealSense 源已编入：${_CV_REALSENSE_SOURCE}")
else()
    message(STATUS "[CV] ${_CV_REALSENSE_SOURCE} 尚未创建，本轮跳过 RealSense 源追加")
    message(STATUS "[CV] 文件落地后本文件无需回改即自动生效；此期间 MYLIB_HAS_REALSENSE 与库内符号暂不一致")
endif()

find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_CV PUBLIC nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    # mfplat/mfuuid/mf：enumerate_cameras 的 MF 预筛（MFEnumDeviceSources，实测在 mf.lib，
    # SDK 10.0.26100 无独立 mfidl.lib）所需
    target_link_libraries(mylib_CV PUBLIC d3d11 dxgi mfplat mfuuid mf)
endif()

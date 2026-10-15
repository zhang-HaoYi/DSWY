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

find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_CV PUBLIC nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    # mfplat/mfuuid/mf：enumerate_cameras 的 MF 预筛（MFEnumDeviceSources，实测在 mf.lib，
    # SDK 10.0.26100 无独立 mfidl.lib）所需
    target_link_libraries(mylib_CV PUBLIC d3d11 dxgi mfplat mfuuid mf)
endif()

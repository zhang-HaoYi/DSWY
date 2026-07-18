# CV_frame GPU 后端模块构建配置
# 提供 GPU 加速的图像处理功能
# 依赖: mylib_CV_frame (核心接口), mylib_rhi (渲染硬件接口), mylib_rhi_dx12 (DirectX12 后端), mylib_rhi_opengl (OpenGL 后端)

add_library(mylib_cv_frame_gpu STATIC
    gpu_backend.cpp
    screen_capture_dxgi.cpp
)

target_include_directories(mylib_cv_frame_gpu
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_cv_frame_gpu
    PUBLIC
        mylib_CV_frame
        mylib_rhi
    PRIVATE
        mylib_message
)

# 链接 RHI 后端（使用 WHOLE_ARCHIVE 确保静态注册变量初始化）
if(WIN32)
    target_link_libraries(mylib_cv_frame_gpu PRIVATE
        mylib_rhi_dx12
    )
endif()

target_link_libraries(mylib_cv_frame_gpu PRIVATE
    mylib_rhi_opengl
)

# OpenCV 依赖
find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(mylib_cv_frame_gpu PRIVATE ${OpenCV_LIBS})
endif()

# GLFW 依赖（用于 OpenGL 上下文）
find_package(glfw3 QUIET)
if(glfw3_FOUND)
    target_link_libraries(mylib_cv_frame_gpu PRIVATE glfw)
    target_compile_definitions(mylib_cv_frame_gpu PRIVATE USE_GLFW)
endif()

# Windows 专用依赖
if(WIN32)
    target_link_libraries(mylib_cv_frame_gpu PRIVATE
        d3d11
        dxgi
        d3d12
        dxcore
    )
    target_compile_definitions(mylib_cv_frame_gpu PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
    )
endif()

target_compile_definitions(mylib_cv_frame_gpu
    PRIVATE
        MYLIB_EXPORTS
)

set_target_properties(mylib_cv_frame_gpu PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
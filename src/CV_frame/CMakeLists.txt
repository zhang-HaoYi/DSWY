# CV_frame 模块构建配置
# 计算机视觉模块（依赖 message, config, file, network）
# 包含图像处理、相机、YOLO 目标检测等功能

add_library(mylib_CV_frame INTERFACE)

target_include_directories(mylib_CV_frame INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_CV_frame INTERFACE 
    mylib_message 
    mylib_config 
    mylib_file 
    mylib_network
)

find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(mylib_CV_frame INTERFACE ${OpenCV_LIBS})
endif()

find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_CV_frame INTERFACE nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    target_link_libraries(mylib_CV_frame INTERFACE d3d11 dxgi)
endif()

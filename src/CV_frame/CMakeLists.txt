# CV_frame 模块构建配置
# 计算机视觉模块（依赖 message, config, file, network）
# 包含图像处理、相机、YOLO 目标检测等功能

add_library(mylib_CV_frame
    hash_algorithms.cpp
    hash_database.cpp
    hash_library.cpp
)

target_include_directories(mylib_CV_frame PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_CV_frame PUBLIC 
    mylib_message 
    mylib_config 
    mylib_file 
    mylib_network
    mylib_thread
)

find_package(OpenCV QUIET)
if(OpenCV_FOUND)
    target_link_libraries(mylib_CV_frame PUBLIC ${OpenCV_LIBS})
endif()

find_package(nlohmann_json QUIET)
if(nlohmann_json_FOUND)
    target_link_libraries(mylib_CV_frame PUBLIC nlohmann_json::nlohmann_json)
endif()

if(WIN32)
    target_link_libraries(mylib_CV_frame PUBLIC d3d11 dxgi)
endif()
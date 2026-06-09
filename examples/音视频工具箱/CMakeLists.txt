# ==============================================================================
# 音视频工具箱 - 构建配置
# ==============================================================================

cmake_minimum_required(VERSION 3.20)

project(av_toolbox
    VERSION 1.0.0
    LANGUAGES CXX
    DESCRIPTION "音视频工具箱 - 格式转换与下载"
)

# C++ 标准
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# MSVC UTF-8 支持
if(MSVC)
    add_compile_options("/utf-8")
endif()

# 查找依赖
find_package(nlohmann_json REQUIRED)
find_package(SDL2 REQUIRED)
find_package(SDL2_image REQUIRED)
find_package(SDL2_ttf REQUIRED)

# 定义可执行文件
add_executable(av_toolbox
    main.cpp
)

# 链接 my-lib 模块
target_link_libraries(av_toolbox PRIVATE
    mylib_config          # 配置文件库
    mylib_id              # ID 库
    mylib_thread          # 线程池
    mylib_message         # 信息库
    mylib_file            # 文件库
    mylib_ffmpeg          # FFmpeg 封装
    mylib_aria2           # aria2 封装
    mylib_network         # 网络库
    mylib_UI              # Window UI 库
    mylib_rhi             # RHI 渲染抽象
)

# 添加编译定义
target_compile_definitions(av_toolbox PRIVATE
    AV_TOOLBOX_VERSION="${PROJECT_VERSION}"
    UI_BACKEND_SDL2      # 使用 SDL2 后端
)

# SDL2 依赖
target_link_libraries(av_toolbox PRIVATE
    SDL2::SDL2
    SDL2::SDL2main
    SDL2_image::SDL2_image
    SDL2_ttf::SDL2_ttf
)

# 复制资源文件到输出目录
if(WIN32)
    add_custom_command(TARGET av_toolbox POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res"
        "$<TARGET_FILE_DIR:av_toolbox>/res"
        COMMENT "复制资源文件..."
    )
endif()

# 输出构建信息
message(STATUS "音视频工具箱 构建配置:")
message(STATUS "  版本: ${PROJECT_VERSION}")
message(STATUS "  C++ 标准: C++${CMAKE_CXX_STANDARD}")
message(STATUS "  nlohmann_json: 已找到")
message(STATUS "  SDL2: 已找到")
message(STATUS "  SDL2_image: 已找到")
message(STATUS "  SDL2_ttf: 已找到")
message(STATUS "  UI 后端: SDL2")

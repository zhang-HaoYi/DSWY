# ffmpeg 子模块构建配置
# FFmpeg C++封装库（communication 模块的子功能）
# 依赖：communication, file, message
#
# 外部依赖：
#   - FFmpeg（需要在系统中安装或提供路径）

# 检查是否启用 FFmpeg 模块
option(MYLIB_ENABLE_FFMPEG "启用 FFmpeg 模块" ON)

if(MYLIB_ENABLE_FFMPEG)
    message(STATUS "ffmpeg: 启用 FFmpeg 封装模块")
    
    add_library(mylib_ffmpeg
        ffmpeg_wrapper.cpp
        detail/ffmpeg_path_manager.cpp
        detail/ffmpeg_encoder.cpp
        detail/ffmpeg_probe.cpp
    )

    target_include_directories(mylib_ffmpeg
        PUBLIC
            $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(mylib_ffmpeg
        PUBLIC mylib_communication
        PUBLIC mylib_file
        PUBLIC mylib_message
        PRIVATE nlohmann_json::nlohmann_json
    )

    # Windows 版本信息 API 需要链接 version.lib
    if(WIN32)
        target_link_libraries(mylib_ffmpeg PRIVATE version)
    endif()

    target_compile_definitions(mylib_ffmpeg
        PRIVATE MYLIB_EXPORTS
        PRIVATE WIN32_LEAN_AND_MEAN
    )

    set_target_properties(mylib_ffmpeg PROPERTIES
        POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
    
    # 设置 FFmpeg 可用标志
    set(MYLIB_FFMPEG_AVAILABLE TRUE PARENT_SCOPE)
    
    message(STATUS "ffmpeg: 模块构建配置完成")
    message(STATUS "ffmpeg: 注意 - 需要在系统中安装 FFmpeg 或通过 set_ffmpeg_path() 指定路径")
else()
    message(STATUS "ffmpeg: 未启用 FFmpeg 模块")
    
    # 创建空目标以保持构建兼容
    add_library(mylib_ffmpeg INTERFACE)

    target_include_directories(mylib_ffmpeg INTERFACE
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    )

    target_link_libraries(mylib_ffmpeg INTERFACE mylib_communication)
    
    set(MYLIB_FFMPEG_AVAILABLE FALSE PARENT_SCOPE)
endif()

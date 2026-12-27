# 安装规则
# 处理头文件、库文件和 CMake 配置文件的安装

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# 安装头文件
install(DIRECTORY ${PROJECT_SOURCE_DIR}/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h"
)

# 定义所有可能需要安装的库目标
set(MYLIB_ALL_TARGETS
    dswy_debug
    dswy_message
    dswy_id
    dswy_config
    dswy_file
    dswy_argparse
    dswy_parser
    dswy_runtime
    dswy_runtime_memory
    dswy_runtime_hwinfo
    dswy_runtime_device
    dswy_runtime_registry
    dswy_network
    dswy_communication
    dswy_python
    dswy_communication_adb
    dswy_office
    dswy_aria2
    dswy_ffmpeg
    dswy_docker
    dswy_ai_client
    dswy_ai_neural_network
    dswy_ai_network
    dswy_ai_network_gpu
    dswy_ai_tool
    dswy_ai_agent
    dswy_CV
    dswy_cv_screenshot
    dswy_cv_screenshot_hook
    dswy_rhi
    dswy_rhi_hook
    dswy_rhi_dx12
    dswy_rhi_opengl
    dswy_engine
    dswy_UI
    dswy_ui_sdl2
    dswy_ui_rhi
    dswy_ui_core
    dswy_ui_terminal
    dswy
)

# 过滤出实际存在的目标
set(MYLIB_INSTALL_TARGETS "")
foreach(target ${MYLIB_ALL_TARGETS})
    if(TARGET ${target})
        list(APPEND MYLIB_INSTALL_TARGETS ${target})
    endif()
endforeach()

# 安装所有库文件
install(TARGETS ${MYLIB_INSTALL_TARGETS}
    EXPORT mylib-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# 导出 CMake 目标
install(EXPORT mylib-targets
    FILE mylib-targets.cmake
    NAMESPACE mylib::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mylib
)

# 生成配置文件
configure_package_config_file(
    ${PROJECT_SOURCE_DIR}/cmake/mylib-config.cmake.in
    ${PROJECT_BINARY_DIR}/mylib-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mylib
)

# 生成版本文件
write_basic_package_version_file(
    ${PROJECT_BINARY_DIR}/mylib-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

# 安装 CMake 配置文件
install(FILES
    ${PROJECT_BINARY_DIR}/mylib-config.cmake
    ${PROJECT_BINARY_DIR}/mylib-config-version.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mylib
)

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
    mylib_debug
    mylib_message
    mylib_id
    mylib_config
    mylib_file
    mylib_argparse
    mylib_parser
    mylib_runtime
    mylib_runtime_memory
    mylib_runtime_hwinfo
    mylib_runtime_device
    mylib_runtime_registry
    mylib_network
    mylib_communication
    mylib_module_loader
    mylib_python
    mylib_communication_adb
    mylib_office
    mylib_aria2
    mylib_ffmpeg
    mylib_docker
    mylib_ai_client
    mylib_ai_neural_network
    mylib_ai_network
    mylib_ai_network_gpu
    mylib_ai_tool
    mylib_ai_agent
    mylib_CV
    mylib_cv_screenshot
    mylib_cv_screenshot_hook
    mylib_rhi
    mylib_rhi_hook
    mylib_rhi_dx12
    mylib_rhi_opengl
    mylib_engine
    mylib_UI
    mylib_ui_sdl2
    mylib_ui_rhi
    mylib_ui_core
    mylib_ui_terminal
    mylib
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

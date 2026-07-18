# adb 模块构建配置
# 安卓调试模块（依赖 message, communication）

set(ADB_SOURCES
    adb_device.cpp
)

# 基础库（不依赖 OpenCV）
add_library(mylib_adb ${ADB_SOURCES})

target_include_directories(mylib_adb
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(mylib_adb
    PUBLIC mylib_message
    PUBLIC mylib_communication
)

target_compile_definitions(mylib_adb
    PRIVATE MYLIB_EXPORTS
)

set_target_properties(mylib_adb PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# 可选：带 OpenCV 支持的 ScreenCap
option(MYLIB_ADB_WITH_OPENCV "启用 ADB ScreenCap 的 OpenCV 支持" OFF)

if(MYLIB_ADB_WITH_OPENCV)
    find_package(OpenCV REQUIRED)
    
    target_sources(mylib_adb PRIVATE screencap.cpp)
    target_compile_definitions(mylib_adb PUBLIC MYLIB_ADB_WITH_OPENCV)
    target_link_libraries(mylib_adb PUBLIC ${OpenCV_LIBS})
endif()

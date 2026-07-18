# SDL2 后端模块构建配置
# 提供 SDL2 渲染后端实现
# 跨平台支持

find_package(SDL2 QUIET)
find_package(SDL2_image QUIET)
find_package(SDL2_ttf QUIET)

if(NOT SDL2_FOUND)
    message(STATUS "SDL2 未找到，跳过 UI SDL2 后端")
    return()
endif()

if(NOT SDL2_image_FOUND OR NOT SDL2_ttf_FOUND)
    message(STATUS "SDL2_image 或 SDL2_ttf 未找到，跳过 UI SDL2 后端")
    message(STATUS "  请安装: vcpkg install sdl2-image[libjpeg-turbo,libwebp,tiff] sdl2-ttf")
    return()
endif()

add_library(mylib_ui_sdl2 STATIC
    sdl2_backend_register.cpp
)

target_include_directories(mylib_ui_sdl2
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
)

# 获取SDL2包含路径并导出
get_target_property(SDL2_INCLUDE_DIRS SDL2::SDL2 INTERFACE_INCLUDE_DIRECTORIES)
if(SDL2_INCLUDE_DIRS)
    target_include_directories(mylib_ui_sdl2 PUBLIC ${SDL2_INCLUDE_DIRS})
endif()

target_link_libraries(mylib_ui_sdl2
    PUBLIC mylib_UI
    PRIVATE mylib_message
    SDL2::SDL2
    SDL2::SDL2main
)

# SDL2_image 目标名兼容（vcpkg 静态库使用 -static 后缀）
if(TARGET SDL2_image::SDL2_image)
    target_link_libraries(mylib_ui_sdl2 PRIVATE SDL2_image::SDL2_image)
elseif(TARGET SDL2_image::SDL2_image-static)
    target_link_libraries(mylib_ui_sdl2 PRIVATE SDL2_image::SDL2_image-static)
endif()

# SDL2_ttf 目标名兼容
if(TARGET SDL2_ttf::SDL2_ttf)
    target_link_libraries(mylib_ui_sdl2 PRIVATE SDL2_ttf::SDL2_ttf)
elseif(TARGET SDL2_ttf::SDL2_ttf-static)
    target_link_libraries(mylib_ui_sdl2 PRIVATE SDL2_ttf::SDL2_ttf-static)
endif()

set_target_properties(mylib_ui_sdl2 PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

message(STATUS "UI SDL2 后端已启用")
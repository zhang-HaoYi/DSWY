# UI 模块构建配置
# 用户界面模块（依赖 message, config, rhi）

add_library(mylib_UI INTERFACE)

target_include_directories(mylib_UI INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

# 依赖
target_link_libraries(mylib_UI INTERFACE
    mylib_message
    mylib_config
    mylib_rhi
)

# Windows: 禁用 min/max 宏，防止与 std::min/std::max 冲突
if(MYLIB_PLATFORM_WINDOWS)
    target_compile_definitions(mylib_UI INTERFACE NOMINMAX)
endif()
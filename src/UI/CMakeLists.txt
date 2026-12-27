# UI 模块构建配置
# 用户界面模块（依赖 message, config, rhi）

add_library(dswy_UI INTERFACE)
add_library(mylib_UI ALIAS dswy_UI)

target_include_directories(dswy_UI INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
    $<INSTALL_INTERFACE:include>
)

# 依赖
target_link_libraries(dswy_UI INTERFACE
    dswy_message
    dswy_config
    dswy_rhi
)

# Windows: 禁用 min/max 宏，防止与 std::min/std::max 冲突
if(MYLIB_PLATFORM_WINDOWS)
    target_compile_definitions(dswy_UI INTERFACE NOMINMAX)
endif()

# ==============================================================================
# ui_terminal: 跨平台控制台写入器（绕过 iostream 开销）
# ==============================================================================
add_library(dswy_ui_terminal STATIC
    Terminal/console_writer.cpp
    Terminal/ansi_optimizer.cpp
)
add_library(mylib_ui_terminal ALIAS dswy_ui_terminal)

target_include_directories(dswy_ui_terminal
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# MSVC: 强制同步 PDB 写入，配合 /MP 多进程编译防止 C1041 竞争
if(MSVC)
    target_compile_options(dswy_ui_terminal PRIVATE /FS)
endif()

# 设置导出宏
target_compile_definitions(dswy_ui_terminal PRIVATE MYLIB_EXPORTS)

# 设置符号可见性
set_target_properties(dswy_ui_terminal PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)
# argparse 模块构建配置
# 命令行参数解析（第三方 header-only 库）

add_library(dswy_argparse INTERFACE)
add_library(mylib_argparse ALIAS dswy_argparse)

target_include_directories(dswy_argparse INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 无依赖
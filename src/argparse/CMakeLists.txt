# argparse 模块构建配置
# 命令行参数解析（第三方 header-only 库）

add_library(mylib_argparse INTERFACE)

target_include_directories(mylib_argparse INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 无依赖
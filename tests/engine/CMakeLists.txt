# ==============================================================================
# 游戏引擎基建测试（engine/core 坐标层，r1）
# 可执行程序统一输出至 build/tests/<构建类型>/engine
# ==============================================================================

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/engine
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/engine")

# ------------------------------------------------------------------------------
# glm：坐标层唯一第三方依赖（vcpkg 提供 CMake 包）
# r1 仅头文件层，不建 mylib_engine 库 target；测试目标显式链接 glm 以获得
# 其 include 路径。缺失时仅告警并跳过本子目录（return），不阻断全仓配置。
# ------------------------------------------------------------------------------
find_package(glm CONFIG QUIET)
if(NOT TARGET glm::glm)
    message(WARNING
        "glm 未找到（find_package(glm CONFIG) 未找到 glm::glm），"
        "engine 坐标测试被跳过：tests/engine 不配置 test_coordinate 目标。")
    return()
endif()

# ------------------------------------------------------------------------------
# 测试目标（框架：mylib_debug_test，套件见 test_coordinate.cpp）
# 符合性用例仅含 rhi/scene 头文件（header-only），无需链接 mylib_rhi。
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_coordinate
    SOURCES test_coordinate.cpp
    DEPENDS debug_test
)
target_link_libraries(test_coordinate PRIVATE glm::glm)
add_test(NAME test_coordinate COMMAND test_coordinate)

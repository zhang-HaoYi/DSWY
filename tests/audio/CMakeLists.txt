# ==============================================================================
# audio 模块测试（STANDARDS §4.3/§4.5/§4.6）
# 输出 build/tests/<Release|Debug>/audio/<目标名>.exe
# test_audio 为模块级总编译目标（自定义聚合目标），聚合本目录全部单测产物。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_AUDIO_TEST_TARGETS "")

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（本文件无变量回写；mylib_add_simple_test 旧名转发由
# tests/CMakeLists.txt 别名区提供）
# ------------------------------------------------------------------------------

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/audio")

# 基础类型：枚举转换、规格计算、默认配置与数据容器
dswy_add_simple_test(test_audio_types audio debug_test)
list(APPEND DSWY_AUDIO_TEST_TARGETS test_audio_types)

# 工厂/注册中心/管理器：注册、创建、错误路径、配置解析与后端选择
dswy_add_simple_test(test_audio_factory audio debug_test)
list(APPEND DSWY_AUDIO_TEST_TARGETS test_audio_factory)

# SDL2 后端专项：仅当 dswy_audio 编入 SDL2 后端（SDL2 与 SDL2_mixer 同时在场）
# 时创建。测试不打开真实音频设备，故不设 SKIP_RETURN_CODE。
find_package(SDL2 QUIET)
find_package(SDL2_mixer QUIET)
if(TARGET SDL2::SDL2 AND TARGET SDL2_mixer::SDL2_mixer)
    dswy_add_simple_test(test_audio_sdl2 audio debug_test)
    list(APPEND DSWY_AUDIO_TEST_TARGETS test_audio_sdl2)
else()
    message(STATUS "[DSWY][audio][tests] SDL2 后端未编入，跳过 test_audio_sdl2")
endif()

# 模块级总编译目标：聚合本模块全部测试产物
add_custom_target(test_audio DEPENDS ${DSWY_AUDIO_TEST_TARGETS})

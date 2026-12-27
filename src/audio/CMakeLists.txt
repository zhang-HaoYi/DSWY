# ==============================================================================
# audio 模块构建配置（DSWY 三段结构）
# 工厂模式音频系统：类型、接口、注册中心/工厂与 SDL2 后端
# 依赖 message；SDL2 与 SDL2_mixer 为条件依赖：两者都找到才编入 SDL2 后端，
# 缺失时告警降级，dswy_audio 基础目标与接口仍可编译。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_AUDIO_SOURCES
    audio_types.cpp
    audio_factory.cpp
)

set(DSWY_AUDIO_PUBLIC_INCLUDE_DIRS
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# 条件依赖探测：SDL2 与 SDL2_mixer 必须同时在场才启用 SDL2 后端
find_package(SDL2 QUIET)
find_package(SDL2_mixer QUIET)
set(DSWY_AUDIO_HAS_SDL2 OFF)
if(TARGET SDL2::SDL2 AND TARGET SDL2_mixer::SDL2_mixer)
    set(DSWY_AUDIO_HAS_SDL2 ON)
    list(APPEND DSWY_AUDIO_SOURCES sdl2/sdl2_audio.cpp)
else()
    message(WARNING
        "[DSWY][audio] SDL2::SDL2 或 SDL2_mixer::SDL2_mixer 未找到，"
        "SDL2 后端不编入 dswy_audio；基础接口、注册中心与目标仍可用。")
endif()

dswy_add_library(
    NAME audio
    SOURCES ${DSWY_AUDIO_SOURCES}
    DEPENDS message
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 mylib_audio 目标别名与 MYLIB_* 旧变量入口）
# ------------------------------------------------------------------------------

# dswy_add_library 已在模块辅助函数内创建 mylib_audio 别名，此处回写变量别名。
set(MYLIB_AUDIO_SOURCES "${DSWY_AUDIO_SOURCES}")
set(MYLIB_AUDIO_PUBLIC_INCLUDE_DIRS "${DSWY_AUDIO_PUBLIC_INCLUDE_DIRS}")
set(MYLIB_AUDIO_HAS_SDL2 "${DSWY_AUDIO_HAS_SDL2}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部
# _target_link_libraries 不接受 ALIAS 名；此处直接使用真实目标名 dswy_audio。
set(_DSWY_AUDIO_REAL_TARGET dswy_audio)

target_include_directories(${_DSWY_AUDIO_REAL_TARGET}
    PUBLIC ${DSWY_AUDIO_PUBLIC_INCLUDE_DIRS}
)

if(MSVC)
    # audio 以 audio_error 异常跨接口报告失败，MSVC 需启用异常展开语义
    target_compile_options(${_DSWY_AUDIO_REAL_TARGET} PUBLIC /EHsc)
endif()

if(DSWY_AUDIO_HAS_SDL2)
    # 条件宏以 DSWY_* 为主名，MYLIB_* 旧名同值兼容（与仓库既有双宏口径一致）
    target_compile_definitions(${_DSWY_AUDIO_REAL_TARGET}
        PUBLIC DSWY_AUDIO_HAS_SDL2=1 MYLIB_AUDIO_HAS_SDL2=1
    )
    # sdl2_audio.h 暴露 SDL_mixer 类型，故 SDL2 链接与头路径随 PUBLIC 传播
    target_link_libraries(${_DSWY_AUDIO_REAL_TARGET}
        PUBLIC SDL2::SDL2 SDL2_mixer::SDL2_mixer
    )
    message(STATUS "[DSWY][audio] SDL2 音频后端已启用（SDL2 + SDL2_mixer）")
else()
    message(STATUS "[DSWY][audio] SDL2 音频后端未启用，dswy_audio 仅提供基础接口与注册中心")
endif()

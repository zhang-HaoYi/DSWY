# ==============================================================================
# python 子模块构建配置
# Python集成模块（communication 模块的子功能）
# 依赖：message, communication
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

set(DSWY_PYTHON_COMPILE_DEFS MYLIB_EXPORTS DSWY_EXPORTS)

set(DSWY_PYTHON_SOURCES
    python.cpp
    venv.cpp
    uv.cpp
)

add_library(dswy_python ${DSWY_PYTHON_SOURCES})

add_library(mylib_python ALIAS dswy_python)
# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_python 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_PYTHON_REAL_TARGET dswy_python)

# ------------------------------------------------------------------------------
set(MYLIB_PYTHON_COMPILE_DEFS "${DSWY_PYTHON_COMPILE_DEFS}")

# 正文要求合规区
# ------------------------------------------------------------------------------
target_include_directories(${_DSWY_PYTHON_REAL_TARGET}
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_link_libraries(${_DSWY_PYTHON_REAL_TARGET}
    PUBLIC dswy_message
    PUBLIC dswy_communication
)

target_compile_definitions(${_DSWY_PYTHON_REAL_TARGET}
    PRIVATE ${DSWY_PYTHON_COMPILE_DEFS}
)

set_target_properties(${_DSWY_PYTHON_REAL_TARGET} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

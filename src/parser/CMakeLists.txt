# ==============================================================================
# parser 模块构建配置
# 文本解析统一模块：HTML 解析、命令行参数、JSON/YAML/ONNX/DSWY 数据结构
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名统一入口）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/DSWYDebugConfig.cmake")

set(DSWY_PARSER_SOURCES
    dom_node.cpp
    html_parser.cpp
    serializer.cpp
    js_bridge.cpp
    json_value.cpp
    quickjs_ng_context.cpp
    onnx_parser.cpp    # ONNX protobuf 解析（自研，无第三方依赖）
    onnx_writer.cpp    # ONNX protobuf 序列化（自研）
    yaml_parser.cpp    # 通用 YAML 解析（自研，无第三方依赖）
    dswy/dswy_data.cpp       # DSWY 数据结构辅助
    dswy/dswy_codec.cpp      # DSWY JSON 读写器
    dswy/dswy_validator.cpp  # DSWY 校验器 V1-V12
    dswy/dswy_flags.cpp      # DSWY 可见性 flag 翻转工具
)

set(DSWY_PARSER_HEADERS
    # 公有头文件（供外部 include）
    ${PROJECT_SOURCE_DIR}/include/parser/parser_error.hpp
    ${PROJECT_SOURCE_DIR}/include/parser/core/text_stream.h
    ${PROJECT_SOURCE_DIR}/include/parser/html/dom_node.h
    ${PROJECT_SOURCE_DIR}/include/parser/html/html_parser.h
    ${PROJECT_SOURCE_DIR}/include/parser/html/js_bridge.h
    ${PROJECT_SOURCE_DIR}/include/parser/html/quickjs_ng_context.h
    ${PROJECT_SOURCE_DIR}/include/parser/html/serializer.h
    ${PROJECT_SOURCE_DIR}/include/parser/json/json_value.h
    ${PROJECT_SOURCE_DIR}/include/parser/json/json_parser.h
    ${PROJECT_SOURCE_DIR}/include/parser/onnx/onnx_proto.h
    ${PROJECT_SOURCE_DIR}/include/parser/onnx/onnx_parser.h
    ${PROJECT_SOURCE_DIR}/include/parser/onnx/onnx_writer.h
    ${PROJECT_SOURCE_DIR}/include/parser/yaml/yaml_value.h
    ${PROJECT_SOURCE_DIR}/include/parser/yaml/yaml_parser.h
    ${PROJECT_SOURCE_DIR}/include/parser/dswy/dswy_data.h
    ${PROJECT_SOURCE_DIR}/include/parser/dswy/dswy_codec.h
    ${PROJECT_SOURCE_DIR}/include/parser/dswy/dswy_validator.h
    ${PROJECT_SOURCE_DIR}/include/parser/dswy/dswy_flags.h
    # argparse 仍为 HEADER_ONLY，不参与编译
)

# 调试/条件相关规范项由 cmake/DSWYDebugConfig.cmake 统合（DSWY_PARSER_ENABLE_JS /
# DSWY_JS_ENGINE / DSWY_DEP_QUICKJS_NG_* / DSWY_PARSER_JS_ENABLED / DSWY_PARSER_ENABLED）；
# 此处仅声明本模块构建侧派生条件与导出宏集合。
set(DSWY_PARSER_COMPILE_DEFS DSWY_EXPORTS MYLIB_EXPORTS)
set(DSWY_PARSER_JS_DEPS "")
set(DSWY_PARSER_JS_DEFS "")

if(DSWY_PARSER_ENABLE_JS)
    # 探测由 dswy_find_quickjs_ng() 完成（上次 configure 的结果以 PARENT_SCOPE 回传，
    # 本次 configure 内重复调用由 GLOBAL 属性短路），DSWYDebugConfig 不再预写缺省值。
    dswy_find_quickjs_ng()
    if(DSWY_DEP_QUICKJS_NG_FOUND)
        set(DSWY_PARSER_JS_ENABLED ON)
        set(DSWY_PARSER_JS_DEPS ${DSWY_DEP_QUICKJS_NG_TARGETS})
        set(DSWY_PARSER_JS_DEFS DSWY_PARSER_JS_ENABLED=1)
        dswy_log_config("parser JS引擎" "已启用 (${DSWY_JS_ENGINE})")
    else()
        set(DSWY_PARSER_JS_ENABLED OFF)
        message(WARNING "[parser] DSWY_PARSER_ENABLE_JS=ON 但未找到 quickjs-ng，JS 引擎禁用")
    endif()
else()
    dswy_log_config("parser JS引擎" "未启用")
endif()

dswy_add_library(
    NAME parser
    SOURCES ${DSWY_PARSER_SOURCES}
    HEADERS ${DSWY_PARSER_HEADERS}
    DEPENDS file    # onnx_parser 经 file 模块以宽路径读取含中文的 UTF-8 路径
    EXTERNAL_DEPS ${DSWY_PARSER_JS_DEPS}
    COMPILE_DEFS ${DSWY_PARSER_JS_DEFS}
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_parser 真实目标名与 MYLIB_* 旧变量）
# ------------------------------------------------------------------------------

set(MYLIB_PARSER_SOURCES "${DSWY_PARSER_SOURCES}")
set(MYLIB_PARSER_HEADERS "${DSWY_PARSER_HEADERS}")
set(MYLIB_PARSER_ENABLE_JS "${DSWY_PARSER_ENABLE_JS}")
set(MYLIB_PARSER_JS_ENABLED "${DSWY_PARSER_JS_ENABLED}")
set(MYLIB_PARSER_ENABLED "${DSWY_PARSER_ENABLED}")
set(MYLIB_JS_ENGINE "${DSWY_JS_ENGINE}")
set(MYLIB_DEP_QUICKJS_NG_FOUND "${DSWY_DEP_QUICKJS_NG_FOUND}")
set(MYLIB_DEP_QUICKJS_NG_TARGETS "${DSWY_DEP_QUICKJS_NG_TARGETS}")
set(MYLIB_PARSER_COMPILE_DEFS "${DSWY_PARSER_COMPILE_DEFS}")

# ------------------------------------------------------------------------------
# 正文要求合规区（仅使用 DSWY_* 变量与 dswy_* 目标名）
# ------------------------------------------------------------------------------
# 根 CMakeLists.txt 在 WIN32 下包装了 target_link_libraries，内部实现不接受
# ALIAS 名；此处由 dswy_parser 解析真实目标名后再设置属性与链接。
set(_DSWY_PARSER_REAL_TARGET dswy_parser)

target_compile_definitions(${_DSWY_PARSER_REAL_TARGET}
    PRIVATE ${DSWY_PARSER_COMPILE_DEFS} ${DSWY_PARSER_JS_DEFS}
)

# JS 引擎 include 路径和链接（qjs 目标可能未正确传递）
if(DSWY_PARSER_ENABLE_JS AND DSWY_DEP_QUICKJS_NG_FOUND)
    target_include_directories(${_DSWY_PARSER_REAL_TARGET} PRIVATE
        "E:/Environment/c++/vcpkg/installed/x64-windows/include"
    )
    target_link_directories(${_DSWY_PARSER_REAL_TARGET} PUBLIC
        "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib"
        "E:/Environment/c++/vcpkg/installed/x64-windows/lib"
    )
    target_link_libraries(${_DSWY_PARSER_REAL_TARGET} PUBLIC qjs)
endif()

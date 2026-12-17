# ==============================================================================
# parser 模块构建配置
# 文本解析统一模块：HTML 解析、命令行参数、JSON（预留）
# ==============================================================================

# ── 源文件列表 ──
set(MYLIB_PARSER_SOURCES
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

set(MYLIB_PARSER_HEADERS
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

# ── JS 引擎条件编译 ──
if(MYLIB_PARSER_ENABLE_JS)
    # 查找 QuickJS-ng 依赖
    mylib_find_quickjs_ng()

    if(MYLIB_DEP_QUICKJS_NG_FOUND)
        set(_MYLIB_PARSER_JS_DEPS ${MYLIB_DEP_QUICKJS_NG_TARGETS})
        set(_MYLIB_PARSER_JS_DEFS MYLIB_PARSER_JS_ENABLED=1)
        mylib_log_config("parser JS引擎" "已启用 (${MYLIB_JS_ENGINE})")
    else()
        message(WARNING "[parser] MYLIB_PARSER_ENABLE_JS=ON 但未找到 quickjs-ng，JS 引擎禁用")
        set(_MYLIB_PARSER_JS_DEPS "")
        set(_MYLIB_PARSER_JS_DEFS "")
    endif()
else()
    set(_MYLIB_PARSER_JS_DEPS "")
    set(_MYLIB_PARSER_JS_DEFS "")
    mylib_log_config("parser JS引擎" "未启用")
endif()

# ── 创建库目标 ──
mylib_add_library(
    NAME parser
    SOURCES ${MYLIB_PARSER_SOURCES}
    HEADERS ${MYLIB_PARSER_HEADERS}
    DEPENDS file    # onnx_parser 经 file 模块以宽路径读取含中文的 UTF-8 路径
    EXTERNAL_DEPS ${_MYLIB_PARSER_JS_DEPS}
    COMPILE_DEFS ${_MYLIB_PARSER_JS_DEFS}
)

# JS 引擎 include 路径和链接（qjs 目标可能未正确传递）
if(MYLIB_PARSER_ENABLE_JS AND MYLIB_DEP_QUICKJS_NG_FOUND)
    target_include_directories(mylib_parser PRIVATE
        "E:/Environment/c++/vcpkg/installed/x64-windows/include"
    )
    target_link_directories(mylib_parser PUBLIC
        "E:/Environment/c++/vcpkg/installed/x64-windows/debug/lib"
        "E:/Environment/c++/vcpkg/installed/x64-windows/lib"
    )
    target_link_libraries(mylib_parser PUBLIC qjs)
endif()

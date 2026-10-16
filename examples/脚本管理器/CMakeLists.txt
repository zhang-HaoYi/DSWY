# examples/脚本管理器/CMakeLists.txt
# 脚本管理器 —— AI::tool 多格式工具的统一前端
#   无参数   : 三区终端客户端（左工具列表 / 右上 --help 人读展示 / 右下命令交互）
#   --server : MCP stdio 服务（newline-delimited JSON-RPC 2.0，stdout 仅协议行）
#
# 构建：cmake --build build --target example_script_manager --config Debug
# 运行：build/bin/<配置>/脚本管理器/example_script_manager(.exe)

set(SM_SOURCES
    main.cpp
    mcp_server.cpp
    ui_app.cpp
)

add_executable(example_script_manager ${SM_SOURCES})

target_include_directories(example_script_manager PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接：tool 模块（扫描/执行）+ Terminal UI + 日志 + JSON
# mylib_ai_tool 传递依赖 python/file/parser/message
target_link_libraries(example_script_manager PRIVATE
    mylib_ai_tool
    mylib_UI
    mylib_ui_terminal
    mylib_message
    mylib_parser
)

# 输出目录：对齐项目约定（见 大庚剑阵 / yolov8_demo），落 bin/<配置>/脚本管理器/
set_target_properties(example_script_manager PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/脚本管理器"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/脚本管理器"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/脚本管理器"
)

# 关键：init_tool_list 扫描的是 exe 旁 res/tools/，而 exe 落 bin/<配置>/脚本管理器/，
# 必须把 src/AI/tool/res 整个复制到 exe 旁，否则启动即报"工具目录不存在"。
# 整目录复制同时带出 venv/uv，py 工具可复用已建好的虚拟环境。
add_custom_command(TARGET example_script_manager POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/AI/tool/res"
        "$<TARGET_FILE_DIR:example_script_manager>/res"
    COMMENT "复制 AI 工具模块 内置工具 到脚本管理器输出目录res"
)

# ---- MSVC 运行时 DLL 构建后自动复制 ----
# 跨目录只读引用 大庚剑阵 的通用复制脚本（参数与目标无关：输出目录 + 编译器路径）
if(MSVC)
    set(_SM_RUNTIME_SCRIPT "${CMAKE_SOURCE_DIR}/examples/大庚剑阵/copy_msvc_runtime.cmake")
    add_custom_command(TARGET example_script_manager POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:example_script_manager>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${_SM_RUNTIME_SCRIPT}"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()

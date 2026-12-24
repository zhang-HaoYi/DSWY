# examples/灵枢/CMakeLists.txt
# 灵枢 —— 单 exe 多角色示例（方案：2026-12-02 examples/灵枢 全量重构，T3 骨架轮）
#
# 角色分发（方案 0.1 的 9 种启动模式）：
#   无参          前端启动器（T7 填充：探活 -> 拉起 --server -> UI 分支）
#   --server      后端常驻（T4 填充：127.0.0.1 三端点 + lingshu.ctl + config）
#   #3-#8         业务命令（T7 填充：读 ctl -> POST /api/command 转发后端）
#   --help        前端本地静态帮助（argv 表驱动，无业务逻辑）
#   --TUI/--tui   终端 TUI 角色（T3：探活/拉起后端 -> 全屏终端 TUI，Esc/Ctrl+C 退出）
#
# 构建：cmake --build build --target ling_shu --config Release
# 运行：build/bin/<配置>/灵枢/ling_shu.exe
#
# LINGSHU_BUILD_UI（默认 OFF，约束 C4）：ON 时给目标加 LINGSHU_BUILD_UI 编译定义
# 并把 src/ui/ui_placeholder.cpp 收进源列表；OFF 时不编译该分支。两配置都必须编译绿。
# 该宏不辖 --TUI：src/ui/lingshu_tui.* 与 role_tui.* 无条件编译（约束 C1）。

option(LINGSHU_BUILD_UI "灵枢：编译下阶段声明式窗口 UI 的占位接口（默认 OFF）" OFF)

# ---- 门禁：依赖库目标不齐则整体跳过本目标（网关先例，告警不判失败）----
# T4 起后端常驻需要 http_server/http_client（network）、MES 日志（message）、
# exe 路径（file）、ctl 令牌（id）、线程池（runtime）；argparse（parser）为 T3 既有。
if(NOT (TARGET mylib_parser AND TARGET mylib_network AND TARGET mylib_message AND
        TARGET mylib_file AND TARGET mylib_id AND TARGET mylib_runtime AND
        TARGET mylib_runtime_device AND TARGET mylib_communication_git AND
        TARGET mylib_communication_llama))
    message(WARNING
        "灵枢依赖库目标（mylib_parser/mylib_network/mylib_message/"
        "mylib_file/mylib_id/mylib_runtime/mylib_runtime_device/"
        "mylib_communication_git/mylib_communication_llama）未齐备，跳过 ling_shu 构建")
    return()
endif()

set(LINGSHU_SOURCES
    src/main.cpp
    src/cli/cli_options.h
    src/cli/cli_parser.h
    src/cli/cli_parser.cpp
    src/cli/help_text.h
    src/cli/help_text.cpp
    src/config/path_text.h
    src/config/lingshu_config.h
    src/config/lingshu_config.cpp
    src/config/model_config.h
    src/config/model_config.cpp
    src/model_scope/chunked_decode.h
    src/model_scope/sha256.h
    src/model_scope/sha256.cpp
    src/model_scope/http_fetch.h
    src/model_scope/http_fetch.cpp
    src/model_scope/model_scope_client.h
    src/model_scope/model_scope_client.cpp
    src/llama_repo/llama_repo_client.h
    src/llama_repo/llama_repo_client.cpp
    src/server/ctl_file.h
    src/server/ctl_file.cpp
    src/commands/command_router.h
    src/commands/command_router.cpp
    src/commands/model_inventory.h
    src/commands/model_inventory.cpp
    src/commands/model_resolve.h
    src/commands/model_resolve.cpp
    src/commands/runtime_params.h
    src/commands/runtime_params.cpp
    src/commands/run_plan.h
    src/commands/run_plan.cpp
    src/commands/model_cache.h
    src/commands/model_cache.cpp
    src/commands/search_cache.h
    src/commands/search_cache.cpp
    src/commands/readme_cache.h
    src/commands/readme_cache.cpp
    src/registry/run_registry.h
    src/registry/run_registry.cpp
    src/task/task_registry.h
    src/task/task_registry.cpp
    src/resource/resource_gate.h
    src/resource/resource_gate.cpp
    src/resource/external_memory_client.h
    src/resource/external_memory_client.cpp
    src/resource/resource_api.h
    src/resource/resource_api.cpp
    src/roles/role_server.h
    src/roles/role_server.cpp
    src/roles/role_launcher.h
    src/roles/role_launcher.cpp
    src/roles/role_forward.h
    src/roles/role_forward.cpp
    src/roles/role_stop.h
    src/roles/role_stop.cpp
    src/roles/role_run.h
    src/roles/role_run.cpp
    src/roles/run_chat.h
    src/roles/run_chat.cpp
    src/roles/cleanup_guard.h
    src/roles/job_object_guard.h
    src/roles/job_object_guard.cpp
    src/roles/frontend_protocol.h
    src/roles/frontend_protocol.cpp
    src/roles/role_tui.h
    src/roles/role_tui.cpp
    src/ui/lingshu_tui.h
    src/ui/lingshu_tui.cpp
    src/ui/lingshu_tui_pages.h
    src/ui/lingshu_tui_pages.cpp
    src/ui/search_page_logic.h
    src/ui/tui_page_model_search.cpp
    src/ui/tui_page_settings.h
    src/ui/tui_page_settings.cpp
    src/ui/tui_page_library.h
    src/ui/tui_page_library.cpp
    src/ui/tui_page_common.h
    src/ui/tui_page_chat.h
    src/ui/tui_page_chat.cpp
    src/ui/tui_page_model_server.h
    src/ui/tui_page_model_server.cpp
    src/roles/reply_format.h
    src/roles/reply_format.cpp
    src/roles/stage_placeholder.h
    src/roles/stage_placeholder.cpp
    src/v1/tool_call_detector.h
    src/v1/v1_runtime.h
    src/v1/v1_runtime.cpp
    src/v1/v1_api.h
    src/v1/v1_api.cpp
)

# LINGSHU_BUILD_UI=ON 才编译 UI 占位接口 TU（OFF 不参与编译，约束 C4）。
# 注意：上面的 src/ui/lingshu_tui.cpp 是 --TUI 终端 TUI 骨架（T3），无条件参与编译，
# 不受 LINGSHU_BUILD_UI 管辖（约束 C1）；该宏仍只管 ui_placeholder 占位接口。
if(LINGSHU_BUILD_UI)
    list(APPEND LINGSHU_SOURCES
        src/ui/ui_placeholder.h
        src/ui/ui_placeholder.cpp
    )
endif()

# 全仓唯一的灵枢可执行目标（约束 C2：不建双 exe）
add_executable(ling_shu ${LINGSHU_SOURCES})

# 平台定义 + 编译选项（与库侧 cmake/Platform.cmake 的成对用法对齐：
# definitions 提供 _CRT_SECURE_NO_WARNINGS / WIN32_LEAN_AND_MEAN / NOMINMAX；
# compile_options 提供 MSVC /utf-8 /W3 /MP /FS）
mylib_set_platform_definitions(ling_shu)
mylib_set_platform_compile_options(ling_shu)

target_include_directories(ling_shu PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# 链接按需最小化（T4）：parser=argparse+json_value；network=http_server/http_client；
# message=MES 运行期日志；file=exe 路径；id=ctl 一次性令牌；runtime=线程池；
# communication_git=T6 llama clone/pull（PUBLIC 传递 communication=ProcessPipe 与 message）。
# T7 追加 communication_llama：--run 的 LlamaServer 生命周期 + T1 流式 SSE transport。
# T3 追加 mylib_UI + mylib_ui_terminal：--TUI 终端 TUI 骨架（lingshu_tui.cpp 用
# terminal_ui_manager / canvas / primitives，控制台 VT 输出与原始输入，无 GUI 依赖）。
# mylib_UI（INTERFACE）传递 mylib_message/mylib_config/mylib_rhi；mylib_ui_terminal
# （STATIC）提供 console_writer/ansi_optimizer 的非头实现，链接时按真实传递依赖补齐。
# 不链 mylib_ui_core / mylib_ai_client（旧实现的依赖，已随旧码删除）
target_link_libraries(ling_shu PRIVATE
    mylib_parser
    mylib_network
    mylib_message
    mylib_file
    mylib_id
    mylib_runtime
    mylib_runtime_device
    mylib_communication_git
    mylib_communication_llama
    mylib_UI
    mylib_ui_terminal
)

# T7：--run 的端口 bind 探测与流式 socket 都直接用 Winsock API（run_plan.cpp），
# 需显式补链 ws2_32（add_executable 不经 mylib_add_library 的平台库自动链接）。
if(WIN32)
    target_link_libraries(ling_shu PRIVATE ws2_32)
endif()

# UI 占位接口的编译定义（约束 C4）
if(LINGSHU_BUILD_UI)
    target_compile_definitions(ling_shu PRIVATE LINGSHU_BUILD_UI)
endif()

# 输出目录：项目约定 build/bin/<配置>/灵枢/（STANDARDS §5）
set_target_properties(ling_shu PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/灵枢"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/灵枢"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/灵枢"
)

# ---- C5 输出平铺：exe 同级建 bin/（llama 构建产物）与 ui/（UI 构型）占位目录 ----
# T9 口径更新：config.json 由运行期自动生成（--server 启动路径与业务命令路径
# 首次执行时，见 lingshu_config.h 的 ensure_default_config），仍不在构建期预生成。
add_custom_command(TARGET ling_shu POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ling_shu>/bin"
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ling_shu>/ui"
    COMMENT "灵枢输出平铺占位：bin/ 与 ui/（config.json 由运行期首次执行自动生成）"
)

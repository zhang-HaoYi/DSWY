# ==============================================================================
# 灵枢（examples/灵枢）测试（源文件位于 examples/灵枢/src，MYCLOUD 先例同构）
# 公共变量在顶层 tests/CMakeLists.txt 定义（LINGSHU_*）
# 可执行程序统一输出至 build/tests/<构建类型>/ling_shu
# ==============================================================================

if(NOT TARGET mylib_parser)
    message(WARNING "mylib_parser 目标未定义，跳过灵枢测试构建")
    return()
endif()

# ------------------------------------------------------------------------------
# 统一输出至 build/tests/<构建类型>/ling_shu
# ------------------------------------------------------------------------------
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/ling_shu")

# ------------------------------------------------------------------------------
# config.json 读写测试（源文件位于 examples/灵枢/src/config）
# 覆盖：三档优先级 resolve_port / load 只读不写 / ensure_default_config 首次生成 /
#       models-models_dir 键归一 / 白名单 / 损坏 JSON 回默认不崩 /
#       原子写后可读回 / UTF-8 中文路径 models_dir 键
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_lingshu_config
    SOURCES test_lingshu_config.cpp
        ${LINGSHU_RUNTIME_PARAMS_SRC}
    DEPENDS parser debug_test
)
target_include_directories(test_lingshu_config PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_config COMMAND test_lingshu_config)

# ------------------------------------------------------------------------------
# T4 运行参数键与固定内参基准测试（config 与 gguf 元数据校验）
# 覆盖：新键可写可读回 / 未知运行参数键拒绝 / 损坏 JSON 走默认 /
#       validate_runtime_params 越界拒绝且缺上限键跳过 / 空目录降级不崩
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_lingshu_runtime_params
    SOURCES test_lingshu_runtime_params.cpp
        ${LINGSHU_RUNTIME_PARAMS_SRC}
    DEPENDS parser debug_test
)
target_include_directories(test_lingshu_runtime_params PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_runtime_params COMMAND test_lingshu_runtime_params)

# ------------------------------------------------------------------------------
# 模型清单扫描与缓存测试（T9：两层扫描口径 + 快照增量比对 + 缓存互斥）
# 覆盖：一层/两层形态列出 / 层数防呆 / .gguf 判定 / 快照比对纯函数 /
#       ModelCache 增量 refresh / 并发访问最小验证
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_lingshu_inventory
    SOURCES test_lingshu_inventory.cpp
        ${LINGSHU_INVENTORY_SRC}
    DEPENDS parser debug_test
)
target_include_directories(test_lingshu_inventory PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_inventory COMMAND test_lingshu_inventory)

# ------------------------------------------------------------------------------
# 前端人读排版测试（T9：固定模板展示映射，缺字段占位不崩）
# 覆盖：list 表头逐行 / show 字段对齐 / set-install-llama 键值块 / search 双分支 /
#       非法 JSON 与缺字段容错
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_lingshu_reply_format
    SOURCES test_lingshu_reply_format.cpp
        ${LINGSHU_REPLY_FORMAT_SRC}
    DEPENDS parser debug_test
)
target_include_directories(test_lingshu_reply_format PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_reply_format COMMAND test_lingshu_reply_format)

# ------------------------------------------------------------------------------
# 魔搭链路测试（源文件位于 examples/灵枢/src/model_scope，离线不依赖网络）
# 覆盖：chunked 解码正确性与截断断言删残（方案 0.4）/ SHA-256 已知向量 /
#       搜索清单详情响应解析（录制样例 fixture）/ install 路径解析
# ------------------------------------------------------------------------------
if(TARGET mylib_network)
    mylib_add_executable(
        NAME test_lingshu_model_scope
        SOURCES test_lingshu_model_scope.cpp
            ${LINGSHU_MODEL_SCOPE_SRC}
        DEPENDS parser network debug_test
    )
    target_include_directories(test_lingshu_model_scope PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_model_scope COMMAND test_lingshu_model_scope)
else()
    message(WARNING "mylib_network 目标未定义，跳过 test_lingshu_model_scope 构建")
endif()

# ------------------------------------------------------------------------------
# llama 仓库链路测试（源文件位于 examples/灵枢/src/llama_repo，离线不依赖外网）
# 覆盖：GitHub releases 响应解析（录制样例）/ 403 友好报错 / 版本推断（git describe 输出）/
#       装/未装状态判定 / llama_run_config 生成
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_communication_git)
    mylib_add_executable(
        NAME test_lingshu_llama_repo
        SOURCES test_lingshu_llama_repo.cpp
            ${LINGSHU_MODEL_SCOPE_SRC}
            ${LINGSHU_LLAMA_REPO_SRC}
            # T2：llama_repo_client 的 [n/m] 构建进度解析落在 task_registry
            ${LINGSHU_DIR}/src/task/task_registry.cpp
        DEPENDS parser network communication_git debug_test
    )
    target_include_directories(test_lingshu_llama_repo PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_llama_repo COMMAND test_lingshu_llama_repo)
else()
    message(WARNING "mylib_network / mylib_communication_git 目标未定义，跳过 test_lingshu_llama_repo 构建")
endif()

# ------------------------------------------------------------------------------
# 前端协议层测试（源文件位于 examples/灵枢/src/roles，纯函数可直接钉住，离线）
# 覆盖：端口口径（ctl > config > 默认）/ 请求体组装 / 响应解析 / 退出码映射（方案 0.1 / 0.2）
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_communication_git)
    mylib_add_executable(
        NAME test_lingshu_frontend
        SOURCES test_lingshu_frontend.cpp
            ${LINGSHU_FRONTEND_SRC}
        DEPENDS parser network communication_git file debug_test
    )
    target_include_directories(test_lingshu_frontend PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_frontend COMMAND test_lingshu_frontend)
else()
    message(WARNING "mylib_network / mylib_communication_git 目标未定义，跳过 test_lingshu_frontend 构建")
endif()

# ------------------------------------------------------------------------------
# 搜索缓存测试（T3：缓存路径生成 / 首次落盘 / 命中 0 网络 / force 绕过 /
#       损坏缓存回退 miss / --search 输出大小字段；离线不依赖外网）
# ------------------------------------------------------------------------------
if(TARGET mylib_file)
    mylib_add_executable(
        NAME test_lingshu_search_cache
        SOURCES test_lingshu_search_cache.cpp
            ${LINGSHU_SEARCH_CACHE_SRC}
            ${LINGSHU_MODEL_SCOPE_SRC}
        DEPENDS parser file network debug_test
    )
    target_include_directories(test_lingshu_search_cache PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_search_cache COMMAND test_lingshu_search_cache)
else()
    message(WARNING "mylib_file 目标未定义，跳过 test_lingshu_search_cache 构建")
endif()

# ------------------------------------------------------------------------------
# 运行注册表测试（T5：原子写 + 进程内并发读写 + 损坏 JSON 降级 + token/PID 查删）
# ------------------------------------------------------------------------------
if(TARGET mylib_file AND TARGET mylib_id AND TARGET mylib_parser)
    mylib_add_executable(
        NAME test_lingshu_registry
        SOURCES test_lingshu_registry.cpp
            ${LINGSHU_REGISTRY_SRC}
        DEPENDS parser file id debug_test
    )
    target_include_directories(test_lingshu_registry PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_registry COMMAND test_lingshu_registry)
else()
    message(WARNING "mylib_file / mylib_id / mylib_parser 目标未定义，跳过 test_lingshu_registry 构建")
endif()

# ------------------------------------------------------------------------------
# T11 Job Object 兜底测试（仅真实 Windows API 创建 + flag 设置，不启动 llama、
# 不做强杀收割；源文件随 examples 主目标编译，这里只复用同一份实现）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_lingshu_job_object
    SOURCES test_lingshu_job_object.cpp
            ${LINGSHU_DIR}/src/roles/job_object_guard.cpp
    DEPENDS debug_test
)
target_include_directories(test_lingshu_job_object PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_job_object COMMAND test_lingshu_job_object)

# ------------------------------------------------------------------------------
# 统一资源闸门测试（T5：gguf 预测合理量级 / 拒绝路径退 1/2/3 / 无 GPU 降级 / 并发记账）
# ------------------------------------------------------------------------------
if(TARGET mylib_runtime_device)
    mylib_add_executable(
        NAME test_lingshu_resource_gate
        SOURCES test_lingshu_resource_gate.cpp
            ${LINGSHU_RESOURCE_GATE_SRC}
            # T2：resource_gate 复用 run_plan 的 find_weight_gguf 与
            # explicit_context_tokens（ctx 同源），需带上 run_plan 源
            ${LINGSHU_RUN_PLAN_SRC}
        DEPENDS parser file debug_test runtime_device
    )
    target_include_directories(test_lingshu_resource_gate PRIVATE ${LINGSHU_INCLUDE_DIRS})
    # run_plan.cpp 直接使用 Winsock（pick_llama_port 的 bind 试探）
    if(WIN32)
        target_link_libraries(test_lingshu_resource_gate PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_resource_gate COMMAND test_lingshu_resource_gate)
else()
    message(WARNING "mylib_runtime_device 目标未定义，跳过 test_lingshu_resource_gate 构建")
endif()

# ------------------------------------------------------------------------------
# T6 /api/resource/* 旁路端点测试（查询-释放闭环 / 强制终止桩 / 401 / 方法自判）
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_runtime_device)
    mylib_add_executable(
        NAME test_lingshu_resource_api
        SOURCES test_lingshu_resource_api.cpp
            ${LINGSHU_RESOURCE_API_SRC}
            # T2：闸门复用 run_plan 的 find_weight_gguf / explicit_context_tokens
            ${LINGSHU_RUN_PLAN_SRC}
        DEPENDS parser file id network debug_test runtime_device
    )
    target_include_directories(test_lingshu_resource_api PRIVATE ${LINGSHU_INCLUDE_DIRS})
    if(WIN32)
        target_link_libraries(test_lingshu_resource_api PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_resource_api COMMAND test_lingshu_resource_api)
else()
    message(WARNING "mylib_network / mylib_runtime_device 目标未定义，跳过 test_lingshu_resource_api 构建")
endif()

# ------------------------------------------------------------------------------
# T7 --run 启动计划测试（**不拉 llama-server、不读 stdin**，只钉纯函数与契约）
# 覆盖：build_server_extra_args 8 键映射/顺序/mlock/非法值跳过 /
#       pick_llama_port 拒绝 8765 + 显式透传 + 自动 8081 起可 bind /
#       classify_user_line 退出与空白 / extract_stream_delta 容错不抛 /
#       模型定位口径与 scan_installed_models 一致 / build_run_launch_plan 失败码 /
#       闸门退出码映射 0/1/2/3 / run_registry token-PID 双通道契约 /
#       CLI --run 互斥与 --port 规则（含 --port 单独出现仍退 2）
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_runtime_device AND TARGET mylib_file)
    mylib_add_executable(
        NAME test_lingshu_run
        SOURCES test_lingshu_run.cpp
            ${LINGSHU_RUN_PLAN_SRC}
            ${LINGSHU_REGISTRY_SRC}
            ${LINGSHU_RESOURCE_GATE_SRC}
            ${LINGSHU_FRONTEND_SRC}
        DEPENDS parser file id network debug_test runtime_device
    )
    target_include_directories(test_lingshu_run PRIVATE ${LINGSHU_INCLUDE_DIRS})
    # run_plan.cpp 直接使用 Winsock（pick_llama_port 的 bind 试探），
    # mylib_add_executable 不像 mylib_add_library 那样自动链平台库。
    if(WIN32)
        target_link_libraries(test_lingshu_run PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_run COMMAND test_lingshu_run)
else()
    message(WARNING "mylib_network / mylib_runtime_device / mylib_file 目标未定义，跳过 test_lingshu_run 构建")
endif()

# ------------------------------------------------------------------------------
# T8 --run 交互循环**端到端**测试（真实循环代码 + 真实 StreamTransport +
# 进程内假 llama-server，完全不启动真 llama-server 子进程、不读 stdin）
# 覆盖：多轮对话顺序 / 逐 token 拼接 / chunked 与 Content-Length 两种事件边界
#       收口（含「发完 stop:true 但不断开连接」仍毫秒级返回，不依赖 EOF）/
#       退出指令不再发 /v1/chat/completions / 空行不请求 / 流错误后继续 / 连续 3 轮提示 /
#       进程已死结束会话 / Ctrl+C 中断标志 / EOF 退出
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_runtime_device AND TARGET mylib_file)
    mylib_add_executable(
        NAME test_lingshu_run_e2e
        SOURCES test_lingshu_run_e2e.cpp
            fake_llama_server.cpp
            ${LINGSHU_DIR}/src/roles/run_chat.cpp
            ${LINGSHU_RUN_PLAN_SRC}
            ${LINGSHU_FRONTEND_SRC}
        DEPENDS parser file id network debug_test runtime_device communication_llama
    )
    target_include_directories(test_lingshu_run_e2e PRIVATE ${LINGSHU_INCLUDE_DIRS})
    # run_plan.cpp / fake_llama_server.cpp 直接用 Winsock
    if(WIN32)
        target_link_libraries(test_lingshu_run_e2e PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_run_e2e COMMAND test_lingshu_run_e2e)
else()
    message(WARNING "mylib_network / mylib_runtime_device / mylib_file 目标未定义，跳过 test_lingshu_run_e2e 构建")
endif()

# ------------------------------------------------------------------------------
# T3 外部内存调控接口测试（注册→acquire→release 闭环 / fail-closed / 任务 token 独立 /
#       config 四键白名单；假外部服务桩进程内闭环，不依赖真网络）
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_id AND TARGET mylib_parser)
    mylib_add_executable(
        NAME test_lingshu_external_memory
        SOURCES test_lingshu_external_memory.cpp
            ${LINGSHU_DIR}/src/resource/external_memory_client.cpp
            ${LINGSHU_RESOURCE_GATE_SRC}
            # T2：闸门复用 run_plan 的 find_weight_gguf / explicit_context_tokens
            ${LINGSHU_RUN_PLAN_SRC}
        DEPENDS parser file id network debug_test runtime_device
    )
    target_include_directories(test_lingshu_external_memory PRIVATE ${LINGSHU_INCLUDE_DIRS})
    if(WIN32)
        target_link_libraries(test_lingshu_external_memory PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_external_memory COMMAND test_lingshu_external_memory)
endif()

# ------------------------------------------------------------------------------
# T7 --noui 测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_noui      三别名解析 / 互斥无回归 / 帮助文本列别名
#   test_lingshu_noui_gate UI 门桩（ON/OFF 两个编译链各一目标）
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test)
    mylib_add_executable(
        NAME test_lingshu_noui
        SOURCES test_lingshu_noui.cpp
            ${LINGSHU_DIR}/src/cli/cli_parser.cpp
            ${LINGSHU_DIR}/src/cli/help_text.cpp
        DEPENDS parser debug_test
    )
    target_include_directories(test_lingshu_noui PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_noui COMMAND test_lingshu_noui)

    # 无 UI 编译链：不定义 LINGSHU_BUILD_UI，role_launcher 走打印地址分支。
    mylib_add_executable(
        NAME test_lingshu_noui_gate_off
        SOURCES test_lingshu_noui_gate.cpp
            ${LINGSHU_DIR}/src/roles/role_launcher.cpp
        DEPENDS file debug_test
    )
    target_include_directories(test_lingshu_noui_gate_off PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_noui_gate_off COMMAND test_lingshu_noui_gate_off)

    # UI 编译链：定义 LINGSHU_BUILD_UI，验证 no_ui 跳过 UI 循环。
    mylib_add_executable(
        NAME test_lingshu_noui_gate_on
        SOURCES test_lingshu_noui_gate.cpp
            ${LINGSHU_DIR}/src/roles/role_launcher.cpp
        DEPENDS file debug_test
        COMPILE_DEFS LINGSHU_BUILD_UI
    )
    target_include_directories(test_lingshu_noui_gate_on PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_noui_gate_on COMMAND test_lingshu_noui_gate_on)
endif()

# ------------------------------------------------------------------------------
# T4 资源预算上限测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_memory_budget 两预算键读写（含 3GiB 不截断）/ defaults 仍 9 键 /
#   KV 预算 rejected 且不记账 / --ctx-size 钳制 / 先钳制后算 KV
# ------------------------------------------------------------------------------
if(TARGET mylib_runtime_device)
    mylib_add_executable(
        NAME test_lingshu_memory_budget
        SOURCES test_lingshu_memory_budget.cpp
            ${LINGSHU_RESOURCE_GATE_SRC}
            ${LINGSHU_RUN_PLAN_SRC}
        DEPENDS parser file id network debug_test runtime_device
    )
    target_include_directories(test_lingshu_memory_budget PRIVATE ${LINGSHU_INCLUDE_DIRS})
    # run_plan.cpp 直接使用 Winsock（pick_llama_port 的 bind 试探）
    if(WIN32)
        target_link_libraries(test_lingshu_memory_budget PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_memory_budget COMMAND test_lingshu_memory_budget)
else()
    message(WARNING "mylib_runtime_device 目标未定义，跳过 test_lingshu_memory_budget 构建")
endif()

# ------------------------------------------------------------------------------
# T5 /lingshu/v1 API 测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   5 端点/配置键 / jit / model_ttl+cache_ttl / 两类 token / 流式 / 工具调用接缝
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test AND TARGET mylib_communication_llama)
    mylib_add_executable(
        NAME test_lingshu_v1_api
        SOURCES test_lingshu_v1_api.cpp
            ${LINGSHU_RUNTIME_PARAMS_SRC}
            ${LINGSHU_REGISTRY_SRC}
            ${LINGSHU_RESOURCE_GATE_SRC}
            ${LINGSHU_RUN_PLAN_SRC}
            ${LINGSHU_DIR}/src/resource/external_memory_client.cpp
            ${LINGSHU_DIR}/src/v1/v1_runtime.cpp
        DEPENDS parser file id network debug_test communication_llama runtime_device
    )
    target_include_directories(test_lingshu_v1_api PRIVATE ${LINGSHU_INCLUDE_DIRS})
    if(WIN32)
        target_link_libraries(test_lingshu_v1_api PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_v1_api COMMAND test_lingshu_v1_api)
else()
    message(WARNING "T5 v1 API 测试依赖目标未齐备，跳过 test_lingshu_v1_api 构建")
endif()

# ------------------------------------------------------------------------------
# T2 后端 task 基础设施与 /api/task 测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   task JSON 形状 / 读后不删 / 同指令去重 / 滚动保留 / running_models 现算 /
#   build 进度解析与字段映射 / 401/405/前缀守卫纯函数
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test AND TARGET mylib_communication_llama)
    mylib_add_executable(
        NAME test_lingshu_task_api
        SOURCES test_lingshu_task_api.cpp
            ${LINGSHU_DIR}/src/task/task_registry.cpp
            ${LINGSHU_RUNTIME_PARAMS_SRC}
            ${LINGSHU_REGISTRY_SRC}
            ${LINGSHU_RESOURCE_GATE_SRC}
            ${LINGSHU_RUN_PLAN_SRC}
            ${LINGSHU_DIR}/src/resource/external_memory_client.cpp
            ${LINGSHU_DIR}/src/v1/v1_runtime.cpp
        DEPENDS parser file id network debug_test communication_llama runtime_device
    )
    target_include_directories(test_lingshu_task_api PRIVATE ${LINGSHU_INCLUDE_DIRS})
    if(WIN32)
        target_link_libraries(test_lingshu_task_api PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_task_api COMMAND test_lingshu_task_api)
else()
    message(WARNING "T2 task API 测试依赖目标未齐备，跳过 test_lingshu_task_api 构建")
endif()

# ------------------------------------------------------------------------------
# 灵枢测试聚合目标：一键编译本目录全部测试（沿用 test_ai 先例）
# ------------------------------------------------------------------------------
add_custom_target(test_ling_shu DEPENDS
    test_lingshu_config
    test_lingshu_runtime_params
    test_lingshu_inventory
    test_lingshu_reply_format
    test_lingshu_search_cache
    test_lingshu_registry
    test_lingshu_job_object
    test_lingshu_resource_gate
    test_lingshu_resource_api
    test_lingshu_frontend
    test_lingshu_run
    test_lingshu_run_e2e
)
if(TARGET test_lingshu_external_memory)
    add_dependencies(test_ling_shu test_lingshu_external_memory)
endif()
if(TARGET test_lingshu_model_scope)
    add_dependencies(test_ling_shu test_lingshu_model_scope)
endif()
if(TARGET test_lingshu_llama_repo)
    add_dependencies(test_ling_shu test_lingshu_llama_repo)
endif()
if(TARGET test_lingshu_memory_budget)
    add_dependencies(test_ling_shu test_lingshu_memory_budget)
endif()
if(TARGET test_lingshu_v1_api)
    add_dependencies(test_ling_shu test_lingshu_v1_api)
endif()
if(TARGET test_lingshu_task_api)
    add_dependencies(test_ling_shu test_lingshu_task_api)
endif()

# ------------------------------------------------------------------------------
# T8 外部回调卸载测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_external_unload 按 token 卸载闭环 / C6 身份确认桩拒绝不终止 /
#   外部任务 token 别名 / token 校验失败退 3 语义不变
# ------------------------------------------------------------------------------
if(TARGET mylib_network AND TARGET mylib_runtime_device)
    mylib_add_executable(
        NAME test_lingshu_external_unload
        SOURCES test_lingshu_external_unload.cpp
            ${LINGSHU_RESOURCE_API_SRC}
            # T2：闸门复用 run_plan 的 find_weight_gguf / explicit_context_tokens
            ${LINGSHU_RUN_PLAN_SRC}
        DEPENDS parser file id network debug_test runtime_device
    )
    target_include_directories(test_lingshu_external_unload PRIVATE ${LINGSHU_INCLUDE_DIRS})
    if(WIN32)
        target_link_libraries(test_lingshu_external_unload PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_external_unload COMMAND test_lingshu_external_unload)
else()
    message(WARNING "mylib_network / mylib_runtime_device 目标未定义，跳过 test_lingshu_external_unload 构建")
endif()

# ------------------------------------------------------------------------------
# T6 --run 经后端 /lingshu/v1/chat/completions 真流式集成测试（独立目标，
# 不并入聚合列表，避免与并发任务改表冲突）：
#   run_chat_loop 生产代码 -> 真实后端 v1 路由（stream_route + relay_stream）
#   -> 进程内 llama 桩：多轮流式 / C12 前端 history 逐轮携带 / C11 v1_auth
#   两态 / 后端拒绝经 SSE 透出
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test AND TARGET mylib_communication_llama
        AND TARGET mylib_network AND TARGET mylib_runtime_device)
    mylib_add_executable(
        NAME test_lingshu_run_api
        SOURCES test_lingshu_run_api.cpp
            fake_llama_server.cpp
            ${LINGSHU_DIR}/src/roles/run_chat.cpp
            ${LINGSHU_DIR}/src/v1/v1_api.cpp
            ${LINGSHU_DIR}/src/v1/v1_runtime.cpp
            ${LINGSHU_RUN_PLAN_SRC}
            ${LINGSHU_REGISTRY_SRC}
            ${LINGSHU_RESOURCE_GATE_SRC}
            ${LINGSHU_DIR}/src/resource/external_memory_client.cpp
        DEPENDS parser file id network debug_test communication_llama runtime_device
    )
    target_include_directories(test_lingshu_run_api PRIVATE ${LINGSHU_INCLUDE_DIRS})
    # run_plan.cpp / fake_llama_server.cpp 直接使用 Winsock
    if(WIN32)
        target_link_libraries(test_lingshu_run_api PRIVATE ws2_32)
    endif()
    add_test(NAME test_lingshu_run_api COMMAND test_lingshu_run_api)
else()
    message(WARNING "T6 run API 测试依赖目标未齐备，跳过 test_lingshu_run_api 构建")
endif()

# ------------------------------------------------------------------------------
# T6 进程级 llama-server 桩（fixture 可执行，先例 test_tool_exe_fixture，
# 不注册 CTest）：以后端 argv（--host/--port）拉起，在指定端口模仿 llama 的
# /health 与 /v1/chat/completions 流式应答，供 ling_shu --run 端到端人工验证
# （真机 llama-server.exe 缺 DLL 无法运行）。用法见 fake_llama_server_main.cpp
# 文件头：复制为 <ling_shu 输出目录>/bin/llama-server.exe。
# ------------------------------------------------------------------------------
add_executable(test_lingshu_fake_llama_fixture
    fake_llama_server_main.cpp
    fake_llama_server.cpp
)
target_include_directories(test_lingshu_fake_llama_fixture PRIVATE ${LINGSHU_INCLUDE_DIRS})
if(WIN32)
    target_link_libraries(test_lingshu_fake_llama_fixture PRIVATE ws2_32)
endif()

# ------------------------------------------------------------------------------
# 聚合目标补齐（STANDARDS 4.6：test_<主分支> 覆盖 tests/ling_shu/ 下全部产物）：
# T6 新增目标与此前未挂表的 T7/T8 目标统一以追加依赖的方式并入 test_ling_shu，
# 不改动上方任何既有目标行与既有聚合列表行。
# ------------------------------------------------------------------------------
if(TARGET test_lingshu_run_api)
    add_dependencies(test_ling_shu test_lingshu_run_api)
endif()
if(TARGET test_lingshu_external_unload)
    add_dependencies(test_ling_shu test_lingshu_external_unload)
endif()
if(TARGET test_lingshu_noui)
    add_dependencies(test_ling_shu test_lingshu_noui)
endif()
if(TARGET test_lingshu_noui_gate_off)
    add_dependencies(test_ling_shu test_lingshu_noui_gate_off)
endif()
if(TARGET test_lingshu_noui_gate_on)
    add_dependencies(test_ling_shu test_lingshu_noui_gate_on)
endif()
if(TARGET test_lingshu_fake_llama_fixture)
    add_dependencies(test_ling_shu test_lingshu_fake_llama_fixture)
endif()

# ------------------------------------------------------------------------------
# T3 --TUI 终端界面解析测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_tui  两别名解析进 tui 模式 / 与 --server 及全部业务命令互斥退 2 /
#                     --port 不随 --TUI / 操作数与未知变体退 2 / 帮助文本列两别名 /
#                     端口口径复用 launcher_resolve_port
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test)
    mylib_add_executable(
        NAME test_lingshu_tui
        SOURCES test_lingshu_tui.cpp
            ${LINGSHU_DIR}/src/cli/cli_parser.cpp
            ${LINGSHU_DIR}/src/cli/help_text.cpp
        DEPENDS parser debug_test
    )
    target_include_directories(test_lingshu_tui PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_tui COMMAND test_lingshu_tui)
endif()

# ------------------------------------------------------------------------------
# T1 每模型运行参数分目录测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_model_config 两级/一级路径拼装与 README 路径 / 缺目录读默认不写盘 /
#   写侧建目录 + 默认打底合并 / 键面与非法值拒绝 / 旧 config.json 运行参数键不生效 /
#   全局键不受影响 / 损坏 params.json 回默认（C10）
# ------------------------------------------------------------------------------
mylib_add_executable(
    NAME test_lingshu_model_config
    SOURCES test_lingshu_model_config.cpp
        ${LINGSHU_RUNTIME_PARAMS_SRC}
    DEPENDS parser debug_test
)
target_include_directories(test_lingshu_model_config PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_model_config COMMAND test_lingshu_model_config)

# 聚合目标补齐（STANDARDS 4.6）：追加依赖，不改上方既有列表行
if(TARGET test_lingshu_model_config)
    add_dependencies(test_ling_shu test_lingshu_model_config)
endif()

# T3 聚合目标补齐（STANDARDS 4.6）：追加依赖，不改上方既有列表行
if(TARGET test_lingshu_tui)
    add_dependencies(test_ling_shu test_lingshu_tui)
endif()

# ------------------------------------------------------------------------------
# --task 一次性任务列表查询测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_task_cmd  解析/互斥/帮助优先/规则 12 / running_models 解析容错 /
#                          format_task_snapshot 多任务/空任务/非法 JSON 展示
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test AND TARGET mylib_network)
    mylib_add_executable(
        NAME test_lingshu_task_cmd
        SOURCES test_lingshu_task_cmd.cpp
            ${LINGSHU_FRONTEND_SRC}
            ${LINGSHU_DIR}/src/cli/help_text.cpp
            ${LINGSHU_REPLY_FORMAT_SRC}
        DEPENDS parser network debug_test
    )
    target_include_directories(test_lingshu_task_cmd PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_task_cmd COMMAND test_lingshu_task_cmd)
    add_dependencies(test_ling_shu test_lingshu_task_cmd)
endif()

# ------------------------------------------------------------------------------
# T4 五页框架测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_tui_pages  路由分发表（Ctrl+C/Esc/Tab/数字/Ctrl 语义键/导航键）/
#                           导航与页枚举映射 / 分栏比例钳制与 bounds / 状态条文本 /
#                           注册表占位与覆盖还原 / 页面切换状态机 / 整屏绘制烟雾
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_debug_test AND TARGET mylib_ui_terminal)
    mylib_add_executable(
        NAME test_lingshu_tui_pages
        SOURCES test_lingshu_tui_pages.cpp
            ${LINGSHU_DIR}/src/ui/lingshu_tui_pages.cpp
        DEPENDS parser ui_terminal debug_test
    )
    target_include_directories(test_lingshu_tui_pages PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_tui_pages COMMAND test_lingshu_tui_pages)
endif()

# T4 聚合目标补齐（STANDARDS 4.6）：追加依赖，不改上方既有列表行
if(TARGET test_lingshu_tui_pages)
    add_dependencies(test_ling_shu test_lingshu_tui_pages)
endif()

# ------------------------------------------------------------------------------
# T5 搜索页与 README 双级缓存测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_model_search  搜索页纯逻辑（版面切分 / 双分支结果解析 / 键位分发）/
#                              README 双级缓存（持久 0 fetch / 临时 0 fetch /
#                              网络回写两级 + 二次 0 fetch / llama 分支判否）/
#                              README 路径推导（临时键归一 + 持久两级一级）/
#                              搜索缓存二次命中 0 网络 / 下载覆盖层开合与 10s 轮询
#                              节流 / tasks+running_models 渲染行 /
#                              markdown_renderer 中文按码点与 bounds 裁剪回归
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_file AND TARGET mylib_ui_terminal AND TARGET mylib_debug_test)
    mylib_add_executable(
        NAME test_lingshu_model_search
        SOURCES test_lingshu_model_search.cpp
            ${LINGSHU_DIR}/src/commands/readme_cache.cpp
            ${LINGSHU_DIR}/src/ui/lingshu_tui_pages.cpp
            ${LINGSHU_SEARCH_CACHE_SRC}
            ${LINGSHU_RUNTIME_PARAMS_SRC}
        DEPENDS parser file ui_terminal debug_test
    )
    target_include_directories(test_lingshu_model_search PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_model_search COMMAND test_lingshu_model_search)
    add_dependencies(test_ling_shu test_lingshu_model_search)
endif()

# ------------------------------------------------------------------------------
# T6 设置页与模型库页纯逻辑测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_tui_settings  参数编辑校验复用路径（键面 / 形态 / gguf 固定内参
#                              越界，伪造最小 GGUF 走完整 apply 链）/
#                              取值口径（模型侧优先含 0、config.json 兜底降级告警、
#                              内置默认）/ 11 键面顺序 / llama releases 解析 /
#                              模型库两层扫描与详情键值 / 加载 SSE 错误判定与
#                              running_models 状态查询
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_file AND TARGET mylib_id AND TARGET mylib_network
        AND TARGET mylib_ui_terminal AND TARGET mylib_debug_test
        AND TARGET mylib_communication_git AND TARGET mylib_communication_llama)
    mylib_add_executable(
        NAME test_lingshu_tui_settings
        SOURCES test_lingshu_tui_settings.cpp
            ${LINGSHU_DIR}/src/ui/tui_page_settings.cpp
            ${LINGSHU_DIR}/src/ui/tui_page_library.cpp
            ${LINGSHU_DIR}/src/ui/lingshu_tui_pages.cpp
            ${LINGSHU_RUNTIME_PARAMS_SRC}
            ${LINGSHU_MODEL_RESOLVE_SRC}
            ${LINGSHU_MODEL_SCOPE_SRC}
            ${LINGSHU_FRONTEND_SRC}
            ${LINGSHU_DIR}/src/server/ctl_file.cpp
        DEPENDS parser file id network communication_git communication_llama ui_terminal debug_test
    )
    target_include_directories(test_lingshu_tui_settings PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_tui_settings COMMAND test_lingshu_tui_settings)
    add_dependencies(test_ling_shu test_lingshu_tui_settings)
endif()

# ------------------------------------------------------------------------------
# T7 模型服务页与对话页测试（独立目标，不并入聚合列表，避免与并发任务改表冲突）：
#   test_lingshu_tui_server_chat  v1 协议纯函数（请求体组装 / SSE 载荷分类 /
#                                  正文增量抽取 / 模型清单解析 / 历史裁剪 /
#                                  max_tokens 推导）/ 端点表数据与表格行数 /
#                                  页面三段布局（含窄宽与退化高度）/ 键位分派
#                                  （全局键与 Ctrl+H/I/J/M 一律不消费）/
#                                  折行与滚动窗口钳制 / 离线绘制与按键烟雾
#                                  （port = 0，零网络零线程）
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_file AND TARGET mylib_id AND TARGET mylib_network
        AND TARGET mylib_ui_terminal AND TARGET mylib_debug_test
        AND TARGET mylib_communication_git AND TARGET mylib_communication_llama)
    mylib_add_executable(
        NAME test_lingshu_tui_server_chat
        SOURCES test_lingshu_tui_server_chat.cpp
            ${LINGSHU_DIR}/src/ui/tui_page_chat.cpp
            ${LINGSHU_DIR}/src/ui/tui_page_model_server.cpp
            ${LINGSHU_DIR}/src/ui/lingshu_tui_pages.cpp
            ${LINGSHU_RUNTIME_PARAMS_SRC}
            ${LINGSHU_FRONTEND_SRC}
            ${LINGSHU_DIR}/src/server/ctl_file.cpp
        DEPENDS parser file id network communication_git communication_llama ui_terminal debug_test
    )
    target_include_directories(test_lingshu_tui_server_chat PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_tui_server_chat COMMAND test_lingshu_tui_server_chat)
    add_dependencies(test_ling_shu test_lingshu_tui_server_chat)
endif()

# ------------------------------------------------------------------------------
# T10C 量化变体清单与下载收窄测试（独立目标，不并入既有列表行，避免与并发任务改表冲突）：
#   量化标签解析与展示 / 文件清单到变体筛选（仅 .gguf、空与损坏响应）/
#   variants data JSON 解析与大小格式化 / install 第二参数校验与收窄 /
#   前端变体键位、键鼠命中几何与下载命令载荷组装
# ------------------------------------------------------------------------------
if(TARGET mylib_parser AND TARGET mylib_network AND TARGET mylib_ui_terminal
        AND TARGET mylib_debug_test)
    mylib_add_executable(
        NAME test_lingshu_variants
        SOURCES test_lingshu_variants.cpp
            ${LINGSHU_MODEL_SCOPE_SRC}
        DEPENDS parser network ui_terminal debug_test
    )
    target_include_directories(test_lingshu_variants PRIVATE ${LINGSHU_INCLUDE_DIRS})
    add_test(NAME test_lingshu_variants COMMAND test_lingshu_variants)
    add_dependencies(test_ling_shu test_lingshu_variants)
endif()


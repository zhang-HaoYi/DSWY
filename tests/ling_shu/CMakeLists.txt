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
        ${LINGSHU_CONFIG_SRC}
    DEPENDS parser debug_test
)
target_include_directories(test_lingshu_config PRIVATE ${LINGSHU_INCLUDE_DIRS})
add_test(NAME test_lingshu_config COMMAND test_lingshu_config)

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

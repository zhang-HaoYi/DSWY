# examples/网关/网关主程序/CMakeLists.txt
# 单 exe 网关：target gateway（ASCII 名）→ OUTPUT_NAME 网关主程序
#   无 --server : 探活启动器（探活正确打印「网关服务正确」退出；否则拉起自身后台）
#   --server     : 常驻网关后台（GET /health + 信号优雅关闭）
#
# 构建：cmake --build build --target gateway --config Release
# 运行：build/bin/<配置>/网关/网关主程序/网关主程序.exe（POST_BUILD 复制 res/web → web/、examples/网关/插件 → 插件/）

# ── 门禁：网关依赖的库目标不齐则整体跳过本目标（贴 云杼/模型预览 先例，告警不判失败）──
if(NOT (TARGET mylib_network AND TARGET mylib_file AND TARGET mylib_communication AND
        TARGET mylib_parser AND TARGET mylib_message AND TARGET mylib_runtime AND
        TARGET mylib_id))
    message(WARNING
        "网关依赖库目标（mylib_network/mylib_file/mylib_communication/"
        "mylib_parser/mylib_message/mylib_runtime/mylib_id）未齐备，跳过 网关主程序 构建")
    return()
endif()

add_executable(gateway
    main.cpp
    auth.cpp
    auth_session.cpp
    gateway_config.cpp
    health.cpp
    ledger.cpp
    local_control.cpp
    password_hash.cpp
    plugin_proxy.cpp
    plugin_registry.cpp
    process.cpp
    server.cpp
    static_web.cpp
)

# 平台定义 + 编译选项，与库侧 cmake/ModuleHelpers.cmake:106-108 的成对用法对齐：
# definitions 提供 _CRT_SECURE_NO_WARNINGS / WIN32_LEAN_AND_MEAN / NOMINMAX；
# compile_options 提供 MSVC /utf-8 /W3 /MP /FS（提升警告等级至 /W3，消除网关源码警告）
mylib_set_platform_definitions(gateway)
mylib_set_platform_compile_options(gateway)

target_include_directories(gateway PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# 链接面对齐 docker-helper：http 客户端/服务端 + 进程拉起 + 文件 + 日志 + JSON/argparse
# （线程池 runtime::get_pool 在 mylib_runtime —— docker-helper 所链的 mylib_thread
#   在本仓库并不存在，属预存 LNK1181 失败面，网关不复制该历史项）
# mylib_id：T4 的 sk-32 token 生成/校验/常量时间比较（uid::generate_sk_token 等，C13）
# OpenSSL::Crypto 由 mylib_network 以 PUBLIC 传递（MYLIB_SSL_ENABLED 亦为 PUBLIC），
# 故 PBKDF2-HMAC-SHA256 无需在此重复声明依赖。
target_link_libraries(gateway PRIVATE
    mylib_network
    mylib_file
    mylib_message
    mylib_communication
    mylib_runtime
    mylib_parser
    mylib_id
)

# ASCII target 名 + 中文 OUTPUT_NAME（中文 OUTPUT_NAME 需 UTF-8 BOM，MSVC 下核对产物名）
# 输出目录三级落位（用户裁定 2026-11-24）：bin/<配置>/网关/网关主程序/，与仓库既有约定一致
# （脚本管理器、数据集标注、灵枢等均为 bin/<配置>/<示例名>/），exe、web/、插件/ 同居该目录。
set_target_properties(gateway PROPERTIES
    OUTPUT_NAME "网关主程序"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/网关/网关主程序"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/网关/网关主程序"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/网关/网关主程序"
)

# C3 单实例兜底：GetExtendedTcpTable（IP Helper API）
if(WIN32)
    target_link_libraries(gateway PRIVATE iphlpapi)
endif()

# POST_BUILD：res/web → exe 旁 web/（网页体系单一来源）；
#             examples/网关/插件 → exe 旁 插件/（插件扫描目录之一）。
# 运行期依赖 DLL（OpenSSL libcrypto/libssl 等）由 vcpkg applocal.ps1 构建后自动
# 部署到 exe 旁，无需在此重复复制（曾试过 $<TARGET_RUNTIME_DLLS>，其列表为空导致
# copy_if_different 参数不足而构建失败，已回退）。
# 空目录以 .gitkeep 占位，保证 copy_directory 恒可复制（风险台账：空目录复制兜底）。
add_custom_command(TARGET gateway POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/res/web"
        "$<TARGET_FILE_DIR:gateway>/web"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/examples/网关/插件"
        "$<TARGET_FILE_DIR:gateway>/插件"
    COMMENT "复制 网关 res/web 与 插件目录到网关输出目录"
)
